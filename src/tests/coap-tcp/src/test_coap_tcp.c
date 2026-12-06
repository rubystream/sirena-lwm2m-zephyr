#include <zephyr/ztest.h>
#include <zephyr/kernel.h>
#include <zephyr/net/coap.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <sirena/lwm2m/coap_tcp.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/transport.h>
#include "../../../lib/sirena_lwm2m_rfc8323.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

ZTEST(coap_tcp_codec, test_empty_token_round_trip)
{
    struct sirena_lwm2m_rfc8323_message message;
    uint8_t encoded[64];
    size_t length = 0;
    struct sirena_lwm2m_rfc8323_message decoded;

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(length, 2);
    zassert_equal(encoded[0], 0x00);
    zassert_equal(encoded[1], 0x43);

    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.code, 0x43);
    zassert_equal(decoded.token_length, 0);
}

ZTEST(coap_tcp_codec, test_full_token_round_trip)
{
    struct sirena_lwm2m_rfc8323_message message;
    uint8_t encoded[64];
    size_t length = 0;
    struct sirena_lwm2m_rfc8323_message decoded;
    uint8_t i;

    memset(&message, 0, sizeof(message));
    uint8_t token[8];
    message.code = 0x43;
    message.token = token;
    message.token_length = 8;
    for (i = 0; i < 8; ++i) {
        token[i] = (uint8_t)(0x10 + i);
    }

    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.token_length, 8);
    for (i = 0; i < 8; ++i) {
        zassert_equal(decoded.token[i], (uint8_t)(0x10 + i));
    }
}

ZTEST(coap_tcp_codec, test_option_and_payload_round_trip)
{
    struct sirena_lwm2m_rfc8323_message message;
    uint8_t encoded[128];
    size_t length = 0;
    struct sirena_lwm2m_rfc8323_message decoded;

    memset(&message, 0, sizeof(message));
    uint8_t token[1] = { 0x42 };
    uint8_t value[2] = { 0x04, 0x80 };
    uint8_t payload[3] = { 'a', 'b', 'c' };
    message.code = 0xe2;
    message.token = token;
    message.token_length = 1;
    message.option_count = 1;
    message.options[0].number = 2;
    message.options[0].length = 2;
    message.options[0].value = value;
    message.payload = payload;
    message.payload_length = 3;

    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.option_count, 1);
    zassert_equal(decoded.options[0].number, 2);
    zassert_equal(decoded.options[0].length, 2);
    zassert_equal(decoded.payload_length, 3);
    zassert_equal(memcmp(decoded.payload, "abc", 3), 0);
}

ZTEST(coap_tcp_codec, test_malformed_frames_rejected)
{
    uint8_t frame[] = { 0x91, 0xe2, 0x42 };

    struct sirena_lwm2m_rfc8323_message decoded;
    zassert_not_equal(sirena_lwm2m_rfc8323_decode(frame, sizeof(frame), &decoded), 0);
}

ZTEST(coap_tcp_codec, test_frame_size_len_forms)
{
    uint8_t plain[2] = { 0x00, 0x43 };
    uint8_t extended13[17] = { 0 };
    uint8_t extended14[3] = { 0xE0, 0x00, 0x00 };
    uint8_t extended15[5] = { 0xF0, 0x00, 0x00, 0x00, 0x00 };
    size_t frame_length = 0U;

    zassert_equal(sirena_lwm2m_rfc8323_frame_size(plain, sizeof(plain), &frame_length), 0);
    zassert_equal(frame_length, 2U);

    extended13[0] = (13U << 4) | 1U;
    extended13[1] = 0U;
    zassert_equal(sirena_lwm2m_rfc8323_frame_size(extended13, sizeof(extended13), &frame_length), 0);
    zassert_equal(frame_length, 1U + 1U + 1U + 1U + 13U);

    extended14[0] = (14U << 4) | 1U;
    zassert_equal(sirena_lwm2m_rfc8323_frame_size(extended14, sizeof(extended14), &frame_length),
                  -ENOMEM);
    zassert_equal(frame_length, 1U + 2U + 1U + 1U + 269U);

    extended15[0] = (15U << 4) | 1U;
    zassert_equal(sirena_lwm2m_rfc8323_frame_size(extended15, sizeof(extended15), &frame_length),
                  -ENOMEM);
    zassert_equal(frame_length, 1U + 4U + 1U + 1U + 65805U);
}

ZTEST(coap_tcp_codec, test_len_extended_encode)
{
    struct sirena_lwm2m_rfc8323_message message;
    static uint8_t value[280];
    uint8_t encoded[400];
    size_t length = 0U;

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    message.option_count = 1U;
    message.options[0].number = 2;
    message.options[0].length = 20U;
    message.options[0].value = value;

    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal((encoded[0] >> 4) & 0x0FU, 13U);

    message.options[0].length = 280U;
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal((encoded[0] >> 4) & 0x0FU, 14U);
}

ZTEST(coap_tcp_codec, test_len_form_boundary)
{
    struct sirena_lwm2m_rfc8323_message message;
    struct sirena_lwm2m_rfc8323_message decoded;
    static uint8_t payload[268];
    uint8_t encoded[512];
    size_t length = 0U;

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    message.payload = payload;

    message.payload_length = 267U;
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal((encoded[0] >> 4) & 0x0FU, 13U);
    zassert_equal(encoded[1], 268U - 13U);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.payload_length, 267U);

    message.payload_length = 268U;
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal((encoded[0] >> 4) & 0x0FU, 14U);
    zassert_equal(((uint16_t)encoded[1] << 8) | encoded[2], 269U - 269U);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.payload_length, 268U);
}

ZTEST(coap_tcp_codec, test_len_form_fifteen)
{
    struct sirena_lwm2m_rfc8323_message message;
    struct sirena_lwm2m_rfc8323_message decoded;
    static uint8_t payload[65805];
    static uint8_t encoded[66000];
    size_t length = 0U;

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    message.payload = payload;
    message.payload_length = sizeof(payload);

    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal((encoded[0] >> 4) & 0x0FU, 15U);
    zassert_equal(((uint32_t)encoded[1] << 24) | ((uint32_t)encoded[2] << 16) |
                  ((uint32_t)encoded[3] << 8) | encoded[4], 65806U - 65805U);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.payload_length, sizeof(payload));
}

ZTEST(coap_tcp_codec, test_extended_option_forms)
{
    struct sirena_lwm2m_rfc8323_message message;
    struct sirena_lwm2m_rfc8323_message decoded;
    static uint8_t value[269];
    uint8_t encoded[400];
    size_t length = 0U;

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    message.option_count = 1U;
    message.options[0].number = 2;
    message.options[0].length = 13U;
    message.options[0].value = value;

    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(encoded[3] & 0x0FU, 13U);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.options[0].length, 13U);

    message.options[0].length = 269U;
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(encoded[4] & 0x0FU, 14U);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.options[0].length, 269U);

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    message.option_count = 2U;
    message.options[0].number = 2;
    message.options[0].length = 1U;
    message.options[0].value = value;
    message.options[1].number = 15;
    message.options[1].length = 1U;
    message.options[1].value = value;
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(encoded[4] >> 4, 13U);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.option_count, 2U);
    zassert_equal(decoded.options[0].number, 2U);
    zassert_equal(decoded.options[1].number, 15U);

    message.options[1].number = 271;
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(encoded[4] >> 4, 14U);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.option_count, 2U);
    zassert_equal(decoded.options[1].number, 271U);
}

ZTEST(coap_tcp_codec, test_decode_capability_message)
{
    struct sirena_lwm2m_rfc8323_message decoded;
    uint8_t frame[] = { 0x30, 0xE1, 0x22, 0x02, 0x00 };

    zassert_equal(sirena_lwm2m_rfc8323_decode(frame, sizeof(frame), &decoded), 0);
    zassert_equal(decoded.code, 0xE1);
    zassert_equal(decoded.option_count, 1);
    zassert_equal(decoded.options[0].number, 2);
    zassert_equal(decoded.options[0].length, 2);
    zassert_equal(decoded.options[0].value[0], 0x02);
    zassert_equal(decoded.options[0].value[1], 0x00);
}

ZTEST(coap_tcp_codec, test_repeated_options)
{
    struct sirena_lwm2m_rfc8323_message message;
    struct sirena_lwm2m_rfc8323_message decoded;
    uint8_t value[1] = { 'a' };
    uint8_t encoded[64];
    size_t length = 0U;

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    message.option_count = 2U;
    message.options[0].number = 11;
    message.options[0].length = 1U;
    message.options[0].value = value;
    message.options[1].number = 11;
    message.options[1].length = 1U;
    message.options[1].value = value;

    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.option_count, 2U);
    zassert_equal(decoded.options[1].number, 11U);
}

ZTEST(coap_tcp_codec, test_payload_marker)
{
    struct sirena_lwm2m_rfc8323_message message;
    struct sirena_lwm2m_rfc8323_message decoded;
    uint8_t payload[3] = { 'a', 'b', 'c' };
    uint8_t encoded[64];
    size_t length = 0U;
    size_t i;
    bool marker = false;

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    message.payload = payload;
    message.payload_length = sizeof(payload);
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    zassert_equal(encoded[length - 4U], 0xFFU);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.payload_length, sizeof(payload));
    zassert_equal(memcmp(decoded.payload, payload, sizeof(payload)), 0);

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    zassert_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
    for (i = 0U; i < length; ++i) {
        marker = marker || encoded[i] == 0xFFU;
    }
    zassert_false(marker);
    zassert_equal(sirena_lwm2m_rfc8323_decode(encoded, length, &decoded), 0);
    zassert_equal(decoded.payload_length, 0U);
}

ZTEST(coap_tcp_codec, test_truncated_and_malformed_frames_are_refused)
{
    struct sirena_lwm2m_rfc8323_message message;
    struct sirena_lwm2m_rfc8323_message decoded;
    uint8_t truncated[] = { 0x01, 0xe2 };
    uint8_t long_token[] = { (9U << 4) | 1U, 0xe2, 0x42 };
    uint8_t reserved_nibble[] = { 0x12, 0x43, 0x00, 0xF0 };
    uint8_t encoded[64];
    size_t length = 0U;

    zassert_not_equal(sirena_lwm2m_rfc8323_decode(truncated, sizeof(truncated), &decoded), 0);
    zassert_not_equal(sirena_lwm2m_rfc8323_decode(long_token, sizeof(long_token), &decoded), 0);
    zassert_not_equal(sirena_lwm2m_rfc8323_decode(reserved_nibble, sizeof(reserved_nibble),
                                                  &decoded), 0);

    memset(&message, 0, sizeof(message));
    message.code = 0x43;
    message.option_count = 2U;
    message.options[0].number = 15;
    message.options[0].length = 0U;
    message.options[0].value = NULL;
    message.options[1].number = 11;
    message.options[1].length = 0U;
    message.options[1].value = NULL;
    zassert_not_equal(sirena_lwm2m_rfc8323_encode(&message, encoded, sizeof(encoded), &length), 0);
}

ZTEST_SUITE(coap_tcp_codec, NULL, NULL, NULL, NULL, NULL);

#define PEER_ENDPOINT_NAME "sirena-tcp-test"
#define PEER_LIFETIME 300U
#define PEER_MESSAGE_MAX 1024
#define PEER_PATH_MAX 64
#define PEER_QUERY_MAX 8
#define PEER_QUERY_LEN 64
#define PEER_PAYLOAD_MAX 256
#define PEER_STACK_SIZE 4096
#define PEER_TIMEOUT_MS 5000
#define PEER_CODE_GET 0x01
#define PEER_CODE_NOT_IMPLEMENTED 0xA1
#define PEER_CODE_POST 0x02
#define PEER_CODE_DELETE 0x04
#define PEER_CODE_CREATED 0x41
#define PEER_CODE_CHANGED 0x44
#define PEER_CODE_DELETED 0x42
#define PEER_CONTENT_FORMAT_LINK COAP_CONTENT_FORMAT_APP_LINK_FORMAT
#define PEER_MAX_MESSAGE_SIZE CONFIG_SIRENA_LWM2M_COAP_TCP_MAX_MESSAGE_SIZE

enum peer_kind {
    PEER_KIND_NONE,
    PEER_KIND_CAPABILITY,
    PEER_KIND_REGISTRATION,
    PEER_KIND_UPDATE,
    PEER_KIND_DEREGISTRATION,
    PEER_KIND_PONG,
    PEER_KIND_REQUEST,
};

struct peer_record {
    volatile bool capability_seen;
    volatile bool not_implemented_seen;
    volatile bool capability_answered;
    volatile uint8_t capability_count;
    uint16_t capability_size;
    uint8_t not_implemented_token[SIRENA_LWM2M_RFC8323_TOKEN_MAX];
    uint8_t not_implemented_token_length;
    volatile bool registration_seen;
    volatile bool update_seen;
    volatile bool deregistration_seen;
    volatile bool pong_seen;
    volatile bool failed;
    uint8_t registration_code;
    uint8_t update_code;
    uint8_t deregistration_code;
    uint8_t registration_query_count;
    uint8_t update_query_count;
    uint16_t registration_content_format;
    uint8_t pong_token[SIRENA_LWM2M_RFC8323_TOKEN_MAX];
    uint8_t pong_token_length;
    char registration_path[PEER_PATH_MAX];
    char update_path[PEER_PATH_MAX];
    char deregistration_path[PEER_PATH_MAX];
    char registration_query[PEER_QUERY_MAX][PEER_QUERY_LEN];
    char update_query[PEER_QUERY_MAX][PEER_QUERY_LEN];
    char registration_payload[PEER_PAYLOAD_MAX];
};

static struct peer_record peer;
static K_MUTEX_DEFINE(peer_lock);
static K_SEM_DEFINE(peer_event, 0, 8);
static K_THREAD_STACK_DEFINE(peer_stack, PEER_STACK_SIZE);
static struct k_thread peer_thread;
static int peer_listen_socket = -1;
static char peer_server_uri[64];

static void peer_path(const struct sirena_lwm2m_rfc8323_message *message, char *path, size_t capacity)
{
    size_t used = 0U;
    uint16_t i;

    path[0] = '\0';

    for (i = 0U; i < message->option_count; ++i) {
        const struct sirena_lwm2m_rfc8323_option *option = &message->options[i];

        if (option->number != SIRENA_LWM2M_COAP_OPTION_URI_PATH) {
            continue;
        }

        if (used + option->length + 2U > capacity) {
            return;
        }

        path[used++] = '/';
        memcpy(&path[used], option->value, option->length);
        used += option->length;
        path[used] = '\0';
    }
}

static void peer_queries(const struct sirena_lwm2m_rfc8323_message *message,
                         char query[PEER_QUERY_MAX][PEER_QUERY_LEN], uint8_t *count)
{
    uint16_t i;

    *count = 0U;

    for (i = 0U; i < message->option_count; ++i) {
        const struct sirena_lwm2m_rfc8323_option *option = &message->options[i];
        size_t length = option->length;

        if (option->number != SIRENA_LWM2M_COAP_OPTION_URI_QUERY) {
            continue;
        }

        if (length >= PEER_QUERY_LEN || *count >= PEER_QUERY_MAX) {
            continue;
        }

        memcpy(query[*count], option->value, length);
        query[*count][length] = '\0';
        (*count)++;
    }
}

static uint16_t peer_uint_option(const struct sirena_lwm2m_rfc8323_message *message, uint16_t number)
{
    uint16_t i;

    for (i = 0U; i < message->option_count; ++i) {
        const struct sirena_lwm2m_rfc8323_option *option = &message->options[i];
        uint16_t value = 0U;
        uint16_t j;

        if (option->number != number) {
            continue;
        }

        for (j = 0U; j < option->length && j < 2U; ++j) {
            value = (uint16_t)((value << 8) | option->value[j]);
        }

        return value;
    }

    return 0U;
}

static bool peer_has_query(char query[PEER_QUERY_MAX][PEER_QUERY_LEN], uint8_t count,
                           const char *value)
{
    uint8_t i;

    for (i = 0U; i < count && i < PEER_QUERY_MAX; ++i) {
        if (strcmp(query[i], value) == 0) {
            return true;
        }
    }

    return false;
}

static int peer_send_bytes(int fd, const uint8_t *buffer, size_t length)
{
    size_t offset = 0U;

    while (offset < length) {
        ssize_t sent = zsock_send(fd, buffer + offset, length - offset, 0);

        if (sent <= 0) {
            return -errno;
        }

        offset += (size_t)sent;
    }

    return 0;
}

static int peer_send_frame(int fd, uint8_t code, const uint8_t *token, uint8_t token_length,
                            const uint8_t *options, size_t options_length)
{
    uint8_t buffer[PEER_MESSAGE_MAX];
    size_t cursor = 0U;

    if (options_length > 12U || token_length > SIRENA_LWM2M_RFC8323_TOKEN_MAX) {
        return -EINVAL;
    }

    buffer[cursor] = (uint8_t)((options_length << 4) | token_length);
    ++cursor;
    buffer[cursor] = code;
    ++cursor;
    memcpy(&buffer[cursor], token, token_length);
    cursor += token_length;
    memcpy(&buffer[cursor], options, options_length);
    cursor += options_length;

    return peer_send_bytes(fd, buffer, cursor);
}

static int peer_send_capability(int fd)
{
    static const uint8_t options[3] = { 0x22, 0x02, 0x00 };

    return peer_send_frame(fd, SIRENA_LWM2M_RFC8323_CODE_CSM, NULL, 0U, options, sizeof(options));
}

static int peer_send_created(int fd, const uint8_t *token, uint8_t token_length)
{
    static const uint8_t options[5] = { 0x82, 'r', 'd', 0x01, '1' };

    return peer_send_frame(fd, PEER_CODE_CREATED, token, token_length, options, sizeof(options));
}

static int peer_send_changed(int fd, const uint8_t *token, uint8_t token_length)
{
    return peer_send_frame(fd, PEER_CODE_CHANGED, token, token_length, NULL, 0U);
}

static int peer_send_deleted(int fd, const uint8_t *token, uint8_t token_length)
{
    return peer_send_frame(fd, PEER_CODE_DELETED, token, token_length, NULL, 0U);
}

static int peer_send_request(int fd)
{
    static const uint8_t token[2] = { 0xC3, 0xD4 };
    static const uint8_t options[2] = { 0xB1, '3' };

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options));
}

static int peer_send_ping(int fd)
{
    static const uint8_t token[2] = { 0xA1, 0xB2 };

    return peer_send_frame(fd, SIRENA_LWM2M_RFC8323_CODE_PING, token, sizeof(token), NULL, 0U);
}

static void peer_fail(void)
{
    k_mutex_lock(&peer_lock, K_FOREVER);
    peer.failed = true;
    k_mutex_unlock(&peer_lock);
    k_sem_give(&peer_event);
}

static void peer_handle(const struct sirena_lwm2m_rfc8323_message *message, int fd)
{
    uint8_t token[SIRENA_LWM2M_RFC8323_TOKEN_MAX];
    uint8_t token_length = message->token_length;
    enum peer_kind kind = PEER_KIND_NONE;

    if (token_length > sizeof(token)) {
        token_length = sizeof(token);
    }

    memcpy(token, message->token, token_length);

    k_mutex_lock(&peer_lock, K_FOREVER);

    switch (message->code) {
    case SIRENA_LWM2M_RFC8323_CODE_CSM:
        kind = PEER_KIND_CAPABILITY;
        peer.capability_seen = true;
        peer.capability_count++;
        peer.capability_answered = peer.capability_count >= 2U;
        peer.capability_size = peer_uint_option(message,
                                                SIRENA_LWM2M_RFC8323_OPTION_MAX_MESSAGE_SIZE);
        break;
    case SIRENA_LWM2M_RFC8323_CODE_PONG:
        kind = PEER_KIND_PONG;
        peer.pong_seen = true;
        peer.pong_token_length = token_length;
        memcpy(peer.pong_token, token, token_length);
        break;
    case PEER_CODE_POST: {
        char path[PEER_PATH_MAX];
        char query[PEER_QUERY_MAX][PEER_QUERY_LEN];
        uint8_t query_count;

        peer_path(message, path, sizeof(path));
        peer_queries(message, query, &query_count);

        if (strcmp(path, "/rd") == 0) {
            kind = PEER_KIND_REGISTRATION;
            peer.registration_seen = true;
            peer.registration_code = message->code;
            memcpy(peer.registration_path, path, strlen(path) + 1U);
            peer.registration_query_count = query_count;
            memcpy(peer.registration_query, query, sizeof(query));
            peer.registration_content_format =
                peer_uint_option(message, SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT);
            if (message->payload_length < sizeof(peer.registration_payload)) {
                memcpy(peer.registration_payload, message->payload, message->payload_length);
                peer.registration_payload[message->payload_length] = '\0';
            }
        } else {
            kind = PEER_KIND_UPDATE;
            peer.update_seen = true;
            peer.update_code = message->code;
            memcpy(peer.update_path, path, strlen(path) + 1U);
            peer.update_query_count = query_count;
            memcpy(peer.update_query, query, sizeof(query));
        }
        break;
    }
    case PEER_CODE_NOT_IMPLEMENTED: {
        kind = PEER_KIND_REQUEST;
        peer.not_implemented_seen = true;
        peer.not_implemented_token_length = token_length;
        memcpy(peer.not_implemented_token, token, token_length);
        break;
    }
    case PEER_CODE_DELETE: {
        char path[PEER_PATH_MAX];

        peer_path(message, path, sizeof(path));
        kind = PEER_KIND_DEREGISTRATION;
        peer.deregistration_seen = true;
        peer.deregistration_code = message->code;
        memcpy(peer.deregistration_path, path, strlen(path) + 1U);
        break;
    }
    default:
        break;
    }

    k_mutex_unlock(&peer_lock);
    k_sem_give(&peer_event);

    switch (kind) {
    case PEER_KIND_CAPABILITY:
        (void)peer_send_capability(fd);
        break;
    case PEER_KIND_REGISTRATION:
        (void)peer_send_created(fd, token, token_length);
        (void)peer_send_capability(fd);
        (void)peer_send_request(fd);
        break;
    case PEER_KIND_UPDATE:
        (void)peer_send_changed(fd, token, token_length);
        break;
    case PEER_KIND_DEREGISTRATION:
        (void)peer_send_deleted(fd, token, token_length);
        (void)peer_send_ping(fd);
        break;
    default:
        break;
    }
}

static void peer_thread_entry(void *first, void *second, void *third)
{
    uint8_t buffer[PEER_MESSAGE_MAX];
    size_t used = 0U;
    struct net_sockaddr_storage address;
    net_socklen_t address_length = sizeof(address);
    int fd;

    (void)first;
    (void)second;
    (void)third;

    fd = zsock_accept(peer_listen_socket, (struct net_sockaddr *)&address, &address_length);
    if (fd < 0) {
        peer_fail();
        return;
    }

    while (true) {
        struct sirena_lwm2m_rfc8323_message message;
        size_t frame_length = 0U;
        int rc;

        while (true) {
            if (used > 0U) {
                rc = sirena_lwm2m_rfc8323_frame_size(buffer, used, &frame_length);
                if (rc == 0) {
                    break;
                }

                if (rc != -ENOMEM) {
                    peer_fail();
                    (void)zsock_close(fd);
                    return;
                }
            }

            if (used >= sizeof(buffer)) {
                peer_fail();
                (void)zsock_close(fd);
                return;
            }

            {
                ssize_t chunk = zsock_recv(fd, buffer + used, sizeof(buffer) - used, 0);

                if (chunk <= 0) {
                    (void)zsock_close(fd);
                    return;
                }

                used += (size_t)chunk;
            }
        }

        rc = sirena_lwm2m_rfc8323_decode(buffer, frame_length, &message);
        if (rc != 0) {
            peer_fail();
            (void)zsock_close(fd);
            return;
        }

        peer_handle(&message, fd);

        memmove(buffer, buffer + frame_length, used - frame_length);
        used -= frame_length;
    }
}

static bool peer_wait_for(volatile bool *flag, int timeout_ms)
{
    int64_t deadline = k_uptime_get() + timeout_ms;

    while (!*flag) {
        if (k_uptime_get() >= deadline) {
            return false;
        }

        (void)k_sem_take(&peer_event, K_MSEC(20));
    }

    return true;
}

static void peer_provision(void)
{
    struct sirena_lwm2m_provisioning provisioning = {
        .server_uri = peer_server_uri,
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 1U,
        .lifetime = PEER_LIFETIME,
    };
    int rc;

    rc = sirena_lwm2m_provision(&provisioning);
    zassert_equal(rc, 0, "provisioning failed: %d", rc);
}

static void *peer_setup(void)
{
    return NULL;
}

static void peer_before(void *fixture)
{
    struct net_sockaddr_in address;
    net_socklen_t length = sizeof(address);
    k_tid_t tid;
    int rc;

    (void)fixture;

    memset(&peer, 0, sizeof(peer));

    peer_listen_socket = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);
    zassert_true(peer_listen_socket >= 0, "peer socket failed: %d", errno);

    memset(&address, 0, sizeof(address));
    address.sin_family = NET_AF_INET;
    rc = zsock_inet_pton(NET_AF_INET, "127.0.0.1", &address.sin_addr);
    zassert_equal(rc, 1, "peer address failed: %d", rc);

    rc = zsock_bind(peer_listen_socket, (struct net_sockaddr *)&address, sizeof(address));
    zassert_equal(rc, 0, "peer bind failed: %d", errno);

    rc = zsock_listen(peer_listen_socket, 1);
    zassert_equal(rc, 0, "peer listen failed: %d", errno);

    length = sizeof(address);
    rc = zsock_getsockname(peer_listen_socket, (struct net_sockaddr *)&address, &length);
    zassert_equal(rc, 0, "peer port lookup failed: %d", errno);

    rc = snprintf(peer_server_uri, sizeof(peer_server_uri), "coap+tcp://127.0.0.1:%u",
                  net_ntohs(address.sin_port));
    zassert_true(rc > 0 && rc < (int)sizeof(peer_server_uri), "peer uri build failed");

    rc = sirena_lwm2m_registry_init();
    zassert_equal(rc, 0, "registry init failed");

    rc = sirena_lwm2m_objects_init();
    zassert_equal(rc, 0, "objects init failed");

    peer_provision();

    rc = sirena_lwm2m_coap_tcp_set_endpoint_name(PEER_ENDPOINT_NAME);
    zassert_equal(rc, 0, "endpoint name rejected: %d", rc);

    tid = k_thread_create(&peer_thread, peer_stack, PEER_STACK_SIZE, peer_thread_entry, NULL, NULL,
                          NULL, 5, 0, K_NO_WAIT);
    zassert_true(tid != NULL, "peer thread failed");

    rc = sirena_lwm2m_coap_tcp_start();
    zassert_equal(rc, 0, "transport start failed: %d", rc);
}

static void peer_after(void *fixture)
{
    (void)fixture;

    (void)sirena_lwm2m_coap_tcp_stop();
    (void)k_thread_join(&peer_thread, K_SECONDS(2));

    if (peer_listen_socket >= 0) {
        (void)zsock_close(peer_listen_socket);
        peer_listen_socket = -1;
    }
}

ZTEST_SUITE(sirena_lwm2m_coap_tcp_peer, NULL, peer_setup, peer_before, peer_after, NULL);

ZTEST(sirena_lwm2m_coap_tcp_peer, test_registers_over_the_connection)
{
    int rc;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_false(peer.failed, "the peer failed");
    zassert_true(peer.capability_seen, "the peer saw no capability message");
    zassert_true(peer.registration_seen, "the peer saw no registration");
    zassert_equal(peer.registration_code, PEER_CODE_POST, "the registration is not a POST");
    zassert_str_equal(peer.registration_path, "/rd", "unexpected registration path");
    zassert_equal(peer.registration_query_count, 4, "one option per query parameter expected");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count,
                                 "ep=sirena-tcp-test"), "missing endpoint name");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count, "lt=300"),
                 "missing lifetime");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count, "lwm2m=1.2"),
                 "missing lwm2m version");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count, "b=T"),
                 "missing binding mode");
    zassert_equal(peer.registration_content_format, PEER_CONTENT_FORMAT_LINK,
                  "unexpected content format");
    zassert_str_equal(peer.registration_payload, "</1/0>,</3/0>", "unexpected registration payload");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count, "b=T"),
                 "the binding mode is not the TCP one");
    zassert_equal(peer.capability_size, PEER_MAX_MESSAGE_SIZE,
                  "the announced maximum message size is wrong");
}

ZTEST(sirena_lwm2m_coap_tcp_peer, test_answers_the_capability_message_of_the_server)
{
    int rc;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.capability_answered, PEER_TIMEOUT_MS), "no capability answer");
    zassert_true(peer.capability_count >= 2U, "the client did not answer the capability message");
}

ZTEST(sirena_lwm2m_coap_tcp_peer, test_answers_an_inbound_request)
{
    int rc;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.not_implemented_seen, PEER_TIMEOUT_MS), "no answer");
    zassert_equal(peer.not_implemented_token_length, 2U, "unexpected answer token length");
    zassert_equal(peer.not_implemented_token[0], 0xC3, "unexpected answer token");
    zassert_equal(peer.not_implemented_token[1], 0xD4, "unexpected answer token");
}

ZTEST(sirena_lwm2m_coap_tcp_peer, test_keeps_the_registration_location_path)
{
    char location[64];
    size_t length = sizeof(location);
    int rc;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    rc = sirena_lwm2m_coap_tcp_get_location_path(location, &length);
    zassert_equal(rc, 0, "location path unavailable: %d", rc);
    zassert_str_equal(location, "/rd/1", "unexpected location path");
}

ZTEST(sirena_lwm2m_coap_tcp_peer, test_updates_and_deregisters_over_the_connection)
{
    int rc;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    rc = sirena_lwm2m_transport_update();
    zassert_equal(rc, 0, "update failed: %d", rc);

    zassert_true(peer.update_seen, "the peer saw no update");
    zassert_equal(peer.update_code, PEER_CODE_POST, "the update is not a POST");
    zassert_str_equal(peer.update_path, "/rd/1", "unexpected update path");
    zassert_equal(peer.update_query_count, 2, "one option per query parameter expected");
    zassert_true(peer_has_query(peer.update_query, peer.update_query_count, "lt=300"),
                 "missing lifetime");
    zassert_true(peer_has_query(peer.update_query, peer.update_query_count, "b=T"),
                 "missing binding mode");

    rc = sirena_lwm2m_transport_deregister();
    zassert_equal(rc, 0, "deregister failed: %d", rc);

    zassert_true(peer.deregistration_seen, "the peer saw no deregistration");
    zassert_equal(peer.deregistration_code, PEER_CODE_DELETE, "the deregistration is not a DELETE");
    zassert_str_equal(peer.deregistration_path, "/rd/1", "unexpected deregistration path");
}

ZTEST(sirena_lwm2m_coap_tcp_peer, test_answers_the_ping_of_the_server)
{
    int rc;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    rc = sirena_lwm2m_transport_deregister();
    zassert_equal(rc, 0, "deregister failed: %d", rc);

    zassert_true(peer_wait_for(&peer.pong_seen, PEER_TIMEOUT_MS), "no pong in time");
    zassert_equal(peer.pong_token_length, 2, "unexpected pong token length");
    zassert_equal(peer.pong_token[0], 0xA1, "unexpected pong token");
    zassert_equal(peer.pong_token[1], 0xB2, "unexpected pong token");
}
