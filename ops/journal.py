"""Single observer per database. A wall clock is audit metadata, NOT media time.
A recording is bound explicitly to a stream + generation using a relative offset.
"""
import argparse
import json
from pathlib import Path
import re
import sqlite3
import time


class Journal:
    def __init__(self,path):
        self.db=sqlite3.connect(path,timeout=3)
        self.db.execute("PRAGMA journal_mode=WAL")
        self.db.execute("PRAGMA synchronous=FULL")
        self.db.executescript("""
            CREATE TABLE IF NOT EXISTS observations(
              id INTEGER PRIMARY KEY, utc_ns INTEGER NOT NULL, device TEXT NOT NULL,
              seat TEXT NOT NULL, generation INTEGER NOT NULL, sequence INTEGER NOT NULL,
              online INTEGER NOT NULL, payload TEXT NOT NULL,
              UNIQUE(device,seat,generation,sequence,online));
            CREATE INDEX IF NOT EXISTS history ON observations(device,seat,id);
            CREATE TABLE IF NOT EXISTS clips(
              event_id INTEGER PRIMARY KEY REFERENCES observations(id),
              index_file TEXT NOT NULL, media_ms INTEGER NOT NULL, file TEXT NOT NULL,
              seek_ms INTEGER NOT NULL, byte_offset INTEGER NOT NULL);
        """)
        self.db.execute("PRAGMA foreign_keys=ON")

    def close(self):
        self.db.close()

    def latest(self):
        rows=self.db.execute("""SELECT payload FROM observations WHERE id IN
                           (SELECT max(id) FROM observations GROUP BY device,seat)""")
        return [json.loads(x[0]) for x in rows]

    def save(self,row):
        with self.db:
            self.db.execute("BEGIN IMMEDIATE")
            last=self.db.execute("""SELECT generation,sequence,online FROM observations
                WHERE device=? AND seat=? ORDER BY id DESC LIMIT 1""",
                (row["device"],row["seat"])).fetchone()
            order=(row["generation"],row["sequence"])
            if last and (order<=last[:2] if row["online"] else order!=last[:2] or not last[2]):
                raise ValueError("stale writer")
            if not last and not row["online"]:
                raise ValueError("offline without observation")
            return self.db.execute("""INSERT INTO observations
               (utc_ns,device,seat,generation,sequence,online,payload) VALUES(?,?,?,?,?,?,?)""",
               (time.time_ns(),row["device"],row["seat"],*order,int(row["online"]),
                json.dumps(row,separators=(",",":")))).lastrowid

    def bind(self,event,index,ms):
        file,local,offset=locate(index,ms)
        with self.db:
            self.db.execute("INSERT INTO clips VALUES(?,?,?,?,?,?)",
                            (event,str(index.resolve()),ms,str(file),local,offset))
        return self.clip(event)

    def clip(self,event):
        row=self.db.execute("SELECT index_file,media_ms,file,seek_ms,byte_offset FROM clips WHERE event_id=?",
                            (event,)).fetchone()
        if not row: raise KeyError(event)
        index,ms,file,seek,offset=row
        if locate(Path(index),ms)!=(Path(file),seek,offset):
            raise ValueError("recording changed")
        return dict(event_id=event,file=file,keyframe_ms=seek,offset=offset,media_ms=ms,
                    play=["ffplay","-ss",str(seek/1000),file])


def locate(index,ms):
    """Resolve the preceding AVC key within one segment only; never bridge a gap."""
    index=index.resolve()
    segments={}
    keys=[]
    for line in index.read_text(encoding="utf8").splitlines():
        if line.startswith("SEGMENT "):
            _,n,start,end,name=line.split(maxsplit=4)
            if n in segments or Path(name).name!=name:raise ValueError("invalid segment")
            segments[n]=(int(start),int(end),name)
        if line.startswith("KF "):
            _,n,t,rel,offset=line.split()
            keys.append((n,int(t),int(rel),int(offset)))
    candidates=[(n,s,f) for n,(s,e,f) in segments.items() if s<=ms<=e]
    if len(candidates)!=1:raise ValueError("missing or ambiguous segment")
    seg,start,name=candidates[0]
    _,rel,offset=max((t,r,o) for n,t,r,o in keys if n==seg and start<=t<=ms and t==start+r)
    path=(index.parent/name).resolve()
    if path.parent!=index.parent or path.suffix.lower()!=".flv" or offset<13:
        raise ValueError("invalid media path or offset")
    with path.open("rb") as f:
        if f.read(3)!=b"FLV":raise ValueError("not FLV")
        f.seek(offset)
        head=f.read(13)
        if len(head)!=13 or head[0]!=9 or head[11:]!=b"\x17\x01" or int.from_bytes(head[7:8]+head[4:7],"big")!=rel:
            raise ValueError("invalid AVC keyframe")
        size=int.from_bytes(head[1:4],"big")
        f.seek(offset+11+size)
        if size<5 or f.read(4)!=(11+size).to_bytes(4,"big"):raise ValueError("truncated tag")
    return path,rel,offset


def recover(path):
    """Salvage a standalone segment as a new local-time index, never invent cross-file timing."""
    path=path.resolve()
    if path.suffix.lower()!=".flv" or "\n" in path.name:raise ValueError("expected FLV")
    target=path.with_suffix(".recovered.idx")
    keys=[]
    last=0
    with path.open("rb") as f:
        if f.read(4)!=b"FLV\x01":raise ValueError("not FLV")
        f.seek(13)
        while True:
            pos=f.tell()
            tag=f.read(11)
            if len(tag)!=11:break
            size=int.from_bytes(tag[1:4],"big")
            if size<2:break
            ts=int.from_bytes(tag[7:8]+tag[4:7],"big")
            first=f.read(2)
            f.seek(size-2,1)
            if f.read(4)!=(11+size).to_bytes(4,"big"):break
            if tag[0]==9 and first==b"\x17\x01" and size>=5:keys.append((ts,pos))
            last=max(last,ts)
    if not keys:raise ValueError("no complete keyframe")
    with target.open("x",encoding="utf8") as out:
        print("# TeleopFLVIndex v1\nSTREAM recovered\nTOTAL_DURATION_MS",last,file=out)
        print("SEGMENT 0 0",last,path.name,file=out)
        for ts,pos in keys:print("KF 0",ts,ts,pos,file=out)
    return target


# RobotSim logs have no media clock or operator identity. Keep the log line
# as the observation sequence, even when a command sequence repeats.
ROBOT_SAMPLE = re.compile(
    r"\[Robot (\S+)\] stream=(ON|OFF) estop=([01])\(([^)]+)\) cmd_rx=(\d+)/s "
    r"v=(-?[\d.]+) w=(-?[\d.]+) pan=(-?[\d.]+) tilt=(-?[\d.]+) seq=(\d+) fps=(\d+)"
)


def import_robot(log, database):
    """One finished demo per new database. Do not interleave ROS generations."""
    def samples():
        with log.open(encoding="utf8", errors="replace") as source:
            for number, line in enumerate(source, 1):
                match = ROBOT_SAMPLE.search(line)
                if not match:
                    continue
                device, stream, estop, reason, rx, v, w, pan, tilt, seq, fps = match.groups()
                yield dict(device=device, seat="RobotSim.log", generation=1, sequence=number,
                           online=True, stream=stream, estop=int(estop), reason=reason,
                           cmd_rx=int(rx), linear=float(v), angular=float(w), pan=float(pan),
                           tilt=float(tilt), last_cmd_seq=int(seq), fps=int(fps))

    rows = samples()
    first = next(rows, None)
    if first is None:
        raise ValueError("no RobotSim samples")
    database.touch(exist_ok=False)
    j = Journal(database)
    try:
        count = j.save(first)
        for row in rows:
            count = j.save(row)
        return count
    finally:
        j.close()


if __name__=="__main__":
    p=argparse.ArgumentParser()
    sub=p.add_subparsers(dest="cmd",required=True)
    sub.add_parser("recover").add_argument("file",type=Path)
    imp=sub.add_parser("import-robot")
    imp.add_argument("log",type=Path)
    imp.add_argument("database",type=Path)
    for name in ["list","bind","lookup"]:
        cmd=sub.add_parser(name)
        cmd.add_argument("database",type=Path)
        if name!="list":cmd.add_argument("event",type=int)
        if name=="bind":
            cmd.add_argument("index",type=Path)
            cmd.add_argument("ms",type=int)
    args=p.parse_args()
    if args.cmd=="import-robot":print("imported",import_robot(args.log,args.database))
    elif args.cmd=="recover":print(recover(args.file))
    else:
        if not args.database.is_file():p.error("database does not exist")
        journal=Journal(args.database)
        try:
            if args.cmd=="list":
                for row in journal.db.execute("SELECT id,utc_ns,payload FROM observations ORDER BY id DESC LIMIT 50"):
                    print(*row)
            else:
                result=journal.bind(args.event,args.index,args.ms) if args.cmd=="bind" else journal.clip(args.event)
                print(json.dumps(result,ensure_ascii=False))
        finally:journal.close()
