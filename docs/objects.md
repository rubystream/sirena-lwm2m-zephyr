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
resource 1 is the bootstrap flag of the account: it reads `false` for a
management account and `true` for the account that reaches a bootstrap server.
The management interface keeps it read-only. Two paths set it: the
provisioning of an account sets the flag of the instance it writes, and the
bootstrap write of the server clears the flag of the instance it writes.

Resources registered only when the matching Kconfig symbol is enabled:

| Kconfig symbol | Object | Resources |
| --- | --- | --- |
| `CONFIG_SIRENA_LWM2M_OBJECT_SECURITY_OPTIONAL` | Security (0) | 6, 7, 8, 9, 11, 12, 13, 14, 15, 17, 22, 23, 24, 26, 28, 29, 30 |
| `CONFIG_SIRENA_LWM2M_OBJECT_SERVER_OPTIONAL` | Server (1) | 2, 3, 4, 5 |
| `CONFIG_SIRENA_LWM2M_OBJECT_DEVICE_OPTIONAL` | Device (3) | 5, 9, 10, 12, 13, 14, 15, 20, 21 |
| `CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL` | Firmware Update (5) | 0, 1, 2, 3, 5, 6, 7, 9 — see [Firmware Update object](#firmware-update-object-5) |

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
int sirena_lwm2m_provision_instance(const struct sirena_lwm2m_provisioning *provisioning,
                                   uint16_t instance_id, bool bootstrap);
int sirena_lwm2m_erase_account(uint16_t security_instance);
```

`sirena_lwm2m_provision()` fills Security (0) instance 0 and Server (1) instance 0.
The short server id written to Security resource 10 and to Server resource 0 is
the same value, so the Security instance pairs with the Server instance. Security
modes 0 to 3 are supported; any other value is rejected with `-EINVAL`.

The provisioning writes through the typed setters, so it belongs to the engine
context as well. The application calls it before it starts the transport, when
the engine thread does not run yet.

## The bootstrap call

The public call of the bootstrap interface lives in
`sirena/lwm2m/bootstrap.h`:

```c
struct sirena_lwm2m_bootstrap_result {
    enum sirena_lwm2m_status status;
    uint16_t security_instance;
    uint16_t server_instance;
    size_t skipped;
};

int sirena_lwm2m_bootstrap(struct sirena_lwm2m_bootstrap_result *result);
```

`sirena_lwm2m_bootstrap()` starts the client-initiated bootstrap and blocks
until the sequence ends. It returns zero when the sequence completed and the
module registered with the account it produced, and a negative error code
otherwise. The result carries the status of the sequence, the security instance
and the server instance of the account the bootstrap produced, and the number of
resources the write of the server skipped. The steps of the sequence and the
status codes of every step are in the
[protocol guide](protocol.md#the-bootstrap-sequence), the contract of the
application around the call is below.

The call is available only in a build with `CONFIG_SIRENA_LWM2M_BOOTSTRAP` set;
the header declares it only there. It runs on the engine thread, so the
application calls it like every other transport operation.

## The account store and the bootstrap contract

The account store holds the accounts of the device in named instances. The
Security (0) object and the Server (1) object have more than one instance each;
`CONFIG_SIRENA_LWM2M_SECURITY_INSTANCES` and `CONFIG_SIRENA_LWM2M_SERVER_INSTANCES`
bound how many, two each by default. The storage is static: the module keeps no
heap and no file of its own, and it never persists an account.

`sirena_lwm2m_provision_instance()` writes an account into the named instance
and marks it with the bootstrap flag:

- **the bootstrap flag** is Security resource 1. It is `true` for the account
  the device uses to reach a bootstrap server and `false` for every other
  account. The module picks the bootstrap account by that flag.
- `sirena_lwm2m_provision()` is the shorthand for the first instance with the
  bootstrap flag `false`.
- the provisioning makes the account it wrote the account the client uses, so a
  restored account is the account the device registers with.

After a bootstrap the module selects the management account: the security
instance whose bootstrap flag is `false` and that has a server instance with the
same number. Nothing is hard-wired to an instance number.

**The contract of the application.**

1. The application provisions a bootstrap account with
   `sirena_lwm2m_provision_instance()` and the bootstrap flag `true`, in the
   instance it wants to use for it.
2. The application calls `sirena_lwm2m_bootstrap()` of
   `sirena/lwm2m/bootstrap.h`. The module sends the bootstrap request, answers
   the steps of the server, selects the management account and registers with it.
3. The result of the bootstrap carries the security instance and the server
   instance of the account it produced, and the number of resources the write
   skipped. **These two instance numbers and the material of the account are
   what the application persists.** The module holds nothing.
4. The application restores a persisted account with
   `sirena_lwm2m_provision_instance()` into the instance it read it from, with
   the bootstrap flag `false`. It then registers with it, without a bootstrap.
5. The application calls `sirena_lwm2m_erase_account()` on the bootstrap
   instance **once it has persisted what it needs**, when the account the
   bootstrap produced lives in another instance. A bootstrap server that
   writes into the instance of the bootstrap account replaces it, which
   LwM2M 1.2 allows the bootstrap server to do, and there is nothing left to
   erase: the application compares the instance numbers of the result with the
   instance of the bootstrap account to tell the two cases apart. The call
   empties the instance: it removes the credential material — the identity
   (resource 3), the trust anchor or the server public key (resource 4) and the
   secret key or the private key (resource 5) — it clears the server URI
   (resource 0) and it clears the bootstrap flag (resource 1), so the instance
   is no longer the bootstrap account and it holds nothing that could
   authenticate. The application remembers the instance number itself.

**The constraints.**

- The module never erases an account on its own. A silent destruction could
  race with the persistence of the application, and the module holds no storage
  of its own.
- A failed bootstrap leaves the bootstrap account untouched, so the application
  can retry with it. The retries inside one bootstrap call are bounded by
  `CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_COUNT`.
- An erased account cannot authenticate anywhere: the credential loader refuses
  material of length zero with `-ENOENT`, and the management account selection
  skips an instance that carries no server URI.
- A device that bootstraps again needs a fresh bootstrap account, because the
  old one is inert after the erase. The application provisions it in another
  instance, which needs room in
  `CONFIG_SIRENA_LWM2M_SECURITY_INSTANCES`.
- The bootstrap account survives the delete of the bootstrap sequence: LwM2M
  1.2 keeps the bootstrap server account and the device object out of every
  delete, so the module refuses the delete of the instance of the account and
  keeps it when the delete names the whole security object.
- The bootstrap is compiled out unless `CONFIG_SIRENA_LWM2M_BOOTSTRAP` is set;
  a build without it carries none of the bootstrap code. The account store and
  the instance-aware provisioning stay in every build, because the restore path
  needs them.

## Firmware Update object (5)

The Firmware Update object (OMNA id 5) is opt-in. It is compiled and
registered only when `CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL` is
enabled, which requires a CoAP-style transport
(`CONFIG_SIRENA_LWM2M_TRANSPORT_COAP`,
`CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS`,
`CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TCP` or
`CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TLS`). The object belongs to the CoAP,
DTLS, CoAP/TCP and CoAP/TLS bindings: the MQTT registration payload never
advertises it. The public
header is
`src/include/sirena/lwm2m/firmware_update.h` and the implementation is
`src/lib/sirena_lwm2m_firmware_update.c`.

The module is transport grade: it carries the protocol, the resources and the
state machine, and it owns no image, no flash and no reboot. The client never
reboots on its own: the reboot stays the decision of the server through the
Device 4 Reboot resource.

### Delivery

The delivery is push only: the server writes the package to resource 0.
There is no pull mode and no HTTP fetcher. The Package URI (resource 1) is
stored and read back, never fetched, and the Delivery Method (resource 9)
reads `1` (push only).

### Resources

Registered when `CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL` is
enabled, all on instance 0:

| Resource | Name | Type | Access |
| --- | --- | --- | --- |
| 0 | Package | Opaque | W |
| 1 | Package URI | String | RW |
| 2 | Update | None | execute |
| 3 | State | Integer | R |
| 5 | Result | Integer | R |
| 6 | Package Name | String | R |
| 7 | Package Version | String | R |
| 9 | Delivery Method | Integer | R (push only) |

### OMNA values

State (resource 3): `0` `IDLE`, `1` `DOWNLOADING`, `2` `DOWNLOADED`, `3`
`UPDATING`.

Result (resource 5): `0` no error / initial, `1` not enough storage space,
`2` out of memory, `3` invalid package type, `4` invalid signature,
`5` invalid package, `6` unsupported protocol, `7` invalid version,
`8` firmware update not supported, `9` invalid URI, `10` firmware not
installed, `11` invalid state.

Delivery Method (resource 9): `1` push only.

### Application contract

The application hands the callbacks to the module once, through
`sirena_lwm2m_firmware_update_register()`. The module stores the pointer, so
the caller keeps the struct alive. A `NULL` callback is allowed and simply
skipped.

```c
struct sirena_lwm2m_firmware_update_callbacks {
    void (*begin)(size_t total_size, void *user_data);
    void (*chunk)(const void *data, size_t length, void *user_data);
    void (*complete)(void *user_data);
    bool (*install)(const char *name, const char *version, void *user_data);
    void (*fail)(enum sirena_lwm2m_firmware_update_result result,
                 void *user_data);
};

int sirena_lwm2m_firmware_update_register(
    const struct sirena_lwm2m_firmware_update_callbacks *callbacks,
    void *user_data);
```

- `begin`: fires when the server starts writing the package resource and
  carries the size of the package. A total size of zero means the server did
  not announce one, so the client cannot tell a truncated package from a
  complete one in that case.
- `chunk`: carries the bytes of one piece of the package. The buffer points
  into the CoAP payload and is only valid for the duration of the callback; the
  application must copy what it needs.
- `complete`: fires when the package has been received in full.
- `install`: fires when the server executes the Update resource and asks the
  application to install the package named `name` with version `version`. Both
  are empty strings when the application never supplied any. It returns `true`
  when the application accepts the installation and `false` when it refuses.
- `fail`: fires when a transfer is aborted, that is when the size cap is
  exceeded, when the received bytes do not match the announced size, or when
  the server resets an open transfer with an empty write. Its `result`
  argument reports the cause:
  `SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE` for a size cap
  violation and `SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE` for a
  truncated transfer. It can fire without a preceding `begin`, when the
  transfer is refused before it starts. A block that the client refuses — a
  block that does not continue the transfer or a block that is larger than the
  effective block size limit — does not abort the transfer: the client
  answers the server and the transfer stays open, so the server can continue
  it with the next block.

The application supplies the package name and version it stored:

```c
int sirena_lwm2m_firmware_update_set_package_info(const char *name,
                                                  const char *version);
```

The application reports the outcome of an installation:

```c
int sirena_lwm2m_firmware_update_report_result(
    enum sirena_lwm2m_firmware_update_result result);
```

A report is accepted only while the state is `UPDATING`; otherwise it returns
`-EINVAL`. The module does not lock its state: the application calls this
function either from inside the `install` callback or after it returns, and
never while a package transfer is running.

The application resets the state machine when a package is abandoned:

```c
int sirena_lwm2m_firmware_update_reset(void);
```

The package name, the package version and the package URI are bounded by
their Kconfig symbols; a longer string is refused with `-ENOMEM`.

Resetting returns the state to idle and clears the Update Result resource, so
that an abandoned package cannot be installed later. A transfer in flight is
abandoned: the application is told through the `fail` callback and the Update
Result resource reads invalid package. The server triggers the reset with an
empty write of the package resource.

The execute of the Update resource is accepted only while the state is
`DOWNLOADED`; otherwise the protocol layer answers `4.05 Method Not Allowed`
(`-ENOTSUP`) and the Update Result resource is left untouched, so a result
the server has not read yet is not overwritten. On acceptance the state moves
to `UPDATING` and `install` is invoked. The application then owns the outcome
and must call `sirena_lwm2m_firmware_update_report_result()` exactly once. A
refusal (`false`) is treated as a failed installation: the module stores
`SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED` (8) and returns the state
to idle, unless the application has already reported an outcome of its own from
inside the `install` callback. When no `install` callback is registered the
installation fails the same way.

### Flow of an update

The state machine is `IDLE -> DOWNLOADING -> DOWNLOADED -> UPDATING -> IDLE`.
A failure returns the state to idle with a result code. An empty write of the
package resource resets the state machine to idle: it clears the result, or
reports the invalid package when it abandons a transfer that was in flight.

1. The server reads the State resource and gets the state `IDLE`.
2. The server writes the package to resource 0.
3. The state moves to `DOWNLOADING` (`1`) while the transfer runs, and the
   module notifies the application through `begin` and `chunk`.
4. When the package has been received in full the state moves to
   `DOWNLOADED` (`2`) and the module calls `complete`.
5. The server executes resource 2 (Update). The state moves to `UPDATING`
   (`3`) and the module calls `install` with the stored package name and
   version.
6. The application validates and installs, then calls
   `sirena_lwm2m_firmware_update_report_result()`; the state returns to
   `IDLE` (`0`) and the result is stored.
7. The server reads the result and the state back.

The module never publishes the State itself. An application that wants the
server to see the transitions publishes them with
`sirena_lwm2m_notify_resource()` from the thread that handles the request, so
that the server sees a transition while it runs.

### Bounds, limits and block-wise reception

- One transfer is in flight at a time. `transfer_start` returns `-EBUSY`
  when a transfer is already in flight.
- The size cap `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX` (default
  `4096`) bounds the total number of bytes the client accepts in one transfer.
  A transfer whose announced size or whose running total crosses this limit is
  aborted, the state returns to idle and the result is set to not enough space.
  The client answers the server with `4.13 Request Entity Too Large` when the
  cap is crossed in a block and with `4.00 Bad Request` when it is crossed in
  a single message.
- A total size of zero means the server did not announce one; the client then
  cannot tell a truncated package from a complete one. The announced size
  arrives in the CoAP Size1 option of the first block.
- `transfer_end` returns `-EINVAL` and reports an invalid package failure when
  the received bytes do not match the announced size. The client answers the
  server with `4.00 Bad Request`.
- The block size `CONFIG_SIRENA_LWM2M_COAP_BLOCK_SIZE` (default `64`) is
  bounded by the CoAP message buffer. The effective size is the configured
  value rounded down to a valid CoAP block size, a power of two from 16 to
  1024, and capped at half of `CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX`, so that
  a block plus the CoAP header always fits the message buffer. A larger block
  is refused with an error response instead of being silently dropped.
- A package that fits into one message needs no block: the server writes it
  in a single request. Over CoAP/UDP such a write is bounded by the CoAP
  message buffer, `CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX`, which reaches 2048
  bytes at most. A larger package arrives block-wise over that binding, and
  the size cap bounds the sum of the blocks.
- Over CoAP/UDP and CoAP/DTLS the block-wise reception lives in the CoAP
  endpoint, `src/lib/sirena_lwm2m_coap_endpoint.c`. Over
  CoAP/TCP and CoAP/TLS the transfer state lives in the transport-neutral
  endpoint, `src/lib/sirena_lwm2m_endpoint.c`, and the binding speaks the RFC
  7959 block-wise transfer in both directions: the upload of a package in
  blocks and the answer of a read in blocks. The protocol core stays
  transport neutral and knows nothing of blocks. See
  [Transport Bindings](transport.md).

### The contract over a TCP binding

Over CoAP/TCP and CoAP/TLS the application sees the same callbacks as over
the datagram path: `begin` carries the size of the package, `chunk` carries
the bytes of every piece of it and `complete` fires when the last piece
arrived. What differs is the shape of the pieces: over a datagram binding
they are the CoAP blocks of the RFC 7959 transfer, over a TCP binding they
are the blocks of the transfer when the peer writes it block-wise and the
chunks of the frame when the peer writes it in one frame, the effective block
size of the binding. The size limit
`CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX` applies the same way,
and a package that crosses it is refused before the first chunk reaches the
application; the datagram path answers that refusal with `4.00 Bad Request`
in a single message and with `4.13 Request Entity Too Large` in a block, the
TCP path answers it with `4.13 Request Entity Too Large`. A transfer that
stalls or whose connection is cut off ends with a failure: the application is
told once through the fail callback, the state returns to idle and the
abandoned package cannot be installed later.

A peer that writes the package in blocks over a TCP transport gets one chunk
per block: the block is acknowledged with `2.31 Continue` and the Block1
option echoed back, and the last block is answered with `2.04 Changed`. A
block-wise write is accepted only on the package resource `/5/0/0`; a write
with a block to another resource is refused with `4.05 Method Not Allowed`. A
block that does not continue the transfer is refused with `4.00 Bad Request`
and the state of the transfer returns to idle. A block larger than the
effective limit is refused with `4.13 Request Entity Too Large` and the
answer carries the size the client accepts, so that the peer can retry that
block; the transfer stays alive until the peer completes it or the
connection is lost. A read that asks for the answer in blocks with a
Block2 option is answered with the block that was asked for and with the
Block2 option of that block; the peer reassembles the answer from the blocks.

### What the support does not cover

- No pull mode and no HTTP fetcher. The Package URI is stored and read back
  only.
- No firmware over MQTT. The Firmware Update object belongs to the CoAP, DTLS,
  CoAP/TCP and CoAP/TLS bindings and the MQTT registration payload never advertises it.
  The MQTT binding has no block-wise transfer of large payloads at all.
- No flash access in the module, no image storage and no reboot. The
  application owns the bytes, the storage, the validation, the installation and
  the restart.

### Configuration

The Firmware Update buffers and limits come from Kconfig as well; the
[Storage](#storage) table of this guide lists them with their defaults. The
package URI, name and version are bounded by
`CONFIG_SIRENA_LWM2M_PROTOCOL_VALUE_MAX`, the size cap runs from 1 to
65536 bytes, and the block size runs from 16 to
`CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX`.

`sirena_lwm2m_firmware_update_init()` is called by
`sirena_lwm2m_objects_init()`. It resets the module state, so the application
must not call it.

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
| `CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL` | Enables the Firmware Update object (5) and its registration. It depends on `CONFIG_SIRENA_LWM2M_TRANSPORT_COAP`, `CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS`, `CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TCP` or `CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TLS`. | `n` |
| `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_URI_MAX` | Buffer that holds the stored package URI | 32 |
| `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_NAME_MAX` | Buffer that holds the package name the application supplies | 32 |
| `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_VERSION_MAX` | Buffer that holds the package version the application supplies | 32 |
| `CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX` | Total bytes accepted in one firmware package transfer | 4096 |
| `CONFIG_SIRENA_LWM2M_COAP_BLOCK_SIZE` | CoAP block size in bytes for firmware package reception | 64 |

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
