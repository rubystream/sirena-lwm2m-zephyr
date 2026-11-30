# Built-in LwM2M Objects

The built-in objects module implements the three mandatory LwM2M objects — Security
(0), Server (1) and Device (3) — together with direct provisioning and a typed
application API.

- Public header: `src/include/sirena/lwm2m/objects.h`
- Implementation: `src/lib/sirena_lwm2m_objects.c`
- Tests: `src/tests/objects/`

## Initialization

```c
#include <sirena/lwm2m/objects.h>

sirena_lwm2m_registry_init();
sirena_lwm2m_objects_init();
```

`sirena_lwm2m_objects_init()` registers objects 0, 1 and 3 in the object registry,
creates instance 0 of each and adds their resources with the value type and the
server-facing access mode from the OMNA registry. It is idempotent: calling it
again after `sirena_lwm2m_registry_init()` succeeds without duplicating resources.

`sirena_lwm2m_object_enabled()` returns `true` for object ids 0, 1 and 3 and,
when `CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL` is enabled, for
object id 5. `false` is returned for every other id. The Firmware Update object
is documented in its public header
`src/include/sirena/lwm2m/firmware_update.h` and gated by
`CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL`.

## Resource sets

Always registered:

| Object | Resources |
| --- | --- |
| Security (0) | 0 LwM2M Server URI (String, R), 1 Bootstrap-Server (Boolean, R), 2 Security Mode (Integer, R), 3 Public Key or Identity (Opaque, R), 4 Server Public Key (Opaque, R), 5 Secret Key (Opaque, R), 10 Short Server ID (Integer, R) |
| Server (1) | 0 Short Server ID (Integer, R), 1 Lifetime (Integer, RW), 6 Notification Storing (Boolean, RW), 7 Binding (String, RW), 8 Registration Update Trigger (execute) |
| Device (3) | 0 Manufacturer (String, R), 1 Model Number (String, R), 2 Serial Number (String, R), 3 Firmware Version (String, R), 4 Reboot (execute), 11 Error Code (Integer, R), 16 Supported Binding and Modes (String, R), 17 Device Type (String, R), 18 Hardware Version (String, R), 19 Software Version (String, R) |

Security resource 10 is optional in the OMNA registry but registered as always
present here: it pairs the Security instance with the Server instance. Security
resource 1 always reads `false` because v1 has no bootstrap server mode.

Resources registered only when the matching Kconfig symbol is enabled:

| Kconfig symbol | Object | Resources |
| --- | --- | --- |
| `CONFIG_SIRENA_LWM2M_OBJECT_SECURITY_OPTIONAL` | Security (0) | 6, 7, 8, 9, 11, 12, 13, 14, 15, 17, 22, 23, 24, 26, 28, 29, 30 |
| `CONFIG_SIRENA_LWM2M_OBJECT_SERVER_OPTIONAL` | Server (1) | 2, 3, 4, 5 |
| `CONFIG_SIRENA_LWM2M_OBJECT_DEVICE_OPTIONAL` | Device (3) | 5, 9, 10, 12, 13, 14, 15, 20, 21 |
| `CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL` | Firmware Update (5) | 0 (Package, Opaque, W), 1 (Package URI, String, RW), 2 (Update, execute), 3 (State, Integer, R), 5 (Result, Integer, R), 6 (Package Name, String, R), 7 (Package Version, String, R), 9 (Delivery Method, Integer, R - push only) |

Device 13 Current Time is stored as `SIRENA_LWM2M_VALUE_INTEGER` holding seconds
since the Unix epoch.

Security 17 (OSCORE Security Mode) and Security 26 (MQTT Server) are
registered as read-only Object Link resources under
`CONFIG_SIRENA_LWM2M_OBJECT_SECURITY_OPTIONAL`. Multi-instance resources and
Device 22 ExtDevInfo are not implemented either.

## Application API

Typed setters and getters address a resource by object, instance and resource id:

```c
int sirena_lwm2m_set_string(uint16_t object_id, uint16_t instance_id,
                            uint16_t resource_id, const char *value);
int sirena_lwm2m_get_string(uint16_t object_id, uint16_t instance_id,
                            uint16_t resource_id, char *buffer, size_t *length);
int sirena_lwm2m_set_integer(uint16_t object_id, uint16_t instance_id,
                             uint16_t resource_id, int64_t value);
int sirena_lwm2m_get_integer(uint16_t object_id, uint16_t instance_id,
                             uint16_t resource_id, int64_t *value);
int sirena_lwm2m_set_boolean(uint16_t object_id, uint16_t instance_id,
                             uint16_t resource_id, bool value);
int sirena_lwm2m_get_boolean(uint16_t object_id, uint16_t instance_id,
                             uint16_t resource_id, bool *value);
int sirena_lwm2m_set_opaque(uint16_t object_id, uint16_t instance_id,
                            uint16_t resource_id, const void *data, size_t length);
int sirena_lwm2m_get_opaque(uint16_t object_id, uint16_t instance_id,
                            uint16_t resource_id, void *buffer, size_t *length);
int sirena_lwm2m_get_opaque_ref(uint16_t object_id, uint16_t instance_id,
                                uint16_t resource_id, const void **data, size_t *length);
int sirena_lwm2m_set_object_link(uint16_t object_id, uint16_t instance_id,
                            uint16_t resource_id, uint16_t linked_object_id,
                            uint16_t linked_instance_id);
int sirena_lwm2m_get_object_link(uint16_t object_id, uint16_t instance_id,
                            uint16_t resource_id, uint16_t *linked_object_id,
                            uint16_t *linked_instance_id);
```

`sirena_lwm2m_get_string()` takes the buffer capacity in `*length` on entry and
returns the character count without the terminating NUL on success. The buffer
always receives a NUL terminator. `sirena_lwm2m_get_opaque()` takes the buffer
capacity in `*length` on entry and returns the stored byte count on success.

`sirena_lwm2m_get_object_link()` reads a two-field link as object and
instance id. An Object Link is four bytes on the wire: two bytes object
id followed by two bytes instance id, big-endian. In text formats it is
written as `ObjID:InstID`.

`sirena_lwm2m_get_opaque_ref()` returns a reference to the storage of an
opaque resource instead of a copy of it. The pointer stays valid until the
resource is written again. The DTLS binding uses it to hand the pre-shared key
credentials of the Security object to the TLS credential subsystem without
copying the key material into a second buffer.

### The thread-safe setter

```c
struct sirena_lwm2m_value {
    enum sirena_lwm2m_value_type type;
    union {
        bool boolean;
        int64_t integer;
        uint64_t unsigned_integer;
        double floating_point;
        struct {
            const char *value;
            size_t length;
        } string;
        struct {
            const void *value;
            size_t length;
        } opaque;
        struct {
            uint16_t object_id;
            uint16_t instance_id;
        } object_link;
    } data;
};

int sirena_lwm2m_set_value(uint16_t object_id, uint16_t instance_id,
                           uint16_t resource_id, const struct sirena_lwm2m_value *value);
```

`sirena_lwm2m_set_value()` writes a value of any type the registry knows. The
type of the value selects the member of the union that carries it. A string
value carries its length in bytes, without the terminating NUL, and an opaque
value carries the length of its bytes.

The call is the entry point for an application thread. It applies the write in
engine context, so the write is serialised with the reads of the engine thread
and with the notification the engine builds from the value. It applies the
write directly when the caller runs in the engine thread, so it never
deadlocks, and when the engine thread does not run yet, which is the case
before the transport starts.

The typed setters above write the resource directly. The application calls
them while it prepares the client, before it starts the transport and the
engine thread runs. While the transport runs, an application thread writes
the values it owns through the thread-safe setter.

The built-in integer resources use a byte width of 8 when read through the typed
API: `sirena_lwm2m_get_integer()` fills an `int64_t` and the server path
returns the same 8 bytes for an integer resource. The LwM2M codec encodes
integers as 8 bytes, which is the width the LwM2M 1.1 and 1.2 specifications
give the Integer type, so the transport binding carries the value without
narrowing it.

The codec reads the width of an incoming integer from the value itself and
accepts 1, 2, 4 or 8 bytes, which are the widths the LwM2M 1.2
specification allows and the widths the servers use. The type of the value
comes from the object model, not from the width of the payload. The client
sends an Integer as 8 bytes and a Float as 8 bytes as well, a binary64, and
it accepts a Float of 4 or 8 bytes on the way in, so the width of the
payload cannot tell the two types apart.

### Two write paths

The application path and the server path reach the same stored value but enforce
different rules.

The **application path** is the typed setters above and the thread-safe
setter `sirena_lwm2m_set_value()`. It writes values the application
owns — device identity and metadata, server account parameters and
credentials — and may write a resource whose server-facing access mode is
read-only, because the server may not write those but the application must be
able to supply them. It dispatches through the registered write callback of the
resource, so custom resources behave the same way.

The **server path** is `sirena_lwm2m_set()` and `sirena_lwm2m_execute()` from
`src/include/sirena/lwm2m/object_registry.h`. It stays access-mode enforcing: a
server write to a read-only resource fails with `-ENOTSUP` and an execute-only
resource is not writable. The transport binding uses this path.

### Resource lookup

`sirena_lwm2m_find_resource()` from
`src/include/sirena/lwm2m/object_registry.h` returns the registered resource of
an object instance together with its value type, its server-facing access mode
and its callbacks. It is the lookup the typed accessors use to reach the
resource that stores a value.

### Instance iteration

```c
typedef int (*sirena_lwm2m_instance_visitor_t)(uint16_t object_id, uint16_t instance_id,
                                               void *user_data);

int sirena_lwm2m_foreach_instance(sirena_lwm2m_instance_visitor_t visitor,
                                  void *user_data);
```

`sirena_lwm2m_foreach_instance()` calls the visitor for every object instance
the registry holds, in the order the instances were created. It stops at the
first error the visitor returns and reports it. It returns `-EINVAL` for a
`NULL` visitor. The transport binding uses it to build the object list of the
registration payload.

### Execute handler

```c
typedef void (*sirena_lwm2m_execute_handler_t)(uint16_t object_id,
                                               uint16_t instance_id,
                                               uint16_t resource_id,
                                               void *user_data);

int sirena_lwm2m_set_execute_handler(sirena_lwm2m_execute_handler_t handler,
                                     void *user_data);
```

The built-in execute-only resources — Device 4 Reboot, Device 12 Reset Error
Code, Server 4 Disable and Server 8 Registration Update Trigger — call the
registered handler. Executing one with no handler registered returns `-ENOTSUP`.

### Direct provisioning

The standard Security object resource slots are shared between security modes:
resource 3 holds the PSK identity in PSK mode and the client certificate in
certificate mode, resource 4 holds the server public key in RPK mode and the
trust anchor (CA) in certificate mode, and resource 5 holds the PSK in PSK
mode and the private key in certificate mode. No separate resource IDs are
introduced for X.509 material.


```c
enum sirena_lwm2m_security_mode {
    SIRENA_LWM2M_SECURITY_MODE_PSK = 0,
    SIRENA_LWM2M_SECURITY_MODE_RPK = 1,
    SIRENA_LWM2M_SECURITY_MODE_CERTIFICATE = 2,
    SIRENA_LWM2M_SECURITY_MODE_NOSEC = 3,
    SIRENA_LWM2M_SECURITY_MODE_CERTIFICATE_EST = 4,
};

struct sirena_lwm2m_provisioning {
    const char *server_uri;
    uint8_t security_mode;
    const void *identity;
    size_t identity_length;
    const void *server_public_key;
    size_t server_public_key_length;
    const void *secret_key;
    size_t secret_key_length;
    uint16_t short_server_id;
    uint32_t lifetime;
    const char *binding;
};

int sirena_lwm2m_provision(const struct sirena_lwm2m_provisioning *provisioning);
```

`sirena_lwm2m_provision()` fills Security (0) instance 0 and Server (1) instance 0.
The short server id written to Security resource 10 and to Server resource 0 is
the same value, so the Security instance pairs with the Server instance. Security
modes 0 to 3 are supported; any other value is rejected with `-EINVAL`. There is
no bootstrap field because bootstrap is excluded from this version, and Security
resource 1 stays `false`.

The provisioning writes through the typed setters, so it belongs to the engine
context as well. The application calls it before it starts the transport, when
the engine thread does not run yet.

## Thread safety

The objects API shares the thread-safety contract of the object registry: it is
not thread-safe. The application calls it while it prepares the client,
before the transport starts and the engine thread does not run yet, and the
engine calls it from the engine thread.

`sirena_lwm2m_set_value()` is the entry point for an application thread. It
applies the write in engine context, so the write is serialised with the reads
of the engine thread and with the notification the engine builds. It never
deadlocks: it applies the write directly when the caller runs in the engine
thread, and when the engine thread does not run yet.

## Storage

All built-in values live in static storage; the module performs no heap
allocation and has no heap use in steady state. The buffer capacities and
the announced LwM2M version come from Kconfig:

| Kconfig symbol | Purpose | Default |
| --- | --- | --- |
| `CONFIG_SIRENA_LWM2M_SERVER_URI_MAX` | LwM2M server URI length | 64 |
| `CONFIG_SIRENA_LWM2M_CREDENTIAL_MAX` | Size of the PSK identity, public key, secret key and optional SMS binding buffers. It is 128 when the DTLS or MQTT binding is enabled; certificate material uses `CONFIG_SIRENA_LWM2M_CERTIFICATE_MAX`. | 32 |
| `CONFIG_SIRENA_LWM2M_CERTIFICATE_MAX` | Size of the client certificate, trust anchor / CA and private key buffers of the Security object. These buffers also carry PSK material, so the size applies in every mode. | 4096 |
| `CONFIG_SIRENA_LWM2M_SERVER_STRING_MAX` | Server-side strings such as the binding | 32 |
| `CONFIG_SIRENA_LWM2M_DEVICE_STRING_MAX` | Device metadata strings | 32 |
| `CONFIG_SIRENA_LWM2M_LWM2M_VERSION` | The LwM2M version the client announces in the registration | 1.2 |

`CONFIG_SIRENA_LWM2M_MAX_RESOURCES_PER_INSTANCE` defaults to 16 and rises to 25
when `CONFIG_SIRENA_LWM2M_OBJECT_SECURITY_OPTIONAL` or
`CONFIG_SIRENA_LWM2M_OBJECT_DEVICE_OPTIONAL` is enabled, because those
configurations need more resources per instance: the Security instance holds 22
resources and the Device instance 19 with their optional sets enabled, the
Server instance 9.

## Error codes

| Code | Meaning |
| --- | --- |
| `-EINVAL` | The typed setter does not match the registered value type, an argument is invalid, or the provisioning security mode is unsupported. |
| `-ENOENT` | The object, instance or resource does not exist. |
| `-ENOMEM` | The value does not fit the configured capacity of the target buffer. |
| `-ENOTSUP` | The operation is not supported for the resource: a server write to a read-only resource, a write to an execute-only resource, an execute with no handler registered, or a value of a type the registry does not store. |

## Tests

```sh
npm run test:objects
npm run test:objects-optional
```

`npm run test:objects` builds the default configuration, where the optional
resources are absent. `npm run test:objects-optional` builds the same test
sources with the optional-resource symbols enabled, where they are present.

The suite asserts the registered value type and the server-facing access mode
of every resource against the OMNA registry tables, the exact resource count of
each object, and that the resources excluded from this version stay
unregistered.
