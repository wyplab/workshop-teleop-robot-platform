"""U8 read-only import + offline replay + separate synthetic TCP loopback."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
U8 = "工程治理/证据/u8-20261009T153250.770730Z-c9id9q6u"
CLEAN = "clean-verify/"
PINS = {
    CLEAN+"summary.json": "342633f276de3d15a54b43c1078bda2594772fce11229aef3e2252eff9e81c55",
    "soak_report.json": "7dbace014afeefa85b432e65047368b58079a774d39a02d4b958ae5d1395f471",
    "mediatrace/events.tsv": "3725fdd20716b7cbf7c0dd3abf0792b05b727b1f92023b1e9c1ded12020f9b36",
    "mediatrace/manifest.tsv": "bfc712b03f56e3ea04ee34f5b247672921a1714e961454d597c4e064b94a3ee4",
    "mediatrace/source.avi": "ae6d3e84e788968d49154e61a97397acd3880ed3b2935222c5ec0baa7e242bd3",
}
ACTIONS = ["stop_prepared", "stop_accepted", "ack_without_motion", "stop_confirmed"]
STATES = ["STOP_PREPARED", "STOP_ACCEPTED", "STOP_NOT_CONFIRMED", "PAUSED"]


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def windows(seed, doc):
    steps = doc["steps"]
    require(doc["seed"] == seed and doc["status"] == "PASS" and doc["simulated"] is True
            and doc["scenario"] == "three-device-fault-recovery" and doc["devices"] == 3
            and doc["repeat_verified"] is True and doc["remaining_reservations"] == 0
            and len(steps) == 62, f"bad scenario {seed}")
    require(all(s["passed"] is True and s["actual"] == s["expected"] and
                type(s["time_ms"]) is int and s["time_ms"] >= 0 for s in steps)
            and all(a["time_ms"] <= b["time_ms"] for a, b in zip(steps, steps[1:])),
            f"failed/unsorted record {seed}")
    rows = []
    for i, step in enumerate(steps):
        if step["action"] != ACTIONS[0]:
            continue
        block = steps[i:i+4]
        times = [s["time_ms"] for s in block]
        pair = step["robot"], step["task"]
        require([s["action"] for s in block] == ACTIONS and [s["actual"] for s in block] == STATES
                and all((s["robot"], s["task"]) == pair for s in block)
                and pair in [(f"robot-{x}", f"task-{x}") for x in "abc"]
                and len(set(times)) == 4, f"invalid stop group {seed}:{i}")
        rows.append((seed, *pair, *times))
    require(len(rows) == 5 and len({row[1] for row in rows}) == 3
            and sum(s["action"] in ACTIONS for s in steps) == 20, f"missing stops {seed}")
    return rows


def inputs(base, build):
    sources = {}
    def read(name, sha=None):
        data = (base / name).read_bytes()
        sources[name] = digest(data)
        require(sources[name] == (sha or PINS[name]), "SHA256 mismatch " + name)
        return data

    clean = json.loads(read(CLEAN+"summary.json"))
    soak = json.loads(read("soak_report.json"))
    require(clean["status"] == soak["status"] == "PASS", "U8 incomplete")
    for name in PINS:
        if name.startswith("mediatrace/"):
            (build / Path(name).name).write_bytes(read(name))
    expected = {}
    for row in clean["protocol_reports"]:
        name = row["trace"]
        (build / name).write_bytes(read(CLEAN+name, row["trace_sha256"]))
        expected[row["seed"]] = json.loads(read(CLEAN+row["report"], row["report_sha256"]))
    require(set(expected) == {42, 43}, "protocol seed set")
    scenarios = {r["seed"]: (CLEAN+r["path"], r["sha256"]) for r in clean["scenario_reports"]}
    for seed in range(44, 64):
        a, b = [f"soak-{seed}-{n}.json" for n in (0, 1)]
        sha = soak["rounds"][a]
        require(sha == soak["rounds"][b], f"repeat differs {seed}")
        read("soak-rounds/"+b, sha)
        scenarios[seed] = ("soak-rounds/"+a, sha)
    history, runs, rows = [], [], []
    for seed in range(42, 64):
        name, sha = scenarios[seed]
        doc = json.loads(read(name, sha))
        rows.extend(windows(seed, doc))
        variant = digest(json.dumps(doc["steps"], sort_keys=True).encode())
        runs.append((seed, name, variant))
        for i, s in enumerate(doc["steps"]):
            history.append((seed, i, s["robot"], s["task"], s["action"], s["time_ms"],
                            s["expected"], s["actual"], s["task_state"], s["event_sequence"], s["reservations"]))
    (build/"timeline.txt").write_text("".join(" ".join(map(str, row))+"\n" for row in rows), encoding="ascii")
    return sources, expected, runs, history, rows


def execute(build, ws, log):
    cxx = shutil.which(os.environ.get("CXX", "g++"))
    require(cxx, "C++20 compiler missing")
    def call(args):
        print("+", subprocess.list2cmdline(args), file=log, flush=True)
        result = subprocess.run(args, cwd=build, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=180)
        text = result.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
        print(text, "exit", result.returncode, file=log, flush=True)
        require(result.returncode == 0, text[-2000:])
        return text

    call([cxx, "--version"])
    # Only copy the source units needed by the two independent binaries.
    files = {}
    for project, folder, modules in [
        ("FleetOps_Control_Plane", "fleet", ["protocol_trace","wire_protocol","frame_codec",
                                             "navigation_goal","robot_adapter"]),
        ("MediaTrace", "mediatrace", ["media_index"])
    ]:
        source = ws/"02_实际项目"/project
        for header in (source/"include"/folder).glob("*.hpp"):
            files["include/"+folder+"/"+header.name] = header
        for name in modules:
            files[name+".cpp"] = source/"src"/(name+".cpp")
    lib = [key for key in files if key.endswith(".cpp")]
    core = ["ENET/RobotSim/"+s+".cpp" for s in ("TeleopSafety","SimRobot","WorkshopWorld")]
    tcp = ["ENET/tests/handoff_flow_test.cpp", "ENET/SigServer/SigConnection.cpp",
           "ENET/SigServer/ConnectionManager.cpp", "ENET/EdoyunNet/BufferReader.cpp"]
    for path in [*core, *tcp, "shared/check.cpp"]:
        files[path] = ROOT/path
    for sub in ("tests","RobotSim","SigServer","EdoyunNet"):
        for header in (ROOT/"ENET"/sub).glob("*.h"):
            files[header.relative_to(ROOT).as_posix()] = header
    # 信令协议单一来源：ENET 头经相对路径 ../../common/teleop_protocol.h 链入
    files["common/teleop_protocol.h"] = ROOT/"common"/"teleop_protocol.h"
    for name, src in files.items():
        (build/name).parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(src, build/name)
    hashes = {name: digest((build/name).read_bytes()) for name in files}
    hashes["verify_shared.py"] = digest(Path(__file__).read_bytes())
    call([cxx, "-std=c++20", "-I.", "-Iinclude", "-pthread", "shared/check.cpp", *lib, *core, "-o", "replay.exe"])
    print(call([str(build/"replay.exe")]), end="")
    call([cxx, "-std=c++11", "-pthread", "-DTELEOP_TEST_TCP", "-I.", *tcp, *core,
          *(["-lws2_32"] if os.name == "nt" else []), "-o", "tcp.exe"])
    for args, tag in [([], "HANDOFF PASS"), (["legacy"], "LEGACY PASS")]:
        text = call([str(build/"tcp.exe"), *args])
        require(text.strip().endswith(tag), tag+" not found")
        print("TCP", tag)
    return hashes


def save(build, out, sources, expected, runs, history, rows):
    reports = []
    for seed, prior in expected.items():
        name = f"protocol_{seed}.json"
        report = json.loads((build/name).read_bytes())
        require(report == prior and report["device_io"] is False and report["status"] == "PASS",
                f"protocol drift {seed}")
        reports.extend((seed, x["fault"], x["target_record"], x["passed"]) for x in report["faults"])
        shutil.copyfile(build/name, out/name)

    def tsv(name):
        return [line.split("\t") for line in (build/name).read_text().splitlines()]
    results = tsv("stops.tsv")
    require([r[:-1] for r in results] == [list(map(str, r)) for r in rows], "stop mapping drift")
    media = tsv("media.tsv")
    require([r[:3] for r in media] == tsv("events.tsv"), "media mapping drift")
    db = out/"shared.sqlite3"
    conn = sqlite3.connect(db)
    try:
        conn.executescript("""
        PRAGMA foreign_keys=ON;
        CREATE TABLE source(path TEXT PRIMARY KEY, sha256 TEXT NOT NULL);
        CREATE TABLE scenario(seed INTEGER PRIMARY KEY, path TEXT REFERENCES source, steps_sha256 TEXT);
        CREATE TABLE historical_event(seed INTEGER REFERENCES scenario, ordinal INTEGER, robot TEXT, task TEXT,
          action TEXT, time_ms INTEGER, expected TEXT, actual TEXT, task_state TEXT, event_sequence INTEGER,
          reservations INTEGER, PRIMARY KEY(seed,ordinal));
        CREATE TABLE sim_stop(seed INTEGER REFERENCES scenario, robot TEXT, task TEXT, start_ms INTEGER,
          accepted_ms INTEGER, ack_only_ms INTEGER, confirm_ms INTEGER, previous_ack_tested INTEGER,
          ack_only_blocked INTEGER, single_use_verified INTEGER, PRIMARY KEY(seed,robot,task,start_ms));
        CREATE TABLE protocol_fault(seed INTEGER REFERENCES scenario, fault TEXT, target_record INTEGER,
          passed INTEGER, PRIMARY KEY(seed,fault));
        CREATE TABLE media_window(task TEXT, event TEXT, business_ms INTEGER, capture_ms INTEGER,
          residual_ms INTEGER, first_ordinal INTEGER, last_ordinal INTEGER, PRIMARY KEY(task,event,business_ms));
        CREATE VIEW stop_audit AS SELECT s.*, h.ordinal AS historical_ordinal, h.actual AS historical_state
          FROM sim_stop s JOIN historical_event h ON s.seed=h.seed AND s.robot=h.robot AND s.task=h.task
          AND s.confirm_ms=h.time_ms AND h.action='stop_confirmed';
        """)
        with conn:
            conn.executemany("INSERT INTO source VALUES(?,?)", sources.items())
            conn.executemany("INSERT INTO scenario VALUES(?,?,?)", runs)
            conn.executemany("INSERT INTO historical_event VALUES(?,?,?,?,?,?,?,?,?,?,?)", history)
            conn.executemany("INSERT INTO sim_stop VALUES(?,?,?,?,?,?,?,?,1,1)", results)
            conn.executemany("INSERT INTO protocol_fault VALUES(?,?,?,?)", reports)
            conn.executemany("INSERT INTO media_window VALUES(?,?,?,?,?,?,?)", media)
    finally:
        conn.close()
    conn = sqlite3.connect(db.as_uri()+"?mode=ro", uri=True)
    try:
        require(conn.execute("PRAGMA integrity_check").fetchall() == [("ok",)] and
                not conn.execute("PRAGMA foreign_key_check").fetchall(), "db integrity")
        counts = {name: conn.execute("SELECT count(*) FROM "+name).fetchone()[0] for name in
                  ("scenario","historical_event","sim_stop","stop_audit","protocol_fault","media_window")}
        require(list(counts.values()) == [22,1364,110,110,12,3], "incomplete db")
        counts["step_variants"] = conn.execute("SELECT count(DISTINCT steps_sha256) FROM scenario").fetchone()[0]
        return counts
    finally:
        conn.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--workspace", type=Path, default=ROOT.parent/"企业级项目研发工作台")
    parser.add_argument("--output", type=Path, required=True, help="must be a new directory")
    args = parser.parse_args()
    out, ws = args.output.resolve(), args.workspace.resolve()
    base = (ws/U8).resolve()
    require(not out.is_relative_to(base), "output inside U8")
    out.mkdir(parents=True, exist_ok=False)
    summary = {"status":"FAIL", "scope":"U8 historical inputs; offline simulation; independent loopback",
               "input_root": U8, "device_io":False}
    try:
        with tempfile.TemporaryDirectory(prefix="teleop-shared-") as folder, \
                (out/"commands.log").open("w", encoding="utf-8") as log:
            build = Path(folder)
            data = inputs(base, build)
            hashes = execute(build, ws, log)
            (out/"build-sha256.json").write_text(json.dumps(hashes, indent=2), encoding="utf-8")
            counts = save(build, out, *data)
            summary.update(status="PASS", counts=counts, protocol_records=110, previous_ack_rejected=44,
                           tcp=["HANDOFF PASS","LEGACY PASS"], db_sha256=digest((out/"shared.sqlite3").read_bytes()))
            print(f"SHARED PASS seeds={counts['scenario']} variants={counts['step_variants']} history={counts['historical_event']}")
    except Exception as error:
        summary["error"] = str(error)
        print("FAILED:", error, file=sys.stderr)
        return 1
    finally:
        (out/"summary.json").write_text(json.dumps(summary, indent=2, ensure_ascii=False), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
