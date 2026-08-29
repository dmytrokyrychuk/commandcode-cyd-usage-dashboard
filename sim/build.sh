#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
[ -f lv_conf.h ] || ./prepare.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug > /dev/null
cmake --build build -j"$(nproc)"
echo "built: $(pwd)/build/ccyd_sim"
