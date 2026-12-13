#ifndef SIRENA_LWM2M_FIRMWARE_UPDATE_H
#define SIRENA_LWM2M_FIRMWARE_UPDATE_H

#include <stdbool.h>
#include <sirena/lwm2m/object_registry.h>
#include <stddef.h>
#include <stdint.h>

#define SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID 5U
#define SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE 0U
#define SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_URI_RESOURCE 1U
#define SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE 2U
#define SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE 3U
#define SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE 5U
#define SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_NAME_RESOURCE 6U
#define SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_VERSION_RESOURCE 7U
#define SIRENA_LWM2M_FIRMWARE_UPDATE_DELIVERY_METHOD_RESOURCE 9U

/**
 * Kconfig symbol: SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL
 *
 * Default n, depends on SIRENA_LWM2M_TRANSPORT_COAP || SIRENA_LWM2M_TRANSPORT_DTLS ||
 * SIRENA_LWM2M_TRANSPORT_COAP_TCP or SIRENA_LWM2M_TRANSPORT_COAP_TLS.
 * The module is compiled and the object is registered only when it is enabled.
 * The object belongs to the CoAP, DTLS, CoAP/TCP and CoAP/TLS bindings; the MQTT registration
 * payload never advertises it.
 */

/**
 * Firmware Update State values (resource 3, read only).
 */
enum sirena_lwm2m_firmware_update_state {
    SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE = 0,
    SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADING = 1,
    SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADED = 2,
    SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_UPDATING = 3,
};

/**
 * Firmware Update Result values (resource 5, read only).
 * 0 no error / initial, 1 not enough storage space, 2 out of memory,
 * 3 invalid package type, 4 invalid signature, 5 invalid package,
 * 6 unsupported protocol, 7 invalid version, 8 firmware update not supported,
 * 9 invalid URI, 10 firmware not installed, 11 invalid state.
 */
enum sirena_lwm2m_firmware_update_result {
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE = 0,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE = 1,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_OUT_OF_MEMORY = 2,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE_TYPE = 3,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_SIGNATURE = 4,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE = 5,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_UNSUPPORTED_PROTOCOL = 6,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_VERSION = 7,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED = 8,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_URI = 9,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_INSTALLED = 10,
    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_STATE = 11,
};

/**
 * Firmware Update Delivery Method values (resource 9, read only).
 */
enum sirena_lwm2m_firmware_update_delivery_method {
    SIRENA_LWM2M_FIRMWARE_UPDATE_DELIVERY_METHOD_PUSH = 1,
};

/**
 * Callback contract. The module never installs firmware, never writes flash and
 * never reboots; the application owns all of that.
 *
 * begin: fires when the server starts writing the package resource and carries
 *        the size of the package.
 * chunk: carries the bytes of one piece of the package. The buffer is only valid
 *        for the duration of the callback (it points into the CoAP payload, the
 *        application must copy what it needs).
 * complete: fires when the package has been received in full.
 * install: fires when the server executes the Update resource and asks the
 *          application to install the package named name with version version.
 *          name and version are the values stored through
 *          sirena_lwm2m_firmware_update_set_package_info; both are empty strings
 *          when the application never supplied any. The callback returns true
 *          when the application accepts the installation and false when it
 *          refuses it.
 * fail: fires whenever a transfer is aborted (size cap exceeded, truncated or
 *       otherwise broken transfer). Its result argument reports the cause:
 *       SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE for a size cap
 *       violation, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE for a
 *       truncated transfer. A transfer aborted through fail returns the module
 *       to idle and sets the Update Result resource accordingly. The callback
 *       can fire without a preceding begin, when the transfer is refused
 *       before it starts.
 *
 * The execute of the Update resource is accepted only while the State is
 * DOWNLOADED; otherwise the protocol layer answers 4.05 Method Not Allowed
 * (-ENOTSUP) and the Update Result resource is left untouched, so a result the
 * server has not read yet is not overwritten. On acceptance the State moves to
 * UPDATING and install is invoked. The application then owns the outcome: it
 * must call sirena_lwm2m_firmware_update_report_result() exactly once, which
 * stores the result and returns the State to idle. A refusal (false) is
 * treated as a failed installation: the module stores
 * SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED (8) and returns the State
 * to idle, unless the application has already reported an outcome of its own
 * from inside the install callback. When no install callback is registered the
 * installation fails the same way.
 *
 * A NULL callback is allowed and simply skipped.
 */
struct sirena_lwm2m_firmware_update_callbacks {
    void (*begin)(size_t total_size, void *user_data);
    void (*chunk)(const void *data, size_t length, void *user_data);
    void (*complete)(void *user_data);
    bool (*install)(const char *name, const char *version, void *user_data);
    void (*fail)(enum sirena_lwm2m_firmware_update_result result, void *user_data);
};

/**
 * Called by sirena_lwm2m_objects_init(). Resets the module state, so the
 * application must not call it.
 */
int sirena_lwm2m_firmware_update_init(void);

/**
 * Hands the callbacks and the user data to the module. The module stores the
 * pointer, so the caller keeps the struct alive.
 */
int sirena_lwm2m_firmware_update_register(const struct sirena_lwm2m_firmware_update_callbacks *callbacks,
                                          void *user_data);

/**
 * The application supplies the package name and version it stored.
 */
int sirena_lwm2m_firmware_update_set_package_info(const char *name, const char *version);

/**
 * The application reports the outcome; the module records it in the Update Result
 * resource and returns the state to idle. A report that arrives while no
 * installation is running (the state is not UPDATING) is refused and returns
 * -EINVAL.
 *
 * The module does not lock its state. The application calls this function
 * either from inside the install callback or after it returned, and never
 * while a package transfer is running.
 */
int sirena_lwm2m_firmware_update_report_result(enum sirena_lwm2m_firmware_update_result result);

/**
 * Resets the state machine to idle and clears the Update Result resource, so
 * that an abandoned package cannot be installed later. A transfer that is in
 * flight is abandoned: the application is told through the fail callback, and
 * the Update Result resource reads invalid package. The server triggers the
 * reset with an empty write of the package resource.
 */
int sirena_lwm2m_firmware_update_reset(void);

/**
 * Aborts a transfer that is in flight: fires the fail callback once, returns
 * the state to idle and clears the transfer bookkeeping. A completed package
 * and its Update Result are left untouched. Does nothing when no transfer is
 * in flight.
 */
int sirena_lwm2m_firmware_update_abort_transfer(void);

/**
 * Multi-block transfer API driven by the CoAP endpoint. The module never
 * stores the image: it hands every block to the application as it arrives.
 *
 * transfer_start moves the state to DOWNLOADING and fires begin with the
 * total size. A total size of zero means that the server did not announce
 * one, and the client cannot tell a truncated package from a complete one in
 * that case. It returns -EBUSY when a transfer is already in flight,
 * -ENOSPC when the announced size crosses CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX.
 * transfer_block fires chunk with the bytes of one block and returns -ENOSPC when the
 * running total crosses the cap, -EINVAL when no transfer is in flight.
 * transfer_end fires complete and moves the state to DOWNLOADED; it returns
 * -EINVAL (and reports an invalid package failure) when the received bytes do
 * not match the announced size.
 *
 * Every aborted transfer resets the module to idle, sets the Update Result
 * resource and notifies the application through the fail callback exactly
 * once. A transfer is in flight from transfer_start until transfer_end or a
 * failure, so transfers after a completed one remain possible.
 *
 * A single-message write of resource 0 is start -> block (more = false)
 * -> end.
 *
 * Size cap: CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX (default 4096).
 */
int sirena_lwm2m_firmware_update_transfer_start(size_t total_size);
int sirena_lwm2m_firmware_update_transfer_block(const void *data, size_t length);
int sirena_lwm2m_firmware_update_transfer_end(void);

#endif
