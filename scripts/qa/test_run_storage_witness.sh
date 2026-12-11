#!/usr/bin/env bash
set -euo pipefail
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

BIN="$TMP/fake_witness"
cat > "$BIN" <<'INNER'
#!/usr/bin/env bash
set -euo pipefail
seconds="$1"; out="$2"; wav="$3"; quota="$4"
if [ -e "$out" ]; then
    echo "STORAGE_WITNESS=FAIL fresh witness directory required" >&2
    exit 1
fi
mkdir -p "$out"
echo "STORAGE_WITNESS=PASS"
echo "looped_source_frames=$((seconds * 48000))"
INNER
chmod +x "$BIN"

# Fresh run succeeds and creates expected layout.
RUN1="$TMP/run1"
bash scripts/qa/run_storage_witness.sh "$BIN" "$RUN1" /dev/null 1 100
test -d "$RUN1/logs"
test -f "$RUN1/logs/witness.log"
test -d "$RUN1/metrics"
test -f "$RUN1/metrics/witness.json"
test -d "$RUN1/output"
grep -q "STORAGE_WITNESS=PASS" "$RUN1/logs/witness.log"

# Existing output directory is rejected and exit code propagates.
RUN2="$TMP/run2"
mkdir -p "$RUN2/output"
set +e
bash scripts/qa/run_storage_witness.sh "$BIN" "$RUN2" /dev/null 1 100
rc=$?
set -e
test "$rc" -ne 0

echo "run_storage_witness regression: PASS"
