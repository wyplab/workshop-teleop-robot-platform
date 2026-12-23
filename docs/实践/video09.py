"""默认离线验证。--ros BIN 仅限与实体设备隔离的环境，复用第八章运动与相机测试。"""
from pathlib import Path
import argparse
import os
import tempfile


def check(ok, label):
    if not ok:
        raise ValueError(label)


def pixels():
    import cv2
    import numpy as np
    bgr = np.zeros((2, 4, 3), dtype=np.uint8)
    bgr[:, :2, 2] = 255
    bgr[:, 2:, 0] = 255
    raw = cv2.cvtColor(bgr, cv2.COLOR_BGR2YUV_I420).reshape(-1)
    print("I420", raw.tolist())
    expected = [82,82,41,41]*2 + [90,240,240,110]
    check(np.max(np.abs(raw.astype(int)-expected)) <= 1, "I420")
    # 教学用行距 8，补齐区域用哨兵标记。
    dst = bytearray([255] * 16)
    for row in range(2):
        dst[row*8:row*8+4] = raw[row*4:row*4+4].tobytes()
    check(dst == (raw[:4].tobytes()+b'\xff'*4)*2, "stride")
    bgr[:, 2:] = 0
    chroma = cv2.cvtColor(bgr, cv2.COLOR_BGR2YUV_I420).reshape(-1)[8:]
    check(np.max(np.abs(chroma.astype(int)-[90,128,240,128])) <= 1, "I420 order")
    print("red/black chroma", chroma.tolist())
    idx = 0
    pts = []
    for ms in (0, 39, 205, 207):
        tick = max(idx, (ms+20)//40)
        pts.append(tick)
        idx = tick+1
    check(pts == [0,1,5,6], "time base")
    print("PTS", pts, "DTS_ms if no reorder", [40*i for i in pts])


def nals(data, width):
    pos = 0
    while pos < len(data):
        check(pos+width <= len(data), "short length")
        size = int.from_bytes(data[pos:pos+width], "big")
        pos += width
        check(0 < size <= len(data)-pos, "bad NAL length")
        yield data[pos] & 31
        pos += size


def inspect(path):
    # 只处理本项目单路 AVC 的短 FLV 样本，非通用解复用器。
    data = path.read_bytes()
    check(data[:3] == b"FLV", "signature")
    pos = int.from_bytes(data[5:9], "big")+4
    times, keys, width = [], [], None
    while pos < len(data):
        h = data[pos:pos+11]
        check(len(h)==11, "tag header")
        size = int.from_bytes(h[1:4], "big")
        stamp = int.from_bytes(h[4:7], "big") + (h[7]<<24)
        body = data[pos+11:pos+11+size]
        pos += 11+size+4
        check(pos<=len(data) and int.from_bytes(data[pos-4:pos],"big")==11+size, "tag size")
        if h[0]!=9:
            continue
        check(len(body)>=5 and body[0]&15==7, "AVC")
        payload = body[5:]
        if body[1]==0:
            check(len(payload)>=7 and payload[0]==1, "avcC")
            width = (payload[4]&3)+1
            check(width==4 and payload[5]&31==1, "expected one SPS")
            end = 6+2+int.from_bytes(payload[6:8],"big")
            check(list(nals(payload[6:end],2))==[7], "SPS")
            check(end<len(payload) and payload[end]==1, "PPS count")
            check(list(nals(payload[end+1:],2))==[8], "PPS")
            print("SPS/PPS bytes", end-8, len(payload)-end-3, "length width", width)
        elif body[1]==1:
            check(width and body[2:5]==bytes(3), "configuration or CTS")
            types = list(nals(payload,width))
            check(1 in types or 5 in types, "no slice")
            check((body[0]>>4==1)==(5 in types), "key flag")
            if 5 in types:
                keys.append(len(times))
            if not times:
                print("first NAL types", types)
            times.append(stamp)
    print("frames", len(times), "IDR indices", keys, "first ms", times[:8],
          "delta ms", sorted(set(b-a for a,b in zip(times,times[1:]))))
    check(len(keys)>=2 and keys[0]==0 and len(times)-keys[-1]<=25, "IDR coverage")
    check(all(b-a<=25 for a,b in zip(keys,keys[1:])), "GOP")
    check(all(b>a and (b-a)%40==0 for a,b in zip(times,times[1:])), "DTS grid")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ros", type=Path)
    args = parser.parse_args()
    if args.ros:
        import ros08_probe as probe
        with tempfile.TemporaryDirectory(prefix="lesson09-") as tmp:
            folder = Path(tmp)
            (folder/"video").mkdir()
            os.environ["ROS_LOG_DIR"] = str(folder/"logs")
            probe.rclpy.init(args=[])
            try:
                probe.exercise(args.ros.resolve(), folder)
                inspect(max(folder.rglob("*.flv"), key=lambda p:p.stat().st_size))
            finally:
                probe.rclpy.shutdown()
    pixels()
    check(list(nals(bytes.fromhex("000265ab000141"),2))==[5,1], "NAL")
    for bad in ("00","0000","000265"):
        try:
            list(nals(bytes.fromhex(bad),2))
        except ValueError:
            continue
        raise AssertionError(bad)
    print("VIDEO09 PASS", "ROS+offline" if args.ros else "offline")


if __name__ == "__main__":
    main()
