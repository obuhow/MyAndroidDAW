#!/usr/bin/env bash
set -euo pipefail
WITNESS_BIN="${1:?witness binary}"
RUN_ROOT="${2:?witness run root}"
WAV="${3:?wav}"
SECONDS_VAL="${4:?seconds}"
QUOTA="${5:-34359738368}"

# The wrapper owns the run root, logs, and metrics directories.
mkdir -p "$RUN_ROOT/logs" "$RUN_ROOT/metrics"

# The witness exclusively owns creation of output. Never create it here.
OUT_DIR="$RUN_ROOT/output"
if [[ -e "$OUT_DIR" ]]; then
    echo "output directory already exists: $OUT_DIR" >&2
    exit 1
fi

LOG_FILE="$RUN_ROOT/logs/witness.log"

"$WITNESS_BIN" "$SECONDS_VAL" "$OUT_DIR" "$WAV" "$QUOTA" | tee "$LOG_FILE"

# Lightweight metrics artifact (wrapper-owned).
cat > "$RUN_ROOT/metrics/witness.json" <<JSON
{"seconds": ${SECONDS_VAL}, "status": "completed"}
JSON
