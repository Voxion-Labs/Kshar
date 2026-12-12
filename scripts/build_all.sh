#!/usr/bin/env bash
# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

BUILD_TYPE="RelWithDebInfo"
BUILD_DIR="build"
WITH_PYTHON=0
ENABLE_ASAN=0
ENABLE_TSAN=0
WERROR="ON"
CLEAN=0
JOBS="${KSHAR_JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)}"

usage() {
  cat <<'EOF'
Usage: scripts/build_all.sh [options]
  --build-type <Debug|Release|RelWithDebInfo>
  --build-dir <dir>
  --with-python       Build nanobind module and run pytest
  --asan              Enable ASan + UBSan
  --tsan              Enable TSan
  --no-werror         Disable -Werror
  --clean             Remove build directory before configuring
  -j, --jobs <N>      Parallel build jobs
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-type) BUILD_TYPE="$2"; shift 2 ;;
    --build-dir) BUILD_DIR="$2"; shift 2 ;;
    --with-python) WITH_PYTHON=1; shift ;;
    --asan) ENABLE_ASAN=1; shift ;;
    --tsan) ENABLE_TSAN=1; shift ;;
    --no-werror) WERROR="OFF"; shift ;;
    --clean) CLEAN=1; shift ;;
    -j|--jobs) JOBS="$2"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage; exit 2 ;;
  esac
done

if [[ ! -s "CMakeLists.txt" ]]; then
  echo "ERROR: CMakeLists.txt is empty; native build targets are not yet initialized." >&2
  exit 1
fi

if [[ "$CLEAN" -eq 1 ]]; then
  rm -rf "$BUILD_DIR"
fi

CMAKE_ARGS=(
  -S .
  -B "$BUILD_DIR"
  "-DCMAKE_BUILD_TYPE=$BUILD_TYPE"
  "-DKSHAR_WERROR=$WERROR"
  -DKSHAR_BUILD_TESTS=ON
  -DKSHAR_BUILD_EXAMPLES=ON
)

if command -v ninja >/dev/null 2>&1; then
  CMAKE_ARGS+=(-G Ninja)
fi
if [[ "$ENABLE_ASAN" -eq 1 ]]; then
  CMAKE_ARGS+=(-DKSHAR_ENABLE_ASAN=ON -DKSHAR_ENABLE_UBSAN=ON)
fi
if [[ "$ENABLE_TSAN" -eq 1 ]]; then
  CMAKE_ARGS+=(-DKSHAR_ENABLE_TSAN=ON)
fi

cmake "${CMAKE_ARGS[@]}"
cmake --build "$BUILD_DIR" --parallel "$JOBS"
ctest --test-dir "$BUILD_DIR" --output-on-failure --parallel "$JOBS"

if [[ "$WITH_PYTHON" -eq 1 ]]; then
  if [[ ! -s "pyproject.toml" ]]; then
    echo "ERROR: pyproject.toml is empty; Python packaging is not yet initialized." >&2
    exit 1
  fi
  python3 -m pip install --no-build-isolation -e .
  python3 -m pytest tests/python tests/integration -v --strict-markers
fi

python3 scripts/check_all.py
