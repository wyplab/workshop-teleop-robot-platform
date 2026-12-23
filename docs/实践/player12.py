"""Windows x64，按本机 Qt、FFmpeg 开发目录构建。临时目录自动清理。"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
from http.server import BaseHTTPRequestHandler, HTTPServer
from threading import Thread

here = Path(__file__).resolve().parent
app = here.parents[1]/"ECloudAssistant"
codec = app/"Codec"
qt = Path(os.environ.get("QT12_ROOT", "D:/SoftWare/Qt/6.12.1/msvc2022_64"))
ff = Path(os.environ.get("FF12_ROOT", "D:/SoftWare/ffmpeg-6.1"))
env = os.environ.copy()
if not env.get("VCTOOLSINSTALLDIR"):
    vswhere = Path(env["PROGRAMFILES(X86)"])/"Microsoft Visual Studio/Installer/vswhere.exe"
    vs = subprocess.check_output([vswhere,"-latest","-products","*","-requires",
        "Microsoft.VisualStudio.Component.VC.Tools.x86.x64","-property","installationPath",
        "-utf8"]).decode("utf8").strip()
    bat = Path(vs)/"VC/Auxiliary/Build/vcvars64.bat"
    if not bat.is_file():
        raise RuntimeError("请安装 MSVC x64 工具链或进入 x64 开发者终端")
    output = subprocess.check_output(f'cmd.exe /d /u /c call "{bat}" >nul && set').decode("utf-16le")
    for line in output.splitlines():
        key, sep, value = line.partition("=")
        if sep and key:
            env[key.upper()] = value
env["PATH"] = os.pathsep.join([str(qt/"bin"),str(ff/"bin"),env["PATH"]])

with tempfile.TemporaryDirectory(prefix="player12-") as work:
    shutil.copy2(qt/"bin/Qt6Core.dll",work)
    for lib in ("avformat","avcodec","avutil","swscale","swresample"):
        for dll in (ff/"bin").glob(lib+"-*.dll"):
            shutil.copy2(dll, work)
    def run(*args, timeout=90):
        subprocess.run(list(map(str,args)),cwd=work,env=env,check=True,timeout=timeout)

    source = (app/"Puller/UI/AVPlayer.cpp").read_text(encoding="utf-8-sig")
    start = source.index("void AVPlayer::videoPlay()")
    end = source.index("\nvoid AVPlayer::resizeEvent",start)
    body = source[start:end].replace("AVPlayer::videoPlay()", "Probe::videoPlay()",1)
    (Path(work)/"video12.inc").write_text(body,encoding="utf-8")
    includes = [codec,qt/"include",qt/"include/QtCore",ff/"include",Path(work)]
    files = [codec/(n+".cpp") for n in
             ("AVDEMuxer","H264_Decoder","AAC_Decoder","VideoConvert","Audio_Resampler")]
    for name in ("H264_Decoder","AAC_Decoder"):
        moc = "moc_"+name+".cpp"
        run(qt/"bin/moc.exe", *["-I"+str(p) for p in includes],codec/(name+".h"),"-o",moc)
        files.append(moc)
    run(Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64/x64/cl.exe","/nologo","/std:c++17","/EHsc","/MD","/utf-8","/Zc:__cplusplus",
        "/permissive-","/DQT_NO_DEBUG","/DNOMINMAX","/wd4996",
        *["/I"+str(p) for p in includes],here/"player12.cpp",*files,
        "/link","/OUT:player12.exe","/LIBPATH:"+str(qt/"lib"),"/LIBPATH:"+str(ff/"lib"),
        "Qt6Core.lib","avformat.lib","avcodec.lib","avutil.lib","swscale.lib","swresample.lib")
    cmd = [ff/"bin/ffmpeg.exe","-hide_banner","-loglevel","error","-f","lavfi","-i",
           "testsrc2=size=320x180:rate=25:duration=1","-c:v","libx264","-g","25","-bf","0",
           "-pix_fmt","yuv420p","video.flv"]
    run(*cmd)
    run(*cmd[:4],"-i","video.flv","-f","lavfi","-i","sine=frequency=440:sample_rate=48000:duration=1",
        "-c:v","copy","-c:a","aac","av.flv")
    run(*cmd[:4],"-i","video.flv","-frames:v","8","-c:v","copy","short.flv")
    clip = (Path(work)/"short.flv").read_bytes()
    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != "/short.flv":
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type","video/x-flv")
            self.send_header("Content-Length",str(len(clip)))
            self.end_headers()
            self.wfile.write(clip)
    with HTTPServer(("127.0.0.1",0),Handler) as server:
        worker = Thread(target=server.serve_forever,daemon=True)
        worker.start()
        try:
            env["no_proxy"] = "127.0.0.1,localhost"
            run(Path(work)/"player12.exe",f"http://127.0.0.1:{server.server_port}/short.flv",timeout=32)
        finally:
            server.shutdown()
            worker.join()
