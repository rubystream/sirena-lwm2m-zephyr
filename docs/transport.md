# Transport Bindings

The transport layer connects the LwM2M client core to a server. It is split in
thirteen parts:

| Part | Header | Implementation |
| --- | --- | --- |
| Transport interface | `src/include/sirena/lwm2m/transport.h` | `src/lib/sirena_lwm2m_transport.c` |
| Engine thread | `src/include/sirena/lwm2m/engine.h` | `src/lib/sirena_lwm2m_engine.c` |
| CoAP/UDP binding | `src/include/sirena/lwm2m/coap.h` | `src/lib/sirena_lwm2m_coap.c` |
| CoAP/DTLS binding | `src/include/sirena/lwm2m/dtls.h` | `src/lib/sirena_lwm2m_dtls.c` |
| CoAP/TCP binding | `src/include/sirena/lwm2m/coap_tcp.h` | `src/lib/sirena_lwm2m_coap_tcp.c` |
| CoAP/TLS binding | `src/include/sirena/lwm2m/coap_tls.h` | `src/lib/sirena_lwm2m_coap_tls.c` |
| RFC 8323 frame codec | `src/lib/sirena_lwm2m_rfc8323.h` | `src/lib/sirena_lwm2m_rfc8323.c` |
| MQTT binding | `src/include/sirena/lwm2m/mqtt.h` | `src/lib/sirena_lwm2m_mqtt.c` |
| Shared exchange | `src/lib/sirena_lwm2m_exchange.h` | `src/lib/sirena_lwm2m_exchange.c` |
| CoAP endpoint | `src/lib/sirena_lwm2m_coap_endpoint.h` | `src/lib/sirena_lwm2m_coap_endpoint.c` |
| Shared request path | `src/lib/sirena_lwm2m_endpoint.h` | `src/lib/sirena_lwm2m_endpoint.c` |
| Shared link format | `src/lib/sirena_lwm2m_link_format.h` | `src/lib/sirena_lwm2m_link_format.c` |
| MQTT payload | `src/lib/sirena_lwm2m_mqtt_payload.h` | `src/lib/sirena_lwm2m_mqtt_payload.c` |

The transport interface is what the reusable core talks to. It carries the
registration lifecycle only and never exposes a CoAP type to the core, so the
binding can be replaced without touching the core.

The transport layer also selects the binding. The application configures the
LwM2M server URI once, in the Security object, and the transport layer picks
the plaintext or the secure binding from its scheme.

The shared exchange holds the parts of the registration that both bindings use:
the registration payload, the request paths, the server address and the request
itself with the mapping of its response. A change to the response mapping or to
the path handling is therefore made once.

The two CoAP/UDP and CoAP/DTLS bindings share one CoAP endpoint, which owns the
socket of the transport. The CoAP/TCP binding has its own framing and its own
socket, because RFC 8323 frames a byte stream and not a datagram; the CoAP/TLS
binding reuses that framing. All four framings
feed one shared request path, which answers the requests of the server
with the same status codes. Zephyr's CoAP client cannot be used for that: it is
response only. It
dispatches an incoming datagram by the token of a request the client itself
sent and answers a request with no matching token with a reset, so a server
initiated request never reaches the application. It also owns the thread that
polls the socket. The endpoint therefore owns the receive path of the socket
itself, sends the requests of the registration lifecycle and dispatches the
requests the server sends into the protocol core. The server reaches the device
management interface on the same socket the client registered on, as OMA LwM2M
1.2 requires. The protocol core is documented in
[Protocol Core](protocol.md).

## Transport interface

```c
struct sirena_lwm2m_transport_ops {
    int (*register_client)(void);
    int (*update)(void);
    int (*deregister)(void);
    int (*poll)(int timeout_ms);
    int (*notify)(uint16_t object_id, uint16_t instance_id, uint16_t resource_id);
};

int sirena_lwm2m_transport_bind(const struct sirena_lwm2m_transport_ops *ops);
int sirena_lwm2m_transport_register(void);
int sirena_lwm2m_transport_update(void);
int sirena_lwm2m_transport_deregister(void);

int sirena_lwm2m_transport_set_endpoint_name(const char *name);
const char *sirena_lwm2m_transport_endpoint_name(void);
int sirena_lwm2m_transport_start(void);
```

The `poll` entry point lets the engine thread watch the socket of the binding.
The engine calls it while it waits for work, so a request the server sends is
dispatched even when no lifecycle call is running. The `notify` entry point
publishes a resource value to the observations of the binding and returns the
number of the observations it notified.

`sirena_lwm2m_transport_bind()` attaches a binding to the transport interface
and starts the engine thread. The attachment happens in engine context, so
the binding of a running transport is never replaced behind the back of the
engine thread. It refuses with `-EBUSY` to replace the binding of a running
transport with another one. The three lifecycle calls queue the request on the
engine thread and wait for its completion, so they return the result of the
transport work to the caller.

A lifecycle call without a binding, or a call made while the engine thread
is not running, returns `-ENOTSUP`. A build without a transport binding has no
binding to attach, so its lifecycle calls fail the same way.

`sirena_lwm2m_transport_set_endpoint_name()` sets the LwM2M Endpoint Client
Name. The name is not carried by any OMA object, so the application must
supply it. A `NULL` name is rejected with `-EINVAL`, an empty name clears the
endpoint name, and a name longer than `CONFIG_SIRENA_LWM2M_ENDPOINT_NAME_MAX`
is rejected with `-EINVAL`. The name belongs to the transport layer, because
the binding that is selected later needs it.
`sirena_lwm2m_transport_endpoint_name()` returns it.

`sirena_lwm2m_transport_start()` selects the binding and starts it. It reads
the LwM2M server URI and the security mode from the Security object in engine
context and starts the binding that matches them. It is the entry point for an
application that lets the transport pick the binding; an application that
wants the plaintext binding explicitly can call `sirena_lwm2m_coap_start()`
instead. The call queues the work on the engine thread and waits for its
completion.

### Binding selection

| Server URI scheme | Security mode | Binding | Result |
| --- | --- | --- | --- |
| `coaps://` | 0, Pre-Shared Key | CoAP/DTLS | The DTLS binding starts. |
| `mqtts://` | 0, Pre-Shared Key | MQTT | The MQTT binding starts and protects the connection with TLS. |
| `coap://` | 3, NoSec | CoAP/UDP | The plaintext binding starts, but only when the noSec development gate is open. |
| `coap+tcp://` | 3, NoSec | CoAP/TCP | The RFC 8323 TCP binding, off by default. |
| `coaps+tcp://` | 2, Certificate | CoAP/TLS | The CoAP/TLS binding starts. |
| `mqtt://` | 3, NoSec | MQTT | The MQTT binding starts, but only when the noSec development gate is open. |
| `coap://` | 0, Pre-Shared Key | none | `-EINVAL`, a pre-shared key server needs the secure scheme. |
| `coaps://` | 3, NoSec | none | `-EINVAL`, a noSec server has no secure transport. |
| `mqtt://` | 0, Pre-Shared Key | none | `-EINVAL`, a pre-shared key server needs the secure scheme. |
| `mqtts://` | 3, NoSec | none | `-EINVAL`, a noSec server has no secure transport. |
| `coaps://` | 2, Certificate | CoAP/DTLS | The DTLS binding starts. |
| `mqtts://` | 2, Certificate | MQTT | The MQTT binding starts and protects the connection with TLS. |
| `coap://` | 2, Certificate | none | `-EINVAL`, a certificate server needs the secure scheme. |
| `mqtt://` | 2, Certificate | none | `-EINVAL`, a certificate server needs the secure scheme. |
| any | 4 | none | `-ENOTSUP`, the security mode is not implemented. |

The selection never falls back: a server that needs DTLS or TLS is never
contacted in the clear, and a noSec server is never contacted over DTLS
or TLS. The binding that
is selected enforces the security mode on its own, so a direct call of
`sirena_lwm2m_coap_start()` cannot reach a server in the clear either.
Starting the transport again with another server URI stops the binding that
runs and starts the other one.

## Engine thread

The engine owns the transport. It runs one dedicated thread with a bounded
static request queue:

```c
int sirena_lwm2m_engine_start(sirena_lwm2m_engine_handler_t handler);
int sirena_lwm2m_engine_submit(enum sirena_lwm2m_engine_operation operation, void *payload);
int sirena_lwm2m_engine_set_poll_fn(sirena_lwm2m_engine_poll_fn poll_fn);
k_tid_t sirena_lwm2m_engine_thread_id(void);
```

The operations of the engine are the transport operations:

| Operation | Work |
| --- | --- |
| `SIRENA_LWM2M_ENGINE_OPERATION_START` | Select the binding from the Security object and start it. |
| `SIRENA_LWM2M_ENGINE_OPERATION_START_COAP` | Start the plaintext binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_START_DTLS` | Start the secure binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_STOP_COAP` | Stop the plaintext binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_STOP_DTLS` | Stop the secure binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_START_COAP_TCP` | Start the RFC 8323 TCP binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_STOP_COAP_TCP` | Stop the RFC 8323 TCP binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_START_COAP_TLS` | Start the CoAP/TLS binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_STOP_COAP_TLS` | Stop the CoAP/TLS binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_START_MQTT` | Start the MQTT binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_STOP_MQTT` | Stop the MQTT binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_REGISTER` | Register with the server. |
| `SIRENA_LWM2M_ENGINE_OPERATION_UPDATE` | Update the registration. |
| `SIRENA_LWM2M_ENGINE_OPERATION_DEREGISTER` | Deregister from the server. |
| `SIRENA_LWM2M_ENGINE_OPERATION_BIND` | Attach a binding to the transport interface. |
| `SIRENA_LWM2M_ENGINE_OPERATION_NOTIFY` | Publish a resource value to the observations of the binding. |
| `SIRENA_LWM2M_ENGINE_OPERATION_SET_VALUE` | Apply a resource value that an application thread publishes. |

`sirena_lwm2m_engine_thread_id()` returns the thread identifier of the engine
thread, or `NULL` when the engine thread does not exist. The identifier is
published as soon as the thread exists, so a `NULL` identifier proves that
no engine thread shares the registry. It lets a caller prove that a piece of
work ran in engine context.

`sirena_lwm2m_engine_start()` registers the transport handler and starts the
engine thread. It returns `-EINVAL` for a `NULL` handler, `-EALREADY`
when the engine thread is already running and `-EAGAIN` when the thread of
the engine cannot be created. The transport interface calls it
from `sirena_lwm2m_transport_bind()`; an application does not call it.

- The queue holds `CONFIG_SIRENA_LWM2M_ENGINE_QUEUE_SIZE` requests. There is no
  heap use: the queue and its entries are static.
- `sirena_lwm2m_engine_submit()` reserves a free queue entry, fills it, queues
  it and waits on the entry semaphore for the engine to complete it. Requests
  are processed in the order they were queued.
- When every queue entry is in use the submit returns `-EAGAIN`.
- A full queue releases the entry and returns `-EAGAIN` as well, so the caller
  never waits for a completion that cannot come.
- A submit without an engine thread returns `-ENOTSUP`.
- The engine thread runs the transport work, so the binding is never called
  re-entrantly from an application thread.

The stack size and the priority of the engine thread are configurable with
`CONFIG_SIRENA_LWM2M_ENGINE_STACK_SIZE` and `CONFIG_SIRENA_LWM2M_ENGINE_PRIORITY`.

The engine thread watches the socket of the transport while it waits for work.
The poll function of the binding is called with the interval of
`CONFIG_SIRENA_LWM2M_ENGINE_POLL_INTERVAL_MS`, so a request the server sends is
dispatched even when no lifecycle call is running. The interval bounds the
latency of a server request and the resolution of the retransmission timers of a
pending request.

### Threading contract

The application calls the transport API; the engine thread performs the work.
The binding is never called re-entrantly from an application thread. The
start and the stop of a binding are engine operations, so the application
thread only queues them and waits for their completion.

The object registry and the built-in objects API are not thread-safe. The
binding reads the Security and Server objects from the engine thread, so the
application must finish provisioning and configuring the client before it
starts the transport. The DTLS binding reads the pre-shared key credentials
from the Security object and runs the DTLS handshake in the engine thread as
well. The MQTT binding reads the pre-shared key credentials from the Security
object and runs the TLS handshake in the engine thread as well, and the
client identifier and the topic prefix, which belong to the engine thread,
may only be set before the transport runs.

An application thread that publishes a value while the transport runs uses
`sirena_lwm2m_set_value()` of `sirena/lwm2m/objects.h`, which queues the write
on the engine thread and applies it in engine context.

### Callback context

The transport handler of the engine thread, the binding entry points and every
transport decision run in engine context.

The engine thread owns the socket of the transport. It polls the socket, it
sends the requests of the registration lifecycle and it dispatches the requests
the server sends. Every protocol operation therefore runs in engine context,
including the answer to a server request and the sending of a notification.

No application callback is invoked in this slice, apart from the execute
handler of the application, which the protocol core calls in engine context.
The transport API returns the result of the transport work to the caller.

## CoAP/UDP binding

The binding implements the LwM2M 1.2 registration interface over plain CoAP
over UDP.

```c
int sirena_lwm2m_coap_set_endpoint_name(const char *name);
int sirena_lwm2m_coap_start(void);
int sirena_lwm2m_coap_stop(void);
int sirena_lwm2m_coap_get_location_path(char *buffer, size_t *length);
```

- `sirena_lwm2m_coap_set_endpoint_name()` sets the LwM2M Endpoint Client Name
  in the transport layer, so both bindings use the same name. A `NULL` name is
  rejected with `-EINVAL`, an empty name clears the endpoint name, and a name
  longer than `CONFIG_SIRENA_LWM2M_ENDPOINT_NAME_MAX` is rejected with
  `-EINVAL`. Registering without an endpoint name fails with `-EINVAL` and no
  request is sent.
- `sirena_lwm2m_coap_start()` reads the server URI and the security mode from
  the Security object, creates the UDP socket, initializes the CoAP client and
  binds the binding to the transport interface, which starts the engine
  thread. The work runs in the engine thread, so the call returns the result
  of the work to the application. It is idempotent and returns `0` when the
  transport is already running. A server URI that does not use the `coap://`
  scheme is rejected with `-EINVAL`, and a `coaps://` URI with `-ENOTSUP`. A
  Security object that does not exist yet is reported with `-ENOENT`, so the
  application provisions the client before it starts the transport.
- `sirena_lwm2m_coap_stop()` closes the UDP socket and drops the registration
  location path. The socket belongs to the engine thread, so the call queues
  the stop on the engine thread and waits for its completion. The engine
  thread keeps running.
- `sirena_lwm2m_coap_get_location_path()` returns the location path the server
  assigned to the registration, for example `/rd/1`. It returns the character
  count without the terminating NUL, like the other string getters of the
  project.

### The security mode

The binding serves a server that uses the NoSec security mode and nothing
else. It reads the security mode from the Security object resource 2 when it
starts and before every request, so a server that needs a secure transport is
never contacted in the clear:

| Security mode | Result |
| --- | --- |
| 3, NoSec | The server is served, but only when the noSec development gate is open. |
| 0, Pre-Shared Key | `-EINVAL`, the server needs the secure scheme and the DTLS binding. |
| 4 | `-ENOTSUP`, the security mode is not implemented. |

The check belongs to the binding and not only to the selection of the
transport, so calling `sirena_lwm2m_coap_start()` directly is safe as well.

### Where the registration parameters come from

| Parameter | Source |
| --- | --- |
| Server address | Security object resource 0, the LwM2M Server URI, for example `coap://192.0.2.10:5683` |
| Lifetime | Server object instance 0, resource 1 |
| Binding mode | `U`, hard-coded for this binding |
| LwM2M version | `CONFIG_SIRENA_LWM2M_LWM2M_VERSION`, the version the client announces |
| Endpoint name | The application, through `sirena_lwm2m_transport_set_endpoint_name()` |
| Objects and instances | The object registry, at the time of the registration |

The server URI is read from the Security object for every request. Only the
`coap://` scheme is supported. A `coaps://` URI is rejected with `-ENOTSUP`
and no request is sent: the binding never falls back to plaintext. The host
must be a numeric IPv4 address; the port defaults to 5683 when the URI carries
no port. Host names and IPv6 addresses are not supported by this binding.

### Registration lifecycle

| Operation | Method | URI |
| --- | --- | --- |
| Register | POST | `/rd?ep={endpoint}&lt={lifetime}&lwm2m={version}&b=U` |
| Update | POST | `/{location}?lt={lifetime}&b=U` |
| Deregister | DELETE | `/{location}` |

The version of the Register URI is the value of
`CONFIG_SIRENA_LWM2M_LWM2M_VERSION`, `1.2` by default. A server that does
not support the announced version refuses the registration, so an
application that talks to a server that knows LwM2M 1.1 only configures
`1.1`.

The Register payload is `application/link-format` and lists the objects and
object instances the client holds, for example `</1/0>,</3/0>`. The list is
built from the object registry at the time of the registration, so it follows
what the application registered. The Security object (id 0) is never part of
the list, as required by LwM2M 1.2 Core 6.2.1. The Server (id 1) and the Device
(id 3) objects are part of it: the registration is refused with `-EINVAL`
when one of them has no instance in the registry, because the mandatory
objects have to be part of the payload.

The Update and the Deregister requests carry the Content-Format of the link
format, as the Register request does, also when they carry no payload.

The Update request carries the lifetime and the binding mode. It never carries
the endpoint name.

The server answers a successful registration with a `2.01 Created` response
that carries a Location-Path option. The binding stores the location path and
uses it for the Update and the Deregister requests. The LwM2M 1.0 style
Location option, CoAP option 7, is accepted as well when the Location-Path
option is absent. The location path is stored only for a successful response,
so a refused registration leaves no registration behind. A successful response
without a location path is rejected with `-EPROTO`, because the Update and
the Deregister requests could not be addressed.

The Deregister request clears the stored location path. A Deregister or an
Update without a prior registration fails with `-EINVAL`.

### Error codes

| Code | Meaning |
| --- | --- |
| `0` | The server accepted the request. |
| `-EINVAL` | The endpoint name is missing or invalid, the server URI is malformed, the server is provisioned with the Pre-Shared Key security mode and needs the secure scheme, no registration exists for Update or Deregister, the Server (1) or the Device (3) object instance is missing from the registry, or the request path does not fit the CoAP path buffer. |
| `-EALREADY` | The engine thread is already running. Only `sirena_lwm2m_engine_start()` returns it. |
| `-EAGAIN` | The engine request queue is full. |
| `-ENOTSUP` | The server URI uses the `coaps://` scheme, the host is not a numeric IPv4 address, no binding is bound to the transport interface, the engine thread is not running, or the security mode of the server is not implemented: Certificate with EST (4). |
| `-EPERM` | The noSec development gate is closed and the server is provisioned with the NoSec security mode. |
| `-ENOENT` | The Security object, the Server object or the resource that holds the server URI or the lifetime does not exist, or the server answered `4.04 Not Found`, which means that the registration is unknown to the server. |
| `-ENOMEM` | The registration payload or the request path does not fit the configured buffer. |
| `-EBADMSG` | The server answered `4.00 Bad Request`. |
| `-EACCES` | The server answered `4.03 Forbidden`. |
| `-EPROTO` | The server answered `4.12 Precondition Failed`, which means that it does not support the LwM2M version of the client, or the server accepted the registration without returning a location path. |
| `-EHOSTUNREACH` | The server answered `5.02 Bad Gateway`. |
| `-EIO` | The server answered any other status code. |
| `-ETIMEDOUT` | The server did not answer within `CONFIG_SIRENA_LWM2M_COAP_RESPONSE_TIMEOUT_MS`. |

The LwM2M specification labels the `4.03` response of the registration
interface "Bad Gateway", while CoAP defines `4.03` as Forbidden and `5.02` as
Bad Gateway. The binding maps both responses to distinct codes so that the
caller can tell them apart.

## CoAP/TCP binding

The binding implements the LwM2M registration interface over CoAP over a TCP
byte stream, as defined by RFC 8323. It reuses the frame codec, the message
handling and the RFC 8323 message tags from `rfc8323.c`. It is off by default.

```c
int sirena_lwm2m_coap_tcp_set_endpoint_name(const char *name);
int sirena_lwm2m_coap_tcp_start(void);
int sirena_lwm2m_coap_tcp_stop(void);
int sirena_lwm2m_coap_tcp_get_location_path(char *buffer, size_t *length);
```

- `sirena_lwm2m_coap_tcp_start()` reads the server URI and the security mode
  from the Security object, opens the TCP socket, performs the CSM handshake,
  and registers the device over the connection.
- When the connection is lost, the device drops its state, clears the
  observations held by the server and reconnects with a bounded backoff of one
  to thirty seconds. After a successful reconnect it registers again, so the
  platform sees the device without a reboot.
- The plain TCP binding serves only the NoSec security mode. Use the CoAP/TLS
  binding (`coaps+tcp://`) for a secure transport.
- The payload of a firmware package is never assembled in the client. The
  binding reads the frame header and its options, then streams the payload out
  of the socket in chunks of `CONFIG_SIRENA_LWM2M_COAP_TCP_BLOCK_SIZE` when the
  frame carries a firmware package. The client answers the write of the package once, with
  `2.04 Changed`, when the last chunk reached the application. A frame larger
  than `CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE` is refused with
  `4.13 Request Entity Too Large`, the frame is drained off the socket and the
  connection stays in sync. The binding holds the header, the options and the
  payload of a frame in its header-and-options buffer and in its chunk
  buffer, so a frame whose options do not fit the first buffer, or whose
  payload is larger than the protocol payload limit, is refused with
  `4.13 Request Entity Too Large` as well, unless it carries a firmware
  package. The binding always consumes the frame it received: the refusal
  answers the request, not the frame, so the connection stays in sync.
- The bounds of a package are checked before the first chunk reaches the
  application. A package whose announced size crosses
  `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX` is refused with
  `4.13 Request Entity Too Large` and the application receives nothing. A
  transfer that stalls or whose connection is cut off ends with a failure: the
  application is told once through the fail callback, the state of the
  Firmware Update object returns to idle and the abandoned package cannot be
  installed later.

### Error codes

| Code | Meaning |
| --- | --- |
| `-EINVAL` | Missing registration, refused security mode, or no endpoint name |
| `-ENOTSUP` | A security mode or URI scheme the binding does not speak |
| `-ENOENT` | No Security object provisioned |
| `-EPROTO` | Malformed or rejected RFC 8323 frame |

## CoAP/TLS binding

The binding speaks the same RFC 8323 framing as the plain CoAP/TCP binding
over a TLS 1.2 socket. It reuses the frame codec, the message handling and
the RFC 8323 message tags from `rfc8323.c`. It is off by default.

```c
int sirena_lwm2m_coap_tls_set_endpoint_name(const char *name);
int sirena_lwm2m_coap_tls_start(void);
int sirena_lwm2m_coap_tls_stop(void);
int sirena_lwm2m_coap_tls_get_location_path(char *buffer, size_t *length);
```

- The binding serves the certificate security mode. It reads the client
  certificate, the trust anchor and the private key from the Security object,
  registers them under the secure tag of
  `CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG` and verifies the certificate of the
  server against the trust anchor. The name of the server is the address of
  the server URI, and the certificate of the server is verified against it.
- The binding announces its own ceiling,
  `CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE` (512 bytes by default), and
  accepts frames up to it. A larger frame is refused with
  `4.13 Request Entity Too Large`, the frame is drained off the socket and the
  connection stays in sync. The ceiling is a policy number, not a memory cost:
  the binding keeps a header-and-options buffer and one chunk buffer, so
  raising it does not raise the memory the binding holds.
- The payload of a firmware package is never assembled in the client. The
  binding reads the frame header and its options, then streams the payload out
  of the socket in chunks of `CONFIG_SIRENA_LWM2M_COAP_TLS_BLOCK_SIZE` when
  the frame carries a firmware package, and the client answers the write once,
  with `2.04 Changed`, when the last chunk reached the application. A frame
  whose payload is larger than the protocol payload limit, aimed at a resource
  other than the firmware package, is refused with `4.13 Request Entity Too
  Large` as well.
- The bounds of a package are checked before the first chunk reaches the
  application. A package whose announced size crosses
  `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX` is refused with
  `4.13 Request Entity Too Large` and the application receives nothing. A
  transfer that stalls or whose connection is cut off ends with a failure: the
  application is told once through the fail callback, the state of the
  Firmware Update object returns to idle and the abandoned package cannot be
  installed later.

## CoAP/DTLS binding

The binding implements the LwM2M 1.2 registration interface over CoAP over
DTLS 1.2.

```c
int sirena_lwm2m_dtls_start(void);
int sirena_lwm2m_dtls_stop(void);
int sirena_lwm2m_dtls_get_location_path(char *buffer, size_t *length);
```

- `sirena_lwm2m_dtls_start()` checks the server URI and the security mode,
  binds the binding to the transport interface, which starts the engine
  thread. The work runs in the engine thread, so the call returns the result
  of the work to the application. It is idempotent and returns `0` when the
  transport is already running. A server URI that does not use the `coaps://`
  scheme is rejected with `-EINVAL`. A server that uses the NoSec security
  mode is rejected with `-EINVAL`, because a NoSec server has no secure
  transport, and a security mode that is not implemented with `-ENOTSUP`. A
  Security object that does not exist yet is reported with `-ENOENT`, so the
  application provisions the client before it starts the transport.
- `sirena_lwm2m_dtls_stop()` closes the DTLS session, releases the
  credentials and drops the registration location path. The session belongs to
  the engine thread, so the call queues the stop on the engine thread and
  waits for its completion. The engine thread keeps running.
- `sirena_lwm2m_dtls_get_location_path()` returns the location path the server
  assigned to the registration, for example `/rd/1`.

The registration lifecycle, the request paths, the query parameters and the
registration payload are the same as in the plaintext binding. The server
address comes from the Security object resource 0, the LwM2M Server URI, for
example `coaps://192.0.2.10:5684`. The port is 5684, the CoAP over UDP port
for a secure transport, when the URI carries no port. The host must be a
numeric IPv4 address.

### The credentials

The credentials come from the Security object of the server instance and from
nowhere else. The binding never takes them from application parameters that
bypass the Security object.

| Resource | Content |
| --- | --- |
| Security 0, resource 2 | The security mode, 0 for Pre-Shared Key |
| Security 0, resource 3 | The PSK identity |
| Security 0, resource 5 | The PSK |

The rules of the OMA LwM2M 1.2 Transport Bindings, section 5.2.9.1, apply:

- The PSK identity is stored in the "Public Key or Identity" resource. It is
  an opaque value of up to 128 bytes, `CONFIG_SIRENA_LWM2M_PSK_IDENTITY_MAX`.
- The PSK is stored in the "Secret Key" resource in raw binary form. A 16 byte
  (128 bit) key is recommended and keys of up to 64 bytes are supported,
  `CONFIG_SIRENA_LWM2M_PSK_KEY_MAX`.
- The "Server Public Key" resource is not used in the Pre-Shared Key mode.
- The client offers the `TLS_PSK_WITH_AES_128_CCM_8` ciphersuite and not the
  `TLS_PSK_WITH_AES_128_CBC_SHA256` ciphersuite.

mbed TLS limits the size of a pre-shared key with
`CONFIG_MBEDTLS_PSK_MAX_LEN`, which defaults to 32 bytes. An application that
provisions a longer key raises it to the same size.

The key material stays in the static storage of the Security object. The
binding registers the identity and the key with the TLS credential subsystem
under one secure tag, `CONFIG_SIRENA_LWM2M_DTLS_SEC_TAG`, and points the
credentials at the storage of the Security object, so the material is never
copied into a second buffer and never logged, apart from the private key of
the Certificate mode, which mbed TLS requires as a contiguous buffer. The
secure tag identifies one set of credentials, so an application that uses
credentials of its own picks a tag that is not used already.
The credentials are released when the session ends and when the transport
stops, so a re-provisioning with other credentials cannot leave the old key
registered.

In the Certificate security mode (mode 2) the same resources carry X.509
material: Security 0, resource 3 holds the client certificate, resource 4 the
trust anchor and resource 5 the private key. Each of them holds up to
`CONFIG_SIRENA_LWM2M_CERTIFICATE_MAX` bytes, and the three of them are
required. The binding offers the
`TLS_ECDHE_ECDSA_WITH_AES_128_CCM_8` ciphersuite and verifies the server
against the trust anchor. The Server Public Key resource (4) is the trust
anchor in this mode, not the server public key of the OMA Security object.

### The DTLS session

The binding opens a DTLS session when it registers and keeps it for the
Update and the Deregister requests. A registration opens a new session, so the
credentials are read from the Security object again and a re-provisioning with
other credentials takes effect on the next registration.

In the Pre-Shared Key mode the session uses a DTLS 1.2 datagram socket,
with the credentials of the secure tag,
the `TLS_PSK_WITH_AES_128_CCM_8` ciphersuite and no peer verification, because
a pre-shared key server has no certificate to verify. In the Certificate mode
it uses the `TLS_ECDHE_ECDSA_WITH_AES_128_CCM_8` ciphersuite and requires
peer verification against the trust anchor. The handshake runs in the engine
thread, like the rest of the transport work.

### The noSec development gate

The NoSec security mode means that the traffic is not protected at all. It is
reachable only when `CONFIG_SIRENA_LWM2M_TRANSPORT_NOSEC` is enabled, and the
switch is off by default, so a production build cannot silently talk to a
server in the clear. The gate is meant for development and testing only.

The gate is enforced in the plaintext binding, which reads the security mode
of the server when it starts and before every request. With the gate closed, a
server that is provisioned with the NoSec security mode is refused with
`-EPERM` and no request is sent. The transport layer refuses the same server
with `-EPERM` when it selects the binding. The gate has no effect on the DTLS binding: NoSec is not a DTLS security
mode. It has no effect on the secure MQTT transport either: NoSec is not
a TLS security mode.

### Error codes

| Code | Meaning |
| --- | --- |
| `0` | The server accepted the request. |
| `-EINVAL` | The endpoint name is missing or invalid, the server URI is malformed or does not use the `coaps://` scheme, the server is provisioned with the NoSec security mode, the PSK identity or the PSK is longer than the configured limit, no registration exists for Update or Deregister, the Server (1) or the Device (3) object instance is missing from the registry, or the request path does not fit the CoAP path buffer. |
| `-EPERM` | The noSec development gate is closed and the server is provisioned with the NoSec security mode. The transport refuses to select the secure binding for such a server. |
| `-ENOTSUP` | The security mode of the server is not implemented: Certificate with EST (4). |
| `-ENOENT` | The Security object, the Server object or the resource that holds the server URI or the lifetime does not exist, the Security object holds no PSK identity or no PSK, or the server answered `4.04 Not Found`. |
| `-EACCES` | The DTLS handshake failed. The server rejected the pre-shared key or the key exchange did not complete. |
| `-ENOMEM` | The registration payload or the request path does not fit the configured buffer, or the PSK is longer than `CONFIG_MBEDTLS_PSK_MAX_LEN`. |
| `-EPROTO` | The server answered `4.12 Precondition Failed`, which means that it does not support the LwM2M version of the client, or the server accepted the registration without returning a location path. |
| `-ETIMEDOUT` | The server did not answer within `CONFIG_SIRENA_LWM2M_COAP_RESPONSE_TIMEOUT_MS`. |

A failed handshake sends no request: the server never sees the registration.

## Firmware packages and block-wise reception

When `CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL` is enabled, the
Firmware Update object belongs to the CoAP, DTLS, CoAP/TCP and CoAP/TLS bindings: the MQTT
registration payload never advertises it.

The block-wise reception of a firmware package lives in the CoAP endpoint,
`src/lib/sirena_lwm2m_coap_endpoint.c`, on writes to `/5/0/0`: it recognises
a Block1 option, answers `2.31 Continue` with the block option echoed back,
refuses a block that does not continue the transfer with `4.00 Bad Request`,
refuses a block larger than the effective limit with `4.13 Request Entity Too
Large`, and answers `2.04 Changed` after the last block. The module hands
every block to the application as it arrives; it owns no image and no flash.

The protocol core stays transport neutral and knows nothing of blocks: see
[Protocol Core](protocol.md).

The CoAP/UDP and CoAP/DTLS bindings keep the RFC 7959 block-wise reception in
the CoAP endpoint above, because that path answers per block with `2.31
Continue`. The CoAP/TCP and CoAP/TLS bindings carry the transfer state in the
transport-neutral endpoint, which serves both directions of the transfer; see
the block-wise path over the TCP bindings below.
All the bindings reach the Firmware Update module through the same transfer
contract (`start`, `block`, `end`, `fail`), so the application sees one
interface; the difference is the wire framing, not the transfer.

### The large payload path over the TCP bindings

The CoAP/TCP and the CoAP/TLS bindings carry a firmware package that is larger
than the protocol payload limit, provided the announced maximum is raised to
cover the frame. The binding reads the
frame header and its options into a fixed buffer, and the payload of a package
frame is streamed out of the socket to the application in chunks of
`CONFIG_SIRENA_LWM2M_COAP_TCP_BLOCK_SIZE` and
`CONFIG_SIRENA_LWM2M_COAP_TLS_BLOCK_SIZE` (256 bytes by default). The image
never reaches the client whole.

- The accepted ceiling is `CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE` and
  `CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE` (512 bytes by default). The
  binding announces the value in its capability message and accepts frames up
  to it. A frame that is larger is refused with `4.13 Request Entity Too
  Large`, the frame is drained off the socket and the connection stays in
  sync.
- The chunk size is the effective block size: the configured value rounded
  down to a power of two and capped at half of the announced maximum and at
  the payload limit of the transport, so that a chunk always fits the receive
  buffers of the binding. Each binding has its own block size and its own
  announced maximum.
- The client answers the write of the package once, with `2.04 Changed`, when
  the last chunk reached the application.
- A payload that is larger than the protocol payload limit and that is aimed
  at a resource other than the package resource is refused with `4.13 Request
  Entity Too Large`; the client holds no buffer that grows with the payload.
- A package whose announced size crosses
  `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX` is refused with `4.13
  Request Entity Too Large` before the first chunk reaches the application.
- A transfer that stalls or whose connection is cut off ends with a failure:
  the application is told once through the fail callback of the Firmware
  Update object, the state returns to idle and the abandoned package cannot
  be installed later.

### The block-wise path over the TCP bindings

The CoAP/TCP and the CoAP/TLS bindings speak the RFC 7959 block-wise
transfer in both directions. The transfer state lives in the transport-neutral
endpoint, `src/lib/sirena_lwm2m_endpoint.c`, so that the block-wise path and
the single-frame path are one implementation.

- **The upload.** A write that carries a Block1 option (the option number 27)
  is a write of one block. The binding decodes the option with the block
  option codec, hands the block to the endpoint and answers every accepted
  block with `2.31 Continue` and the Block1 option echoed back: the number of
  the block, the more flag and the size of the block. The last block of the
  transfer is answered with `2.04 Changed`. The application receives the
  bytes of every block as they arrive, one chunk per block.
- **The answer.** A read that carries a Block2 option (the option number 23)
  is a read of one block of the answer. The binding hands the option to the
  endpoint, which serves the requested block of the answer, and answers with
  the Block2 option of the served block and the bytes of that block only. The
  peer asks for the next block until the more flag of the answer is clear.
- **The effective block size.** The block size is the knob of the binding,
  `CONFIG_SIRENA_LWM2M_COAP_TCP_BLOCK_SIZE` and
  `CONFIG_SIRENA_LWM2M_COAP_TLS_BLOCK_SIZE` (256 bytes by default). The
  effective size is the configured value rounded down to a power of two, capped
  at half of the announced maximum of the binding and at the payload limit of
  the transport, so that a block always fits the buffers of the binding. Each
  binding has its own knob and its own announced maximum. The effective size
  is the block size of the upload the client accepts and the largest block of
  the answer the client cuts into blocks; a peer that asks for a smaller block
  gets that size.
- **The refusals.** A block that does not continue the transfer is refused
  with `4.00 Bad Request`; the state of the transfer returns to idle and the
  connection stays usable. A block larger than the effective limit is refused
  with `4.13 Request Entity Too Large`, and the answer carries the size the
  client accepts, so that the peer can retry with it (RFC 7959 section
  2.9.3). A transfer whose announced size or whose running total crosses
  `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX` is refused with `4.13
  Request Entity Too Large` before the first block reaches the application. A
  request for a block beyond the end of an answer is refused with `4.00 Bad
  Request`. A malformed block option is refused with `4.00 Bad Request`.
- **The failure.** A transfer that stalls or whose connection is cut off ends
  with a failure: the application is told once through the fail callback of
  the Firmware Update object, the state returns to idle and the abandoned
  package cannot be installed later.

The transfer state is one for the client: a transfer that runs over one
binding is not concurrent with a transfer over another binding.

### What the platform has to do

The large payload path needs the server to write the package in one frame over
its TCP transport:

- the server writes the whole package to the package resource `/5/0/0` in one
  request over its CoAP/TCP or CoAP/TLS transport, without RFC 7959 blocks;
- the frame of the package stays inside the maximum message size the client
  announced in its capability message, so that the client does not refuse it;
- the server reads the state of the Firmware Update object and waits for the
  downloaded state before it executes the installation.

These are requirements on the platform, not work in this repository. A peer
that speaks block-wise over a TCP transport writes the package in blocks:

- the peer writes the package to the package resource `/5/0/0` in blocks that
  carry a Block1 option, one block per request, and waits for the `2.31
  Continue` of a block before it writes the next one;
- the size of the blocks is at most the effective block size the client
  accepts; a larger block is refused with `4.13 Request Entity Too Large` and
  the answer carries the size the client accepts;
- the peer announces the total size of the package in the Size1 option of the
  first block, so that the client can tell a truncated package from a
  complete one.

The other half of the contract is a requirement on the build of the client:
the announced maximum of the binding,
`CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE` and
`CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE`, has to be at least as large
as the frame of the package, otherwise the client refuses the frame with
`4.13 Request Entity Too Large` before it streams anything.

## MQTT binding

The binding implements the OMA LwM2M 1.2 MQTT transport binding, section 8
of the Transport Bindings specification. It carries the registration
interface, the device management and service enablement interface and the
information reporting interface over a plain TCP connection to an MQTT
broker.

```c
int sirena_lwm2m_mqtt_set_client_id(const char *client_id);
int sirena_lwm2m_mqtt_set_topic_prefix(const char *prefix);
int sirena_lwm2m_mqtt_start(void);
int sirena_lwm2m_mqtt_stop(void);
```

- `sirena_lwm2m_mqtt_set_client_id()` sets the MQTT Client Identifier of
  the CONNECT message. An identifier longer than
  `CONFIG_SIRENA_LWM2M_MQTT_CLIENT_ID_MAX` is rejected with `-EINVAL`, and
  an empty identifier clears it, so the endpoint name is used again. The
  identifier belongs to the engine thread, which reads it when it
  connects, so the setter may only be called before the transport runs.
  It returns `-EBUSY` while the transport runs.
- `sirena_lwm2m_mqtt_set_topic_prefix()` sets the prefix of the topic of
  the endpoint. A prefix longer than
  `CONFIG_SIRENA_LWM2M_MQTT_TOPIC_PREFIX_MAX` is rejected with `-EINVAL`,
  and an empty prefix clears it. Like the client identifier, the prefix
  may only be set before the transport runs and the setter returns
  `-EBUSY` while it runs.
- `sirena_lwm2m_mqtt_start()` starts the binding in the engine thread. It
  is idempotent and returns `0` when the transport already runs.
- `sirena_lwm2m_mqtt_stop()` stops the binding in the engine thread. The
  engine thread keeps running.

### The selection of the binding

The binding is selected the same way as the other bindings: from the
server URI in the Security object and from the security mode. The
`mqtt://` scheme with the NoSec security mode selects the MQTT binding
over a plain TCP connection, and the noSec development gate applies to
it as it applies to the plaintext CoAP binding. The `mqtts://` scheme
with the Pre-Shared Key security mode selects the MQTT binding over a
TLS connection. The two combinations never mix: the `mqtt://` scheme is
refused with `-EINVAL` when the server uses the Pre-Shared Key mode,
and the `mqtts://` scheme is refused with `-EINVAL` when the server
uses the NoSec mode.

### The transport over TLS

The `mqtts://` scheme protects the connection to the broker with TLS,
as the specification of the MQTT transport binding asks. The
credentials come from the Security object of the server instance and
from nowhere else, the same way the DTLS binding reads them:

| Resource | Content |
| --- | --- |
| Security 0, resource 2 | The security mode, 0 for Pre-Shared Key |
| Security 0, resource 3 | The PSK identity |
| Security 0, resource 5 | The PSK |

The binding registers the identity and the key with the TLS credential
subsystem under the secure tag `CONFIG_SIRENA_LWM2M_MQTT_SEC_TAG` and
attaches the tag to the socket of the MQTT client. In the Pre-Shared Key
mode it connects over TLS 1.2 with the `TLS_PSK_WITH_AES_128_CCM_8`
ciphersuite and without peer verification, because a pre-shared key
server has no certificate to verify. In the Certificate mode it connects
with the `TLS_ECDHE_ECDSA_WITH_AES_128_CCM_8` ciphersuite and requires
peer verification against the trust anchor; the same Security resources as
in the DTLS binding carry the certificate, the trust anchor and the
private key. The credentials are released when the transport stops, so a
re-provisioning with other credentials cannot leave the old key
registered. The TLS handshake runs in the engine thread, like the rest
of the transport work.

The MQTT library of Zephyr needs `CONFIG_MQTT_LIB_TLS` for the TLS
transport and the TLS socket of Zephyr needs mbed TLS with the PSK key
exchange, so the application enables `CONFIG_MQTT_LIB`,
`CONFIG_MBEDTLS` and `CONFIG_NET_SOCKETS_SOCKOPT_TLS`.

### The topic structure

The specification defines the topic of an endpoint as:

```
ENDPOINT = UTF8-octets
PREFIX   = UTF8-octets

topic = [ PREFIX "/" ] "lwm2m/" ( "bs" / "rd" ) "/" ENDPOINT
```

The `bs` string belongs to the bootstrap interface, which is not part of
this client, so the binding uses `rd`. The topic of the endpoint is
therefore `[PREFIX/]lwm2m/rd/ENDPOINT`, for example
`lwm2m/rd/sirena-test` or `tenant-a/lwm2m/rd/sirena-test`.

The specification defines one topic per endpoint and no topic per
operation:

| Direction | Topic |
| --- | --- |
| The client subscribes to | `[PREFIX/]lwm2m/rd/ENDPOINT` |
| The client publishes to | `[PREFIX/]lwm2m/rd/ENDPOINT` |

The client subscribes to the topic of its endpoint when it starts and
publishes every message on it. The message itself tells the interface and
the operation apart: the operation code and the token of the payload
carry the meaning, the token of a response matches the token of the
request it answers.

The messages of the client and the messages of the server therefore share
one topic. A broker delivers the messages a client publishes to the
clients that subscribed to the topic, so the client receives its own
messages back. The binding therefore ignores the operations it sends
itself, the Register, the Update, the De-register, the Notify and the
Send, and
it accepts a result only when it carries the token of the request it
is waiting an answer for. The client uses the upper half of the token
space for its own requests, so that the answer to a request of the
server, which carries the token of the server, can never be mistaken
for the answer to a request of the client.

### The payload

The messages are CBOR maps. The keys are the ones of the specification,
table 8.7.-1:

| Key | Name | Key | Name |
| --- | --- | --- | --- |
| 1 | operation | 12 | pmin |
| 2 | token | 13 | pmax |
| 3 | ep | 14 | gt |
| 4 | pct | 15 | st |
| 5 | uri | 16 | epmin |
| 6 | paths | 17 | epmax |
| 7 | payload | 18 | result |
| 8 | lifetime | 19 | ct |
| 9 | version | 20 | edge |
| 10 | b | 21 | hqmax |
| 11 | sms | 22 | depth |

The binding uses the parameters of the registration interface, of the
device management and service enablement interface and of the information
reporting interface. The `payload` member of the registration interface
carries the objects and the object instances of the client in the CoRE
link format, for example `</1/0>,</3/0>`. The `ct` member carries the
content format of the `payload` member.

The operation codes of the specification are:

| Operation | Code | Interface |
| --- | --- | --- |
| Register | 6 | Registration |
| Update | 7 | Registration |
| De-register | 8 | Registration |
| Read | 9 | Device management |
| Read-Composite | 10 | Device management |
| Discover | 11 | Device management |
| Write Replace | 12 | Device management |
| Write-Composite | 13 | Device management |
| Write-Attributes | 14 | Device management |
| Execute | 16 | Device management |
| Observe | 20 | Information reporting |
| Cancel-Observe | 22 | Information reporting |
| Notify | 23 | Information reporting |
| Send | 24 | Information reporting |

The answer of the client is a generic response payload with the `result`
and the `token` members and, for a read, the `ct` and the `payload`
members. The answer of the server to a request of the client has the same
structure.

### The registration lifecycle

| Operation | Operation code | Payload |
| --- | --- | --- |
| Register | 6 | `operation`, `token`, `ep`, `lifetime`, `version`, `b`, `ct`, `payload` |
| Update | 7 | `operation`, `token`, `lifetime`, `b` |
| De-register | 8 | `operation`, `token` |

The registration carries the endpoint name, the lifetime of the Server
object, the LwM2M version `CONFIG_SIRENA_LWM2M_LWM2M_VERSION`, the binding
mode `M` and the object list of the registry, as the CoAP binding does. The
binding mode `M` is the MQTT value of the binding modes of the LwM2M Core
specification, section 6.2.1.2, the same way the CoAP binding uses `U` for
UDP. A client announces one LwM2M version, so the `version` member of the
registration carries the same value as the `lwm2m` parameter of the CoAP
registration. The member holds 64 characters, so a version that does not fit
is refused with `-EINVAL`.

The `ct` member of the registration carries the content format of the
`payload` member, which is the CoRE link format of the object list, so
it is `application/link-format`, 40. The CDDL of the specification,
section 8.3.2, does not list the `ct` member for the registration
interface, so it is an extension of the registration payload.

The binding waits for the answer of the server to the Register, the
Update and the De-register request, and it reports the result of the
answer. The object list is the one the shared link format module builds,
so the MQTT binding and the CoAP binding send the same list and the
Security object is never part of it.

### The device management and the information reporting

A Read, a Write and an Execute of the server are decoded from the payload
and dispatched through the protocol core, so they share the semantics of
the CoAP binding. The `uri` member carries the path of the resource, for
example `/3/0/0`.

| Operation | Code | Payload of the request | Answer |
| --- | --- | --- | --- |
| Read | 9 | `operation`, `token`, `uri` | `result`, `token`, `ct`, `payload` |
| Read-Composite | 10 | `operation`, `token`, `uri`, `ct`, `payload` | `result`, `token`, `ct`, `payload` |
| Discover | 11 | `operation`, `token`, `uri` | `result`, `token`, `ct`, `payload` |
| Write Replace | 12 | `operation`, `token`, `uri`, `ct`, `payload` | `result`, `token` |
| Write-Composite | 13 | `operation`, `token`, `uri`, `ct`, `payload` | `result`, `token`, `ct`, `payload` |
| Write-Attributes | 14 | `operation`, `token`, `uri` | `result`, `token` |
| Execute | 16 | `operation`, `token`, `uri`, `payload` | `result`, `token` |
| Observe | 20 | `operation`, `token`, `uri` | `result`, `token` |
| Cancel-Observe | 22 | `operation`, `token` | `result`, `token` |
| Notify | 23 | `operation`, `token`, `ct`, `payload` | `result`, `token` |
| Send | 24 | `operation`, `token`, `ct`, `payload` | `result`, `token` |

The content format of a value is the one the `ct` member carries. A read
uses the content format the protocol core negotiates, which is the
preferred content format of the client when the server states no
acceptable format.

A Read-Composite and a Write-Composite carry a SenML JSON or SenML CBOR
record set in the `payload` member and the content format of that record
set in the `ct` member. The `uri` member carries the path the relative
names of the records are resolved against. The answer of a Read-Composite
carries the SenML record set with the values of the targets in the
`payload` member, and the answer of a Write-Composite carries the record
set with one status per target in the `payload` member: 204 for an applied
write, 400 for a value of the wrong type or a malformed target, 404 for an
unknown target, 405 for a target that cannot be written and 500 for a
failed write. A request in another content format is refused with the
result 415.

An Observe registers an observation in the binding. The observation is
removed when the server sends a Cancel-Observe with its token, or when
the transport stops. A value change of an observed resource produces a
Notify on the topic of the endpoint, with the token of the observation
and the negotiated content format.

### The configuration

| Parameter | Source |
| --- | --- |
| Broker address | Security object resource 0, the LwM2M Server URI, for example `mqtt://192.0.2.10:1883` or `mqtts://192.0.2.10:8883` |
| Port | 1883 for the `mqtt://` scheme and 8883 for the `mqtts://` scheme, when the URI carries no port |
| Credentials | Security object instance 0, resources 3 and 5 for the Pre-Shared Key mode, or resources 3, 4 and 5 for the Certificate mode, for the `mqtts://` scheme |
| Client identifier | The endpoint name, or the value of `sirena_lwm2m_mqtt_set_client_id()` |
| Topic prefix | The value of `sirena_lwm2m_mqtt_set_topic_prefix()`, empty by default |
| Lifetime | Server object instance 0, resource 1 |
| Binding mode | `M`, hard-coded for this binding |
| LwM2M version | `CONFIG_SIRENA_LWM2M_LWM2M_VERSION`, the version the client announces |
| Endpoint name | The application, through `sirena_lwm2m_transport_set_endpoint_name()` |

The host of the server URI must be a numeric IPv4 address. Host names and
IPv6 addresses are not supported by this binding.

The client identifier is the endpoint name when the application sets
none. MQTT 3.1.1 limits the identifier to 23 bytes, so the endpoint name
is cut to `CONFIG_SIRENA_LWM2M_MQTT_CLIENT_ID_MAX` bytes.

### The engine thread

The binding owns the MQTT connection and runs in the engine thread, like
the other bindings. It connects to the broker, subscribes to the topic of
the endpoint, publishes the messages and answers the requests of the
server from the engine thread. The application only queues the lifecycle
calls and waits for their completion. The TLS handshake of the
`mqtts://` scheme runs in the engine thread as well, so the stack of the
engine thread has to hold it.

The MQTT client library of Zephyr has no thread of its own: the
application reads the socket with `mqtt_input()`. The engine thread polls
the binding with the interval of
`CONFIG_SIRENA_LWM2M_ENGINE_POLL_INTERVAL_MS`, so a request of the
server is dispatched even when no lifecycle call runs.

### The response results

The results of the specification, section 8.5, are the results the client
sends and the results it maps:

| Result | The client sends it | The binding reports the answer of the server as |
| --- | --- | --- |
| 201 | - | `0`, the registration succeeded |
| 202 | - | `0`, the de-registration succeeded |
| 204 | a successful write, write composite, execute, update or send | `0` |
| 205 | a successful read, read composite, observe or cancel-observe | `0` |
| 400 | a malformed request or a malformed URI | `-EBADMSG` |
| 403 | - | `-EACCES`, the registration is not allowed |
| 404 | a resource that does not exist | `-ENOENT`, the URI is not found |
| 405 | an operation that is not allowed on the target | `-EIO` |
| 406 | no content format can be returned | `-EIO` |
| 409 | - | `-EEXIST`, the registration cannot be used by the server |
| 412 | - | `-EPROTO`, the LwM2M versions are not compatible |
| 415 | a content format the codec cannot decode | `-EIO` |
| 500 | an internal error of the client | `-EIO` |
| 501 | an operation the client does not implement | `-EIO`, the operation is not implemented |
| 503 | an observation that does not fit the observation capacity | `-EIO`, the service is unavailable |

The results the client sends are the results of the operation it
answered: a read and a read composite answer with 205, a write, an
execute and a write composite answer with 204, an observe and a
cancel-observe answer with 205, and a failure answers with the result of
the failure. An operation the client does not
implement, for example a Create or a Delete, is answered with 501, as the
generic errors of the specification ask. The
answer carries the token of the request it answers, so that the server
can match it.

### Error codes

| Code | Meaning |
| --- | --- |
| `0` | The server accepted the operation. |
| `-EINVAL` | The endpoint name is missing, the server URI is malformed or does not use the `mqtt://` or the `mqtts://` scheme, the client identifier or the topic prefix is too long, the server is provisioned with the Pre-Shared Key security mode and needs the secure scheme, the server is provisioned with the NoSec security mode and needs the plain scheme, or the URI of a request does not name a resource. |
| `-EBUSY` | The client identifier or the topic prefix is set while the transport runs. |
| `-ENOTSUP` | The host is not a numeric IPv4 address, the binding is not built, or the security mode of the server is not implemented: Certificate with EST (4). |
| `-EPERM` | The noSec development gate is closed and the server is provisioned with the NoSec security mode. |
| `-ENOENT` | The Security object, the Server object or the resource that holds the server URI or the lifetime does not exist, or the server answered that the URI is not found. |
| `-ENOMEM` | The topic, the payload or the CBOR message does not fit the configured buffer. |
| `-EBADMSG` | The server answered 400. |
| `-EACCES` | The server answered 403. |
| `-EPROTO` | The server answered 412. |
| `-EEXIST` | The server answered 409. |
| `-EIO` | The server answered any other result, or the connection failed. |
| `-ETIMEDOUT` | The server did not answer within `CONFIG_SIRENA_LWM2M_MQTT_RESPONSE_TIMEOUT_MS`. |
| `-ECONNREFUSED` | The broker refused the connection. |

### Not in this binding

- The bootstrap interface, the `bs` topics.
- The Create and the Delete operations. The client answers them with 501.
- The block-wise transfer of large payloads.
- The MQTT Server object (id 24) and the COSE object (id 23).

## The bootstrap session

The bootstrap session runs over the CoAP/UDP binding and over the CoAP/DTLS
binding. **The MQTT binding does not carry the bootstrap**: the MQTT bootstrap
topics are out of scope for this version, and a build that enables only the
MQTT binding cannot bootstrap.

**The credentials.** The session is protected by the material of the account it
was started from — the bootstrap account — and not by the material of the
management account that sits next to it. The credential loader reads the
security instance it is given
(`sirena_lwm2m_credentials_register_instance()` in
`src/lib/sirena_lwm2m_credentials.c`), so the session uses the pre-shared key,
the raw public key or the certificate of the bootstrap account. The CoAP
binding accepts the noSec mode for the bootstrap, the DTLS binding accepts the
pre-shared key, the raw public key and the certificate mode; any other mode is
refused with `-ENOTSUP`, and the noSec mode on the DTLS binding is refused
with `-EINVAL`.

**The snapshot.** The session keeps a snapshot of the URI it resolves and of
the credentials it registers in the secure transport. The bootstrap server may
delete the accounts of the device in the middle of the sequence; the session in
flight survives it, because the address was resolved and the credentials were
copied before the exchange started.

**The bounds.** Every attempt of a bootstrap call is bounded by the response
timeout of the binding and by the step timeout of the session
(`CONFIG_SIRENA_LWM2M_BOOTSTRAP_STEP_TIMEOUT_MS`), and a failed attempt is
retried up to `CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_COUNT` times, with
`CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_INTERVAL_MS` between the attempts. When
the attempts are exhausted, the call reports the error of the last attempt.

**The error codes the application sees.**

| Error | Meaning |
| --- | --- |
| `-ENOENT` | There is no bootstrap account, the material of it is missing, or the server holds no profile of the endpoint. |
| `-EINVAL` | The security mode of the bootstrap account does not fit the binding. |
| `-ENOTSUP` | The security mode of the bootstrap account is not implemented by the binding. |
| `-ENOMEM` | The account store is full, or a value does not fit the configured buffer. |
| `-ETIMEDOUT` | A step of the sequence did not arrive in time, or the attempts are exhausted. |
| `-EALREADY` | A bootstrap session is already running. |
| `-EBADMSG` | The server refused the bootstrap request with 4.00 Bad Request. |
| `-EACCES` | The server refused the bootstrap request with 4.03 Forbidden. |
| `-EPROTO` | The server answered 4.12 Precondition Failed, the session ended without the finish, or the write of the account failed. |
| `-EIO` | The transport failed while the session ran, or the server answered a status the client does not know. |

## Configuration

| Kconfig symbol | Purpose | Default |
| --- | --- | --- |
| `CONFIG_SIRENA_LWM2M_LWM2M_VERSION` | The LwM2M version the client announces in the registration. The CoAP binding sends it in the `lwm2m` parameter of the registration URI and the MQTT binding sends it in the `version` member of the registration payload. | `1.2` |
| `CONFIG_SIRENA_LWM2M_TRANSPORT_COAP` | Enables the CoAP/UDP binding. It depends on `CONFIG_COAP` and `CONFIG_COAP_CLIENT` and selects `CONFIG_COAP_EXTENDED_OPTIONS_LEN`. | `y` |
| `CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS` | Enables the CoAP/DTLS binding. It depends on `CONFIG_COAP`, `CONFIG_COAP_CLIENT`, `CONFIG_NET_SOCKETS`, `CONFIG_MBEDTLS` and `CONFIG_NET_SOCKETS_SOCKOPT_TLS` and selects the mbed TLS PSK key exchange, the DTLS protocol and the CCM and SHA-256 algorithms. | `y` |
| `CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TCP` | Enables the CoAP/TCP binding of RFC 8323. It depends on `CONFIG_NET_SOCKETS` and `CONFIG_NET_TCP`. | `n` |
| `CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE` | Maximum size of a CoAP message the TCP binding accepts and the value it announces in its capability message. It is a policy number: the binding keeps a header-and-options buffer and one chunk buffer, so raising it does not raise the memory the binding holds. | 512 |
| `CONFIG_SIRENA_LWM2M_COAP_TCP_BLOCK_SIZE` | Block size of the RFC 7959 transfer over the TCP binding, of the upload and the largest block of the answer the client cuts into blocks, and chunk size of the single-frame path. The effective size is the configured value rounded down to a power of two and capped at half of `CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE` and at the payload limit of the transport. | 256 |
| `CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS` | Time the TCP binding waits for a server response. | 10000 |
| `CONFIG_SIRENA_LWM2M_COAP_TCP_PATH_MAX` | Length of the request path the TCP binding builds. | 128 |
| `CONFIG_SIRENA_LWM2M_COAP_TCP_OPTION_VALUE_MAX` | Length of a Uri-Path segment and of a Uri-Query parameter of the TCP binding. | 64 |
| `CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TLS` | Enables the CoAP/TLS binding of RFC 8323 over TLS. It depends on `CONFIG_NET_SOCKETS`, `CONFIG_NET_TCP`, `CONFIG_MBEDTLS` and `CONFIG_NET_SOCKETS_SOCKOPT_TLS`. | `n` |
| `CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE` | Maximum size of a CoAP message the TLS binding accepts and the value it announces in its capability message. | 512 |
| `CONFIG_SIRENA_LWM2M_COAP_TLS_BLOCK_SIZE` | Block size of the RFC 7959 transfer over the TLS binding, of the upload and the largest block of the answer the client cuts into blocks, and chunk size of the single-frame path. The effective size is the configured value rounded down to a power of two and capped at half of `CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE` and at the payload limit of the transport. | 256 |
| `CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS` | Time the TLS binding waits for a server response. | 10000 |
| `CONFIG_SIRENA_LWM2M_COAP_TLS_PATH_MAX` | Length of the request path the TLS binding builds. | 128 |
| `CONFIG_SIRENA_LWM2M_COAP_TLS_OPTION_VALUE_MAX` | Length of a Uri-Path segment and of a Uri-Query parameter of the TLS binding. | 64 |
| `CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG` | Secure tag under which the TLS binding registers the credentials. | 3 |
| `CONFIG_SIRENA_LWM2M_TRANSPORT_NOSEC` | Allows a server that uses the NoSec security mode. It is for development and testing only. | `n` |
| `CONFIG_SIRENA_LWM2M_PSK_IDENTITY_MAX` | Maximum size of the PSK identity. | 128 |
| `CONFIG_SIRENA_LWM2M_PSK_KEY_MAX` | Maximum size of the PSK key. | 64 |
| `CONFIG_SIRENA_LWM2M_DTLS_SEC_TAG` | Secure tag under which the DTLS binding registers the credentials. It has to be unique in the application. | 1 |
| `CONFIG_SIRENA_LWM2M_CREDENTIAL_MAX` | Size of the PSK identity, public key, secret key and SMS binding buffers. It is 128 when the DTLS or the MQTT binding is enabled. | 32 |
| `CONFIG_SIRENA_LWM2M_CERTIFICATE_MAX` | Size of the client certificate, trust anchor and private key buffers of the Security object; applies in every mode because the buffers are shared. | 4096 |
| `CONFIG_COAP_EXTENDED_OPTIONS_LEN_VALUE` | Length of a CoAP option value. The module sizes it so that the endpoint client name fits. | 64 |
| `CONFIG_SIRENA_LWM2M_ENGINE_QUEUE_SIZE` | Number of queued engine requests. | 8 |
| `CONFIG_SIRENA_LWM2M_ENGINE_STACK_SIZE` | Stack size of the engine thread. | 2048 |
| `CONFIG_SIRENA_LWM2M_ENGINE_PRIORITY` | Priority of the engine thread. | 5 |
| `CONFIG_SIRENA_LWM2M_ENDPOINT_NAME_MAX` | Maximum length of the endpoint client name. | 32 |
| `CONFIG_SIRENA_LWM2M_LOCATION_PATH_MAX` | Maximum length of the stored location path. | 64 |
| `CONFIG_SIRENA_LWM2M_REGISTRATION_PAYLOAD_MAX` | Maximum length of the registration payload. | 256 |
| `CONFIG_SIRENA_LWM2M_COAP_LOCATION_SEGMENTS` | Number of Location-Path segments the binding reads from a registration response. | 4 |
| `CONFIG_SIRENA_LWM2M_COAP_PATH_MAX` | Length of the CoAP request path the binding builds. | 128 |
| `CONFIG_SIRENA_LWM2M_COAP_RESPONSE_TIMEOUT_MS` | Time the binding waits for a server response. | 10000 |
| `CONFIG_SIRENA_LWM2M_ENGINE_POLL_INTERVAL_MS` | Interval the engine thread polls the transport socket with. | 20 |
| `CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX` | Size of the buffer that holds a CoAP message. | 512 |
| `CONFIG_SIRENA_LWM2M_COAP_BLOCK_SIZE` | CoAP block size in bytes for firmware package reception. | 64 |
| `CONFIG_SIRENA_LWM2M_TRANSPORT_MQTT` | Enables the MQTT binding. It depends on `CONFIG_NET_SOCKETS`, `CONFIG_NET_TCP`, `CONFIG_MQTT_LIB`, `CONFIG_MBEDTLS` and `CONFIG_NET_SOCKETS_SOCKOPT_TLS` and selects `CONFIG_MQTT_LIB_TLS` and the mbed TLS PSK key exchange. | `n` |
| `CONFIG_SIRENA_LWM2M_MQTT_SEC_TAG` | Secure tag under which the MQTT binding registers the credentials. It has to be unique in the application. | 2 |
| `CONFIG_SIRENA_LWM2M_MQTT_TOPIC_MAX` | Maximum length of the MQTT topic of the endpoint. | 128 |
| `CONFIG_SIRENA_LWM2M_MQTT_CLIENT_ID_MAX` | Maximum length of the MQTT client identifier. MQTT 3.1.1 limits it to 23 bytes. | 23 |
| `CONFIG_SIRENA_LWM2M_MQTT_TOPIC_PREFIX_MAX` | Maximum length of the MQTT topic prefix. It cannot be longer than the topic it is part of. | 32 |
| `CONFIG_SIRENA_LWM2M_MQTT_BUFFER_SIZE` | Size of the MQTT receive and transmit buffers. | 512 |
| `CONFIG_SIRENA_LWM2M_MQTT_RESPONSE_TIMEOUT_MS` | Time the binding waits for a server response. | 10000 |

The symbols of the bootstrap interface and their defaults are in the
[configuration of the protocol guide](protocol.md#configuration).

The DTLS binding needs mbed TLS with the PSK key exchange, so the application
enables `CONFIG_MBEDTLS` and `CONFIG_NET_SOCKETS_SOCKOPT_TLS`. The binding
selects the HMAC and the SHA-384 algorithms of mbed TLS. The TLS 1.2 master
secret is 48 bytes long and the static PSA key slots are sized by the largest
hash of the build, so the master secret only fits into a key slot when HMAC
and SHA-384 are enabled. An application that enables the mbed TLS heap
instead does not need them for the key slot size.

The MQTT binding needs the MQTT library and the TLS socket of Zephyr, so the
application enables `CONFIG_MQTT_LIB`, `CONFIG_MBEDTLS` and
`CONFIG_NET_SOCKETS_SOCKOPT_TLS`. It selects the same mbed TLS features as
the DTLS binding, so that the pre-shared key of the Security object works
with the same key exchange in both bindings.

The registration request carries the endpoint client name in a URI-Query
option. Zephyr limits the length of an option value to
`CONFIG_COAP_EXTENDED_OPTIONS_LEN_VALUE` bytes, 13 by default, and drops
every longer option. The module sizes the value itself: with the CoAP
binding enabled it defaults to 64 bytes, which holds the maximum endpoint
client name of 32 characters and the `ep=` prefix. An application that
raises `CONFIG_SIRENA_LWM2M_ENDPOINT_NAME_MAX` has to raise
`CONFIG_COAP_EXTENDED_OPTIONS_LEN_VALUE` with it.

The request path holds the path and the query of the request. It has to fit
the path buffer of the Zephyr CoAP client, `CONFIG_COAP_CLIENT_MAX_PATH_LENGTH`,
which is 64 bytes by default. A request that does not fit is rejected with
`-EINVAL`.

## Not in this binding

- Content format negotiation on the registration payload.
- The scheduling policy for the periodic re-registration timer is implemented
  in the transport polling path; the Update remains reachable through the API.
- Host names and IPv6 addresses in the server URI.
- The Certificate with EST security mode. It is refused with
  `-ENOTSUP`.
- The SNI resource of the Security object. It belongs to the certificate
  modes.
- The bootstrap over the MQTT binding. The MQTT bootstrap topics are out of
  scope for this version; the CoAP and the DTLS binding carry the bootstrap.

The observation, the notification and the read, write and execute operations
are documented in [Protocol Core](protocol.md).

## Tests

```sh
npm run test:coap
npm run test:coap-override
npm run test:coap-tcp
npm run test:coap-tcp-large
npm run test:coap-tcp-stall
npm run test:coap-tcp-nosec
npm run test:coap-tls
npm run test:coap-tls-large
npm run test:coap-tls-stall
npm run test:dtls
npm run test:dtls-bootstrap
npm run test:dtls-firmware
npm run test:dtls-nosec
npm run test:protocol
npm run test:protocol-firmware
npm run test:mqtt
```

The CoAP suite runs a real Zephyr CoAP service on 127.0.0.1 in the same
process and registers against it, so the assertions are made on the bytes the
server received: the method, the URI path, the query parameters, the content
format and the payload. The suite also covers the refusal of a server that
uses the Pre-Shared Key security mode: the plaintext binding never contacts
such a server in the clear.

`npm run test:coap` builds the shipped default configuration of the module,
with the CoAP option length the module sizes itself. `npm run test:coap-override`
builds the same sources with a larger CoAP option length, to show that an
application can still raise it.

The CoAP/TCP suite runs a peer that speaks the RFC 8323 framing over a real
TCP socket in the same process, so the assertions are made on the frames the
client answered. The suite covers the bounds of a large payload: a frame
larger than the announced maximum and a payload larger than the protocol
payload limit are refused with `4.13 Request Entity Too Large` and the
connection keeps serving the next frame, a package larger than the package
size limit is refused before the first chunk reaches the application, and a
transfer that stalls or whose connection is cut off ends with a failure: the
application is told once through the fail callback and the state of the
Firmware Update object returns to idle. `npm run test:coap-tcp-large` builds
the suite with a firmware package larger than the frame the default announced
maximum accepts, and
`npm run test:coap-tcp-stall` builds it with a short response timeout, so
that a stalled transfer ends fast.

The DTLS suite runs a real Zephyr DTLS server socket on 127.0.0.1 in the same
process and registers against it over DTLS 1.2, so the assertions are made on
the bytes the server received over the secured session. The suite also covers
the wrong pre-shared key and the unknown pre-shared key identity, which both
have to fail the handshake, the unsupported security modes, the missing
credentials, the port 5684, the default port of a server URI without a port
and the selection of the binding from the server URI scheme.

The DTLS suite covers the threading contract as well. It replaces the
Security object with an object that records the thread of the read, so the
test proves that the transport and the binding read the Security object in
the engine thread and not in the application thread.

The DTLS suite covers the plaintext binding as well: it proves that the
plaintext binding refuses a server that uses the Pre-Shared Key security
mode and that it honours the noSec development gate.
`npm run test:dtls-nosec` builds the same sources with the noSec
development gate open, to show that a NoSec server is then accepted and
served by the plaintext binding.

The MQTT suite runs a minimal MQTT broker in the same process on
127.0.0.1 and connects the client to it, so the assertions are made on
the bytes the broker received: the client identifier of the CONNECT, the
topic of the SUBSCRIBE, the topic and the CBOR payload of every PUBLISH.
The broker also publishes the commands of the server, so the read, write,
execute, observe and composite operations are answered on the wire and the
answers are read back from the broker. The suite raises the size of the file
descriptor table and of the network connection tables, because the broker
and the client open and close a connection per test case.

The MQTT suite covers the broker that speaks TLS as well: it runs a TLS
broker with the pre-shared key of the Security object, connects the
client to it with the `mqtts://` scheme and asserts on the bytes the
broker received over the secured session. It also covers the refusal of
the two combinations that do not match, the `mqtts://` scheme with a
NoSec server and the `mqtt://` scheme with a Pre-Shared Key server, the
answer with 501 for an operation the client does not implement, the
refusal of an answer that carries another token and the refusal of an
oversized publish and of the hostile CBOR payloads.
