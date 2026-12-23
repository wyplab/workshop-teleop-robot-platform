"""Windows x64，按本机 Qt、FFmpeg 开发目录构建。临时目录自动清理。"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile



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

render = app/"Puller/Render"
env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt/"plugins/platforms")
with tempfile.TemporaryDirectory(prefix="render13-") as work:
    def run(*args):
        subprocess.run(list(map(str,args)),cwd=work,env=env,check=True,timeout=90)

    mods = ["Core","Gui","Widgets","OpenGL","OpenGLWidgets"]
    for mod in mods:
        shutil.copy2(qt/f"bin/Qt6{mod}.dll",work)
    for dll in (ff/"bin").glob("avutil-*.dll"):
        shutil.copy2(dll,work)
    includes = [codec,render,app/"Puller/UI",app/"UI/tool",ff/"include",qt/"include",
                *[qt/("include/Qt"+m) for m in mods]]
    for shader in ("vertex.vsh","fragment.fsh"):
        shutil.copy2(app/"UI/brown"/shader,work)
    Path(work,"shaders.qrc").write_text('<RCC><qresource prefix="/UI/brown">'
        '<file>vertex.vsh</file><file>fragment.fsh</file></qresource></RCC>')
    run(qt/"bin/rcc.exe","shaders.qrc","-o","qrc.cpp")
    run(qt/"bin/moc.exe", *["-I"+str(p) for p in includes],render/"OpenGLRender.h","-o","moc.cpp")
    run(Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64/x64/cl.exe","/nologo","/std:c++17","/EHsc","/MD","/utf-8","/Zc:__cplusplus",
        "/permissive-","/DQT_NO_DEBUG","/DNOMINMAX","/wd4996",
        *["/I"+str(p) for p in includes],here/"render13.cpp",render/"OpenGLRender.cpp","moc.cpp","qrc.cpp",
        "/link","/OUT:render13.exe","/LIBPATH:"+str(qt/"lib"),"/LIBPATH:"+str(ff/"lib"),
        *["Qt6"+m+".lib" for m in mods],"avutil.lib","opengl32.lib")
    run(Path(work)/"render13.exe")
