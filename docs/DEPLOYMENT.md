# Deployment

Four supported ways to run the program, from a laptop binary to a
container. All of them run the same single executable.

## Desktop (the default)

```sh
./car_rental                # interactive menus, seeded fleet on first run
./car_rental --lang fa      # Persian UI
```

State lives in `data/` next to the working directory — see
[DATA_FORMATS.md](DATA_FORMATS.md) for every file. Deleting `data/`
resets to the demo seed. `reports/` holds exported CSV/JSON/PNG/PDF.

## Docker

Images are published on every tagged release to GHCR:

```sh
docker pull ghcr.io/abolfazlrwm/car-rental-system:3.15.0
docker pull ghcr.io/abolfazlrwm/car-rental-system:latest

# interactive console (needs -t; the UI is the product here)
docker run -it ghcr.io/abolfazlrwm/car-rental-system:latest

# keep your data between runs - as your own (non-root) user
docker run -it --user "$(id -u):$(id -g)" -v "$PWD/data:/workspace/data" \
  ghcr.io/abolfazlrwm/car-rental-system:latest

# REST API, reachable from the host — with authentication
printf 'CRS_API_TOKEN=%s\n' "$(openssl rand -hex 32)" > api.env   # chmod 600 it
docker run -d -p 8080:8080 --user "$(id -u):$(id -g)" --env-file api.env \
  ghcr.io/abolfazlrwm/car-rental-system:latest --serve=8080 --bind=0.0.0.0
```

Every endpoint except `/health` then requires
`Authorization: Bearer <token>` (see [API.md](API.md)). Pass the token
through an env file rather than `--token=…`: command-line arguments
show up in `ps` and in `docker inspect`'s args. Never put it in a URL.

Notes that matter:

- The image is Debian slim; the binary is at `/usr/local/bin/car_rental`,
  workdir `/workspace` (writable for any uid, so `--user` works with or
  without a volume), UTF-8 locale pre-set so the Persian UI renders
  correctly inside the container. The default user is root only so
  existing bind-mount setups keep working — prefer `--user`.
- `docker stop` sends SIGTERM; `--serve` exits cleanly on it (v3.15.0).
- The REST server binds **127.0.0.1 by default — inside the
  container that means the published port would stay unreachable**.
  Pass `--bind=0.0.0.0` as shown above whenever you use `-p`.
- The API is read-only (see [API.md](API.md)). Since v3.14.0 it
  also authenticates: `--token` requires a bearer token on every
  call except `/health`. Binding `0.0.0.0` is still meant for
  isolated networks, home labs or a reverse proxy that adds TLS —
  do not put any unauthenticated service raw on the internet.

## Termux (Android)

The release ships a fully static `car_rental-android-arm64.tar.gz`
(and `android-x86_64.tar.gz` for Intel devices/emulators):

```sh
tar xzf car_rental-android-arm64.tar.gz
./car_rental            # no install step, no root, runs from $HOME
```

The archive includes `README-Termux.txt` with the storage-permission
note. The binary is static (musl), so nothing else is needed.

## WebAssembly (browser)

The Emscripten bundle is the live demo: served from
`abolfazlrwm.github.io/Car-Rental-System/demo.html`, mirrored on
Vercel, and shipped as `car_rental-wasm-demo.zip` on every release
for fully offline use. It runs the same `mainApp.cpp` — menus,
reports, PNG/PDF downloads — entirely client-side. Since v3.14.0 the
interactive demo **persists in the browser**: saving (option 14 or
the exit paths) mirrors the state files into `localStorage`, and a
reload restores the same fleet; *Reset* wipes it. `--demo` autoplay
keeps its fresh-fleet contract.

## Reverse proxy (production REST)

The API is GET-only and bearer-token authentication is optional:
without `--token` it is open on its bind address; with `--token` every
endpoint except `/health` requires a bearer token. For production,
prefer enabling `--token` and/or enforcing authentication at the proxy.
The intended network shape is:

```
internet → TLS termination + auth at the proxy → 127.0.0.1:8080
```

Example: run `car_rental --serve=8080` (default loopback bind) on the
same host as nginx/Caddy, and let the proxy own TLS, rate limiting
and authentication. If the proxy runs in a container, use the
`--bind=0.0.0.0` Docker variant above on a private Docker network
only.

## Account recovery

If nobody can log in as a manager (for example the only manager
account got locked after three wrong passwords), stop the program and
run, next to the `data/` folder:

```sh
car_rental --reset-password admin     # asks twice for the new password
```

It sets the password, unlocks the account and records
`password.recovered` in the audit trail. It needs the same file-system
access as editing `data/users.csv`, so it grants nothing new.

## Upgrading

Back up first — it is one command in the manager menu (option 24:
`data/backups/<timestamp>/`) or a plain copy of `data/`. Newer
releases read older data files (missing columns become documented
defaults — see [DATA_FORMATS.md](DATA_FORMATS.md)); the reverse is
not guaranteed.

**3.14 → 3.15.** Nothing to migrate: existing data loads as is.
Things to know:

- Each account's password hash is upgraded to the 600,000-iteration
  format on its next successful login. A file containing upgraded
  hashes cannot be verified by 3.14.x or older — keep the pre-upgrade
  backup if you might downgrade.
- A new `data/maintenance.csv` holds the maintenance history (older
  releases simply ignore it).
- New passwords need 8+ characters; existing shorter passwords keep
  working until they are changed.
- The console now saves after every change. If a save fails it says
  so — before, a failed save still printed "Data saved".
