"""Synthetic same-host, pre-encode to decoded luma. Excludes camera and display."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import threading
import time
import uuid
from soak import end

WIDTH,HEIGHT=320,180


def pattern(i):
    # Each cell is 10 pixels wide: frame number and its complement.
    word=(i<<16)|(i^65535)
    row=b"".join(bytes([230 if word>>b&1 else 24])*10 for b in range(31,-1,-1))
    return row*HEIGHT


def parse(frame):
    word=0
    for x in range(5,WIDTH,10):
        word=(word<<1)|int(frame[90*WIDTH+x]>128)
    return word>>16 if (word>>16)^(word&65535)==65535 else None


def quantiles(values):
    ordered=sorted(values)
    return {f"p{p}":round(ordered[math.ceil(p*len(values)/100)-1],2) for p in [50,95,99]}


def run(folder,port,seconds):
    folder.mkdir(parents=True,exist_ok=False)
    url=f"rtmp://127.0.0.1:{port}/live/clock{uuid.uuid4().hex[:9]}"
    ff=["ffmpeg","-nostdin","-v","error"]
    sent={}
    hits=[]
    stop=threading.Event()
    jobs=[]
    report=dict(status="FAIL",clock_resolution_s=time.get_clock_info("perf_counter").resolution,scope="generated luma through RTMP to decoded luma; single host",url=url)
    def produce():
        for i in range(1,seconds*20+1):
            if stop.is_set():break
            body=pattern(i)
            sent[i]=time.perf_counter_ns()
            try:pub.stdin.write(body)
            except (BrokenPipeError,OSError):return
            stop.wait(max(0,.050-(time.perf_counter_ns()-sent[i])/1e9))
    def consume():
        last=0
        while not stop.is_set():
            raw=sub.stdout.read(WIDTH*HEIGHT)
            now=time.perf_counter_ns()
            if len(raw)!=WIDTH*HEIGHT:break
            n=parse(raw)
            if n in sent and n>last:
                hits.append((n,round((now-sent[n])/1e6,3)))
                last=n
    with (folder/"ffmpeg.log").open("wb") as log:
        try:
            pub=subprocess.Popen(ff+["-f","rawvideo","-pixel_format","gray","-video_size","320x180",
                 "-framerate","20","-i","pipe:0","-an","-pix_fmt","yuv420p","-c:v","libx264",
                 "-preset","ultrafast","-tune","zerolatency","-g","10","-threads","1","-f","flv",url],
                 stdin=subprocess.PIPE,stderr=log)
            jobs.append(pub)
            start=time.perf_counter()
            writer=threading.Thread(target=produce,daemon=True)
            writer.start()
            time.sleep(2)
            sub=subprocess.Popen(ff+["-rw_timeout","5000000","-analyzeduration","250000",
                 "-probesize","32000","-threads","1","-i",url,"-fps_mode","passthrough",
                 "-f","rawvideo","-pix_fmt","gray","-threads","1","pipe:1"],stdout=subprocess.PIPE,stderr=log)
            jobs.append(sub)
            reader=threading.Thread(target=consume,daemon=True)
            reader.start()
            writer.join(seconds+12)
            if writer.is_alive() or any(j.poll() is not None for j in jobs):raise RuntimeError("stream interrupted")
            if len(hits)<(seconds-5)*10:raise RuntimeError("insufficient verified clock samples")
            report["status"]="PASS"
        finally:
            stop.set()
            for job in reversed(jobs):end(job)
            for thread in [locals().get("writer"),locals().get("reader")]:
                if thread:thread.join(3)
            report["samples"]=len(hits)
            if hits:
                report["ms"]=quantiles([ms for _,ms in hits])
                report["max_ms"]=max(x[1] for x in hits)
                report["elapsed_s"]=round(time.perf_counter()-start,3)
            (folder/"frames.json").write_text(json.dumps(hits))
            (folder/"summary.json").write_text(json.dumps(report,indent=2))
    print(json.dumps(report))


if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("--port",type=int,default=1935)
    p.add_argument("--seconds",type=int,default=20)
    p.add_argument("--output",type=Path,required=True)
    args=p.parse_args()
    if not 10<=args.seconds<=300 or not 0<args.port<=65535:p.error("10..300s, valid port required")
    run(args.output,args.port,args.seconds)
