# Acceptance CI-01

Mandatory:
- Full Release CTest pass on exact SHA.
- ASan+UBSan with leak detection status recorded.
- TSan pass.
- 5-min storage witness pass.
- 30-min storage witness pass (test quota 32GiB).
- Aggregate memory accounting.
- Production quota admission recorded.
- verification-report.json artifact.

Evidence: CI artifacts, not local runs.
