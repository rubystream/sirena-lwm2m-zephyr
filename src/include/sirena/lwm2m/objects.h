#ifndef SIRENA_LWM2M_OBJECTS_H
#define SIRENA_LWM2M_OBJECTS_H

#include <sirena/lwm2m/object_registry.h>
#include <zephyr/sys/util.h>
#include <sirena/lwm2m/protocol.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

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

struct sirena_lwm2m_set_value_request {
    uint16_t object_id;
    uint16_t instance_id;
    uint16_t resource_id;
    const struct sirena_lwm2m_value *value;
};

typedef void (*sirena_lwm2m_execute_handler_t)(uint16_t object_id,
                                               uint16_t instance_id,
                                               uint16_t resource_id,
                                               void *user_data);

int sirena_lwm2m_objects_init(void);

int sirena_lwm2m_create_object_instance(uint16_t object_id, uint16_t instance_id);
int sirena_lwm2m_object_create_instance(uint16_t object_id, uint16_t instance_id);
int sirena_lwm2m_objects_create_instance(uint16_t object_id, uint16_t instance_id);
int sirena_lwm2m_delete_object_instance(uint16_t object_id, uint16_t instance_id);
int sirena_lwm2m_object_delete_instance(uint16_t object_id, uint16_t instance_id);
int sirena_lwm2m_objects_delete_instance(uint16_t object_id, uint16_t instance_id);

int sirena_lwm2m_set_string(uint16_t object_id, uint16_t instance_id,
                            uint16_t resource_id, const char *value);
int sirena_lwm2m_set_value(uint16_t object_id, uint16_t instance_id,
                           uint16_t resource_id, const struct sirena_lwm2m_value *value);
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

int sirena_lwm2m_set_execute_handler(sirena_lwm2m_execute_handler_t handler,
                                     void *user_data);

int sirena_lwm2m_provision(const struct sirena_lwm2m_provisioning *provisioning);

uint16_t sirena_lwm2m_objects_active_security_instance(void);
uint16_t sirena_lwm2m_objects_active_server_instance(void);
int sirena_lwm2m_objects_set_active_account(uint16_t security_instance, uint16_t server_instance);
int sirena_lwm2m_objects_set_active_instances(uint16_t security_instance, uint16_t server_instance);
int sirena_lwm2m_objects_select_management_account(uint16_t *security_instance, uint16_t *server_instance);
int sirena_lwm2m_objects_find_management_account(uint16_t *security_instance, uint16_t *server_instance);
int sirena_lwm2m_objects_activate_management_account(void);
int sirena_lwm2m_objects_make_management_account_active(void);
int sirena_lwm2m_objects_use_management_account(void);

struct sirena_lwm2m_bootstrap_record {
    uint16_t object_id;
    uint16_t instance_id;
    uint16_t resource_id;
    const struct sirena_lwm2m_value *value;
};

int sirena_lwm2m_bootstrap_write(const struct sirena_lwm2m_bootstrap_record *records,
                                 size_t count, size_t *skipped);

int sirena_lwm2m_bootstrap_delete(uint16_t object_id, uint16_t instance_id);

int sirena_lwm2m_provision_instance(const struct sirena_lwm2m_provisioning *provisioning,
                                   uint16_t instance_id, bool bootstrap);

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
struct sirena_lwm2m_bootstrap_result {
    enum sirena_lwm2m_status status;
    uint16_t security_instance;
    uint16_t server_instance;
    size_t skipped;
};

int sirena_lwm2m_bootstrap(struct sirena_lwm2m_bootstrap_result *result);
#endif

#endif
