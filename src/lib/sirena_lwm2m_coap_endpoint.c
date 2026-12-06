#include "sirena_lwm2m_coap_endpoint.h"
#include "sirena_lwm2m_endpoint.h"
#include "sirena_lwm2m_link_format.h"
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
#include "sirena_lwm2m_bootstrap.h"
#endif
#include <sirena/lwm2m/protocol.h>
#include <sirena/lwm2m/codec.h>
#include <zephyr/kernel.h>
#include <sirena/lwm2m/object_registry.h>
#include <zephyr/net/coap.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#include <sirena/lwm2m/firmware_update.h>
#endif
#define SIRENA_LWM2M_COAP_PATH_SEGMENTS 3
#define SIRENA_LWM2M_COAP_PATH_OPTIONS (SIRENA_LWM2M_COAP_PATH_SEGMENTS + 1)
#define SIRENA_LWM2M_COAP_OPTIONS 16
#define SIRENA_LWM2M_COAP_TOKEN_LENGTH 4
#define SIRENA_LWM2M_SECURITY_OBJECT_ID 0U
#define SIRENA_LWM2M_SERVER_OBJECT_ID 1U

struct sirena_lwm2m_coap_exchange {
    bool active;
    bool separated;
    bool responded;
    bool reset;
    uint8_t token[COAP_TOKEN_MAX_LEN];
    uint8_t token_length;
    struct coap_packet request;
    uint8_t request_buffer[CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX];
    struct coap_pending pending;
    uint8_t response_buffer[CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX];
    struct coap_packet response;
    struct coap_option response_options[SIRENA_LWM2M_COAP_OPTIONS];
    uint16_t response_code;
};

static int endpoint_socket = -1;
static struct net_sockaddr_storage endpoint_server;
static net_socklen_t endpoint_server_length;
static struct sirena_lwm2m_coap_exchange exchange;
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
static bool firmware_transfer_active;
static uint32_t firmware_expected_block;

static void endpoint_firmware_transfer_reset(void)
{
    firmware_transfer_active = false;
    firmware_expected_block = 0U;
}

static void endpoint_firmware_transfer_abandon(void)
{
    if (firmware_transfer_active) {
        (void)sirena_lwm2m_firmware_update_reset();
    }

    endpoint_firmware_transfer_reset();
}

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

static uint8_t receive_buffer[CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX];
static uint8_t send_buffer[CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX];
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
static uint8_t response_payload[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];
#endif
static uint8_t notify_payload[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];
static struct coap_option dispatch_options[SIRENA_LWM2M_COAP_OPTIONS];

static int endpoint_send_message(uint8_t type, uint16_t message_id, uint8_t token_length,
                                  const uint8_t *token, uint8_t code,
                                  bool content_format_present, uint16_t content_format,
                                  int observe_sequence, const void *payload,
                                  size_t payload_length, const struct net_sockaddr *peer,
                                  net_socklen_t peer_length)
{
    struct coap_packet response;
    int rc;

    rc = coap_packet_init(&response, send_buffer, sizeof(send_buffer), COAP_VERSION_1, type,
                           token_length, token, code, message_id);
    if (rc < 0) {
        return rc;
    }

    if (content_format_present) {
        rc = coap_append_option_int(&response, COAP_OPTION_CONTENT_FORMAT, content_format);
        if (rc < 0) {
            return rc;
        }
    }

    if (observe_sequence >= 0) {
        rc = coap_append_option_int(&response, COAP_OPTION_OBSERVE,
                                    (unsigned int)observe_sequence);
        if (rc < 0) {
            return rc;
        }
    }

    if (payload != NULL && payload_length > 0U) {
        rc = coap_packet_append_payload_marker(&response);
        if (rc < 0) {
            return rc;
        }

        rc = coap_packet_append_payload(&response, payload, (uint16_t)payload_length);
        if (rc < 0) {
            return rc;
        }
    }

    if (zsock_sendto(endpoint_socket, response.data, response.offset, 0, peer, peer_length) < 0) {
        return -errno;
    }

    return 0;
}

static void endpoint_send_empty_ack(const struct coap_packet *request,
                                     const struct net_sockaddr *peer, net_socklen_t peer_length)
{
    struct coap_packet ack;
    uint8_t buffer[COAP_TOKEN_MAX_LEN + 4U];

    if (coap_ack_init(&ack, request, buffer, sizeof(buffer), COAP_CODE_EMPTY) < 0) {
        return;
    }

    (void)zsock_sendto(endpoint_socket, ack.data, ack.offset, 0, peer, peer_length);
}

static bool endpoint_token_matches(const struct coap_packet *packet)
{
    uint8_t token[COAP_TOKEN_MAX_LEN];
    uint8_t token_length = coap_header_get_token(packet, token);

    if (token_length != exchange.token_length) {
        return false;
    }

    return memcmp(token, exchange.token, token_length) == 0;
}

static void endpoint_complete_response(const struct coap_packet *packet)
{
    memcpy(exchange.response_buffer, packet->data, packet->offset);
    (void)coap_packet_parse(&exchange.response, exchange.response_buffer, packet->offset,
                            exchange.response_options, ARRAY_SIZE(exchange.response_options));
    exchange.response_code = coap_header_get_code(packet);
    exchange.responded = true;
    coap_pending_clear(&exchange.pending);
}

static void endpoint_handle_response(struct coap_packet *packet, const struct net_sockaddr *peer,
                                     net_socklen_t peer_length)
{
    uint8_t code = coap_header_get_code(packet);
    uint16_t message_id = coap_header_get_id(packet);

    if (!exchange.active) {
        return;
    }

    if (!net_sockaddr_cmp(net_sad(&endpoint_server), peer)) {
        return;
    }

    if (exchange.separated) {
        if (!endpoint_token_matches(packet)) {
            return;
        }

        if (coap_header_get_type(packet) == COAP_TYPE_CON) {
            endpoint_send_empty_ack(packet, peer, peer_length);
        }

        endpoint_complete_response(packet);
        return;
    }

    if (message_id != exchange.pending.id) {
        return;
    }

    if (coap_header_get_type(packet) == COAP_TYPE_RESET) {
        exchange.reset = true;
        exchange.responded = true;
        coap_pending_clear(&exchange.pending);
        return;
    }

    if (code == COAP_CODE_EMPTY) {
        exchange.separated = true;
        coap_pending_clear(&exchange.pending);
        return;
    }

    endpoint_complete_response(packet);
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
static bool endpoint_is_bootstrap_request(struct coap_packet *packet)
{
    struct coap_option options[SIRENA_LWM2M_COAP_PATH_OPTIONS];
    int found;

    found = coap_find_options(packet, COAP_OPTION_URI_PATH, options, ARRAY_SIZE(options));
    if (found != 1) {
        return false;
    }

    return options[0].len == 2U && memcmp(options[0].value, "bs", 2U) == 0;
}
#endif

int sirena_lwm2m_coap_endpoint_parse_path(const struct coap_packet *packet, uint16_t *path,
                                           size_t capacity, size_t *count)
{
    struct coap_option options[SIRENA_LWM2M_COAP_PATH_OPTIONS];
    size_t parsed = 0U;
    int found;
    int i;

    if (packet == NULL || path == NULL || count == NULL || capacity == 0U) {
        return -EINVAL;
    }

    found = coap_find_options(packet, COAP_OPTION_URI_PATH, options, ARRAY_SIZE(options));
    if (found < 0) {
        return -EINVAL;
    }

    if ((size_t)found > capacity) {
        return -ENOMEM;
    }

    for (i = 0; i < found; ++i) {
        uint16_t value = 0U;
        int rc = sirena_lwm2m_endpoint_path_segment((const char *)options[i].value, options[i].len,
                                                    &value);

        if (rc != 0) {
            return -EINVAL;
        }

        if (parsed >= capacity) {
            return -ENOMEM;
        }

        path[parsed++] = value;
    }

    *count = parsed;

    return 0;
}

static int endpoint_parse_accept(const struct coap_packet *packet, uint16_t *accepted,
                                 size_t capacity, size_t *count)
{
    struct coap_option options[CONFIG_SIRENA_LWM2M_ACCEPTED_FORMATS_MAX + 1];
    size_t parsed = 0U;
    int found;
    int i;

    *count = 0U;

    found = coap_find_options(packet, COAP_OPTION_ACCEPT, options, ARRAY_SIZE(options));
    if (found < 0) {
        return -EINVAL;
    }

    if ((size_t)found > capacity) {
        return -ENOMEM;
    }

    for (i = 0; i < found; ++i) {
        accepted[parsed++] = (uint16_t)coap_option_value_to_int(&options[i]);
    }

    *count = parsed;

    return 0;
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
static void endpoint_send_block_response(uint8_t response_type, uint16_t message_id,
                                         uint8_t token_length, const uint8_t *token,
                                         uint8_t code, int block1_raw,
                                         const struct net_sockaddr *peer, net_socklen_t peer_length)
{
    struct coap_packet response;

    if (coap_packet_init(&response, send_buffer, sizeof(send_buffer), COAP_VERSION_1, response_type,
                         token_length, token, code, message_id) < 0) {
        return;
    }

    if (block1_raw >= 0) {
        (void)coap_append_option_int(&response, COAP_OPTION_BLOCK1, (unsigned int)block1_raw);
    }

    (void)zsock_sendto(endpoint_socket, response.data, response.offset, 0, peer, peer_length);
}

static size_t endpoint_firmware_block_limit(void)
{
    size_t configured = (size_t)CONFIG_SIRENA_LWM2M_COAP_BLOCK_SIZE;
    size_t rounded = 16U;

    if (configured < 16U) {
        configured = 16U;
    }

    while (rounded * 2U <= configured && rounded < 1024U) {
        rounded *= 2U;
    }

    while (rounded > ((size_t)CONFIG_SIRENA_LWM2M_COAP_MESSAGE_MAX / 2U) && rounded > 16U) {
        rounded /= 2U;
    }

    return rounded;
}
#endif

static void endpoint_handle_request(struct coap_packet *packet, const struct net_sockaddr *peer,
                                    net_socklen_t peer_length)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};
    struct net_sockaddr_storage peer_storage;
    struct coap_option query_options[SIRENA_LWM2M_COAP_OPTIONS];
    uint16_t path[SIRENA_LWM2M_COAP_PATH_SEGMENTS];
    uint16_t accepted[CONFIG_SIRENA_LWM2M_ACCEPTED_FORMATS_MAX];
    uint8_t token[COAP_TOKEN_MAX_LEN];
    size_t accepted_count = 0U;
    size_t path_count = 0U;
    size_t query_count = 0U;
    uint16_t message_id = coap_header_get_id(packet);
    uint16_t response_message_id;
    const uint8_t *payload;
    uint16_t payload_length = 0U;
    uint8_t token_length = coap_header_get_token(packet, token);
    uint8_t request_type = coap_header_get_type(packet);
    uint8_t response_type;
    int content_format;
    int observe;
    int rc;
    int found;
    int i;
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
    uint8_t code;
#endif
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    bool block1_more = false;
    uint32_t block1_num = 0U;
    int block1_raw = -1;
#endif

    response_type = request_type == COAP_TYPE_CON ? COAP_TYPE_ACK : COAP_TYPE_NON_CON;
    response_message_id = request_type == COAP_TYPE_CON ? message_id : coap_next_id();

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
    if (!sirena_lwm2m_bootstrap_session_active() && endpoint_is_bootstrap_request(packet)) {
        (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                    COAP_RESPONSE_CODE_NOT_IMPLEMENTED, false, 0U, -1, NULL, 0U,
                                    peer, peer_length);
        return;
    }
#endif


#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
    if (sirena_lwm2m_bootstrap_session_active() &&
        coap_header_get_code(packet) == COAP_METHOD_POST) {
        uint16_t step_payload_length = 0U;
        const uint8_t *step_payload = coap_packet_get_payload(packet, &step_payload_length);

        if (step_payload == NULL || step_payload_length == 0U) {
            sirena_lwm2m_bootstrap_finish();

            (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                        COAP_RESPONSE_CODE_CHANGED, false, 0U, -1, NULL, 0U, peer,
                                        peer_length);
            return;
        }
    }
#endif



    rc = sirena_lwm2m_coap_endpoint_parse_path(packet, path, ARRAY_SIZE(path), &path_count);

    for (size_t pad = path_count; pad < SIRENA_LWM2M_COAP_PATH_SEGMENTS; ++pad) {
        path[pad] = 0U;
    }

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
    if (sirena_lwm2m_bootstrap_session_active()) {
        int step_content_format = coap_get_option_int(packet, COAP_OPTION_CONTENT_FORMAT);
        uint16_t step_payload_length = 0U;
        const uint8_t *step_payload = coap_packet_get_payload(packet, &step_payload_length);
        if (coap_header_get_code(packet) == COAP_METHOD_GET && path_count == 0U) {
            size_t length = sizeof(response_payload);

            rc = sirena_lwm2m_link_format_objects(response_payload, sizeof(response_payload),
                                                   &length, SIRENA_LWM2M_LINK_FORMAT_NO_EXCLUSION);
            if (rc != 0) {
                (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                            COAP_RESPONSE_CODE_NOT_FOUND, false, 0U, -1, NULL, 0U,
                                            peer, peer_length);
                return;
            }

            (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                        COAP_RESPONSE_CODE_CONTENT, true,
                                        SIRENA_LWM2M_CF_LINK_FORMAT, -1, response_payload, length,
                                        peer, peer_length);
            return;
        }

        if (coap_header_get_code(packet) == COAP_METHOD_GET) {
            struct sirena_lwm2m_protocol_request discover_request = {
                .operation = SIRENA_LWM2M_OPERATION_DISCOVER,
                .object_id = path[0],
                .instance_id = path[1],
                .resource_id = path[2],
                .path_count = path_count,
            };
            struct sirena_lwm2m_protocol_response discover_response = {
                .payload = response_payload,
                .payload_capacity = sizeof(response_payload),
            };

            (void)sirena_lwm2m_protocol_execute(&discover_request, &discover_response);
            code = sirena_lwm2m_endpoint_status_code(discover_response.status);

            (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                        code, discover_response.content_format != 0U,
                                        discover_response.content_format, -1, response_payload,
                                        discover_response.payload_length, peer, peer_length);
            return;
        }

        if (path_count >= 1U && path_count <= SIRENA_LWM2M_COAP_PATH_SEGMENTS &&
            coap_header_get_code(packet) == COAP_METHOD_DELETE) {
            bool object_scope = path_count == 1U;
            uint16_t instance = path_count >= 2U ? path[1] : 0U;
            int rc = sirena_lwm2m_bootstrap_apply_delete(path[0], instance, object_scope);

            if (rc == 0) {
                (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                            COAP_RESPONSE_CODE_DELETED, false, 0U, -1, NULL, 0U,
                                            peer, peer_length);
                return;
            }

            switch (rc) {
            case -ENOENT:
                code = COAP_RESPONSE_CODE_NOT_FOUND;
                break;
            case -ENOTSUP:
                code = COAP_RESPONSE_CODE_NOT_ALLOWED;
                break;
            case -EINVAL:
                code = COAP_RESPONSE_CODE_BAD_REQUEST;
                break;
            case -ENOMEM:
                code = COAP_RESPONSE_CODE_SERVICE_UNAVAILABLE;
                break;
            default:
                code = COAP_RESPONSE_CODE_INTERNAL_ERROR;
                break;
            }

            (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                        code, false, 0U, -1, NULL, 0U, peer, peer_length);
            return;
        }

        if (path_count >= 2U && path_count <= SIRENA_LWM2M_COAP_PATH_SEGMENTS &&
            (path[0] == SIRENA_LWM2M_SECURITY_OBJECT_ID ||
             path[0] == SIRENA_LWM2M_SERVER_OBJECT_ID) &&
            coap_header_get_code(packet) == COAP_METHOD_PUT) {
            size_t skipped = 0U;
            bool has_resource = path_count >= 3U;
            int rc = sirena_lwm2m_bootstrap_apply_write(
                path[0], path[1], path[2], has_resource,
                step_content_format >= 0 ? (uint16_t)step_content_format : 0U, step_payload,
                step_payload_length, &skipped);

            if (rc == 0) {
                (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                            COAP_RESPONSE_CODE_CHANGED, false, 0U, -1, NULL, 0U, peer,
                                            peer_length);
                return;
            }

            (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                        COAP_RESPONSE_CODE_BAD_REQUEST, false, 0U, -1, NULL, 0U, peer,
                                        peer_length);
            return;
        }
    }
#endif

    payload = coap_packet_get_payload(packet, &payload_length);
    content_format = coap_get_option_int(packet, COAP_OPTION_CONTENT_FORMAT);
    observe = coap_get_option_int(packet, COAP_OPTION_OBSERVE);
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    block1_raw = coap_get_option_int(packet, COAP_OPTION_BLOCK1);
    if (block1_raw >= 0) {
        block1_num = (uint32_t)block1_raw >> 4;
        block1_more = ((block1_raw & 0x08) != 0);
    }
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    if (coap_header_get_code(packet) == COAP_METHOD_PUT &&
        path[0] == SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID && path[1] == 0U &&
        path_count >= 3U && path[2] == SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE) {
        if (payload_length == 0U) {
            (void)sirena_lwm2m_firmware_update_reset();
            endpoint_firmware_transfer_reset();
            (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                        COAP_RESPONSE_CODE_CHANGED, false, 0U, -1, NULL, 0U, peer,
                                        peer_length);
            return;
        }

        if (block1_raw >= 0) {
            size_t total_size = 0U;
            size_t block_limit = endpoint_firmware_block_limit();
            unsigned int szx = (unsigned int)(block1_raw & 0x07);
            size_t announced_block = 16U << szx;
            int size1 = coap_get_option_int(packet, COAP_OPTION_SIZE1);

            if (size1 >= 0) {
                total_size = (size_t)size1;
            }

            if (announced_block > block_limit || payload_length > block_limit) {
                (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                            COAP_RESPONSE_CODE_REQUEST_TOO_LARGE, false, 0U, -1,
                                            NULL, 0U, peer, peer_length);
                return;
            }

            if (!firmware_transfer_active) {
                if (block1_num != 0U) {
                    (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                                COAP_RESPONSE_CODE_BAD_REQUEST, false, 0U, -1, NULL, 0U,
                                                peer, peer_length);
                    return;
                }

                rc = sirena_lwm2m_firmware_update_transfer_start(total_size);
                if (rc != 0) {
                    endpoint_firmware_transfer_reset();
                    (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                                endpoint_firmware_transfer_error_code(rc),
                                                false, 0U, -1, NULL, 0U, peer, peer_length);
                    return;
                }
                firmware_transfer_active = true;
                firmware_expected_block = 0U;
            } else if (block1_num != firmware_expected_block) {
                (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                            COAP_RESPONSE_CODE_BAD_REQUEST, false, 0U, -1, NULL, 0U,
                                            peer, peer_length);
                return;
            }

            rc = sirena_lwm2m_firmware_update_transfer_block(payload, payload_length);
            if (rc != 0) {
                endpoint_firmware_transfer_reset();
                (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                            endpoint_firmware_transfer_error_code(rc),
                                            false, 0U, -1, NULL, 0U, peer, peer_length);
                return;
            }

            firmware_expected_block = block1_num + 1U;

            if (block1_more) {
                endpoint_send_block_response(response_type, response_message_id, token_length, token,
                                             COAP_RESPONSE_CODE_CONTINUE, block1_raw, peer, peer_length);
                return;
            }

            rc = sirena_lwm2m_firmware_update_transfer_end();
            if (rc != 0) {
                endpoint_firmware_transfer_reset();
                (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                            endpoint_firmware_transfer_error_code(rc),
                                            false, 0U, -1, NULL, 0U, peer, peer_length);
                return;
            }
            firmware_transfer_active = false;
            firmware_expected_block = 0U;
            endpoint_send_block_response(response_type, response_message_id, token_length, token,
                                         COAP_RESPONSE_CODE_CHANGED, block1_raw, peer, peer_length);
            return;
        }
    }
#endif


    request.code = coap_header_get_code(packet);
    request.path_count = path_count;
    memcpy(request.path, path, sizeof(path));
    request.content_format_present = content_format >= 0;
    request.content_format = content_format >= 0 ? (uint16_t)content_format : 0U;
    request.payload = payload;
    request.payload_length = payload_length;
    request.observe_present = observe >= 0;
    request.observe_value = observe >= 0 ? (uint32_t)observe : 0U;
    request.token = token;
    request.token_length = token_length;
    request.composite_supported = true;
    request.observe_supported = true;

    memset(&peer_storage, 0, sizeof(peer_storage));
    if (peer != NULL && peer_length > 0U) {
        memcpy(&peer_storage, peer, MIN(peer_length, (net_socklen_t)sizeof(peer_storage)));
    }
    request.peer = &peer_storage;
    request.peer_length = peer_length;

    if (request.code == COAP_METHOD_GET || request.code == COAP_METHOD_FETCH ||
        request.code == COAP_METHOD_IPATCH) {
        rc = endpoint_parse_accept(packet, accepted, ARRAY_SIZE(accepted), &accepted_count);
        if (rc != 0) {
            request.accepted_error = true;
            accepted_count = 0U;
        }
        request.accepted = accepted;
        request.accepted_count = accepted_count;
    }

    found = coap_find_options(packet, COAP_OPTION_URI_QUERY, query_options,
                              ARRAY_SIZE(query_options));
    if (found > 0) {
        for (i = 0; i < found && query_count < ARRAY_SIZE(request.query); ++i) {
            request.query[query_count].value = (const char *)query_options[i].value;
            request.query[query_count].length = query_options[i].len;
            query_count++;
        }
    }
    request.query_count = query_count;

    rc = sirena_lwm2m_endpoint_execute(&request, &response);
    if (rc != 0) {
        (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                    COAP_RESPONSE_CODE_INTERNAL_ERROR, false, 0U, -1, NULL, 0U,
                                    peer, peer_length);
        return;
    }

    (void)endpoint_send_message(response_type, response_message_id, token_length, token,
                                response.code, response.content_format_present,
                                response.content_format,
                                response.observe ? (int)response.observe_sequence : -1,
                                response.payload, response.payload_length, peer, peer_length);
}

static int endpoint_dispatch(uint8_t *data, size_t length, const struct net_sockaddr *peer,
                             net_socklen_t peer_length)
{
    struct coap_packet packet;

    if (coap_packet_parse(&packet, data, (uint16_t)length, dispatch_options,
                          ARRAY_SIZE(dispatch_options)) < 0) {
        return -EINVAL;
    }

    if (coap_packet_is_request(&packet)) {
        endpoint_handle_request(&packet, peer, peer_length);
    } else {
        endpoint_handle_response(&packet, peer, peer_length);
    }

    return 0;
}

static int endpoint_receive(void)
{
    struct net_sockaddr_storage peer;
    net_socklen_t peer_length = sizeof(peer);
    ssize_t received;

    received = zsock_recvfrom(endpoint_socket, receive_buffer, sizeof(receive_buffer),
                              ZSOCK_MSG_DONTWAIT, net_sad(&peer), &peer_length);
    if (received < 0) {
        return -errno;
    }

    return endpoint_dispatch(receive_buffer, (size_t)received, net_sad(&peer), peer_length);
}

int sirena_lwm2m_coap_endpoint_start(int socket)
{
    if (socket < 0) {
        return -EINVAL;
    }

    endpoint_socket = socket;

    sirena_lwm2m_endpoint_observers_reset();
    memset(&exchange, 0, sizeof(exchange));
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    endpoint_firmware_transfer_abandon();
#endif

    return 0;
}

void sirena_lwm2m_coap_endpoint_stop(void)
{
    endpoint_socket = -1;
    sirena_lwm2m_endpoint_observers_reset();
    memset(&exchange, 0, sizeof(exchange));
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    endpoint_firmware_transfer_abandon();
#endif
}

int sirena_lwm2m_coap_endpoint_poll(int timeout_ms)
{
    struct zsock_pollfd fds;
    int rc;

    if (endpoint_socket < 0) {
        return 0;
    }

    fds.fd = endpoint_socket;
    fds.events = ZSOCK_POLLIN;
    fds.revents = 0;

    rc = zsock_poll(&fds, 1, timeout_ms);
    if (rc < 0) {
        return -errno;
    }

    if (rc == 0 || (fds.revents & ZSOCK_POLLIN) == 0) {
        return 0;
    }

    return endpoint_receive();
}

static void endpoint_extract_location(char *location, size_t capacity)
{
    struct coap_option options[CONFIG_SIRENA_LWM2M_COAP_LOCATION_SEGMENTS];
    size_t length = 0U;
    int found;
    int i;

    if (location == NULL || capacity == 0U) {
        return;
    }

    location[0] = '\0';

    found = coap_find_options(&exchange.response, COAP_OPTION_LOCATION_PATH, options,
                              ARRAY_SIZE(options));
    for (i = 0; i < found; ++i) {
        if (length + options[i].len + 2U > capacity) {
            break;
        }

        location[length++] = '/';
        memcpy(&location[length], options[i].value, options[i].len);
        length += options[i].len;
    }

    if (length < capacity) {
        location[length] = '\0';
    }
}

int sirena_lwm2m_coap_endpoint_request(const struct net_sockaddr *server,
                                       net_socklen_t server_length, const char *path,
                                       enum coap_method method, bool content_format_present,
                                       uint16_t content_format, const void *payload,
                                       size_t payload_length,
                                       struct sirena_lwm2m_coap_response *response,
                                       char *location, size_t location_capacity)
{
    int64_t deadline;
    int64_t expiry;
    int rc;

    if (endpoint_socket < 0) {
        return -ENOTSUP;
    }

    if (path == NULL || response == NULL || server == NULL || server_length == 0U) {
        return -EINVAL;
    }

    if (server_length > sizeof(endpoint_server)) {
        return -EINVAL;
    }

    memset(&endpoint_server, 0, sizeof(endpoint_server));
    memcpy(&endpoint_server, server, server_length);
    endpoint_server_length = server_length;

    memset(&exchange, 0, sizeof(exchange));

    exchange.token_length = SIRENA_LWM2M_COAP_TOKEN_LENGTH;
    memcpy(exchange.token, coap_next_token(), exchange.token_length);

    rc = coap_packet_init(&exchange.request, exchange.request_buffer,
                           sizeof(exchange.request_buffer), COAP_VERSION_1, COAP_TYPE_CON,
                           exchange.token_length, exchange.token, method, coap_next_id());
    if (rc < 0) {
        return rc;
    }

    rc = coap_packet_set_path(&exchange.request, path);
    if (rc < 0) {
        return rc;
    }

    if (content_format_present) {
        rc = coap_append_option_int(&exchange.request, COAP_OPTION_CONTENT_FORMAT,
                                    content_format);
        if (rc < 0) {
            return rc;
        }
    }

    if (payload != NULL && payload_length > 0U) {
        rc = coap_packet_append_payload_marker(&exchange.request);
        if (rc < 0) {
            return rc;
        }

        rc = coap_packet_append_payload(&exchange.request, payload, (uint16_t)payload_length);
        if (rc < 0) {
            return rc;
        }
    }

    rc = coap_pending_init(&exchange.pending, &exchange.request, net_sad(&endpoint_server), NULL);
    if (rc < 0) {
        return rc;
    }

    (void)coap_pending_cycle(&exchange.pending);

    exchange.active = true;

    if (zsock_sendto(endpoint_socket, exchange.request.data, exchange.request.offset, 0,
                     net_sad(&endpoint_server), endpoint_server_length) < 0) {
        exchange.active = false;
        return -errno;
    }

    deadline = k_uptime_get() + CONFIG_SIRENA_LWM2M_COAP_RESPONSE_TIMEOUT_MS;

    while (!exchange.responded) {
        int64_t now = k_uptime_get();
        int64_t remaining = deadline - now;
        int timeout;

        if (remaining <= 0) {
            exchange.active = false;
            return -ETIMEDOUT;
        }

        expiry = exchange.pending.timeout > 0U ? exchange.pending.t0 + exchange.pending.timeout
                                               : deadline;

        timeout = (int)MIN(remaining, expiry - now);
        if (timeout < 0) {
            timeout = 0;
        }

        (void)sirena_lwm2m_coap_endpoint_poll(timeout);

        if (exchange.responded) {
            break;
        }

        now = k_uptime_get();
        if (exchange.pending.timeout > 0U &&
            now >= exchange.pending.t0 + exchange.pending.timeout) {
            if (!coap_pending_cycle(&exchange.pending)) {
                exchange.active = false;
                return -ETIMEDOUT;
            }

            if (zsock_sendto(endpoint_socket, exchange.request.data, exchange.request.offset, 0,
                             net_sad(&endpoint_server), endpoint_server_length) < 0) {
                exchange.active = false;
                return -errno;
            }
        }
    }

    exchange.active = false;

    if (exchange.reset) {
        return -ECONNRESET;
    }

    response->code = exchange.response_code;
    response->content_format = 0U;
    response->payload = NULL;
    response->payload_length = 0U;

    {
        const uint8_t *data;
        uint16_t data_length = 0U;

        data = coap_packet_get_payload(&exchange.response, &data_length);
        if (data != NULL) {
            response->payload = data;
            response->payload_length = data_length;
        }
    }

    endpoint_extract_location(location, location_capacity);

    return 0;
}

int sirena_lwm2m_coap_endpoint_notify(uint16_t object_id, uint16_t instance_id,
                                      uint16_t resource_id)
{
    size_t i;
    int sent = 0;

    if (endpoint_socket < 0) {
        return -ENOTSUP;
    }

    for (i = 0U; i < CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS; ++i) {
        struct sirena_lwm2m_endpoint_observer *observer = sirena_lwm2m_endpoint_observer_at(i);
        size_t length = sizeof(notify_payload);
        int rc;

        if (!observer->used) {
            continue;
        }

        if (observer->object_id != object_id || observer->instance_id != instance_id ||
            observer->resource_id != resource_id) {
            continue;
        }

        {
            struct sirena_lwm2m_resource_attributes notify_attrs;
            int64_t now = k_uptime_get();

            if (sirena_lwm2m_get_resource_attributes(object_id, instance_id, resource_id,
                                                     &notify_attrs) == 0 &&
                notify_attrs.has_pmin && observer->last_notify_ms != 0 &&
                (now - observer->last_notify_ms) < (int64_t)notify_attrs.pmin * 1000) {
                continue;
            }
        }

        rc = sirena_lwm2m_protocol_read(object_id, instance_id, resource_id,
                                        observer->content_format, notify_payload, &length);
        if (rc != 0) {
            continue;
        }

        observer->sequence++;

        if (endpoint_send_message(COAP_TYPE_CON, coap_next_id(), observer->token_length,
                                  observer->token, COAP_RESPONSE_CODE_CONTENT, true,
                                  observer->content_format,
                                  (int)observer->sequence, notify_payload, length,
                                  net_sad(&observer->peer), observer->peer_length) == 0) {
            observer->last_notify_ms = k_uptime_get();
            sent++;
        }
    }

    return sent;
}

void sirena_lwm2m_coap_endpoint_enforce_pmax(void)
{
    size_t i;
    bool handled[CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS] = { false };

    for (i = 0U; i < CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS; ++i) {
        struct sirena_lwm2m_endpoint_observer *observer = sirena_lwm2m_endpoint_observer_at(i);
        struct sirena_lwm2m_resource_attributes attrs;
        int64_t now;
        size_t j;
        bool already = false;

        if (!observer->used) {
            continue;
        }

        if (sirena_lwm2m_get_resource_attributes(observer->object_id, observer->instance_id,
                                                 observer->resource_id, &attrs) != 0 ||
            !attrs.has_pmax || observer->last_notify_ms == 0) {
            continue;
        }

        now = k_uptime_get();
        if (now - observer->last_notify_ms < (int64_t)attrs.pmax * 1000) {
            continue;
        }

        for (j = 0U; j < i; ++j) {
            struct sirena_lwm2m_endpoint_observer *previous = sirena_lwm2m_endpoint_observer_at(j);

            if (handled[j] && previous->used &&
                previous->object_id == observer->object_id &&
                previous->instance_id == observer->instance_id &&
                previous->resource_id == observer->resource_id) {
                already = true;
                break;
            }
        }
        if (already) {
            continue;
        }

        (void)sirena_lwm2m_coap_endpoint_notify(observer->object_id, observer->instance_id,
                                                observer->resource_id);
        handled[i] = true;
    }
}
