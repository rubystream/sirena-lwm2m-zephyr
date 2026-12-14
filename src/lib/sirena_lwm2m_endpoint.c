#include "sirena_lwm2m_endpoint.h"
#include <zephyr/sys/util.h>
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#include <sirena/lwm2m/firmware_update.h>
#endif
#include <sirena/lwm2m/codec.h>
#include <sirena/lwm2m/block_option.h>
#include <zephyr/net/coap.h>
#include <zephyr/kernel.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static uint8_t response_payload[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];
static struct sirena_lwm2m_endpoint_observer observers[CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS];

static bool block_transfer_active;
static uint32_t block_transfer_expected;
static size_t block_transfer_received;
static size_t block_transfer_size_limit;
static size_t block_transfer_total_limit;

int sirena_lwm2m_endpoint_path_segment(const char *segment, size_t length, uint16_t *value)
{
    uint32_t parsed = 0U;
    size_t i;

    if (segment == NULL || value == NULL || length == 0U || length > 5U) {
        return -EINVAL;
    }

    for (i = 0U; i < length; ++i) {
        if (segment[i] < '0' || segment[i] > '9') {
            return -EINVAL;
        }

        parsed = parsed * 10U + (uint32_t)(segment[i] - '0');
    }

    *value = (uint16_t)parsed;

    return 0;
}

bool sirena_lwm2m_endpoint_is_firmware_package(const struct sirena_lwm2m_endpoint_request *request)
{
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    if (request->path_count >= 3U &&
        request->path[0] == SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID &&
        request->path[1] == 0U &&
        request->path[2] == SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE) {
        return true;
    }
#endif

    return false;
}

uint8_t sirena_lwm2m_endpoint_status_code(enum sirena_lwm2m_status status)
{
    switch (status) {
    case SIRENA_LWM2M_STATUS_CHANGED:
        return COAP_RESPONSE_CODE_CHANGED;
    case SIRENA_LWM2M_STATUS_CONTENT:
        return COAP_RESPONSE_CODE_CONTENT;
    case SIRENA_LWM2M_STATUS_BAD_REQUEST:
        return COAP_RESPONSE_CODE_BAD_REQUEST;
    case SIRENA_LWM2M_STATUS_NOT_FOUND:
        return COAP_RESPONSE_CODE_NOT_FOUND;
    case SIRENA_LWM2M_STATUS_METHOD_NOT_ALLOWED:
        return COAP_RESPONSE_CODE_NOT_ALLOWED;
    case SIRENA_LWM2M_STATUS_NOT_ACCEPTABLE:
        return COAP_RESPONSE_CODE_NOT_ACCEPTABLE;
    case SIRENA_LWM2M_STATUS_UNSUPPORTED_CONTENT_FORMAT:
        return COAP_RESPONSE_CODE_UNSUPPORTED_CONTENT_FORMAT;
    default:
        return COAP_RESPONSE_CODE_INTERNAL_ERROR;
    }
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
static uint8_t endpoint_firmware_transfer_error_code(int rc)
{
    if (rc == -ENOSPC) {
        return COAP_RESPONSE_CODE_REQUEST_TOO_LARGE;
    }
    if (rc == -EBUSY || rc == -EINVAL) {
        return COAP_RESPONSE_CODE_BAD_REQUEST;
    }
    return COAP_RESPONSE_CODE_INTERNAL_ERROR;
}
#endif

static void endpoint_block_state_reset(void)
{
    block_transfer_active = false;
    block_transfer_expected = 0U;
    block_transfer_received = 0U;
    block_transfer_size_limit = 0U;
    block_transfer_total_limit = 0U;
}

static void endpoint_block_transfer_abort(void)
{
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    if (block_transfer_active) {
        (void)sirena_lwm2m_firmware_update_reset();
    }
#endif
    endpoint_block_state_reset();
}

static bool endpoint_peer_matches(const struct sirena_lwm2m_endpoint_observer *observer,
                                  const struct sirena_lwm2m_endpoint_request *request)
{
    if (request->peer == NULL || observer->peer_length == 0U) {
        return true;
    }

    return net_sockaddr_cmp(net_sad(&observer->peer), net_sad(request->peer));
}

static struct sirena_lwm2m_endpoint_observer *endpoint_observer_find(
    const struct sirena_lwm2m_endpoint_request *request)
{
    size_t i;

    for (i = 0U; i < ARRAY_SIZE(observers); ++i) {
        struct sirena_lwm2m_endpoint_observer *observer = &observers[i];

        if (!observer->used) {
            continue;
        }

        if (observer->token_length != request->token_length) {
            continue;
        }

        if (memcmp(observer->token, request->token, request->token_length) != 0) {
            continue;
        }

        if (!endpoint_peer_matches(observer, request)) {
            continue;
        }

        return observer;
    }

    return NULL;
}

static struct sirena_lwm2m_endpoint_observer *endpoint_observer_alloc(void)
{
    size_t i;

    for (i = 0U; i < ARRAY_SIZE(observers); ++i) {
        if (!observers[i].used) {
            return &observers[i];
        }
    }

    return NULL;
}

static int endpoint_parse_attributes(const struct sirena_lwm2m_endpoint_request *request,
                                     struct sirena_lwm2m_resource_attributes *attributes,
                                     bool *unknown_query)
{
    size_t i;

    for (i = 0U; i < request->query_count; ++i) {
        const struct sirena_lwm2m_endpoint_parameter *parameter = &request->query[i];
        const char *raw = parameter->value;
        size_t length = parameter->length;
        char key[8];
        char value[32];
        size_t key_length = 0U;
        size_t value_length = 0U;
        size_t k;

        if (raw == NULL) {
            continue;
        }

        for (k = 0U; k < length && raw[k] != '='; ++k) {
            if (k < sizeof(key) - 1U) {
                key[key_length++] = raw[k];
            }
        }
        key[key_length] = '\0';

        if (k < length) {
            size_t v;

            for (v = k + 1U; v < length; ++v) {
                if (value_length < sizeof(value) - 1U) {
                    value[value_length++] = raw[v];
                }
            }
        }
        value[value_length] = '\0';

        if (strcmp(key, "pmin") == 0 || strcmp(key, "pmax") == 0) {
            char *endptr = NULL;
            bool is_pmin = strcmp(key, "pmin") == 0;

            if (value_length == 0U || value[0] == '-') {
                return -EINVAL;
            }

            errno = 0;
            unsigned long parsed = strtoul(value, &endptr, 10);

            if (endptr == value || *endptr != '\0' || errno == ERANGE ||
                parsed > UINT32_MAX) {
                return -EINVAL;
            }

            if (is_pmin) {
                attributes->has_pmin = true;
                attributes->pmin = (uint32_t)parsed;
            } else {
                attributes->has_pmax = true;
                attributes->pmax = (uint32_t)parsed;
            }
        } else if (strcmp(key, "gt") == 0 || strcmp(key, "lt") == 0 ||
                   strcmp(key, "st") == 0) {
            char *endptr = NULL;
            double parsed;

            if (value_length == 0U) {
                return -EINVAL;
            }

            if (value_length >= 2U && value[0] == '0' && (value[1] == 'x' || value[1] == 'X')) {
                return -EINVAL;
            }

            if (sirena_lwm2m_codec_parse_double(value, &endptr, &parsed) != 0 || endptr == value ||
                *endptr != '\0') {
                return -EINVAL;
            }

            if (strcmp(key, "gt") == 0) {
                attributes->has_gt = true;
                attributes->gt = parsed;
            } else if (strcmp(key, "lt") == 0) {
                attributes->has_lt = true;
                attributes->lt = parsed;
            } else {
                attributes->has_st = true;
                attributes->st = parsed;
            }
        } else {
            *unknown_query = true;
        }
    }

    return 0;
}

static bool endpoint_is_write_attributes(const struct sirena_lwm2m_endpoint_request *request)
{
    return request->code == COAP_METHOD_PUT && request->query_count > 0U;
}

static bool endpoint_is_allowed_scope(const struct sirena_lwm2m_endpoint_request *request)
{
    if (request->code == COAP_METHOD_GET) {
        if (request->accepted_count > 0U &&
            request->accepted[0] == COAP_CONTENT_FORMAT_APP_LINK_FORMAT) {
            return true;
        }
    }

    if (request->code == COAP_METHOD_FETCH || request->code == COAP_METHOD_IPATCH) {
        return true;
    }

    return false;
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
struct endpoint_block_reader_context {
    const uint8_t *data;
    size_t length;
    size_t offset;
};

static size_t endpoint_block_reader(void *context, void *buffer, size_t size)
{
    struct endpoint_block_reader_context *reader_context = context;
    size_t remaining;
    size_t count;

    if (reader_context == NULL) {
        return 0U;
    }
    if (reader_context->offset >= reader_context->length) {
        return 0U;
    }
    remaining = reader_context->length - reader_context->offset;
    count = size < remaining ? size : remaining;
    memcpy(buffer, reader_context->data + reader_context->offset, count);
    reader_context->offset += count;
    return count;
}
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
static int endpoint_deliver_payload(size_t (*reader)(void *, void *, size_t), void *context,
                                    size_t expected_total, uint8_t *chunk, size_t capacity)
{
    size_t received = 0U;

    for (;;) {
        size_t got = reader(context, chunk, capacity);

        if (got == 0U) {
            break;
        }

        if (expected_total != 0U && received + got > expected_total) {
            return -ERANGE;
        }

        {
            int rc = sirena_lwm2m_firmware_update_transfer_block(chunk, got);

            if (rc != 0) {
                return rc;
            }
        }

        received += got;

        if (expected_total != 0U && received >= expected_total) {
            break;
        }
    }

    return 0;
}
#endif

static void endpoint_chunked_components(const struct sirena_lwm2m_endpoint_request *request,
                                       size_t *total_length, size_t (**reader)(void *, void *, size_t),
                                       void **context)
{
    size_t length = 0U;
    size_t (*read_fn)(void *, void *, size_t) = NULL;
    void *ctx = NULL;

    if (request == NULL) {
        return;
    }

    length = request->payload_total_length;
    read_fn = request->payload_reader;
    ctx = request->payload_reader_context;

    if (read_fn == NULL) {
        return;
    }

    *total_length = length;
    *reader = read_fn;
    *context = ctx;
}

static bool endpoint_block_size_valid(size_t size)
{
    if (size < SIRENA_LWM2M_BLOCK_OPTION_SIZE_MIN ||
        size > sirena_lwm2m_block_option_size(SIRENA_LWM2M_BLOCK_OPTION_SZX_MAX)) {
        return false;
    }
    return (size & (size - 1U)) == 0U;
}

static void endpoint_block2_apply(const struct sirena_lwm2m_endpoint_request *request,
                                  struct sirena_lwm2m_endpoint_response *response,
                                  size_t answer_length)
{
    size_t peer_size = request->block.size;
    size_t limit = request->block_size_limit;
    size_t served_size;
    uint64_t offset;
    size_t block_length;
    size_t maximum = sirena_lwm2m_block_option_size(SIRENA_LWM2M_BLOCK_OPTION_SZX_MAX);
    size_t minimum = SIRENA_LWM2M_BLOCK_OPTION_SIZE_MIN;

    if (peer_size != 0U) {
        served_size = peer_size;
    } else if (limit != 0U) {
        served_size = sirena_lwm2m_block_effective_size(limit, 0U);
    } else {
        served_size = minimum;
        while (served_size < answer_length && served_size < maximum) {
            served_size *= 2U;
        }
        if (served_size < answer_length) {
            served_size = maximum;
        }
    }

    if (served_size < minimum) {
        served_size = minimum;
    }
    if (served_size > maximum) {
        served_size = maximum;
    }
    if (served_size == 0U) {
        served_size = minimum;
    }

    offset = (uint64_t)request->block.number * (uint64_t)served_size;
    if (offset > answer_length) {
        response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
        response->payload = NULL;
        response->payload_length = 0U;
        response->content_format_present = false;
        response->block.present = false;
        return;
    }

    block_length = answer_length - (size_t)offset;
    if (block_length > served_size) {
        block_length = served_size;
    }

    response->payload = response_payload + (size_t)offset;
    response->payload_length = block_length;
    response->block.present = true;
    response->block.number = request->block.number;
    response->block.size = served_size;
    response->block.more = (size_t)offset + block_length < answer_length;
}

int sirena_lwm2m_endpoint_execute(const struct sirena_lwm2m_endpoint_request *request,
                                   struct sirena_lwm2m_endpoint_response *response)
{
    struct sirena_lwm2m_protocol_response protocol_response;
    struct sirena_lwm2m_protocol_request protocol_request = {0};
    struct sirena_lwm2m_endpoint_observer *observer = NULL;
    struct sirena_lwm2m_resource_attributes request_attributes = {0};
    bool write_attributes = false;
    bool outbound_block = false;
    bool unknown_query = false;
    int attr_rc = 0;
    int observe;
    uint8_t code;

    if (request == NULL || response == NULL) {
        return -EINVAL;
    }

    memset(response, 0, sizeof(*response));

    if (request->path_count == 0U || request->path_count > SIRENA_LWM2M_ENDPOINT_PATH_SEGMENTS) {
        response->code = COAP_RESPONSE_CODE_NOT_FOUND;
        return 0;
    }

    if (!request->block.present && sirena_lwm2m_endpoint_is_firmware_package(request) &&
        request->code == COAP_METHOD_PUT &&
        (request->payload_length != 0U || request->payload_reader != NULL) &&
        block_transfer_active) {
        endpoint_block_transfer_abort();
    }

    {
        size_t chunked_total = 0U;
        size_t (*chunked_reader)(void *, void *, size_t) = NULL;
        void *chunked_context = NULL;

        endpoint_chunked_components(request, &chunked_total, &chunked_reader, &chunked_context);

        if (chunked_reader != NULL && request->payload_length != 0U) {
            response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
            return 0;
        }

        if (chunked_reader != NULL) {
            if (request->code != COAP_METHOD_PUT) {
                response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
                return 0;
            }
            bool is_firmware_target = sirena_lwm2m_endpoint_is_firmware_package(request);

            if (!is_firmware_target) {
                static const char reason[] = "no streaming consumer";

                response->code = COAP_RESPONSE_CODE_REQUEST_TOO_LARGE;
                memcpy(response_payload, reason, sizeof(reason));
                response->payload = response_payload;
                response->payload_length = sizeof(reason) - 1U;
                return 0;
            }

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
            if (chunked_total == 0U) {
                (void)sirena_lwm2m_firmware_update_reset();
                response->code = COAP_RESPONSE_CODE_CHANGED;
                return 0;
            }

            {
                uint8_t stack_chunk[64];
                uint8_t *chunk = request->payload_block_buffer != NULL
                                     ? request->payload_block_buffer
                                     : stack_chunk;
                size_t block_size = request->payload_block_size != 0U
                                        ? request->payload_block_size
                                        : sizeof(stack_chunk);
                int rc;

                if (request->payload_block_buffer == NULL && block_size > sizeof(stack_chunk)) {
                    block_size = sizeof(stack_chunk);
                }

                rc = sirena_lwm2m_firmware_update_transfer_start(chunked_total);
                if (rc != 0) {
                    response->code = endpoint_firmware_transfer_error_code(rc);
                    return 0;
                }

                rc = endpoint_deliver_payload(chunked_reader, chunked_context, chunked_total,
                                            chunk, block_size);
                if (rc == -ERANGE) {
                    response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
                    (void)sirena_lwm2m_firmware_update_reset();
                    return 0;
                }
                if (rc != 0) {
                    response->code = endpoint_firmware_transfer_error_code(rc);
                    return 0;
                }

                rc = sirena_lwm2m_firmware_update_transfer_end();
                if (rc != 0) {
                    response->code = endpoint_firmware_transfer_error_code(rc);
                    return 0;
                }

                response->code = COAP_RESPONSE_CODE_CHANGED;
                return 0;
            }
#endif
            response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
            return 0;
        }
    }

    if (request->block.present) {
        if (request->code == COAP_METHOD_PUT) {
            if (!sirena_lwm2m_endpoint_is_firmware_package(request)) {
                response->code = COAP_RESPONSE_CODE_NOT_ALLOWED;
                return 0;
            }

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
        {
            size_t size_limit = block_transfer_active ? block_transfer_size_limit
                                                      : request->block_size_limit;

            if (size_limit != 0U) {
                if (sirena_lwm2m_block_option_accept_size(request->block.size, size_limit) != 0) {
                    endpoint_block_transfer_abort();
                    response->code = COAP_RESPONSE_CODE_REQUEST_TOO_LARGE;
                    return 0;
                }
                if (request->payload_length > size_limit) {
                    endpoint_block_transfer_abort();
                    response->code = COAP_RESPONSE_CODE_REQUEST_TOO_LARGE;
                    return 0;
                }
            }
            if (request->block.size != 0U && request->payload_length > request->block.size) {
                endpoint_block_transfer_abort();
                response->code = COAP_RESPONSE_CODE_REQUEST_TOO_LARGE;
                return 0;
            }
        }

        if (!block_transfer_active) {
            if (request->block.number != 0U) {
                endpoint_block_transfer_abort();
                response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
                return 0;
            }
        } else if (request->block.number != block_transfer_expected) {
            endpoint_block_transfer_abort();
            response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
            return 0;
        }

        if (!block_transfer_active) {
            int rc;

            block_transfer_size_limit = request->block_size_limit;
            block_transfer_total_limit = request->block_total_limit;
            rc = sirena_lwm2m_firmware_update_transfer_start(request->block_total_length);
            if (rc != 0) {
                endpoint_block_state_reset();
                response->code = endpoint_firmware_transfer_error_code(rc);
                return 0;
            }
            block_transfer_active = true;
            block_transfer_expected = 0U;
            block_transfer_received = 0U;
        }

        {
            size_t total_limit = block_transfer_total_limit;

            if (total_limit != 0U &&
                block_transfer_received + request->payload_length > total_limit) {
                endpoint_block_transfer_abort();
                response->code = COAP_RESPONSE_CODE_REQUEST_TOO_LARGE;
                return 0;
            }
        }

        {
            struct endpoint_block_reader_context reader_context = {
                request->payload, request->payload_length, 0U};
            uint8_t stack_chunk[64];
            uint8_t *chunk = request->payload_block_buffer != NULL
                                 ? request->payload_block_buffer
                                 : stack_chunk;
            size_t capacity = request->payload_block_size != 0U
                                  ? request->payload_block_size
                                  : sizeof(stack_chunk);
            int rc;

            if (request->payload_block_buffer == NULL && capacity > sizeof(stack_chunk)) {
                capacity = sizeof(stack_chunk);
            }

            rc = endpoint_deliver_payload(endpoint_block_reader, &reader_context,
                                         request->payload_length, chunk, capacity);
            if (rc == -ERANGE) {
                endpoint_block_transfer_abort();
                response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
                return 0;
            }
            if (rc != 0) {
                endpoint_block_state_reset();
                response->code = endpoint_firmware_transfer_error_code(rc);
                return 0;
            }
        }

        block_transfer_received += request->payload_length;

        if (!request->block.more) {
            int rc = sirena_lwm2m_firmware_update_transfer_end();
            if (rc != 0) {
                endpoint_block_state_reset();
                response->code = endpoint_firmware_transfer_error_code(rc);
                return 0;
            }
            endpoint_block_state_reset();
            response->code = COAP_RESPONSE_CODE_CHANGED;
        } else {
            block_transfer_expected = request->block.number + 1U;
            response->code = COAP_RESPONSE_CODE_CONTINUE;
        }

        response->block.present = true;
        response->block.number = request->block.number;
        response->block.size = request->block.size;
        response->block.more = request->block.more;
        return 0;
#else
        response->code = COAP_RESPONSE_CODE_REQUEST_TOO_LARGE;
        return 0;
#endif
        }

        if (request->code != COAP_METHOD_GET && request->code != COAP_METHOD_FETCH) {
            response->code = COAP_RESPONSE_CODE_NOT_ALLOWED;
            return 0;
        }

        {
            size_t peer_size = request->block.size;
            size_t limit = request->block_size_limit;

            if (peer_size != 0U) {
                if (!endpoint_block_size_valid(peer_size)) {
                    response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
                    response->payload = NULL;
                    response->payload_length = 0U;
                    response->content_format_present = false;
                    return 0;
                }
                if (limit != 0U &&
                    sirena_lwm2m_block_option_accept_size(peer_size, limit) != 0) {
                    response->code = COAP_RESPONSE_CODE_REQUEST_TOO_LARGE;
                    return 0;
                }
            }
        }

        outbound_block = true;
    }

    if (request->path_count != SIRENA_LWM2M_ENDPOINT_PATH_SEGMENTS) {
        bool allowed = endpoint_is_allowed_scope(request);

        if (!allowed && !(endpoint_is_write_attributes(request) &&
                          request->path_count >= 1U)) {
            response->code = COAP_RESPONSE_CODE_NOT_FOUND;
            return 0;
        }
    }

    observe = request->observe_present ? (int)request->observe_value : -1;

    if (request->accepted_error) {
        response->code = COAP_RESPONSE_CODE_NOT_ACCEPTABLE;
        return 0;
    }

    if (request->code == COAP_METHOD_GET &&
        request->accepted_count > 0U &&
        request->accepted[0] == COAP_CONTENT_FORMAT_APP_LINK_FORMAT) {
        protocol_request.operation = SIRENA_LWM2M_OPERATION_DISCOVER;
    }

    switch (request->code) {
    case COAP_METHOD_GET:
        if (protocol_request.operation != SIRENA_LWM2M_OPERATION_DISCOVER) {
            protocol_request.operation = SIRENA_LWM2M_OPERATION_READ;
        }
        break;
    case COAP_METHOD_PUT:
        write_attributes = endpoint_is_write_attributes(request);
        protocol_request.operation =
            write_attributes ? SIRENA_LWM2M_OPERATION_WRITE_ATTRIBUTES
                              : SIRENA_LWM2M_OPERATION_WRITE;
        break;
    case COAP_METHOD_POST:
        protocol_request.operation = SIRENA_LWM2M_OPERATION_EXECUTE;
        break;
    case COAP_METHOD_FETCH:
        if (!request->composite_supported) {
            response->code = COAP_RESPONSE_CODE_NOT_ALLOWED;
            return 0;
        }
        protocol_request.operation = SIRENA_LWM2M_OPERATION_READ_COMPOSITE;
        break;
    case COAP_METHOD_IPATCH:
        if (!request->composite_supported) {
            response->code = COAP_RESPONSE_CODE_NOT_ALLOWED;
            return 0;
        }
        protocol_request.operation = SIRENA_LWM2M_OPERATION_WRITE_COMPOSITE;
        break;
    default:
        response->code = COAP_RESPONSE_CODE_NOT_ALLOWED;
        return 0;
    }

    if (protocol_request.operation == SIRENA_LWM2M_OPERATION_WRITE_ATTRIBUTES) {
        attr_rc = endpoint_parse_attributes(request, &request_attributes, &unknown_query);
        if (attr_rc != 0 || unknown_query) {
            response->code = COAP_RESPONSE_CODE_BAD_REQUEST;
            return 0;
        }
    }

    if (protocol_request.operation == SIRENA_LWM2M_OPERATION_READ && observe == 0 &&
        request->observe_supported) {
        observer = endpoint_observer_find(request);
        if (observer == NULL) {
            observer = endpoint_observer_alloc();
        }

        if (observer == NULL) {
            response->code = COAP_RESPONSE_CODE_SERVICE_UNAVAILABLE;
            return 0;
        }
        observer->sequence = 0U;
    }

    protocol_request.object_id = request->path[0];
    protocol_request.instance_id = request->path_count > 1U ? request->path[1] : 0U;
    protocol_request.resource_id = request->path_count > 2U ? request->path[2] : 0U;
    protocol_request.path_count = request->path_count;
    protocol_request.attributes = request_attributes;
    protocol_request.payload = request->payload;
    protocol_request.payload_length = request->payload_length;
    protocol_request.content_format_present = request->content_format_present;
    protocol_request.content_format = request->content_format_present ? request->content_format : 0U;
    protocol_request.accepted_formats = request->accepted;
    protocol_request.accepted_format_count = request->accepted_count;

    protocol_response.payload = response_payload;
    protocol_response.payload_capacity = sizeof(response_payload);
    protocol_response.payload_length = 0U;
    protocol_response.content_format = 0U;
    protocol_response.status = SIRENA_LWM2M_STATUS_INTERNAL_ERROR;

    (void)sirena_lwm2m_protocol_execute(&protocol_request, &protocol_response);

    code = sirena_lwm2m_endpoint_status_code(protocol_response.status);

    if (observer != NULL && code == COAP_RESPONSE_CODE_CONTENT) {
        observer->used = true;
        observer->token_length = request->token_length;
        if (request->token_length > 0U && request->token != NULL) {
            memcpy(observer->token, request->token, request->token_length);
        }
        observer->object_id = request->path[0];
        observer->instance_id = request->path_count > 1U ? request->path[1] : 0U;
        observer->resource_id = request->path_count > 2U ? request->path[2] : 0U;
        observer->content_format = protocol_response.content_format;
        observer->sequence = 0U;
        memset(&observer->peer, 0, sizeof(observer->peer));
        if (request->peer != NULL && request->peer_length > 0U) {
            memcpy(&observer->peer, request->peer,
                   MIN(request->peer_length, (net_socklen_t)sizeof(observer->peer)));
            observer->peer_length = request->peer_length;
        }
        response->observe = true;
        response->observe_sequence = observer->sequence;
    }

    if (observer != NULL) {
        response->observe = true;
        response->observe_sequence = observer->sequence;
    }

    if (protocol_request.operation == SIRENA_LWM2M_OPERATION_READ && observe == 1 &&
        request->observe_supported) {
        struct sirena_lwm2m_endpoint_observer *cancelled = endpoint_observer_find(request);

        if (cancelled != NULL) {
            cancelled->used = false;
        }
    }

    response->code = code;
    response->content_format = protocol_response.content_format;
    response->content_format_present =
        protocol_response.status == SIRENA_LWM2M_STATUS_CONTENT ||
        protocol_response.payload_length > 0U;
    response->payload = response_payload;
    response->payload_length = protocol_response.payload_length;

    if (outbound_block && code == COAP_RESPONSE_CODE_CONTENT) {
        endpoint_block2_apply(request, response, protocol_response.payload_length);
        if (response->code == COAP_RESPONSE_CODE_BAD_REQUEST) {
            return 0;
        }
    }

    return 0;
}

struct sirena_lwm2m_endpoint_observer *sirena_lwm2m_endpoint_observer_at(size_t index)
{
    if (index >= ARRAY_SIZE(observers)) {
        return NULL;
    }

    return &observers[index];
}

void sirena_lwm2m_endpoint_observers_reset(void)
{
    memset(observers, 0, sizeof(observers));
}

void sirena_lwm2m_endpoint_blocks_reset(void)
{
    endpoint_block_transfer_abort();
}
