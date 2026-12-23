"""仅对临时启动的本机 RtmpSvr 验证分发。合成负载只用于协议观察，不能解码。"""
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack


def check(ok, what):
    if not ok:
        raise RuntimeError(what)


def string(s):
    return b'\x02' + len(s).to_bytes(2, 'big') + s


def command(method, number, args):
    return string(method) + b'\x00' + struct.pack('>d', number) + args


class Peer:
    # 只支持本项目短时间戳、单字节 CSID、完整首头和压缩续头。
    def __init__(self, stack, port, role, small=False):
        self.sock = stack.enter_context(socket.socket())
        self.sock.settimeout(4)
        if small:
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        self.sock.connect(('127.0.0.1', port))
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.sendall(b'\x03'+bytes(8)+os.urandom(1528))
        hello = self.read(3073)
        check(hello[0] == 3, 'version')
        self.sock.sendall(hello[1:1537])
        self.out_size = self.in_size = 128
        self.stream = 0
        self.send(2, 1, 0, (4096).to_bytes(4, 'big'))
        self.out_size = 4096
        app = b'\x03\x00\x03app'+string(b'live')+b'\x00\x00\x09'
        self.send(3, 20, 0, command(b'connect', 1, app))
        self.until(b'NetConnection.Connect.Success')
        self.send(3, 20, 0, command(b'createStream', 2, b'\x05'))
        reply = self.until(b'_result')
        self.stream = int(struct.unpack('>d', reply[-8:])[0])
        check(self.stream > 0, 'stream id')
        self.send(3, 20, 0, command(role, 3, b'\x05'+string(b'lesson11')))
        self.until(b'NetStream.Publish.Start' if role == b'publish' else b'|RtmpSampleAccess')

    def read(self, count):
        data = bytearray()
        while len(data) < count:
            more = self.sock.recv(count-len(data))
            check(more, 'unexpected EOF')
            data.extend(more)
        return bytes(data)

    def send(self, csid, kind, ts, body):
        h = (bytes([csid])+ts.to_bytes(3, 'big')+len(body).to_bytes(3, 'big')+
             bytes([kind])+self.stream.to_bytes(4, 'little'))
        n = self.out_size
        self.sock.sendall(h+bytes([192+csid]).join(body[i:i+n] for i in range(0, len(body), n)))

    def message(self):
        h = self.read(12)
        check(2 <= h[0] < 64, 'unexpected first header')
        length = int.from_bytes(h[4:7], 'big')
        body = bytearray()
        while len(body) < length:
            if body:
                check(self.read(1)[0] == 192+h[0], 'continuation')
            body.extend(self.read(min(length-len(body), self.in_size)))
        if h[7] == 1:
            self.in_size = int.from_bytes(body, 'big')
            check(self.in_size == 60000, 'server chunk size')
        return h[7], int.from_bytes(h[1:4], 'big'), bytes(body)

    def until(self, marker):
        for _ in range(12):
            kind, _, body = self.message()
            if kind in (18, 20) and marker in body:
                return body
        raise RuntimeError(str(marker))

    def video(self, ts, expected):
        check(self.message() == (9, ts, expected), 'video mismatch at '+str(ts))


def run(stack, port, log):
    def wait(marker, count=1):
        for _ in range(300):
            if log.read_text(errors='replace').count(marker) >= count:
                return
            time.sleep(.01)
        raise RuntimeError(marker)

    wait('rtmp server listening')
    pub = Peer(stack, port, b'publish')
    wait('publish.start')
    a = Peer(stack, port, b'play')
    wait('play.start')
    meta = string(b'@setDataFrame')+string(b'onMetaData')+b'\x08\x00\x00\x00\x01'
    pub.send(6, 18, 0, meta+b'\x00\x05width\x00'+struct.pack('>d', 640)+b'\x00\x00\x09')
    kind, _, body = a.message()
    check(kind == 18 and b'onMetaData' in body, 'A metadata')
    cfg, key, delta = b'\x17\x00cfg', b'\x17\x01key', b'\x27\x01delta'
    pub.send(5, 9, 0, cfg)
    pub.send(5, 9, 40, key)
    a.video(0, cfg)
    a.video(40, key)
    b = Peer(stack, port, b'play', small=True)
    wait('play.start', 2)
    pub.send(5, 9, 80, delta)
    a.video(80, delta)
    kind, _, body = b.message()
    check(kind == 18 and b'onMetaData' in body, 'B metadata')
    b.video(0, cfg)
    pub.send(5, 9, 120, key)
    a.video(120, key)
    b.video(120, key)
    print('A video=[0,40,80,120] B video=[0,120] after metadata')
    # 两端已开门，再发配置让两端重新等待关键样本。
    for ts, body in [(160,cfg), (200,delta), (240,key)]:
        pub.send(5, 9, ts, body)
    for peer in (a,b):
        peer.video(0,cfg)
        peer.video(240,key)
    print('refresh video=[0,240] on A+B')
    # B 不再读，A 逐条核对时间和完整内容。只向本进程启动的服务发送有限数据。
    sample = delta+bytes(65536-len(delta))
    for i in range(1, 161):
        ts = 240+40*i
        pub.send(5, 9, ts, sample)
        a.video(ts, sample)
        if 'slow_consumer' in log.read_text(errors='replace'):
            break
    wait('slow_consumer')
    wait('play.stop')
    line = next(x for x in log.read_text().splitlines() if 'slow_consumer' in x)
    event = json.loads(line)
    check(event['pending_bytes']+65549 > 8*1024*1024 and event['packets'] < 500
          and event['queue_ms'] <= 2000, 'different pressure condition')
    print('checked messages', i, line)
    pub.send(5, 9, ts+40, delta)
    a.video(ts+40, delta)
    pub.sock.close()
    kind, _, body = a.message()
    check(kind == 20 and b'NetStream.Play.UnpublishNotify' in body, 'A unpublish')
    wait('publish.stop')
    check('session.destroy' not in log.read_text(), 'early destroy')
    a.sock.close()
    wait('session.destroy')
    print('A continued, notified, then session destroyed: PASS')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='lesson11-') as tmp, ExitStack() as stack:
        log = Path(tmp)/'server.log'
        with socket.socket() as s:
            s.bind(('127.0.0.1',0))
            port = s.getsockname()[1]
        env = os.environ.copy()
        env.pop('RTMP_RECORD_DIR',None)
        with log.open('wb') as out:
            p = subprocess.Popen([Path(sys.argv[1]).resolve(), '127.0.0.1', str(port)],
                                 stdout=out, stderr=subprocess.STDOUT, cwd=tmp, env=env)
        try:
            run(stack, port, log)
        except Exception:
            print(log.read_text(errors='replace')[-2000:],file=sys.stderr)
            raise
        finally:
            p.terminate()
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
