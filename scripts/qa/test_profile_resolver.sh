#!/usr/bin/env bash
set -euo pipefail

resolve() {
    local msg="$1"
    local count=0
    if echo "$msg" | grep -Fq "[storage-5min]"; then count=$((count+1)); fi
    if echo "$msg" | grep -Fq "[storage-30min]"; then count=$((count+1)); fi
    if echo "$msg" | grep -Fq "[full-ci]"; then count=$((count+1)); fi
    if echo "$msg" | grep -Fq "[verify-no-storage]"; then count=$((count+1)); fi
    if [ "$count" -gt 1 ]; then
        echo "CONFLICT"
        return 1
    fi
    if echo "$msg" | grep -Fq "[storage-5min]"; then echo "storage-5min";
    elif echo "$msg" | grep -Fq "[storage-30min]"; then echo "storage-30min";
    elif echo "$msg" | grep -Fq "[full-ci]"; then echo "full";
    else echo "smoke"; fi
}

# smoke default
test "$(resolve 'feat: ordinary commit')" = "smoke"

# verify-no-storage resolves to smoke (storage witness smoke only)
test "$(resolve 'feat: bounded [verify-no-storage]')" = "smoke"

# existing markers
test "$(resolve 'feat: x [full-ci]')" = "full"
test "$(resolve 'feat: x [storage-5min]')" = "storage-5min"
test "$(resolve 'feat: x [storage-30min]')" = "storage-30min"

# conflicting markers are rejected
set +e
resolve 'feat: [full-ci] [verify-no-storage]' >/dev/null 2>&1
rc=$?
set -e
test "$rc" -ne 0

set +e
resolve 'feat: [storage-5min] [verify-no-storage]' >/dev/null 2>&1
rc=$?
set -e
test "$rc" -ne 0

echo "profile resolver regression: PASS"
