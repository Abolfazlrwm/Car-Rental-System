# Architecture

One process, four layers, zero third-party libraries. Everything the
program needs — containers, hashing, PNG, PDF, HTTP, even a SHA-256 —
is implemented in this repository and unit-tested here.

![Architecture diagram](architecture.png)

## The layers

```mermaid
flowchart TB
    subgraph entry["Entry points"]
        TUI["mainApp.cpp — console menus<br/>(interactive, --demo autoplay)"]
        REST["RestServer — read-only HTTP<br/>(--serve, plain sockets)"]
        WASM["WASM entry<br/>(Emscripten, no sockets)"]
    end

    subgraph facade["Application layer"]
        RM["RentalManager — the facade<br/>owns every entity, validates<br/>every operation, gates every<br/>privileged call"]
    end

    subgraph domain["Domain layer"]
        USERS["User / Customer /<br/>Staff / Manager"]
        CARS["Car + Reservation<br/>+ WaitlistEntry"]
        BIZ["Pricing · Loyalty · Recurring<br/>RentalHistory · AuditLog"]
    end

    subgraph containers["basic_structures — hand-built, generic"]
        AVL["AVLTree"]
        HT["HashTable"]
        PQ["PriorityQueue"]
        DLL["DoublyLinkedList"]
    end

    subgraph io["Output & persistence"]
        CSV["CSV files in data/"]
        PNGPDF["PNG / PDF writers"]
        JSON["report.json exporter"]
        AL["audit_log.csv — append-only"]
    end

    TUI --> RM
    REST --> RM
    WASM --> RM
    RM --> USERS
    RM --> CARS
    RM --> BIZ
    USERS --> AVL
    CARS --> PQ
    CARS --> DLL
    USERS --> HT
    RM --> CSV
    RM --> PNGPDF
    RM --> JSON
    BIZ --> AL
```

## Why a facade

`mainApp.cpp` never touches a container. It calls `RentalManager`,
which is the only place that:

- validates an operation (dates, overlaps, role, license expiry,
  service state) before any state changes;
- runs the permission gate — `permitted(Permission, action)` is
  checked on every manager/staff call, so the CLI, the REST layer and
  future clients inherit the same policy (v3.15.0 closed the gaps:
  adding/re-pricing/retiring cars, maintenance, deliveries, returns,
  backups, the license review and the audit viewer were ungated
  before);
- writes the audit trail — every privileged action, money movement and
  denial lands in `audit_log.csv` with the acting username.

**Two lanes.** A logged-in user is checked against the role matrix. A
call with *no session at all* is the trusted programmatic lane —
start-up, seeding, exports, the REST router and the tests — and passes
the gate. Every interactive entry point requires a login before it can
reach a privileged call, so the no-session lane is only reachable by
code the program controls.

This is why the REST router can be *pure*: `routeGet()` takes a
`const RentalManager &` — the compiler guarantees the network layer
can only read — gets the same numbers the screens render, and the unit
suite tests every endpoint without opening a socket.

## Container ownership

Who owns what — the rule that kept the program leak-free after the
v1.0 → v2.0 rebuild:

| Container | Owns | Lifetime |
|---|---|---|
| `HashTable<string, User*>` | all users | deleted in `clearAll()` |
| `AVLTree<string, Car*>` | all cars | deleted in `clearAll()`, or by `erase()` when a car is retired (v3.15.0) |
| `DoublyLinkedList<string>` | car names (insertion order) | strings only |
| `Car` | its `Reservation*` queue + waitlist + maintenance log | deleted with the car |
| `Reservation` | points to Customer/Car, owns neither | deleted when dequeued |
| `PriorityQueue<WaitlistEntry*>` inside Car | its wishes | deleted when served / with the car |

Cars are non-copyable, users are non-copyable, and every heap
allocation has exactly one owner. The suite runs clean under
AddressSanitizer and UBSan on every push.

## The booking path

A single validated pipeline, shared by the TUI and (read-only) by
the REST layer:

1. **role + session** — `asCustomer()` / `permitted(...)` gate;
2. **entity checks** — car exists, not under maintenance, fleet lookups
   through the AVL/Hash indexes;
3. **date checks** — ISO validity, `start <= end`, start ≥ 1970-01-01;
4. **policy checks** — date-overlap against the car's priority queue,
   driving-license expiry vs. the planned return (single booking,
   every occurrence of a series, and renewals), waitlist auto-fill on
   freed windows;
5. **commit + audit** — `createBooking()` assigns the id, inserts into
   the heap; the facade writes one audit line.

Step 5 runs only after every earlier step passed, so a refused series
leaves zero partial bookings.

## Persistence

UTF-8 CSV under `data/` (see [DATA_FORMATS.md](DATA_FORMATS.md)):
seven state files, read on start and written after every change.
Since v3.15.0 the path is layered like the rest of the program:

```mermaid
flowchart LR
    RM["RentalManager::saveData"] --> CSV["csv::escape / formatNumber<br/>RFC 4180, exact numbers"]
    CSV --> AF["writeFileAtomically<br/>.tmp → verify → rename"]
    DISK[("data/*.csv")] --> RD["csv::Reader<br/>quotes, CRLF, BOM"]
    RD --> LD["loadUsers / loadCars / ...<br/>strict parse, integrity checks"]
    LD --> REP["LoadReport<br/>+ load-repair copy"]
    AF --> DISK
```

Loading never throws on content: broken rows are skipped, damaged
counters reset, and every decision is reported; the untouched files
are copied aside before a save could drop anything. Per-column legacy
tolerance remains — files saved by older releases still load.
`reports/` holds generated CSV/JSON/PNG/PDF; `data/backups/<timestamp>/`
holds one-command copies of the state files.

## Console menus as data

`manager_system/Menus.h` lists every menu as `{group, number, label}`
items. Numbers are a stable contract, labels are translated one by one
(a `static_assert` keeps each menu contiguous, a unit test and
`scripts/check_i18n.py` keep every label translated). Before v3.15.0
each menu was one translation key, and adding options silently
dropped the whole Persian manager menu back to English.

## Build targets of the same sources

One `mainApp.cpp` + one `manager_system/` directory produce every
target: native (gcc/clang/MSVC), static Android (zig + musl),
Windows-on-ARM (zig + mingw), and the browser bundle (Emscripten,
where `serve()` reports itself unavailable but the router still
compiles and stays tested). See [DEVELOPMENT.md](DEVELOPMENT.md).
