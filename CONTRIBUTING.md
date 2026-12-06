# Contributing to Car Rental System

Thanks for your interest in improving the project! This repo is a
dependency-free C++17 codebase, so everything you need is a compiler.

## Getting started

```bash
git clone git@github.com:Abolfazlrwm/Car-Rental-System.git
cd Car-Rental-System
make            # builds car_rental + unit_tests
make test       # 6,200+ checks must pass before anything else
```

CMake works too: `cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j`.

## Ground rules

- **C++17, zero external dependencies.** The hand-written containers in
  `basic_structures/` are the point of the project — do not replace them
  with `std::` equivalents.
- **Every bug fix ships with a regression test** — in `tests/test_main.cpp`
  or a suite file of its own (`tests/test_hardening.cpp` holds the v3.15.0
  audit regressions). The suite has caught real bugs (segfaults, income
  double-counting, fake renewals, a use-after-free in a draft) and should
  keep doing so. Run `make asan` for anything that touches ownership.
- **Every UI string gets a Persian translation** in `manager_system/I18n.cpp`;
  `python3 scripts/check_i18n.py` lists what is missing.
- New data reaching the facade is validated (`Validation.h`) and every
  privileged operation checks a permission (`Permissions.h`).
- `RentalManager` is the facade for the business layer; keep console I/O
  inside `mainApp.cpp` only.
- Match the existing style (`make format` with clang-format 23.1.5;
  comments explain *why* not *what*).

## Commit messages

We follow [Conventional Commits](https://www.conventionalcommits.org/):
`feat:`, `fix:`, `refactor:`, `test:`, `docs:`, `build:`, `ci:`, `chore:`.

## Pull requests

- One topic per PR; keep the diff reviewable.
- CI must be green (GCC + Clang + MSVC, sanitizers, WASM, format,
  translations, versions).
- If you change user-visible behavior, update the README, `docs/USAGE.md`
  and the CHANGELOG's *Unreleased* section.
