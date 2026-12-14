#include "sirena_lwm2m_bindings.h"
#include "sirena_lwm2m_exchange.h"
#include "sirena_lwm2m_credentials.h"
#include "sirena_lwm2m_endpoint.h"
#include "sirena_lwm2m_rfc8323.h"
#include <sirena/lwm2m/block_option.h>
#include <sirena/lwm2m/coap_tls.h>
#include <sirena/lwm2m/engine.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/protocol.h>
#include <sirena/lwm2m/transport.h>
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#include <sirena/lwm2m/firmware_update.h>
#endif
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/tls_credentials.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define SIRENA_LWM2M_SECURITY_OBJECT_ID 0U
#define SIRENA_LWM2M_SECURITY_MODE_RESOURCE 2U

#define COAP_TLS_RECONNECT_BACKOFF_MIN_MS 1000U
#define COAP_TLS_RECONNECT_BACKOFF_MAX_MS 30000U

#define COAP_TLS_PAYLOAD_MAX (CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX)
#define COAP_TLS_SEND_MAX                                                        \
    ((CONFIG_SIRENA_LWM2M_REGISTRATION_PAYLOAD_MAX > COAP_TLS_PAYLOAD_MAX        \
          ? CONFIG_SIRENA_LWM2M_REGISTRATION_PAYLOAD_MAX                         \
          : COAP_TLS_PAYLOAD_MAX) +                                               \
     CONFIG_SIRENA_LWM2M_COAP_TLS_PATH_MAX + 64U)
#define COAP_TLS_RECV_BUFFER_MAX (512U)
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#define COAP_TLS_CHUNK_MAX                                                        \
    (CONFIG_SIRENA_LWM2M_COAP_TLS_BLOCK_SIZE > COAP_TLS_PAYLOAD_MAX              \
         ? CONFIG_SIRENA_LWM2M_COAP_TLS_BLOCK_SIZE                               \
         : COAP_TLS_PAYLOAD_MAX)
#else
#define COAP_TLS_CHUNK_MAX (COAP_TLS_PAYLOAD_MAX)
#endif

static void coap_tls_handle_request(struct sirena_lwm2m_rfc8323_message *message, int fd);
static void coap_tls_answer_too_large(int fd, const uint8_t *token, uint8_t token_length);
static void coap_tls_answer_payload_too_large(int fd, const uint8_t *token, uint8_t token_length);
static void coap_tls_refuse_oversized(int fd, const struct sirena_lwm2m_rfc8323_message *message,
                                      int64_t deadline);
static void coap_tls_refuse_payload(int fd, const struct sirena_lwm2m_rfc8323_message *message,
                                    int64_t deadline);
static ssize_t coap_tls_read_bytes(int fd, uint8_t *buffer, size_t length, int64_t deadline);
static void coap_tls_enforce_pmax(void);
static int coap_tls_try_reconnect(void);
static bool coap_tls_has_option(const struct sirena_lwm2m_rfc8323_message *message, uint16_t number);

static bool transport_started;
static int client_socket = -1;
static char location_path[CONFIG_SIRENA_LWM2M_LOCATION_PATH_MAX + 1U];
static char request_path[CONFIG_SIRENA_LWM2M_COAP_TLS_PATH_MAX + 1U];
static char registration_payload[CONFIG_SIRENA_LWM2M_REGISTRATION_PAYLOAD_MAX + 1U];
static uint32_t token_counter = 0x12345678U;
static bool capability_answered;
static bool registered_locally;
static bool want_registration;
static bool reconnect_scheduled;
static uint32_t reconnect_backoff_ms = COAP_TLS_RECONNECT_BACKOFF_MIN_MS;
static int64_t next_reconnect_ms;
static uint8_t observe_value[2];
static uint8_t content_format_value[2];
static uint8_t block_option_value[4];
struct coap_tls_stream {
    int fd;
    const uint8_t *buffered;
    size_t buffered_length;
    size_t buffered_offset;
    size_t socket_remaining;
    bool failed;
};

static size_t coap_tls_payload_reader(void *context, void *buffer, size_t size)
{
    struct coap_tls_stream *stream = context;
    size_t total = 0U;

    while (total < size) {
        if (stream->buffered_offset < stream->buffered_length) {
            size_t n = stream->buffered_length - stream->buffered_offset;

            if (n > size - total) {
                n = size - total;
            }
            memcpy((uint8_t *)buffer + total, stream->buffered + stream->buffered_offset, n);
            stream->buffered_offset += n;
            total += n;
            continue;
        }

        if (stream->socket_remaining == 0U) {
            break;
        }

        {
            size_t want = size - total;
            ssize_t got;

            if (want > stream->socket_remaining) {
                want = stream->socket_remaining;
            }

            got = coap_tls_read_bytes(stream->fd, (uint8_t *)buffer + total, want,
                                      k_uptime_get() +
                                          CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS);
            if (got <= 0) {
                stream->failed = true;
                break;
            }

            stream->socket_remaining -= (size_t)got;
            total += (size_t)got;
        }
    }

    return total;
}

static size_t coap_tls_effective_block_size(void)
{
    size_t configured = CONFIG_SIRENA_LWM2M_COAP_TLS_BLOCK_SIZE;

    if (configured > COAP_TLS_PAYLOAD_MAX) {
        configured = COAP_TLS_PAYLOAD_MAX;
    }

    return sirena_lwm2m_block_effective_size(configured,
                                             CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE);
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
        printk("sirena lwm2m coap/tls: the pre-shared-key security mode is not supported on this "
               "transport\n");
        return -ENOTSUP;
    }
    if (mode == SIRENA_LWM2M_SECURITY_MODE_RPK) {
        printk("sirena lwm2m coap/tls: the raw public key security mode is not supported on this "
               "transport\n");
        return -ENOTSUP;
    }
    if (mode == SIRENA_LWM2M_SECURITY_MODE_CERTIFICATE_EST) {
        printk("sirena lwm2m coap/tls: the certificate security mode with EST is not supported on "
               "this transport\n");
        return -ENOTSUP;
    }
    if (mode == SIRENA_LWM2M_SECURITY_MODE_NOSEC) {
        if (!IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_NOSEC)) {
            printk("sirena lwm2m coap/tls: the no-security mode needs the development gate\n");
            return -EPERM;
        }
        return 0;
    }
    if (mode != SIRENA_LWM2M_SECURITY_MODE_CERTIFICATE) {
        printk("sirena lwm2m coap/tls: the security mode %lld is not supported on this "
               "transport\n", (long long)mode);
        return -ENOTSUP;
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

static uint8_t recv_buffer[COAP_TLS_RECV_BUFFER_MAX];
static size_t recv_used = 0U;
static uint8_t chunk_buffer[COAP_TLS_CHUNK_MAX];
static uint8_t block_delivery_buffer[COAP_TLS_CHUNK_MAX];
static size_t payload_received = 0U;

static size_t coap_tls_drain(int fd, size_t remaining, int64_t deadline)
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

    return remaining;
}

static ssize_t coap_tls_read_bytes(int fd, uint8_t *buffer, size_t length, int64_t deadline)
{
    struct zsock_pollfd fds;
    int64_t remaining = deadline - k_uptime_get();
    int wait;
    ssize_t got;

    if (length == 0U) {
        return 0;
    }

    if (remaining <= 0) {
        return -ETIMEDOUT;
    }

    wait = (int)MIN(remaining, (int64_t)1000);
    fds.fd = fd;
    fds.events = ZSOCK_POLLIN;
    fds.revents = 0;
    if (zsock_poll(&fds, 1, wait) <= 0 || (fds.revents & ZSOCK_POLLIN) == 0) {
        return -ETIMEDOUT;
    }

    got = zsock_recv(fd, buffer, length, 0);
    if (got == 0) {
        return -ECONNRESET;
    }
    if (got < 0) {
        return -errno;
    }

    return got;
}

static int coap_tls_fill(int fd, int64_t deadline)
{
    ssize_t got = coap_tls_read_bytes(fd, recv_buffer + recv_used,
                                      sizeof(recv_buffer) - recv_used, deadline);

    if (got <= 0) {
        return (int)got;
    }

    recv_used += (size_t)got;
    return 0;
}

static int coap_tls_receive_header(int fd, int timeout_ms,
                                   struct sirena_lwm2m_rfc8323_message *message)
{
    int64_t deadline = k_uptime_get() + timeout_ms;

    while (true) {
        int rc = sirena_lwm2m_rfc8323_decode_header(recv_buffer, recv_used, message);

        if (rc == 0) {
            return 0;
        }
        if (rc != -ENOMEM) {
            return rc;
        }
        if (recv_used >= sizeof(recv_buffer)) {
            return -EMSGSIZE;
        }

        rc = coap_tls_fill(fd, deadline);
        if (rc != 0) {
            return rc;
        }
    }
}

static size_t coap_tls_buffered_payload(const struct sirena_lwm2m_rfc8323_message *message)
{
    size_t buffered = recv_used > message->header_length ? recv_used - message->header_length : 0U;

    if (buffered > message->payload_length) {
        buffered = message->payload_length;
    }

    return buffered;
}

static int coap_tls_receive_payload(int fd, struct sirena_lwm2m_rfc8323_message *message,
                                    int64_t deadline)
{
    size_t buffered = coap_tls_buffered_payload(message);

    if (message->payload_length > COAP_TLS_PAYLOAD_MAX) {
        return -EMSGSIZE;
    }

    if (payload_received == 0U && buffered > 0U) {
        memcpy(chunk_buffer, &recv_buffer[message->header_length], buffered);
        payload_received = buffered;
    }

    while (payload_received < message->payload_length) {
        ssize_t got = coap_tls_read_bytes(fd, chunk_buffer + payload_received,
                                          message->payload_length - payload_received, deadline);

        if (got <= 0) {
            return (int)got;
        }

        payload_received += (size_t)got;
    }

    if (message->payload_length > 0U) {
        message->payload = chunk_buffer;
    }

    return 0;
}

static size_t coap_tls_consumed(const struct sirena_lwm2m_rfc8323_message *message)
{
    return message->header_length + coap_tls_buffered_payload(message);
}

static void coap_tls_release_frame(size_t consumed)
{
    payload_received = 0U;

    if (recv_used > consumed) {
        memmove(recv_buffer, recv_buffer + consumed, recv_used - consumed);
        recv_used -= consumed;
    } else {
        recv_used = 0U;
        payload_received = 0U;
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

static int coap_tls_send_capability(void)
{
    static const uint8_t value[2] = {
        (uint8_t)(CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE >> 8),
        (uint8_t)(CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE & 0xFFU),
    };
    static uint8_t buffer[COAP_TLS_SEND_MAX];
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

static int coap_tls_send_pong(const struct sirena_lwm2m_rfc8323_message *message)
{
    static uint8_t buffer[COAP_TLS_SEND_MAX];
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

static bool coap_tls_is_signalling(const struct sirena_lwm2m_rfc8323_message *message)
{
    return message->code == SIRENA_LWM2M_RFC8323_CODE_CSM ||
           message->code == SIRENA_LWM2M_RFC8323_CODE_PING ||
           message->code == SIRENA_LWM2M_RFC8323_CODE_PONG ||
           message->code == SIRENA_LWM2M_RFC8323_CODE_RELEASE ||
           message->code == SIRENA_LWM2M_RFC8323_CODE_ABORT;
}

static bool coap_tls_is_request(const struct sirena_lwm2m_rfc8323_message *message)
{
    return message->code >= COAP_METHOD_GET && message->code <= COAP_METHOD_IPATCH;
}

static void coap_tls_connection_lost(void)
{
    if (client_socket >= 0) {
        (void)zsock_close(client_socket);
        client_socket = -1;
    }

    recv_used = 0U;
    payload_received = 0U;
    capability_answered = false;
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    (void)sirena_lwm2m_firmware_update_abort_transfer();
#endif
    sirena_lwm2m_endpoint_blocks_reset();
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

static void coap_tls_handle_signalling(const struct sirena_lwm2m_rfc8323_message *message)
{
    switch (message->code) {
    case SIRENA_LWM2M_RFC8323_CODE_CSM:
        if (!capability_answered) {
            capability_answered = true;
            (void)coap_tls_send_capability();
        }
        break;
    case SIRENA_LWM2M_RFC8323_CODE_PING:
        (void)coap_tls_send_pong(message);
        break;
    case SIRENA_LWM2M_RFC8323_CODE_RELEASE:
    case SIRENA_LWM2M_RFC8323_CODE_ABORT:
        coap_tls_connection_lost();
        break;
    default:
        break;
    }
}

static int coap_tls_request(const char *path, enum coap_method method,
                            bool content_format_present, uint16_t content_format,
                            const uint8_t *payload, size_t payload_length, char *location,
                            size_t location_capacity)
{
    static struct sirena_lwm2m_rfc8323_message request;
    static uint8_t request_inner[COAP_TLS_SEND_MAX];
    size_t request_length = 0U;
    char *query;
    static char path_copy[CONFIG_SIRENA_LWM2M_COAP_TLS_PATH_MAX + 1U];
    int rc;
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
            if (segment_length > CONFIG_SIRENA_LWM2M_COAP_TLS_OPTION_VALUE_MAX) {
                return -ENOMEM;
            }
            if (request.option_count >= SIRENA_LWM2M_RFC8323_OPTION_MAX) {
                return -ENOMEM;
            }

            static uint8_t segment_storage[8][CONFIG_SIRENA_LWM2M_COAP_TLS_OPTION_VALUE_MAX];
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
                static uint8_t query_storage[8][CONFIG_SIRENA_LWM2M_COAP_TLS_OPTION_VALUE_MAX];
                uint8_t *buf;
                size_t slen = strlen(segment);

                if (slen > CONFIG_SIRENA_LWM2M_COAP_TLS_OPTION_VALUE_MAX) {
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
        if (payload_length > COAP_TLS_SEND_MAX) {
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

    deadline = k_uptime_get() + CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS;

    while (true) {
        int64_t remaining = deadline - k_uptime_get();
        int dec;

        coap_tls_enforce_pmax();

        if (remaining <= 0) {
            coap_tls_enforce_pmax();
            return -ETIMEDOUT;
        }

        dec = coap_tls_receive_header(
            client_socket,
            (int)MIN(remaining, (int64_t)CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS),
            &response);
        if (dec != 0) {
            if (dec == -EMSGSIZE) {
                coap_tls_refuse_oversized(client_socket, &response, deadline);
                continue;
            }
            coap_tls_connection_lost();
            coap_tls_enforce_pmax();
            return dec;
        }

        if (response.frame_length > (size_t)CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE) {
            coap_tls_refuse_oversized(client_socket, &response, deadline);
            continue;
        }

        if (coap_tls_is_request(&response)) {
            coap_tls_handle_request(&response, client_socket);
            coap_tls_enforce_pmax();
            continue;
        }

        dec = coap_tls_receive_payload(client_socket, &response, deadline);
        if (dec != 0) {
            if (dec == -EMSGSIZE) {
                coap_tls_refuse_payload(client_socket, &response, deadline);
                continue;
            }
            if (dec != -ETIMEDOUT) {
                coap_tls_connection_lost();
            }
            coap_tls_enforce_pmax();
            return dec;
        }

        if (coap_tls_is_signalling(&response)) {
            coap_tls_handle_signalling(&response);
            coap_tls_release_frame(coap_tls_consumed(&response));
            continue;
        }

        if (response.token_length != request.token_length ||
            memcmp(response.token, request_token, request.token_length) != 0) {
            if (response.code == COAP_RESPONSE_CODE_CONTENT &&
                coap_tls_has_option(&response, SIRENA_LWM2M_COAP_OPTION_OBSERVE)) {
                coap_tls_enforce_pmax();
            }
            coap_tls_release_frame(coap_tls_consumed(&response));
            continue;
        }

        if (location != NULL && location_capacity > 0U) {
            extract_location(&response, location, location_capacity);
        }

        coap_tls_release_frame(coap_tls_consumed(&response));
        break;
    }

    return sirena_lwm2m_exchange_status(response.code);
}

static int coap_tls_register(void)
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

    rc = coap_tls_request(request_path, COAP_METHOD_POST, true,
                          COAP_CONTENT_FORMAT_APP_LINK_FORMAT,
                          (const uint8_t *)registration_payload, payload_length, location_path,
                          sizeof(location_path));
    if (rc != 0) {
        if (client_socket < 0) {
            coap_tls_connection_lost();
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

static int coap_tls_update(void)
{
    int rc;

    if (location_path[0] == '\0') {
        return -EINVAL;
    }

    rc = sirena_lwm2m_exchange_update("T", location_path, request_path, sizeof(request_path));
    if (rc != 0) {
        return rc;
    }

    return coap_tls_request(request_path, COAP_METHOD_POST, true,
                            COAP_CONTENT_FORMAT_APP_LINK_FORMAT, NULL, 0U, NULL, 0U);
}

static int coap_tls_deregister(void)
{
    int rc;

    if (location_path[0] == '\0') {
        return -EINVAL;
    }

    rc = coap_tls_request(location_path, COAP_METHOD_DELETE, true,
                          COAP_CONTENT_FORMAT_APP_LINK_FORMAT, NULL, 0U, NULL, 0U);
    if (rc == 0) {
        location_path[0] = '\0';
        registered_locally = false;
        want_registration = false;
    }

    return rc;
}

static int coap_tls_parse_path(const struct sirena_lwm2m_rfc8323_message *message, uint16_t *path,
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

static uint32_t coap_tls_uint_option(const struct sirena_lwm2m_rfc8323_message *message, uint16_t number,
                                    uint8_t width)
{
    uint16_t i;

    for (i = 0U; i < message->option_count; ++i) {
        uint32_t value = 0U;
        uint16_t j;
        uint16_t length = message->options[i].length;

        if (message->options[i].number != number) {
            continue;
        }
        if (length > width) {
            length = width;
        }
        for (j = 0U; j < length; ++j) {
            value = (value << 8) | message->options[i].value[j];
        }
        return value;
    }
    return 0U;
}

static bool coap_tls_has_option(const struct sirena_lwm2m_rfc8323_message *message, uint16_t number)
{
    uint16_t i;

    for (i = 0U; i < message->option_count; ++i) {
        if (message->options[i].number == number) {
            return true;
        }
    }
    return false;
}

static uint32_t coap_tls_uint_value(const struct sirena_lwm2m_rfc8323_option *option, uint8_t width)
{
    uint32_t value = 0U;
    uint16_t j;

    for (j = 0U; j < option->length && j < width; ++j) {
        value = (value << 8) | option->value[j];
    }

    return value;
}

static int coap_tls_send_code(int fd, uint8_t code, const uint8_t *token, uint8_t token_length)
{
    static uint8_t buffer[COAP_TLS_SEND_MAX];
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

static void coap_tls_answer_too_large(int fd, const uint8_t *token, uint8_t token_length)
{
    printk("sirena lwm2m coap/tls: the frame exceeds the announced maximum message size %u\n",
           (unsigned)CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE);

    (void)coap_tls_send_code(fd, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE, token, token_length);
}

static void coap_tls_answer_payload_too_large(int fd, const uint8_t *token, uint8_t token_length)
{
    printk("sirena lwm2m coap/tls: the payload of the frame does not fit the receive buffer\n");

    (void)coap_tls_send_code(fd, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE, token, token_length);
}

static void coap_tls_refuse_oversized(int fd, const struct sirena_lwm2m_rfc8323_message *message,
                                      int64_t deadline)
{
    size_t in_buffer;

    if (message->frame_length == 0U) {
        coap_tls_connection_lost();
        return;
    }

    in_buffer = recv_used > message->frame_length ? message->frame_length : recv_used;
    coap_tls_answer_too_large(fd, message->token, message->token_length);
    if (coap_tls_drain(fd, message->frame_length - in_buffer, deadline) != 0U) {
        coap_tls_connection_lost();
        return;
    }
    coap_tls_release_frame(in_buffer);
}

static void coap_tls_refuse_payload(int fd, const struct sirena_lwm2m_rfc8323_message *message,
                                    int64_t deadline)
{
    size_t in_buffer = message->header_length + coap_tls_buffered_payload(message);

    coap_tls_answer_payload_too_large(fd, message->token, message->token_length);
    if (coap_tls_drain(fd, message->frame_length > in_buffer ? message->frame_length - in_buffer : 0U,
                        deadline) != 0U) {
        coap_tls_connection_lost();
        return;
    }
    coap_tls_release_frame(in_buffer);
}

static void coap_tls_append_block_option(struct sirena_lwm2m_rfc8323_message *reply,
                                          uint16_t option_number, uint32_t number,
                                          bool more, size_t size)
{
    struct sirena_lwm2m_block_option block = {0};
    uint8_t exponent = 0U;
    size_t value_length = 0U;

    block.number = number;
    block.more = more;
    if (sirena_lwm2m_block_option_exponent(size, &exponent) != 0) {
        return;
    }
    block.size_exponent = exponent;
    if (sirena_lwm2m_block_option_encode_bytes(&block, block_option_value, sizeof(block_option_value),
                                                &value_length) != 0) {
        return;
    }

    {
        struct sirena_lwm2m_rfc8323_option *option = &reply->options[reply->option_count++];

        option->number = option_number;
        option->length = (uint16_t)value_length;
        option->value = block_option_value;
    }
}

static void coap_tls_handle_request(struct sirena_lwm2m_rfc8323_message *message, int fd)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};
    static uint8_t response_buffer[COAP_TLS_SEND_MAX];
    static struct sirena_lwm2m_rfc8323_message reply;
    size_t block_size = 0U;
    uint16_t path[SIRENA_LWM2M_ENDPOINT_PATH_SEGMENTS] = { 0 };
    uint16_t accepted[CONFIG_SIRENA_LWM2M_ACCEPTED_FORMATS_MAX];
    size_t accepted_count = 0U;
    size_t path_count = 0U;
    size_t query_count = 0U;
    size_t length = 0U;
    size_t buffered;
    uint16_t i;
    int rc;
    int64_t deadline;
    struct coap_tls_stream stream = { 0 };
    bool streamed = false;

    memset(&reply, 0, sizeof(reply));
    deadline = k_uptime_get() + CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS;

    rc = coap_tls_parse_path(message, path, ARRAY_SIZE(path), &path_count);
    if (rc != 0) {
        rc = coap_tls_receive_payload(fd, message, deadline);
        if (rc == -EMSGSIZE) {
            coap_tls_refuse_payload(fd, message, deadline);
            return;
        }
        if (rc != 0) {
            coap_tls_connection_lost();
            return;
        }
        (void)coap_tls_send_code(fd, COAP_RESPONSE_CODE_NOT_FOUND, message->token,
                                 message->token_length);
        coap_tls_release_frame(message->header_length + coap_tls_buffered_payload(message));
        return;
    }

    request.code = message->code;
    request.path_count = path_count;
    memcpy(request.path, path, sizeof(path));
    request.content_format_present =
        coap_tls_has_option(message, SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT);
    request.content_format = request.content_format_present
                                 ? coap_tls_uint_option(message,
                                                       SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT, 2U)
                                 : 0U;
    buffered = coap_tls_buffered_payload(message);

    bool inbound_block = message->code == COAP_METHOD_PUT &&
                        coap_tls_has_option(message, SIRENA_LWM2M_COAP_OPTION_BLOCK1);
    bool outbound_block = (message->code == COAP_METHOD_GET ||
                           message->code == COAP_METHOD_FETCH) &&
                          coap_tls_has_option(message, SIRENA_LWM2M_COAP_OPTION_BLOCK2);
    bool blockwise = inbound_block || outbound_block;

    block_size = coap_tls_effective_block_size();

    if (message->payload_length > 0U && sirena_lwm2m_endpoint_is_firmware_package(&request) &&
        !blockwise) {
        stream.fd = fd;
        stream.buffered = &recv_buffer[message->header_length];
        stream.buffered_length = buffered;
        stream.buffered_offset = 0U;
        stream.socket_remaining = message->payload_length - buffered;
        stream.failed = false;
        streamed = true;

        request.payload = NULL;
        request.payload_length = 0U;
        request.payload_total_length = message->payload_length;
        request.payload_reader = coap_tls_payload_reader;
        request.payload_reader_context = &stream;
        request.payload_block_size = coap_tls_effective_block_size();
        request.payload_block_buffer = chunk_buffer;
    } else {
        rc = coap_tls_receive_payload(fd, message, deadline);
        if (rc != 0) {
            if (rc == -EMSGSIZE) {
                coap_tls_refuse_payload(fd, message, deadline);
            } else if (rc != -ETIMEDOUT) {
                coap_tls_connection_lost();
            }
            return;
        }

        request.payload = message->payload;
        request.payload_length = message->payload_length;
        request.payload_total_length = 0U;
        request.payload_reader = NULL;
        request.payload_reader_context = NULL;
        request.payload_block_size = 0U;
        request.payload_block_buffer = NULL;
    }
    if (inbound_block) {
        uint32_t block1_raw =
            coap_tls_uint_option(message, SIRENA_LWM2M_COAP_OPTION_BLOCK1, 4U);
        struct sirena_lwm2m_block_option option = {0};

        if (sirena_lwm2m_block_option_decode(block1_raw, &option) != 0) {
            sirena_lwm2m_endpoint_blocks_reset();
            (void)coap_tls_send_code(fd, COAP_RESPONSE_CODE_BAD_REQUEST, message->token,
                                     message->token_length);
            coap_tls_release_frame(message->header_length + buffered);
            return;
        }

        request.block.present = true;
        request.block.number = option.number;
        request.block.more = option.more;
        request.block.size = sirena_lwm2m_block_option_size(option.size_exponent);
        request.block_size_limit = block_size;
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
        request.block_total_limit = CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX;
#else
        request.block_total_limit = 0U;
#endif
        request.block_total_length =
            coap_tls_uint_option(message, SIRENA_LWM2M_COAP_OPTION_SIZE1, 4U);
        request.payload_block_size = block_size;
        request.payload_block_buffer = block_delivery_buffer;
    } else if (outbound_block) {
        uint32_t block2_raw =
            coap_tls_uint_option(message, SIRENA_LWM2M_COAP_OPTION_BLOCK2, 4U);
        struct sirena_lwm2m_block_option option = {0};

        if (sirena_lwm2m_block_option_decode(block2_raw, &option) != 0) {
            (void)coap_tls_send_code(fd, COAP_RESPONSE_CODE_BAD_REQUEST, message->token,
                                     message->token_length);
            coap_tls_release_frame(message->header_length + buffered);
            return;
        }

        request.block.present = true;
        request.block.number = option.number;
        request.block.more = option.more;
        request.block.size = sirena_lwm2m_block_option_size(option.size_exponent);
        request.block_size_limit = block_size;
    }

    request.observe_present = coap_tls_has_option(message, SIRENA_LWM2M_COAP_OPTION_OBSERVE);
    request.observe_value = request.observe_present
                               ? coap_tls_uint_option(message, SIRENA_LWM2M_COAP_OPTION_OBSERVE, 2U)
                               : 0U;
    request.token = message->token;
    request.token_length = message->token_length;
    request.composite_supported = true;
    request.observe_supported = true;

    for (i = 0U; i < message->option_count; ++i) {
        const struct sirena_lwm2m_rfc8323_option *option = &message->options[i];

        if (option->number == SIRENA_LWM2M_COAP_OPTION_ACCEPT) {
            if (accepted_count < ARRAY_SIZE(accepted)) {
                accepted[accepted_count++] = (uint16_t)coap_tls_uint_value(option, 2U);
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

    if (streamed) {
        if (stream.socket_remaining > 0U &&
            coap_tls_drain(fd, stream.socket_remaining,
                           k_uptime_get() +
                               CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS) != 0U) {
            stream.failed = true;
        }

        if (stream.failed) {
            coap_tls_release_frame(message->header_length + buffered);
            coap_tls_connection_lost();
            return;
        }
    }

    if (rc != 0) {
        (void)coap_tls_send_code(fd, COAP_RESPONSE_CODE_INTERNAL_ERROR, message->token,
                                 message->token_length);
        coap_tls_release_frame(message->header_length + buffered);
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

    if (blockwise && response.block.present) {
        coap_tls_append_block_option(&reply,
                                    inbound_block
                                        ? SIRENA_LWM2M_COAP_OPTION_BLOCK1
                                        : SIRENA_LWM2M_COAP_OPTION_BLOCK2,
                                    response.block.number, response.block.more,
                                     response.block.size);
    } else if (blockwise && response.code == COAP_RESPONSE_CODE_REQUEST_TOO_LARGE &&
               (request.block.size > block_size || request.payload_length > block_size ||
                (request.block.size != 0U && request.payload_length > request.block.size))) {
        coap_tls_append_block_option(&reply,
                                    inbound_block
                                        ? SIRENA_LWM2M_COAP_OPTION_BLOCK1
                                        : SIRENA_LWM2M_COAP_OPTION_BLOCK2,
                                    0U, false, block_size);
    }

    if (sirena_lwm2m_rfc8323_encode(&reply, response_buffer, sizeof(response_buffer), &length) == 0) {
        (void)send_all(fd, response_buffer, length);
    }

    coap_tls_release_frame(message->header_length + buffered);
}

static int coap_tls_poll(int timeout_ms)
{
    static struct sirena_lwm2m_rfc8323_message message;
    int64_t deadline;
    int rc;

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
        (void)coap_tls_try_reconnect();
        coap_tls_enforce_pmax();
        return 0;
    }

    if (want_registration) {
        (void)coap_tls_try_reconnect();
        coap_tls_enforce_pmax();
        return 0;
    }

    deadline = k_uptime_get() + timeout_ms;

    rc = coap_tls_receive_header(client_socket, timeout_ms, &message);
    if (rc != 0) {
        if (rc == -EMSGSIZE) {
            coap_tls_refuse_oversized(client_socket, &message, deadline);
            coap_tls_enforce_pmax();
            return 0;
        }
        if (rc == -ETIMEDOUT) {
            coap_tls_enforce_pmax();
            return 0;
        }
        coap_tls_connection_lost();
        coap_tls_enforce_pmax();
        return 0;
    }

    if (message.frame_length > (size_t)CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE) {
        coap_tls_refuse_oversized(client_socket, &message, deadline);
        coap_tls_enforce_pmax();
        return 0;
    }

    if (coap_tls_is_signalling(&message)) {
        size_t buffered = coap_tls_buffered_payload(&message);

        if (message.payload_length > buffered &&
            coap_tls_drain(client_socket, message.payload_length - buffered, deadline) != 0U) {
            coap_tls_connection_lost();
            coap_tls_enforce_pmax();
            return 0;
        }
        coap_tls_handle_signalling(&message);
        coap_tls_release_frame(message.header_length + buffered);
        coap_tls_enforce_pmax();
        return 0;
    }

    if (coap_tls_is_request(&message)) {
        coap_tls_handle_request(&message, client_socket);
    } else {
        rc = coap_tls_receive_payload(client_socket, &message, deadline);
        if (rc == -EMSGSIZE) {
            coap_tls_refuse_payload(client_socket, &message, deadline);
            coap_tls_enforce_pmax();
            return 0;
        }
        if (rc == -ETIMEDOUT) {
            coap_tls_enforce_pmax();
            return 0;
        }
        if (rc != 0) {
            coap_tls_connection_lost();
            coap_tls_enforce_pmax();
            return 0;
        }
        coap_tls_release_frame(coap_tls_consumed(&message));
        coap_tls_enforce_pmax();
    }

    coap_tls_enforce_pmax();

    return 0;
}

static uint8_t coap_tls_notify_payload[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];

static int coap_tls_notify(uint16_t object_id, uint16_t instance_id, uint16_t resource_id)
{
    size_t i;
    int sent = 0;

    if (client_socket < 0) {
        return -ENOTSUP;
    }

    for (i = 0U; i < CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS; ++i) {
        struct sirena_lwm2m_endpoint_observer *observer = sirena_lwm2m_endpoint_observer_at(i);
        size_t length = sizeof(coap_tls_notify_payload);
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
                                        observer->content_format, coap_tls_notify_payload, &length);
        if (rc != 0) {
            continue;
        }

        observer->sequence++;

        {
            static uint8_t buffer[COAP_TLS_SEND_MAX];
            static struct sirena_lwm2m_rfc8323_message reply;
            size_t encoded_length = 0U;
            struct sirena_lwm2m_rfc8323_option *option;

            memset(&reply, 0, sizeof(reply));
            reply.code = COAP_RESPONSE_CODE_CONTENT;
            reply.token = observer->token;
            reply.token_length = observer->token_length;
            reply.payload = coap_tls_notify_payload;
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

static void coap_tls_enforce_pmax(void)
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

        (void)coap_tls_notify(observer->object_id, observer->instance_id,
                              observer->resource_id);
        handled[i] = true;
    }
}

static int coap_tls_send(const struct sirena_lwm2m_send_record *records, size_t count)
{
    static uint8_t send_payload[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];
    char path[CONFIG_SIRENA_LWM2M_COAP_TLS_PATH_MAX + 1U];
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

    return coap_tls_request(path, COAP_METHOD_POST, true, SIRENA_LWM2M_CF_SENML_JSON,
                            send_payload, length, NULL, 0U);
}

const struct sirena_lwm2m_transport_ops sirena_lwm2m_coap_tls_transport_ops = {
    .register_client = coap_tls_register,
    .update = coap_tls_update,
    .deregister = coap_tls_deregister,
    .poll = coap_tls_poll,
    .notify = coap_tls_notify,
    .send = coap_tls_send,
};

static int csm_exchange(void)
{
    static struct sirena_lwm2m_rfc8323_message server;
    int64_t deadline;
    int rc;

    rc = coap_tls_send_capability();
    if (rc < 0) {
        return rc;
    }

    deadline = k_uptime_get() + CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS;

    while (true) {
        int64_t remaining = deadline - k_uptime_get();
        int dec;

        coap_tls_enforce_pmax();

        if (remaining <= 0) {
            coap_tls_enforce_pmax();
            return -ETIMEDOUT;
        }

        dec = coap_tls_receive_header(
            client_socket,
            (int)MIN(remaining, (int64_t)CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS),
            &server);
        if (dec != 0) {
            if (dec == -EMSGSIZE) {
                coap_tls_refuse_oversized(client_socket, &server, deadline);
                continue;
            }
            coap_tls_connection_lost();
            return dec;
        }

        if (server.frame_length > (size_t)CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE) {
            coap_tls_refuse_oversized(client_socket, &server, deadline);
            continue;
        }

        dec = coap_tls_receive_payload(client_socket, &server, deadline);
        if (dec != 0) {
            if (dec == -EMSGSIZE) {
                coap_tls_refuse_payload(client_socket, &server, deadline);
                continue;
            }
            if (dec != -ETIMEDOUT) {
                coap_tls_connection_lost();
            }
            return dec;
        }

        if (server.code == SIRENA_LWM2M_RFC8323_CODE_CSM) {
            capability_answered = true;
            coap_tls_release_frame(coap_tls_consumed(&server));
            rc = coap_tls_send_capability();
            if (rc < 0) {
                return rc;
            }
            return 0;
        }

        if (coap_tls_is_signalling(&server)) {
            coap_tls_handle_signalling(&server);
            coap_tls_release_frame(coap_tls_consumed(&server));
            continue;
        }

        coap_tls_release_frame(coap_tls_consumed(&server));
        return -EPROTO;
    }
}

static int coap_tls_try_reconnect(void)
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

        rc = coap_tls_register();
        if (rc == 0) {
            want_registration = false;
            registered_locally = true;
            reconnect_backoff_ms = COAP_TLS_RECONNECT_BACKOFF_MIN_MS;
            next_reconnect_ms = 0;
            return 0;
        }

        reconnect_backoff_ms *= 2U;
        if (reconnect_backoff_ms > COAP_TLS_RECONNECT_BACKOFF_MAX_MS) {
            reconnect_backoff_ms = COAP_TLS_RECONNECT_BACKOFF_MAX_MS;
        }
        next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
        reconnect_scheduled = true;
        return rc;
    }

    if (next_reconnect_ms != 0 && k_uptime_get() < next_reconnect_ms) {
        return -EAGAIN;
    }

    reconnect_scheduled = false;

    rc = sirena_lwm2m_coap_tls_start_engine();
    if (rc != 0) {
        reconnect_backoff_ms *= 2U;
        if (reconnect_backoff_ms > COAP_TLS_RECONNECT_BACKOFF_MAX_MS) {
            reconnect_backoff_ms = COAP_TLS_RECONNECT_BACKOFF_MAX_MS;
        }
        next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
        reconnect_scheduled = true;
        return rc;
    }

    if (want_registration) {
        rc = coap_tls_register();
        if (rc == 0) {
            want_registration = false;
            registered_locally = true;
            reconnect_backoff_ms = COAP_TLS_RECONNECT_BACKOFF_MIN_MS;
            next_reconnect_ms = 0;
        } else {
            next_reconnect_ms = k_uptime_get() + (int64_t)reconnect_backoff_ms;
            reconnect_scheduled = true;
            return rc;
        }
    }

    return 0;
}

int sirena_lwm2m_coap_tls_start_engine(void)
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

    rc = sirena_lwm2m_exchange_server_address(&storage, SIRENA_LWM2M_URI_SCHEME_COAPS_TCP);
    if (rc != 0) {
        return rc;
    }

    {
        int64_t mode;
        sec_tag_t tags[] = { (sec_tag_t)CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG };
        int verify;

        rc = sirena_lwm2m_get_integer(SIRENA_LWM2M_SECURITY_OBJECT_ID, sirena_lwm2m_objects_active_security_instance(),
                                      SIRENA_LWM2M_SECURITY_MODE_RESOURCE, &mode);
        if (rc != 0) {
            return rc;
        }

        rc = sirena_lwm2m_credentials_register_instance((sec_tag_t)CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG, mode,
                                                       sirena_lwm2m_objects_active_security_instance());
        if (rc != 0) {
            return rc;
        }

        client_socket = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TLS_1_2);
        if (client_socket < 0) {
            sirena_lwm2m_credentials_release((sec_tag_t)CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG);
            return -errno;
        }

        verify = ZSOCK_TLS_PEER_VERIFY_REQUIRED;

        rc = zsock_setsockopt(client_socket, ZSOCK_SOL_TLS, ZSOCK_TLS_SEC_TAG_LIST, tags,
                              sizeof(tags));
        if (rc != 0) {
            rc = -errno;
            (void)zsock_close(client_socket);
            client_socket = -1;
            sirena_lwm2m_credentials_release((sec_tag_t)CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG);
            return rc;
        }

        (void)zsock_setsockopt(client_socket, ZSOCK_SOL_TLS, ZSOCK_TLS_PEER_VERIFY, &verify, sizeof(verify));
    }

    recv_used = 0U;
    payload_received = 0U;

    server = (struct net_sockaddr *)&storage;
    {
        const struct net_sockaddr_in *address = (const struct net_sockaddr_in *)server;
        char hostname[NET_IPV4_ADDR_SIZE];

        if (net_addr_ntop(NET_AF_INET, &address->sin_addr, hostname, sizeof(hostname)) == NULL) {
            return -EINVAL;
        }

        rc = zsock_setsockopt(client_socket, ZSOCK_SOL_TLS, ZSOCK_TLS_HOSTNAME, hostname,
                              strlen(hostname) + 1U);
        if (rc != 0) {
            return -errno;
        }
    }
    rc = zsock_connect(client_socket, server, sizeof(struct net_sockaddr_in));
    if (rc != 0) {
        sirena_lwm2m_credentials_release((sec_tag_t)CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG);
        (void)zsock_close(client_socket);
        client_socket = -1;
        return -errno;
    }

    rc = csm_exchange();
    if (rc != 0) {
        sirena_lwm2m_credentials_release((sec_tag_t)CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG);
        (void)zsock_close(client_socket);
        client_socket = -1;
        return rc;
    }

    sirena_lwm2m_endpoint_observers_reset();
    transport_started = true;
    reconnect_backoff_ms = COAP_TLS_RECONNECT_BACKOFF_MIN_MS;
    reconnect_scheduled = false;
    next_reconnect_ms = 0;
    return 0;
}

int sirena_lwm2m_coap_tls_stop_engine(void)
{
    if (client_socket >= 0) {
        (void)zsock_close(client_socket);
        client_socket = -1;
    }

    sirena_lwm2m_credentials_release((sec_tag_t)CONFIG_SIRENA_LWM2M_COAP_TLS_SEC_TAG);

    recv_used = 0U;
    payload_received = 0U;
    sirena_lwm2m_endpoint_observers_reset();
    capability_answered = false;
    location_path[0] = '\0';
    transport_started = false;
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    (void)sirena_lwm2m_firmware_update_abort_transfer();
#endif
    return 0;
}

int sirena_lwm2m_coap_tls_set_endpoint_name(const char *name)
{
    return sirena_lwm2m_transport_set_endpoint_name(name);
}

int sirena_lwm2m_coap_tls_start(void)
{
    int rc;

    rc = sirena_lwm2m_transport_engine_ensure();
    if (rc != 0) {
        return rc;
    }

    return sirena_lwm2m_engine_submit(SIRENA_LWM2M_ENGINE_OPERATION_START_COAP_TLS, NULL);
}

int sirena_lwm2m_coap_tls_stop(void)
{
    if (sirena_lwm2m_engine_thread_id() == NULL) {
        return 0;
    }

    return sirena_lwm2m_engine_submit(SIRENA_LWM2M_ENGINE_OPERATION_STOP_COAP_TLS, NULL);
}

int sirena_lwm2m_coap_tls_get_location_path(char *buffer, size_t *length)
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
