# The Conformance Harness: Leshan and Sirena

The harness runs the real client against a real LwM2M server and checks, from
the point of view of the server, that the client registers, publishes telemetry
and answers the commands of the server.

It runs in two tiers, because no single server covers the whole LwM2M 1.2
wire format.

| Tier | Server | The client advertises | The server shows |
| --- | --- | --- | --- |
| 1 | Leshan `2.0.0-M18` | `lwm2m=1.1` | `1.1` |
| 2 | `sirena-lwm2m2-server` | `lwm2m=1.2` | `1.2` |

| Part | Path |
| --- | --- |
| Leshan server image | `src/tests/conformance/leshan.Dockerfile` |
| Sirena server image | `src/tests/conformance/sirena-lwm2m2.Dockerfile` |
| Client under test | `src/tests/conformance/src/test_conformance.c` |
| Orchestration of the run | `src/tests/conformance/harness.py` |
| The adapter of a server | `src/tests/conformance/servers/` |
| The observer of the wire | `src/tests/conformance/servers/wire.py` |
| Build files of the client | `src/tests/conformance/CMakeLists.txt`, `src/tests/conformance/prj.conf` |
| Configuration symbols of the harness | `src/tests/conformance/Kconfig.conformance` |
| The version of a tier | `src/tests/conformance/prj-leshan.conf`, `src/tests/conformance/prj-sirena.conf` |
| Services of the run | `compose.yml` |
| Host entry point | `scripts/test-conformance.sh` |

## Why the matrix has two tiers

**Leshan knows the LwM2M versions `1.0` and `1.1` only.** Its `LwM2mVersion`
enum has no other value in any release, and Leshan `2.0.0-M18` refuses a
registration that advertises `lwm2m=1.2` with `4.15 Unsupported
Content-Format` and the payload `unsupported lwm2m version`. The check was
added to Leshan in `M18`, so the newest Leshan is also the strictest one.

A conformance oracle may not be lenient: a server that tolerates a version
string it does not implement proves nothing about that version. The Leshan tier
therefore verifies the client up to the version Leshan really implements,
`lwm2m=1.1`, against the newest Leshan release, `2.0.0-M18`. The client
announces the version it is asked to announce through the Kconfig symbol
`CONFIG_SIRENA_LWM2M_LWM2M_VERSION`, so the tier picks it without a patch of
the source.

The Sirena server implements the LwM2M 1.2 line, so the second tier verifies
`lwm2m=1.2` against it. The Sirena server is strict about the wire format as
well: it rejects a value it cannot decode instead of taking it, which is what
makes it the oracle of the 1.2 tier.

The client keeps `1.2` as the shipped default of
`CONFIG_SIRENA_LWM2M_LWM2M_VERSION`, because the client is an LwM2M 1.2
client. Only the tiers choose another value.

## The pinned servers

### Leshan `2.0.0-M18`

The image runs the self contained `leshan-demo-server` artifact of Maven
Central, so it needs no other artifact and the host needs no Java. The
`src/tests/conformance/leshan.Dockerfile` keeps `2.0.0-M18` as the default of
its own build argument and checks the SHA-256 sum of the jar. The sum is the
guard: a jar that does not match the pinned sum stops the build instead of
changing the server silently.

The version is named in `compose.yml`, in the tag of the image and in the
build argument of the `leshan` service.

### `sirena-lwm2m2-server`

There is no published image of the Sirena server on Docker Hub, ghcr.io or
quay.io, so the harness builds it. The image is built from the published npm
package `@sirena-lwm2m/server` `0.5.0`, which ships the compiled `dist/` in
its tarball, so a runtime-only image from the tarball is the same server the
upstream project builds from its private source repository.

The `src/tests/conformance/sirena-lwm2m2.Dockerfile` downloads the tarball of
that exact version from the npm registry and checks it twice before it installs it:
against the `shasum` of the registry and against its `integrity` value, which
is the SHA-512 sum of the tarball. A tarball that does not match stops the
build. The dependency of the server, `@sirena-lwm2m/core`, is installed with
its exact version `0.7.0`, so the image is built from fixed inputs. The image
is built on `node:24.22.0-slim`, the Node.js version the repository pins for
the host toolchain. The image runs the server with its in-memory store on the
CoAP port `5683` and on the HTTP port `8080`, which is the default of the
upstream Dockerfile. The Sirena tier starts the CoAP/TCP transport on the same
port `5683`, so the client registers with `coap+tcp://192.168.0.1:5683`.

The server prints a warning on its standard error when it binds to a
non-loopback address with the in-memory store. The warning is expected and
does not fail the run.

The same package carries the bootstrap server: the `sirena-bootstrap` command
of the package serves the bootstrap interface on the CoAP port `5783` and its
management REST API on the port `8090`. The `sirena-bootstrap` service of
`compose.yml` runs it with the same image and the same network namespace as
the management server, so both see the same addresses.

## What the harness proves

Both tiers assert the same behaviours, and they assert them from the point of
view of the server:

1. **Registration.** The server shows the endpoint with the parameters the
   client claims: the endpoint name `sirena-conformance`, the lifetime `300`,
   the LwM2M version of the tier, the binding mode of the tier (`U` for
   Leshan, `T` for the Sirena tier) and the objects `1` and `3` the client
   registers (the Sirena tier also carries `5`).
2. **Telemetry.** The server observes the Device 9 Battery Level resource of
   the client and receives the notifications of it with the value the client
   publishes. The harness checks the type of the value as well and fails the
   run when the server reports no type, so a server that could not decode the
   value fails the run.
3. **Read.** The server reads the Device 9 resource and gets the value the
   client published.
4. **Write.** The server writes the Device 14 UTC offset resource and the
   client answers. The server reads the resource back and gets the value it
   wrote.
5. **Execute.** The server executes the Device 4 Reboot resource and the
   client answers.
6. **Deregistration.** The server reports the deregistration of the client
   and the client stops with the exit code `0`.

The Sirena tier proves one more behaviour, the bootstrap of the client. The
[bootstrap proof](#the-bootstrap-proof-sirena-tier) names the assertions of
that proof. It also proves the [firmware update flow](#firmware-update-flow-sirena-tier-only),
with a package of four bytes and with a package that is larger than the frame
the default announced maximum accepts.

The client under test asserts the same flow from its own side: it registers,
it publishes telemetry to an observer, it keeps the value the server wrote and
it receives the command of the server. Both sides fail the run when they do
not see what they expect.

## The two servers do not share an API

The two servers expose different REST APIs, so the harness drives each of them
through its own adapter in `src/tests/conformance/servers/`.

| | Leshan | Sirena |
| --- | --- | --- |
| The client is addressed by | the endpoint name | the server assigned id, for example `c1` |
| The registration document | `endpoint`, `lifetime`, `lwM2mVersion`, `bindingMode`, `objectLinks` | `endpointName`, `lifetimeSeconds`, `enablerVersion`, `bindingMode`, `objectList` |
| The observations | an event stream on `/api/event` | `GET /api/clients/:id/observations/:observationId/notifications` |
| A read | `GET /api/clients/{endpoint}{path}` | `POST /api/clients/:id/read` |
| A write | `PUT /api/clients/{endpoint}{path}` | `POST /api/clients/:id/write` |
| An execute | `POST /api/clients/{endpoint}{path}` | `POST /api/clients/:id/execute` |

The adapter of a server hides those differences from the flow of the harness,
which is the same for both tiers.

## Running the harness

```sh
npm run test:conformance
```

The script runs both tiers and reports which tier failed. A single tier runs
with:

```sh
npm run test:conformance:leshan
npm run test:conformance:sirena
```

The script exits with a non-zero status when an assertion of the harness or of
the client fails, so it can be used as a gate in a pipeline. The run is
repeatable: it can be started again right after it finished, and it leaves no
TAP device, no container and no port behind.

`npm run test:leshan` is the name the harness had before the matrix was split
in two. It runs the Leshan tier and is kept so that the pipelines that call it
keep working.

The host needs Docker and the `/dev/net/tun` device. It needs no Java, no
Node.js for the server, no TAP device of its own and no privileges: the device
and the capability live in the container.

A fresh checkout has no west workspace yet, so the first run creates it and
clones the whole Zephyr tree into it, which takes a while. The later runs
reuse that workspace and only rebuild the client.

## How the run is wired

The native simulator has no network of its own. It reaches the host through a
TAP device, which is the only way to put the Zephyr network stack on the wire
against a server that is not part of the process.

1. The `leshan` service of `compose.yml` runs the demo server of Leshan
   `2.0.0-M18`. It listens for CoAP on the port `5683` and serves its REST API
   on the port `8080`. The `sirena-lwm2m2` service runs the Sirena server on
   the same two ports, and the `sirena-bootstrap` service runs the bootstrap
   server of the same package next to it, on the CoAP port `5783` and the REST
   port `8090`.
2. The `leshan-client` service shares the network namespace of the `leshan`
   service, the `sirena-client` service the one of the `sirena-lwm2m2`
   service, so both see the same addresses.
3. The client under test is a native simulator build with
   `CONFIG_ETH_NATIVE_TAP=y`. The driver of Zephyr creates the TAP device
   `zeth` itself and the harness never creates it, because a second
   `TUNSETIFF` for the same name fails with `EBUSY`.
4. The harness waits for the device `zeth` to appear, gives its Linux side the
   address `192.168.0.1/24` and brings it up. The Zephyr side takes the
   address `192.168.0.2/24` from `CONFIG_NET_CONFIG_MY_IPV4_ADDR`.
5. The Leshan client registers with `coap://192.168.0.1:5683` and the Sirena
   client with `coap+tcp://192.168.0.1:5683`. The registration
   reaches the server through the TAP device, and the answer of the server
   travels back the same way.
6. The harness drives the server through its REST API: it observes the
   resource, it reads it, it writes it and it executes it. It watches the
   events of the server for the notification and the deregistration.
7. In the Sirena tier the harness gives the bootstrap server the profile of
   the endpoint before it starts the client, so the client never asks for a
   bootstrap without a profile. It watches the frames of the device `zeth`
   while the sequence runs and reads the requests the bootstrap server sends
   to the client, so the steps of the sequence are proven from the wire.

The client and the harness run at the same time: the device `zeth` only exists
while the client runs, and the client retries its registration until the
harness has given the Linux side of the device an address.

## The clock of the native simulator

The native simulator advances its clock as fast as it can when every thread
sleeps. That is the right behavior for a test that runs against an in-process
peer, and the wrong behavior for a client that waits for a real network
answer: the client would give up on the CoAP retransmission before the answer
of the server arrives.

The harness therefore starts the client with the `--rt` switch of the native
simulator, which ties the clock of the simulator to the clock of the host. The
timeouts of the client then mean what they mean on a device.

## The harness and the client code

The client under test uses the public API of the module, the same way an
application does: it provisions the client, it starts the transport, it
registers, it publishes telemetry with `sirena_lwm2m_notify_resource()` and it
registers an execute handler with `sirena_lwm2m_set_execute_handler()`. The
harness does not mock the client, it does not replace the transport and it does
not touch the wire format of the client.

The `Kconfig.conformance` file holds the values both sides agree on: the
server URI, the endpoint name, the lifetime, the binding mode, the telemetry
value and the value the server writes. The client is built from them, and the
harness reads them from the resolved configuration of that build, the `.config`
file of the build directory, so the harness always sees the values the client
was built with and the client and the harness cannot drift apart.

The Sirena tier holds two more symbols of the harness:
`CONFIG_SIRENA_LWM2M_CONFORMANCE_BOOTSTRAP` turns the bootstrap of the client
on, and `CONFIG_SIRENA_LWM2M_CONFORMANCE_BOOTSTRAP_URI` names the bootstrap
server the client asks, `coap://192.168.0.1:5783` by default. The harness
checks that the URI the client was built with carries the port of the CoAP
service of the bootstrap server, so the two cannot drift apart either.

The version the client announces is the module symbol
`CONFIG_SIRENA_LWM2M_LWM2M_VERSION`, which the file of the tier overrides:
`prj-leshan.conf` sets it to `1.1` and `prj-sirena.conf` sets it to `1.2`.
The expected version is a property of the tier, not of the build: the
harness holds it in the table of the tiers and checks two things against it.
It checks the version the client announced, read from the resolved
configuration of the build, so a file of the tier that names another version
fails the run instead of weakening the tier. It checks the version the server
reports, so a server that shows another version fails the run as well.

## The bootstrap proof (Sirena tier)

The Sirena tier proves the bootstrap against the bootstrap server of the
platform. The server of the tier is the npm package `@sirena-lwm2m/server`,
which carries both the management server and the bootstrap server: the
`sirena` command serves the management interface on its CoAP port, the
`sirena-bootstrap` command serves the bootstrap interface on the CoAP port of
the bootstrap server (5783 by default) and its management REST API on another
port (8090 by default).

The harness gives the bootstrap server a profile for the endpoint of the test
before it starts the client, with `PUT /api/profiles/<endpoint>` of the
bootstrap REST API. The profile carries the security instance and the server
instance the bootstrap server writes:

```json
{
  "deleteTargets": ["/0", "/1"],
  "securityInstances": [{"0": "<the server uri>", "1": false, "2": 3}],
  "serverInstances": [{"0": 1, "1": 301, "7": "T"}]
}
```

The lifetime of the profile is one second more than the lifetime the client
was built with, so the lifetime of the registration proves that the device
registered with the account the bootstrap wrote and not with the account the
client was provisioned with.

The client under test carries a bootstrap account, asks the module to run the
bootstrap and registers with the account it received. The harness asserts the
behaviour from the point of view of the servers:

- the bootstrap server carries the profile of the endpoint, and the harness
  compares the profile it reads back with the profile it wrote;
- the bootstrap server sent the delete, the write, the discover and the finish
  to the client, which the harness reads from the frames of the TAP device;
- the management server shows the endpoint registered with the lifetime and
  the binding of the profile.

The client asserts the same flow from its own side: the bootstrap succeeded,
the account was selected, the account carries the uri of the server, the
bootstrap account survived the delete of the security object, the registration
that followed used the received account, and the process ends with the exit
code zero.

The Leshan tier does not prove the bootstrap: the Leshan server of the tier
serves the management interface only, and the tier keeps proving what it
proves today.

## Firmware update flow (Sirena tier only)

The scenario runs over the CoAP/TCP transport of the Sirena tier, so it also
proves the single-frame CoAP/TCP write without RFC 7959 blocks. The
large-payload path itself is proven by `npm run test:coap-tcp-large` and
`npm run test:coap-tls-large`.

The tier does not prove the block-wise path over TCP: the Sirena server
writes the package in one frame and never uses the RFC 7959 blocks, so the
transfer that the tier exercises is the single-frame one. The block-wise path
is proven by the transport suites of the bindings, `npm run test:coap-tcp` and
`npm run test:coap-tls`, which carry the block-wise tests of the upload and
of the answer.

The Sirena tier also proves the firmware update flow against the Sirena server:

1. **Idle before write.** The server reads the Firmware Update object (5) state
   resource `/5/0/3` before the write and gets the idle state `0`.
2. **Package write.** The server writes a small package to the package resource
   `/5/0/0`.
3. **Downloading state.** The server observes `/5/0/3` and receives the
   notification with the downloading state `1` while the transfer runs.
4. **Downloaded state and result.** The server reads the state and the update
   result resources back and gets the downloaded state `2` and the result `0`.
   Every notification and every read carries its LwM2M type, so an undecodable
   value fails the run instead of being ignored.
5. **Install.** The server executes the Update resource `/5/0/2`; the client
   installs the package and reports the outcome.
6. **Updating state.** The server receives the notification with the updating
   state `3`, which proves that the client took the installation. The client
   sends the state of the installation and the idle state of the outcome back
   to back, and the server keeps the notifications of an observation, so the
   scenario relies on the history of the observation.
7. **Result of the installation.** The server reads the update result and the
   state back and gets the result of the installation and the idle state `0`.
8. **Package larger than one frame of the default build.** The server writes a
   second package of `CONFIG_SIRENA_LWM2M_CONFORMANCE_FIRMWARE_PACKAGE_SIZE`
   bytes (1024 bytes by default), which is larger than the frame the default
   announced maximum accepts, and the client downloads it over the same
   connection. The client checks that it received exactly that number of bytes
   and that the package arrived in more than one chunk, so the run fails when
   the client reports fewer bytes than the server wrote. The server reads the
   downloaded state and the result back, checks that the client is still
   registered and installs the package.

The client receives the package into a bounded buffer, validates it and
supplies the package name and version it stored. It publishes the state it
holds as a notification of the state resource, from the thread that handles the
request, so that the server sees the transition while it runs.

The client never reboots on its own: the reboot stays the decision of the
server through the Device 4 Reboot resource. The Sirena tier
advertises the Firmware Update object (5), so its registration carries the
objects `1`, `3` and `5`; the Leshan tier is untouched and still carries only
`1` and `3`.

Every wait of the scenario carries a deadline of 30 seconds; a wait that does
not reach its expected value within its deadline raises `HarnessError` and
fails the run instead of hanging it. The requests to the server carry the
timeout of the API call.
