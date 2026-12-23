"""Recalculate the two lesson reports. Does not start a server."""
from pathlib import Path
import json
import math
import sys

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "ops"))
from latency import parse, pattern, quantiles


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def read(path):
    return json.loads(path.read_bytes())


def audit(clock, frames, fan):
    rows = read(frames)
    c, f = read(clock), read(fan)
    require(c["samples"] == len(rows) > 0 and c["status"] == "PASS", "sample count")
    ids, ms = zip(*rows)
    require(all(a < b for a,b in zip(ids,ids[1:])), "non-increasing ids")
    require(all(math.isfinite(x) and x >= 0 for x in ms), "invalid time")
    ordered = sorted(ms)
    ranks = [(len(ms)*p+99)//100 for p in (50,95,99)]
    result = {f"p{p}": round(ordered[i-1],2) for p,i in zip((50,95,99),ranks)}
    require(result == c["ms"] == quantiles(ms) and max(ms)==c["max_ms"], "quantiles")
    print("ids, internal gaps, ranks, ms, max:", ids[0], ids[-1], ids[-1]-ids[0]+1-len(ids), ranks, result, max(ms))
    if len(ms)>10:
        print("sensitivity only: drop first 10 matches", quantiles(ms[10:]))
    samples = f["samples"]
    require(f["closed"] and f["status"]=="PASS" and len(samples)>=2, "incomplete run")
    require(all(len(row)==f["viewers"] for _,row in samples), "viewer count")
    for (t,a),(u,b) in zip(samples,samples[1:]):
        require(u>t and all(y>=x for x,y in zip(a,b)), "counter regression")
        if u-t >= 4:
            require(all(y>x for x,y in zip(a,b)), "stall")
    delta = [b-a for a,b in zip(samples[0][1],samples[-1][1])]
    limit = math.ceil(.90*f["requested_seconds"]*f["fps"])
    require(delta==f["frames"] and min(delta)>=limit, "throughput")
    print("frame deltas, minimum, approximate fps:", delta,limit,[round(x/f["elapsed_s"],2) for x in delta])


if __name__=="__main__":
    folder = Path(__file__).with_name("样本16")
    if len(sys.argv) not in (1,4):
        raise SystemExit("audit16.py [clock-summary frames fan-summary]")
    for i in (1,42,6000,65535):
        require(parse(pattern(i)) == i, "roundtrip")
    frame = bytearray(pattern(42))
    frame[90*320+5] ^= 255
    require(parse(frame) is None, "one bit")
    frame[90*320+165] ^= 255
    require(parse(frame) == (42 ^ 32768), "paired error")
    print("paired error passes complement check:", parse(frame))
    audit(*map(Path,sys.argv[1:])) if len(sys.argv)==4 else audit(folder/"clock.json",folder/"frames.json",folder/"fan.json")
