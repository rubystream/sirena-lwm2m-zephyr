# Native Simulator Sample

The sample is a minimal Sirena LwM2M client application. It provisions the
client, registers with a server, publishes telemetry through an observation,
handles a command from the server and deregisters. It is the behavior level
smoke of the public end-to-end flow: an application developer reads it to see
which call belongs where.

| Part | Path |
| --- | --- |
| Application | `src/samples/lwm2m_client/src/main.c` |
| Flow of the application | `src/samples/lwm2m_client/src/sample_flow.c` |
| Interface of the flow | `src/samples/lwm2m_client/src/sample_flow.h` |
| Build files of the application | `src/samples/lwm2m_client/CMakeLists.txt`, `src/samples/lwm2m_client/prj.conf`, `src/samples/lwm2m_client/prj-dtls.conf` |
| Configuration symbols of the sample | `src/samples/lwm2m_client/Kconfig.sample` |
| End-to-end proof | `src/tests/sample/` |

## What the sample demonstrates

The flow of the sample is the sequence an application follows:

1. **Provision.** `sirena_lwm2m_provision()` fills the Security (0) instance
   with the server URI, the security mode, the credentials, the short server id
   and the lifetime, and the Server (1) instance with the same short server id
   and the lifetime.
2. **Identity.** `sirena_lwm2m_set_string()` of `sirena/lwm2m/objects.h` fills the
   Device (3) instance: the manufacturer, the model number, the serial number
   and the firmware version. The typed setter writes the resource directly,
   so the sample calls it while it prepares the client, before it starts the
   transport and the engine thread runs.
3. **Endpoint name.** `sirena_lwm2m_transport_set_endpoint_name()` sets the LwM2M
   Endpoint Client Name, which no OMA object carries.
4. **Command handler.** `sirena_lwm2m_set_execute_handler()` registers the
   handler the protocol core calls when the server executes a resource. The
   handler of the sample runs for every execute resource the client offers,
   among them Device 4 Reboot and Server 8 Registration Update Trigger. It
   records the command it receives and acts on the reboot command: it resets
   the telemetry the sample publishes, so that the next report carries the
   initial value again. Every other command is only recorded.
5. **Transport.** `sirena_lwm2m_transport_start()` starts the binding that the
   server URI and the security mode select.
6. **Registration.** `sirena_lwm2m_transport_register()` registers the client.
   The registration carries the mandatory objects and the Firmware Update
   object (5), which the sample enables.
7. **Telemetry.** The sample writes a value with `sirena_lwm2m_set_value()` and
   publishes it with `sirena_lwm2m_notify_resource()`. The setter applies the
   write in the engine thread, so the value the client sends to the observers
   is the value the application published. The value reaches every observer of
   that resource path.
8. **Deregistration.** `sirena_lwm2m_transport_deregister()` deregisters the
   client on the way out.

The telemetry of the sample is the Device 9 Battery Level, which it lowers by
five on every report. The Device 9 resource belongs to the optional resources
of the Device object, so the sample enables
`CONFIG_SIRENA_LWM2M_OBJECT_DEVICE_OPTIONAL`. The v1 object registry accepts
the mandatory objects 0, 1 and 3 and the Firmware Update object (5), so an
application cannot register an object of its own yet. A real application replaces the simulated battery
level with the value of its own sensor, on a resource it owns.

The sample also enables the Firmware Update object (5) and implements its
application contract: it receives the package through the `chunk` callback,
keeps the bytes in a bounded buffer, validates them when the server executes
the Update resource, supplies the package name and version with
`sirena_lwm2m_firmware_update_set_package_info()`, and reports the outcome
with `sirena_lwm2m_firmware_update_report_result()`. The sample never reboots;
it only prints what it would do.

The flow lives in `sample_flow.c` and not in `main.c`, so that the test suite
runs the very same code the application runs. `main.c` only reads the
configuration and calls the flow.

## The interface of the flow

`sample_flow.h` is the interface of the flow. It carries the object, instance
and resource ids the sample uses, the constants of the simulated battery and
the three entry points:

```c
void sirena_lwm2m_sample_config_from_kconfig(struct sirena_lwm2m_sample_config *config);
int sirena_lwm2m_sample_run(const struct sirena_lwm2m_sample_config *config);
int sirena_lwm2m_sample_state_read(struct sirena_lwm2m_sample_state *state);
```

`sirena_lwm2m_sample_config_from_kconfig()` fills the configuration from the
Kconfig symbols of the sample: the server URI, the endpoint name, the
security mode, the credentials, the short server id, the lifetime, the binding
mode, the identity of the device and the lifetime of the run. It takes the
address of the configuration and fills it, and it does nothing when the
address is `NULL`.

`sirena_lwm2m_sample_run()` runs the whole flow with the configuration it is
given: it provisions the client, starts the transport, registers, publishes
the telemetry for the lifetime of the run, handles the commands of the server
and deregisters. It returns `0` when the sample ran its lifetime and stopped,
and a negative `errno` value when it could not start, for example because the
provisioning failed. A registration the server refuses is recorded in the
state and does not stop the run.

`sirena_lwm2m_sample_state_read()` copies the state of the sample into the
structure it is given and returns `0`. It returns `-EINVAL` for a `NULL`
address. The state reports what the flow did:

| Field | Meaning |
| --- | --- |
| `registered` | The registration of the client succeeded. |
| `command_handled` | The execute handler of the sample ran for a command of the server. |
| `command_object_id`, `command_instance_id`, `command_resource_id` | The path of the command the handler received. |
| `telemetry_reports` | The number of telemetry reports the sample published. |
| `notifications_sent` | The number of observers the reports reached. |
| `last_telemetry_value` | The value of the last report. |
| `last_error` | The error of the last failed step, `0` when every step succeeded. |

## Build and run

All commands run in Docker through the npm scripts:

```sh
npm run build:sample
npm run run:sample
```

`npm run build:sample` builds the sample for `native_sim` into `build/sample`.
`npm run run:sample` builds it and runs it. The process ends on its own, so the
command returns instead of hanging.

The sample registers with the server of its configuration. Without a server on
that address the registration fails, the sample reports the error in its log
and stops anyway. To see the whole flow, run an LwM2M server on the address of
the configuration, for example a Leshan server on `127.0.0.1:5683`, and run the
sample again.

## The bootstrap flow

The sample can show the whole bootstrap path instead of a plain registration.
The build option `CONFIG_SIRENA_LWM2M_SAMPLE_BOOTSTRAP` turns it on, and it
needs `CONFIG_SIRENA_LWM2M_BOOTSTRAP` of the module.

With the option on, the sample carries a **bootstrap account** instead of a
management account: it provisions the account with
`sirena_lwm2m_provision_instance()` and the bootstrap flag set, so the module
knows which account reaches the bootstrap server. The sample then calls
`sirena_lwm2m_bootstrap()` of `sirena/lwm2m/bootstrap.h`, which:

1. sends the bootstrap request to the bootstrap server named by the bootstrap
   account, with the endpoint name and the preferred content format in the
   query;
2. answers the steps of the server: the delete of the accounts, the write of
   the management account, the discover and the finish;
3. selects the management account, the security instance whose bootstrap flag
   is false and that has a matching server instance;
4. registers with that account.

The sample prints the outcome of the bootstrap: the security instance and the
server instance of the account it received and the number of resources the
write skipped. Those two instance numbers are what an application persists and
restores later with `sirena_lwm2m_provision_instance()`. A bootstrap that does
not succeed is reported with its reason, and the sample stops with a non-zero
exit code; the module never falls back to a local account on its own, that
choice stays with the application.

```sh
npm run build:sample-bootstrap
npm run run:sample-bootstrap
npm run test:sample-bootstrap
```

`npm run build:sample-bootstrap` and `npm run run:sample-bootstrap` build and
run the sample itself with the bootstrap flow; the sample needs a bootstrap
server on the address of its configuration. `npm run test:sample-bootstrap`
runs the same flow against the local in-process server of the sample suite.

runs the same flow against the local in-process server of the sample suite and
asserts that the bootstrap happened, that the registration that followed used
the account the bootstrap produced and that the sample ended with the exit
code zero.

## Configuration

The sample reads its configuration from Kconfig, so a build can be pointed at
another server without a change of the sources. The symbols live in the
`Sirena LwM2M sample` menu of `src/samples/lwm2m_client/Kconfig.sample`.

| Kconfig symbol | Purpose | Default |
| --- | --- | --- |
| `CONFIG_SIRENA_LWM2M_SAMPLE_SERVER_URI` | The URI of the LwM2M server. The scheme selects the binding: `coap`, `coaps`, `mqtt` or `mqtts`. | `coap://127.0.0.1:5683` |
| `CONFIG_SIRENA_LWM2M_SAMPLE_ENDPOINT_NAME` | The LwM2M Endpoint Client Name of the sample. | `sirena-sample` |
| `CONFIG_SIRENA_LWM2M_SAMPLE_SECURITY_MODE` | The security mode of the Security object: 0 pre-shared key, 2 certificate, 3 noSec. | 3 |
| `CONFIG_SIRENA_LWM2M_SAMPLE_IDENTITY` | The identity of the pre-shared key. | empty |
| `CONFIG_SIRENA_LWM2M_SAMPLE_SECRET_KEY` | The pre-shared key. | empty |
| `CONFIG_SIRENA_LWM2M_SAMPLE_SHORT_SERVER_ID` | The short server id of the Security and the Server instance. | 1 |
| `CONFIG_SIRENA_LWM2M_SAMPLE_LIFETIME` | The registration lifetime in seconds. | 300 |
| `CONFIG_SIRENA_LWM2M_SAMPLE_BINDING` | The binding mode of the registration. The sample writes it to the Binding resource of the Server object, and the client sends it as the `b` parameter of the registration. | `U` |
| `CONFIG_SIRENA_LWM2M_SAMPLE_MANUFACTURER` | The manufacturer of the Device object. | `Sirena` |
| `CONFIG_SIRENA_LWM2M_SAMPLE_MODEL_NUMBER` | The model number of the Device object. | `sirena-sample` |
| `CONFIG_SIRENA_LWM2M_SAMPLE_SERIAL_NUMBER` | The serial number of the Device object. | `sirena-sample-0001` |
| `CONFIG_SIRENA_LWM2M_SAMPLE_FIRMWARE_VERSION` | The firmware version of the Device object. | `1.0.0` |
| `CONFIG_SIRENA_LWM2M_SAMPLE_RUN_SECONDS` | The lifetime of the sample run in seconds. | 10 |
| `CONFIG_SIRENA_LWM2M_SAMPLE_FIRMWARE_PACKAGE_SIZE` | The size of the bounded buffer the sample uses to keep the firmware package it receives. | 64 |
| `CONFIG_SIRENA_LWM2M_SAMPLE_TELEMETRY_INTERVAL_MS` | The interval between the telemetry reports in milliseconds. | 1000 |

A build that points the sample at another server overrides the symbols in its
`prj.conf` or on the command line of `west build`:

```sh
docker compose run --rm -T -w /opt/zephyr-workspace zephyr west build -b native_sim \
    /workspace/src/samples/lwm2m_client -d /workspace/build/sample \
    --extra-conf /workspace/src/samples/lwm2m_client/prj-dtls.conf \
    -DCONFIG_SIRENA_LWM2M_SAMPLE_SERVER_URI='"coaps://example.lw2m.com:5684"' \
    -DCONFIG_SIRENA_LWM2M_SAMPLE_SECURITY_MODE=0 \
    -DCONFIG_SIRENA_LWM2M_SAMPLE_IDENTITY='"sirena-sample"' \
    -DCONFIG_SIRENA_LWM2M_SAMPLE_SECRET_KEY='"0123456789abcdef"'
```

The `coaps` scheme selects the DTLS binding, so the build needs the DTLS
binding and its mbed TLS prerequisites, which the `prj-dtls.conf` of the
sample enables: the DTLS protocol support of mbed TLS and its server role
that carries it. The `prj.conf` of the sample is applied by `west` on its own,
so it must not be passed again.

The noSec mode of the default configuration needs the development gate
`CONFIG_SIRENA_LWM2M_TRANSPORT_NOSEC`, which the `prj.conf` of the sample
opens. The pre-shared key mode needs the DTLS or the MQTT binding and the
credentials of the server.

## The bounded lifetime and the exit status

The sample runs for `CONFIG_SIRENA_LWM2M_SAMPLE_RUN_SECONDS` seconds, then it
deregisters and stops. It never idles forever: the native simulator keeps the
process alive after `main()` returns, so only the native simulator ends the
process itself. On every other board the sample returns from `main()` and the
platform decides what happens next.

The exit status reports whether the sample could run: it is 0 when the sample
ran its bounded lifetime and stopped, and 1 when it could not start at all, for
example because the provisioning failed. The outcome of every step is in the
log and in the summary line the sample prints on the way out:

```text
sirena lwm2m sample: finished registered=1 reports=10 notifications=10 command=1
```

A registration that the server refuses is reported in the log and leaves
`registered=0` in the summary. The end-to-end proof below is what shows that
the flow itself works.

## The end-to-end proof

```sh
npm run test:sample
```

The suite of `src/tests/sample/` runs the flow of the sample against a local
in-process server, the same kind of peer the other suites use: a Zephyr CoAP
service that receives the registration and a Zephyr CoAP client that sends the
server initiated requests and receives the responses and the notifications. No
external server is needed.

The suite calls `sirena_lwm2m_sample_run()` with the configuration of the
in-process server, so it exercises the code the application runs and not a
copy of it.

| Assertion | What it proves |
| --- | --- |
| The peer receives the registration and its payload carries `</1/0>`, `</3/0>` and `</5/0>` and no `</0/0>` | The client registers and the registration holds the mandatory objects and the Firmware Update object. |
| The registration carries `ep=sirena-sample-test`, `lwm2m=1.2`, `lt=300` and `b=U` | The endpoint name, the version, the lifetime and the binding of the registration reach the server. |
| The peer observes `/3/0/9` and receives the notification of the sample | The telemetry of the sample reaches the observer of the server. |
| The notification is a confirmable message and carries a value the sample publishes | The notification follows the observation of RFC 7641 and carries the current value. |
| The peer executes `/3/0/4` and receives the changed answer | The command of the server reaches the client and the peer receives the answer. |
| The state of the sample reports the command | The execute handler of the sample ran for the command of the server. |
| The peer receives the initial value again after the command | The handler acts on the command and changes the value the sample publishes. |
| The peer reads the four identity resources and receives the manufacturer, the model number, the serial number and the firmware version of the sample | The identity the sample sets with the typed setters reaches the server. |
| The peer writes `/1/0/1` and reads the new value back | A remote write reaches the client and the value is stored. |
| The peer writes `/5/0/0` with a package, reads `/5/0/3` and receives the downloaded state, executes `/5/0/2`, and reads `/5/0/3` and `/5/0/5` back | The sample receives the firmware package, validates it and reports a successful outcome to the server. |
| The peer receives the deregistration and the sample thread ends on its own | The sample shuts down cleanly and within its bounded lifetime. |

## The other suites

The sample does not replace the suites of the modules. They stay the proof of
the behavior of the modules themselves:

```sh
npm run test:registry
npm run test:codec
npm run test:objects
npm run test:objects-optional
npm run test:coap
npm run test:coap-override
npm run test:dtls
npm run test:dtls-nosec
npm run test:protocol
npm run test:mqtt
npm run test:sample
```
