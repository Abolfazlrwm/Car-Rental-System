# REST API

A small read-only HTTP interface over the same `RentalManager` the
console screens use (v3.7.0+). Plain sockets, zero dependencies, JSON
with `charset=utf-8`.

## Running it

```sh
car_rental --serve              # 127.0.0.1:8080 (the default)
car_rental --serve=9000         # explicit port
car_rental --serve=8080 --bind=0.0.0.0   # reachable beyond localhost
CRS_API_TOKEN="$(openssl rand -hex 32)" car_rental --serve=8080   # authenticated mode
```

`--token=SECRET` works too, but an argument is visible to every local
user through `ps` / `/proc/<pid>/cmdline`; the `CRS_API_TOKEN`
environment variable (v3.15.0) is not. Tokens shorter than 16
characters draw a warning. SIGINT / SIGTERM stop the server cleanly
with exit status 0 (`docker stop` included).

## Authentication (v3.14.0)

Without a token the API is open on its bind address — meant for the
loopback default. In that open loopback mode every request must name a
loopback host (`Host: 127.0.0.1:8080`, `localhost`, `[::1]`); anything
else gets `403`. That stops DNS rebinding, where a malicious web page
reaches your local port through your own browser under its own domain
name (v3.15.0). Opening the API on a non-loopback address without a
token prints a warning at startup. A token (`CRS_API_TOKEN` or
`--token`) switches to authenticated mode:

- every GET except `GET /health` must carry
  `Authorization: Bearer SECRET`;
- missing or wrong credentials answer `401` with a
  `WWW-Authenticate: Bearer` challenge and `{"error":"..."}`;
- the comparison is **constant-time** (no early exit on the first
  differing byte), the token never appears in a log line, and
  `/health` stays open so liveness probes keep working.

```sh
TOKEN=$(openssl rand -hex 32)
car_rental --serve=8080 --token="$TOKEN" &
curl -s -o /dev/null -w '%{http_code}\n' http://127.0.0.1:8080/cars            # 401
curl -s -o /dev/null -w '%{http_code}\n' -H "Authorization: Bearer $TOKEN" \
     http://127.0.0.1:8080/cars                                                # 200
curl -s -o /dev/null -w '%{http_code}\n' http://127.0.0.1:8080/health         # 200 (open)
```

- The server binds **127.0.0.1 unless `--bind` says otherwise**;
  `--bind` accepts a numeric IPv4 address only.
- Mutations stay in the TUI — this API is **GET-only by design**;
  anything else answers `405`.
- Authentication is **optional**, not automatic. Without `--token`, every
  route is readable by anyone who can reach the bind address; with
  `--token`, every route except `/health` requires the bearer credential.
  The API is read-only, but it exposes fleet details, reservations,
  financial summaries and audit entries; treat those as operational
  data, not public content.
- The server speaks plain HTTP and does not provide TLS. Keep the
  default loopback binding for local use. For remote access, require
  a strong token and put the service behind a TLS-terminating,
  access-controlled reverse proxy or private network. `/health`
  deliberately remains unauthenticated for liveness probes.
- The server handles **one connection at a time** — it is a local,
  read-only dashboard API. A client gets 2 s per read and 5 s for its
  whole request header before it is cut off (v3.15.0; before, one idle
  connection blocked everyone indefinitely). Put a reverse proxy in
  front of anything shared.
- Every response carries `Cache-Control: no-store` and
  `X-Content-Type-Options: nosniff`; logged request lines are
  sanitised (control characters become `?`).
- The WebAssembly build has no sockets; `--serve` there reports the
  server as unavailable (the router itself is compiled and tested).

## Endpoints

| Endpoint | Query | What it returns |
|---|---|---|
| `GET /health` | — | liveness: `{"ok":true,...}` |
| `GET /version` | — | name, language standard, dependency count |
| `GET /cars` | — | fleet, name-sorted |
| `GET /cars/{name}` | — | one car (`404` when absent) |
| `GET /cars/{name}/reservations` | — | live bookings on that car |
| `GET /stats` | — | fleet snapshot + waitlist depth |
| `GET /loyalty` | — | loyalty program snapshot |
| `GET /audit` | `limit=N` | newest audit entries (cap 500) |
| `GET /pickups` | `days=N` | upcoming pickups fleet-wide (1..30), soonest first: booking id, car, date, days away, series id — no customer names |
| `GET /monthly` | `year=Y&month=M` | the monthly report |
| `GET /reports/monthly.png` | `year=Y&month=M` | monthly report as PNG |
| `GET /reports/loyalty.png` | — | loyalty raster as PNG |
| `GET /reports/dashboard.png` | — | analytics dashboard as PNG |
| `GET /reports/all.pdf` | `year=Y&month=M` | one consolidated PDF |

Query numbers are parsed strictly (`limit=1e3` is a `400`, not `1`).

Status codes: `200` OK · `400` malformed request or query ·
`401` missing/invalid bearer token (authenticated mode) ·
`403` non-loopback `Host` in open loopback mode · `404` unknown
car/route · `405` anything but GET (with `Allow: GET`) · `408` request
incomplete or too slow · `431` request headers over 8 KiB ·
`500` internal error. Errors are JSON too: `{"error":"..."}`.

> **v3.15.0 fix:** `/pickups` used to call the customer-only reminder
> view without a session and therefore always answered an empty list.
> It now returns the desk's fleet-wide view.

## Examples

```sh
curl -s http://127.0.0.1:8080/health
# {"ok":true,"service":"car-rental","live":true}

curl -s http://127.0.0.1:8080/version
# {"name":"Car Rental Management System","c++":"C++17","dependencies":0}

curl -s http://127.0.0.1:8080/cars | head -c 300
# {"count":8,"cars":[{"name":"Benz C200","brand":"Mercedes",
#   "pricePerDay":180.00,"status":"AVAILABLE","reservations":0,
#   "waitlisted":0,"netRevenue":0.00},...]}

curl -s "http://127.0.0.1:8080/pickups?days=7"
# {"days":7,"count":1,"pickups":[{"id":3,"car":"Quick R",
#   "start":"2026-12-08","daysAway":1,"seriesId":0}]}

curl -s http://127.0.0.1:8080/audit?limit=5
curl -o monthly.png "http://127.0.0.1:8080/reports/monthly.png?year=2026&month=11"
```

PNG/PDF responses carry the real content type and bytes the console
writers produce — the same files `reports/` holds on disk.

## Testing without sockets

The router (`rest::routeGet`) is pure: it takes a path + query and
returns a `Response`. The unit suite drives every endpoint through
it — including `400`/`404`/`405` paths, URL decoding and query
parsing — so the API contract is regression-tested without a single
open socket.
