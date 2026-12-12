#include <sirena/lwm2m/firmware_update.h>
#include <sirena/lwm2m/object_registry.h>
#include <zephyr/sys/util.h>
#include <string.h>
#include <errno.h>
#include <stdbool.h>

struct sirena_lwm2m_firmware_update_package {
    char uri[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_URI_MAX + 1U];
    size_t uri_length;
    char name[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_NAME_MAX + 1U];
    size_t name_length;
    char version[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_VERSION_MAX + 1U];
    size_t version_length;
};

#define HAS_CB(member) ((callbacks) != NULL && (callbacks)->member != NULL)

static struct sirena_lwm2m_firmware_update_package package;
static enum sirena_lwm2m_firmware_update_state firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE;
static enum sirena_lwm2m_firmware_update_result firmware_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
static const struct sirena_lwm2m_firmware_update_callbacks *callbacks;
static void *callback_user_data;
static size_t firmware_transfer_received_bytes;
static size_t firmware_transfer_total_size;
static bool firmware_transfer_in_progress;

static int package_write(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                          void *user_data, const void *buffer, size_t length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;

    if (length == 0U) {
        (void)sirena_lwm2m_firmware_update_reset();
        return 0;
    }

    {
        int rc;

        rc = sirena_lwm2m_firmware_update_transfer_start(length);
        if (rc != 0) {
            return rc;
        }
        rc = sirena_lwm2m_firmware_update_transfer_block(buffer, length);
        if (rc != 0) {
            return rc;
        }
        rc = sirena_lwm2m_firmware_update_transfer_end();
        if (rc != 0) {
            return rc;
        }
    }
    return 0;
}

static void firmware_transfer_clear(void)
{
    firmware_transfer_received_bytes = 0U;
    firmware_transfer_total_size = 0U;
    firmware_transfer_in_progress = false;
}

static void firmware_transfer_abort(enum sirena_lwm2m_firmware_update_result result)
{
    firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE;
    firmware_result = result;
    firmware_transfer_clear();
    if (HAS_CB(fail)) {
        callbacks->fail(result, callback_user_data);
    }
}

int sirena_lwm2m_firmware_update_reset(void)
{
    bool abandoned = firmware_transfer_in_progress;

    firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE;
    firmware_result = abandoned ? SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE
                                : SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    firmware_transfer_clear();
    if (abandoned && HAS_CB(fail)) {
        callbacks->fail(firmware_result, callback_user_data);
    }
    return 0;
}

int sirena_lwm2m_firmware_update_abort_transfer(void)
{
    if (!firmware_transfer_in_progress) {
        return 0;
    }

    firmware_transfer_abort(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE);
    return 0;
}

int sirena_lwm2m_firmware_update_transfer_start(size_t total_size)
{
    if (firmware_transfer_in_progress) {
        return -EBUSY;
    }

    if (total_size > CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX) {
        firmware_transfer_abort(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE);
        return -ENOSPC;
    }

    firmware_transfer_received_bytes = 0U;
    firmware_transfer_total_size = total_size;
    firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADING;
    firmware_transfer_in_progress = true;
    if (HAS_CB(begin)) {
        callbacks->begin(total_size, callback_user_data);
    }
    return 0;
}

int sirena_lwm2m_firmware_update_transfer_block(const void *data, size_t length)
{
    size_t next_total;

    if (!firmware_transfer_in_progress) {
        return -EINVAL;
    }

    next_total = firmware_transfer_received_bytes + length;
    if (next_total > CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX) {
        firmware_transfer_abort(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE);
        return -ENOSPC;
    }

    if (HAS_CB(chunk)) {
        callbacks->chunk(data, length, callback_user_data);
    }
    firmware_transfer_received_bytes = next_total;
    return 0;
}

int sirena_lwm2m_firmware_update_transfer_end(void)
{
    if (!firmware_transfer_in_progress) {
        return -EINVAL;
    }

    if (firmware_transfer_total_size > 0U &&
        firmware_transfer_received_bytes != firmware_transfer_total_size) {
        firmware_transfer_abort(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE);
        return -EINVAL;
    }

    firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADED;
    firmware_transfer_clear();
    if (HAS_CB(complete)) {
        callbacks->complete(callback_user_data);
    }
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
    return string_read_buffer(package.uri, package.uri_length, buffer, length);
}

static int string_store(char *buffer, size_t capacity, size_t *length,
                        const void *data, size_t data_length)
{
    if (data_length > capacity) {
        return -ENOMEM;
    }
    if (data_length > 0U && data == NULL) {
        return -EINVAL;
    }
    if (data_length > 0U) {
        memcpy(buffer, data, data_length);
    }
    buffer[data_length] = '\0';
    *length = data_length;
    return 0;
}

static int uri_write(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                     void *user_data, const void *buffer, size_t length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;

    return string_store(package.uri, CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_URI_MAX,
                        &package.uri_length, buffer, length);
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
    return integer_read((int64_t)firmware_state, buffer, length);
}

static int result_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                      void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return integer_read((int64_t)firmware_result, buffer, length);
}

static int name_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                     void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return string_read_buffer(package.name, package.name_length, buffer, length);
}

static int version_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                        void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return string_read_buffer(package.version, package.version_length, buffer, length);
}

static int delivery_read(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                        void *user_data, void *buffer, size_t *length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)user_data;
    return integer_read(SIRENA_LWM2M_FIRMWARE_UPDATE_DELIVERY_METHOD_PUSH, buffer, length);
}

static int execute_update(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                          void *user_data, const void *args, size_t args_length)
{
    (void)object_id;
    (void)instance_id;
    (void)resource_id;
    (void)args;
    (void)args_length;
    (void)user_data;

    if (firmware_state != SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADED) {
        return -ENOTSUP;
    }

    firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_UPDATING;

    if (HAS_CB(install)) {
        bool accepted;

        accepted = callbacks->install(package.name, package.version, callback_user_data);
        if (!accepted && firmware_state == SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_UPDATING) {
            firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE;
            firmware_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED;
        }
    } else {
        firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE;
        firmware_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED;
    }
    return 0;
}

int sirena_lwm2m_firmware_update_init(void)
{
    int rc;

    firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE;
    firmware_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    memset(&package, 0, sizeof(package));
    callbacks = NULL;
    callback_user_data = NULL;
    firmware_transfer_clear();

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
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_URI_RESOURCE,
                                    SIRENA_LWM2M_VALUE_STRING,
                                    SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE, false,
                                    uri_read, uri_write, NULL, NULL);
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE,
                                    SIRENA_LWM2M_VALUE_NONE,
                                    SIRENA_LWM2M_OP_EXEC, false,
                                    NULL, NULL, execute_update, NULL);
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE,
                                    SIRENA_LWM2M_VALUE_INTEGER,
                                    SIRENA_LWM2M_OP_READ, false,
                                    state_read, NULL, NULL, NULL);
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE,
                                    SIRENA_LWM2M_VALUE_INTEGER,
                                    SIRENA_LWM2M_OP_READ, false,
                                    result_read, NULL, NULL, NULL);
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_NAME_RESOURCE,
                                    SIRENA_LWM2M_VALUE_STRING,
                                    SIRENA_LWM2M_OP_READ, false,
                                    name_read, NULL, NULL, NULL);
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_VERSION_RESOURCE,
                                    SIRENA_LWM2M_VALUE_STRING,
                                    SIRENA_LWM2M_OP_READ, false,
                                    version_read, NULL, NULL, NULL);
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    rc = sirena_lwm2m_add_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
                                    SIRENA_LWM2M_FIRMWARE_UPDATE_DELIVERY_METHOD_RESOURCE,
                                    SIRENA_LWM2M_VALUE_INTEGER,
                                    SIRENA_LWM2M_OP_READ, false,
                                    delivery_read, NULL, NULL, NULL);
    if (rc != 0 && rc != -EEXIST) {
        return rc;
    }

    return 0;
}

int sirena_lwm2m_firmware_update_register(const struct sirena_lwm2m_firmware_update_callbacks *cbs,
                                          void *user_data)
{
    callbacks = cbs;
    callback_user_data = user_data;
    return 0;
}

static int set_package_name_value(const char *name)
{
    const char *value = (name != NULL) ? name : "";

    return string_store(package.name, CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_NAME_MAX,
                        &package.name_length, value, strlen(value));
}

static int set_package_version_value(const char *version)
{
    const char *value = (version != NULL) ? version : "";

    return string_store(package.version, CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_VERSION_MAX,
                        &package.version_length, value, strlen(value));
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

int sirena_lwm2m_firmware_update_report_result(enum sirena_lwm2m_firmware_update_result result)
{
    if (firmware_state != SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_UPDATING) {
        return -EINVAL;
    }

    firmware_result = result;
    firmware_state = SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE;
    return 0;
}
