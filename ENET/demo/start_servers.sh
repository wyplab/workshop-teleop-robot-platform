#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
bin="$PWD/build-media/bin"
logs="$PWD/demo/logs"
mkdir -p "$logs"
stop_demo() {
    for name in RobotSim SigSvr RtmpSvr; do
        local file="$logs/$name.pid"
        [[ -f "$file" ]] || continue
        local pid
        pid=$(cat "$file")
        if [[ "$pid" =~ ^[0-9]+$ && "$(readlink "/proc/$pid/exe" || true)" == "$bin/$name" ]]; then
            kill -TERM "$pid" || true
            for ((i=0;i<80;i++)); do
                [[ -e "/proc/$pid/exe" ]] || break
                sleep 0.05
            done
            if [[ -e "/proc/$pid/exe" ]]; then echo "$name still stopping" >&2; return 1; fi
        fi
        rm -f "$file"
    done
}
if [[ ${1:-} == --stop ]]; then stop_demo; exit; fi
for name in RtmpSvr SigSvr RobotSim; do
    [[ -x "$bin/$name" ]] || { echo "Run bash tests/check_media.sh first"; exit 1; }
    if [[ -f "$logs/$name.pid" ]]; then
        pid=$(cat "$logs/$name.pid")
        if [[ "$(readlink "/proc/$pid/exe" || true)" == "$bin/$name" ]]; then
            echo "Demo already running. Stop it before restarting."; exit 1
        fi
    fi
done
start() {
    local name=$1 log=$2 marker=$3
    shift 3
    nohup stdbuf -oL -eL "$bin/$name" "$@" </dev/null >"$logs/$log.log" 2>&1 &
    local pid=$!
    echo "$pid" >"$logs/$name.pid"
    for ((i=0;i<100;i++)); do
        kill -0 "$pid" 2>/dev/null || break
        if grep -Fq "$marker" "$logs/$log.log"; then echo "$name ready"; return; fi
        sleep 0.1
    done
    tail -20 "$logs/$log.log" >&2
    return 1
}
trap stop_demo ERR
if [[ -n "${RTMP_RECORD_DIR:-}" ]]; then mkdir -p "$RTMP_RECORD_DIR"; fi
start RtmpSvr rtmp 'rtmp server listening' 127.0.0.1 1935
start SigSvr sig 'sig server listening' 127.0.0.1 6539 rtmp://127.0.0.1:1935/live
start RobotSim robot 'JOIN 成功' --sig 127.0.0.1:6539 --code "${1:-robot01}"
