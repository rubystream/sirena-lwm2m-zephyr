#include <zephyr/ztest.h>
#include <zephyr/kernel.h>
#include <zephyr/net/coap.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <sirena/lwm2m/coap_tls.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/transport.h>
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#include <sirena/lwm2m/firmware_update.h>
#endif
#include "../../../lib/sirena_lwm2m_rfc8323.h"
#include <sirena/lwm2m/block_option.h>
#include "test_tls_material.h"
#include <zephyr/net/tls_credentials.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

ZTEST(coap_tls_codec, test_empty_token_round_trip)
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

ZTEST(coap_tls_codec, test_full_token_round_trip)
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

ZTEST(coap_tls_codec, test_option_and_payload_round_trip)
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

ZTEST(coap_tls_codec, test_malformed_frames_rejected)
{
    uint8_t frame[] = { 0x91, 0xe2, 0x42 };

    struct sirena_lwm2m_rfc8323_message decoded;
    zassert_not_equal(sirena_lwm2m_rfc8323_decode(frame, sizeof(frame), &decoded), 0);
}

ZTEST(coap_tls_codec, test_frame_size_len_forms)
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

ZTEST(coap_tls_codec, test_len_extended_encode)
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

ZTEST(coap_tls_codec, test_len_form_boundary)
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

ZTEST(coap_tls_codec, test_len_form_fifteen)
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

ZTEST(coap_tls_codec, test_extended_option_forms)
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

ZTEST(coap_tls_codec, test_decode_capability_message)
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

ZTEST(coap_tls_codec, test_repeated_options)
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

ZTEST(coap_tls_codec, test_payload_marker)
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

ZTEST(coap_tls_codec, test_truncated_and_malformed_frames_are_refused)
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

ZTEST_SUITE(coap_tls_codec, NULL, NULL, NULL, NULL, NULL);

#define PEER_ENDPOINT_NAME "sirena-tls-test"
#define PEER_LIFETIME 300U
#define PEER_MESSAGE_MAX 1024
#define PEER_FRAME_MAX 2048
#define PEER_PATH_MAX 64
#define PEER_QUERY_MAX 8
#define PEER_QUERY_LEN 64
#define PEER_PAYLOAD_MAX 256
#define PEER_STACK_SIZE 4096
#define PEER_TIMEOUT_MS 5000
#define PEER_CODE_GET 0x01
#define PEER_CODE_CONTENT 0x45
#define PEER_CODE_METHOD_NOT_ALLOWED 0x85
#define PEER_CODE_REQUEST_TOO_LARGE 0x8D
#define PEER_CODE_POST 0x02
#define PEER_CODE_PUT 0x03
#define PEER_CODE_DELETE 0x04
#define PEER_CODE_CREATED 0x41
#define PEER_CODE_CHANGED 0x44
#define PEER_CODE_DELETED 0x42
#define PEER_CONTENT_FORMAT_LINK COAP_CONTENT_FORMAT_APP_LINK_FORMAT
#define PEER_MAX_MESSAGE_SIZE CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE
#define PEER_CODE_CONTINUE 0x5FU
#define PEER_CODE_BAD_REQUEST 0x80U
#define PEER_TLS_SEC_TAG 4U

enum peer_kind {
    PEER_KIND_NONE,
    PEER_KIND_CAPABILITY,
    PEER_KIND_REGISTRATION,
    PEER_KIND_UPDATE,
    PEER_KIND_DEREGISTRATION,
    PEER_KIND_PONG,
    PEER_KIND_REQUEST,
    PEER_KIND_ANSWER,
    PEER_KIND_PACKAGE_ANSWER,
    PEER_KIND_BLOCK_ANSWER,
    PEER_KIND_BLOCK_RETRY,
    PEER_KIND_DOWNLOAD_ANSWER,
};

#define PEER_ANSWER_MAX 16

struct peer_answer {
    bool seen;
    uint8_t code;
    uint8_t token[SIRENA_LWM2M_RFC8323_TOKEN_MAX];
    uint8_t token_length;
    uint16_t content_format;
    uint8_t payload[64];
    size_t payload_length;
};

struct peer_record {
    volatile bool capability_seen;
    volatile bool capability_answered;
    volatile uint8_t capability_count;
    uint16_t capability_size;
    volatile bool answered;
    volatile bool all_answered;
    volatile bool observation_registered;
    volatile bool observation_cancelled;
    volatile bool notification_seen;
    volatile uint8_t notification_count;
    volatile bool send_seen;
    volatile uint8_t send_code;
    volatile bool auto_cancel;
    struct peer_answer answers[PEER_ANSWER_MAX];
    uint8_t answer_count;
    volatile bool registration_seen;
    volatile uint8_t registration_count;
    volatile uint8_t connection_count;
    volatile bool connection_closed;
    volatile bool close_connection;
    volatile bool update_seen;
    volatile bool deregistration_seen;
    volatile bool pong_seen;
    volatile bool package_answered;
    volatile uint8_t package_answer_count;
    volatile uint8_t package_answer_code;
    volatile bool package_answered_after_complete;
    volatile bool post_package_answered;
    volatile bool large_payload_answered;
    volatile uint8_t large_payload_answer_code;
    volatile bool after_refusal_answered;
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

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#define PEER_PACKAGE_SIZE 1024U
#define PEER_PACKAGE_BLOCK_SIZE 256U
#define PEER_OVERSIZED_PACKAGE_SIZE \
    MIN(CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX + 1U, PEER_FRAME_MAX - 16U)

static volatile size_t firmware_begin_size;
static volatile size_t firmware_chunk_total;
static volatile size_t firmware_chunk_calls;
static volatile size_t firmware_chunk_max;
static volatile bool firmware_complete_seen;
static volatile bool firmware_failed;
static volatile size_t firmware_fail_calls;
static volatile enum sirena_lwm2m_firmware_update_result firmware_fail_result;
static uint8_t firmware_bytes[PEER_PACKAGE_SIZE];

static void firmware_begin_cb(size_t total_size, void *user_data)
{
    firmware_begin_size = total_size;
}

static void firmware_chunk_cb(const void *data, size_t length, void *user_data)
{
    if (firmware_chunk_total + length <= sizeof(firmware_bytes)) {
        memcpy(&firmware_bytes[firmware_chunk_total], data, length);
    }

    firmware_chunk_total += length;
    firmware_chunk_calls++;
    if (length > firmware_chunk_max) {
        firmware_chunk_max = length;
    }
}

static void firmware_complete_cb(void *user_data)
{
    firmware_complete_seen = true;
}

static void firmware_fail_cb(enum sirena_lwm2m_firmware_update_result result, void *user_data)
{
    firmware_failed = true;
    firmware_fail_calls++;
    firmware_fail_result = result;
}

static struct sirena_lwm2m_firmware_update_callbacks firmware_callbacks;

static void firmware_callbacks_register(void)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.begin = firmware_begin_cb;
    firmware_callbacks.chunk = firmware_chunk_cb;
    firmware_callbacks.complete = firmware_complete_cb;
    firmware_callbacks.fail = firmware_fail_cb;

    zassert_equal(sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL), 0,
                  "the firmware callbacks were not registered");
}
#endif

static int peer_start_rc;
static K_MUTEX_DEFINE(peer_lock);
static K_SEM_DEFINE(peer_event, 0, 8);
static K_THREAD_STACK_DEFINE(peer_stack, PEER_STACK_SIZE);
static struct k_thread peer_thread;
static int peer_listen_socket = -1;
static int peer_client_socket = -1;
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

static bool peer_has_option(const struct sirena_lwm2m_rfc8323_message *message, uint16_t number)
{
    uint16_t i;

    for (i = 0U; i < message->option_count; ++i) {
        if (message->options[i].number == number) {
            return true;
        }
    }

    return false;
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
                            const uint8_t *options, size_t options_length,
                            const uint8_t *payload, size_t payload_length)
{
    static uint8_t buffer[PEER_FRAME_MAX];
    size_t total = options_length + (payload_length > 0U ? 1U + payload_length : 0U);
    size_t cursor = 0U;

    if (token_length > SIRENA_LWM2M_RFC8323_TOKEN_MAX || total > 65804U ||
        total + 8U > sizeof(buffer)) {
        return -EINVAL;
    }

    if (total <= 12U) {
        buffer[cursor] = (uint8_t)((total << 4) | token_length);
        ++cursor;
    } else if (total <= 268U) {
        buffer[cursor] = (uint8_t)((13U << 4) | token_length);
        ++cursor;
        buffer[cursor] = (uint8_t)(total - 13U);
        ++cursor;
    } else {
        buffer[cursor] = (uint8_t)((14U << 4) | token_length);
        ++cursor;
        buffer[cursor] = (uint8_t)((total - 269U) >> 8);
        ++cursor;
        buffer[cursor] = (uint8_t)(total - 269U);
        ++cursor;
    }

    buffer[cursor] = code;
    ++cursor;
    memcpy(&buffer[cursor], token, token_length);
    cursor += token_length;
    memcpy(&buffer[cursor], options, options_length);
    cursor += options_length;

    if (payload_length > 0U) {
        buffer[cursor] = 0xFFU;
        ++cursor;
        memcpy(&buffer[cursor], payload, payload_length);
        cursor += payload_length;
    }

    return peer_send_bytes(fd, buffer, cursor);
}

static int peer_send_capability(int fd)
{
    static const uint8_t options[3] = { 0x22, 0x02, 0x00 };

    return peer_send_frame(fd, SIRENA_LWM2M_RFC8323_CODE_CSM, NULL, 0U, options, sizeof(options),
                           NULL, 0U);
}

static int peer_send_created(int fd, const uint8_t *token, uint8_t token_length)
{
    static const uint8_t options[5] = { 0x82, 'r', 'd', 0x01, '1' };

    return peer_send_frame(fd, PEER_CODE_CREATED, token, token_length, options, sizeof(options),
                           NULL, 0U);
}

static int peer_send_changed(int fd, const uint8_t *token, uint8_t token_length)
{
    return peer_send_frame(fd, PEER_CODE_CHANGED, token, token_length, NULL, 0U, NULL, 0U);
}

static int peer_send_deleted(int fd, const uint8_t *token, uint8_t token_length)
{
    return peer_send_frame(fd, PEER_CODE_DELETED, token, token_length, NULL, 0U, NULL, 0U);
}

static int peer_send_read(int fd)
{
    static const uint8_t token[2] = { 0x10, 0x11 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options), NULL,
                           0U);
}

static int peer_send_discover(int fd)
{
    static const uint8_t token[2] = { 0x20, 0x21 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x61, 40 };

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options), NULL,
                           0U);
}

static int peer_send_write(int fd)
{
    static const uint8_t token[2] = { 0x30, 0x31 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };
    static const uint8_t payload[2] = { 'x', 'y' };

    return peer_send_frame(fd, PEER_CODE_PUT, token, sizeof(token), options, sizeof(options),
                           payload, sizeof(payload));
}

static int peer_send_execute(int fd)
{
    static const uint8_t token[2] = { 0x40, 0x41 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };

    return peer_send_frame(fd, PEER_CODE_POST, token, sizeof(token), options, sizeof(options), NULL,
                           0U);
}

static int peer_send_write_attributes(int fd)
{
    static const uint8_t token[2] = { 0x50, 0x51 };
    static const uint8_t options[13] = { 0xB1, '3', 0x01, '0', 0x01, '0', 0x46, 'p', 'm', 'i',
                                        'n', '=', '1' };

    return peer_send_frame(fd, PEER_CODE_PUT, token, sizeof(token), options, sizeof(options), NULL,
                           0U);
}

#define PEER_LARGE_PAYLOAD_TOKEN_0 0xE0U
#define PEER_LARGE_PAYLOAD_TOKEN_1 0xE1U
#define PEER_AFTER_REFUSAL_TOKEN_0 0xD0U
#define PEER_AFTER_REFUSAL_TOKEN_1 0xD1U
#define PEER_LARGE_PAYLOAD_SIZE \
    MIN(CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 1U, \
        CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE - 16U)

static uint8_t peer_large_payload[PEER_LARGE_PAYLOAD_SIZE];

static int peer_send_large_payload_write(int fd)
{
    static const uint8_t token[2] = { PEER_LARGE_PAYLOAD_TOKEN_0, PEER_LARGE_PAYLOAD_TOKEN_1 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };

    memset(peer_large_payload, 0x5AU, sizeof(peer_large_payload));

    return peer_send_frame(fd, PEER_CODE_PUT, token, sizeof(token), options, sizeof(options),
                           peer_large_payload, sizeof(peer_large_payload));
}

static int peer_send_read_after_refusal(int fd)
{
    static const uint8_t token[2] = { PEER_AFTER_REFUSAL_TOKEN_0, PEER_AFTER_REFUSAL_TOKEN_1 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options), NULL,
                           0U);
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#define PEER_PACKAGE_TOKEN_0 0x80U
#define PEER_PACKAGE_TOKEN_1 0x81U
#define PEER_AFTER_PACKAGE_TOKEN_0 0xC0U
#define PEER_AFTER_PACKAGE_TOKEN_1 0xC1U

static uint8_t peer_package[PEER_PACKAGE_SIZE];
static uint8_t peer_oversized_package[PEER_OVERSIZED_PACKAGE_SIZE];
static volatile bool peer_send_package;
static volatile bool peer_send_oversized_package;
static volatile bool peer_send_partial_package;
static volatile bool peer_close_after_partial;
static volatile size_t peer_partial_package_bytes;

#define PEER_BLOCK_TOKEN_0 0xF0U
#define PEER_BLOCK_TOKEN_1 0xF1U
#define PEER_BLOCK_MAX 8U

struct peer_block_answer {
    uint32_t number;
    bool more;
    size_t size;
    uint8_t code;
};

struct peer_block_state {
    bool active;
    bool last_answered;
    bool refused;
    bool retry_on_refusal;
    uint32_t next;
    uint32_t answers;
    uint32_t first_number;
    size_t announced_size;
    size_t announced_total;
    size_t payload_length;
    struct peer_block_answer answer[PEER_BLOCK_MAX];
};

static volatile struct peer_block_state peer_blocks;

#define PEER_DOWNLOAD_TOKEN_0 0xB0U
#define PEER_DOWNLOAD_TOKEN_1 0xB1U
#define PEER_DOWNLOAD_REFERENCE_TOKEN_0 0xB3U
#define PEER_DOWNLOAD_REFERENCE_TOKEN_1 0xB4U
#define PEER_DOWNLOAD_MAX 512U
#define PEER_DOWNLOAD_BLOCK_SIZE 16U

struct peer_download_state {
    bool active;
    bool complete;
    bool refused;
    bool out_of_range;
    uint32_t blocks;
    uint32_t refusals;
    uint8_t last_code;
    uint8_t refusal_code;
    size_t block_max;
    size_t received;
    size_t reference_length;
    uint8_t bytes[PEER_DOWNLOAD_MAX];
    uint8_t reference[PEER_DOWNLOAD_MAX];
};

static volatile struct peer_download_state peer_download;

static size_t peer_uint_bytes(uint32_t value, uint8_t *buffer, size_t capacity)
{
    uint8_t bytes[4];
    size_t count = 0U;
    size_t i;

    do {
        bytes[count++] = (uint8_t)(value & 0xFFU);
        value >>= 8U;
    } while (value != 0U);

    if (count > capacity) {
        return 0U;
    }

    for (i = 0U; i < count; ++i) {
        buffer[i] = bytes[count - 1U - i];
    }

    return count;
}

static int peer_send_package_frame(int fd)
{
    static const uint8_t token[2] = { PEER_PACKAGE_TOKEN_0, PEER_PACKAGE_TOKEN_1 };
    static const uint8_t options[6] = { 0xB1, '5', 0x01, '0', 0x01, '0' };

    return peer_send_frame(fd, PEER_CODE_PUT, token, sizeof(token), options, sizeof(options),
                           peer_package, sizeof(peer_package));
}

static uint8_t peer_block_exponent(size_t size)
{
    uint8_t exponent = 0U;

    while (size > 16U) {
        size >>= 1U;
        exponent++;
    }

    return exponent;
}

static size_t peer_block_bytes(uint32_t number, bool more, uint8_t exponent, uint8_t *buffer)
{
    uint32_t value = (number << 4U) | (more ? 0x8U : 0U) | exponent;
    uint8_t bytes[4];
    size_t count = 0U;
    size_t i;

    if (value == 0U) {
        return 0U;
    }

    do {
        bytes[count++] = (uint8_t)(value & 0xFFU);
        value >>= 8U;
    } while (value != 0U);

    for (i = 0U; i < count; ++i) {
        buffer[i] = bytes[count - 1U - i];
    }

    return count;
}

static void peer_block_decode(uint32_t value, uint32_t *number, bool *more, size_t *size)
{
    *number = value >> 4U;
    *more = (value & 0x8U) != 0U;
    *size = (size_t)16U << (value & 0x7U);
}

static int peer_send_block_frame(int fd, uint32_t number, bool more, size_t announced_size,
                                 size_t announced_total, const uint8_t *payload,
                                 size_t payload_length)
{
    static uint8_t buffer[PEER_FRAME_MAX];
    struct sirena_lwm2m_rfc8323_message message;
    struct sirena_lwm2m_rfc8323_option options[5];
    static const uint8_t token[2] = { PEER_BLOCK_TOKEN_0, PEER_BLOCK_TOKEN_1 };
    uint8_t seg5 = '5';
    uint8_t seg0 = '0';
    uint8_t size_exponent = 0U;
    uint8_t block_value[4];
    size_t block_value_length = 0U;
    uint8_t size_value[4];
    size_t size_value_length = 0U;
    size_t length = 0U;

    memset(&message, 0, sizeof(message));
    memset(options, 0, sizeof(options));

    size_exponent = peer_block_exponent(announced_size);
    block_value_length = peer_block_bytes(number, more, size_exponent, block_value);
    size_value_length = peer_uint_bytes(announced_total, size_value, sizeof(size_value));

    options[0].number = SIRENA_LWM2M_COAP_OPTION_URI_PATH;
    options[0].length = 1U;
    options[0].value = &seg5;
    options[1].number = SIRENA_LWM2M_COAP_OPTION_URI_PATH;
    options[1].length = 1U;
    options[1].value = &seg0;
    options[2].number = SIRENA_LWM2M_COAP_OPTION_URI_PATH;
    options[2].length = 1U;
    options[2].value = &seg0;
    options[3].number = SIRENA_LWM2M_COAP_OPTION_BLOCK1;
    options[3].length = (uint16_t)block_value_length;
    options[3].value = block_value;
    options[4].number = SIRENA_LWM2M_COAP_OPTION_SIZE1;
    options[4].length = (uint16_t)size_value_length;
    options[4].value = size_value;

    message.code = PEER_CODE_PUT;
    message.token = token;
    message.token_length = sizeof(token);
    memcpy(message.options, options, sizeof(options));
    message.option_count = 5U;
    message.payload = payload;
    message.payload_length = payload_length;

    if (sirena_lwm2m_rfc8323_encode(&message, buffer, sizeof(buffer), &length) != 0) {
        return -EINVAL;
    }

    return peer_send_bytes(fd, buffer, length);
}

static size_t peer_effective_block_size(void)
{
    size_t configured = CONFIG_SIRENA_LWM2M_COAP_TLS_BLOCK_SIZE;

    if (configured > CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX) {
        configured = CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX;
    }

    return sirena_lwm2m_block_effective_size(configured,
                                              CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE);
}

static int peer_send_next_block(int fd)
{
    const uint8_t *payload = &peer_package[0];
    size_t offset = (size_t)peer_blocks.next * peer_blocks.announced_size;
    size_t length = PEER_PACKAGE_SIZE;
    uint32_t blocks;
    bool more;

    if (offset >= PEER_PACKAGE_SIZE) {
        return -EINVAL;
    }

    length -= offset;
    if (length > peer_blocks.announced_size) {
        length = peer_blocks.announced_size;
    }
    if (peer_blocks.payload_length != 0U && peer_blocks.payload_length < length) {
        length = peer_blocks.payload_length;
    }
    payload = &peer_package[offset];

    blocks = (uint32_t)((PEER_PACKAGE_SIZE + peer_blocks.announced_size - 1U) /
                         peer_blocks.announced_size);
    more = peer_blocks.next + 1U < blocks;

    return peer_send_block_frame(fd, peer_blocks.next, more, peer_blocks.announced_size,
                                 peer_blocks.announced_total, payload, length);
}

static int peer_send_download_reference(int fd)
{
    static const uint8_t token[2] = { PEER_DOWNLOAD_REFERENCE_TOKEN_0,
                                      PEER_DOWNLOAD_REFERENCE_TOKEN_1 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x61, 40 };

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options),
                           NULL, 0U);
}

static int peer_send_download_request(int fd, uint32_t number)
{
    static const uint8_t token[2] = { PEER_DOWNLOAD_TOKEN_0, PEER_DOWNLOAD_TOKEN_1 };
    uint8_t options[12];
    uint8_t block_value[4];
    uint8_t size_exponent = 0U;
    size_t block_value_length = 0U;
    size_t length = 0U;

    size_exponent = peer_block_exponent(PEER_DOWNLOAD_BLOCK_SIZE);
    block_value_length = peer_block_bytes(number, true, size_exponent, block_value);

    options[length++] = 0xB1;
    options[length++] = '3';
    options[length++] = 0x01;
    options[length++] = '0';
    options[length++] = 0x61;
    options[length++] = 40;
    options[length++] = (uint8_t)((6U << 4) | (block_value_length & 0x0FU));
    memcpy(&options[length], block_value, block_value_length);
    length += block_value_length;

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, length, NULL, 0U);
}



static int peer_send_oversized_package_frame(int fd)
{
    static const uint8_t token[2] = { PEER_PACKAGE_TOKEN_0, PEER_PACKAGE_TOKEN_1 };
    static const uint8_t options[6] = { 0xB1, '5', 0x01, '0', 0x01, '0' };

    return peer_send_frame(fd, PEER_CODE_PUT, token, sizeof(token), options, sizeof(options),
                           peer_oversized_package, sizeof(peer_oversized_package));
}

static int peer_send_partial_package_frame(int fd, size_t payload_bytes)
{
    static uint8_t buffer[PEER_FRAME_MAX];
    static const uint8_t token[2] = { PEER_PACKAGE_TOKEN_0, PEER_PACKAGE_TOKEN_1 };
    static const uint8_t options[6] = { 0xB1, '5', 0x01, '0', 0x01, '0' };
    size_t total = sizeof(options) + 1U + PEER_PACKAGE_SIZE;
    size_t cursor = 0U;

    if (payload_bytes > PEER_PACKAGE_SIZE) {
        payload_bytes = PEER_PACKAGE_SIZE;
    }

    buffer[cursor] = (uint8_t)((14U << 4) | (uint8_t)sizeof(token));
    ++cursor;
    buffer[cursor] = (uint8_t)((total - 269U) >> 8);
    ++cursor;
    buffer[cursor] = (uint8_t)(total - 269U);
    ++cursor;
    buffer[cursor] = PEER_CODE_PUT;
    ++cursor;
    memcpy(&buffer[cursor], token, sizeof(token));
    cursor += sizeof(token);
    memcpy(&buffer[cursor], options, sizeof(options));
    cursor += sizeof(options);
    buffer[cursor] = 0xFFU;
    ++cursor;
    memset(&buffer[cursor], 0xA5U, payload_bytes);
    cursor += payload_bytes;

    return peer_send_bytes(fd, buffer, cursor);
}

static int peer_send_read_after_package(int fd)
{
    static const uint8_t token[2] = { PEER_AFTER_PACKAGE_TOKEN_0, PEER_AFTER_PACKAGE_TOKEN_1 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options), NULL,
                           0U);
}
#endif

static int peer_send_oversized(int fd)
{
    static const uint8_t token[2] = { 0x60, 0x61 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };
    static uint8_t payload[600];

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options),
                           payload, sizeof(payload));
}

static int peer_send_fetch(int fd)
{
    static const uint8_t token[2] = { 0x90, 0x91 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };

    return peer_send_frame(fd, 0x05, token, sizeof(token), options, sizeof(options), NULL, 0U);
}

static int peer_send_write_composite(int fd)
{
    static const uint8_t token[2] = { 0xA0, 0xA1 };
    static const uint8_t options[6] = { 0xB1, '3', 0x01, '0', 0x01, '0' };

    return peer_send_frame(fd, 0x07, token, sizeof(token), options, sizeof(options), NULL, 0U);
}

static int peer_send_observe(int fd)
{
    static const uint8_t token[2] = { 0x70, 0x71 };
    static const uint8_t options[7] = { 0x60, 0x51, '1', 0x01, '0', 0x01, '1' };

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options), NULL,
                           0U);
}

static int peer_send_cancel_observe(int fd)
{
    static const uint8_t token[2] = { 0x70, 0x71 };
    static const uint8_t options[8] = { 0x61, 0x01, 0x51, '1', 0x01, '0', 0x01, '1' };

    return peer_send_frame(fd, PEER_CODE_GET, token, sizeof(token), options, sizeof(options), NULL,
                           0U);
}

static int peer_send_ping(int fd)
{
    static const uint8_t token[2] = { 0xA1, 0xB2 };

    return peer_send_frame(fd, SIRENA_LWM2M_RFC8323_CODE_PING, token, sizeof(token), NULL, 0U, NULL,
                           0U);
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
            peer.registration_count++;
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
        } else if (strncmp(path, "/dp", 3) == 0) {
            kind = PEER_KIND_REQUEST;
            peer.send_seen = true;
            peer.send_code = message->code;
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
    case PEER_CODE_CONTENT:
    case PEER_CODE_CHANGED:
    case PEER_CODE_CONTINUE:
    case PEER_CODE_METHOD_NOT_ALLOWED:
    case PEER_CODE_REQUEST_TOO_LARGE:
    case 0x80: {
        struct peer_answer *answer;

        kind = PEER_KIND_ANSWER;
        if (peer.answer_count < PEER_ANSWER_MAX) {
            answer = &peer.answers[peer.answer_count];
            peer.answer_count++;
        } else {
            answer = &peer.answers[0];
        }

        answer->seen = true;
        answer->code = message->code;
        if (token_length == 2U && token[0] == PEER_LARGE_PAYLOAD_TOKEN_0 &&
            token[1] == PEER_LARGE_PAYLOAD_TOKEN_1) {
            peer.large_payload_answered = true;
            peer.large_payload_answer_code = message->code;
        } else if (token_length == 2U && token[0] == PEER_AFTER_REFUSAL_TOKEN_0 &&
                   token[1] == PEER_AFTER_REFUSAL_TOKEN_1) {
            peer.after_refusal_answered = true;
        }
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
        if (token_length == 2U && token[0] == PEER_PACKAGE_TOKEN_0 &&
            token[1] == PEER_PACKAGE_TOKEN_1) {
            peer.package_answered = true;
            peer.package_answer_count++;
            peer.package_answer_code = message->code;
            peer.package_answered_after_complete = firmware_complete_seen;
            kind = PEER_KIND_PACKAGE_ANSWER;
        } else if (token_length == 2U && token[0] == PEER_AFTER_PACKAGE_TOKEN_0 &&
                   token[1] == PEER_AFTER_PACKAGE_TOKEN_1) {
            peer.post_package_answered = true;
        } else if (token_length == 2U && token[0] == PEER_DOWNLOAD_REFERENCE_TOKEN_0 &&
                   token[1] == PEER_DOWNLOAD_REFERENCE_TOKEN_1) {
            peer_download.reference_length = message->payload_length;
            if (peer_download.reference_length <= sizeof(peer_download.reference)) {
                memcpy((void *)peer_download.reference, message->payload,
                       peer_download.reference_length);
            }
        } else if (token_length == 2U && token[0] == PEER_DOWNLOAD_TOKEN_0 &&
                   token[1] == PEER_DOWNLOAD_TOKEN_1) {
            uint16_t i;
            uint32_t value = 0U;
            bool found = false;

            for (i = 0U; i < message->option_count; ++i) {
                if (message->options[i].number == SIRENA_LWM2M_COAP_OPTION_BLOCK2) {
                    uint16_t j;

                    for (j = 0U; j < message->options[i].length && j < 4U; ++j) {
                        value = (value << 8) | message->options[i].value[j];
                    }
                    found = true;
                    break;
                }
            }

            peer_download.last_code = message->code;
            if (!found) {
                peer_download.refused = true;
                peer_download.refusals++;
                peer_download.refusal_code = message->code;
            } else {
                uint32_t decoded_number = 0U;
                bool decoded_more = false;
                size_t decoded_size = 0U;

                peer_block_decode(value, &decoded_number, &decoded_more, &decoded_size);
                peer_download.blocks++;
                if (message->payload_length > peer_download.block_max) {
                    peer_download.block_max = message->payload_length;
                }
                if (peer_download.received + message->payload_length <=
                    sizeof(peer_download.bytes)) {
                    memcpy((void *)&peer_download.bytes[peer_download.received],
                           message->payload, message->payload_length);
                    peer_download.received += message->payload_length;
                }
                if (!decoded_more) {
                    peer_download.complete = true;
                }
            }
            kind = PEER_KIND_DOWNLOAD_ANSWER;
        } else if (token_length == 2U && token[0] == PEER_BLOCK_TOKEN_0 &&
                   token[1] == PEER_BLOCK_TOKEN_1) {
            uint16_t i;
            uint32_t value = 0U;
            bool found = false;
            uint32_t decoded_number = 0U;
            bool decoded_more = false;
            size_t decoded_size = 0U;

            for (i = 0U; i < message->option_count; ++i) {
                if (message->options[i].number == SIRENA_LWM2M_COAP_OPTION_BLOCK1) {
                    uint16_t j;

                    for (j = 0U; j < message->options[i].length && j < 4U; ++j) {
                        value = (value << 8) | message->options[i].value[j];
                    }
                    found = true;
                    break;
                }
            }

            peer_block_decode(value, &decoded_number, &decoded_more, &decoded_size);

            if (peer_blocks.answers < PEER_BLOCK_MAX) {
                volatile struct peer_block_answer *record =
                    &peer_blocks.answer[peer_blocks.answers];

                record->number = found ? decoded_number : 0U;
                record->more = found && decoded_more;
                record->size = found ? decoded_size : 0U;
                record->code = message->code;
            }
            peer_blocks.answers++;

            if (message->code == PEER_CODE_CHANGED) {
                peer_blocks.last_answered = true;
                kind = PEER_KIND_PACKAGE_ANSWER;
            } else if (message->code == PEER_CODE_CONTINUE) {
                kind = PEER_KIND_BLOCK_ANSWER;
            } else {
                peer_blocks.refused = true;
                kind = PEER_KIND_BLOCK_RETRY;
            }
        }
#endif
        answer->token_length = token_length;
        memcpy(answer->token, token, token_length);
        answer->content_format = peer_uint_option(message,
                                                   SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT);
        answer->payload_length = message->payload_length;
        if (answer->payload_length < sizeof(answer->payload)) {
            memcpy(answer->payload, message->payload, answer->payload_length);
        }
        peer.answered = true;
        if (peer.answer_count >= 8U) {
            peer.all_answered = true;
        }

        if (peer_has_option(message, SIRENA_LWM2M_COAP_OPTION_OBSERVE)) {
            if (!peer.observation_registered) {
                peer.observation_registered = true;
            } else {
                peer.notification_seen = true;
                peer.notification_count++;
            }
        }

        if (token_length >= 2U && token[0] == 0x70U && token[1] == 0x71U &&
            !peer_has_option(message, SIRENA_LWM2M_COAP_OPTION_OBSERVE)) {
            peer.observation_cancelled = true;
        }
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
        (void)peer_send_read(fd);
        (void)peer_send_discover(fd);
        (void)peer_send_write(fd);
        (void)peer_send_execute(fd);
        (void)peer_send_write_attributes(fd);
        (void)peer_send_oversized(fd);
        (void)peer_send_fetch(fd);
        (void)peer_send_write_composite(fd);
        (void)peer_send_observe(fd);
        if (peer.auto_cancel) {
            (void)peer_send_cancel_observe(fd);
        }
        (void)peer_send_large_payload_write(fd);
        (void)peer_send_read_after_refusal(fd);
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
        if (peer_download.active) {
            (void)peer_send_download_reference(fd);
            (void)peer_send_download_request(fd, peer_download.out_of_range ? 1000U : 0U);
        }
        if (peer_blocks.active) {
            peer_blocks.next = peer_blocks.first_number;
            (void)peer_send_next_block(fd);
            peer_blocks.next++;
            if (peer_close_after_partial) {
                peer.close_connection = true;
            }
        }
        if (peer_send_package) {
            (void)peer_send_package_frame(fd);
        }
        if (peer_send_oversized_package) {
            (void)peer_send_oversized_package_frame(fd);
        }
        if (peer_send_partial_package) {
            (void)peer_send_partial_package_frame(fd, peer_partial_package_bytes);
            if (peer_close_after_partial) {
                peer.close_connection = true;
            }
        }
#endif
        break;
    case PEER_KIND_UPDATE:
        (void)peer_send_changed(fd, token, token_length);
        break;
    case PEER_KIND_REQUEST:
        (void)peer_send_changed(fd, token, token_length);
        break;
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    case PEER_KIND_PACKAGE_ANSWER:
        (void)peer_send_read_after_package(fd);
        break;
    case PEER_KIND_BLOCK_ANSWER:
        if (!peer_blocks.last_answered) {
            (void)peer_send_next_block(fd);
            peer_blocks.next++;
        }
        break;
    case PEER_KIND_DOWNLOAD_ANSWER:
        if (peer_download.active && !peer_download.complete) {
            if (peer_download.refused) {
                peer_download.refused = false;
                peer_download.out_of_range = false;
                (void)peer_send_download_request(fd, 0U);
            } else {
                (void)peer_send_download_request(fd, peer_download.blocks);
            }
        }
        break;
    case PEER_KIND_BLOCK_RETRY:
        if (peer_blocks.retry_on_refusal && peer_blocks.answers > 0U) {
            size_t index = peer_blocks.answers - 1U;
            size_t accepted;

            if (index >= PEER_BLOCK_MAX) {
                index = PEER_BLOCK_MAX - 1U;
            }
            accepted = peer_blocks.answer[index].size;

            if (accepted != 0U) {
                peer_blocks.announced_size = accepted;
            }
            peer_blocks.payload_length = 0U;
            peer_blocks.next = 0U;
            (void)peer_send_next_block(fd);
            peer_blocks.next = 1U;
        }
        break;
#endif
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

    while (true) {
        fd = zsock_accept(peer_listen_socket, (struct net_sockaddr *)&address, &address_length);
        if (fd < 0) {
            peer_fail();
            return;
        }

        peer_client_socket = fd;
        peer.connection_count++;
        peer.connection_closed = false;
        used = 0U;

        while (true) {
            struct sirena_lwm2m_rfc8323_message message;
            size_t frame_length = 0U;
            int rc;

            if (peer.close_connection) {
                peer.close_connection = false;
                (void)zsock_close(fd);
                peer_client_socket = -1;
                peer.connection_closed = true;
                break;
            }

            while (true) {
                if (used > 0U) {
                    rc = sirena_lwm2m_rfc8323_frame_size(buffer, used, &frame_length);
                    if (rc == 0) {
                        break;
                    }

                    if (rc != -ENOMEM) {
                        peer_fail();
                        (void)zsock_close(fd);
                        peer_client_socket = -1;
                        return;
                    }
                }

                if (used >= sizeof(buffer)) {
                    peer_fail();
                    (void)zsock_close(fd);
                    peer_client_socket = -1;
                    return;
                }

                {
                    ssize_t chunk = zsock_recv(fd, buffer + used, sizeof(buffer) - used, 0);

                    if (chunk <= 0) {
                        (void)zsock_close(fd);
                        peer_client_socket = -1;
                        peer.connection_closed = true;
                        break;
                    }

                    used += (size_t)chunk;
                }
            }

            if (peer_client_socket < 0) {
                break;
            }

            rc = sirena_lwm2m_rfc8323_decode(buffer, frame_length, &message);
            if (rc != 0) {
                peer_fail();
                (void)zsock_close(fd);
                peer_client_socket = -1;
                break;
            }

            peer_handle(&message, fd);

            if (peer.close_connection) {
                peer.close_connection = false;
                (void)zsock_close(fd);
                peer_client_socket = -1;
                peer.connection_closed = true;
                break;
            }

            memmove(buffer, buffer + frame_length, used - frame_length);
            used -= frame_length;
        }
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
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_CERTIFICATE,
        .identity = sirena_test_client_certificate,
        .identity_length = sizeof(sirena_test_client_certificate),
        .server_public_key = sirena_test_ca_certificate,
        .server_public_key_length = sizeof(sirena_test_ca_certificate),
        .secret_key = sirena_test_client_key,
        .secret_key_length = sizeof(sirena_test_client_key),
        .short_server_id = 1U,
        .lifetime = PEER_LIFETIME,
    };
    int rc;

    rc = sirena_lwm2m_provision(&provisioning);
    zassert_equal(rc, 0, "provisioning failed: %d", rc);
}

static void peer_tls_credentials(void)
{
    sec_tag_t tags[] = { (sec_tag_t)PEER_TLS_SEC_TAG };
    int verify = ZSOCK_TLS_PEER_VERIFY_NONE;
    int rc;

    rc = tls_credential_add((sec_tag_t)PEER_TLS_SEC_TAG, TLS_CREDENTIAL_CA_CERTIFICATE,
                            sirena_test_ca_certificate, sizeof(sirena_test_ca_certificate));
    zassert_equal(rc, 0, "the peer trust anchor failed: %d", rc);

    rc = tls_credential_add((sec_tag_t)PEER_TLS_SEC_TAG, TLS_CREDENTIAL_PUBLIC_CERTIFICATE,
                            sirena_test_server_certificate, sizeof(sirena_test_server_certificate));
    zassert_equal(rc, 0, "the peer certificate failed: %d", rc);

    rc = tls_credential_add((sec_tag_t)PEER_TLS_SEC_TAG, TLS_CREDENTIAL_PRIVATE_KEY,
                            sirena_test_server_key, sizeof(sirena_test_server_key));
    zassert_equal(rc, 0, "the peer private key failed: %d", rc);

    rc = zsock_setsockopt(peer_listen_socket, ZSOCK_SOL_TLS, ZSOCK_TLS_SEC_TAG_LIST, tags,
                          sizeof(tags));
    zassert_equal(rc, 0, "the peer credential setup failed: %d errno %d", rc, errno);

    rc = zsock_setsockopt(peer_listen_socket, ZSOCK_SOL_TLS, ZSOCK_TLS_PEER_VERIFY, &verify,
                          sizeof(verify));
    zassert_equal(rc, 0, "the peer verification setup failed: %d", rc);
}

static void peer_tls_credentials_remove(void)
{
    (void)tls_credential_delete((sec_tag_t)PEER_TLS_SEC_TAG, TLS_CREDENTIAL_CA_CERTIFICATE);
    (void)tls_credential_delete((sec_tag_t)PEER_TLS_SEC_TAG, TLS_CREDENTIAL_PUBLIC_CERTIFICATE);
    (void)tls_credential_delete((sec_tag_t)PEER_TLS_SEC_TAG, TLS_CREDENTIAL_PRIVATE_KEY);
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
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    peer_send_package = false;
    peer_send_oversized_package = false;
    peer_send_partial_package = false;
    peer_close_after_partial = false;
    peer_partial_package_bytes = 0U;

    memset((void *)&peer_blocks, 0, sizeof(peer_blocks));
    memset((void *)&peer_download, 0, sizeof(peer_download));
#endif

    peer_listen_socket = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TLS_1_2);
    zassert_true(peer_listen_socket >= 0, "peer socket failed: %d", errno);

    peer_tls_credentials();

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

    rc = snprintf(peer_server_uri, sizeof(peer_server_uri), "coaps+tcp://127.0.0.1:%u",
                  net_ntohs(address.sin_port));
    zassert_true(rc > 0 && rc < (int)sizeof(peer_server_uri), "peer uri build failed");

    rc = sirena_lwm2m_registry_init();
    zassert_equal(rc, 0, "registry init failed");

    rc = sirena_lwm2m_objects_init();
    zassert_equal(rc, 0, "objects init failed");

    peer_provision();

    rc = sirena_lwm2m_coap_tls_set_endpoint_name(PEER_ENDPOINT_NAME);
    zassert_equal(rc, 0, "endpoint name rejected: %d", rc);

    tid = k_thread_create(&peer_thread, peer_stack, PEER_STACK_SIZE, peer_thread_entry, NULL, NULL,
                          NULL, 5, 0, K_NO_WAIT);
    zassert_true(tid != NULL, "peer thread failed");

    peer_start_rc = sirena_lwm2m_coap_tls_start();
    if (peer_start_rc != 0) {
        printk("sirena lwm2m coap/tls: the peer could not start the binding: %d\n", peer_start_rc);
    }
}

static void peer_after(void *fixture)
{
    (void)fixture;

    (void)sirena_lwm2m_coap_tls_stop();

    if (peer_client_socket >= 0) {
        (void)zsock_close(peer_client_socket);
        peer_client_socket = -1;
    }

    if (peer_listen_socket >= 0) {
        (void)zsock_close(peer_listen_socket);
        peer_listen_socket = -1;
    }

    (void)k_thread_join(&peer_thread, K_SECONDS(2));

    peer_tls_credentials_remove();
}


ZTEST(sirena_lwm2m_coap_tls_peer, test_send_over_the_connection)
{
    struct sirena_lwm2m_send_record record = {
        .object_id = 1U,
        .instance_id = 0U,
        .resource_id = 1U,
    };
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    rc = sirena_lwm2m_send(&record, 1U);
    zassert_equal(rc, 0, "send failed: %d", rc);

    zassert_true(peer_wait_for(&peer.send_seen, PEER_TIMEOUT_MS), "the peer saw no send");
    zassert_equal(peer.send_code, PEER_CODE_POST, "the send is not a POST");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_reconnects_after_a_closed_connection)
{
    int rc;
    int socket_to_close;
    int64_t deadline;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);
    zassert_true(peer.registration_seen, "the peer saw no registration");
    zassert_equal(peer.connection_count, 1, "unexpected connection count");
    zassert_equal(peer.registration_count, 1, "unexpected registration count");

    socket_to_close = peer_client_socket;
    peer_client_socket = -1;
    if (socket_to_close >= 0) {
        (void)zsock_close(socket_to_close);
    }

    deadline = k_uptime_get() + PEER_TIMEOUT_MS;
    while (peer.connection_count < 2U && k_uptime_get() < deadline) {
        k_msleep(20);
    }
    zassert_true(peer.connection_count >= 2U, "the peer did not accept a second connection");

    deadline = k_uptime_get() + PEER_TIMEOUT_MS;
    while (peer.registration_count < 2U && k_uptime_get() < deadline) {
        k_msleep(20);
    }
    zassert_true(peer.registration_count >= 2U, "the peer saw no second registration");
    zassert_true(peer.registration_seen, "the peer lost the registration state");

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "second register failed: %d", rc);
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)

ZTEST(sirena_lwm2m_coap_tls_peer, test_receives_a_package_larger_than_one_frame)
{
    size_t i;
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    for (i = 0U; i < sizeof(peer_package); ++i) {
        peer_package[i] = (uint8_t)(i & 0xFFU);
    }

    firmware_begin_size = 0U;
    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_chunk_max = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    memset(firmware_bytes, 0, sizeof(firmware_bytes));
    peer_send_package = true;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.package_answered, PEER_TIMEOUT_MS),
                 "the peer saw no answer to the package");
    zassert_equal(peer.package_answer_count, 1U, "the package was answered more than once");
    zassert_equal(peer.package_answer_code, PEER_CODE_CHANGED,
                  "the package was not answered with 2.04 Changed");
    zassert_true(peer.package_answered_after_complete,
                 "the package was answered before the last chunk reached the application");

    zassert_false(firmware_failed, "the transfer failed");
    zassert_equal(firmware_begin_size, PEER_PACKAGE_SIZE, "the package size was not announced");
    zassert_equal(firmware_chunk_total, PEER_PACKAGE_SIZE, "the application received fewer bytes");
    zassert_true(firmware_complete_seen, "the transfer did not complete");
    zassert_equal(memcmp(firmware_bytes, peer_package, PEER_PACKAGE_SIZE), 0,
                  "the application received other bytes than the server wrote");
    zassert_true(firmware_chunk_calls > 1U, "the package arrived in a single chunk");
    zassert_equal(firmware_chunk_max, PEER_PACKAGE_BLOCK_SIZE,
                  "a chunk was larger than the effective block size");
    zassert_equal(firmware_chunk_calls, PEER_PACKAGE_SIZE / PEER_PACKAGE_BLOCK_SIZE,
                  "the package did not arrive in one chunk per block");

    zassert_true(peer_wait_for(&peer.post_package_answered, PEER_TIMEOUT_MS),
                 "the client stopped answering after the transfer");
    zassert_false(peer.connection_closed, "the connection was closed after the transfer");
    zassert_equal(peer.registration_count, 1U, "the client registered again after the transfer");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_refuses_a_package_larger_than_the_package_size_limit)
{
    size_t i;
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    if (CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX + 1U > PEER_FRAME_MAX - 16U) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    for (i = 0U; i < sizeof(peer_oversized_package); ++i) {
        peer_oversized_package[i] = (uint8_t)(i & 0xFFU);
    }

    firmware_begin_size = 0U;
    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_chunk_max = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    firmware_fail_calls = 0U;
    firmware_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    peer_send_oversized_package = true;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.package_answered, PEER_TIMEOUT_MS),
                 "the peer saw no answer to the package");
    zassert_equal(peer.package_answer_count, 1U, "the package was answered more than once");
    zassert_equal(peer.package_answer_code, PEER_CODE_REQUEST_TOO_LARGE,
                  "the package over the limit was not refused");
    zassert_equal(firmware_begin_size, 0U, "the package over the limit was announced");
    zassert_equal(firmware_chunk_calls, 0U, "the application received a chunk of the package");
    zassert_false(firmware_complete_seen, "the refused package completed");
    zassert_true(firmware_failed, "the refused package did not fail");
    zassert_equal(firmware_fail_calls, 1U, "the application was told more than once");
    zassert_equal(firmware_fail_result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE,
                  "the refusal did not report the missing space");
    zassert_true(peer_wait_for(&peer.post_package_answered, PEER_TIMEOUT_MS),
                 "the client stopped answering after the refusal");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_aborts_an_interrupted_transfer)
{
    int64_t state = -1;
    size_t length = sizeof(state);
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    firmware_fail_calls = 0U;
    firmware_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    peer_send_partial_package = true;
    peer_partial_package_bytes = 64U;
    peer_close_after_partial = true;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&firmware_failed, PEER_TIMEOUT_MS),
                 "the interrupted transfer did not fail");
    zassert_equal(firmware_fail_calls, 1U, "the application was told more than once");
    zassert_equal(firmware_fail_result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE,
                  "the interruption did not report the broken package");
    zassert_false(firmware_complete_seen, "the interrupted transfer completed");

    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "the state could not be read: %d", rc);
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE,
                  "the abandoned package can still be installed");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_receives_a_package_in_blocks)
{
    size_t i;
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    for (i = 0U; i < sizeof(peer_package); ++i) {
        peer_package[i] = (uint8_t)(i & 0xFFU);
    }

    firmware_begin_size = 0U;
    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_chunk_max = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    memset(firmware_bytes, 0, sizeof(firmware_bytes));

    memset((void *)&peer_blocks, 0, sizeof(peer_blocks));
    peer_blocks.active = true;
    peer_blocks.retry_on_refusal = true;
    peer_blocks.announced_size = PEER_PACKAGE_BLOCK_SIZE;
    peer_blocks.announced_total = PEER_PACKAGE_SIZE;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer_blocks.last_answered, PEER_TIMEOUT_MS),
                 "the block transfer did not finish");
    zassert_equal(peer_blocks.answers, PEER_PACKAGE_SIZE / PEER_PACKAGE_BLOCK_SIZE,
                  "the peer did not see one answer per block");

    for (i = 0U; i < PEER_PACKAGE_SIZE / PEER_PACKAGE_BLOCK_SIZE; ++i) {
        zassert_equal(peer_blocks.answer[i].number, i, "the answer of a block has a wrong number");
        zassert_equal(peer_blocks.answer[i].more,
                      i + 1U < PEER_PACKAGE_SIZE / PEER_PACKAGE_BLOCK_SIZE,
                      "the answer of a block has a wrong more flag");
        zassert_equal(peer_blocks.answer[i].size, PEER_PACKAGE_BLOCK_SIZE,
                      "the answer of a block has a wrong size");
        zassert_equal(peer_blocks.answer[i].code,
                      i + 1U < PEER_PACKAGE_SIZE / PEER_PACKAGE_BLOCK_SIZE ? PEER_CODE_CONTINUE
                                                                           : PEER_CODE_CHANGED,
                      "the answer of a block has a wrong code");
    }

    zassert_false(firmware_failed, "the transfer failed");
    zassert_equal(firmware_begin_size, PEER_PACKAGE_SIZE, "the package size was not announced");
    zassert_equal(firmware_chunk_total, PEER_PACKAGE_SIZE, "the application received fewer bytes");
    zassert_true(firmware_complete_seen, "the transfer did not complete");
    zassert_equal(memcmp(firmware_bytes, peer_package, PEER_PACKAGE_SIZE), 0,
                  "the application received other bytes than the server wrote");
    zassert_equal(firmware_chunk_calls, PEER_PACKAGE_SIZE / PEER_PACKAGE_BLOCK_SIZE,
                  "the package did not arrive in one chunk per block");
    zassert_equal(firmware_chunk_max, PEER_PACKAGE_BLOCK_SIZE,
                  "a chunk was larger than the effective block size");

    zassert_true(peer_wait_for(&peer.post_package_answered, PEER_TIMEOUT_MS),
                 "the client stopped answering after the transfer");
    zassert_false(peer.connection_closed, "the connection was closed after the transfer");
    zassert_equal(peer.registration_count, 1U, "the client registered again after the transfer");
}
ZTEST(sirena_lwm2m_coap_tls_peer, test_refuses_a_block_over_the_effective_limit)
{
    size_t i;
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    for (i = 0U; i < sizeof(peer_package); ++i) {
        peer_package[i] = (uint8_t)(i & 0xFFU);
    }

    firmware_begin_size = 0U;
    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_chunk_max = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    firmware_fail_calls = 0U;
    memset(firmware_bytes, 0, sizeof(firmware_bytes));

    memset((void *)&peer_blocks, 0, sizeof(peer_blocks));
    peer_blocks.active = true;
    peer_blocks.retry_on_refusal = true;
    peer_blocks.announced_size = PEER_PACKAGE_BLOCK_SIZE * 2U;
    peer_blocks.announced_total = PEER_PACKAGE_SIZE;
    peer_blocks.payload_length = PEER_PACKAGE_BLOCK_SIZE;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer_blocks.last_answered, PEER_TIMEOUT_MS),
                 "the block transfer did not finish");
    zassert_true(peer_blocks.refused, "the block over the limit was not refused");
    zassert_equal(peer_blocks.answer[0].code, PEER_CODE_REQUEST_TOO_LARGE,
                  "the block over the limit was not refused with 4.13");
    zassert_equal(peer_blocks.answer[0].size, peer_effective_block_size(),
                  "the refusal did not carry the block size the client accepts");
    zassert_equal(peer_blocks.answer[peer_blocks.answers - 1U].code, PEER_CODE_CHANGED,
                  "the last block was not answered with 2.04 Changed");
    zassert_false(firmware_failed, "the transfer failed");
    zassert_equal(firmware_chunk_total, PEER_PACKAGE_SIZE,
                  "the application received fewer bytes");
    zassert_true(firmware_complete_seen, "the transfer did not complete");
    zassert_equal(memcmp(firmware_bytes, peer_package, PEER_PACKAGE_SIZE), 0,
                  "the application received other bytes than the server wrote");
}
ZTEST(sirena_lwm2m_coap_tls_peer, test_refuses_a_block_that_does_not_continue_the_transfer)
{
    size_t i;
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    for (i = 0U; i < sizeof(peer_package); ++i) {
        peer_package[i] = (uint8_t)(i & 0xFFU);
    }

    firmware_begin_size = 0U;
    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_chunk_max = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    firmware_fail_calls = 0U;
    memset(firmware_bytes, 0, sizeof(firmware_bytes));

    memset((void *)&peer_blocks, 0, sizeof(peer_blocks));
    peer_blocks.active = true;
    peer_blocks.retry_on_refusal = true;
    peer_blocks.first_number = 1U;
    peer_blocks.announced_size = PEER_PACKAGE_BLOCK_SIZE;
    peer_blocks.announced_total = PEER_PACKAGE_SIZE;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer_blocks.last_answered, PEER_TIMEOUT_MS),
                 "the block transfer did not finish");
    zassert_true(peer_blocks.refused, "the block out of sequence was not refused");
    zassert_equal(peer_blocks.answer[0].code, PEER_CODE_BAD_REQUEST,
                  "the block out of sequence was not refused with 4.00");
    zassert_equal(peer_blocks.answer[peer_blocks.answers - 1U].code, PEER_CODE_CHANGED,
                  "the last block was not answered with 2.04 Changed");
    zassert_false(firmware_failed, "the transfer failed");
    zassert_equal(firmware_chunk_total, PEER_PACKAGE_SIZE,
                  "the application received fewer bytes");
    zassert_true(firmware_complete_seen, "the transfer did not complete");
    zassert_equal(memcmp(firmware_bytes, peer_package, PEER_PACKAGE_SIZE), 0,
                  "the application received other bytes than the server wrote");
}
ZTEST(sirena_lwm2m_coap_tls_peer, test_refuses_a_block_transfer_over_the_package_size_limit)
{
    size_t i;
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    for (i = 0U; i < sizeof(peer_package); ++i) {
        peer_package[i] = (uint8_t)(i & 0xFFU);
    }

    firmware_begin_size = 0U;
    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_chunk_max = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    firmware_fail_calls = 0U;
    memset(firmware_bytes, 0, sizeof(firmware_bytes));

    memset((void *)&peer_blocks, 0, sizeof(peer_blocks));
    peer_blocks.active = true;
    peer_blocks.retry_on_refusal = false;
    peer_blocks.announced_size = PEER_PACKAGE_BLOCK_SIZE;
    peer_blocks.announced_total = CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX + 1U;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer_blocks.refused, PEER_TIMEOUT_MS),
                 "the transfer over the limit was not refused");
    zassert_equal(peer_blocks.answer[0].code, PEER_CODE_REQUEST_TOO_LARGE,
                  "the transfer over the limit was not refused with 4.13");
    zassert_equal(firmware_chunk_calls, 0U,
                  "the application received a chunk of the refused transfer");
    zassert_equal(firmware_chunk_total, 0U,
                  "the application received bytes of the refused transfer");
    zassert_false(firmware_complete_seen, "the refused transfer completed");
    zassert_true(firmware_failed, "the refused transfer did not fail");
    zassert_equal(firmware_fail_calls, 1U, "the application was told more than once");
}
ZTEST(sirena_lwm2m_coap_tls_peer, test_aborts_an_interrupted_block_transfer)
{
    int64_t state = -1;
    size_t length = sizeof(state);
    size_t i;
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    for (i = 0U; i < sizeof(peer_package); ++i) {
        peer_package[i] = (uint8_t)(i & 0xFFU);
    }

    firmware_begin_size = 0U;
    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_chunk_max = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    firmware_fail_calls = 0U;
    memset(firmware_bytes, 0, sizeof(firmware_bytes));

    memset((void *)&peer_blocks, 0, sizeof(peer_blocks));
    peer_blocks.active = true;
    peer_blocks.retry_on_refusal = true;
    peer_blocks.announced_size = PEER_PACKAGE_BLOCK_SIZE;
    peer_blocks.announced_total = PEER_PACKAGE_SIZE;
    peer_close_after_partial = true;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&firmware_failed, PEER_TIMEOUT_MS),
                 "the interrupted transfer did not fail");
    zassert_equal(firmware_fail_calls, 1U, "the application was told more than once");
    zassert_false(firmware_complete_seen, "the interrupted transfer completed");

    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "the state could not be read: %d", rc);
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE,
                  "the abandoned package can still be installed");
}
ZTEST(sirena_lwm2m_coap_tls_peer, test_serves_an_answer_in_blocks)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    memset((void *)&peer_download, 0, sizeof(peer_download));
    peer_download.active = true;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer_download.complete, PEER_TIMEOUT_MS),
                 "the peer did not receive the whole answer");
    zassert_equal(peer_download.refusals, 0U, "a block of the answer was refused");
    zassert_equal(peer_download.last_code, PEER_CODE_CONTENT,
                  "the last block of the answer was not answered with 2.05 Content");
    zassert_true(peer_download.blocks > 1U, "the answer did not arrive in more than one block");
    zassert_true(peer_download.reference_length > 0U, "the peer saw no whole answer");
    zassert_equal(peer_download.received, peer_download.reference_length,
                  "the blocks do not carry the bytes of the answer");
    zassert_mem_equal((const void *)peer_download.bytes,
                      (const void *)peer_download.reference,
                      peer_download.reference_length,
                      "the blocks carry other bytes than the answer");
    zassert_true(peer_download.block_max <= PEER_DOWNLOAD_BLOCK_SIZE,
                 "a block carried more bytes than the peer asked for");
    zassert_false(peer.connection_closed, "the connection was closed after the transfer");
}
ZTEST(sirena_lwm2m_coap_tls_peer, test_survives_a_block_request_out_of_range)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    memset((void *)&peer_download, 0, sizeof(peer_download));
    peer_download.active = true;
    peer_download.out_of_range = true;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer_download.complete, PEER_TIMEOUT_MS),
                 "the peer did not receive the whole answer");
    zassert_equal(peer_download.refusals, 1U, "the block out of range was not refused");
    zassert_equal(peer_download.refusal_code, PEER_CODE_BAD_REQUEST,
                  "the block out of range was not refused with 4.00");
    zassert_true(peer_download.blocks > 1U, "the answer did not arrive in more than one block");
    zassert_equal(peer_download.received, peer_download.reference_length,
                  "the blocks do not carry the bytes of the answer");
    zassert_mem_equal((const void *)peer_download.bytes,
                      (const void *)peer_download.reference,
                      peer_download.reference_length,
                      "the blocks carry other bytes than the answer");
    zassert_false(peer.connection_closed, "the connection was closed after the refusal");
}

#if defined(CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS) && \
    (CONFIG_SIRENA_LWM2M_COAP_TLS_RESPONSE_TIMEOUT_MS <= 2000)

ZTEST(sirena_lwm2m_coap_tls_peer, test_ends_a_stalled_transfer_with_a_failure)
{
    int64_t state = -1;
    size_t length = sizeof(state);
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    firmware_callbacks_register();

    firmware_chunk_total = 0U;
    firmware_chunk_calls = 0U;
    firmware_complete_seen = false;
    firmware_failed = false;
    firmware_fail_calls = 0U;
    firmware_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    peer_send_partial_package = true;
    peer_partial_package_bytes = 64U;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&firmware_failed, PEER_TIMEOUT_MS),
                 "the stalled transfer did not fail");
    zassert_equal(firmware_fail_calls, 1U, "the application was told more than once");
    zassert_equal(firmware_fail_result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE,
                  "the stall did not report the broken package");
    zassert_false(firmware_complete_seen, "the stalled transfer completed");

    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "the state could not be read: %d", rc);
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "the state is not idle");
}

#endif

#endif

ZTEST_SUITE(sirena_lwm2m_coap_tls_peer, NULL, peer_setup, peer_before, peer_after, NULL);

ZTEST(sirena_lwm2m_coap_tls_peer, test_refuses_a_payload_larger_than_the_buffer)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    if (CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX + 1U >
        CONFIG_SIRENA_LWM2M_COAP_TLS_MAX_MESSAGE_SIZE - 16U) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.large_payload_answered, PEER_TIMEOUT_MS),
                 "the client did not answer the large payload");
    zassert_equal(peer.large_payload_answer_code, PEER_CODE_REQUEST_TOO_LARGE,
                  "the large payload was not refused");
    zassert_true(peer_wait_for(&peer.after_refusal_answered, PEER_TIMEOUT_MS),
                 "the client stopped answering after the refusal");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_registers_over_the_connection)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_false(peer.failed, "the peer failed");
    zassert_true(peer.capability_seen, "the peer saw no capability message");
    zassert_true(peer.registration_seen, "the peer saw no registration");
    zassert_equal(peer.registration_code, PEER_CODE_POST, "the registration is not a POST");
    zassert_str_equal(peer.registration_path, "/rd", "unexpected registration path");
    zassert_equal(peer.registration_query_count, 4, "one option per query parameter expected");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count,
                                 "ep=sirena-tls-test"), "missing endpoint name");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count, "lt=300"),
                 "missing lifetime");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count, "lwm2m=1.2"),
                 "missing lwm2m version");
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count, "b=T"),
                 "missing binding mode");
    zassert_equal(peer.registration_content_format, PEER_CONTENT_FORMAT_LINK,
                  "unexpected content format");
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    zassert_str_equal(peer.registration_payload, "</1/0>,</3/0>,</5/0>",
                      "unexpected registration payload");
#else
    zassert_str_equal(peer.registration_payload, "</1/0>,</3/0>", "unexpected registration payload");
#endif
    zassert_true(peer_has_query(peer.registration_query, peer.registration_query_count, "b=T"),
                 "the binding mode is not the TCP one");
    zassert_equal(peer.capability_size, PEER_MAX_MESSAGE_SIZE,
                  "the announced maximum message size is wrong");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_answers_the_capability_message_of_the_server)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.capability_answered, PEER_TIMEOUT_MS), "no capability answer");
    zassert_true(peer.capability_count >= 2U, "the client did not answer the capability message");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_answers_the_management_requests_of_the_server)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.all_answered, PEER_TIMEOUT_MS),
                 "the client did not answer every request");
    zassert_true(peer.answer_count >= 8U, "the client did not answer every request");

    zassert_equal(peer.answers[0].code, PEER_CODE_CONTENT, "the read was not answered");
    zassert_equal(peer.answers[0].token[0], 0x10, "the read has the wrong token");
    zassert_equal(peer.answers[0].content_format, CONFIG_SIRENA_LWM2M_PREFERRED_CONTENT_FORMAT,
                  "the read has no negotiated content format");

    zassert_equal(peer.answers[1].code, PEER_CODE_CONTENT, "the discover was not answered");
    zassert_equal(peer.answers[1].token[0], 0x20, "the discover has the wrong token");
    zassert_equal(peer.answers[1].content_format, PEER_CONTENT_FORMAT_LINK,
                  "the discover has no link format");

    zassert_equal(peer.answers[2].code, PEER_CODE_METHOD_NOT_ALLOWED,
                  "the write of a read-only resource was not refused");
    zassert_equal(peer.answers[2].token[0], 0x30, "the write has the wrong token");

    zassert_equal(peer.answers[3].code, PEER_CODE_METHOD_NOT_ALLOWED,
                  "the execute of a resource without a handler was not refused");
    zassert_equal(peer.answers[3].token[0], 0x40, "the execute has the wrong token");

    zassert_equal(peer.answers[4].code, PEER_CODE_CHANGED,
                  "the write of the attributes was not answered");
    zassert_equal(peer.answers[4].token[0], 0x50, "the attributes have the wrong token");

    zassert_equal(peer.answers[5].code, PEER_CODE_REQUEST_TOO_LARGE,
                  "the oversized frame was not refused");
    zassert_equal(peer.answers[5].token[0], 0x60, "the refusal has the wrong token");

    zassert_equal(peer.answers[6].code, 0x80,
                  "the composite read was refused");
    zassert_equal(peer.answers[6].token[0], 0x90, "the composite read has the wrong token");

    zassert_equal(peer.answers[7].code, 0x80,
                  "the composite write was refused");
    zassert_equal(peer.answers[7].token[0], 0xA0, "the composite write has the wrong token");
}


ZTEST(sirena_lwm2m_coap_tls_peer, test_keeps_the_registration_location_path)
{
    char location[64];
    size_t length = sizeof(location);
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    rc = sirena_lwm2m_coap_tls_get_location_path(location, &length);
    zassert_equal(rc, 0, "location path unavailable: %d", rc);
    zassert_str_equal(location, "/rd/1", "unexpected location path");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_updates_and_deregisters_over_the_connection)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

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

ZTEST(sirena_lwm2m_coap_tls_peer, test_refuses_the_pre_shared_key_mode)
{
    struct sirena_lwm2m_provisioning provisioning = {
        .server_uri = peer_server_uri,
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_PSK,
        .identity = "sirena-test-identity",
        .identity_length = sizeof("sirena-test-identity") - 1U,
        .secret_key = "0123456789abcdef",
        .secret_key_length = sizeof("0123456789abcdef") - 1U,
        .short_server_id = 1U,
        .lifetime = PEER_LIFETIME,
    };
    int rc;

    rc = sirena_lwm2m_coap_tls_stop();
    zassert_equal(rc, 0, "stop failed: %d", rc);

    rc = sirena_lwm2m_provision(&provisioning);
    zassert_equal(rc, 0, "provisioning failed: %d", rc);

    rc = sirena_lwm2m_coap_tls_start();
    zassert_equal(rc, -ENOTSUP, "the pre-shared-key mode must be refused");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_answers_the_ping_of_the_server)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    rc = sirena_lwm2m_transport_deregister();
    zassert_equal(rc, 0, "deregister failed: %d", rc);

    zassert_true(peer_wait_for(&peer.pong_seen, PEER_TIMEOUT_MS), "no pong in time");
    zassert_equal(peer.pong_token_length, 2, "unexpected pong token length");
    zassert_equal(peer.pong_token[0], 0xA1, "unexpected pong token");
    zassert_equal(peer.pong_token[1], 0xB2, "unexpected pong token");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_observes_and_notifies_over_the_connection)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.observation_registered, PEER_TIMEOUT_MS),
                 "the observation was not registered");

    rc = sirena_lwm2m_set_integer(1, 0, 1, 900);
    zassert_equal(rc, 0, "value update failed: %d", rc);

    rc = sirena_lwm2m_notify_resource(1, 0, 1);
    zassert_equal(rc, 1, "the notification must reach the observation: %d", rc);

    zassert_true(peer_wait_for(&peer.notification_seen, PEER_TIMEOUT_MS),
                 "no notification was received");
    zassert_true(peer.notification_count >= 1, "no notifications were delivered");
}

ZTEST(sirena_lwm2m_coap_tls_peer, test_cancelled_observation_stops_the_notifications)
{
    int rc;

    if (peer_start_rc != 0) {
        ztest_test_skip();
    }

    peer.auto_cancel = true;

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "register failed: %d", rc);

    zassert_true(peer_wait_for(&peer.observation_cancelled, PEER_TIMEOUT_MS),
                 "the observation was not cancelled");

    rc = sirena_lwm2m_set_integer(1, 0, 1, 900);
    zassert_equal(rc, 0, "value update failed: %d", rc);

    rc = sirena_lwm2m_notify_resource(1, 0, 1);
    zassert_equal(rc, 0, "a cancelled observation must not be notified: %d", rc);
}
