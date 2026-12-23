"""Offline teaching fixtures only. No devices, external bundles or permanent output."""
import json
from pathlib import Path
import sqlite3
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
import event_clip as clip
from ops.journal import Journal, import_robot, locate, recover


def check(condition, detail):
    if not condition:
        raise AssertionError(detail)


def reject(reason, fn, *args):
    try:
        fn(*args)
    except ValueError as exc:
        check(reason in str(exc), str(exc))
        print("expected rejection:", exc)
    else:
        raise AssertionError(reason)


def journal_lab(tmp):
    log = ROOT / "ENET/demo/logs/robot.log"
    idx = ROOT / "ENET/build-media/validation/live_robot01_20261214_203136_423_107071600279_1.idx"
    db = tmp / "history.db"
    count = import_robot(log, db)
    j = Journal(db)
    try:
        entry = j.db.execute("SELECT id,sequence,payload FROM observations "
                             "WHERE json_extract(payload,'$.reason')='CTRL_LOST' ORDER BY id LIMIT 1").fetchone()
        print("snapshot rows:", count, "first CTRL_LOST (id,line,cmd):",
              (entry[0], entry[1], json.loads(entry[2])["last_cmd_seq"]) if entry else None)
    finally:
        j.close()
    for t in (1960, 2000, 3650, 3960):
        path, seek, pos = locate(idx, t)
        print(t, path.name[-10:], seek, pos)
    reject("missing or ambiguous", locate, idx, 1980)
    path, seek, pos = locate(idx, 3650)
    check((seek, pos) == (1000, 80365), "changed validation recording")
    raw = path.read_bytes()
    print("tag:", raw[pos:pos+13].hex(" "), "size:", int.from_bytes(raw[pos+1:pos+4], "big"))
    # Deliberate counterexample using a fictitious device and a disposable database.
    j = Journal(tmp / "counterexample.db")
    try:
        eid = j.save(dict(device="unrelated", seat="lab", generation=1, sequence=1, online=True))
        result = j.bind(eid, idx, 3650)
        check(result == j.clip(eid) and result["offset"] == pos, "lookup drift")
        print("counterexample: unrelated device accepted", result["play"][:3])
        copy = tmp / "copy.flv"
        copy.write_bytes(raw[:-7])
        local = recover(copy)
        check(locate(local, 1650) == (copy, seek, pos), "recovery drift")
        compare_content(j, local, copy, pos)
        copy.write_bytes(raw[:pos+10])
        reject("invalid AVC", locate, local, 1650)
    finally:
        j.close()


def clip_lab(tmp):
    # Synthetic inputs and pins exist only inside this exercise. Never publish the report.
    bundle, media, out = (tmp / x for x in ("fixture", "media", "preview"))
    bundle.mkdir()
    media.mkdir()
    key = ("lab", "SYNTHETIC", 902500)
    (media / "events.tsv").write_text("lab\tSYNTHETIC\t902500\n", encoding="ascii")
    lines = ["fps\t10", "sync_business_ms\t900000"]
    for i in range(41):
        number = i + int(i >= 22)
        lines.append(f"frame\t{number}\t{100*number-4 if number else 0}")
    # First capture in [2000,3000] must be ordinal 20.
    lines[22] = "frame\t20\t2000"
    (media / "manifest.tsv").write_text("\n".join(lines)+"\n", encoding="ascii")
    clip.ffmpeg("-f", "lavfi", "-i", "testsrc2=size=160x90:rate=10", "-frames:v", 41,
                "-c:v", "mjpeg", "-threads", 1, media / "source.avi")
    pins = {"mediatrace/"+f.name: clip.sha(f) for f in media.iterdir()}
    db = bundle / "shared.sqlite3"
    conn = sqlite3.connect(db)
    try:
        with conn:
            conn.execute("CREATE TABLE source(path PRIMARY KEY,sha256)")
            conn.executemany("INSERT INTO source VALUES(?,?)", pins.items())
            conn.execute("CREATE TABLE media_window(task,event,business_ms,capture_ms,"
                         "residual_ms,first_ordinal,last_ordinal)")
            conn.execute("INSERT INTO media_window VALUES(?,?,?,?,?,?,?)", (*key,2500,-4,20,29))
    finally:
        conn.close()
    with patch.object(clip, "U8", "SYNTHETIC"), patch.object(clip, "PINS", pins):
        (bundle / "summary.json").write_text(json.dumps(dict(status="PASS", input_root="SYNTHETIC",
                                                            db_sha256=clip.sha(db))), encoding="ascii")
        reject("no unique", clip.export, bundle, media, (*key[:2],902501), out)
        reject("window mismatch", clip.verify_media, media, pins, key, (2500,-4,21,29))
        reject("clock residual", clip.verify_media, media, pins, key, (2500,4,20,29))
        reject("decoded frame mismatch", clip.validate, ["a","b"], ["b","a"], 2)
        check(not out.exists(), "failed export published")
        clip.export(bundle, media, key, out)
        report = json.loads((out/"clip.json").read_bytes())
        check(report["event_frame_in_clip"] == 4 and report["decoded_frames"] == 10, "bad clip")
        check(report["clip_sha256"] == clip.sha(out/"clip.avi"), "bad digest")
        reject("output exists", clip.export, bundle, media, key, out)
        (media/"source.avi").write_bytes(b"foreign")
        reject("source mismatch", clip.export, bundle, media, key, tmp/"other")


def compare_content(j, local, copy, pos):
    # Disposable copy only. Do not play or export the modified sample.
    eid = j.save(dict(device="lab", seat="lab", generation=1, sequence=2, online=True))
    before = j.bind(eid, local, 1650)
    digest = clip.sha(copy)
    data = bytearray(copy.read_bytes())
    size = int.from_bytes(data[pos+1:pos+4], "big")
    check(size > 5 and pos+11+size+4 <= len(data), "fixture tag too short")
    data[pos+11+size-1] ^= 1
    copy.write_bytes(data)
    check(clip.sha(copy) != digest and j.clip(eid) == before, "content comparison changed")
    print("counterexample: different content digest, identical clip lookup")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="lesson15-") as folder:
        journal_lab(Path(folder))
        clip_lab(Path(folder))
    print("LESSON 15 PASS | local snapshot + synthetic MJPEG only")
