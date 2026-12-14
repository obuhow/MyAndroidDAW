# QA-INFRA-ASAN-EVIDENCE-01 — Deferred QA Infrastructure Defect

Status: DEFERRED (not fixed in this gate).

## Problem

`scripts/qa/generate_report.py:236` requires the literal string `detect_leaks=1`
in uploaded ASan Testing logs:

```python
leak_config_ok = "detect_leaks=1" in text or "detect_leaks=1" in os.environ.get("ASAN_OPTIONS", "")
```

The independent auditor classified this as a pre-existing report-generation
defect. The check depends on the literal substring appearing in uploaded logs
rather than on verified sanitizer configuration or test-process environment.

## Required future work

- Reliable sanitizer configuration evidence.
- Actual test-process environment verification.
- Robust report generation.
- Positive and negative report-generation tests.
- Preservation of real sanitizer failure detection.

## Constraints

- Do not implement the fix now.
- Do not weaken sanitizer checks.
- This defect is recorded as a separate QA Infrastructure follow-up and is not
  part of T7.3b.1 acceptance. It does not block T7.3b.1.

## Extended run (T7.3b.2)

Extended run: `49249091279`.

Observed:

- Required sanitizer sub-jobs succeeded.
- Strict Release + manifest succeeded.
- Storage Witness job succeeded.
- Aggregate report failed at Generate report.
- Missing witness-metrics artifact reported in job annotations.
- Five-minute and thirty-minute storage witnesses skipped by the selected
  profile.
- Report-generation script requires leak-configuration evidence and witness
  evidence.
- Raw logs inaccessible.

Do not claim that the exact missing `detect_leaks=1` evidence was
independently observed in this run.

## Extended deferred scope

Extend the deferred infrastructure task to cover:

1. Reliable evidence of actual sanitizer process configuration.
2. Profile-aware mandatory artifact validation.
3. Distinguishing intentionally skipped witnesses from missing required
   evidence.
4. Positive and negative tests for the evidence collector.
5. Preservation of genuine sanitizer and required-witness failure detection.

Infrastructure correction remains required before final M5 release. No
workflows or scripts modified in this gate.

## Context

Recorded during M5-T7.3b.1 final acceptance and integration (QA Release
Engineer role). Architect decision: ACCEPTED — T7.3b.1. Extended during
M5-T7.3b.2 acceptance.
