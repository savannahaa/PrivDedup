#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

JOBS="${JOBS:-$(nproc)}"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j "${JOBS}"

file build/priv_dedup
