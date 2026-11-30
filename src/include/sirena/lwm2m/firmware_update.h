#ifndef SIRENA_LWM2M_FIRMWARE_UPDATE_H
#define SIRENA_LWM2M_FIRMWARE_UPDATE_H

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
 * Default n, depends on SIRENA_LWM2M_TRANSPORT_COAP || SIRENA_LWM2M_TRANSPORT_DTLS.
 * The module is compiled and the object is registered only when it is enabled.
 * The object belongs to the CoAP and DTLS bindings; the MQTT registration
 * payload never advertises it.
 */

/**
 * Firmware Update State values (resource 3, read only).
 * UPDATING belongs to the installation flow, which arrives with the outcome
 * reporting; the module asks the application to install and does not track it.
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
 * complete: fires when the package has been received in full. The module serves
 *        a package in a single write, so the callback fires at the end of that
 *        write.
 * install: fires when the server executes the Update resource and asks the
 *          application to install.
 *
 * A NULL callback is allowed and simply skipped.
 */
struct sirena_lwm2m_firmware_update_callbacks {
    void (*begin)(size_t total_size, void *user_data);
    void (*chunk)(const void *data, size_t length, void *user_data);
    void (*complete)(void *user_data);
    void (*install)(void *user_data);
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
 * resource. The module does not call the application back: there is no echo.
 */
int sirena_lwm2m_firmware_update_report_result(enum sirena_lwm2m_firmware_update_result result);

/**
 * Multi-block transfer API driven by the CoAP endpoint. The module never
 * stores the image: it hands every block to the application as it arrives.
 *
 * transfer_start moves the state to DOWNLOADING and fires begin with the
 * total size.
 * transfer_block fires chunk with the bytes of one block.
 * transfer_end fires complete and moves the state to DOWNLOADED.
 *
 * A single-message write of resource 0 is start -> block (more = false)
 * -> end.
 */
int sirena_lwm2m_firmware_update_transfer_start(size_t total_size);
int sirena_lwm2m_firmware_update_transfer_block(const void *data, size_t length, bool more);
int sirena_lwm2m_firmware_update_transfer_end(void);

#endif

