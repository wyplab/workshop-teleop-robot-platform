"""第八章：仅在本机临时 ROS 命名空间内验证当前构建。参数为构建的 bin 目录。"""
import math
import os
import secrets
import socket
import struct
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

# 进程内独立域、随机命名空间和回环信令。不接受外部地址或设备码。
os.environ.update(ROS_DOMAIN_ID=str(100 + secrets.randbelow(20)),
                  ROS_AUTOMATIC_DISCOVERY_RANGE="LOCALHOST", ROS_STATIC_PEERS="",
                  TELEOP_SIM_HANDOFF="0", OPENBLAS_NUM_THREADS="1")
for key in ("ROS_DISCOVERY_SERVER", "ROS_LOCALHOST_ONLY", "RTMP_RECORD_DIR"):
    os.environ.pop(key, None)
import cv2
import rclpy
from rclpy.qos import qos_profile_sensor_data
from geometry_msgs.msg import Twist
from sensor_msgs.msg import Image

HOST = "127.0.0.1"
NS = "/lesson08_" + secrets.token_hex(6)


def require(ok, msg):
    if not ok:
        raise RuntimeError(msg)


def port():
    with socket.socket() as s:
        s.bind((HOST, 0))
        return s.getsockname()[1]


def stop(p):
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(5)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()


def request(s, cmd, name):
    s.sendall(struct.pack("<HH10s", 14, cmd, name))


def exact(s, n):
    data = bytearray()
    while len(data) < n:
        part = s.recv(n - len(data))
        require(part, "信令连接已关闭")
        data.extend(part)
    return data


def reply(s, wanted):
    end = time.monotonic() + 4
    while time.monotonic() < end:
        size, cmd = struct.unpack("<HH", exact(s, 4))
        require(size >= 4, "错误帧长")
        body = exact(s, size - 4)
        if cmd == wanted:
            require(struct.unpack_from("<i", body)[0] == 0, "命令失败 " + str(cmd))
            return body[4:]
    raise RuntimeError("未收到应答 " + str(wanted))


def exercise(root, folder, frozen=False):
    sig, media = port(), port()
    require(sig != media, "请重试临时端口")
    url = f"rtmp://{HOST}:{media}/live"
    with ExitStack() as stack:
        def launch(name, *args):
            log = stack.enter_context((folder / (name + ".log")).open("wb"))
            proc = subprocess.Popen([root / name, *args], cwd=folder, stdout=log,
                                    stderr=subprocess.STDOUT)
            stack.callback(stop, proc)
            return proc

        def ready(proc, path, marker):
            until = time.monotonic() + 10
            while time.monotonic() < until:
                require(proc.poll() is None, path + " 已退出")
                if marker in (folder / (path + ".log")).read_bytes():
                    return
                time.sleep(.05)
            raise RuntimeError(path + " 未就绪")

        media_proc = launch("RtmpSvr", HOST, str(media), "--record-dir", str(folder / "video"))
        sig_proc = launch("SigSvr", HOST, str(sig), url)
        ready(sig_proc, "SigSvr", b"listening")
        ready(media_proc, "RtmpSvr", b"listening")
        node = rclpy.create_node("probe", namespace=NS)
        stack.callback(node.destroy_node)
        pub = node.create_publisher(Image, "camera/image_raw", qos_profile_sensor_data)
        base, head = [], []
        node.create_subscription(Twist, "cmd_vel", lambda m: base.append((m.linear.x,m.angular.z)), 20)
        node.create_subscription(Twist, "gimbal/cmd_vel", lambda m: head.append((m.angular.z,m.angular.y)), 20)
        robot = launch("RosRobot", "--ros-args", "-r", "__ns:=" + NS, "-p", "device_code:=ros01",
                       "-p", "sig_ip:=" + HOST, "-p", "sig_port:=" + str(sig))
        until = time.monotonic() + 10
        while not (base and head and pub.get_subscription_count()):
            require(time.monotonic() < until and robot.poll() is None, "ROS 发现失败")
            rclpy.spin_once(node, timeout_sec=.03)
        require(base[-1] == head[-1] == (0.,0.), "未建流时两路应为零")
        ready(sig_proc, "SigSvr", b"Join code=ros01")
        s = stack.enter_context(socket.create_connection((HOST,sig), timeout=4))
        request(s, 5, b"viewer08")
        reply(s, 5)
        request(s, 6, b"ros01")
        addr = reply(s, 8).split(b"\0")[0].decode()
        require(addr == url + "/ros01", "播放地址不匹配")
        msg = Image(height=180, width=320, encoding="bgr8", step=960)
        msg.data = (bytes([0,0,240])*160 + bytes([240,0,0])*160)*180
        seq = 0
        if frozen:
            # Teaching counterexample: a driver resends the same old capture.
            msg.header.stamp = node.get_clock().now().to_msg()
            msg.header.stamp.sec -= 30

        def drive(seconds, video):
            nonlocal seq
            deadline = time.monotonic() + seconds
            next_send = time.monotonic()
            while time.monotonic() < deadline:
                rclpy.spin_once(node, timeout_sec=.002)
                now = time.monotonic()
                if now < next_send:
                    continue
                next_send = now + .02
                require(node.count_subscribers(NS+"/cmd_vel") == 1 and
                        node.count_subscribers(NS+"/gimbal/cmd_vel") == 1, "出现非预期订阅者")
                if video and seq % 4 == 0:
                    if not frozen:
                        msg.header.stamp = node.get_clock().now().to_msg()
                    pub.publish(msg)
                for cmd, x, y in ((15,.2,-.1),(16,10.,-5.)):
                    seq += 1
                    s.sendall(struct.pack("<HHIQff",24,cmd,seq,int(now*1000),x,y))

        drive(3, True)
        def close(pair, a, b):
            return abs(pair[0]-a)<1e-5 and abs(pair[1]-b)<1e-5
        require(close(base[-1],.2,-.1) and close(head[-1],math.radians(10),math.radians(-5)),
                "未观察到预期速度")
        print("ROS active base=(%.3f,%.3f) gimbal=(%.6f,%.6f)" % (*base[-1], *head[-1]))
        if frozen:
            age = node.get_clock().now().nanoseconds/1e9 - (msg.header.stamp.sec + msg.header.stamp.nanosec/1e9)
            require(age >= 30, "旧时间戳未保留")
            print(f"REPEATED image stamp age={age:.2f}s, nonzero Twist observed")
        base.clear()
        head.clear()
        drive(2, False)
        require(len(base)>=5 and len(head)>=5 and all(x==(0.,0.) for x in base[-5:]+head[-5:]),
                "停止图像后两路未持续归零")
        require(robot.poll() is None, "节点异常退出")
        print("ROS camera gap: last 5 samples per channel zero")
        # 只读到第一次视频锁存。若随后停止发包，可能另触发命令超时。
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            size, cmd = struct.unpack("<HH", exact(s, 4))
            require(size >= 4, "错误遥测长度")
            body = exact(s, size - 4)
            if cmd == 18 and size == 40 and body[16:18] == bytes([1, 4]):
                print("TELEMETRY estop=1 reason=4 VIDEO_LOST")
                break
        else:
            raise RuntimeError("未收到视频锁存遥测")
        if frozen:
            frozen = False
            msg.data = (bytes([240,0,0])*160 + bytes([0,0,240])*160)*180
            base.clear()
            head.clear()
            drive(2, True)
            require(len(base)>=5 and len(head)>=5 and all(x==(0.,0.) for x in base+head),
                    "恢复图像后未显式解除，输出却非零或无足够样本")
            print("RESUME no release, all observed Twist zero",len(base),len(head))
            resumed = True
        else:
            resumed = False
    videos = list(folder.rglob("*.flv"))
    require(videos, "没有录制文件")
    cap = cv2.VideoCapture(str(max(videos, key=lambda f:f.stat().st_size)))
    try:
        ok, frame = cap.read()
        require(ok and frame.shape[:2] == (360,640), "解码或尺寸不符")
        left, right = frame[180,160], frame[180,480]
        require(int(left[2])-int(left[0])>100 and int(right[0])-int(right[2])>100,
                "颜色标记不符")
        print("MEDIA 640x360 red/blue PASS")
        if resumed:
            found = 0
            while True:
                ok, frame = cap.read()
                if not ok:
                    break
                left, right = frame[180,160], frame[180,480]
                if int(left[0])-int(left[2])>100 and int(right[2])-int(right[0])>100:
                    found += 1
            require(found>=5, "未解码到足够的恢复后蓝红图")
            print("MEDIA resumed blue/red frames",found)
    finally:
        cap.release()


if __name__ == "__main__":
    binaries = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="lesson08-") as tmp:
        folder = Path(tmp)
        (folder / "video").mkdir()
        os.environ["ROS_LOG_DIR"] = str(folder / "logs")
        rclpy.init(args=[])
        try:
            exercise(binaries, folder, frozen="--frozen" in sys.argv[2:])
        except Exception:
            for log in folder.glob("*.log"):
                print(log.name, log.read_text(errors="replace")[-900:], file=sys.stderr)
            raise
        finally:
            rclpy.shutdown()
    print("LESSON08 ROS PASS")
