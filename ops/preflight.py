"""Source checks. No ROS or real robot endpoint. Requires g++, Python and FFmpeg."""
from pathlib import Path
import argparse
import os
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parents[1]

def run(workspace=None):
    env=dict(os.environ,PYTHONDONTWRITEBYTECODE='1',PYTHONUTF8='1')
    def execute(cmd):
        print("+",subprocess.list2cmdline([str(s) for s in cmd]),flush=True)
        subprocess.run(cmd,env=env,cwd=ROOT,check=True,timeout=240)
    scripts=["verify_teleop.py","ops/test_telemetry.py","test_shared.py","ops/test_release.py"]
    if workspace:
        env["TELEOP_WORKSPACE"]=str(workspace.resolve())
        scripts.append("test_event_clip.py")
    with tempfile.TemporaryDirectory(prefix="source-verify-") as tmp:
        for key,extra in [("nal_regression",["ECloudAssistant/Codec/H264Paraser.cpp"]),("playback_health",[])]:
            binary=Path(tmp)/(key+(".exe" if os.name=="nt" else ""))
            execute([os.environ.get("CXX","g++"),"-std=c++14",f"ENET/tests/{key}.cpp",*extra,"-o",binary])
            execute([binary])
        for test in scripts:
            execute([sys.executable,"-B",test])
    print("PREFLIGHT PASS; external MediaTrace fixtures:", "tested" if workspace else "not requested")

if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--workspace",type=Path)
    run(parser.parse_args().workspace)
