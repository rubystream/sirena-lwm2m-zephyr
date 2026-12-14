#include <zephyr/ztest.h>
#include <sirena/lwm2m/object_registry.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/firmware_update.h>
#include <sirena_lwm2m_endpoint.h>
#include <zephyr/net/coap.h>
#include <string.h>

static struct sirena_lwm2m_firmware_update_callbacks firmware_callbacks;

static char received_buffer[256];
static size_t received_length;
static size_t begin_total;
static int complete_calls;
static int fail_calls;

static void begin_cb(size_t total_size, void *user_data)
{
    ARG_UNUSED(user_data);
    begin_total = total_size;
}

static void chunk_cb(const void *data, size_t length, void *user_data)
{
    ARG_UNUSED(user_data);
    if (received_length + length > sizeof(received_buffer)) {
        length = sizeof(received_buffer) - received_length;
    }
    if (length == 0U) {
        return;
    }
    memcpy(received_buffer + received_length, data, length);
    received_length += length;
}

static void complete_cb(void *user_data)
{
    ARG_UNUSED(user_data);
    complete_calls++;
}

static void fail_cb(enum sirena_lwm2m_firmware_update_result result, void *user_data)
{
    ARG_UNUSED(result);
    ARG_UNUSED(user_data);
    fail_calls++;
}

static size_t fake_reader(void *context, void *buffer, size_t size)
{
    const char *src = context;
    size_t remaining = strlen(src);
    size_t n = size < remaining ? size : remaining;

    memcpy(buffer, src, n);
    return n;
}

static void setup(void *fixture)
{
    ARG_UNUSED(fixture);

    zassert_equal(sirena_lwm2m_registry_init(), 0);
    zassert_equal(sirena_lwm2m_objects_init(), 0);
    (void)sirena_lwm2m_firmware_update_reset();
    sirena_lwm2m_endpoint_blocks_reset();

    memset(received_buffer, 0, sizeof(received_buffer));
    received_length = 0U;
    begin_total = 0U;
    complete_calls = 0;
    fail_calls = 0;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.begin = begin_cb;
    firmware_callbacks.chunk = chunk_cb;
    firmware_callbacks.complete = complete_cb;
    firmware_callbacks.fail = fail_cb;
    zassert_equal(sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL), 0);
}

struct send_block_params {
    uint32_t number;
    bool more;
    const void *payload;
    size_t payload_length;
    uint32_t total;
    size_t size;
    size_t limit;
    size_t total_limit;
};

static void send_block(const struct send_block_params *params,
                       struct sirena_lwm2m_endpoint_response *response)
{
    struct sirena_lwm2m_endpoint_request request = {0};

    request.code = COAP_METHOD_PUT;
    request.path[0] = 5U;
    request.path[1] = 0U;
    request.path[2] = 0U;
    request.path_count = 3U;
    request.payload = params->payload;
    request.payload_length = params->payload_length;
    request.block.present = true;
    request.block.number = params->number;
    request.block.more = params->more;
    request.block.size = params->size;
    request.block_size_limit = params->limit;
    request.block_total_limit = params->total_limit;
    request.block_total_length = params->total;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, response), 0);
}

ZTEST(endpoint_block, test_in_order)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    const unsigned char b0[] = "aaaa";
    const unsigned char b1[] = "bbbb";
    const unsigned char b2[] = "cccc";
    const unsigned char b3[] = "dd";

    send_block(&(struct send_block_params){ .number = 0U, .more = true, .payload = b0, .payload_length = 4U, .total = 14U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTINUE);
    zassert_true(response.block.present);

    send_block(&(struct send_block_params){ .number = 1U, .more = true, .payload = b1, .payload_length = 4U, .total = 14U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTINUE);

    send_block(&(struct send_block_params){ .number = 2U, .more = true, .payload = b2, .payload_length = 4U, .total = 14U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTINUE);

    send_block(&(struct send_block_params){ .number = 3U, .more = false, .payload = b3, .payload_length = 2U, .total = 14U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CHANGED);
    zassert_equal(complete_calls, 1);
    zassert_equal(received_length, 14U);
    zassert_mem_equal(received_buffer, "aaaabbbbccccdd", 14U);
    zassert_equal(begin_total, 14U);
}

ZTEST(endpoint_block, test_bad_sequence)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    const unsigned char b0[] = "aaaa";
    const unsigned char b2[] = "cccc";

    send_block(&(struct send_block_params){ .number = 2U, .more = true, .payload = b2, .payload_length = 4U, .total = 8U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);
    zassert_false(response.block.present);

    send_block(&(struct send_block_params){ .number = 0U, .more = false, .payload = b0, .payload_length = 4U, .total = 4U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CHANGED);

    send_block(&(struct send_block_params){ .number = 1U, .more = true, .payload = b2, .payload_length = 4U, .total = 8U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);

    send_block(&(struct send_block_params){ .number = 0U, .more = false, .payload = b0, .payload_length = 4U, .total = 4U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CHANGED);
}

ZTEST(endpoint_block, test_refusal_mid_sequence)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    const unsigned char b0[] = "aaaa";
    const unsigned char b2[] = "cccc";
    size_t bytes_before;

    send_block(&(struct send_block_params){ .number = 0U, .more = true, .payload = b0, .payload_length = 4U, .total = 10U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTINUE);

    send_block(&(struct send_block_params){ .number = 2U, .more = true, .payload = b2, .payload_length = 4U, .total = 10U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);
    zassert_false(response.block.present);
    zassert_equal(fail_calls, 1);

    bytes_before = received_length;

    send_block(&(struct send_block_params){ .number = 0U, .more = false, .payload = b0, .payload_length = 4U, .total = 4U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CHANGED);
    zassert_equal(received_length, 8U);
    zassert_mem_equal(received_buffer, "aaaaaaaa", 8U);
}

ZTEST(endpoint_block, test_first_not_zero)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    const unsigned char b0[] = "aaaa";

    send_block(&(struct send_block_params){ .number = 1U, .more = false, .payload = b0, .payload_length = 4U, .total = 4U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);

    send_block(&(struct send_block_params){ .number = 0U, .more = false, .payload = b0, .payload_length = 4U, .total = 4U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CHANGED);
}

ZTEST(endpoint_block, test_oversized_block)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    const unsigned char b0[] = "aaaa";

    send_block(&(struct send_block_params){ .number = 0U, .more = false, .payload = b0, .payload_length = 4U, .total = 4U, .size = 128U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE);

    send_block(&(struct send_block_params){ .number = 0U, .more = false, .payload = b0, .payload_length = 4U, .total = 4U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CHANGED);
}

ZTEST(endpoint_block, test_ceiling)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    const unsigned char b0[] = "aaaa";
    const unsigned char b1[] = "bbbb";

    send_block(&(struct send_block_params){ .number = 0U, .more = true, .payload = b0, .payload_length = 4U, .total = 8U, .size = 32U, .limit = 64U, .total_limit = 6U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTINUE);

    send_block(&(struct send_block_params){ .number = 1U, .more = false, .payload = b1, .payload_length = 4U, .total = 8U, .size = 32U, .limit = 64U, .total_limit = 6U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE);

    send_block(&(struct send_block_params){ .number = 0U, .more = false, .payload = b0, .payload_length = 4U, .total = 4U, .size = 32U, .limit = 64U, .total_limit = 256U }, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CHANGED);
}


ZTEST(endpoint_block, test_block_non_put_refused)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    struct sirena_lwm2m_endpoint_request request = {0};
    const unsigned char payload[] = "aaaa";

    request.code = COAP_METHOD_GET;
    request.path[0] = 5U;
    request.path[1] = 0U;
    request.path[2] = 0U;
    request.path_count = 3U;
    request.payload = payload;
    request.payload_length = 4U;
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = false;
    request.block.size = 32U;
    request.block_size_limit = 64U;
    request.block_total_limit = 256U;
    request.block_total_length = 4U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_NOT_ALLOWED);
    zassert_false(response.block.present);
    zassert_equal(begin_total, 0U);
    zassert_equal(received_length, 0U);
    zassert_equal(fail_calls, 0);
}

ZTEST(endpoint_block, test_block_to_another_resource_refused)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    struct sirena_lwm2m_endpoint_request request = {0};
    const unsigned char payload[] = "aaaa";

    request.code = COAP_METHOD_PUT;
    request.path[0] = 5U;
    request.path[1] = 0U;
    request.path[2] = 1U;
    request.path_count = 3U;
    request.payload = payload;
    request.payload_length = 4U;
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = false;
    request.block.size = 32U;
    request.block_size_limit = 64U;
    request.block_total_limit = 256U;
    request.block_total_length = 4U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_NOT_ALLOWED);
    zassert_equal(begin_total, 0U);
    zassert_equal(received_length, 0U);
    zassert_equal(fail_calls, 0);
}

ZTEST(endpoint_block, test_abandoned_block_frees_chunked_write)
{
    struct sirena_lwm2m_endpoint_response response = {0};
    const unsigned char b0[] = "aaaa";
    const unsigned char b2[] = "cccc";
    const char *data = "hello";

    send_block(&(struct send_block_params){ .number = 0U, .more = true, .payload = b0, .payload_length = 4U, .total = 10U, .size = 32U, .limit = 64U, .total_limit = 256U}, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTINUE);

    send_block(&(struct send_block_params){ .number = 2U, .more = true, .payload = b2, .payload_length = 4U, .total = 10U, .size = 32U, .limit = 64U, .total_limit = 256U}, &response);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);

    memset(received_buffer, 0, sizeof(received_buffer));
    received_length = 0U;

    {
        struct sirena_lwm2m_endpoint_request request = {0};

        request.code = COAP_METHOD_PUT;
        request.path[0] = 5U;
        request.path[1] = 0U;
        request.path[2] = 0U;
        request.path_count = 3U;
        request.payload_total_length = strlen(data);
        request.payload_reader = fake_reader;
        request.payload_reader_context = (void *)data;

        zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    }
    zassert_equal(response.code, COAP_RESPONSE_CODE_CHANGED);
    zassert_equal(begin_total, strlen(data));
    zassert_equal(received_length, strlen(data));
    zassert_mem_equal(received_buffer, data, strlen(data));
}

ZTEST_SUITE(endpoint_block, NULL, NULL, setup, NULL, NULL);
