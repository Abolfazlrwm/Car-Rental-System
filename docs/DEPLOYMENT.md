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
docker pull ghcr.io/abolfazlrwm/car-rental-system:3.14.0
docker pull ghcr.io/abolfazlrwm/car-rental-system:latest

# interactive console (needs -t; the UI is the product here)
docker run -it ghcr.io/abolfazlrwm/car-rental-system:latest

# keep your data between runs
docker run -it -v "$PWD/data:/workspace/data" \
  ghcr.io/abolfazlrwm/car-rental-system:latest

# REST API, reachable from the host — with authentication
docker run -d -p 8080:8080 \
  ghcr.io/abolfazlrwm/car-rental-system:latest \
  --serve=8080 --bind=0.0.0.0 --token="$(openssl rand -hex 32)"
```

Every endpoint except `/health` then requires
`Authorization: Bearer <token>` (see [API.md](API.md)). Pass the token
to clients as an environment variable, never in a URL.

Notes that matter:

- The image is Debian slim; the binary is at `/usr/local/bin/car_rental`,
  workdir `/workspace`, UTF-8 locale pre-set so the Persian UI
  renders correctly inside the container.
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

## Upgrading

Back up first — it is one command in the manager menu (option 24:
`data/backups/<timestamp>/`) or a plain copy of `data/`. Newer
releases read older data files (missing columns become documented
defaults — see [DATA_FORMATS.md](DATA_FORMATS.md)); the reverse is
not guaranteed.
