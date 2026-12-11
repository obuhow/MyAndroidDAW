#!/usr/bin/env bash
set -euo pipefail
WITNESS_BIN="${1:?witness binary}"
OUT_DIR="${2:?output dir}"
WAV="${3:?wav}"
SECONDS_VAL="${4:?seconds}"
QUOTA="${5:-34359738368}"
mkdir -p "$OUT_DIR"
"$WITNESS_BIN" "$SECONDS_VAL" "$OUT_DIR" "$WAV" "$QUOTA" | tee "$OUT_DIR/witness.log"
