"""仅用于第十四章自产的 3 段纯视频样本。Windows x64，临时编译和验算。"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import sys
import json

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

with tempfile.TemporaryDirectory(prefix="record14-") as work:
    shutil.copy2(qt/"bin/Qt6Core.dll",work)
    for lib in ("avformat","avcodec","avutil","swscale","swresample"):
        for dll in (ff/"bin").glob(lib+"-*.dll"):
            shutil.copy2(dll, work)
    def run(*args, timeout=90):
        subprocess.run(list(map(str,args)),cwd=work,env=env,check=True,timeout=timeout)

    includes = [codec,qt/"include",qt/"include/QtCore",ff/"include",Path(work)]
    files = [codec/(n+".cpp") for n in
             ("AVDEMuxer","H264_Decoder","AAC_Decoder","VideoConvert","Audio_Resampler")]
    for name in ("H264_Decoder","AAC_Decoder"):
        moc = "moc_"+name+".cpp"
        run(qt/"bin/moc.exe", *["-I"+str(p) for p in includes],codec/(name+".h"),"-o",moc)
        files.append(moc)
    run(Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64/x64/cl.exe","/nologo","/std:c++17","/EHsc","/MD","/utf-8","/Zc:__cplusplus",
        "/permissive-","/DQT_NO_DEBUG","/DNOMINMAX","/wd4996",
        *["/I"+str(p) for p in includes],here/"record14.cpp",*files,
        "/link","/OUT:record14.exe","/LIBPATH:"+str(qt/"lib"),"/LIBPATH:"+str(ff/"lib"),
        "Qt6Core.lib","avformat.lib","avcodec.lib","avutil.lib","swscale.lib","swresample.lib")
    idx = Path(sys.argv[1]).resolve()
    rows = [s.split() for s in idx.read_text(encoding="utf8").splitlines() if s.strip()]
    segments = [r for r in rows if r[0]=="SEGMENT"]
    keys = [list(map(int,r[1:])) for r in rows if r[0]=="KF"]
    assert [(int(r[1]),int(r[2]),int(r[3])) for r in segments]==[(0,0,1900),(1,2000,3900),(2,4000,5500)]
    assert [k[1] for k in keys]==list(range(0,6000,1000))
    shutil.copy2(idx,Path(work)/"sample.idx")
    def inspect(name,count):
        res = subprocess.check_output([ff/"bin/ffprobe.exe","-v","error","-select_streams","v:0",
            "-show_entries","packet=flags,dts_time","-of","json",name],cwd=work,env=env)
        packets=json.loads(res)["packets"]
        assert len(packets)==count and "K" in packets[0]["flags"]
        assert all(abs(float(p["dts_time"])-i/10)<1e-5 for i,p in enumerate(packets))
        run(ff/"bin/ffmpeg.exe","-v","error","-xerror","-i",name,"-f","null","-")
        print(name,count,"packets, decode OK",flush=True)

    for i,(_,_,start,_,name) in enumerate(segments):
        assert Path(name).name==name
        shutil.copy2(idx.parent/name,work)
        if i==0: shutil.copy2(idx.parent/name,Path(work)/"source.flv")
        inspect(name,[20,20,16][i])
        data=Path(work,name).read_bytes()
        pos=13
        tags=[]
        while pos<len(data):
            size=int.from_bytes(data[pos+1:pos+4],"big")
            ts=int.from_bytes(data[pos+7:pos+8]+data[pos+4:pos+7],"big")
            end=pos+11+size
            assert int.from_bytes(data[end:end+4],"big")==11+size
            if data[pos]==9:
                kind=data[pos+12]
                tags.append(kind)
                if data[pos+11:pos+13]==b"\x17\x01":
                    assert keys.pop(0)==[i,int(start)+ts,ts,pos]
            pos=end+4
        assert pos==len(data) and tags[0]==0 and tags[1]==1
        print("AVCPacketType counts", {k:tags.count(k) for k in set(tags)},flush=True)
    assert not keys
    run(Path(work)/"record14.exe",timeout=60)
    inspect("copy.mp4",20)
    # 观察当前版本跨段再录的时间轴，不把异常时间戳定义为未来的通过标准。
    raw = subprocess.check_output([ff/"bin/ffprobe.exe","-v","error","-select_streams","v:0",
            "-show_entries","packet=dts_time","-of","json","across.flv"],cwd=work,env=env)
    times = [round(float(p["dts_time"])*1000) for p in json.loads(raw)["packets"]]
    print("across.flv count, boundary_ms, last_ms",len(times),times[18:23],times[-1])
    print("100ms cadence preserved:", times==list(range(0,5600,100)))
    # 在本章同编码参数、恒定帧率、无丢段样本中，用相邻段起点差设置拼接时长。
    lines = []
    for i,row in enumerate(segments):
        lines.append("file '"+row[4]+"'")
        if i+1 < len(segments):
            seconds = (int(segments[i+1][2])-int(row[2]))/1000
            lines.append(f"duration {seconds:.3f}")
    Path(work,"join.txt").write_text("\n".join(lines)+"\n",encoding="ascii")
    run(ff/"bin/ffmpeg.exe","-nostdin","-v","error","-f","concat","-safe","1",
        "-i","join.txt","-c","copy","joined.mp4")
    inspect("joined.mp4",56)
    print("INDEX + SINGLE REMUX + OFFLINE JOIN PASS (across.flv reported separately)")
