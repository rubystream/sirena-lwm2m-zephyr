# Capabilities and Features

Reference document listing the features and capabilities of the Sirena LwM2M
Zephyr client as implemented by this repository. Intended for sharing with end
users and for use as an end-user-facing capability baseline.

## Core client

- Native Zephyr LwM2M 1.2 client, distributed as a Zephyr module, with no
  JVM, server, gateway or gateway indirection.
- Static allocation policy: static pools and no heap in steady state.
- Mandatory LwM2M objects by default: Security (0), Server (1), Device (3).
- Everything beyond the mandatory core is opt-in.
- Buffer caps, optional-object defaults, OTA policy and board fallbacks are
  Kconfig-controlled.

## Transport bindings

- CoAP/UDP binding (default).
- CoAP/DTLS binding (default): DTLS 1.2 with PSK, RPK and X.509.
- MQTT binding (opt-in): LwM2M 1.2 MQTT transport with TLS, PSK or
  certificate credentials, topics, CBOR payloads, registration, updates and
  deregistration.
- CoAP/TCP binding (RFC 8323, opt-in).
- CoAP/TLS binding (opt-in).
- NoSec development gate backed by `CONFIG_SIRENA_LWM2M_TRANSPORT_NOSEC`.
- Security modes: NoSec, PSK, RPK and X.509.
  Certificate-with-EST mode is not implemented.
- Single engine thread owns socket polling, dispatch, registration, updates and
  deregistration.
- Server-initiated requests are answered on the same client socket.
- Server URI and security mode are read from the Security object.
- Transport selection follows the server URI scheme:
  `coap://`, `coaps://`, `coap+tcp://`, `coaps+tcp://`, `mqtt://`,
  `mqtts://`.

## Large payload and block-wise transfer

- Firmware Update object (5), opt-in, push only. The server writes the
  package; the application owns storage, validation, installation and restart.
- CoAP/TCP and CoAP/TLS carry packages that exceed one protocol frame by
  streaming the payload out of the socket in chunks. The image never reaches
  the client whole.
- Announced maximum message size is a policy value. Frames above it are
  refused with `4.13 Request Entity Too Large` and drained off the socket.
- Packages whose announced size crosses
  `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX` are refused before the first
  chunk reaches the application.
- RFC 7959 block-wise transfer is supported in both directions over CoAP/TCP
  and CoAP/TLS:
  - Block1 uploads answer accepted blocks with `2.31 Continue`; the last
    block is answered with `2.04 Changed`.
  - Block2 reads serve the requested block with its Block2 option and bytes.
- Refusals exist for non-continuing blocks, oversized blocks, malformed block
  options, out-of-range answer blocks and size-limit breaches.
- Transfer failure is reported once through the Firmware Update fail callback.
  State returns to idle and the abandoned package cannot be installed later.
- One transfer state per client; transfers are not concurrent across bindings.
- CoAP/UDP and CoAP/DTLS keep RFC 7959 reception in the CoAP endpoint, with
  `2.31 Continue`.

## Registration and lifecycle

- CoAP registration, update and deregistration.
- Configurable response timeout.
- Periodic registration upkeep and pmin/pmax notification handling.
- MQTT registration, update and deregistration and topic lifecycle.
- Endpoint name configuration and security provisioning.

## Device management protocol

- Read, Write, Execute, Write-Attributes and Discover.
- Read-Composite and Write-Composite.
- Observe and cancel observation, with confirmable notifications.
- Send operation over CoAP and MQTT.
- Composite requests use SenML JSON or SenML CBOR record sets.
- Content format negotiation across plain text, TLV, JSON, CBOR,
  SenML JSON, SenML CBOR, SenML ETCH JSON, SenML ETCH CBOR and opaque formats.
- Preferred content format defaults to TLV.
- Observation capacity is enforced; registration beyond
  `CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS` is refused with 5.03.

## Client-initiated bootstrap

- Bootstrap interface using POST `/bs?ep=<endpoint>&pct=<format>`.
- Handles Delete, Write, Discover and Finish steps.
- Device object and bootstrap account are protected.
- Read-only bypass applies only to bootstrap writes.
- Skipped resources are counted and reported.
- Structured content format decoding for bootstrap writes, including typed
  SenML keys.
- SenML CBOR accepts both RFC 8428 numeric labels and text keys.
- Configurable retry count, retry interval, step timeout and poll interval.
- Not implemented: server-initiated bootstrap, factory bootstrap and
  smartcard bootstrap modes.
- Not implemented: Observe-Composite.

## Objects, resources and application API

- Typed setters and getters for string, integer, boolean, opaque, opaque
  reference and object link values.
- Thread-safe setter, `sirena_lwm2m_set_value()`, for writes in engine context.
- Application and server write paths with distinct access-mode enforcement.
- Resource lookup by object, instance and resource id.
- Custom resource callbacks.
- Additional resource sets for Security, Server and Device via Kconfig.
- Security resources are shared across PSK, RPK and certificate modes.
- OSCORE security mode resource (17) and MQTT server resource (26) are
  registered as read-only Object Link resources when optional Security is
  enabled.
- Device current time is stored as an integer count of seconds since the
  Unix epoch.
- Not implemented: multi-instance resources and ExtDevInfo.

## Firmware Update object

- Enabled through Kconfig on CoAP, DTLS, CoAP/TCP or CoAP/TLS bindings.
- Exposes resources 0, 1, 2, 3, 5, 6, 7 and 9.
- Receives the package through a server write to `/5/0/0`.
- Defines the application contract for storage, validation, installation and
  restart.
- Carries bounds for announced size, chunk size, memory use and refusals.
- MQTT does not advertise the Firmware Update object.

## Threading and socket model

- Engine thread owns the transport socket and polls it at a configurable
  interval.
- Protocol operations run in engine context.
- Notification queueing with reentrancy handling inside the engine thread.
- Socket ownership ensures server-initiated LwM2M requests are handled.
- Static storage for observations.

## Configuration and tunables

- Capacities for objects, instances, resources, observations, payload values,
  accepted formats and composite targets.
- Engine queue size, stack size, priority and poll interval.
- Registration payload and URI, path and value length limits.
- Binding-specific message sizes, block sizes, paths and timeouts.
- MQTT topic, client identifier, prefix, buffer and timeout limits.
- Bootstrap retry and timeout settings.
- Security instance and server instance counts.

## Boards and porting

- Native simulator smoke target, sample and test suites.
- Documented board support: ESP32, Raspberry Pi Pico 2 W and
  Raspberry Pi Zero 2 W.
- Sample client demonstrates provisioning, registration, telemetry, command
  handling and deregistration with a bounded lifetime.
- Sample configuration supports direct and bootstrap flows.

## Testing and conformance

- Zephyr unit suites cover registry, codec, objects, firmware update,
  endpoint, protocol, protocol bounds, DTLS, CoAP, CoAP/TCP, CoAP/TLS, MQTT,
  sample and objects variants.
- Bootstrap variants cover retry, rotation, timeout and sample bootstrap.
- Conformance harness has two tiers:
  - Leshan 2.0.0-M18 verifies behavior up to LwM2M 1.1.
  - sirena-lwm2m2-server verifies LwM2M 1.2, including bootstrap and
    firmware update.
- Conformance suits verify registration, telemetry and commands from the
  server point of view.

## Explicit exclusions

- No server, gateway or RTOS teaching component.
- Observe-Composite is not implemented.
- Server-initiated creation and deletion of object instances is not
  implemented.
- Block-wise large payload handling lives in transport layers, not the
  protocol core.
- A single write in structured content formats is refused; composite endpoints
  parse SenML JSON and SenML CBOR only.
- Factory bootstrap and smartcard bootstrap modes are not implemented.
- Certificate-with-EST security mode is not implemented.
- MQTT, CoAP/TCP and CoAP/TLS bindings are opt-in and off by default.
- The Sirena server must follow package delivery rules for large and
  block-wise transfers.