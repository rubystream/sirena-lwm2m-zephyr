# Development Guide

This guide expands the root `README.md` and is the detailed reference for the
containerized Zephyr development environment. Keep `README.md` concise and put
detailed setup, troubleshooting, and guardrails here.

## Host and Container Responsibilities

- The host runs only Node.js helpers (`npm run check`, orchestration scripts) and
  Docker Compose. It never runs `west`, CMake, compilers, or flash tools.
- All Zephyr tooling runs inside the Docker containers defined by
  `compose.yml` and `Dockerfile`.
- Source is bind-mounted from the repository root into `/workspace`, so edits are
  visible to the container immediately.
- External Zephyr workspace and compiler cache are stored in named Docker volumes
  and persist across container runs.

## Layout Rules

- Implementation code lives under `src/` (for example `src/smoke/`).
- Developer-facing documentation lives under `docs/`.
- The repository root keeps the project entry point, agent instructions, and the
  Zephyr/host build metadata expected by tooling: `README.md`, `AGENTS.md`,
  `compose.yml`, `Dockerfile`, `package.json`, `west.yml`, and npm scripts under
  `scripts/`.
- Generated output such as `build/`, `.west/`, `modules/`, and `twister-out/`
  is ignored by Git and must never be committed.

## First-Time Setup

Prerequisites:

- Git
- Node.js LTS `24.22.0` (see `.nvmrc`, `.node-version`, and `mise.toml`)
- Docker Engine with the Compose plugin

Clone and verify the host toolchain:

```sh
git clone https://github.com/rubystream/sirena-lwm2m-zephyr.git
cd sirena-lwm2m-zephyr
npm run check
```

Verify the container can run the pinned Zephyr toolchain:

```sh
npm run zephyr:up
docker compose exec zephyr west --version
```

Initialize and update the external Zephyr workspace:

```sh
npm run init
npm run update
```

Build and run the smoke target:

```sh
npm run build
npm run test
```

`npm run smoke` performs the initialization, update, and build in one command and
exits non-zero on any failure:

```sh
npm run smoke
```

A successful run prints `sirena zephyr smoke ok`.

## Daily Commands

| Task | Command |
| --- | --- |
| Verify Node.js version | `npm run check` |
| Start persistent dev container | `npm run zephyr:up` |
| Stop and remove persistent dev container | `npm run zephyr:down` |
| Initialize workspace (once or after volume reset) | `npm run init` |
| Update Zephyr checkout | `npm run update` |
| Build smoke target | `npm run build` |
| Run smoke target | `npm run test` |
| Build and run registry tests | `npm run test:registry` |
| Build and run codec tests | `npm run test:codec` |
| Build and run objects tests | `npm run test:objects` |
| Build and run objects tests with optional resources | `npm run test:objects-optional` |
| Build and run firmware-update tests | `npm run test:firmware-update` |
| Build and run endpoint tests | `npm run test:endpoint` |
| Build and run protocol tests with firmware update | `npm run test:protocol-firmware` |
| Build and run CoAP transport tests | `npm run test:coap` |
| Build and run CoAP/TCP transport tests | `npm run test:coap-tcp` |
| Build and run the CoAP/TCP transport tests without the noSec gate | `npm run test:coap-tcp-nosec` |
| Build and run the CoAP/TCP transport tests with a firmware package and a raised announced maximum | `npm run test:coap-tcp-large` |
| Build and run the CoAP/TCP transport tests with a short response timeout | `npm run test:coap-tcp-stall` |
| Build and run the CoAP/TLS transport tests | `npm run test:coap-tls` |
| Build and run the CoAP/TLS transport tests with a firmware package | `npm run test:coap-tls-large` |
| Build and run the CoAP/TLS transport tests with a short response timeout | `npm run test:coap-tls-stall` |
| Build and run CoAP transport tests with a larger CoAP option length | `npm run test:coap-override` |
| Build and run DTLS transport tests | `npm run test:dtls` |
| Build and run DTLS transport tests with firmware update | `npm run test:dtls-firmware` |
| Build and run DTLS transport tests with the noSec development gate open | `npm run test:dtls-nosec` |
| Build and run protocol tests | `npm run test:protocol` |
| Build and run the protocol bounds tests | `npm run test:protocol-bounds` |
| Build and run MQTT transport tests | `npm run test:mqtt` |
| Build and run the protocol tests with the bootstrap enabled | `npm run test:protocol-bootstrap` |
| Build and run the protocol tests with a short bootstrap step timeout | `npm run test:protocol-bootstrap-timeout` |
| Build and run the protocol tests with the bootstrap retries | `npm run test:protocol-bootstrap-retry` |
| Build and run the protocol tests with the bootstrap rotation | `npm run test:protocol-bootstrap-rotation` |
| Build and run the DTLS tests with the bootstrap enabled | `npm run test:dtls-bootstrap` |
| Build and run the sample tests with the bootstrap enabled | `npm run test:sample-bootstrap` |
| Build the native simulator sample | `npm run build:sample` |
| Run the native simulator sample | `npm run run:sample` |
| Build the native simulator sample with the bootstrap flow | `npm run build:sample-bootstrap` |
| Run the native simulator sample with the bootstrap flow | `npm run run:sample-bootstrap` |
| Build and run the end-to-end sample tests | `npm run test:sample` |
| Build and run the two-tier conformance harness | `npm run test:conformance` |
| Build and run the Leshan tier of the conformance harness | `npm run test:conformance:leshan` |
| Build and run the Sirena tier of the conformance harness | `npm run test:conformance:sirena` |
| Remove build output | `npm run clean` |
| Full smoke workflow | `npm run smoke` |
| Flash firmware (opt-in) | `npm run flash` |
| Deploy firmware (opt-in) | `npm run deploy` |

Registry APIs and the built-in objects API are not thread-safe. The
application calls them while it prepares the client, before it starts the
transport and the engine thread runs, and the engine calls them from the
engine thread. The transport API is called from the application, the
transport work itself runs in the engine thread.
`sirena_lwm2m_set_value()` of the objects API is the exception: it applies the
write in engine context, so an application thread may publish a value with it.
See [Built-in LwM2M Objects](objects.md) and [Transport Bindings](transport.md).

Rebuild from scratch without removing dependencies:

```sh
npm run clean
npm run build
npm run test
```

Start the persistent dev container once, then run arbitrary Zephyr tooling in it:

```sh
npm run zephyr:up
docker compose exec zephyr west --version
```

Stop the container when it is no longer needed:

```sh
npm run zephyr:down
```

## Image Pinning

The Docker build pins the upstream Zephyr base image in `Dockerfile`:

```text
FROM zephyrprojectrtos/zephyr-build:v0.30.0
```

`compose.yml` builds a derived project image tagged
`sirena-lwm2m-zephyr-dev:v0.30.0` from that Dockerfile. The upstream base image
tag must remain `zephyrprojectrtos/zephyr-build:v0.30.0` unless a deliberate
upgrade is reviewed and documented. Verify it with:

```sh
grep '^FROM' Dockerfile
```

Rebuild the derived image after changes to `Dockerfile`:

```sh
docker compose build
```

## Caching

- `zephyr-workspace` volume mounted at `/opt/zephyr-workspace`: stores the
  initialized `west` manifest and checked-out Zephyr source. Reused across runs
  to avoid repeated downloads.
- `ccache` volume mounted at `/root/.ccache`: stores compiler cache output and
  speeds up rebuilds.
- Docker image layers cache the derived development image.
- `build/` holds the current build tree and is created under the bind-mounted
  repository path. It is ignored by Git.

Clear only the current build output:

```sh
npm run clean
```

Clear the compiler cache:

```sh
docker compose run --rm zephyr rm -rf /root/.ccache/*
```

Reset all named volumes, including the Zephyr workspace:

```sh
docker compose down -v
npm run init
npm run update
```

## Flashing and Deployment

Hardware flashing/deployment is opt-in and isolated behind the `flash` Compose
profile. It runs a privileged container with access to `/dev/bus/usb`.

Commands:

```sh
npm run flash
npm run deploy
```

Both run `west flash -d /workspace/build` inside the profiled container.

### Host Permissions

Flashing requires host access to USB programming/debugging hardware.

- User must have permission to access `/dev/bus/usb` (commonly via the
  `plugdev` group or udev rules provided by the probe vendor).
- Privileged containers bypass some checks but still depend on host kernel
  device nodes. Ensure the target device is connected before starting.
- On Linux, add the user to the relevant group or install vendor udev rules;
  re-login or reload udev after changes.

### Devices

- `/dev/bus/usb` is passed into the `flash` service.
- The connected programmer/debug probe (for example J-Link, ST-Link, or
  OpenOCD-supported adapter) must be detected by the host.
- Verify with `lsusb` before flashing.

### Safety Notes

- The `flash` profile is privileged and grants broad device access; use it
  only when flashing is required.
- Never run untrusted code in the privileged container.
- Confirm the correct target board and build artifact before flashing to avoid
  overwriting firmware on the wrong device.
- Keep the default `zephyr` service for everyday builds; do not enable the
  profile in CI unless hardware is provisioned.
- Disconnect or power-cycle devices carefully; avoid flashing during power
  instability.

## Troubleshooting

- `npm run check` fails on Node.js version: use Node.js `24.22.0` and reload the
  shell, or select it with `nvm use`, `mise`, or `asdf`.
- Docker permission errors: ensure the current user can access the Docker socket,
  then re-login.
- Image build failures: verify network access and rebuild with
  `docker compose build`.
- Corrupted or incomplete workspace: reset volumes with `docker compose down -v`,
  then run `npm run init` and `npm run update`.
- Stale object or cache errors: run `npm run clean`; if they persist, clear the
  `ccache` volume and rebuild.
- `west update` revisions may take time and network access.
- Flashing failures: connect the probe, run `lsusb`, verify host permissions, and
  use only `npm run flash` or `npm run deploy`.
- Run all commands from the repository root so Compose and npm resolve the
  correct paths.

## The bootstrap in an application

An application that lets a device ask a bootstrap server for its account uses
three calls of the module and one header:

1. `sirena_lwm2m_provision_instance()` of `sirena/lwm2m/objects.h` writes the
   bootstrap account into the instance the application wants for it, with the
   bootstrap flag set.
2. `sirena_lwm2m_bootstrap()` of `sirena/lwm2m/bootstrap.h` runs the
   sequence and returns when it ends. The result carries the security
   instance and the server instance of the account the bootstrap produced.
3. `sirena_lwm2m_erase_account()` of `sirena/lwm2m/objects.h` empties the
   bootstrap account once the application persisted the account it received.

The call is compiled out unless the build sets
`CONFIG_SIRENA_LWM2M_BOOTSTRAP`, and the header declares it only then. The
MQTT binding does not carry the bootstrap: the CoAP and the CoAP/DTLS bindings
do. The CoAP binding carries it in the noSec mode only, the CoAP/DTLS binding
in the PSK, the raw public key and the certificate modes.

The bounds of the module are the limits the application has to plan for:

| Bound | Symbol | Default |
| --- | --- | --- |
| Accounts the store holds | `CONFIG_SIRENA_LWM2M_SECURITY_INSTANCES`, `CONFIG_SIRENA_LWM2M_SERVER_INSTANCES` | `2` each |
| Attempts of one bootstrap call | `CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_COUNT` | `3` |
| Interval between two attempts | `CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_INTERVAL_MS` | `1000` |
| Time the session waits for a step | `CONFIG_SIRENA_LWM2M_BOOTSTRAP_STEP_TIMEOUT_MS` | `30000` |

The contract of the application, the account store and the failure codes of
every step are in the [built-in objects guide](objects.md#the-account-store-and-the-bootstrap-contract),
the [protocol guide](protocol.md#the-bootstrap-sequence) and the
[transport guide](transport.md#the-bootstrap-session).

## Reference

- [Container and npm scripts](../package.json)
- [Built-in LwM2M objects](objects.md)
- [Transport bindings](transport.md)
- [Protocol core](protocol.md)
- [Native simulator sample](sample.md)
- [Compose services](../compose.yml)
- [Docker build](../Dockerfile)
- [Project entry point](../README.md)
- [Agent instructions](../AGENTS.md)
- [Zephyr Project](https://github.com/zephyrproject-rtos/zephyr)
- [Zephyr flashing and debugging](https://docs.zephyrproject.org/latest/develop/flash_debug/index.html)
- [Docker Compose profiles](https://docs.docker.com/compose/profiles/)

## Codec Error Codes

Codec APIs use negative `errno` values: `-EINVAL` for invalid arguments, `-ENOMEM`
for insufficient capacity or configured limits, and `-ENOTSUP` for unsupported
formats or unimplemented decode paths.

## Transport Error Codes

The transport interface and the CoAP/UDP, CoAP/DTLS and MQTT bindings use
negative `errno` values: `-EINVAL` for an invalid argument or a client
state that cannot be registered, `-ENOTSUP` for an unsupported scheme, a
missing binding, a transport that is not running or a security mode that
is not implemented, `-ENOMEM` for a value that does not fit the
configured capacity, `-ENOENT` for a missing object, a missing credential
or an unknown registration, `-EALREADY` for an engine thread that is
already running and `-EAGAIN` for an engine thread that cannot be created
or for a full engine queue, which only `sirena_lwm2m_engine_start()` and
`sirena_lwm2m_engine_submit()` return. The
server response codes are mapped to distinct codes so that the caller can
tell them apart: `-EBADMSG` for a bad request, `-EACCES` for a forbidden
request, `-EPROTO` for a precondition that failed, `-EEXIST` for a
registration that already exists, `-ETIMEDOUT` for a server that did not
answer in time and `-ECONNREFUSED` for a broker that refused the
connection. The bindings add `-EPERM` for the closed noSec development
gate, `-EACCES` for a failed DTLS handshake and `-EBUSY` for a
configuration that the engine thread already owns. See
[Transport Bindings](transport.md) for the full tables.

## Objects Error Codes

The built-in objects module and the typed application API use the same negative
`errno` values: `-EINVAL` for a type mismatch or an invalid argument, `-ENOENT`
for an unknown object, instance or resource, `-ENOMEM` for a value that exceeds
the configured capacity, and `-ENOTSUP` for an operation the resource does not
support. The thread-safe setter `sirena_lwm2m_set_value()` adds `-EINVAL` for
a missing value and `-ENOTSUP` for a value of a type the registry does not
store. See [Built-in LwM2M Objects](objects.md) for the full API reference, the
resource sets and the Kconfig symbols.
