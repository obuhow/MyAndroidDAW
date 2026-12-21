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
echo "production_quota_bytes=1073741824 requested_bytes=40 admission=1"
echo "recorded_wav_frames=48000 looped_source_frames=$((seconds * 48000)) setup_seconds=0.001"
case "${FIXTURE_MODE:-valid}" in
    valid) echo "incremental_build_frames=1/1 builder_scratch_bytes=16 maxRSS_KiB=100" ;;
    malformed) echo "incremental_build_frames=1/1.5 builder_scratch_bytes=16 maxRSS_KiB=100" ;;
    incomplete) ;;
esac
echo "valid_pitch_frames=1"
echo "aggregate_quota_bytes=$quota dry_reserved_bytes=40 wet_requested_bytes=40 wet_admitted=1"
echo "measured_pcm_payload_capacity_bytes=32 analysis_page_capacity_bytes=16 control_capacity_bytes=8 peak_reserved_disk_bytes=80 maxRSS_KiB=100"
echo "STORAGE_WITNESS=PASS; BOUNDED_INCREMENTAL_ANALYSIS=PASS; PAGED_PROVIDER_DRY_WET=PASS; GATE_VERDICT_SEPARATE"
INNER
chmod +x "$BIN"

# Fresh run succeeds and creates expected layout.
RUN1="$TMP/run1"
bash scripts/qa/run_storage_witness.sh "$BIN" "$RUN1" /dev/null 1 1073741824
test -d "$RUN1/logs"
test -f "$RUN1/logs/witness.log"
test -d "$RUN1/metrics"
test -f "$RUN1/metrics/witness.json"
test -d "$RUN1/output"
grep -q "STORAGE_WITNESS=PASS" "$RUN1/logs/witness.log"

# Existing output directory is rejected before launching the witness.
RUN2="$TMP/run2"
mkdir -p "$RUN2/output"
if bash scripts/qa/run_storage_witness.sh "$BIN" "$RUN2" /dev/null 1 1073741824; then
    echo "wrapper accepted an existing output directory" >&2
    exit 1
fi
test ! -e "$RUN2/logs/witness.log"

# An exit-zero witness and PASS marker cannot replace complete, well-formed metrics.
for mode in malformed incomplete; do
    run="$TMP/$mode"
    if FIXTURE_MODE="$mode" bash scripts/qa/run_storage_witness.sh \
        "$BIN" "$run" /dev/null 1 1073741824 2>"$TMP/$mode.err"; then
        echo "wrapper accepted $mode witness evidence" >&2
        exit 1
    fi
    grep -q "^STORAGE_WITNESS=PASS" "$run/logs/witness.log"
    grep -q "missing or invalid storage witness metrics: .*incremental_build_frames" "$TMP/$mode.err"
    test ! -e "$run/metrics/witness.json"
done

echo "run_storage_witness regression: PASS"
