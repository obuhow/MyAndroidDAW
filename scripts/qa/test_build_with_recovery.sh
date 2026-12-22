#!/usr/bin/env bash
set -euo pipefail

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
mkdir -p "$root/bin"
cat > "$root/bin/cmake" <<'EOF'
#!/usr/bin/env bash
set -eu
echo "$*" >> "$CALLS"
count=$(wc -l < "$CALLS")
case "$SCENARIO" in
    success) exit 0 ;;
    oom|persistent)
        if [[ $count == 1 || $SCENARIO == persistent ]]; then
            echo 'c++: fatal error: Killed signal terminated program cc1plus' >&2
            exit 2
        fi ;;
    compile) echo 'error: missing symbol' >&2; exit 2 ;;
    timeout) if [[ $count == 1 ]]; then exit 124; fi ;;
    hung) if [[ $count == 1 ]]; then exec sleep 30; fi ;;
    kill-timeout) if [[ $count == 1 ]]; then exit 137; fi ;;
    cancelled) echo 'c++: fatal error: Killed signal terminated program cc1plus'; exit 143 ;;
esac
EOF
chmod +x "$root/bin/cmake"
export PATH="$root/bin:$PATH"
for scenario in success oom persistent compile timeout hung kill-timeout cancelled; do
    export SCENARIO=$scenario CALLS="$root/$scenario.calls"
    export BUILD_ATTEMPT_TIMEOUT=20m
    if [[ $scenario == hung ]]; then
        BUILD_ATTEMPT_TIMEOUT=0.2s
    fi
    expected=0
    attempts=2
    case "$scenario" in
        success) attempts=1 ;;
        compile) expected=2; attempts=1 ;;
        persistent) expected=2 ;;
        cancelled) expected=143; attempts=1 ;;
    esac
    status=0
    bash "$script_dir/build_with_recovery.sh" "$root/$scenario" > "$root/$scenario.out" 2>&1 || status=$?
    if [[ $status != "$expected" || $(wc -l < "$CALLS") != "$attempts" ]]; then
        cat "$root/$scenario.out"
        echo "FAIL: $scenario status=$status expected=$expected attempts=$attempts" >&2
        exit 1
    fi
    grep -Fxq -- "--build $root/$scenario --parallel 2" "$CALLS"
    if [[ $attempts == 2 ]]; then
        grep -Fxq -- "--build $root/$scenario --parallel 1" "$CALLS"
        test -f "$root/$scenario/build-attempt-2.log"
    fi
    echo "PASS: $scenario"
done
