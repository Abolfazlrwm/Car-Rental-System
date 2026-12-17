# Usage Guide

Everything you need to drive the console app. Build first (see the
[README](../README.md) for all build options):

```bash
make            # builds car_rental + unit_tests
./car_rental    # start the app
```

On first start the app seeds a demo fleet (8 cars) and three accounts,
then saves everything to `data/` and reloads it on every later run.
Since v3.15.0 every action that changes something is saved right away
(see [Saving and data safety](#saving-and-data-safety)).

## Command-line flags

| Flag | Effect |
|---|---|
| `--version`, `-v` | print version and exit |
| `--help`, `-h` | show usage help and demo accounts |
| `--no-color` | plain output (also when `NO_COLOR` is set) |
| `--lang fa` / `--lang en` | Persian or English interface (remembered) |
| `--demo` | narrated guided walkthrough on an in-memory fleet |
| `--serve [port]`, `--bind ADDR`, `--token SECRET` | read-only REST API — see [API.md](API.md); prefer the `CRS_API_TOKEN` environment variable over `--token` |
| `--reset-password USER` | offline recovery: set a new password for `USER` in `./data` and unlock the account (v3.15.0) |

## Demo accounts

| Role | Username | Password | Can do |
|---|---|---|---|
| Manager | `admin` | `manager123` | everything + user & fleet administration |
| Staff | `sara` | `staff123` | fleet desk: handover, returns, maintenance |
| Customer | `ali` | `customer123` | browse, reserve, renew, pay |

Passwords are stored as salted PBKDF2-HMAC-SHA256 hashes (600,000
iterations since v3.15.0) — nobody, including the manager, can read
them back — and they are not echoed while you type on a terminal.
New passwords need at least 8 characters. Three consecutive wrong
passwords lock an account until a manager unlocks it or resets its
password; if the last manager is locked out, run
`car_rental --reset-password admin` on the machine that holds `data/`.
**Change the demo passwords** (customer option 15, staff option 10,
manager option 25) before real use.

## Main menu

```
===== MAIN MENU =====
  1. Register (customer)
  2. Login
  3. Exit
```

Self-registration always creates a **Customer** account. Staff and
Manager accounts can only be created by a logged-in Manager. Usernames
use letters, digits, `.`, `_` or `-` (Persian letters work too), up to
32 characters. A failed login always prints the same message, whether
the username exists or not.

The menus below are printed in groups (Bookings, Find a car, …); the
option **numbers** never change between releases, so scripts and
muscle memory keep working.

## Dates are real calendar dates

Since v2.3.0 the app speaks **ISO calendar dates** (`YYYY-MM-DD`):
reservation windows, maintenance logs and the CSV exports are all
date-based, with strict validation (leap years included — `2024-02-29`
works, `2026-02-30` is re-asked). Internally the scheduler still uses
serial day numbers (days since 1970-01-01), so all the arithmetic —
duration, overlap, late penalties — stays exact. Data files saved by
older versions (bare day numbers) still load.

## Customer menu

| Option | What it does |
|---|---|
| 1. View fleet | table of all cars: name, brand, price/day, status |
| 2. Search car by name | O(log n) lookup in the AVL index |
| 3. My reservations | your bookings and their status; a recurring series can be cancelled here in one step |
| 4. Make a reservation | pick a car + start/end date; then optionally repeat it weekly / biweekly / monthly (2–8 times) — a series books atomically and is priced with a discount estimate; overlap checks apply |
| 5. Find cars free for a date range | fleet table of cars bookable for an exact range |
| 6. Join a waitlist | wait for a booked/serviced car to free up |
| 7. My waitlist (leave) | list your wishes, withdraw one |
| 8. Renew a rental | extend your current rental by 1–365 days, as long as the extension does not run into another booking |
| 9. Pay my bill | settle what you owe (rental + late penalties) |
| 10. My loyalty card | your rank, points and progress to the next tier |
| 11. Redeem points on my bill | turn points into a credit on what you owe |
| 12. Logout | back to the main menu |
| 13. Change a booking (move dates) | move one booking to new dates, or shift a whole series in one step; availability and your driving license re-checked, a refused move changes nothing |
| 14. Cancel a booking (v3.15.0) | cancel one queued booking by its `#id`; the freed dates go straight to the waitlist |
| 15. Change my password (v3.15.0) | current password, then the new one twice |

A typical session:

```text
===== CUSTOMER MENU | ali | balance due: 0.00 =====
  Choice: 4
  Car name: Benz C200
  Start date (YYYY-MM-DD): 2026-11-05
  End date   (YYYY-MM-DD): 2026-11-09
  Repeat: 0 none, 1 weekly, 2 biweekly, 3 monthly: 0
  Reservation confirmed! Pay on delivery.
  Estimate: 5 day(s) x 180.00 = 900.00  (27.00 off (3% long rental))
  Pay on delivery about 873.00 — late fees are never discounted.
```

Reservations that overlap an existing booking for the same car are
rejected by the double-booking guard, and a pickup date in the past is
refused. Renewing is refused only when the extension would run into
another booking — the refusal names the latest possible return day.
A recorded driving license must outlast every booking, move,
renewal and waitlist wish.

### Recurring series (v3.0.0)

Option 4 can book the same car and duration again on a plan:

1. **Book** — enter the car, the first range, then a plan
   (`1` weekly, `2` biweekly, `3` monthly) and how many times (2–8).
   The whole series is created atomically: if ANY occurrence would
   clash with an existing booking — or the duration is longer than
   the plan step, so the series would collide with itself — nothing
   is booked and the screen names the offending occurrence.
2. **See the schedule** — every pickup is printed with its dates and
   the shared series id; "My reservations" shows each occurrence
   with its `[series #id]`.
3. **Cancel** — the cancellation offer appears under "My
   reservations" only when you actually hold a series: give its
   `#id` and every still-queued occurrence is removed in one audit
   entry (`recurring.cancelled`). The occurrence the desk already
   handed over stays — you cannot un-drive a car.

Monthly pickups stay anchored to the first start's day of month,
clamped to each month's length: a Jan-31 anchor lands on Feb 28,
Mar 31, Apr 30 — never on a phantom date.

### Pickup reminders (v3.1.0)

You never have to dig through your bookings to see what is coming:
signing in and opening "My reservations" both print a
`PICKUP REMINDERS | next 7 days` block when pickups are due.
Soonest first, one line per booking — its id, the car, the pickup
day and how far out it sits (`today`, `tomorrow`, `in N days`),
with the `[series #id]` tag on series occurrences. A pickup due
today still reminds (the car is due back before it goes out
again); the booking that is out right now never does. Cancelling a
series clears its reminders in one step, and a quiet week prints
nothing at all.

### Change a booking (v3.2.0)

Plans change; option 13 re-arranges what you already booked instead
of cancelling it. Choose `1` to move a single booking — its `#id`
from "My reservations", then the new start and end — or `2` to
shift a whole series: its `#series id` and the new date for the
next pickup, with every later occurrence keeping its plan spacing
and its length.

The move is checked like a fresh booking, with one kindness: the
booking is lifted out of the schedule first, so its own old slot
never stands in the way of its new dates. Refusals are explicit and
change nothing — an overlapping range, new dates in the past, a
pickup whose day has already passed, a booking the desk already
handed over. A series shift is atomic like its creation: when one
shifted occurrence would clash, NOTHING moves and the screen names
it (`Occurrence 3`).

On success the screen re-quotes the estimate for the new window
with your current rank, the audit trail gains a
`reservation.moved` / `recurring.moved` entry, and the reminders
(see above) follow the new dates on their own — nothing to refresh,
they are a read-only view over the bookings.

### The waitlist (v2.6.0)

When the car you want is not free for your dates, you do not have to
keep re-checking: join its waitlist and the system books you
automatically the moment a matching window opens up.

1. **Find out what is free** — option 5 lists every car bookable for
   an exact `start -> end` range (bookable status AND no queued booking
   overlapping the range). Nothing free? The screen says so and points
   at the waitlist.
2. **Join** — option 6 files your wish (car + desired range). Refused
   honestly when the car is actually bookable for that range ("make a
   reservation instead") or when you already have an overlapping wish
   on it. Wishes are ranked by earliest desired pickup, first-come as
   the tie-break — the same rule the booking schedule uses.
3. **Get booked automatically** — as soon as a return is processed or
   maintenance finishes, the facade promotes the best-fitting wish into
   a real reservation (audited as `waitlist.promoted`); no re-booking
   needed, and the front desk can also serve the queue by hand.
4. **Change your mind** — option 7 lists your wishes and lets you
   leave a car's waitlist at any time.

Wishes survive restarts: they round-trip through `data/waitlist.csv`
together with the global join counter (see
[DATA_FORMATS](DATA_FORMATS.md)).

### The loyalty program (v2.7.0)

Every completed rental pays points on its invoice: **1 point per 10.00
spent**, multiplied by the rank you already hold. Ranks grow on
**lifetime points** — the points you keep even after spending them:

| Rank | Lifetime points | Earning multiplier |
|---|---|---|
| Bronze | 0 | ×1.00 |
| Silver | 250 | ×1.25 |
| Gold | 1,000 | ×1.50 |
| Platinum | 2,500 | ×2.00 |

1. **Earn** — the moment the front desk processes your return, the
   invoice pays points (a late penalty is part of the spend). The
   audit trail records `loyalty.earned` with the rank you land on;
   since v2.9.0 a return that **crosses a rank threshold** also
   prints a "Rank up!" announcement at the desk and lands in the
   trail as `loyalty.rankup`.
2. **Watch the card** — option 10 shows your rank, a progress bar to
   the next one, spendable vs lifetime points and your completed
   rentals.
3. **Redeem** — option 11 turns points into a credit on your
   outstanding bill: 10 points = 1.00, minimum 50, steps of 10, and
   never more than the bill itself — points are spent, not cashed
   out. The redemption is audited as `loyalty.redeemed`.
4. **Climb** — because the multiplier comes from the rank held
   *before* the return, every rental at a higher rank pays even more
   on the next one.

Loyalty counters round-trip through `users.csv`; accounts created
before v2.7.0 start at Bronze with zero points. The manager's
program overview lists the five newest promotions ("Recent rank-ups",
since v2.9.0), and the export option writes the per-member
`reports/loyalty_report.csv` next to the other report files.

### Dynamic discounts (v3.0.0)

Invoices are priced by one engine the moment a return is processed:

| Rate | Applied when | Value |
|---|---|---|
| Long rental | booked duration is 3+ / 7+ / 14+ / 30+ days | 3% / 7% / 12% / 18% |
| Rank | the tier held at return: Silver / Gold / Platinum | 3% / 6% / 10% |

The two rates **stack multiplicatively** — a 7% long-rental plus a
3% Silver rank takes 9.79% off the base, never a naive 10%. Late
days are charged at the **raw daily rate × 1.5** — a discount never
softens a penalty. A confirmed booking quotes the estimate from the
same engine ("Estimate: 5 day(s) × 180.00 = 900.00 (27.00 off (3%
long rental))"), a discounted return announces the amount at the
desk, and the pricing decision is audited as `discount.applied`.
Loyalty points accrue on the invoiced (discounted) total.

## Staff menu

| Option | What it does |
|---|---|
| 1. View fleet | fleet table |
| 2. Search car by name | quick lookup |
| 3. Deliver car to customer | hand a RESERVED car over → status `RENTED` |
| 4. Process car return (with penalty) | invoice priced by the discount engine + late fees at the raw rate, car returns to the fleet; the discount and any rank-up are announced at the desk, a waiting wish is auto-booked and the customer's loyalty points are credited |
| 5. Send car to maintenance | take an idle car out of service |
| 6. Finish maintenance | put the car back into `AVAILABLE`; a waiting wish is auto-booked |
| 7. Show maintenance history | full log: date, description, cost |
| 8. Serve waitlist now | book the best-fitting wish of a car on demand (names the customer who got it) |
| 9. Logout | back to the main menu |
| 10. Change my password (v3.15.0) | current password, then the new one twice |

The return flow asks for the **actual return date** (it cannot lie
before the pickup day); every day past the agreed end date is charged
at **1.5 × the daily rate** and added to the customer's balance. Since
v3.15.0 the desk sees the full invoice right away:

```text
  INVOICE | Quick R | ali
  Rental    2026-12-07 -> 2026-12-08 (2 day(s) x 35.00)  70.00
  Discount  3% Silver  -2.10
  Late fee  1 day(s) late, returned 2026-12-09  52.50
  TOTAL     120.40  (added to the customer's bill)
  Loyalty   +15 points, rank now Silver
``` After the return (and after every finished
maintenance) the facade automatically promotes the best-fitting
waitlisted wish into a reservation — option 8 covers the rare case a
wish should jump the queue right now. Serving the waitlist requires the
`handle-deliveries` permission, so customers cannot trigger it.

## Manager menu

| Option | What it does |
|---|---|
| 1. Add car | register a new car (name, brand, price/day) |
| 2. View fleet (insertion order) | walks the doubly linked list |
| 3. View fleet (sorted by name) | walks the AVL tree index |
| 4. Search fleet by keyword | case-insensitive match on names **and** brands |
| 5. Fleet statistics | composition, utilization, revenue, top earner |
| 6. Fleet analytics dashboard | live bar charts: composition, rate buckets, bookings per car, next pickups, overdue returns |
| 7. Audit log | newest 15 trail entries — logins, privileged actions, denials in red |
| 8. Loyalty program overview | members per rank, outstanding points, credit liability, top member |
| 9. Income report | per-car gross / maintenance / net + totals |
| 10. Export CSV & JSON reports | write `reports/fleet_report.csv`, `reports/bookings_report.csv` + `reports/report.json` |
| 11. Block user | lock an account immediately |
| 12. Unblock user | release a blocked account |
| 13. Create staff account | add a Staff login |
| 14. Save data to disk | flush state without leaving |
| 15. Save & logout | save and return to the main menu |
| 16. Exit program | save everything and quit |
| 17. Monthly report (v3.0.0) | pick a year + month: rentals completed, revenue booked with the discounts/late-fee split, distinct customers, revenue by car and returns per day as bars, the busiest day — and the same numbers as `reports/monthly_YYYY-MM.csv` |
| 18–20. Save as PNG | the monthly report, the loyalty overview or the analytics dashboard as an image (`reports/*.png`) |
| 21. All reports as one PDF | the three reports consolidated into `reports/all_reports_YYYY-MM.pdf` |
| 22. Driving licenses | review licenses expired or expiring within 30 days; record an expiry date |
| 23. Fleet service | odometer and service interval per car, most urgent first; record a reading |
| 24. Back up data files now | save, then copy every state file into `data/backups/<timestamp>/` |
| 25. Change my password (v3.15.0) | current password, then the new one twice |
| 26. Reset a user's password (v3.15.0) | give another account a new password and unlock it — the forgotten-password path |
| 27. User directory (v3.15.0) | every account: role, locked or active, and for customers balance, rank and license |
| 28. Change a car's daily rate (v3.15.0) | new rate for future invoices (returns are priced at return time) |
| 29. Retire a car from the fleet (v3.15.0) | remove a car for good — refused while it is rented or booked; asks for the name twice; waitlist wishes for it are withdrawn |

Every row above is also enforced inside the facade by the permission
matrix (v2.5.0, completed in v3.15.0): account and fleet management,
exports, backups and the audit trail are manager-only, deliveries,
returns and maintenance need staff rights — even if some future client
skips the menus — and each denial is written to the audit trail with
the missing permission named. A manager cannot block their own account
or the last active manager.

Options 2 and 3 show the **same data through two different structures**
— insertion order via the doubly linked list, alphabetical via the AVL
index.

### Search, statistics and reports

**Keyword search (4)** answers "what Peugeots do we have?" without
remembering exact names — it lowercases both the keyword and every
car's name/brand and reports substring hits in insertion order.
`206`, `lx` and `benz` are all valid keywords; an empty keyword is
rejected by design so a blank Enter never dumps the whole fleet.

**Fleet statistics (5)** prints the snapshot the manager actually
needs before a business decision:

```text
  FLEET STATISTICS
  ------------------------------------------------
  Fleet size                     8 car(s)
  Available                            7
  ...
  Fleet utilization                12.5%
  Gross income                 1440.00
  NET revenue                  1440.00
  Top earner                   Benz C200
```

Utilization is the share of the fleet currently **rented or reserved**
(cars under maintenance count as idle — nothing is earning while
parked).

**Export CSV & JSON reports (10)** writes the same numbers to
spreadsheets — and one JSON file:

- `reports/fleet_report.csv` — one row per car, name-sorted
- `reports/bookings_report.csv` — one row per live booking, ordered by
  start date
- `reports/loyalty_report.csv` — one row per customer, username-sorted
  (rank, spendable vs lifetime points, completed rentals, distance to
  the next rank) — since v2.9.0
- `reports/report.json` — the whole state as one JSON object
  (`stats` + `fleet` + `bookings` + `loyalty`, the loyalty program
  snapshot and every member's standing since 2.8.0), dates as ISO
  strings, all strings escaped per RFC 8259 — safe to feed straight
  into any script, spreadsheet or dashboard

The CSV files are RFC 4180 CSV with a header line; text cells that
start like a spreadsheet formula (`=`, `+`, `-`, `@`) are prefixed with
`'` so Excel/LibreOffice show them as text. The JSON layout is
sketched at the end of [DATA_FORMATS.md](DATA_FORMATS.md). The
`reports/` folder is created on demand and git-ignored, since it is
output, not state.

### Fleet analytics dashboard

**Fleet analytics dashboard (6)** renders the live state as ASCII bar
charts: fleet composition by status, the fleet split over daily-rate
buckets, bookings per car, the next five pickups with "in N days"
countdowns, and a warning line when bookings are past their end date.
The numbers are computed in the pure `Analytics` module — the same
figures the statistics screen and the JSON report carry, so all three
views can never drift apart.

## Maintenance

Any car that is not out with a customer can be sent to maintenance (a
reserved car keeps its bookings queued). Every intervention is appended
to the car's history log (day, description, cost) and feeds into the
income report as a cost; since v3.15.0 the log survives restarts
(`data/maintenance.csv`).

## Saving and data safety

- **Autosave** (v3.15.0): every action that changed something is saved
  after the action completes. Option 14 still saves on demand. Keep a
  separate backup for recovery after interrupted saves or power loss.
- **Atomic replacement per file**: the app writes and closes a new file
  before replacing the previous copy. If replacement fails (for example,
  the destination is a directory), the app reports the error and leaves
  that destination alone. Earlier files in the same save may already have
  been updated.
- **Damaged files**: rows that cannot be loaded are skipped and listed
  at startup instead of crashing the program; the untouched originals
  are copied to `data/backups/load-repair-<timestamp>/` first.

## Where is my data?

Seven CSV files in `data/` next to the binary — users, cars,
reservations, waitlist, maintenance, audit log and rental history; see
[DATA_FORMATS.md](DATA_FORMATS.md) for the exact layout. Deleting the
`data/` folder resets the app; the demo seed returns on next start.

## Troubleshooting

- **Input re-asks forever?** Every prompt validates and re-asks until
  the value is correct; `Ctrl-D` (EOF) exits cleanly instead of looping.
- **Locked out?** Three wrong passwords lock the account. A manager can
  unlock it (option 12) or set a new password (option 26). If no
  manager can log in, stop the app and run
  `car_rental --reset-password <username>` next to `data/`.
- **"Some saved data was damaged"?** The listed rows were skipped; the
  originals are in `data/backups/load-repair-<timestamp>/`. Fix the
  rows (quoting, numbers) and copy the file back, or keep going.
- **Weird fleet state from experiments?** Stop the app, delete `data/`,
  start again — the demo fleet is re-seeded.
