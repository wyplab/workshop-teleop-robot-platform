"""Export a verified MJPEG event clip from the offline R3 MediaTrace index."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from verify_shared import PINS, U8

ROOT = Path(__file__).resolve().parent


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def lookup(db, key):
    con = sqlite3.connect(db.resolve().as_uri() + "?mode=ro", uri=True)
    try:
        rows = con.execute("""
            SELECT capture_ms, residual_ms, first_ordinal, last_ordinal FROM media_window
            WHERE task=? AND event=? AND business_ms=?
        """, key).fetchmany(2)
        require(len(rows) == 1, "no unique event")
        require(all(type(n) is int for n in rows[0]), "invalid window")
        sources = dict(con.execute("SELECT path,sha256 FROM source WHERE path LIKE 'mediatrace/%'"))
        return rows[0], sources
    finally:
        con.close()


def verify_media(folder, sources, key, row):
    # Only the three pinned U8 files belong to this recording. No timestamp
    # search across unrelated sessions and no paths taken from database rows.
    for name in ("manifest.tsv", "events.tsv", "source.avi"):
        relative = "mediatrace/" + name
        require(sources.get(relative) == PINS[relative] == sha(folder/name),
                "source mismatch: " + name)
    task, event, ms = key
    events = list(csv.reader((folder/"events.tsv").read_text().splitlines(), delimiter="\t"))
    require(events.count([task, event, str(ms)]) == 1, "event not in source")
    rows = list(csv.reader((folder/"manifest.tsv").read_text().splitlines(), delimiter="\t"))
    require(rows[0] == ["fps", "10"] and rows[1][0] == "sync_business_ms", "unsupported clock")
    predicted = ms - int(rows[1][1])
    captures = [int(r[2]) for r in rows[2:] if r[0] == "frame"]
    # Ordinal is the file position. Manifest frame numbers include gaps.
    indices = [i for i,t in enumerate(captures) if abs(t-predicted) <= 500]
    require(indices and row[0] == predicted and (indices[0], indices[-1]) == row[2:],
            "window mismatch")
    nearest = min(indices, key=lambda i: abs(captures[i]-predicted))
    require(captures[nearest]-predicted == row[1], "clock residual mismatch")
    return nearest-row[2]


def ffmpeg(*args):
    p = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-xerror", *map(str, args)],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
    if p.returncode:
        raise RuntimeError(p.stderr.decode("utf-8", "replace")[:400] or "FFmpeg failed")
    return p.stdout


def frames(path):
    data = ffmpeg("-i", path, "-map", "0:v:0", "-f", "framehash", "-hash", "sha256", "-")
    return [line.split(",")[-1].strip() for line in data.decode("ascii").splitlines()
            if line and not line.startswith("#")]


def validate(expected, actual, count):
    require(len(expected) == count and expected == actual, "decoded frame mismatch")


def export(bundle, media, key, out):
    require(not out.exists(), "output exists")
    require(not out.is_relative_to(media) and not out.is_relative_to(bundle), "output inside evidence")
    summary = json.loads((bundle/"summary.json").read_bytes())
    db = bundle/"shared.sqlite3"
    require(summary["status"] == "PASS" and summary["input_root"] == U8 and
            summary["db_sha256"] == sha(db), "invalid R3 bundle")
    row, sources = lookup(db, key)
    offset = verify_media(media, sources, key, row)
    first, last = row[2:]
    n = last-first+1
    source = media/"source.avi"
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent, prefix=".clip-") as temp:
        clip = Path(temp)/"clip.avi"
        # Only this pinned all-intra 10 fps AVI can be sought this way.
        ffmpeg("-ss", f"{first/10:.1f}", "-i", source, "-map", "0:v:0",
               "-c:v", "copy", "-frames:v", n, clip)
        decoded = frames(clip)
        validate(frames(source)[first:last+1], decoded, n)
        report = dict(task=key[0], event=key[1], business_ms=key[2], capture_ms=row[0],
                      residual_ms=row[1], first_ordinal=first, last_ordinal=last,
                      event_frame_in_clip=offset, decoded_frames=n, decoded_sha256=decoded,
                      source_sha256=sources["mediatrace/source.avi"], db_sha256=summary["db_sha256"],
                      clip_sha256=sha(clip), scope="U8 MediaTrace offline only")
        (Path(temp)/"clip.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        out.mkdir(exist_ok=False)
        for name in ("clip.avi", "clip.json"):
            (Path(temp)/name).rename(out/name)
    print(f"CLIP PASS {key[1]} ordinals={first}..{last} decoded_match={n}/{n}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workspace", type=Path, default=ROOT.parent/"企业级项目研发工作台")
    parser.add_argument("--bundle", type=Path, help="R3 verify_shared.py output directory")
    parser.add_argument("--task", required=True)
    parser.add_argument("--event", required=True)
    parser.add_argument("--ms", required=True, type=int)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    bundle = args.bundle or args.workspace/"工程治理/证据/teleop-r3-20261213/release"
    try:
        export(bundle.resolve(), (args.workspace/U8/"mediatrace").resolve(),
               (args.task, args.event, args.ms), args.out.resolve())
    except (OSError, RuntimeError, ValueError, KeyError, sqlite3.Error, OverflowError,
            subprocess.TimeoutExpired) as e:
        print("REJECT:", e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
