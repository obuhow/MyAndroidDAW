# ASan/UBSan CI build recovery

Branch: `fix/asan-build-recovery`. Resolve the candidate SHA from Git/CI.

## Change

The reported `c++: fatal error: Killed signal terminated program cc1plus`
is consistent with resource exhaustion; OOM is not confirmed without runner
diagnostics. Previously the sanitizer build used unlimited `--parallel`.

The ASan/UBSan job now builds with two concurrent tasks. A compiler-killed
signature or build timeout permits one incremental retry with a single task.
Each attempt has a 20-minute timeout and a 30-second forced-termination grace
period. The job has a 90-minute limit. Attempt logs are uploaded as
`core-dsp-asan-ubsan-build-logs` even on failure.

Ordinary compiler failures and explicit cancellation exit without recovery.
Tests and sanitizer failures are not retried. A second failed build fails the
job; this is bounded build recovery, not a workflow/job rerun on a fresh runner.
An OOM that kills the runner itself cannot be recovered by this script.

## Verification

- Eight lightweight shell scenarios PASS: success, compiler killed then success,
  repeated compiler kill, ordinary compiler error, timeout exit, actual hung
  subprocess terminated by GNU timeout, kill-after exit, cancellation exit.
- Bash syntax, workflow YAML parsing and `git diff --check`: PASS.
- No local C++ build or sanitizer run: only CI automation changed.
- Exact-candidate hosted CI remains required; real runner OOM recovery is not
  claimed from the simulated tests. No M5 acceptance gate is advanced.
