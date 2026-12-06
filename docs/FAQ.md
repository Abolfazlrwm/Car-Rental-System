# FAQ

Questions that actually come up when evaluating or running the
project.

## Why no database?

Deliberate. The assignment was a data-structures course project, and
the rebuild kept the constraint on purpose: the fleet *is* the AVL
tree, the user index *is* the hash table, the booking schedule *is*
the priority queue. CSV persistence (see
[DATA_FORMATS.md](DATA_FORMATS.md)) keeps the state inspectable with
any editor, diffable, and loadable by older releases. A database
would be a dependency — the project's rule is zero dependencies.

## Are my data files compatible across versions?

Forward, yes. Newer releases read older `data/` files; columns added
in later versions become documented defaults (pre-2.7.0 users lose
nothing, pre-3.12.0 customers simply have no license expiry recorded
and keep the unchecked behaviour). The reverse — an old binary
reading a newer file — is not guaranteed (for example, 3.14 cannot
verify a password hash that 3.15 upgraded). The manager's option 24
writes a timestamped backup of all seven state files before you
experiment.

## I forgot the manager password / every manager is locked out

A manager can unlock any account (option 12) or give it a new password
(option 26). If no manager can log in, stop the program and run
`car_rental --reset-password admin` next to the `data/` folder — it
asks twice for the new password, unlocks the account and leaves a
`password.recovered` entry in the audit trail.

## The program said "some saved data was damaged"

Since v3.15.0 a malformed row no longer stops the program: it is
skipped (or a broken counter is reset), the startup screen lists what
happened, and the untouched originals are copied to
`data/backups/load-repair-<timestamp>/` before anything is saved over
them. Fix the rows and copy the file back, or carry on.

## Why can't I book a car?

The booking path refuses for a reason, and the message says which:

- the dates overlap an existing reservation (the car's priority
  queue is the schedule);
- the car is under maintenance;
- a recorded driving license is expired or ends before the planned
  return (manager option 22 records new expiries);
- the recurring series collides with itself or the schedule —
  nothing is booked, atomically.

If the car is busy, the customer menu offers the waitlist, which
auto-books the best-fitting wish when a window frees up.

## The Persian text is garbled in my terminal

The UI needs a UTF-8 terminal. Linux/macOS terminals are UTF-8 by
default; on Windows use Windows Terminal (not the legacy conhost),
and inside Docker the image already sets `LANG=C.UTF-8`. Numbers and
dates stay ASCII on purpose so table columns align in both
languages.

## Can the REST API change data?

No — by design. It is GET-only: `routeGet()` is a pure function over
the facade, every non-GET answers `405`, and mutations stay in the
TUI where each change is validated, priced and audited
interactively. See [API.md](API.md) for the contract and
[DEPLOYMENT.md](DEPLOYMENT.md) for why the server binds 127.0.0.1
unless you say otherwise.

## Does the browser demo persist anything?

Since v3.14.0, yes. The interactive demo mirrors the state files
into the browser's `localStorage` every time the state is saved (after
every change since v3.15.0) and restores them on the next reload — the same fleet, accounts and bookings come back, entirely
client-side. The *Reset* button wipes the stored state (it asks
first), and `--demo` autoplay keeps its fresh-fleet contract.
Reports and PNG/PDF files are real files the program generates — the
demo hands them to you as downloads.

## How is this tested?

6,253 checks on every push: gcc + clang on Linux, MSVC on Windows,
CMake/ctest on all three OSes, AddressSanitizer + UBSan, gcovr
coverage, clang-format enforcement, a version-declaration agreement
check, a Persian-translation completeness check, a Node smoke test
that drives the real WASM bundle end-to-end, and live checks of the
binary itself (EOF handling, the REST rebinding guard, idle clients,
SIGTERM). The REST router is tested without sockets. See
[DEVELOPMENT.md](DEVELOPMENT.md) to run all of it locally.

## How do I report a bug or a security issue?

Bugs: open a GitHub issue (there are templates). Security:
[SECURITY.md](../SECURITY.md) — please use the private channel
instead of a public issue.

## Is this a real product or a demo?

It is a complete rental-desk workflow that a small operator could
actually run: three roles, RBAC with an audit trail, waitlist,
loyalty program, license compliance, service tracking, backups, and
reports in four formats. It grew from a data-structures course
project and was rebuilt release by release; the
[changelog](../CHANGELOG.md) documents every step, including what
was fixed and why.
