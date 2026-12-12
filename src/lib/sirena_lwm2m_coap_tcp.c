#include "sirena_lwm2m_bindings.h"
#include "sirena_lwm2m_exchange.h"
#include "sirena_lwm2m_endpoint.h"
#include "sirena_lwm2m_rfc8323.h"
#include <sirena/lwm2m/coap_tcp.h>
#include <sirena/lwm2m/engine.h>
#include <sirena/lwm2m/firmware_update.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/protocol.h>
#include <sirena/lwm2m/transport.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/posix/fcntl.h>
#include <zephyr/net/net_ip.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define SIRENA_LWM2M_SECURITY_OBJECT_ID 0U
#define SIRENA_LWM2M_SECURITY_MODE_RESOURCE 2U

#define COAP_TCP_RECONNECT_BACKOFF_MIN_MS 1000U
#define COAP_TCP_RECONNECT_BACKOFF_MAX_MS 30000U

static void coap_tcp_handle_request(const struct sirena_lwm2m_rfc8323_message *message, int fd);
static void coap_tcp_answer_too_large(int fd, const uint8_t *buffer, size_t length);
static void coap_tcp_enforce_pmax(void);
static int coap_tcp_try_reconnect(void);
static bool coap_tcp_has_option(const struct sirena_lwm2m_rfc8323_message *message, uint16_t number);

static bool transport_started;
static int client_socket = -1;
static char location_path[CONFIG_SIRENA_LWM2M_LOCATION_PATH_MAX + 1U];
static char request_path[CONFIG_SIRENA_LWM2M_COAP_TCP_PATH_MAX + 1U];
static char registration_payload[CONFIG_SIRENA_LWM2M_REGISTRATION_PAYLOAD_MAX + 1U];
static uint32_t token_counter = 0x12345678U;
static bool capability_answered;
static bool registered_locally;
static bool want_registration;
static bool reconnect_scheduled;
static uint32_t reconnect_backoff_ms = COAP_TCP_RECONNECT_BACKOFF_MIN_MS;
static int64_t next_reconnect_ms;
static uint8_t observe_value[2];
static uint8_t content_format_value[2];
struct coap_tcp_reader_state {
    const uint8_t *buffered;
    size_t buffered_length;
    size_t buffered_offset;
    int fd;
    size_t socket_remaining;
};

static struct coap_tcp_reader_state coap_tcp_reader;

static size_t coap_tcp_payload_reader(void *context, void *buffer, size_t size)
{
    struct coap_tcp_reader_state *state = context;
    size_t total = 0U;

    if (state == NULL || buffer == NULL) {
        return 0U;
    }

    while (total < size && (state->buffered_offset < state->buffered_length ||
                            state->socket_remaining > 0U)) {
        if (state->buffered_offset < state->buffered_length) {
            size_t n = state->buffered_length - state->buffered_offset;
            if (n > size - total) {
                n = size - total;
            }
            memcpy((uint8_t *)buffer + total, state->buffered + state->buffered_offset, n);
            state->buffered_offset += n;
            total += n;
        } else {
            size_t want = size - total;
            if (want > state->socket_remaining) {
                want = state->socket_remaining;
            }
            if (want == 0U) {
                break;
            }
            ssize_t got = zsock_recv(state->fd, (uint8_t *)buffer + total, want, 0);
            if (got <= 0) {
                break;
            }
            state->socket_remaining -= (size_t)got;
            total += (size_t)got;
        }
    }

    return total;
}

static size_t coap_tcp_effective_block_size(void)
{
    return sirena_lwm2m_effective_block_size(CONFIG_SIRENA_LWM2M_COAP_TCP_BLOCK_SIZE,
                                             CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U);
}

static int security_mode_check(void)
{
    int64_t mode;
    int rc;

    rc = sirena_lwm2m_get_integer(SIRENA_LWM2M_SECURITY_OBJECT_ID, sirena_lwm2m_objects_active_security_instance(),
                                  SIRENA_LWM2M_SECURITY_MODE_RESOURCE, &mode);
    if (rc != 0) {
        return rc;
    }
    if (mode == SIRENA_LWM2M_SECURITY_MODE_PSK) {
        printk("sirena lwm2m coap/tcp: the pre-shared-key security mode is not supported on this "
               "transport\n");
        return -ENOTSUP;
    }
    if (mode == SIRENA_LWM2M_SECURITY_MODE_CERTIFICATE) {
        printk("sirena lwm2m coap/tcp: the certificate security mode is not supported on this "
               "transport\n");
        return -ENOTSUP;
    }
    if (mode == SIRENA_LWM2M_SECURITY_MODE_RPK) {
        printk("sirena lwm2m coap/tcp: the raw public key security mode is not supported on this "
               "transport\n");
        return -ENOTSUP;
    }
    if (mode == SIRENA_LWM2M_SECURITY_MODE_CERTIFICATE_EST) {
        printk("sirena lwm2m coap/tcp: the certificate security mode with EST is not supported on "
               "this transport\n");
        return -ENOTSUP;
    }
    if (mode != SIRENA_LWM2M_SECURITY_MODE_NOSEC) {
        printk("sirena lwm2m coap/tcp: the security mode %lld is not supported on this "
               "transport\n", (long long)mode);
        return -ENOTSUP;
    }
    if (!IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_NOSEC)) {
        printk("sirena lwm2m coap/tcp: the no-security mode needs the development gate\n");
        return -EPERM;
    }
    return 0;
}

static ssize_t send_all(int fd, const uint8_t *buffer, size_t length)
{
    size_t offset = 0U;

    while (offset < length) {
        ssize_t sent = zsock_send(fd, buffer + offset, length - offset, 0);

        if (sent <= 0) {
            return -errno;
        }
        offset += (size_t)sent;
    }
    return (ssize_t)offset;
}

static uint8_t recv_buffer[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
static size_t recv_used = 0U;
static size_t recv_oversized = 0U;

static void coap_tcp_drain(int fd, size_t remaining, int64_t deadline)
{
    uint8_t drain[64];

    while (remaining > 0U && k_uptime_get() < deadline) {
        size_t chunk = MIN(remaining, sizeof(drain));
        struct zsock_pollfd fds;
        int64_t left = deadline - k_uptime_get();
        int wait;
        ssize_t got;

        if (left <= 0) {
            break;
        }

        wait = (int)MIN(left, (int64_t)1000);
        fds.fd = fd;
        fds.events = ZSOCK_POLLIN;
        fds.revents = 0;
        if (zsock_poll(&fds, 1, wait) <= 0 || (fds.revents & ZSOCK_POLLIN) == 0) {
            break;
        }

        got = zsock_recv(fd, drain, chunk, 0);
        if (got <= 0) {
            break;
        }

        remaining -= (size_t)got;
    }
}


static int recv_frame(int fd, uint8_t *out, size_t capacity, int timeout_ms)
{
    int64_t deadline = k_uptime_get() + timeout_ms;

    while (true) {
        size_t frame_length = 0U;
        int rc;

        if (recv_used > 0U) {
            rc = sirena_lwm2m_rfc8323_frame_size(recv_buffer, recv_used, &frame_length);
            if (rc == 0) {
                if (frame_length > capacity) {
                    if (frame_length > recv_used) {
                        coap_tcp_drain(fd, frame_length - recv_used,
                                       k_uptime_get() + timeout_ms);
                    }
                    recv_oversized = recv_used;
                    recv_used = 0U;
                    return -EMSGSIZE;
                }

                memcpy(out, recv_buffer, frame_length);
                memmove(recv_buffer, recv_buffer + frame_length, recv_used - frame_length);
                recv_used -= frame_length;
                return (int)frame_length;
            }
            if (rc != -ENOMEM) {
                return rc;
            }
            if (recv_used >= sizeof(recv_buffer)) {
                if (frame_length > recv_used) {
                    coap_tcp_drain(fd, frame_length - recv_used,
                                   k_uptime_get() + timeout_ms);
                }
                recv_oversized = recv_used;
                recv_used = 0U;
                return -EMSGSIZE;
            }
        }

        {
            struct zsock_pollfd fds;
            int64_t remaining = deadline - k_uptime_get();
            int wait;

            if (remaining <= 0) {
                return -ETIMEDOUT;
            }

            wait = (int)MIN(remaining, (int64_t)timeout_ms);

            fds.fd = fd;
            fds.events = ZSOCK_POLLIN;
            fds.revents = 0;
            rc = zsock_poll(&fds, 1, wait);
            if (rc < 0) {
                return -errno;
            }
            if (rc == 0 || (fds.revents & ZSOCK_POLLIN) == 0) {
                return -ETIMEDOUT;
            }
            {
                ssize_t chunk = zsock_recv(fd, recv_buffer + recv_used,
                                           sizeof(recv_buffer) - recv_used, 0);

                if (chunk == 0) {
                    return -ECONNRESET;
                }
                if (chunk < 0) {
                    return -errno;
                }
                recv_used += (size_t)chunk;
            }
        }
    }
}

static void extract_location(const struct sirena_lwm2m_rfc8323_message *message, char *location,
                             size_t capacity)
{
    size_t length = 0U;
    uint16_t i;

    if (capacity == 0U) {
        return;
    }
    location[0] = '/';
    length = 1U;
    location[length] = '\0';

    for (i = 0U; i < message->option_count; ++i) {
        if (message->options[i].number != SIRENA_LWM2M_COAP_OPTION_LOCATION_PATH) {
            continue;
        }
        if (message->options[i].value == NULL) {
            continue;
        }
        if (length + message->options[i].length + 2U >= capacity) {
            return;
        }
        if (length > 1U) {
            location[length++] = '/';
        }
        memcpy(location + length, message->options[i].value, message->options[i].length);
        length += message->options[i].length;
        location[length] = '\0';
    }
    if (length == 1U) {
        location[0] = '\0';
    }
}

static int coap_tcp_send_capability(void)
{
    static const uint8_t value[2] = {
        (uint8_t)(CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE >> 8),
        (uint8_t)(CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE & 0xFFU),
    };
    static uint8_t buffer[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
    static struct sirena_lwm2m_rfc8323_message csm;
    size_t length = 0U;

    memset(&csm, 0, sizeof(csm));
    csm.code = SIRENA_LWM2M_RFC8323_CODE_CSM;
    csm.option_count = 1U;
    csm.options[0].number = SIRENA_LWM2M_RFC8323_OPTION_MAX_MESSAGE_SIZE;
    csm.options[0].length = sizeof(value);
    csm.options[0].value = value;

    if (sirena_lwm2m_rfc8323_encode(&csm, buffer, sizeof(buffer), &length) != 0) {
        return -ENOMEM;
    }

    return send_all(client_socket, buffer, length);
}

static int coap_tcp_send_pong(const struct sirena_lwm2m_rfc8323_message *message)
{
    static uint8_t buffer[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
    static struct sirena_lwm2m_rfc8323_message pong;
    size_t length = 0U;

    memset(&pong, 0, sizeof(pong));
    pong.code = SIRENA_LWM2M_RFC8323_CODE_PONG;
    pong.token = message->token;
    pong.token_length = message->token_length;

    if (sirena_lwm2m_rfc8323_encode(&pong, buffer, sizeof(buffer), &length) != 0) {
        return -ENOMEM;
    }

    return send_all(client_socket, buffer, length);
}

static bool coap_tcp_is_signalling(const struct sirena_lwm2m_rfc8323_message *message)
{
    return message->code == SIRENA_LWM2M_RFC8323_CODE_CSM ||
           message->code == SIRENA_LWM2M_RFC8323_CODE_PING ||
           message->code == SIRENA_LWM2M_RFC8323_CODE_PONG ||
           message->code == SIRENA_LWM2M_RFC8323_CODE_RELEASE ||
           message->code == SIRENA_LWM2M_RFC8323_CODE_ABORT;
}

static bool coap_tcp_is_request(const struct sirena_lwm2m_rfc8323_message *message)
{
    return message->code >= COAP_METHOD_GET && message->code <= COAP_METHOD_IPATCH;
}

static void coap_tcp_connection_lost(void)
{
    if (client_socket >= 0) {
        (void)zsock_close(client_socket);
        client_socket = -1;
    }

    recv_used = 0U;
    capability_answered = false;
    if (registered_locally) {
        want_registration = true;
        registered_locally = false;
    }
    location_path[0] = '\0';
    transport_started = false;
    reconnect_scheduled = true;
    (void)sirena_lwm2m_transport_mark_unregistered();
    next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
}

static void coap_tcp_handle_signalling(const struct sirena_lwm2m_rfc8323_message *message)
{
    switch (message->code) {
    case SIRENA_LWM2M_RFC8323_CODE_CSM:
        if (!capability_answered) {
            capability_answered = true;
            (void)coap_tcp_send_capability();
        }
        break;
    case SIRENA_LWM2M_RFC8323_CODE_PING:
        (void)coap_tcp_send_pong(message);
        break;
    case SIRENA_LWM2M_RFC8323_CODE_RELEASE:
    case SIRENA_LWM2M_RFC8323_CODE_ABORT:
        coap_tcp_connection_lost();
        break;
    default:
        break;
    }
}

static int coap_tcp_request(const char *path, enum coap_method method,
                            bool content_format_present, uint16_t content_format,
                            const uint8_t *payload, size_t payload_length, char *location,
                            size_t location_capacity)
{
    static struct sirena_lwm2m_rfc8323_message request;
    static uint8_t request_inner[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
    size_t request_length = 0U;
    char *query;
    static char path_copy[CONFIG_SIRENA_LWM2M_COAP_TCP_PATH_MAX + 1U];
    int frame_length;
    int rc;
    static uint8_t response_buffer[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
    static struct sirena_lwm2m_rfc8323_message response;
    int64_t deadline;
    uint8_t request_token[4];
    uint32_t token;
    uint8_t seg_index = 0U;
    uint8_t qidx = 0U;

    if (!transport_started) {
        return -ENOTSUP;
    }

    memset(&request, 0, sizeof(request));
    request.code = (uint8_t)method;
    token = token_counter++;

    request_token[0] = (uint8_t)((token >> 24) & 0xFFU);
    request_token[1] = (uint8_t)((token >> 16) & 0xFFU);
    request_token[2] = (uint8_t)((token >> 8) & 0xFFU);
    request_token[3] = (uint8_t)(token & 0xFFU);
    request.token = request_token;
    request.token_length = 4U;

    snprintf(path_copy, sizeof(path_copy), "%s", path);
    query = strchr(path_copy, '?');
    if (query != NULL) {
        *query = '\0';
        ++query;
    }

    if (path_copy[0] != '\0') {
        char *cursor = path_copy;

        if (cursor[0] == '/') {
            ++cursor;
        }
        while (*cursor != '\0') {
            char *slash = strchr(cursor, '/');
            size_t segment_length;
            struct sirena_lwm2m_rfc8323_option *opt;

            if (slash != NULL) {
                segment_length = (size_t)(slash - cursor);
            } else {
                segment_length = strlen(cursor);
            }

            if (segment_length == 0U) {
                if (slash == NULL) {
                    break;
                }
                cursor = slash + 1U;
                continue;
            }
            if (segment_length > CONFIG_SIRENA_LWM2M_COAP_TCP_OPTION_VALUE_MAX) {
                return -ENOMEM;
            }
            if (request.option_count >= SIRENA_LWM2M_RFC8323_OPTION_MAX) {
                return -ENOMEM;
            }

            static uint8_t segment_storage[8][CONFIG_SIRENA_LWM2M_COAP_TCP_OPTION_VALUE_MAX];
            uint8_t *buf;

            if (seg_index >= 8U) {
                return -ENOMEM;
            }
            buf = segment_storage[seg_index++];

            memcpy(buf, cursor, segment_length);
            opt = &request.options[request.option_count++];
            opt->number = SIRENA_LWM2M_COAP_OPTION_URI_PATH;
            opt->length = (uint16_t)segment_length;
            opt->value = buf;

            if (slash == NULL) {
                break;
            }
            cursor = slash + 1U;
        }
    }

    if (content_format_present) {
        static uint8_t cf_storage[2];
        struct sirena_lwm2m_rfc8323_option *opt;

        if (request.option_count >= SIRENA_LWM2M_RFC8323_OPTION_MAX) {
            return -ENOMEM;
        }
        opt = &request.options[request.option_count++];
        opt->number = SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT;
        if (content_format > 0xFFU) {
            cf_storage[0] = (uint8_t)((content_format >> 8) & 0xFFU);
            cf_storage[1] = (uint8_t)(content_format & 0xFFU);
            opt->length = 2U;
            opt->value = cf_storage;
        } else {
            cf_storage[0] = (uint8_t)(content_format & 0xFFU);
            opt->length = 1U;
            opt->value = cf_storage;
        }
    }

    if (query != NULL) {
        char *cursor = query;

        while (cursor != NULL && *cursor != '\0') {
            char segment[128 + 1U];
            char *amp = strchr(cursor, '&');
            size_t segment_length;

            if (amp != NULL) {
                segment_length = (size_t)(amp - cursor);
                memcpy(segment, cursor, segment_length);
                segment[segment_length] = '\0';
                cursor = amp + 1U;
            } else {
                snprintf(segment, sizeof(segment), "%s", cursor);
                cursor = NULL;
            }

            if (segment[0] != '\0') {
                static uint8_t query_storage[8][CONFIG_SIRENA_LWM2M_COAP_TCP_OPTION_VALUE_MAX];
                uint8_t *buf;
                size_t slen = strlen(segment);

                if (slen > CONFIG_SIRENA_LWM2M_COAP_TCP_OPTION_VALUE_MAX) {
                    return -ENOMEM;
                }
                if (request.option_count >= SIRENA_LWM2M_RFC8323_OPTION_MAX) {
                    return -ENOMEM;
                }
                if (qidx >= 8U) {
                    return -ENOMEM;
                }
                buf = query_storage[qidx++];
                memcpy(buf, segment, slen);

                {
                    struct sirena_lwm2m_rfc8323_option *opt = &request.options[request.option_count++];
                    opt->number = SIRENA_LWM2M_COAP_OPTION_URI_QUERY;
                    opt->length = (uint16_t)slen;
                    opt->value = buf;
                }
            }
        }
    }

    if (payload != NULL && payload_length > 0U) {
        if (payload_length > CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U) {
            return -ENOMEM;
        }
        request.payload = payload;
        request.payload_length = payload_length;
    }

    {
        int enc = sirena_lwm2m_rfc8323_encode(&request, request_inner, sizeof(request_inner),
                                               &request_length);
        if (enc != 0) {
            return enc;
        }
    }

    rc = send_all(client_socket, request_inner, request_length);
    if (rc < 0) {
        return rc;
    }

    deadline = k_uptime_get() + CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS;

    while (true) {
        int64_t remaining = deadline - k_uptime_get();
        int dec;

        coap_tcp_enforce_pmax();

        if (remaining <= 0) {
            coap_tcp_enforce_pmax();
            return -ETIMEDOUT;
        }

        frame_length = recv_frame(client_socket, response_buffer, sizeof(response_buffer),
                                  (int)MIN(remaining,
                                           (int64_t)CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS));
        if (frame_length < 0) {
            if (frame_length == -EMSGSIZE) {
                coap_tcp_answer_too_large(client_socket, recv_buffer, recv_oversized);
                continue;
            }
            coap_tcp_enforce_pmax();
            return frame_length;
        }

        dec = sirena_lwm2m_rfc8323_decode(response_buffer, (size_t)frame_length, &response);
        if (dec != 0) {
            coap_tcp_enforce_pmax();
            return dec;
        }

        if (coap_tcp_is_signalling(&response)) {
            coap_tcp_handle_signalling(&response);
            continue;
        }

        if (coap_tcp_is_request(&response)) {
            coap_tcp_handle_request(&response, client_socket);
            coap_tcp_enforce_pmax();
            continue;
        }

        if (response.token_length != request.token_length ||
            memcmp(response.token, request_token, request.token_length) != 0) {
            if (response.code == COAP_RESPONSE_CODE_CONTENT &&
                coap_tcp_has_option(&response, SIRENA_LWM2M_COAP_OPTION_OBSERVE)) {
                coap_tcp_enforce_pmax();
            }
            continue;
        }

        break;
    }

    if (location != NULL && location_capacity > 0U) {
        extract_location(&response, location, location_capacity);
    }

    return sirena_lwm2m_exchange_status(response.code);
}

static int coap_tcp_register(void)
{
    size_t payload_length = 0U;
    int rc;

    location_path[0] = '\0';

    rc = sirena_lwm2m_exchange_register("T", request_path, sizeof(request_path),
                                         registration_payload, sizeof(registration_payload),
                                         &payload_length);
    if (rc != 0) {
        want_registration = true;
        registered_locally = false;
        (void)sirena_lwm2m_transport_mark_unregistered();
        next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
        reconnect_scheduled = true;
        return rc;
    }

    rc = coap_tcp_request(request_path, COAP_METHOD_POST, true,
                          COAP_CONTENT_FORMAT_APP_LINK_FORMAT,
                          (const uint8_t *)registration_payload, payload_length, location_path,
                          sizeof(location_path));
    if (rc != 0) {
        if (client_socket < 0) {
            coap_tcp_connection_lost();
        } else {
            want_registration = true;
            registered_locally = false;
            (void)sirena_lwm2m_transport_mark_unregistered();
            next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
            reconnect_scheduled = true;
        }
        return rc;
    }

    if (location_path[0] == '\0') {
        return -EPROTO;
    }

    registered_locally = true;
    want_registration = false;
    (void)sirena_lwm2m_transport_mark_registered();

    return 0;
}

static int coap_tcp_update(void)
{
    int rc;

    if (location_path[0] == '\0') {
        return -EINVAL;
    }

    rc = sirena_lwm2m_exchange_update("T", location_path, request_path, sizeof(request_path));
    if (rc != 0) {
        return rc;
    }

    return coap_tcp_request(request_path, COAP_METHOD_POST, true,
                            COAP_CONTENT_FORMAT_APP_LINK_FORMAT, NULL, 0U, NULL, 0U);
}

static int coap_tcp_deregister(void)
{
    int rc;

    if (location_path[0] == '\0') {
        return -EINVAL;
    }

    rc = coap_tcp_request(location_path, COAP_METHOD_DELETE, true,
                          COAP_CONTENT_FORMAT_APP_LINK_FORMAT, NULL, 0U, NULL, 0U);
    if (rc == 0) {
        location_path[0] = '\0';
        registered_locally = false;
        want_registration = false;
    }

    return rc;
}

static int coap_tcp_parse_path(const struct sirena_lwm2m_rfc8323_message *message, uint16_t *path,
                                size_t capacity, size_t *count)
{
    size_t parsed = 0U;
    uint16_t i;

    *count = 0U;

    for (i = 0U; i < message->option_count; ++i) {
        const struct sirena_lwm2m_rfc8323_option *option = &message->options[i];
        uint16_t value = 0U;
        int rc;

        if (option->number != SIRENA_LWM2M_COAP_OPTION_URI_PATH) {
            continue;
        }

        if (parsed >= capacity) {
            return -ENOMEM;
        }

        rc = sirena_lwm2m_endpoint_path_segment((const char *)option->value, option->length, &value);
        if (rc != 0) {
            return rc;
        }

        path[parsed++] = value;
    }

    *count = parsed;

    return 0;
}

static uint16_t coap_tcp_uint_option(const struct sirena_lwm2m_rfc8323_message *message, uint16_t number)
{
    uint16_t i;

    for (i = 0U; i < message->option_count; ++i) {
        uint16_t value = 0U;
        uint16_t j;
        uint16_t length = message->options[i].length;

        if (message->options[i].number != number) {
            continue;
        }
        if (length > 2U) {
            length = 2U;
        }
        for (j = 0U; j < length; ++j) {
            value = (uint16_t)((value << 8) | message->options[i].value[j]);
        }
        return value;
    }
    return 0U;
}

static bool coap_tcp_has_option(const struct sirena_lwm2m_rfc8323_message *message, uint16_t number)
{
    uint16_t i;

    for (i = 0U; i < message->option_count; ++i) {
        if (message->options[i].number == number) {
            return true;
        }
    }
    return false;
}

static uint16_t coap_tcp_uint_value(const struct sirena_lwm2m_rfc8323_option *option)
{
    uint16_t value = 0U;
    uint16_t j;

    for (j = 0U; j < option->length && j < 2U; ++j) {
        value = (uint16_t)((value << 8) | option->value[j]);
    }

    return value;
}

static int coap_tcp_send_code(int fd, uint8_t code, const uint8_t *token, uint8_t token_length)
{
    static uint8_t buffer[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
    static struct sirena_lwm2m_rfc8323_message reply;
    size_t length = 0U;

    memset(&reply, 0, sizeof(reply));
    reply.code = code;
    reply.token = token;
    reply.token_length = token_length;

    if (sirena_lwm2m_rfc8323_encode(&reply, buffer, sizeof(buffer), &length) != 0) {
        return -ENOMEM;
    }

    return send_all(fd, buffer, length);
}

static void coap_tcp_answer_too_large(int fd, const uint8_t *buffer, size_t length)
{
    uint8_t token[SIRENA_LWM2M_RFC8323_TOKEN_MAX];
    uint8_t token_length;
    size_t extended = 0U;
    size_t token_offset;

    if (length >= 2U) {
        switch ((buffer[0] >> 4) & 0x0FU) {
        case 13U:
            extended = 1U;
            break;
        case 14U:
            extended = 2U;
            break;
        case 15U:
            extended = 4U;
            break;
        default:
            break;
        }
    }

    token_offset = 1U + extended + 1U;
    token_length = length >= 2U ? (uint8_t)(buffer[0] & 0x0FU) : 0U;

    if (token_length == 0U || token_length > SIRENA_LWM2M_RFC8323_TOKEN_MAX ||
        token_offset + token_length > length) {
        (void)coap_tcp_send_code(fd, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE, NULL, 0U);
        return;
    }

    memcpy(token, &buffer[token_offset], token_length);

    printk("sirena lwm2m coap/tcp: the frame exceeds the announced maximum message size %u\n",
           (unsigned)CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE);

    (void)coap_tcp_send_code(fd, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE, token, token_length);
}

static void coap_tcp_handle_request(const struct sirena_lwm2m_rfc8323_message *message, int fd)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};
    static uint8_t response_buffer[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
    static struct sirena_lwm2m_rfc8323_message reply;
    uint16_t path[SIRENA_LWM2M_ENDPOINT_PATH_SEGMENTS] = { 0 };
    uint16_t accepted[CONFIG_SIRENA_LWM2M_ACCEPTED_FORMATS_MAX];
    size_t accepted_count = 0U;
    size_t path_count = 0U;
    size_t query_count = 0U;
    size_t length = 0U;
    uint16_t i;
    int rc;

    memset(&reply, 0, sizeof(reply));

    rc = coap_tcp_parse_path(message, path, ARRAY_SIZE(path), &path_count);
    if (rc != 0) {
        (void)coap_tcp_send_code(fd, COAP_RESPONSE_CODE_NOT_FOUND, message->token,
                                 message->token_length);
        return;
    }

    request.code = message->code;
    request.path_count = path_count;
    memcpy(request.path, path, sizeof(path));
    request.content_format_present =
        coap_tcp_has_option(message, SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT);
    request.content_format = request.content_format_present
                                 ? coap_tcp_uint_option(message,
                                                       SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT)
                                 : 0U;
    if (IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL) &&
        path_count >= 3U && path[0] == SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID &&
        path[1] == 0U && path[2] == SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE) {
        request.payload = NULL;
        request.payload_length = 0U;
        request.payload_total_length = 0U;
        request.payload_reader = coap_tcp_payload_reader;
        request.payload_reader_context = &coap_tcp_reader;
    } else {
        request.payload = message->payload;
        request.payload_length = message->payload_length;
        request.payload_total_length = 0U;
        request.payload_reader = NULL;
        request.payload_reader_context = NULL;
    }
    request.payload_block_size = coap_tcp_effective_block_size();
    static uint8_t coap_tcp_block_buffer[CONFIG_SIRENA_LWM2M_COAP_TCP_BLOCK_SIZE];
    request.payload_block_buffer = coap_tcp_block_buffer;
    request.observe_present = coap_tcp_has_option(message, SIRENA_LWM2M_COAP_OPTION_OBSERVE);
    request.observe_value = request.observe_present
                               ? coap_tcp_uint_option(message, SIRENA_LWM2M_COAP_OPTION_OBSERVE)
                               : 0U;
    request.token = message->token;
    request.token_length = message->token_length;
    request.composite_supported = true;
    request.observe_supported = true;

    for (i = 0U; i < message->option_count; ++i) {
        const struct sirena_lwm2m_rfc8323_option *option = &message->options[i];

        if (option->number == SIRENA_LWM2M_COAP_OPTION_ACCEPT) {
            if (accepted_count < ARRAY_SIZE(accepted)) {
                accepted[accepted_count++] = coap_tcp_uint_value(option);
            } else {
                request.accepted_error = true;
            }
            continue;
        }

        if (option->number == SIRENA_LWM2M_COAP_OPTION_URI_QUERY) {
            if (query_count < ARRAY_SIZE(request.query)) {
                request.query[query_count].value = (const char *)option->value;
                request.query[query_count].length = option->length;
                query_count++;
            }
            continue;
        }
    }

    request.accepted = accepted;
    request.accepted_count = accepted_count;
    request.query_count = query_count;

    rc = sirena_lwm2m_endpoint_execute(&request, &response);
    if (rc != 0) {
        (void)coap_tcp_send_code(fd, COAP_RESPONSE_CODE_INTERNAL_ERROR, message->token,
                                 message->token_length);
        return;
    }

    reply.code = response.code;
    reply.token = message->token;
    reply.token_length = message->token_length;
    reply.payload = response.payload;
    reply.payload_length = response.payload_length;

    if (response.observe) {
        struct sirena_lwm2m_rfc8323_option *option = &reply.options[reply.option_count++];

        observe_value[0] = (uint8_t)((response.observe_sequence >> 8) & 0xFFU);
        observe_value[1] = (uint8_t)(response.observe_sequence & 0xFFU);
        option->number = SIRENA_LWM2M_COAP_OPTION_OBSERVE;
        option->length = 2U;
        option->value = observe_value;
    }

    if (response.content_format_present) {
        struct sirena_lwm2m_rfc8323_option *option = &reply.options[reply.option_count++];

        if (response.content_format > 0xFFU) {
            content_format_value[0] = (uint8_t)((response.content_format >> 8) & 0xFFU);
            content_format_value[1] = (uint8_t)(response.content_format & 0xFFU);
            option->length = 2U;
        } else if (response.content_format > 0U) {
            content_format_value[0] = (uint8_t)(response.content_format & 0xFFU);
            option->length = 1U;
        } else {
            option->length = 0U;
        }
        option->number = SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT;
        option->value = content_format_value;
    }

    if (sirena_lwm2m_rfc8323_encode(&reply, response_buffer, sizeof(response_buffer), &length) == 0) {
        (void)send_all(fd, response_buffer, length);
    }
}

static int coap_tcp_fill_byte(int fd, int64_t deadline)
{
    struct zsock_pollfd fds;
    int64_t remaining = deadline - k_uptime_get();
    int wait;
    ssize_t chunk;

    if (remaining <= 0) {
        return -ETIMEDOUT;
    }

    wait = (int)MIN(remaining, (int64_t)CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS);
    fds.fd = fd;
    fds.events = ZSOCK_POLLIN;
    fds.revents = 0;
    if (zsock_poll(&fds, 1, wait) <= 0 || (fds.revents & ZSOCK_POLLIN) == 0) {
        return -ETIMEDOUT;
    }

    chunk = zsock_recv(fd, recv_buffer + recv_used, 1, 0);
    if (chunk == 0) {
        return -ECONNRESET;
    }
    if (chunk < 0) {
        return -errno;
    }
    recv_used += (size_t)chunk;
    return 0;
}

static int coap_tcp_header_ready(size_t *marker_offset, size_t *total_length, size_t *payload_length)
{
    size_t prefix;
    uint8_t tkl;
    uint32_t combined_n;
    size_t combined_start;
    size_t consumed = 0U;
    bool found = false;
    size_t available_combined;

    if (recv_used < 1U) {
        return -ENOMEM;
    }

    {
        uint8_t len_field = (recv_buffer[0] >> 4) & 0x0F;
        size_t ext = 0U;

        if (len_field <= 12U) {
            combined_n = len_field;
            ext = 0U;
        } else if (len_field == 13U) {
            if (recv_used < 2U) {
                return -ENOMEM;
            }
            combined_n = (uint32_t)recv_buffer[1] + 13U;
            ext = 1U;
        } else if (len_field == 14U) {
            if (recv_used < 3U) {
                return -ENOMEM;
            }
            combined_n = (uint32_t)((recv_buffer[1] << 8) | recv_buffer[2]) + 269U;
            ext = 2U;
        } else {
            if (recv_used < 5U) {
                return -ENOMEM;
            }
            combined_n = ((uint32_t)recv_buffer[1] << 24) | ((uint32_t)recv_buffer[2] << 16) |
                         ((uint32_t)recv_buffer[3] << 8) | (uint32_t)recv_buffer[4];
            combined_n += 65805U;
            ext = 4U;
        }
        prefix = 1U + ext;
        tkl = recv_buffer[0] & 0x0F;
        if (tkl > SIRENA_LWM2M_RFC8323_TOKEN_MAX) {
            return -EINVAL;
        }
        if (recv_used < prefix + 1U + tkl) {
            return -ENOMEM;
        }
        combined_start = prefix + 1U + tkl;
        *total_length = combined_start + combined_n;
    }

    if (recv_used < combined_start) {
        return -ENOMEM;
    }

    available_combined = recv_used - combined_start;
    while (consumed < available_combined && consumed < combined_n) {
        if (recv_buffer[combined_start + consumed] == 0xFFU) {
            found = true;
            break;
        }

        uint8_t option_byte = recv_buffer[combined_start + consumed];
        uint8_t delta_nibble = option_byte >> 4;
        uint8_t length_nibble = option_byte & 0x0F;

        if (delta_nibble == 15U || length_nibble == 15U) {
            return -EINVAL;
        }

        size_t ext_delta = 0U;
        if (delta_nibble == 13U) {
            if (combined_start + consumed + 1U >= recv_used) {
                return -ENOMEM;
            }
            ext_delta = 1U;
        } else if (delta_nibble == 14U) {
            if (combined_start + consumed + 2U >= recv_used) {
                return -ENOMEM;
            }
            ext_delta = 2U;
        }
        size_t ext_length = 0U;
        if (length_nibble == 13U) {
            if (combined_start + consumed + 1U + ext_delta >= recv_used) {
                return -ENOMEM;
            }
            ext_length = 1U;
        } else if (length_nibble == 14U) {
            if (combined_start + consumed + 2U + ext_delta >= recv_used) {
                return -ENOMEM;
            }
            ext_length = 2U;
        }

        if (combined_start + consumed + 1U + ext_delta + ext_length > recv_used) {
            return -ENOMEM;
        }

        size_t plen = length_nibble;
        if (length_nibble == 13U) {
            plen = recv_buffer[combined_start + consumed + 1U + ext_delta] + 13U;
        } else if (length_nibble == 14U) {
            plen = ((recv_buffer[combined_start + consumed + 1U + ext_delta] << 8) |
                   recv_buffer[combined_start + consumed + 2U + ext_delta]) + 269U;
        }

        if (consumed + 1U + ext_delta + ext_length + plen > combined_n) {
            return -EINVAL;
        }

        consumed += 1U + ext_delta + ext_length + plen;
    }

    if (!found) {
        if (consumed < combined_n) {
            return -ENOMEM;
        }
        *marker_offset = combined_start + (combined_n > 0U ? combined_n - 1U : 0U);
        *payload_length = 0U;
        return 0;
    }

    *marker_offset = combined_start + consumed;
    *payload_length = combined_n - consumed - 1U;
    return 0;
}

static int coap_tcp_poll(int timeout_ms)
{
    static uint8_t buffer[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
    static struct sirena_lwm2m_rfc8323_message message;
    int frame_length;

    if (client_socket < 0) {
        int64_t now = k_uptime_get();
        if (next_reconnect_ms > now) {
            int64_t wait = next_reconnect_ms - now;
            if (wait > 1000) {
                wait = 1000;
            }
            if (wait > 0) {
                k_msleep((uint32_t)wait);
            }
        }
        (void)coap_tcp_try_reconnect();
        coap_tcp_enforce_pmax();
        return 0;
    }

    if (want_registration) {
        (void)coap_tcp_try_reconnect();
        coap_tcp_enforce_pmax();
        return 0;
    }

    {
        int64_t deadline = k_uptime_get() + timeout_ms;
        size_t marker_offset = 0U;
        size_t total_length = 0U;
        size_t payload_length = 0U;
        int rc;

        while (true) {
            rc = coap_tcp_header_ready(&marker_offset, &total_length, &payload_length);
            if (rc == 0) {
                break;
            }
            if (rc == -ENOMEM) {
                rc = coap_tcp_fill_byte(client_socket, deadline);
                if (rc != 0) {
                    break;
                }
                continue;
            }
            break;
        }

        if (rc != 0) {
            if (rc == -ETIMEDOUT) {
                coap_tcp_enforce_pmax();
                return 0;
            }
            if (rc == -ECONNRESET) {
                coap_tcp_connection_lost();
                coap_tcp_enforce_pmax();
                return 0;
            }
            coap_tcp_connection_lost();
            coap_tcp_enforce_pmax();
            return 0;
        }

        if (total_length > (size_t)CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE) {
            size_t already = recv_used;
            recv_oversized = already;
            recv_used = 0U;
            coap_tcp_answer_too_large(client_socket, recv_buffer, recv_oversized);
            coap_tcp_drain(client_socket, total_length > already ? total_length - already : 0U,
                           deadline);
            coap_tcp_enforce_pmax();
            return 0;
        }

        size_t frame_header_length = marker_offset + 1U;
        if (frame_header_length > sizeof(buffer)) {
            coap_tcp_drain(client_socket, total_length - recv_used, deadline);
            recv_used = 0U;
            coap_tcp_enforce_pmax();
            return 0;
        }

        memcpy(buffer, recv_buffer, frame_header_length);
        memset(buffer + frame_header_length, 0, 1U);

        bool is_firmware = IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL) &&
            false;

        if (sirena_lwm2m_rfc8323_decode(buffer, frame_header_length, &message) != 0) {
            recv_used = 0U;
            coap_tcp_enforce_pmax();
            return 0;
        }

        /* detect firmware path here */
        uint16_t tmp_path[3] = {0};
        size_t tmp_count = 0U;
        int prc = coap_tcp_parse_path(&message, tmp_path, 3, &tmp_count);
        (void)prc;

        is_firmware = IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL) &&
            tmp_count >= 3U && tmp_path[0] == SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID &&
            tmp_path[1] == 0U && tmp_path[2] == SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE;

        if (!is_firmware) {
            size_t need = total_length - recv_used;
            if (recv_used + need > sizeof(recv_buffer)) {
                size_t already = recv_used;
                recv_used = 0U;
                coap_tcp_answer_too_large(client_socket, recv_buffer, already);
                coap_tcp_drain(client_socket, total_length - already, deadline);
                coap_tcp_enforce_pmax();
                return 0;
            }
            while (recv_used < total_length) {
                ssize_t got = zsock_recv(client_socket, recv_buffer + recv_used,
                                          total_length - recv_used, 0);
                if (got <= 0) {
                    break;
                }
                recv_used += (size_t)got;
            }
            frame_length = (int)total_length;
            memcpy(buffer, recv_buffer, total_length);
            recv_used = 0U;
        } else {
            coap_tcp_reader.buffered = recv_buffer + marker_offset + 1U;
            coap_tcp_reader.buffered_length = recv_used > marker_offset + 1U ? recv_used - marker_offset - 1U : 0U;
            coap_tcp_reader.buffered_offset = 0U;
            coap_tcp_reader.fd = client_socket;
            coap_tcp_reader.socket_remaining = payload_length > coap_tcp_reader.buffered_length
                                                  ? payload_length - coap_tcp_reader.buffered_length
                                                  : 0U;
            memset(buffer, 0, sizeof(buffer));
            frame_length = (int)frame_header_length;
            memcpy(buffer, recv_buffer, frame_header_length);
            recv_used = 0U;
        }

        if (sirena_lwm2m_rfc8323_decode(buffer, is_firmware ? frame_header_length : total_length, &message) != 0) {
            coap_tcp_enforce_pmax();
            return 0;
        }
    }


    if (coap_tcp_is_signalling(&message)) {
        coap_tcp_handle_signalling(&message);
        coap_tcp_enforce_pmax();
        return 0;
    }

    if (coap_tcp_is_request(&message)) {
        coap_tcp_handle_request(&message, client_socket);
    } else if (message.code == COAP_RESPONSE_CODE_CONTENT &&
               coap_tcp_has_option(&message, SIRENA_LWM2M_COAP_OPTION_OBSERVE)) {
        coap_tcp_enforce_pmax();
    }

    coap_tcp_enforce_pmax();

    return 0;
}

static uint8_t coap_tcp_notify_payload[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];

static int coap_tcp_notify(uint16_t object_id, uint16_t instance_id, uint16_t resource_id)
{
    size_t i;
    int sent = 0;

    if (client_socket < 0) {
        return -ENOTSUP;
    }

    for (i = 0U; i < CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS; ++i) {
        struct sirena_lwm2m_endpoint_observer *observer = sirena_lwm2m_endpoint_observer_at(i);
        size_t length = sizeof(coap_tcp_notify_payload);
        static uint8_t observe_seq[2];
        static uint8_t content_format[2];
        int rc;

        if (observer == NULL || !observer->used) {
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
                                        observer->content_format, coap_tcp_notify_payload, &length);
        if (rc != 0) {
            continue;
        }

        observer->sequence++;

        {
            static uint8_t buffer[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
            static struct sirena_lwm2m_rfc8323_message reply;
            size_t encoded_length = 0U;
            struct sirena_lwm2m_rfc8323_option *option;

            memset(&reply, 0, sizeof(reply));
            reply.code = COAP_RESPONSE_CODE_CONTENT;
            reply.token = observer->token;
            reply.token_length = observer->token_length;
            reply.payload = coap_tcp_notify_payload;
            reply.payload_length = length;

            observe_seq[0] = (uint8_t)((observer->sequence >> 8) & 0xFFU);
            observe_seq[1] = (uint8_t)(observer->sequence & 0xFFU);
            option = &reply.options[reply.option_count++];
            option->number = SIRENA_LWM2M_COAP_OPTION_OBSERVE;
            option->length = 2U;
            option->value = observe_seq;

            if (observer->content_format > 0xFFU) {
                content_format[0] = (uint8_t)((observer->content_format >> 8) & 0xFFU);
                content_format[1] = (uint8_t)(observer->content_format & 0xFFU);
                reply.options[reply.option_count].length = 2U;
            } else if (observer->content_format > 0U) {
                content_format[0] = (uint8_t)(observer->content_format & 0xFFU);
                reply.options[reply.option_count].length = 1U;
            } else {
                reply.options[reply.option_count].length = 0U;
            }
            reply.options[reply.option_count].number = SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT;
            reply.options[reply.option_count].value = content_format;
            reply.option_count++;

            rc = sirena_lwm2m_rfc8323_encode(&reply, buffer, sizeof(buffer), &encoded_length);
            if (rc != 0) {
                continue;
            }

            rc = send_all(client_socket, buffer, encoded_length);
            if (rc < 0) {
                continue;
            }
        }

        observer->last_notify_ms = k_uptime_get();
        sent++;
    }

    return sent;
}

static void coap_tcp_enforce_pmax(void)
{
    size_t i;
    bool handled[CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS] = { false };

    for (i = 0U; i < CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS; ++i) {
        struct sirena_lwm2m_endpoint_observer *observer = sirena_lwm2m_endpoint_observer_at(i);
        struct sirena_lwm2m_resource_attributes attrs;
        int64_t now;
        size_t j;
        bool already = false;

        if (observer == NULL || !observer->used) {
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

            if (handled[j] && previous != NULL && previous->used &&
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

        (void)coap_tcp_notify(observer->object_id, observer->instance_id,
                              observer->resource_id);
        handled[i] = true;
    }
}

static int coap_tcp_send(const struct sirena_lwm2m_send_record *records, size_t count)
{
    static uint8_t send_payload[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];
    char path[CONFIG_SIRENA_LWM2M_COAP_TCP_PATH_MAX + 1U];
    const char *endpoint_name = sirena_lwm2m_transport_endpoint_name();
    size_t length = sizeof(send_payload);
    int written;
    int rc;

    if (records == NULL || count == 0U) {
        return -EINVAL;
    }

    rc = sirena_lwm2m_protocol_send_encode(records, count, send_payload, &length);
    if (rc != 0) {
        return rc;
    }

    if (endpoint_name[0] == '\0') {
        return -EINVAL;
    }

    written = snprintf(path, sizeof(path), "dp?ep=%s", endpoint_name);
    if (written < 0 || (size_t)written >= sizeof(path)) {
        return -ENOMEM;
    }

    return coap_tcp_request(path, COAP_METHOD_POST, true, SIRENA_LWM2M_CF_SENML_JSON,
                            send_payload, length, NULL, 0U);
}

const struct sirena_lwm2m_transport_ops sirena_lwm2m_coap_tcp_transport_ops = {
    .register_client = coap_tcp_register,
    .update = coap_tcp_update,
    .deregister = coap_tcp_deregister,
    .poll = coap_tcp_poll,
    .notify = coap_tcp_notify,
    .send = coap_tcp_send,
};

static int csm_exchange(void)
{
    static uint8_t response[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 128U];
    static struct sirena_lwm2m_rfc8323_message server;
    int64_t deadline;
    int frame_length;
    int rc;

    rc = coap_tcp_send_capability();
    if (rc < 0) {
        return rc;
    }

    deadline = k_uptime_get() + CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS;

    while (true) {
        int64_t remaining = deadline - k_uptime_get();
        int dec;

        coap_tcp_enforce_pmax();

        if (remaining <= 0) {
            coap_tcp_enforce_pmax();
            return -ETIMEDOUT;
        }

        frame_length = recv_frame(client_socket, response, sizeof(response),
                                  (int)MIN(remaining,
                                           (int64_t)CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS));
        if (frame_length < 0) {
            return frame_length;
        }

        dec = sirena_lwm2m_rfc8323_decode(response, (size_t)frame_length, &server);
        if (dec != 0) {
            return dec;
        }

        if (server.code == SIRENA_LWM2M_RFC8323_CODE_CSM) {
            capability_answered = true;
            rc = coap_tcp_send_capability();
            if (rc < 0) {
                return rc;
            }
            return 0;
        }

        if (coap_tcp_is_signalling(&server)) {
            coap_tcp_handle_signalling(&server);
            continue;
        }

        return -EPROTO;
    }
}

static int coap_tcp_try_reconnect(void)
{
    int rc;

    if (client_socket >= 0) {
        if (!want_registration) {
            return 0;
        }

        if (next_reconnect_ms != 0 && k_uptime_get() < next_reconnect_ms) {
            return -EAGAIN;
        }

        reconnect_scheduled = false;

        rc = coap_tcp_register();
        if (rc == 0) {
            want_registration = false;
            registered_locally = true;
            reconnect_backoff_ms = COAP_TCP_RECONNECT_BACKOFF_MIN_MS;
            next_reconnect_ms = 0;
            return 0;
        }

        reconnect_backoff_ms *= 2U;
        if (reconnect_backoff_ms > COAP_TCP_RECONNECT_BACKOFF_MAX_MS) {
            reconnect_backoff_ms = COAP_TCP_RECONNECT_BACKOFF_MAX_MS;
        }
        next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
        reconnect_scheduled = true;
        return rc;
    }

    if (next_reconnect_ms != 0 && k_uptime_get() < next_reconnect_ms) {
        return -EAGAIN;
    }

    reconnect_scheduled = false;

    rc = sirena_lwm2m_coap_tcp_start_engine();
    if (rc != 0) {
        reconnect_backoff_ms *= 2U;
        if (reconnect_backoff_ms > COAP_TCP_RECONNECT_BACKOFF_MAX_MS) {
            reconnect_backoff_ms = COAP_TCP_RECONNECT_BACKOFF_MAX_MS;
        }
        next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
        reconnect_scheduled = true;
        return rc;
    }

    if (want_registration) {
        rc = coap_tcp_register();
        if (rc == 0) {
            want_registration = false;
            registered_locally = true;
            reconnect_backoff_ms = COAP_TCP_RECONNECT_BACKOFF_MIN_MS;
            next_reconnect_ms = 0;
        } else {
            next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
            reconnect_scheduled = true;
            return rc;
        }
    }

    return 0;
}

int sirena_lwm2m_coap_tcp_start_engine(void)
{
    struct net_sockaddr_storage storage;
    struct net_sockaddr *server;
    int rc;

    rc = security_mode_check();
    if (rc != 0) {
        return rc;
    }

    if (transport_started) {
        return 0;
    }

    rc = sirena_lwm2m_protocol_init();
    if (rc != 0) {
        return rc;
    }

    rc = sirena_lwm2m_exchange_server_address(&storage, SIRENA_LWM2M_URI_SCHEME_COAP_TCP);
    if (rc != 0) {
        return rc;
    }

    client_socket = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);
    if (client_socket < 0) {
        return -errno;
    }

    recv_used = 0U;

    {
        struct timeval receive_timeout = {
            .tv_sec = CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS / 1000,
            .tv_usec = (CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS % 1000) * 1000,
        };

        (void)zsock_setsockopt(client_socket, SOL_SOCKET, SO_RCVTIMEO, &receive_timeout,
                               sizeof(receive_timeout));
    }

    server = (struct net_sockaddr *)&storage;

    {
        int flags = zsock_fcntl(client_socket, F_GETFL, 0);

        if (flags >= 0) {
            (void)zsock_fcntl(client_socket, F_SETFL, flags | O_NONBLOCK);
        }

        rc = zsock_connect(client_socket, server, sizeof(struct net_sockaddr_in));
        if (rc != 0 && errno != EINPROGRESS) {
            (void)zsock_close(client_socket);
            client_socket = -1;
            return -errno;
        }

        if (rc != 0) {
            struct zsock_pollfd fds;
            int ready;

            fds.fd = client_socket;
            fds.events = ZSOCK_POLLOUT;
            fds.revents = 0;
            ready = zsock_poll(&fds, 1, CONFIG_SIRENA_LWM2M_COAP_TCP_RESPONSE_TIMEOUT_MS);
            if (ready <= 0) {
                (void)zsock_close(client_socket);
                client_socket = -1;
                return ready == 0 ? -ETIMEDOUT : -errno;
            }

            {
                int socket_error = 0;
                socklen_t length = sizeof(socket_error);

                (void)zsock_getsockopt(client_socket, SOL_SOCKET, SO_ERROR, &socket_error, &length);
                if (socket_error != 0) {
                    (void)zsock_close(client_socket);
                    client_socket = -1;
                    return -socket_error;
                }
            }
        }

        flags = zsock_fcntl(client_socket, F_GETFL, 0);
        if (flags >= 0) {
            (void)zsock_fcntl(client_socket, F_SETFL, flags & ~O_NONBLOCK);
        }
    }

    rc = csm_exchange();
    if (rc != 0) {
        (void)zsock_close(client_socket);
        client_socket = -1;
        return rc;
    }

    sirena_lwm2m_endpoint_observers_reset();
    transport_started = true;
    reconnect_backoff_ms = COAP_TCP_RECONNECT_BACKOFF_MIN_MS;
    reconnect_scheduled = false;
    next_reconnect_ms = 0;
    return 0;
}

int sirena_lwm2m_coap_tcp_stop_engine(void)
{
    if (client_socket >= 0) {
        (void)zsock_close(client_socket);
        client_socket = -1;
    }

    recv_used = 0U;
    sirena_lwm2m_endpoint_observers_reset();
    capability_answered = false;
    location_path[0] = '\0';
    transport_started = false;
    return 0;
}

int sirena_lwm2m_coap_tcp_set_endpoint_name(const char *name)
{
    return sirena_lwm2m_transport_set_endpoint_name(name);
}

int sirena_lwm2m_coap_tcp_start(void)
{
    int rc;

    rc = sirena_lwm2m_transport_engine_ensure();
    if (rc != 0) {
        return rc;
    }

    return sirena_lwm2m_engine_submit(SIRENA_LWM2M_ENGINE_OPERATION_START_COAP_TCP, NULL);
}

int sirena_lwm2m_coap_tcp_stop(void)
{
    if (sirena_lwm2m_engine_thread_id() == NULL) {
        return 0;
    }

    return sirena_lwm2m_engine_submit(SIRENA_LWM2M_ENGINE_OPERATION_STOP_COAP_TCP, NULL);
}

int sirena_lwm2m_coap_tcp_get_location_path(char *buffer, size_t *length)
{
    size_t capacity;
    size_t produced;

    if (buffer == NULL || length == NULL) {
        return -EINVAL;
    }
    capacity = *length;
    if (capacity == 0U) {
        return -ENOMEM;
    }

    produced = strlen(location_path);
    if (produced >= capacity) {
        return -ENOMEM;
    }

    memcpy(buffer, location_path, produced + 1U);
    *length = produced;
    return 0;
}
