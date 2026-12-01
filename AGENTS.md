# Agent Contract

## Project context
- Android DAW: Kotlin + Jetpack Compose, JNI, C++20/Oboe, and an isolated `core-dsp` module.
- Target hardware: Xiaomi Pad 7 + Focusrite Scarlett Solo 3rd Gen.
- Read `docs/ARCHITECTURE.md` for design context before changing architecture or audio code.

## Non-negotiable invariants
- In the real-time audio callback (`onAudioReady`), never allocate (`new`, `malloc`, growing containers such as `std::vector::push_back`), lock a mutex, perform file I/O or system calls, or call JNI.
- `core-dsp` must not depend on Android SDK or Oboe and must build on Linux x86_64.
- Use strict C++20. Compile with `-Wall -Wextra -Wpedantic -Werror`; do not suppress warnings to make a build pass.
- Keep real-time work bounded; allocate buffers and prepare state before starting audio.

## Workflow and context budget
- One task per branch: `feat/...`, `fix/...`, `docs/...`, or `chore/...`.
- Do not read the entire repository. Start from `docs/ARCHITECTURE.md` and open only relevant files.
- Keep changes scoped; do not commit generated build output, temporary files, or unrelated edits.
- Use Conventional Commits, for example `feat(core-dsp): ...`, `fix(app): ...`, `docs(adr): ...`, `ci: ...`.

## Before committing
1. Check C++ formatting with `clang-format`.
2. Build and run `ctest` in Release with `-Werror`.
3. If C++ changed, build and run `ctest` under ASan/UBSan and TSan.
4. Check `git status`; only intended source/documentation changes may remain, with no temporary files or build artifacts.
