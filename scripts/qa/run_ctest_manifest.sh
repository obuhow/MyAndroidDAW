#!/usr/bin/env bash
set -euo pipefail
BUILD_DIR="${1:?build dir}"
OUT_DIR="${2:?output dir}"
mkdir -p "$OUT_DIR"
ctest --test-dir "$BUILD_DIR" --show-only=json-v1 > "$OUT_DIR/ctest-manifest.json"
ctest --test-dir "$BUILD_DIR" --output-on-failure | tee "$OUT_DIR/ctest.log"
