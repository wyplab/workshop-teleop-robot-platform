"""Portable offline regression runner. No ROS, devices, sockets, or media."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
TESTS = ROOT / "ENET/tests"
CXX = shutil.which(os.environ.get("CXX", "g++"))

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("-v", "--verbose", action="store_true")
    args = parser.parse_args()
    if not CXX:
        print("BLOCKED: set CXX to a C++11 g++ or clang++ executable", file=sys.stderr)
        return 2
    cases = (TESTS / "proof_cases.txt").read_text(encoding="utf-8").split()
    if len(set(cases)) != len(cases) or len(cases) < 14:
        raise SystemExit("Missing or duplicate proof cases")
    with tempfile.TemporaryDirectory(prefix="teleop-test-") as tmp:
        build = Path(tmp)
        def call(cmd):
            if args.verbose:
                print("+", subprocess.list2cmdline([str(x) for x in cmd]), flush=True)
            p = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, timeout=120)
            if p.returncode or args.verbose:
                print(p.stdout.decode("utf-8", "replace"), end="", flush=True)
            if p.returncode:
                raise SystemExit(p.returncode)
        flags = [CXX, "-std=c++11", "-I.", "-pthread"]
        core = ["ENET/RobotSim/" + name + ".cpp" for name in
                ["TeleopSafety", "SimRobot", "WorkshopWorld"]]
        def compile_test(name, source):
            exe = build / (name + (".exe" if os.name == "nt" else ""))
            call(flags + ["ENET/tests/" + name + ".cpp"] + source + ["-o", exe])
            return exe
        call(flags + ["-fsyntax-only", "ENET/RobotSim/RobotSigClient.cpp",
                      "ENET/SigServer/SigServer.cpp"])
        call([compile_test("watchdog_test", core[:1])])
        call([compile_test("command_window_test", [])])
        proof = compile_test("stop_evidence_test", core)
        for name in cases:
            call([proof, name])
        flow = compile_test("handoff_flow_test", core + [
            "ENET/SigServer/SigConnection.cpp", "ENET/SigServer/ConnectionManager.cpp"])
        call([flow])
        call([flow, "legacy"])
        total = len(cases) + 4
        print(f"OFFLINE PASS {total}/{total} (watchdog 10/10, proof {len(cases)}, handoff 1, legacy 1, window 1)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
