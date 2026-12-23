"""Two real FFmpeg publishers in succession; Qt must render each in a distinct session."""
from pathlib import Path
import os,sys,time,json,subprocess,uuid,argparse
from soak import end


def test(viewer,port,out,full=False):
    out.mkdir(parents=True,exist_ok=False)
    url=f"rtmp://127.0.0.1:{port}/live/probe{uuid.uuid4().hex[:10]}"
    jobs=[]
    report={"status":"FAIL","url":url,"commands":[]}
    def launch(name,cmd):
        report["commands"].append(cmd)
        env=dict(os.environ)
        if full and name=="qt":
            env["ECLOUD_LOG"]=str((out/"qt.log").resolve())
            (out/"qt.log").touch()
            name="gl-process"
        else:
            env["QT_QPA_PLATFORM"]="offscreen"
        with (out/(name+".log")).open("wb") as f:
            p=subprocess.Popen(cmd,stdin=subprocess.DEVNULL,stdout=f,stderr=subprocess.STDOUT,
                               env=env)
        jobs.append(p)
        return p
    def publish(color):
        return launch(color,["ffmpeg","-nostdin","-hide_banner","-loglevel","error",
            "-re","-f","lavfi","-i",f"color=c={color}:s=320x180:r=15",
            "-an","-vcodec","libx264","-threads","1","-preset","ultrafast","-tune","zerolatency",
            "-g","15","-f","flv",url])

    def wait(token,timeout,after=""):
        deadline=time.monotonic()+timeout
        while True:
            log=(out/"qt.log").read_text(errors="replace")
            if token in (log.split(after,1)[-1] if after else log):return log
            if qt.poll() is not None or time.monotonic()>deadline:
                raise RuntimeError(f"missing {token}: {log[-420:]}")
            time.sleep(.1)
    try:
        red=publish("red")
        time.sleep(1)
        qt=launch("qt",[str(viewer.resolve())]+(["--check-gl",url] if full else [url,"--probe"]))
        wait("RENDER RED",18)
        if red.poll() is not None:raise RuntimeError("publisher terminated before interruption")
        end(red)
        wait("display_stalled" if full else "OFFLINE",10,"RENDER RED")
        blue=publish("blue")
        log=wait("QT RECOVERY PASS",14)
        if not log.index("RENDER RED")<log.index("display_stalled" if full else "OFFLINE",log.index("RENDER RED"))<log.index("RENDER BLUE"):
            raise RuntimeError("invalid recovery order")
        if qt.wait(timeout=6)!=0 or blue.poll() is not None:raise RuntimeError("unclean exit")
        print(log)
        report.update(status="PASS",qt_output=log.splitlines())
    except Exception as ex:
        report["error"]=str(ex)
        raise
    finally:
        for p in reversed(jobs):end(p)
        (out/"summary.json").write_text(json.dumps(report,indent=2),encoding="utf8")


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--viewer",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--port",type=int,default=1935)
    parser.add_argument("--full",action="store_true")
    a=parser.parse_args()
    test(a.viewer,a.port,a.output,a.full)
