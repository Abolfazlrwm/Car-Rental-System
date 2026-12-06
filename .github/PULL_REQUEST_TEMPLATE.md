<!--
  Thanks for contributing! Keep the house rules in mind:
  - hand-built data structures only, zero external dependencies
  - file formats stay load-compatible (docs/DATA_FORMATS.md)
  - new rules ship with unit tests (tests/test_main.cpp)
  - `make format` before you push (clang-format, CI checks it)
-->
## What does this PR change?

<!-- one or two sentences: the user-visible behavior and the layer it touches -->

## Why?

<!-- the problem or motivation; link the issue with “Fixes #…” if there is one -->

## Type

- [ ] `feat` — new user-visible capability
- [ ] `fix` — bug fix (please link the issue)
- [ ] `security` — hardening or a vulnerability fix
- [ ] `refactor` / `perf` — no behavior change
- [ ] `test` / `docs` / `build` / `ci` / `chore`

## Checklist

- [ ] `make test` passes (unit tests grow with the change)
- [ ] `make asan` passes (AddressSanitizer + UBSan)
- [ ] `make format` applied (clang-format)
- [ ] Docs updated (README / docs/USAGE.md / docs/DATA_FORMATS.md if formats changed)
- [ ] CHANGELOG.md has a line under **Unreleased**
- [ ] Commit messages follow Conventional Commits (`feat:`, `fix:`, ...)
