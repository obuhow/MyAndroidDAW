## Summary
What changed and why? Link the relevant Milestone: M1 / M2 / M3.

## Type of Change
`feat` / `fix` / `docs` / `refactor` / `test` / `ci`

## Checklist
- [ ] `core-dsp` builds with `-Wall -Wextra -Wpedantic -Werror` and passes `ctest` (Release).
- [ ] ASan/UBSan and TSan pass when C++ changes.
- [ ] Code is formatted with `clang-format`.
- [ ] No allocation, blocking, or I/O occurs in the real-time audio callback.
- [ ] Documentation / ADRs are updated when architecture is affected.
