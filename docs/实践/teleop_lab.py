"""Windows/MinGW: offline lesson 06, no device, socket, Qt or source-file edits."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
ui = root / "ECloudAssistant/Teleop"
header = (ui / "TeleopController.h").read_text(encoding="utf-8-sig")
cpp = (ui / "TeleopController.cpp").read_text(encoding="utf-8-sig")


def section(first, after):
    start = cpp.index(first)
    return cpp[start:cpp.index(after, start)]


# Expose only the isolated copy, and fail on unexpected class layout.
if header.count("private:") != 1:
    raise RuntimeError("Recheck TeleopController visibility before running")
probe = header.replace("private:", "public:") + "\n"
probe += section("TeleopController::TeleopController(", "TeleopController::~")
probe += "TeleopController::~TeleopController() = default;\n"
probe += section("void TeleopController::SetOverride(", "TeleopController::Stats TeleopController::GetStats")
probe += section("void TeleopController::ComputeTargetsLocked(", "void TeleopController::RunLoop(")
probe += r"""
#include "ENET/RobotSim/TeleopSafety.h"
#include "ENET/RobotSim/SimRobot.h"
#include <cmath>
#include <iostream>
#include <limits>
#define VERIFY(x) do { if (!(x)) { std::cerr << "FAIL " << #x << "\n"; return 1; } } while (0)
static bool near_value(float x, float y) { return std::fabs(x-y)<0.00001f; }
int main() {
    using Pad = GamepadInput;
    VERIFY(Pad::NormalizeAxis(-32768)==-1 && Pad::NormalizeAxis(32767)==1);
    VERIFY(Pad::NormalizeAxis(4915)==0 && Pad::NormalizeAxis(4916)>0);
    VERIFY(Pad::NormalizeAxis(-4915)==0 && Pad::NormalizeAxis(-4916)<0);
    for (int n=-32767;n<=32767;++n)
        VERIFY(Pad::NormalizeAxis(n)>=Pad::NormalizeAxis(n-1));
    TeleopController ctl{std::weak_ptr<SigConnection>()};
    Pad::State gp;
    gp.left_y=Pad::NormalizeAxis(16384);
    gp.left_x=-0.5f; gp.right_x=0.4f; gp.right_y=0.8f; gp.btn_slow=true;
    ctl.gamepad_.InjectState(gp);
    VERIFY(ctl.gamepad_.Poll(gp) && gp.injected && gp.connected);
    float v,w,p,t;
    auto sample=[&] { ctl.ComputeTargetsLocked(gp,v,w,p,t); };
    sample();
    VERIFY(near_value(v,0.164713f) && near_value(w,0.25f));
    VERIFY(near_value(p,-7) && near_value(t,10));
    std::cout<<"AXIS raw=16384 norm="<<gp.left_y<<" v="<<v<<" w="<<w<<" pan="<<p<<" tilt="<<t<<"\n";
    ctl.key_w_=true; sample(); VERIFY(near_value(v,0.8f) && near_value(w,0.25f));
    ctl.key_s_=true; sample(); VERIFY(near_value(v,0.164713f));
    ctl.gimbal_locked_=true;
    ctl.SetOverride(-0.3f,0.1f,1,2); sample();
    VERIFY(near_value(v,-0.3f) && near_value(w,0.1f) && p==0 && t==0);
    ctl.ClearOverride(); gp={}; ctl.key_s_=false; sample();
    VERIFY(near_value(v,0.8f) && w==0 && p==0 && t==0);
    TeleopSafety safety;
    safety.OnEstop(ESTOP_RELEASED,ESTOP_OPERATOR,900);
    VERIFY(safety.OnVelocity(101,5000,v,w,1000));
    VERIFY(safety.OnGimbal(102,5001,p,t,1001));
    VERIFY(!safety.OnVelocity(101,5020,0,0,1020));
    VERIFY(!safety.OnVelocity(103,5020,std::numeric_limits<float>::quiet_NaN(),0,1020));
    auto out=safety.GetOutput();
    VERIFY(out.last_seq==102 && near_value(out.linear,0.8f));
    SimRobot model;
    auto step=[&] { model.Step(.02f,out.linear,out.angular,out.pan_rate,out.tilt_rate,out.estop,out.reason); };
    for(int i=0;i<5;++i) step();
    VERIFY(near_value(model.GetSnapshot().linear,.35f));
    ctl.key_w_=false; sample(); VERIFY(v==0);
    VERIFY(safety.OnVelocity(103,5100,v,w,1100));
    out=safety.GetOutput(); step(); VERIFY(near_value(model.GetSnapshot().linear,.28f));
    safety.OnEstop(ESTOP_TRIGGERED,ESTOP_CTRL_LOST,1120);
    VERIFY(safety.OnVelocity(105,5140,.8f,0,1140));
    out=safety.GetOutput(); step();
    VERIFY(out.estop && out.last_seq==105 && out.linear==0 && model.GetSnapshot().linear==0);
    std::cout<<"INPUT PASS axes=65536 step5=0.35 release_step=0.28 latched_seq=105\n";
}
"""

with tempfile.TemporaryDirectory(dir=root / "docs", prefix="lesson06-") as tmp:
    exe = str(Path(tmp).relative_to(root) / "check.exe")
    flags = ["g++", "-std=c++14", "-static", "-I.", "-IECloudAssistant/Teleop"]
    robot = ["ENET/RobotSim/" + x + ".cpp" for x in ("TeleopSafety", "SimRobot", "WorkshopWorld")]

    def run(files, source=None, legacy=False):
        subprocess.run(flags + files + ["-o", exe], check=True, cwd=root, input=source)
        for args in ([[], ["legacy"]] if legacy else [[]]):
            result = subprocess.run([str(root / exe)] + args, cwd=root,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            for line in result.stdout.splitlines():
                if result.returncode or b"PASS" in line or line.startswith((b"AXIS", b"REPLAY")):
                    print(line.decode("utf-8", errors="replace"), flush=True)
            result.check_returncode()

    run(["ECloudAssistant/Teleop/GamepadInput.cpp"] + robot + ["-x", "c++", "-"], probe.encode())
    run(["ENET/tests/command_window_test.cpp"])
    run(["ENET/tests/handoff_flow_test.cpp", "ENET/SigServer/SigConnection.cpp",
         "ENET/SigServer/ConnectionManager.cpp"] + robot, legacy=True)
