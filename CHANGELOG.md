# Changelog

All notable changes to the Car Rental System are documented in this file.
The detailed v1.0 → v2.0 story lives in
[docs/IMPROVEMENTS.md](docs/IMPROVEMENTS.md).

## [Unreleased]

- Failed state-file replacements no longer delete the destination. Saves use
  an exclusively reserved staging directory and leave existing temporary
  files alone.
- The unit runner now uses a separate working directory per invocation, so
  it can run alongside another suite or from a directory containing real data.

## [3.15.0] — 2026-12-07

An engineering-audit release: every finding below was reproduced
against v3.14.0 (sanitizer harness, live binary, or both) before it was
fixed, and each fix has a regression test in `tests/test_hardening.cpp`.
Suite: **6,253 checks** (5,674 in v3.14.0), clean under ASan + UBSan.
See [SECURITY.md](SECURITY.md) for the vulnerability summary.

### Security

- **CSV injection → privilege escalation (critical).** `users.csv` was
  written with raw usernames and split on `,`; self-registering
  `mallory,<salt>,<hash>,Manager,…` produced a Manager account with an
  attacker-chosen password after the next save/load. Every data file
  now goes through one RFC 4180 codec (`Csv.h`), and new usernames,
  car names and amounts are validated (`Validation.h`).
- **Memory corruption from data files.** A reservation row naming a
  Staff/Manager account was cast to a customer (heap overflow on the
  next return); an out-of-range car status indexed the analytics arrays
  out of bounds. Both are refused or repaired by the new loader.
- **Facade authorization completed.** Adding cars, maintenance
  transitions, deliveries, returns, backups, the license review and the
  income report had no permission check, so a customer could, e.g.,
  process their own return and skip the late fee. All are gated and
  audited; new permissions `manage-fleet` and `manage-data`;
  `VIEW_AUDIT_LOG` is finally enforced.
- **Passwords**: PBKDF2-HMAC-SHA256 at **600,000 iterations** (OWASP
  2023), self-describing hashes (`pbkdf2_sha256$600000$…`), legacy
  100k digests re-hashed on the next login; new passwords need 8+
  characters; input is not echoed on terminals.
- **Login**: one failure message and equal hashing work for unknown
  users and wrong passwords (no enumeration); a manager cannot block
  their own account or the last active manager.
- `constantTimeEquals` ignored a length gap of 256 bytes; the REST
  token check and password verification now share one fixed routine.
- **REST**: per-connection timeouts and a header deadline (one idle
  client blocked the server for everyone, forever), SIGPIPE-safe
  partial-send loop, route exceptions → 500, DNS-rebinding guard
  (loopback `Host` required in open loopback mode), sanitised log lines
  (decoded `%0a`/`%1b` reached the console), `no-store` / `nosniff`
  headers, the token from `CRS_API_TOKEN` (arguments show in `ps`), an
  honest startup banner with a warning for open non-loopback binds,
  and a `const RentalManager &` router.
- Docs: REST bearer authentication is opt-in, `/health` stays public,
  the API exposes operational and audit data, and TLS belongs in a
  trusted reverse proxy; the Docker example binds the container
  interface and passes the token through an env file.

### Fixed

- A comma in a car name, or any malformed number, threw out of
  `loadData()` and killed the program at every start. Loading never
  throws on content now: broken rows are skipped, damaged counters
  reset, and the console shows a load report; the untouched originals
  are copied to `data/backups/load-repair-<timestamp>/` first.
- **Maintenance history was never persisted** (the log was empty after a
  restart while the cost total remained) — new `data/maintenance.csv`.
- **Money lost precision on every save** (six significant digits:
  123456.78 → 123457). State files keep exact values; reports and
  `report.json` print cents.
- **Non-atomic saves**: files were truncated in place with no error
  check. Saves are now temp-file + verify + rename, and failures are
  reported — "Save & logout" and "Exit" used to print "Data saved"
  regardless.
- **EOF looped forever** while logged in: a customer session repeated
  its menu ~75,000 times a second and a manager session created a new
  backup folder every second. EOF now saves and exits (CI-pinned).
- **License compliance bypass**: moving a booking, shifting a series or
  joining a waitlist past the license expiry was allowed; waitlist
  promotion skips wishes the license no longer covers.
- **Renewal** was refused whenever any other booking existed (a booking
  two months out blocked a one-day extension); only an overlap refuses
  now, naming the latest possible return.
- **`GET /pickups` always returned an empty list** (it called the
  customer-only view without a session); it serves the fleet-wide desk
  view with booking ids.
- **The Persian UI showed the whole manager menu in English** since
  v3.12.0 (one translation key per menu); menus are now translated
  label by label and CI checks that every UI string has a Persian
  entry. The browser "session restored" line was untranslated too.
- "Serve waitlist" named the customer of the car's earliest booking
  instead of the one just booked.
- Cancelling a series left the car RESERVED with an empty queue.
- `returnCar` accepted a return before the pickup day;
  `Date::parseFlexible` narrowed oversized legacy serials into garbage
  dates; `AuditLog::loadCSV` appended instead of replacing; malformed
  ledger dates could throw out of the monthly report; NaN costs slipped
  past the `cost < 0` check; customers could book a pickup in the past.
- The repository tracked both `PULL_REQUEST_TEMPLATE.md` and
  `pull_request_template.md` (phantom changes on Windows/macOS), and
  duplicate issue templates.

### Added

- **Cancel a booking** (customer option 14) — the freed window goes to
  the waitlist.
- **Change my password** (customer 15, staff 10, manager 25); **reset a
  user's password** (manager 26); **user directory** (manager 27).
- **Offline recovery**: `car_rental --reset-password USER`.
- **Re-price a car** (manager 28) and **retire a car** (manager 29),
  backed by a new `AVLTree::erase()` with rebalancing.
- **Invoice at the desk**: processing a return prints the full priced
  invoice and the points earned.
- **Autosave** after every action that changed state.
- Menus grouped by topic (numbers unchanged).
- Report exports neutralise formula-looking cells (OWASP CSV
  injection); `payBill` and renewals are audited.
- `scripts/check_i18n.py` and the benchmark harnesses
  `scripts/bench_gen.py`, `bench_boot.py`, `bench_rest.py` (the latter
  three were cited by the docs but never committed).

### Changed

- Build: the core compiles once as a `crs_core` library; opt-in
  `CRS_WERROR` / `CRS_SANITIZE`; install rule; the tree is warning-free
  on GCC 15. Tests share `tests/TestFramework.h`; scratch cleanup no
  longer shells out to `rm -rf` (a no-op on Windows).
- CI checks header formatting, Persian translation completeness, EOF
  handling for every role, the REST rebinding guard, idle-client bound
  and clean SIGTERM exit.
- Docker: `/workspace` is writable for any uid so the image runs with
  `--user`; the docs recommend it.

### Performance

- PBKDF2 (100k iterations) 236 ms → 60 ms with bit-identical output;
  the ASan suite 420 s → 38 s.
- Validated loading of 10,000 bookings: 11.1 ms (9.4 ms unvalidated in
  v3.14.0); see [docs/BENCHMARKS.md](docs/BENCHMARKS.md).

### Upgrade notes

- No migration needed; v3.14 data loads as is.
- Password hashes upgrade to 600k iterations on each account's next
  login — v3.14.x cannot verify upgraded hashes, so keep a backup if you
  might downgrade.
- The REST server answers `403` to non-loopback `Host` headers in open
  loopback mode — use `http://127.0.0.1:PORT` or set a token.

## [3.14.0] — 2026-12-03

### Added

- **Bearer-token authentication for the REST API** —
  `--token=SECRET` makes every endpoint except `/health` require
  `Authorization: Bearer SECRET`. Constant-time token comparison
  (hand-rolled, unit-tested), `401` answers with a
  `WWW-Authenticate: Bearer` challenge, the token never reaches a log
  line. Without `--token` behaviour is unchanged. (16 new checks)
- **Browser persistence for the WASM demo** — the interactive demo
  mirrors the six state files into `localStorage` on every save and
  restores them on reload, entirely client-side; the Restart button
  is now a real reset (confirm + wipe). The Node smoke grew a second
  phase that boots from the stored state and logs in (12 + 5 checks).
- **Scale & load benchmarks** — `docs/BENCHMARKS.md` gains measured
  whole-system numbers (10,000-reservation dataset: 9.6 ms
  boot-to-listening, 20.6 MiB RSS, REST p50s from 0.13 ms) with a
  documented methodology and honest limitations. Generators live in
  `scripts/bench_*.py`.

### Changed

- **CI resilience** — every job carries `timeout-minutes`; the
  workflow runs one-at-a-time per ref with
  `cancel-in-progress: false`, after macOS jobs were twice cancelled
  by the free runner pool while queued. The rerun procedure is
  documented in `docs/DEVELOPMENT.md`.

## [3.13.0] — 2026-12-01

### Added

- **`--bind` for the REST server** — `--serve` still listens on
  127.0.0.1 by default, but `--bind=0.0.0.0 --serve=8080` (or any
  numeric IPv4) makes the read-only API reachable beyond localhost,
  which is what a `docker run -p` publish needs. The dotted-quad
  parser is hand-rolled (no `inet_pton`) and unit-tested (8 checks).
- **Five documentation pages** — [Architecture](docs/ARCHITECTURE.md)
  (layering, container ownership, booking path, Mermaid diagram),
  [REST API](docs/API.md) (every endpoint with real JSON),
  [Development](docs/DEVELOPMENT.md) (build/test/sanitizers/WASM/cross
  builds), [Deployment](docs/DEPLOYMENT.md) (desktop, Docker,
  Termux, reverse proxy, upgrades) and [FAQ](docs/FAQ.md) — plus a
  documentation index in the README.
- **Release checksums** — tagged releases now ship a
  `SHA256SUMS.txt` over all assets.

## [3.12.0] — 2026-11-23

### Added

- **Driving-license compliance** — customers carry a license expiry
  (recorded by the manager). A recorded expiry that has passed — or
  that ends before the planned return — refuses new bookings, whole
  recurring series (checked against the LAST occurrence) and rental
  extensions, each refusal audited as `license.blocked`. Customers
  without a recorded expiry keep the legacy behaviour, so older data
  files keep booking unchanged. The manager's new option 22 reviews
  everything expired or expiring within 30 days and records updates.
- **Fleet service tracking** — every car carries an odometer and a
  service interval (default 10,000 km). Manager option 23 shows the
  fleet most-urgent-first (overdue before due), records forward-only
  odometer entries and marks services done; both land in the audit
  trail as `service.odometer` / `service.done`.
- **One-command backups** — manager option 24 copies all six state
  CSVs into `data/backups/<timestamp>/` (audited as `data.backup`).
- **Wider release matrix** — the release workflow now also builds a
  static `android-x86_64.tar.gz` (Intel Android devices/emulators)
  and a `windows-arm64.zip` (Windows-on-ARM), both cross-compiled
  with the same pinned zig toolchain.
- **users.csv / cars.csv** gained the new columns; legacy files still
  load (unchecked licenses, 10,000 km intervals, nothing due).

### Tests

- 35 new checks: the pure license states, every booking-path refusal
  (single, series-last-occurrence, renewal), the expiry review list
  ordering, odometer validation and the CSV round-trip of both new
  column groups, plus legacy-file loads and the backup copy.

## [3.11.0] — 2026-11-23

### Added

- **Every report export now downloads from the live demo** — the
  `EM_JS` hand-off extends beyond the PNG/PDF reports: option 10
  offers all four written files (fleet / bookings / loyalty CSVs +
  `report.json`) and option 17 offers the monthly CSV. The download
  chips serve real `text/csv` / `application/json` Blobs alongside
  the existing `image/png` / `application/pdf` ones — five formats,
  zero JavaScript re-implementation.
- **WASM smoke test expanded** — the Node session now runs option 10
  first and asserts five hand-offs: the three CSV names, the JSON
  (`{` first byte), and the consolidated PDF (`%` first byte,
  size > 800 KB).

## [3.10.0] — 2026-11-23

### Added

- **Report downloads in the live WebAssembly demo** — the browser
  build now hands every report the program saves (manager options
  18-21) to the demo page: the file appears under the terminal as a
  one-click download chip (name + size) with a toast, and downloads
  as a real `image/png` / `application/pdf` Blob. The hand-off is a
  tiny `EM_JS` bridge that copies the bytes out of the WASM heap —
  the C++ paths (renderers, writers, the consolidated PDF) are the
  exact ones the desktop binary uses, so nothing is re-implemented
  in JavaScript.
- **WASM smoke test extended** — the Node session now logs in as the
  manager, saves the consolidated PDF (option 21) and asserts the
  hand-off: exactly one offer, the right file name, `%`-1.4 header
  byte, size > 800 KB.

## [3.9.0] — 2026-11-23

### Added

- **Consolidated PDF report (manager option 21)** — one printable
  `reports/all_reports_YYYY-MM.pdf`: a cover page plus one full page
  per report (monthly, loyalty, dashboard), each embedded from the
  very same `png::render*` functions the PNG files use. Hand-rolled
  writer (objects, xref, trailer): still zero dependencies, ASCII
  text contract, deterministic bytes — no timestamps.
- **Binary REST endpoints** — `GET /reports/monthly.png`,
  `GET /reports/loyalty.png`, `GET /reports/dashboard.png` and
  `GET /reports/all.pdf` serve the same rasters straight from
  memory (`image/png`, `application/pdf`), sharing the 400/404
  parameter discipline of the JSON routes.
- **Renderer refactor** — Png now exposes `render*` builders and
  `encodePng`, so the TUI, the PDF and REST share one code path
  per report; nothing can drift apart.
- **22 new suite checks** (5,562 → **5,584**): the PDF structure
  (four pages, three embedded images, xref/trailer, byte
  determinism), invalid-month rejection, and every binary
  endpoint over the seeded fleet.

## [3.8.0] — 2026-11-23

### Added

- **Loyalty overview as PNG (manager option 19)** — the program
  snapshot (totals, top member, members per rank) as
  `reports/loyalty_overview.png`, from the same `LoyaltyOverview`
  the console screen renders.
- **Analytics dashboard as PNG (manager option 20)** — the same
  `AnalyticsReport` as the screen (fleet composition, price buckets,
  active bookings per car, waitlist depth, upcoming pickups,
  chase-ups) as `reports/dashboard.png`.
- **API contract hardened:** every PNG writer clears `errorOut` on
  success — a stale error can no longer leak into a later call.
- **14 new suite checks** (5,548 → **5,562**): both new rasters
  (deterministic bytes, signature, empty-state renders) and the
  dashboard slices verified against a live booking.

## [3.7.0] — 2026-11-23

### Added

- **Monthly report as PNG (manager option 18)** — a dependency-free
  PNG encoder (hand-rolled CRC32, Adler32 and STORED-deflate zlib
  framing; glyphs rasterised from DejaVu at build time into
  `PngFont.h`) renders the same numbers as the screen — figures plus
  per-car and per-day bars — into `reports/monthly_YYYY-MM.png`.
- **Read-only REST API (`--serve [port]`)** — a hand-rolled HTTP
  server bound to 127.0.0.1 (POSIX sockets / Winsock, still zero
  dependencies) exposing `/health`, `/version`, `/cars`,
  `/cars/{name}`, `/cars/{name}/reservations`, `/stats`, `/loyalty`,
  `/audit?limit=N`, `/pickups?days=N` and `/monthly?year&month` as
  JSON. GET-only by design: mutations stay in the TUI; the pure
  router is unit-tested without sockets; the wasm build compiles the
  router but reports `serve()` unavailable.
- **48 new suite checks** (5,500 → **5,548**): CRC/Adler known
  vectors, PNG byte-level validity (signature, IHDR geometry, chunk
  CRC, IEND), deterministic report bytes, request-line and query
  parsing, every endpoint's status and body, wire serialisation, and
  a regression net pinning the FA translation of the three big menus.
- **CI**: a REST smoke job curls `/health`, `/cars` and `/monthly`
  against a live `--serve` process on every push.

### Fixed

- **v3.6.0 regression:** the i18n byte-splitter could swallow a
  space at a chunk boundary, corrupting some table keys so the FA
  menus silently fell back to English. The table is rebuilt from a
  canonical list with a space-preserving splitter, and the suite now
  pins the three menu translations so this class of bug cannot ship
  again.

## [3.6.0] — 2026-11-23

### Added

- **Persian interface (`--lang fa`)** — the whole interactive layer
  (menus, prompts, tables, reports) speaks Persian through a new
  `manager_system/I18n` string table (~260 English-keyed entries) with
  a graceful English fallback for every string the suite pins. The
  choice persists in `data/lang.txt`; `--lang en` switches back. The
  default stays English and `--help` / `--version` / the guided demo
  always speak English, so the CI contract greps stay byte-stable.
- **Docker + GitHub Packages** — a two-stage Dockerfile ships the app
  as `ghcr.io/abolfazlrwm/car-rental-system` (multi-arch amd64 + arm64,
  `latest` + per-release tags), published by a new `docker.yml`
  workflow with a version smoke test:
  `docker run -it ghcr.io/abolfazlrwm/car-rental-system`.
- **24 new suite checks** — `--lang` parsing (both flag forms + usage
  error) and the I18n table (fallback, translation, unknown languages,
  persistence round-trip) are pinned; the suite grows 5,476 to
  **5,500 checks**, still 0 failures.

### Changed

- README: Persian UI + Docker sections; suite badge 5,500 checks; the
  repo description and topics follow the same story.
- Windows console builds set the UTF-8 output code page and MSVC
  compiles with `/utf-8`, so Persian screens print correctly there.

### Notes

- Domain strings the core returns (booking conflicts, waitlist
  failures, discount notes) stay English by design: the unit tests
  pin their exact bytes; the interaction layer around them is fully
  translated.

## [3.5.0] — 2026-11-22

### Added

- **Android / Termux asset** — a fully static ARM64 build
  (`car_rental-android-arm64.tar.gz`, ~0.9 MB, zig + musl): copy it to
  Termux and run — no packaging, no dependencies, no install step. CI
  cross-compiles it and smoke-tests the binary under qemu (version
  banner, seeded fleet, clean Exit).
- **macOS split by architecture** — `car_rental-macos-arm64.tar.gz`
  (Apple Silicon, native runner) and `car_rental-macos-x64.tar.gz`
  (Intel, zig cross-compile) replace the single `macos.tar.gz`.
- The release matrix is now **seven assets**: Windows x64, Linux x64,
  Linux ARM64 static, macOS arm64 + x64, Android ARM64 static, and the
  WebAssembly browser bundle — one download story for every platform,
  plus the in-browser demo that needs nothing at all.

### Changed

- LICENSE copyright years (2025–2026); the repo description and topics
  now reflect the 5,476-check suite and the platform matrix.

## [3.4.0] — 2026-11-22

### Added

- **Guided demo (`--demo`)** — the binary now explains itself: one
  narrated, self-playing walkthrough of a full shift (book →
  change-a-booking → deliver → late return with penalty → manager
  income & monthly reports), built on the same `readLine()` a human
  types into. Dates derive from today's clock so the booking is always
  fresh; the fleet is fresh and in-memory, so `./data` is never read or
  written; narration banners separate the beats. One implementation
  serves desktop and browser (thread sleep vs Asyncify sleep), the demo
  page grows a **▶ Auto-play demo** button that starts the program with
  the same flag, and CI plays the demo on every push — which also locks
  the script to the menus (any drift fails the build).
- **docs/DESIGN.md** — why each data structure was chosen and the
  complexity trade-offs behind them.

### Security

- Password storage upgraded from `SHA256(salt + password)` to
  **PBKDF2-HMAC-SHA256** (RFC 2898) over 100,000 iterations, built on the
  repo's own SHA-256 primitive (HMAC per RFC 2104) — no new dependencies.
- The per-user salt is now 16 raw bytes from the OS CSPRNG
  (`std::random_device`), hex encoded; the old code seeded an mt19937_64
  generator from it, which is not CSPRNG output.
- `verifyPassword` uses a byte-wise constant-time comparison.
- Known-answer vectors (independently computed with Python
  `hashlib.pbkdf2_hmac`) pin the derivation in the test suite.
- Migration note: rows in `users.csv` written by older versions used the
  single-hash format and will no longer verify; reset those passwords
  (they re-derive on next `setPassword`).

### Fixed

- CI: clang-format cleanups at the new SHA-256 call sites; the gcovr
  coverage job tolerates suspicious-hit quirks so coverage stays green.
- The suite lowers the PBKDF2 iteration count through a clamped test
  hook (`User::setIterationsForTesting`) — its hundreds of login
  attempts no longer run at the production 100,000 iterations, taking
  the AddressSanitizer job from ~30 minutes back to seconds; the
  constant-time comparison also no longer reads past the shorter
  string's bytes.
- The GitHub Pages deploy now rebuilds the embedded WebAssembly demo
  binary at deploy time (emsdk, `make wasm`) and triggers on source
  changes, so the live demo — including the ▶ Auto-play button — always
  runs the current HEAD, never a stale bundle.


## [3.3.1] — 2026-11-20

### Added

- **Unit-test coverage, measured and published** — a new `make coverage`
  target builds the suite with GCC `--coverage` instrumentation, runs
  ctest and writes `build-cov/coverage.txt` + a Cobertura XML via gcovr:
  **92% line coverage** across the `manager_system` modules and headers
  (the interactive console layer is proven by the CLI-contract job). A
  CI job re-proves it on every push and publishes the per-file report
  as a build artifact.
- **Version-consistency gate** — `scripts/check_versions.sh` fails the
  build if the CHANGELOG release heading, the CMake `project()` version,
  `CITATION.cff` and the app's `--version` string disagree; CI runs it
  on every push, so a release can never ship with mismatched versions.
- **Fresh demo GIF** — the README hero animation is re-recorded from the
  live WebAssembly demo (book → change-a-booking → deliver → late
  return with penalty → manager income & monthly reports), so it shows
  the v3.x features instead of the v2-era build.
- **`.editorconfig`** — shared editor basics (UTF-8, LF, indentation per
  file type) for every contributor.

### Changed

- The Emscripten smoke test in CI now runs through `make wasm-test` —
  the same recipe contributors can run locally — instead of an inline
  compiler invocation.
- README: table of contents, a coverage badge, the stale test count in
  the suite transcript (5416 → 5435) and new `make` one-liners.

## [3.3.0] — 2026-11-19

### Added

- **Live browser demo** — the compiled binary itself, no install: the
  same `mainApp.cpp` + `manager_system/*.cpp` compiled to WebAssembly
  (Emscripten, `make wasm`) and served on the project's GitHub Pages at
  `/demo.html`. Same menus, same hand-built structures, same audit
  trail, against an in-memory fleet that seeds itself on load; the
  terminal is xterm.js (vendored, so the zero-dependency promise
  stands). The desktop build only swaps the input backend of
  `readLine` — the browser build polls for a full line through
  `emscripten_sleep` (Asyncify), so the program never spins and never
  sees EOF. Every push re-proves the compile + a scripted end-to-end
  session in CI, and the landing page leads with the demo button.
- **`--no-color` and `NO_COLOR`** — plain output for pipes, logs and
  CI, through a new pure parsing module `manager_system/Cli.h`
  (unit-tested like everything else: `--help`/`-h`, `--version`/`-v`
  with documented precedence, unknown options failing while naming
  the argument). The help screen now points at the browser demo.

### CI

- The OS matrix the README promises is now proven: ubuntu + macOS +
  Windows builds with CMake and ctest on every push.
- **CodeQL** static analysis (cpp) runs weekly and on PRs.
- **Release assets** build automatically on every version tag: native
  binaries for Linux / macOS / Windows plus the WebAssembly demo
  bundle, attached straight to the GitHub Release.
- A **clang-format check** reports style drift; `make format`
  (clang-format 23) was applied across the codebase once.
- Community files: issue/PR templates and `CITATION.cff` for coursework
  citations.

### Tests

- Suite grown from 5,416 to **5,435 checks** (+19) — a new suite,
  "Cli: argument parsing" (defaults, help/version forms and their
  precedence, `--no-color` combinations, unknown options and mistaken
  file arguments), plus the CLI contract is asserted end to end in CI.

## [3.2.0] — 2026-11-14

### Added

- **Change a booking** — moving plans no longer means cancelling and
  re-booking. Customer menu option 13 moves ONE booking to a new
  window, or shifts a WHOLE series: the next pickup lands on the
  date the customer types and the rest keep their plan spacing. The
  move is availability-checked with the booking lifted out of the
  schedule first — its old slot never stands in the way of its own
  new dates — and a refusal (an overlapping range, a pickup already
  in the past, new dates in the past, a booking already handed
  over) leaves everything untouched and says exactly why. Series
  moves are atomic like their creation: one clashing occurrence
  moves nothing and the error names it (`Occurrence 3`). The rental
  that is out right now cannot move — you cannot un-drive a car —
  and its served window still blocks every move onto it. The id and
  the arrival order survive: only the two date columns change, the
  price is re-quoted on screen with the current rank, the reminders
  (3.1.0) follow the new dates on their own, and both moves land in
  the audit trail as `reservation.moved` / `recurring.moved`. No
  file format changes.

### Tests

- Suite grown from 5,258 to **5,416 checks** (+158) across two new
  suites: "Reschedule: change-of-plans move rules" (a pickup due
  today can still move, the past never can, sane new windows only)
  and "RentalManager: change-a-booking flow" (end to end: the move
  itself, the same-range self-move that must not clash with itself,
  unknown and foreign ids, a clashing new range refused with the
  booking untouched, moves into the past, a pickup due today, the
  handed-over booking and its served window, the stale never-served
  pickup, a series shift with spacing kept, the zero-shift refusal,
  the atomic series clash, ownership and the customer gate, and the
  move surviving save/load). Still zero dependencies, still
  leak-free under ASan + UBSan.

## [3.1.0] — 2026-11-13

### Added

- **Pickup reminders** — the customer hears about everything due
  this week without asking. Signing in and opening "My reservations"
  both print a `PICKUP REMINDERS | next 7 days` block when pickups
  are due: soonest first, one line per booking — its id, the car,
  the pickup day and how far out it sits (`today`, `tomorrow`,
  `in N days`), with the `[series #id]` tag on series occurrences.
  The rules live in the pure layer (`Recurring.h`, same layering as
  the plan maths): a pickup reminds from the moment it is bookable
  until it is served — `today` still reminds (the car is due back
  before it goes out again), the past never does, and the booking
  that is OUT right now never reminds — it was already handed over;
  its later series occurrences do. Cancelling a series clears its
  reminders in one step, and non-customers hold no reminders at
  all. No file format changes — reminders are a read-only view
  over the bookings that already exist.

### Tests

- Suite grown from 5,179 to **5,258 checks** (+79) across two new
  suites: "Recurring series: reminder maths" (horizon filter, desk
  phrasing, ordering) and "RentalManager: pickup reminders" (a
  pickup due today, series tags riding along, hand-overs silencing
  the screen, returns, one-step cancellation, and the far one-off
  only a wide horizon can see). Still zero dependencies, still
  leak-free under ASan + UBSan.

## [3.0.0] — 2026-11-11

### Added

- **Recurring reservations** — when booking, choose a plan
  (weekly / biweekly / monthly) and how many times (2–8): the same
  car and duration are booked again one plan step later, as many
  times as requested. The whole series is created ATOMICALLY — a
  mid-series clash with an existing booking leaves nothing behind
  and names the offending occurrence. Monthly pickups re-derive
  from the first start with day-of-month clamping (Jan 31 lands on
  Feb 28, Mar 31, Apr 30…). Every occurrence carries the shared
  series tag (a new column in `reservations.csv`, loaded tolerantly
  from pre-3.0.0 files); "My reservations" lists each occurrence
  with its `[series #id]` and cancels the still-queued ones in one
  step — the occurrence already handed over stays, because you
  cannot un-drive a car. Audited as `recurring.created` /
  `recurring.cancelled`.
- **Dynamic discounts** — invoices are priced by one pure engine
  (`Pricing.h`): a LONG-RENTAL rate from the booked days (3+ days
  3%, 7+ days 7%, 14+ days 12%, 30+ days 18%) and a RANK rate from
  the tier held at return (Silver 3%, Gold 6%, Platinum 10%),
  stacked multiplicatively so discounts never compound past 100%.
  Late days stay at the raw daily rate — a discount never softens a
  penalty. A confirmed booking prints the estimate from the very
  same engine; a discounted return announces the amount at the desk
  and lands in the trail as `discount.applied`; loyalty points
  accrue on the invoiced (discounted) total.
- **Rental history + monthly report** — every processed return now
  enters an append-only ledger, `data/rental_history.csv`, with the
  full invoice breakdown. The manager menu grows option 17 (after
  exit, so no scripted flow re-numbers): rentals completed, revenue
  booked with the discounts-given and late-fee split, distinct
  customers, revenue by car as ASCII bars, returns per day and the
  busiest day — plus the same numbers as
  `reports/monthly_YYYY-MM.csv`. The screen is gated by
  `view-analytics`, the export by `export-reports`, both audited.
  The demo walkthrough now ends with the manager reading the
  current month.

### Changed

- **Invoice totals carry discounts now** — every pinned invoice in
  the suite was re-derived from the rate tables (a 5-day Benz
  booking bills 846.81 instead of 900.00 for a seeded Silver
  member); the parisa loyalty story books a 60-day rental so it
  still crosses into Silver mid-history.

### Fixed

- `Car::dropReservation()` freed a booking BEFORE draining its
  heap, so `extractMin()` re-heapified through freed memory — a
  latent use-after-free surfaced by the series-cancellation flow
  under AddressSanitizer, fixed by draining first and freeing last.

### Tests

- Suite grown from 4,896 to **5,179 checks** (+283) across seven new
  suites: recurring plan maths, recurring series end to end,
  discount maths, discounted invoices, the history ledger and its
  CSV round-trip, the monthly builder, and the monthly report flow
  (gating, byte-checked CSV export, persistence). Still zero
  dependencies, still leak-free under ASan + UBSan.

## [2.9.0] — 2026-11-09

### Added

- **Loyalty CSV report** — the export option now also writes
  `reports/loyalty_report.csv`: header + one username-sorted row per
  customer (derived rank, spendable vs lifetime points, completed
  rentals, points still missing for the next rank). Two exports of
  the same state are byte-identical — the same diff-friendly rule
  the fleet sheet and the JSON member array follow. Gated by
  `export-reports` like every other report file.
- **Rank-up notifications** — a return that crosses a rank threshold
  is announced at the desk ("Rank up! parisa crossed into Silver")
  and lands in the audit trail as `loyalty.rankup`
  (`parisa Bronze -> Silver`). The manager's program overview grew a
  "Recent rank-ups" section listing the five newest promotions,
  straight from the trail.

### Tests

- Suite grown from 4,877 to **4,896 checks**: rank-up detection is
  pinned on both sides (Bronze → Silver announced and audited with an
  ISO date; Silver → Silver and Bronze → Bronze silent, the notice
  cleared), the CSV report is byte-compared in three shapes
  (populated, header-only for an empty program, denied for staff
  with the refusal audited) — still zero dependencies, still
  leak-free under ASan + UBSan.

## [2.8.0] — 2026-11-09

### Added

- **Loyalty standings in the JSON report** — `reports/report.json`
  now carries a `loyalty` section next to `stats`, `fleet` and
  `bookings`: the program snapshot (members per rank, outstanding
  points, their bill-credit liability, the deterministic top member)
  plus one row per customer — username, derived rank, spendable and
  lifetime points, completed rentals and the points still missing
  for the next rank. Member rows are username-sorted, so the array
  is stable regardless of hash-table walk order.
- The section is built by the new facade method
  `computeLoyaltyOverview()` — the very computation the manager's
  program overview renders — so the file and the screen can never
  drift apart, the same one-computation principle the stats block
  has followed since v2.4.0. The interactive screen stays gated by
  `view-analytics`; the export is permission-checked upstream by the
  manager menu that offers it.

### Tests

- Suite grown from 4,804 to **4,877 checks** (a dedicated JSON suite
  drives points through the REAL accrual flow — reserve → deliver →
  return — and pins the earned standing inside the file; the empty
  and seeded-system export tests now also verify the loyalty
  section, all-zero for a fresh program and equal to `ali`'s seeded
  Silver standing for the demo fleet) — still zero dependencies,
  still leak-free under ASan + UBSan.

## [2.7.0] — 2026-11-09

### Added

- **Loyalty program with tiers** — every completed rental (return
  processed, invoice written) pays points on the invoice total:
  1 point per 10.00 spent, multiplied by the rank the customer
  already holds — Bronze ×1.0, Silver ×1.25, Gold ×1.5, Platinum
  ×2.0. Ranks live on **lifetime points** (never decremented) and
  are derived on every read, so a customer crosses into the next
  rank the moment the threshold is met and there is no stored tier
  to forget during a save/load round-trip.
- **Points redemption against the bill** — 10 points = 1.00 credit,
  minimum 50 points, whole currency only (steps of 10), and never
  more than the outstanding bill: points can be spent, not cashed
  out, so nothing is ever wasted. Both moments land in the audit
  trail as `loyalty.earned` (with the rank the customer lands on)
  and `loyalty.redeemed`.
- **Loyalty card screen** (customer option 10) — rank, a progress
  bar to the next rank, spendable vs lifetime points, completed
  rentals and the program's earn/redeem rules in one view.
- **Redeem screen** (customer option 11) — walks through a
  redemption with balance and points in view; a cleared bill is
  pointed out up front.
- **Loyalty program overview** (manager option 8) — members per
  rank as bars, outstanding points, their credit liability and a
  deterministic top member (points desc, name as tie-break);
  gated by the `view-analytics` permission like the other
  dashboards, denials audited.
- Customer menu grown to 12 entries, manager menu to 16.

### Changed

- `users.csv` customer rows carry three loyalty counters
  (`loyaltyPoints,lifetimePoints,completedRentals`); pre-2.7.0
  seven-column files still load with an all-zero standing.
- The demo customer `ali` seeds as a Silver member holding 340
  points over 3 completed rentals, so the loyalty screens have
  something to show on a fresh clone.

### Tests

- Suite grown from 4,668 to **4,804 checks** (three new suites:
  the tier/accrual/redemption maths, the full facade flow through
  three completed rentals with a mid-history rank-up and every
  redemption refusal path, and the manager overview built from a
  hand-written `users.csv` with a legacy seven-column row and a
  top-member tie) — still zero dependencies, still leak-free
  under ASan + UBSan.

## [2.6.0] — 2026-11-09

### Added

- **Waitlist with auto-booking** — a car whose dates are taken no
  longer turns customers away: they file a wish (car + desired
  range) into the car's own `PriorityQueue`, ranked earliest desired
  pickup first with a global first-come counter as the tie-break —
  the exact priority shape of the booking schedule. The moment a
  return frees the window (or maintenance finishes), the facade
  promotes the best-fitting wish into a real reservation and logs it
  as `waitlist.promoted`; clashing wishes stay queued and the front
  desk can serve the queue by hand (`handle-deliveries` permission,
  denials audited). Wishes round-trip through the new
  `data/waitlist.csv` together with the global join counter.
- **Date-range availability search** — the customer menu answers
  "which cars are free 2026-12-01 → 2026-12-03?" in one screen:
  bookable status AND no queued booking overlapping the range, in
  fleet insertion order.
- **Waitlist depth on the analytics dashboard** — a "Waitlist depth
  per car" bar section (deepest queue first) plus a fleet-wide
  waiting counter next to the overdue-returns warning.
- Customer menu grown to 10 entries (find-free-cars, join waitlist,
  my-waitlist/leave) with a waitlist tip after every overlap-rejected
  reservation; staff menu gains "Serve waitlist now".

### Changed

- Returns and finished maintenance may now trigger a promotion right
  after their own audit entry, so a freed window never sits idle
  while someone is waiting for it.
- `joinWaitlist` refuses (with a pointer to the reservation flow)
  when the requested range is directly bookable — queueing people
  who do not need to wait would be a lie.

### Tests

- Suite grown from 4,542 to **4,668 checks** (three new suites: wish
  priority rules, the car-level wish heap, and the facade flow —
  every rejection path, both auto-promotion triggers, the
  clashing-wish survival case and the CSV round-trip) — still zero
  dependencies, still leak-free under ASan + UBSan.

## [2.5.0] — 2026-11-08

### Added

- **Fine-grained permissions** — an explicit role matrix
  (`manager_system/Permissions.h`) re-checked by the facade on every
  manager-exclusive call: managers hold all seven permissions, staff
  keep the front-desk trio (deliver, return, maintenance), customers
  none. Denials land in the audit trail with the missing permission
  named; headless calls with no active session (scripts, tests,
  demo seeding) keep working.
- **Audit trail** — the facade records logins (success, wrong
  password, unknown user, blocked account, the 3-strike autoblock),
  account and staff creation, fleet changes, maintenance
  transitions, deliveries, returns (late penalties flagged),
  reservations and report exports in an append-only trail built on
  the project's own `DoublyLinkedList`, round-tripped through
  `data/audit_log.csv` with RFC 4180 quoting and newline
  flattening.
- **Audit log screen** — manager menu option 7 lists the newest 15
  entries (date, actor, action, result, detail), denials in red.
- **Dev container** — `.devcontainer/` builds an Ubuntu 24.04 image
  with build-essential, CMake, gdb and clang-format and runs `make`
  on creation: clone, open, compile.

### Changed

- Account management (block / unblock, staff creation) and report
  export are enforced manager-only at the facade level — until now
  only the CLI menus separated the roles.
- Manager menu renumbered: audit log is option 7, everything after
  the analytics dashboard shifts by one.

### Fixed

- `make` (and `make test / bench / asan`) failed with *missing
  separator* since the 2.4.0 build edit had swapped the recipe tabs
  for spaces — CI never noticed because it builds via CMake.

### Tests

- Suite grown from 4,457 to **4,542 checks** (three new suites: the
  role matrix, the audit-log CSV round-trip and RBAC enforcement)
  — still zero dependencies, still leak-free under ASan + UBSan.

## [2.4.0] — 2026-11-05

### Added

- **JSON report export** — the export option now also writes
  `reports/report.json`, one self-contained file holding the stats
  snapshot, the name-sorted fleet (maintenance logs included) and
  every live booking ordered by pickup date, dates as ISO strings.
  Hand-rolled RFC 8259 escaping (quotes, backslashes, control bytes
  as `\u00XX`, multi-byte UTF-8 passed through) — and the suite
  validates the produced file with its own strict recursive-descent
  JSON parser, so the output is proven parseable, not just eyeballed
- **Fleet analytics dashboard** (manager menu → 6) — live ASCII bar
  charts: fleet composition by status, the fleet split over
  daily-rate buckets, bookings per car, the next five pickups with
  "in N days" countdowns, and a warning line listing bookings past
  their end date. The maths lives in the new
  `manager_system/Analytics` module — pure (today's date is a
  parameter), deterministic and fully unit-tested; the UI only draws
- `Date::todaySerial()` — the calendar layer can now read the system
  clock, powering the report's `generatedAt` stamp and the
  dashboard's countdowns
- 119 new checks: JSON escaping edge cases (quotes, backslashes,
  control bytes, DEL and UTF-8 pass-through), full-file parse
  round-trips, hostile car names (`P\206 "GT"`, a raw newline —
  neither of which CSV could ever carry), exact bar-rendering maths,
  and deterministic analytics against a synthetic clock — suite now
  at **4,457 checks**, still leak-free under AddressSanitizer + UBSan

### Changed

- Export option renamed to "Export CSV & JSON reports"; the CSV pair
  is byte-identical to 2.3.0's
- Manager menu renumbered (new option 6); README, USAGE and the
  landing page updated to match

## [2.3.0] — 2026-11-05

### Added

- **Real calendar dates** — the whole rental flow now speaks
  `YYYY-MM-DD`: reservations, returns, maintenance logs and every CSV
  file. Strict parsing on the proleptic Gregorian calendar with full
  leap-year handling (`2024-02-29` parses, `1900-02-29` and
  `2026-02-30` are rejected) via the new zero-dependency
  `manager_system/Date.{h,cpp}`. The scheduler keeps exact serial-day
  arithmetic internally, and pre-2.3.0 data files (bare day numbers)
  still load — documented in [docs/DATA_FORMATS.md](docs/DATA_FORMATS.md)
- **Container benchmark suite** (`make bench` / `benchmarks/`) — the
  hand-written AVL tree, hash table, binary heap and linked list race
  `std::map`, `std::unordered_map`, `std::priority_queue` and
  `std::list` under the same access patterns the app produces;
  measured numbers and an honest read of them live in
  [docs/BENCHMARKS.md](docs/BENCHMARKS.md)
- **GitHub Pages landing site** — `docs-site/` plus a
  `docs.yml` deploy workflow;
  https://abolfazlrwm.github.io/Car-Rental-System/
- 2,102 new checks: strict/invalid ISO parsing, century leap-year
  rules, ISO↔serial round-trips (every single day of 1970–1971 plus a
  sweep to 2100), chronological ordering of ISO strings, and
  legacy-CSV / corrupt-row loading — suite now at **4,338 checks**,
  still leak-free under AddressSanitizer + UBSan

### Changed

- `reservations.csv` and the booking report store `startDate` /
  `endDate` as ISO dates; old day-number files remain loadable
- Maintenance log dates are validated `YYYY-MM-DD` in the UI
- `make bench` target and a `bench_containers` CMake target (built,
  never run by CI)

## [2.2.0] — 2026-11-04

### Added

- **Keyword fleet search** — `RentalManager::searchFleet()` matches
  car names **and** brands case-insensitively (insertion order kept,
  empty keyword matches nothing); wired into the manager menu
- **Fleet statistics snapshot** — `FleetStats` + `computeStats()`:
  fleet composition by status, active bookings, gross/NET revenue,
  utilization % and the top-earning car, in one pass; rendered by the
  new *Fleet statistics* screen
- **CSV report export** — `exportFleetReport()` (name-sorted fleet
  sheet) and `exportBookingReport()` (live bookings by start date)
  write `reports/*.csv`; the layout is documented in
  [docs/DATA_FORMATS.md](docs/DATA_FORMATS.md)
- 72 new regression tests covering the keyword search, the statistics
  lifecycle (booking → delivery → late return → maintenance) and the
  report round-trips — suite now at **2,236 checks**

### Fixed

- `scripts/demo.sh` attached its input heredoc to `sed` instead of the
  app, so the advertised walkthrough never reached `car_rental` and
  died with SIGPIPE (exit 141) before printing anything

### Changed

- Manager menu renumbered to 13 entries — search (4), statistics (5),
  income report (6), export reports (7), account tools shifted down

## [2.1.0] — 2026-11-03

### Added

- **Fleet queries on `RentalManager`** — `findBookableCars()`,
  `findCarsInPriceRange(min, max)` (inclusive bounds, sorted by daily
  rate, name as tie-breaker) and a `forEachCarByPrice()` sorted view;
  covered by 47 new regression tests (suite now at 2,164 checks)
- **Usage guide** (`docs/USAGE.md`) — every role's menu explained step
  by step, with typical sessions
- **CSV data reference** (`docs/DATA_FORMATS.md`) — the exact contract
  of `data/users.csv`, `cars.csv` and `reservations.csv`
- **`--version` / `--help` flags** — non-interactive queries exit
  before touching `data/`
- **CI sanitizer job** — the full suite runs under AddressSanitizer +
  UBSan on every push
- `make asan` / `make format` targets, plus a matching `.clang-format`
- Community files: issue templates (bug / feature), PR template,
  [Security policy](SECURITY.md), [Code of Conduct](CODE_OF_CONDUCT.md)
  and this changelog

### Changed

- CMake project version now tracks `APP_VERSION` in `mainApp.cpp`
  (both report 2.1.0)

## [2.0.0] — 2026-10-20

Portfolio-grade overhaul while staying dependency-free:

- `basic_structures/` collapsed into header-only generic templates
  (AVL tree, hash table with auto-rehash, priority queue, linked list)
- Salted SHA-256 password hashing (FIPS 180-4), account lockout,
  overlapping-reservation rejection, per-car income ledger
- `RentalManager` facade with a strict ownership model, CSV
  persistence for users / cars / reservations
- 2,117-check dependency-free test suite, Makefile + CMake/CTest,
  GitHub Actions CI (GCC + Clang), rewritten README, MIT license

## [1.0.0] — 2026-02-23

The original data-structures course project: doubly linked list,
AVL tree, hash table, binary-heap priority queue and the first
version of the console rental app.
