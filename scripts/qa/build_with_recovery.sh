#!/usr/bin/env bash
# Bounded build-only recovery. Never retries tests or ordinary compiler errors.
set -euo pipefail

build_dir=${1:?Usage: build_with_recovery.sh BUILD_DIR}
attempt_timeout=${BUILD_ATTEMPT_TIMEOUT:-20m}
mkdir -p "$build_dir"

for attempt in 1 2; do
    jobs=2
    if [[ $attempt == 2 ]]; then
        jobs=1
    fi
    log="$build_dir/build-attempt-$attempt.log"
    echo "Build attempt $attempt/2: parallel=$jobs, timeout=$attempt_timeout"
    # GNU timeout owns a process group, terminating make and its children before
    # another attempt starts. Do not use --foreground here.
    set +e
    timeout --signal=TERM --kill-after=30s "$attempt_timeout" \
        cmake --build "$build_dir" --parallel "$jobs" 2>&1 | tee "$log"
    statuses=("${PIPESTATUS[@]}")
    set -e
    status=${statuses[0]}
    if [[ ${statuses[1]} != 0 ]]; then
        echo "Failed to retain build log" >&2
        exit "${statuses[1]}"
    fi
    if [[ $status == 0 ]]; then
        exit 0
    fi
    # Do not turn explicit cancellation/SIGINT/SIGTERM into a retry. A timeout
    # returns 124, or 137 when its kill-after deadline is needed.
    if [[ $attempt == 1 ]] && { [[ $status == 124 || $status == 137 ]] ||
        { [[ $status != 130 && $status != 143 ]] &&
          grep -Eq '(c\+\+|g\+\+): fatal error: Killed signal terminated program cc1plus' "$log"; }; }; then
        echo "::warning::Build killed or timed out (exit $status); retrying once with parallel=1"
        continue
    fi
    exit "$status"
done
