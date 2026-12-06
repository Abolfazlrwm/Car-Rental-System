# Development

Everything you need to build, test and verify the project locally.
No dependency management: the only tools are a C++17 compiler and the
platform build system.

## Prerequisites

| Tool | Where used | Version note |
|---|---|---|
| g++ or clang++ | Linux/macOS builds | any C++17-capable release |
| MSVC (Visual Studio) | Windows build | C++17 (`/std:c++17` via CMake) |
| CMake | the CI build matrix | ≥ 3.10 |
| make | Linux/macOS quick path | — |
| clang-format | style enforcement | **pinned 23.1.5** in CI — use the same version locally |
| Emscripten | `make wasm` | pinned 3.1.74 |
| zig 0.13.0 | cross builds (Android, Windows-ARM) | only when cross-compiling |

## Build & test (quick path)

```sh
make                 # car_rental + unit_tests
make test            # build + run the suite (6,253 checks)
./car_rental         # seeded fleet, menu loop
```

## Build & test (CMake — what CI does)

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j
ctest --test-dir build --output-on-failure
```

Every module except `mainApp.cpp` builds once into the `crs_core`
static library that the app and the test runner link (v3.15.0). Two
opt-in switches:

```sh
cmake -B build -DCRS_WERROR=ON     # warnings are errors (tree is clean on GCC 15)
cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DCRS_SANITIZE=ON   # ASan + UBSan
cmake --install build --prefix ~/.local                          # installs bin/car_rental
```

## Tests

`tests/TestFramework.h` holds the dependency-free `CHECK` / `CHECK_EQ`
runner shared by every test file. `tests/test_main.cpp` carries the
suites grown release by release; `tests/test_hardening.cpp` holds the
v3.15.0 regression suites — each replays an audit finding that failed
on v3.14.0 (CSV injection, corrupt-data crashes, the type confusion,
the out-of-bounds status, RBAC gaps, REST helpers, the new features).
New suites can live in their own file: add it to `CMakeLists.txt`'s
`unit_tests` and to `TEST_SRC` in the `Makefile` (CI's raw sanitizer
build compiles `tests/*.cpp`).

## Verification used on every push

| Check | Command | Expectation |
|---|---|---|
| Unit suite | `make test` | `6253 checks, 0 failure(s)`, `ALL TESTS PASSED` |
| Sanitizers | `make asan` | clean run, zero reports |
| Translations | `python3 scripts/check_i18n.py` | every UI string and menu label has a Persian entry |
| Coverage | `make coverage` | gcovr report in `build/coverage/` |
| Style | `clang-format --dry-run -Werror $(git ls-files '*.cpp' '*.h')` | no output (headers are checked too since v3.15.0) |
| Benchmarks | `make bench` | prints measured timings |
| WASM | `make wasm && make wasm-test` | Node smoke: 10/10 PASS |
| Versions | `bash scripts/check_versions.sh` | all declarations agree |

## Scale benchmarks

```sh
python3 scripts/bench_gen.py /tmp/bench/data            # 1,000 customers, 500 cars, 10k bookings
python3 scripts/bench_boot.py build/car_rental /tmp/bench/data
(cd /tmp/bench && car_rental --serve 8301 &) && python3 scripts/bench_rest.py --port 8301
```

See [BENCHMARKS.md](BENCHMARKS.md) for the methodology and the latest
numbers.

## WebAssembly

```sh
source ~/emsdk/emsdk_env.sh    # emsdk 3.1.74
make wasm                      # docs-site/demo/car_rental.js/.wasm
make wasm-test                 # two-phase Node smoke: fresh boot + save
                               # (phase 1, 12 checks), then restore from
                               # browser storage (phase 2, 5 checks)
```

The smoke test (`build/wasm_smoke.js`) drives the actual compiled
program — seeding, login, report export, downloads, clean exit — the
same bundle the GitHub Pages and Vercel demos serve.

## Cross-compiling release assets

The release workflow builds every asset from the pinned zig 0.13.0
toolchain; the same commands work locally:

```sh
zig c++ -target aarch64-linux-musl -O2 -std=c++17 -s -lws2_32 \
  mainApp.cpp manager_system/*.cpp -o car_rental            # Android ARM64
zig c++ -target x86_64-linux-musl -O2 -std=c++17 -s -lws2_32 \
  mainApp.cpp manager_system/*.cpp -o car_rental_x86_64     # Android x86_64
zig c++ -target x86_64-macos -O2 -std=c++17 -s -lws2_32 \
  mainApp.cpp manager_system/*.cpp -o car_rental            # macOS Intel
zig c++ -target aarch64-windows-gnu -O2 -std=c++17 -s -lws2_32 \
  mainApp.cpp manager_system/*.cpp -o car_rental_arm64.exe  # Windows ARM64
```

`-lws2_32` matters on the Windows target: the mingw-w64 linker
ignores MSVC's `#pragma comment(lib)`, so the REST server's winsock
calls need the import library named explicitly.

## Conventions

- **Formatting is CI-enforced** — run `clang-format -i` (23.1.5)
  before committing; the check job fails otherwise. The long Persian
  block at the end of the `I18n.cpp` table is fenced with
  `// clang-format off`: clang-format never converges on it.
- **Every UI string is translated** — add the Persian entry to the
  table in `I18n.cpp`; `scripts/check_i18n.py` (CI) lists what is
  missing. New menu options go into `manager_system/Menus.h` with the
  next free number.
- **Version declarations must agree** — `APP_VERSION` in
  `mainApp.cpp`, `project(... VERSION ...)` in `CMakeLists.txt` and
  `CITATION.cff` are cross-checked by a CI job and
  `scripts/check_versions.sh`.
- **Tests accompany features** — each release's CHANGELOG entry
  lists the checks added; the suite total appears in the release
  notes.
- **Zero dependencies is a design rule** — a new feature needs a
  hand-rolled implementation (see [../README.md](../README.md)'s
  principles section) before it needs a library.

## CI notes for maintainers

- CI runs one-at-a-time per ref and never cancels in-progress work
  (`cancel-in-progress: false`) — macOS runners on the free pool can
  queue for many minutes and a cancelled job costs a re-run.
- A macOS job that GitHub cancels while queued is an infra flake, not
  a code failure: re-run only it with
  `gh run rerun <run-id> --failed` (or the API
  `POST /actions/runs/{id}/rerun-failed-jobs`). Every job now carries
  a `timeout-minutes` cap so a hung runner cannot burn the hour.

## Release flow (maintainers)

1. `scripts/check_versions.sh` green, full suite green, WASM smoke green.
2. CHANGELOG entry + release notes drafted (`scripts/release_notes_*.md`).
3. Tag `vX.Y.Z` and push — `release.yml` builds all nine assets,
   attaches them with `SHA256SUMS.txt`; `docker.yml` publishes the
   GHCR image.
4. Verify: asset count, checksums, Docker pull, Pages/Vercel demo.
