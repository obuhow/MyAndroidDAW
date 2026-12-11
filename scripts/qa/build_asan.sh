#!/usr/bin/env bash
set -euo pipefail
BUILD_DIR="${1:?build dir}"
JOBS="${2:-1}"
mkdir -p "$BUILD_DIR"
cmake -S core-dsp -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Debug \
  -DCORE_DSP_BUILD_TESTS=ON \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1 -Wall -Wextra -Wpedantic -Werror"
cmake --build "$BUILD_DIR" --parallel "$JOBS"
