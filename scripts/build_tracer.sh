#!/usr/bin/env bash
# Builds the dd-trace-cpp C binding into ./vendor/dd-trace-cpp (needs git, cmake, a C++ compiler, libcurl).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/vendor/dd-trace-cpp"

if [ ! -d "$SRC" ]; then
  mkdir -p "$ROOT/vendor"
  git clone --depth 1 https://github.com/DataDog/dd-trace-cpp.git "$SRC"
fi

cmake -S "$SRC" -B "$SRC/build" \
  -DCMAKE_BUILD_TYPE=Release \
  -DDD_TRACE_BUILD_C_BINDING=ON \
  -DDD_TRACE_BUILD_TESTING=OFF \
  -DDD_TRACE_TRANSPORT=curl
cmake --build "$SRC/build" -j --target dd_trace_c
echo "Built: $(find "$SRC/build" -name 'libdd_trace_c*' | head -1)"
