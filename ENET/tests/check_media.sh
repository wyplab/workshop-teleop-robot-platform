#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -S . -B build-media -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-media --parallel 4 --target cloud_checks RtmpSvr RobotSim SigSvr
ctest --test-dir build-media --output-on-failure --parallel 4
