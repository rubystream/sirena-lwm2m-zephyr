#include <sirena/lwm2m/firmware_update.h>
#include <sirena/lwm2m/object_registry.h>
#include <zephyr/sys/util.h>
#include <string.h>
#include <errno.h>

static char package_uri[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_URI_MAX + 1U];
static size_t package_uri_length;
static char package_name[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_NAME_MAX + 1U];
static size_t package_name_length;
static char package_version[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_VERSION_MAX + 1U];
static size_t package_version_length;

static int64_t firmware_state;
static int64_t firmware_result = 0;
static const struct sirena_lwm2m_firmware_update_callbacks *callbacks;
static void *callback_user_data;

static int package_write(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                          void *user_data, const void *buffer, size_t length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;

    firmware_state = 1;
    if (callbacks != NULL && callbacks->begin != NULL) {
        callbacks->begin(length, callback_user_data);
    }
    if (callbacks != NULL && callbacks->chunk != NULL) {
        callbacks->chunk(buffer, length, callback_user_data);
    }
    if (callbacks != NULL && callbacks->complete != NULL) {
        callbacks->complete(callback_user_data);
    }
    firmware_state = 2;
    return 0;
}

static int string_read_buffer(const char *data, size_t length, void *buffer, size_t *out_length)
{
    size_t capacity = (out_length != NULL) ? *out_length : 0U;

    if (buffer == NULL) {
        return -EINVAL;
    }
    if (capacity < length) {
        return -ENOMEM;
    }
    if (length > 0U) {
        memcpy(buffer, data, length);
    }
    if (out_length != NULL) {
        *out_length = length;
    }
    return 0;
}

static int uri_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                    void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return string_read_buffer(package_uri, package_uri_length, buffer, length);
}

static int uri_write(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                     void *user_data, const void *buffer, size_t length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;

    if (length > CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_URI_MAX) {
        return -ENOMEM;
    }
    if (length > 0U && buffer == NULL) {
        return -EINVAL;
    }
    memcpy(package_uri, buffer, length);
    package_uri[length] = '\0';
    package_uri_length = length;
    return 0;
}

static int integer_read(int64_t value, void *buffer, size_t *length)
{
    size_t capacity = (length != NULL) ? *length : 0U;

    if (buffer == NULL || capacity < sizeof(value)) {
        return -ENOMEM;
    }
    memcpy(buffer, &value, sizeof(value));
    if (length != NULL) {
        *length = sizeof(value);
    }
    return 0;
}

static int state_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                      void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return integer_read(firmware_state, buffer, length);
}

static int result_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                      void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return integer_read(firmware_result, buffer, length);
}

static int name_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                     void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return string_read_buffer(package_name, package_name_length, buffer, length);
}

static int version_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                        void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return string_read_buffer(package_version, package_version_length, buffer, length);
}

static int delivery_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                        void *user_data, void *buffer, size_t *length)
{
    int64_t value = 1;

    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return integer_read(value, buffer, length);
}

static int execute_update(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                          void *user_data, const void *args, size_t args_length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    (void)args;
    (void)args_length;

    if (callbacks != NULL && callbacks->install != NULL) {
        callbacks->install(callback_user_data);
    }
    return 0;
}

int sirena_lwm2m_firmware_update_init(void)
{
    int rc;

    rc = sirena_lwm2m_register_object(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, false);
    if (rc != 0) {
        return rc;
    }

    rc = sirena_lwm2m_create_instance(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U, NULL);
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE,
                                    SIRENA_LWM2M_VALUE_OPAQUE,
                                    SIRENA_LWM2M_OP_WRITE, false,
                                    NULL, package_write, NULL, NULL);

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_URI_RESOURCE,
                                    SIRENA_LWM2M_VALUE_STRING,
                                    SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE, false,
                                    uri_read, uri_write, NULL, NULL);

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE,
                                    SIRENA_LWM2M_VALUE_NONE,
                                    SIRENA_LWM2M_OP_EXEC, false,
                                    NULL, NULL, execute_update, NULL);

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE,
                                    SIRENA_LWM2M_VALUE_INTEGER,
                                    SIRENA_LWM2M_OP_READ, false,
                                    state_read, NULL, NULL, NULL);

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE,
                                    SIRENA_LWM2M_VALUE_INTEGER,
                                    SIRENA_LWM2M_OP_READ, false,
                                    result_read, NULL, NULL, NULL);

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_NAME_RESOURCE,
                                    SIRENA_LWM2M_VALUE_STRING,
                                    SIRENA_LWM2M_OP_READ, false,
                                    name_read, NULL, NULL, NULL);

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_VERSION_RESOURCE,
                                    SIRENA_LWM2M_VALUE_STRING,
                                    SIRENA_LWM2M_OP_READ, false,
                                    version_read, NULL, NULL, NULL);

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_DELIVERY_METHOD_RESOURCE,
                                    SIRENA_LWM2M_VALUE_INTEGER,
                                    SIRENA_LWM2M_OP_READ, false,
                                    delivery_read, NULL, NULL, NULL);

    return 0;
}

int sirena_lwm2m_firmware_update_register(const struct sirena_lwm2m_firmware_update_callbacks *cbs,
                                          void *user_data)
{
    callbacks = cbs;
    callback_user_data = user_data;
    return 0;
}

int sirena_lwm2m_firmware_update_set_callbacks(const struct sirena_lwm2m_firmware_update_callbacks *cbs,
                                            void *user_data)
{
    return sirena_lwm2m_firmware_update_register(cbs, user_data);
}

static int set_package_name_value(const char *name)
{
    size_t length;

    if (name == NULL) {
        package_name[0] = '\0';
        package_name_length = 0U;
        return 0;
    }
    length = strlen(name);
    if (length > CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_NAME_MAX) {
        return -ENOMEM;
    }
    memcpy(package_name, name, length);
    package_name[length] = '\0';
    package_name_length = length;
    return 0;
}

static int set_package_version_value(const char *version)
{
    size_t length;

    if (version == NULL) {
        package_version[0] = '\0';
        package_version_length = 0U;
        return 0;
    }
    length = strlen(version);
    if (length > CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_VERSION_MAX) {
        return -ENOMEM;
    }
    memcpy(package_version, version, length);
    package_version[length] = '\0';
    package_version_length = length;
    return 0;
}

int sirena_lwm2m_firmware_update_set_package_info(const char *name, const char *version)
{
    int rc;

    rc = set_package_name_value(name);
    if (rc != 0) {
        return rc;
    }
    return set_package_version_value(version);
}

int sirena_lwm2m_firmware_update_set_package_name(const char *name)
{
    return set_package_name_value(name);
}

int sirena_lwm2m_firmware_update_set_package_version(const char *version)
{
    return set_package_version_value(version);
}

int sirena_lwm2m_firmware_update_set_package_metadata(const char *name, const char *version)
{
    return sirena_lwm2m_firmware_update_set_package_info(name, version);
}

int sirena_lwm2m_firmware_update_report_result(int result)
{
    firmware_result = result;
    if (callbacks != NULL && callbacks->report != NULL) {
        callbacks->report(result, callback_user_data);
    }
    return 0;
}

int sirena_lwm2m_firmware_update_set_result(int result)
{
    return sirena_lwm2m_firmware_update_report_result(result);
}

int sirena_lwm2m_firmware_update_report_outcome(int result)
{
    return sirena_lwm2m_firmware_update_report_result(result);
}
