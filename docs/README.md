# docs

Developer-facing documentation for the Sirena LwM2M Zephyr module lives here.

Narrative, setup, build, and contribution guides belong under `docs/`. The
root `README.md` remains the project entry point and keeps the high-level
intent; detailed documentation lives here to avoid bloating the root.

- `capabilities.md` - complete feature and capability review of the client,
  suitable for sharing with end users.
- `development.md` - containerized development environment, daily commands, and
  troubleshooting.
- `objects.md` - built-in Security, Server and Device objects, the typed
  application API, provisioning, the account store, the bootstrap contract and
  the Kconfig symbols.
- `transport.md` - the transport interface, the engine thread and the
  CoAP/UDP, CoAP/DTLS and MQTT bindings, with the registration lifecycle,
  the topics, the credentials, the bootstrap session and the error codes.
- `protocol.md` - the server initiated read, write and execute operations, the
  content format negotiation, the observations, the notifications and the
  bootstrap sequence.
- `sample.md` - the native simulator sample, its configuration, its bounded
  lifetime, the bootstrap flow of the sample and the end-to-end proof of its
  flow.
- `conformance.md` - the two-tier conformance harness: Leshan `2.0.0-M18` verifies the
  client up to LwM2M `1.1` and `sirena-lwm2m2-server` verifies LwM2M `1.2`,
  with the end-to-end proof of registration, telemetry and commands and, in the
  Sirena tier, the proof of the bootstrap against the bootstrap server of the
  platform.

Generated documentation output and build artifacts are ignored and never
committed.
