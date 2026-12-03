#include "sirena_lwm2m_link_format.h"
#include <sirena/lwm2m/object_registry.h>
#include <sirena/lwm2m/objects.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdio.h>

#define SIRENA_LWM2M_SECURITY_OBJECT_ID 0U
#define SIRENA_LWM2M_SERVER_OBJECT_ID 1U
#define SIRENA_LWM2M_DEVICE_OBJECT_ID 3U

struct sirena_lwm2m_link_format_context {
    char *buffer;
    size_t capacity;
    size_t length;
    uint16_t excluded_object_id;
    bool server_present;
    bool device_present;
    bool active_server_present;
};

static int link_format_append(uint16_t object_id, uint16_t instance_id, void *user_data)
{
    struct sirena_lwm2m_link_format_context *context = user_data;
    int written;

    if (object_id == SIRENA_LWM2M_SECURITY_OBJECT_ID) {
        return 0;
    }

    if (object_id == SIRENA_LWM2M_SERVER_OBJECT_ID) {
        if (context->active_server_present) {
            if (instance_id != sirena_lwm2m_objects_active_server_instance()) {
                return 0;
            }
        } else if (context->server_present) {
            return 0;
        }
    }

    if (object_id == context->excluded_object_id) {
        return 0;
    }

    written = snprintf(context->buffer + context->length, context->capacity - context->length,
                       "%s</%u/%u>", context->length > 0U ? "," : "", object_id, instance_id);
    if (written < 0 || (size_t)written >= context->capacity - context->length) {
        return -ENOMEM;
    }

    context->length += (size_t)written;

    if (object_id == SIRENA_LWM2M_SERVER_OBJECT_ID) {
        context->server_present = true;
    } else if (object_id == SIRENA_LWM2M_DEVICE_OBJECT_ID) {
        context->device_present = true;
    }

    return 0;
}

int sirena_lwm2m_link_format_objects(char *buffer, size_t capacity, size_t *length,
                                     uint16_t excluded_object_id)
{
    struct sirena_lwm2m_link_format_context context = {
        .buffer = buffer,
        .capacity = capacity,
        .length = 0U,
        .excluded_object_id = excluded_object_id,
    };
    struct sirena_lwm2m_instance *instance = NULL;
    int rc;

    if (buffer == NULL || length == NULL || capacity == 0U) {
        return -EINVAL;
    }

    if (sirena_lwm2m_find_instance(SIRENA_LWM2M_SERVER_OBJECT_ID,
                                   sirena_lwm2m_objects_active_server_instance(),
                                   &instance) == 0) {
        context.active_server_present = true;
    }

    rc = sirena_lwm2m_foreach_instance(link_format_append, &context);
    if (rc != 0) {
        return rc;
    }

    if (!context.server_present || !context.device_present) {
        return -EINVAL;
    }

    *length = context.length;

    return 0;
}
