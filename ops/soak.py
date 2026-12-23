"""Local RTMP fan-out regression. Only generated video, no device or control connections."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import time
import uuid


def end(p):
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()


PROFILES={"320x180":180, "640x360":550, "1280x720":1800, "1920x1080":3500}


class Progress:
    """Read each byte once, retaining unfinished FFmpeg progress records."""
    def __init__(self,path):
        self.path=path
        self.pos=self.value=0
        self.partial=b""

    def poll(self):
        with self.path.open("rb") as f:
            f.seek(self.pos)
            buf=self.partial+f.read()
            self.pos=f.tell()
        *lines,self.partial=buf.split(b"\n")
        for line in lines:
            v=line[6:].strip()
            if line.startswith(b"frame=") and v.isdigit():
                self.value=max(self.value,int(v))
        return self.value


def run(port, count, duration, folder, size="320x180",fps=10,publishers=1,server_pid=None):
    folder.mkdir(parents=True, exist_ok=False)
    stream = 'rtmp://127.0.0.1:%d/live/bench%s' % (port, uuid.uuid4().hex[:10])
    streams=[stream if k==0 else stream+"_"+str(k) for k in range(publishers)]
    rate=PROFILES[size]
    jobs = []
    report = dict(status="FAIL", url=stream, requested_seconds=duration, viewers=count,
                  fps=fps, size=size, publishers=publishers, samples=[], commands=[], resources=[])
    ff = ["ffmpeg","-nostdin","-hide_banner","-loglevel","error"]
    def spawn(name, opts):
        report["commands"].append([*ff,*opts])
        with (folder/(name+".log")).open("wb") as f:
            p = subprocess.Popen(ff+opts,stdout=f,stderr=subprocess.STDOUT)
        jobs.append(p)
        return p

    monitors=[Progress(folder/f"viewer{i}.log") for i in range(count)]
    def frames(i):
        return monitors[i].poll()

    start=time.monotonic()
    try:
        for k,url in enumerate(streams):
            spawn(f"publisher{k}", ["-re","-f","lavfi","-i",f"testsrc2=size={size}:rate={fps}",
            "-an","-c:v","libx264","-threads","1","-preset","ultrafast","-tune","zerolatency",
            "-g",str(fps),"-b:v",f"{rate}k","-maxrate",f"{rate*4//3}k","-bufsize",f"{rate*2}k","-f","flv",url])
        time.sleep(2)
        readers=[spawn(f"viewer{i}", ["-rw_timeout","5000000","-analyzeduration","350000",
            "-threads","1","-i",streams[i%publishers],"-map","0:v:0","-an","-fps_mode","passthrough",
            "-progress","pipe:1","-stats_period","1","-f","null","-"]) for i in range(count)]
        deadline=time.monotonic()+22
        while min(frames(i) for i in range(count))==0:
            if time.monotonic()>deadline or any(j.poll() is not None for j in jobs):
                raise RuntimeError("publisher/viewer stopped or no first frame")
            time.sleep(.25)
        epoch=time.monotonic()
        report["startup_s"]=round(epoch-start,3)
        prev=[frames(i) for i in range(count)]
        first=prev
        report["samples"].append([0,first])
        while True:
            time.sleep(min(5,max(0,epoch+duration-time.monotonic())))
            elapsed=time.monotonic()-epoch
            curr=[frames(i) for i in range(count)]
            if server_pid:
                proc=Path("/proc")/str(server_pid)
                fields=dict(x.split(":",1) for x in (proc/"status").read_text().splitlines() if ":" in x)
                report["resources"].append(dict(at_s=round(elapsed,2),
                    rss_kib=int(fields["VmRSS"].split()[0]),fd=len(list((proc/"fd").iterdir()))))
            gap=elapsed-report["samples"][-1][0]
            report["samples"].append([round(elapsed,3),curr])
            row={"event":"sample","elapsed":round(elapsed,2),"frames":curr,
                 "resources":report["resources"][-1:] }
            with (folder/"samples.jsonl").open("a") as log:
                print(json.dumps(row),file=log)
            print(json.dumps(row),flush=True)
            if any(p.poll() is not None for p in jobs):
                raise RuntimeError("process exited early")
            if gap>=4 and any(a<=b for a,b in zip(curr,prev)):
                raise RuntimeError("no new frame in sample interval")
            prev=curr
            if elapsed>=duration:break
        totals=[a-b for a,b in zip(curr,first)]
        report["frames"]=totals
        report["elapsed_s"]=round(elapsed,3)
        report["progress_bytes"]=sum(x.pos for x in monitors)
        report["decoded_fps"]=[round(n/elapsed,2) for n in totals]
        if min(totals)<.90*duration*fps:
            raise RuntimeError("decoded fewer than 90% of nominal frames")
        report["status"]="PASS"
    except Exception as exc:
        report["error"]=str(exc)
        raise
    finally:
        for job in reversed(jobs):end(job)
        report["closed"]=all(p.poll() is not None for p in jobs)
        (folder/"summary.json").write_text(json.dumps(report,indent=2),encoding="utf8")
    print("SOAK PASS",duration,"seconds",count,"viewers",totals)


if __name__=="__main__":
    a=argparse.ArgumentParser()
    a.add_argument("--port",type=int,default=1935)
    a.add_argument("--viewers",type=int,choices=range(1,17),default=6)
    a.add_argument("--seconds",type=int,default=300)
    a.add_argument("--output",type=Path,required=True)
    a.add_argument("--size",choices=PROFILES,default="320x180")
    a.add_argument("--fps",type=int,choices=range(1,61),default=10)
    a.add_argument("--publishers",type=int,choices=range(1,5),default=1)
    a.add_argument("--server-pid",type=int,help="Linux only; record RSS and fd count")
    args=a.parse_args()
    if args.publishers>args.viewers:a.error("each publisher needs a viewer")
    if args.seconds<10 or not 1<=args.port<=65535:a.error("min 10s; valid local port required")
    run(args.port,args.viewers,args.seconds,args.output,args.size,args.fps,args.publishers,args.server_pid)
