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

struct sirena_lwm2m_firmware_update_callbacks {
    void (*begin)(size_t total_size, void *user_data);
    void (*chunk)(const void *data, size_t length, void *user_data);
    void (*complete)(void *user_data);
    void (*install)(void *user_data);
    void (*report)(int result, void *user_data);
};

int sirena_lwm2m_firmware_update_init(void);

int sirena_lwm2m_firmware_update_register(const struct sirena_lwm2m_firmware_update_callbacks *callbacks,
                                          void *user_data);
int sirena_lwm2m_firmware_update_set_callbacks(const struct sirena_lwm2m_firmware_update_callbacks *callbacks,
                                              void *user_data);

int sirena_lwm2m_firmware_update_set_package_info(const char *name, const char *version);
int sirena_lwm2m_firmware_update_set_package_name(const char *name);
int sirena_lwm2m_firmware_update_set_package_version(const char *version);
int sirena_lwm2m_firmware_update_set_package_metadata(const char *name, const char *version);

int sirena_lwm2m_firmware_update_report_result(int result);
int sirena_lwm2m_firmware_update_set_result(int result);
int sirena_lwm2m_firmware_update_report_outcome(int result);

#endif
