# Security Policy

## Supported versions

| Version | Supported |
|---|---|
| 3.x (current release line) | :white_check_mark: |
| 2.x and earlier | :x: |

## Reporting a vulnerability

Please **do not open a public issue** for anything you believe is a
security problem.

Use GitHub's **Private vulnerability reporting**:
open the repository's **Security** tab → *Report a vulnerability*, and
describe the issue, how to reproduce it, and the impact. You will get a
response within a few days, and a fix will be released with credit if
you want it.

## Scope notes

This is an educational, dependency-free C++17 console project, so the
threat model is modest — but some areas are taken seriously and reports
are very welcome there:

- **Password storage** — PBKDF2-HMAC-SHA256 (`User.cpp`), with
  100,000 iterations and a fresh 16-byte salt from the operating
  system CSPRNG for each account. The SHA-256 and PBKDF2 primitives
  are implemented in the project and regression-tested against
  published test vectors. For internet-facing production identity
  systems, prefer a maintained password-hashing library and tune its
  work factor to the deployment environment.
- **REST API exposure (v3.14.0)** — the read-only HTTP interface
  exposes fleet inventory, reservation dates, revenue summaries and
  audit entries. Bearer authentication is opt-in via `--token`; without
  it, callers who can reach the bind address can read every route except
  that `/health` remains public even when a token is configured. The
  service uses plain HTTP, not TLS. Keep the default loopback binding for
  local use; for remote access require a strong token, TLS at a trusted
  reverse proxy, and network access controls. Reports about auth bypass,
  token handling, unintended data exposure, or unsafe network binding are
  in scope.
- **CSV round-trip** — malformed or hostile `data/*.csv` files must not
  crash the app or corrupt state (`RentalManager::loadData`).
- **Memory safety** — the full suite is expected to stay clean under
  AddressSanitizer + UBSan; the CI `sanitizers` job enforces this on
  every push.
