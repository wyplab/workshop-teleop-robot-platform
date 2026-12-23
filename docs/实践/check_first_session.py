"""只读核对第一章随仓库提供的单段 FLV 样本。仅使用 Python 标准库。"""
from pathlib import Path
import struct

ROOT = Path(__file__).resolve().parents[2]
SAMPLE = ROOT / "ENET/demo/records/live_robot01_20261214_205747_1115_211092827478_1.idx"


def check(condition, message):
    if not condition:
        raise ValueError(message)


def inspect(index):
    rows = [s.split() for s in index.read_text(encoding="utf-8").splitlines() if s.strip()]
    segments = [r for r in rows if r[0] == "SEGMENT"]
    check(len(segments) == 1 and segments[0][1:3] == ["0", "0"], "仅适用于从零开始的单段样本")
    keys = [tuple(map(int, r[1:])) for r in rows if r[0] == "KF"]
    data = (index.parent / segments[0][4]).read_bytes()
    check(data[:3] == b"FLV", "缺少 FLV 文件头")
    pos = int.from_bytes(data[5:9], "big") + 4  # 跳过 PreviousTagSize0
    observed, video = [], []
    while pos < len(data):
        header = data[pos:pos + 11]
        check(len(header) == 11, f"标签头不完整 {pos}")
        size = int.from_bytes(header[1:4], "big")
        ts = (header[7] << 24) | int.from_bytes(header[4:7], "big")
        end = pos + 11 + size
        check(end + 4 <= len(data), f"标签被截断 {pos}")
        check(int.from_bytes(data[end:end+4], "big") == 11 + size, f"尾部长度错误 {pos}")
        if header[0] == 9 and size >= 2:
            flags, avc_type = data[pos+11:pos+13]
            if flags & 15 == 7 and avc_type == 1:  # AVC 视频数据，排除序列头
                video.append(ts)
                if flags >> 4 == 1:
                    observed.append((0, ts, ts, pos))
        pos = end + 4
    check(observed and keys == observed, "关键帧标签时间或偏移与索引不一致")
    check(video[-1] == int(segments[0][3]), "最后视频时间与段结束时间不符")
    return len(video), video[-1], len(keys), keys[-1][-1]


if __name__ == "__main__":
    packet = struct.pack("<HH10s", 14, 6, b"robot01")
    print("示意包", packet.hex(" "))
    frames, last, count, offset = inspect(SAMPLE)
    print(f"AVC 标签={frames} 末时间={last}ms 关键帧={count} 最后关键帧偏移={offset}")
