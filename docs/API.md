# REST API

A small read-only HTTP interface over the same `RentalManager` the
console screens use (v3.7.0+). Plain sockets, zero dependencies, JSON
with `charset=utf-8`.

## Running it

```sh
car_rental --serve              # 127.0.0.1:8080 (the default)
car_rental --serve=9000         # explicit port
car_rental --serve=8080 --bind=0.0.0.0   # reachable beyond localhost
car_rental --serve=8080 --token="$(openssl rand -hex 32)"   # authenticated mode
```

## Authentication (v3.14.0)

Without `--token` the API is open on its bind address — meant for the
loopback default. `--token=SECRET` switches to authenticated mode:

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
| `GET /pickups` | `days=N` | upcoming pickups (1..30) |
| `GET /monthly` | `year=Y&month=M` | the monthly report |
| `GET /reports/monthly.png` | `year=Y&month=M` | monthly report as PNG |
| `GET /reports/loyalty.png` | — | loyalty raster as PNG |
| `GET /reports/dashboard.png` | — | analytics dashboard as PNG |
| `GET /reports/all.pdf` | `year=Y&month=M` | one consolidated PDF |

Status codes: `200` OK · `400` malformed request line ·
`401` missing/invalid bearer token (authenticated mode) ·
`404` unknown car/route · `405` anything but GET.
Errors are JSON too: `{"error":"..."}`.

## Examples

```sh
curl -s http://127.0.0.1:8080/health
# {"ok":true,"service":"car-rental","live":true}

curl -s http://127.0.0.1:8080/version
# {"name":"Car Rental Management System","c++":"C++17","dependencies":0}

curl -s http://127.0.0.1:8080/cars | head -c 400
# {"count":6,"cars":[{"name":"Camaro ZL1","brand":"Chevrolet",
#   "pricePerDay":120.0,"status":"Available","reservations":0,
#   "waitlisted":0,"netRevenue":0.0},...]}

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
