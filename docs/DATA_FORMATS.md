# CSV Data Formats

All state lives in `data/` next to the binary. The folder is created
automatically on the first save, and every file is UTF-8 CSV with a
header line, reloaded on the next start. Deleting `data/` resets the
app to the demo seed.

## How the files are written and read (v3.15.0)

- **One codec for every file** (`manager_system/Csv.{h,cpp}`): fields
  follow RFC 4180 — a field is wrapped in double quotes when it holds a
  comma, a double quote, a line break or leading/trailing whitespace,
  and quotes inside it are doubled. Plain fields are written exactly as
  before, so files from older releases and new ones diff cleanly.
  Before v3.15.0 values were written raw; a comma in a car name broke
  `cars.csv`, and a crafted username could inject a whole `users.csv`
  row (including a Manager role).
- **Numbers keep their value**: state files use the shortest decimal
  that reads back to exactly the same number (`846.81`, `1318.086`).
  Older releases rounded to six significant digits on every save
  (`123456.78` became `123457`).
- **Per-file replacement**: each save reserves a new sibling staging directory,
  writes the complete file in binary mode, checks that closing it succeeded,
  then renames the staged file over its destination. If replacement fails,
  the destination is not unlinked or retried destructively. Pre-existing
  staging paths are left alone. This is not a transaction across the seven
  files, or a guarantee that writes survived power loss.
- **Tolerant loading**: CRLF line endings (a file edited in Notepad) and
  a UTF-8 byte-order mark are accepted. Rows whose identity is broken —
  unknown role, duplicate key, a reference to a missing car or user, a
  booking held by a non-customer, impossible or overlapping dates — are
  skipped; damaged counters fall back to safe defaults. Nothing throws.
  The console lists what was skipped, and because the next save would
  drop those rows for good, the untouched originals are first copied to
  `data/backups/load-repair-<timestamp>/`.
- **Validation applies to new data only** (`Validation.h`): tightened
  rules never lock an existing account or car out of a loaded file.

## users.csv

```
username,salt,hash,role,blocked,failedLogins,balance,loyaltyPoints,lifetimePoints,completedRentals,licenseExpiry
```

| Column | Meaning |
|---|---|
| `username` | unique login name; also the hash-table key |
| `salt` | 16 random bytes from the OS CSPRNG, hex-encoded (32 chars) |
| `hash` | the password hash — format below |
| `role` | `Customer` / `Staff` / `Manager` |
| `blocked` | `1` after 3 failed logins (or manual block), else `0` |
| `failedLogins` | consecutive failed-login counter, reset on success |
| `balance` | outstanding amount for customers, `0` for Staff/Manager |
| `loyaltyPoints` | points available for redemption (customers, since v2.7.0) |
| `lifetimePoints` | points earned over all time — never spent, decides the tier |
| `completedRentals` | returns processed for this customer |
| `licenseExpiry` | driving-license expiry, `YYYY-MM-DD`; empty = not recorded (since v3.12.0) |

Rows are sorted by username (since v3.15.0). The loyalty columns exist
since v2.7.0 and `licenseExpiry` since v3.12.0; rows from older files
(7 or 10 columns) still load with zero / unrecorded defaults — the tier
is derived from the lifetime points on every read, never stored.

**Password hashes.** The plaintext password is never stored. Since
v3.15.0 the hash is self-describing:

```
pbkdf2_sha256$600000$<64 hex characters>
```

— PBKDF2-HMAC-SHA256 (RFC 8018) of the password with the row's salt
string, 600,000 iterations (OWASP 2023), one 32-byte block. A bare
64-hex digest, as written by v3.4.0–v3.14.x, is read as 100,000
iterations and re-hashed at the current count on the account's next
successful login (audited as `password.upgraded`). Note for downgrades:
an upgraded row cannot be verified by v3.14.x or older. The primitives
are pinned by NIST SHA-256 vectors and RFC 7914 PBKDF2 vectors in the
unit suite.

## cars.csv

```
name,brand,pricePerDay,status,income,maintenanceCost,odometerKm,serviceIntervalKm,lastServiceKm
```

| Column | Meaning |
|---|---|
| `name` | unique car name; also the AVL-tree key (commas are fine — quoted) |
| `brand` | free text (e.g. `Ikco`, `Mercedes`) |
| `pricePerDay` | daily rate, decimal |
| `status` | integer — see table below |
| `income` | cumulative gross income, feeds the income report |
| `maintenanceCost` | cumulative maintenance cost, feeds the income report |
| `odometerKm` | last recorded odometer reading (since v3.12.0) |
| `serviceIntervalKm` | km between services, default `10000` (since v3.12.0) |
| `lastServiceKm` | odometer at the last service (since v3.12.0) |

Legacy rows with six columns load with `0` / `10000` / `0`.

| `status` | Meaning |
|---|---|
| `0` | Available |
| `1` | Reserved |
| `2` | Rented |
| `3` | Maintenance |

Row order equals the fleet's insertion order (the doubly linked list)
and is preserved across runs. After loading, the status is reconciled
with the booking queue (v3.15.0): a car listed as reserved with no
bookings becomes available, and an out-of-range status is replaced —
it used to index the analytics arrays out of bounds.

## maintenance.csv (data/)   — since v3.15.0

The maintenance history of every car, one row per intervention in the
order it was logged. Before v3.15.0 the history lived only in memory:
after a restart the log was empty while the cost total remained.

```
carName,date,description,cost
Pride 131,2026-11-01,"brake pads, front",80
```

| Column | Meaning |
|---|---|
| `carName` | car name, matches `cars.csv` |
| `date` | the date entered at the desk, `YYYY-MM-DD` |
| `description` | free text (up to 200 characters) |
| `cost` | cost of the intervention |

The cumulative `maintenanceCost` in `cars.csv` stays the source of truth
for the income report; these rows restore the history without counting
the costs twice. A data folder without this file loads as before.

## reservations.csv

```
id,carName,customer,requestTime,startDate,endDate,seriesId
```

| Column | Meaning |
|---|---|
| `id` | unique reservation id |
| `carName` | car name, matches `cars.csv` |
| `customer` | username, matches `users.csv` |
| `requestTime` | booking creation order (monotonic counter, not a date) |
| `startDate` / `endDate` | rental window as ISO dates, `YYYY-MM-DD` (inclusive). Files written before v2.3.0 used bare day numbers — both load. |
| `seriesId` | recurring-series tag since v3.0.0 — every occurrence of one series shares it, `0` = one-off. Absent on pre-3.0.0 rows, which load as `0`; the series counter continues at `max(seriesId) + 1`. |

Within a car, the booking queue serves the earliest `startDate` first
(binary min-heap); ties are broken by `requestTime` (FIFO). Live
reservations survive restarts because the queues are rebuilt from this
file on load; since v3.15.0 rows are written in that service order.
The loader refuses rows naming a non-customer account (v3.14.0 cast a
Staff or Manager to a customer and corrupted memory on the next
return), duplicate ids and bookings that overlap an earlier row on the
same car.

## rental_history.csv (data/)   — since v3.0.0

The append-only ledger of COMPLETED rentals: every processed return
appends one row with the exact invoice breakdown, in completion order
(oldest first). This is the raw data the manager's monthly report
aggregates:

```
carName,customer,startDate,endDate,returnDate,base,discount,penalty,total
Benz C200,ali,2027-03-01,2027-03-05,2027-03-07,900,53.19,540,1386.81
```

| Column | Meaning |
|---|---|
| `startDate` / `endDate` | the BOOKED window, ISO `YYYY-MM-DD` (inclusive) |
| `returnDate` | the ACTUAL return day — the monthly report buckets by this month, not the booked one |
| `base` | booked duration × daily rate, before discounts |
| `discount` | what the v3.0.0 rate stack took off the base (0 for a short Bronze rental) |
| `penalty` | late fees at the raw daily rate × 1.5, never discounted |
| `total` | `base − discount + penalty` — what the customer was actually charged |

A missing file is a fresh install (the ledger loads empty); corrupt
rows are dropped instead of crashing the loader. Legacy data folders
without this file load as before — the ledger simply starts empty.

## waitlist.csv (data/)   — since v2.6.0

The customer wishes that could not be booked directly. One row per
wish, dumped in fleet insertion order (heap order within a car):

```
carName,customer,startDate,endDate,joinOrder
Pride 131,ali,2026-12-01,2026-12-02,1
```

| Column | Meaning |
|---|---|
| `carName` | car name, matches `cars.csv` |
| `customer` | username, matches `users.csv` |
| `startDate` / `endDate` | desired rental window, ISO `YYYY-MM-DD` (inclusive) |
| `joinOrder` | position in the global first-come counter |

Loading rebuilds each car's wish heap and continues the global join
counter at `max(joinOrder) + 1`. Wishes are served by earliest desired
pickup first, `joinOrder` as the tie-break — mirroring
`reservations.csv`. Rows referencing a deleted car, an unknown user or
a non-customer role are dropped on load instead of crashing.

## Exported reports (reports/)

Separate from `data/`, the manager can export two snapshot reports
from the *Export CSV reports* menu entry. They are written on demand
into `reports/` (created automatically, git-ignored) and are **not**
reloaded on startup — the app state always lives in `data/`.

Report files use the same RFC 4180 quoting. Two extra rules apply
because they are meant for spreadsheets (v3.15.0): a text cell that
starts with `=`, `+`, `-`, `@`, TAB or CR is prefixed with `'` so the
spreadsheet shows it as text instead of evaluating a formula (OWASP CSV
injection), and money is printed to the cent.

### fleet_report.csv

One row per car, **sorted by name** (the AVL in-order walk), so two
exports of the same state are byte-identical:

```
name,brand,pricePerDay,status,income,maintenanceCost,netRevenue
Benz C200,Mercedes,180,RESERVED,0,0,0
```

| Column | Meaning |
|---|---|
| `name` / `brand` | as in `cars.csv` |
| `pricePerDay` | daily rate |
| `status` | `AVAILABLE` / `RESERVED` / `RENTED` / `MAINTENANCE` |
| `income` | cumulative gross income (the ledger) |
| `maintenanceCost` | cumulative maintenance spend |
| `netRevenue` | `income - maintenanceCost` |

### bookings_report.csv

One row per **live** reservation across the fleet, ordered by start
date (reservation id breaks ties):

```
id,carName,customer,startDate,endDate,durationDays
2,Samand LX,ali,2026-11-03,2026-11-05,3
```

| Column | Meaning |
|---|---|
| `id` | reservation id (equals creation order) |
| `carName` / `customer` | references into `cars.csv` / `users.csv` |
| `startDate` / `endDate` | rental window as ISO dates, `YYYY-MM-DD` (inclusive) |
| `durationDays` | `endDate - startDate + 1` |

Completed (returned) bookings are not listed — the fleet report's
`income` column is where their revenue lives.

### loyalty_report.csv (since 2.9.0)

One row per **customer**, username-sorted — the same standings the
JSON report's `loyalty.customers` array carries, as a flat sheet for
spreadsheets:

```
username,tier,points,lifetimePoints,completedRentals,pointsToNextTier
ali,Silver,340,340,3,660
```

| Column | Meaning |
|---|---|
| `username` | customer login (references `users.csv`) |
| `tier` | derived from lifetime points: Bronze / Silver / Gold / Platinum |
| `points` | spendable points right now |
| `lifetimePoints` | earned over all time, never spent — decides the tier |
| `completedRentals` | returns processed for this customer |
| `pointsToNextTier` | points missing for the next rank, `0` at Platinum |

Two exports of the same state are byte-identical (username-sorted,
like the fleet sheet and the JSON member array).

### monthly_YYYY-MM.csv (since 3.0.0)

Written by manager option **17** right after the on-screen report —
three sections in one file, in the order the screen shows them:

```
month,rentals,revenue,discounts,lateFees
2027-03,1,1386.81,53.19,540
car,rentals,revenue
Benz C200,1,1386.81
day,rentals
07,1
```

- **summary row** — rentals completed (by ACTUAL return month),
  revenue booked, discounts given and late fees charged;
- **per-car rows** — ordered by revenue (desc, name breaks ties);
- **per-day rows** — ascending, one line per day that saw at least
  one return; the busiest day is the earliest among ties.

The screen is gated by `view-analytics`, the export by
`export-reports`; both refusals are audited (`report.monthly` /
`export.monthly`). An empty month writes nothing — the screen says
so instead.

## reports/report.json (JSON)

Written by manager option **10** next to the three CSV sheets — the same
state as one JSON object:

```json
{
  "report": "car-rental-system",
  "generatedAt": "2026-11-05",
  "stats":    { "totalCars": 8, "grossIncome": 0, "...": "..." },
  "fleet":    [ { "name": "Benz C200", "brand": "Mercedes",
                  "pricePerDay": 180, "status": "AVAILABLE",
                  "income": 0, "maintenanceCost": 0, "netRevenue": 0,
                  "maintenanceLog": [] } ],
  "bookings": [ { "id": 1, "carName": "Benz C200", "customer": "ali",
                  "startDate": "2026-11-10", "endDate": "2026-11-12",
                  "durationDays": 3 } ],
  "loyalty":  { "totalMembers": 1,
                "membersByTier": { "Bronze": 0, "Silver": 1,
                                   "Gold": 0, "Platinum": 0 },
                "outstandingPoints": 340, "pointsLiability": 34,
                "topMember": "ali", "topMemberLifetime": 340,
                "customers": [ { "username": "ali", "tier": "Silver",
                                 "points": 340, "lifetimePoints": 340,
                                 "completedRentals": 3,
                                 "pointsToNextTier": 660 } ] }
}
```

- `stats` mirrors the manager's statistics screen one-to-one.
- `fleet` is name-sorted (same order as `fleet_report.csv`);
  `maintenanceLog` carries `{date, description, cost}` records.
- `bookings` is ordered by pickup date (id breaks ties), same as
  `bookings_report.csv`.
- `loyalty` (since 2.8.0) mirrors the manager's program overview:
  members per rank, outstanding points and their bill-credit
  liability (`10 points = 1.00`), the deterministic top member
  (points desc, name as tie-break) — and `customers`, one
  username-sorted row per member with the rank derived from
  lifetime points and the distance to the next rank.
- Every string is escaped per RFC 8259 — the unit suite parses the
  exported file with its own strict JSON parser, so the format is a
  tested contract, not a best effort.

## audit_log.csv (data/)

Append-only trail of privileged actions, written by the facade on
every save. One record per line; fields containing commas or quotes
are RFC 4180 quoted, newlines inside details are flattened to the
two-character sequence `\n` (and `\r`), a literal backslash is
doubled — all unescaped on load.

```
date,actor,action,result,detail
2026-11-08,?,car.added,ok,Benz C200
2026-11-08,admin,login.ok,ok,Manager
2026-11-08,sara,export.fleet,denied,"denied: needs export-reports"
2026-11-08,admin,car.returned,ok,Benz C200 (late penalty applied)
```

- `date` — ISO calendar date of the entry
- `actor` — username; `?` when no session was active
- `action` — dotted id: `login.ok`, `login.failed`, `login.denied`,
  `account.autoblock`, `customer.registered`, `user.created`,
  `user.blocked`, `user.unblocked`, `car.added`, `car.delivered`,
  `car.returned`, `reservation.made`, `reservation.moved` (v3.2.0),
  `recurring.created`, `recurring.cancelled`, `recurring.moved`
  (v3.2.0), `discount.applied`, `loyalty.earned`, `loyalty.rankup`,
  `loyalty.redeemed`, `maintenance.sent`, `maintenance.finished`,
  `maintenance.logged`, `export.fleet`, `export.bookings`,
  `export.loyalty`, `export.monthly`, `waitlist.joined`,
  `waitlist.left`, `waitlist.served`, `waitlist.promoted`,
  `license.recorded`, `license.blocked`, `service.odometer`,
  `service.done`, `data.backup` (v3.12.0); and since v3.15.0
  `reservation.cancelled`, `rental.renewed`, `bill.paid`,
  `car.repriced`, `car.retired`, `password.changed`,
  `password.change` (wrong current password, denied),
  `password.reset`, `password.recovered` (offline
  `--reset-password`), `password.upgraded` (legacy hash re-hashed).
  Denied attempts at gated operations are recorded under the
  operation's own id with `result=denied` and the missing permission
  in the detail (e.g. `car.returned`, `audit.view`, `user.directory`,
  `license.review`, `pickups.fleet`, `report.income`).
- `result` — `ok` or `denied` (failed logins count as denied)
- `detail` — full free-text context (the on-screen table truncates
  it to 30 characters; the file never does)

## Notes

- Files are rewritten in full (atomically) on every save — since
  v3.15.0 after every action that changed something; do not edit them
  while the app is running.
- Money columns in state files use plain decimal notation with full
  precision; reports print cents.
- Run one instance per `data/` folder — there is no cross-process lock.
- The layout is intentionally boring on purpose: any spreadsheet can
  open these files, and `docs/DATA_FORMATS.md` is the contract.
