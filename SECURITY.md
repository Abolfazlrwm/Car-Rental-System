# Security Policy

## Supported versions

| Version | Supported |
|---|---|
| 3.15.x (current) | :white_check_mark: |
| 3.0 – 3.14 | :x: — upgrade; 3.15.0 fixes the vulnerabilities listed below |
| 2.x and earlier | :x: |

## Reporting a vulnerability

Please **do not open a public issue** for anything you believe is a
security problem.

Use GitHub's **Private vulnerability reporting**:
open the repository's **Security** tab → *Report a vulnerability*, and
describe the issue, how to reproduce it, and the impact. You will get a
response within a few days, and a fix will be released with credit if
you want it.

## Security model

This is a dependency-free C++17 console application with an optional
read-only HTTP API. What it protects, and how:

- **Password storage** — PBKDF2-HMAC-SHA256 (RFC 8018) with 600,000
  iterations (OWASP 2023) and a fresh 16-byte salt from the operating
  system CSPRNG per account, stored self-describing as
  `pbkdf2_sha256$<iterations>$<hex>`. Legacy 100,000-iteration digests
  are re-hashed on the next successful login. SHA-256, HMAC and PBKDF2
  are implemented in the project and pinned by NIST and RFC 7914 test
  vectors. For an internet-facing identity system, prefer a maintained
  password-hashing library (Argon2id, scrypt) instead.
- **Authentication** — one failure message for unknown users and wrong
  passwords, equal PBKDF2 work for both, passwords not echoed on a
  terminal, a 3-strike account lock (also on "change my password"),
  and no way to lock out the last active manager by hand. Recovery is
  either a manager reset or the offline `car_rental --reset-password`,
  which needs the same file-system access as editing `users.csv`.
- **Authorization** — the `RentalManager` facade checks the role
  permission matrix on every privileged operation and audits each
  denial. Calls made with no session at all are the trusted
  programmatic lane (start-up, seeding, exports, the read-only REST
  router, tests); every interactive entry point requires a login first.
  The REST router only gets a `const RentalManager &`.
- **Data files** — every file goes through one RFC 4180 codec; new
  usernames, car names and amounts are validated (no control
  characters, no commas or quotes in usernames, finite money); malformed
  or hostile `data/*.csv` content is skipped and reported, never
  executed or trusted for types; saves are atomic.
- **Reports** — CSV report cells that look like spreadsheet formulas
  are neutralised (OWASP CSV injection); JSON strings are escaped per
  RFC 8259.
- **REST API** — read-only, plain HTTP (put TLS in a reverse proxy).
  Optional bearer token (`CRS_API_TOKEN`, constant-time comparison).
  In open loopback mode a Host-header check blocks DNS rebinding.
  Per-connection timeouts, SIGPIPE-safe sends, sanitised log lines,
  `no-store` / `nosniff` headers. It exposes fleet, reservation,
  revenue and audit data — treat it as operational data.
- **Memory safety** — the full suite runs under AddressSanitizer +
  UBSan with leak detection on every push.

## Vulnerabilities fixed in 3.15.0

All were reproduced against 3.14.0 before the fix and now have
regression tests (`tests/test_hardening.cpp`).

| Severity | Issue |
|---|---|
| Critical | **CSV injection → privilege escalation.** `users.csv` was written with raw usernames and split on `,`. Self-registering a username such as `mallory,<salt>,<hash>,Manager,0,0,…` created, after the next save/load, a Manager account with an attacker-chosen password. |
| High | **Type confusion / heap overflow from data files.** A `reservations.csv` row naming a Staff/Manager account was cast to a customer; the next return wrote past the object. |
| High | **Out-of-bounds write from data files.** An out-of-range car status indexed the analytics arrays (dashboard screen and `/reports/dashboard.png`). |
| High | **Missing authorization at the facade.** Adding cars, maintenance transitions, deliveries, returns and backups had no permission check; any logged-in customer could call them through the API (e.g. process their own return and skip the late fee). |
| High | **Denial of service at startup.** A comma in a car name or any malformed number threw out of the loader and killed the program on every start. |
| Medium | **REST availability.** One idle connection blocked the single-threaded server for everyone, forever. |
| Medium | **DNS rebinding** against the open loopback REST API. |
| Medium | **License compliance bypass** by rescheduling a booking, moving a series or joining a waitlist past the license expiry. |
| Medium | **Username enumeration** through distinct login messages and timing. |
| Medium | **Lockout of the last manager** with no recovery path short of editing files. |
| Low | `constantTimeEquals` ignored a length difference of 256; terminal-escape and fake log lines through decoded REST paths; `--token` visible in the process list. |

Integrity and reliability fixes shipped in the same release (lost
maintenance history, money precision loss, non-atomic saves, an EOF
loop that flooded the disk with backup folders) are listed in the
[CHANGELOG](CHANGELOG.md).
