#!/usr/bin/env bash
# From project root. Temporary Debug build, Linux loopback only.
set -eo pipefail
cd "$(dirname "$0")/../.."
source /opt/ros/jazzy/setup.bash
export ROS_AUTOMATIC_DISCOVERY_RANGE=LOCALHOST ROS_DOMAIN_ID="${ROS_DOMAIN_ID:-87}"
export OPENBLAS_NUM_THREADS=1 PYTHONDONTWRITEBYTECODE=1
unset TELEOP_SIM_HANDOFF RTMP_RECORD_DIR
b=$(mktemp -d /tmp/lesson17.XXXXXXXX)
echo "Temporary build: $b"
cmake -S ENET -B "$b" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DBUILD_ROS_ROBOT=ON
cmake --build "$b" --parallel 4 --target RtmpSvr cloud_checks RobotSim RosRobot
ctest --test-dir "$b" -N | tee "$b/list.txt"
grep -Eq 'Total Tests: 31$' "$b/list.txt" || { echo "Review test inventory for this snapshot"; exit 1; }
ctest --test-dir "$b" --no-tests=error --output-on-failure
ctest --test-dir "$b" --no-tests=error -R '^media_' --repeat until-fail:3 --parallel 4 --output-on-failure
timeout 70 python3 -B ops/ros_check.py --test "$b/bin/epoll_handoff_test" --server "$b/bin/SigSvr" --database "$b/observer.db"
echo "LESSON 17 PASS"
