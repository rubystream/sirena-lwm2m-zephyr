#include <zephyr/ztest.h>
#include <sirena/lwm2m/object_registry.h>
#include <sirena_lwm2m_endpoint.h>
#include <zephyr/net/coap.h>
#include <string.h>
#include <errno.h>

#define ANSWER_LEN 120U

static uint8_t baseline[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];
static size_t baseline_len;

static uint8_t answer[ANSWER_LEN];

static int read_answer(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                       void *user_data, void *buffer, size_t *length)
{
    ARG_UNUSED(object_id);
    ARG_UNUSED(instance_id);
    ARG_UNUSED(resource_id);
    ARG_UNUSED(user_data);

    if (length == NULL || *length < ANSWER_LEN) {
        return -ENOMEM;
    }
    memcpy(buffer, answer, ANSWER_LEN);
    *length = ANSWER_LEN;
    return 0;
}

static void setup(void *fixture)
{
    size_t i;

    ARG_UNUSED(fixture);

    for (i = 0U; i < ANSWER_LEN; ++i) {
        answer[i] = (uint8_t)((i * 37U + 11U) & 0xFFU);
    }

    zassert_equal(sirena_lwm2m_registry_init(), 0);
    zassert_equal(sirena_lwm2m_register_object(0U, false), 0);
    zassert_equal(sirena_lwm2m_create_instance(0U, 0U, NULL), 0);
    zassert_equal(sirena_lwm2m_add_resource(0U, 0U, 5U, SIRENA_LWM2M_VALUE_OPAQUE,
                                           SIRENA_LWM2M_OP_READ, false, read_answer,
                                           NULL, NULL, NULL), 0);
    sirena_lwm2m_endpoint_blocks_reset();

    {
        struct sirena_lwm2m_endpoint_request req = {0};
        struct sirena_lwm2m_endpoint_response res = {0};

        req.code = COAP_METHOD_GET;
        req.path[0] = 0U;
        req.path[1] = 0U;
        req.path[2] = 5U;
        req.path_count = 3U;
        zassert_equal(sirena_lwm2m_endpoint_execute(&req, &res), 0);
        zassert_equal(res.code, COAP_RESPONSE_CODE_CONTENT);
        baseline_len = res.payload_length;
        zassert_true(baseline_len <= sizeof(baseline));
        memcpy(baseline, res.payload, baseline_len);
    }
}

static void request_base(struct sirena_lwm2m_endpoint_request *request)
{
    memset(request, 0, sizeof(*request));
    request->code = COAP_METHOD_GET;
    request->path[0] = 0U;
    request->path[1] = 0U;
    request->path[2] = 5U;
    request->path_count = 3U;
}

ZTEST(endpoint_block2, test_single_frame)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTENT);
    zassert_false(response.block.present);
    zassert_equal(response.payload_length, baseline_len);
    zassert_mem_equal(response.payload, baseline, baseline_len);
}

ZTEST(endpoint_block2, test_first_block)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = true;
    request.block.size = 32U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTENT);
    zassert_true(response.block.present);
    zassert_equal(response.block.number, 0U);
    zassert_equal(response.block.size, 32U);
    zassert_true(response.block.more);
    zassert_equal(response.payload_length, 32U);
    zassert_mem_equal(response.payload, baseline, 32U);
}

ZTEST(endpoint_block2, test_continuation)
{
    struct sirena_lwm2m_endpoint_response responses[4];
    size_t total = 0U;
    size_t i;
    uint8_t received[CONFIG_SIRENA_LWM2M_PROTOCOL_PAYLOAD_MAX];

    for (i = 0U; i < 4U; ++i) {
        struct sirena_lwm2m_endpoint_request request = {0};

        request_base(&request);
        request.block.present = true;
        request.block.number = i;
        request.block.more = (i < 3U);
        request.block.size = 32U;
        request.block_size_limit = 64U;

        zassert_equal(sirena_lwm2m_endpoint_execute(&request, &responses[i]), 0);
        zassert_equal(responses[i].code, COAP_RESPONSE_CODE_CONTENT);
        zassert_true(responses[i].block.present);
        zassert_equal(responses[i].block.number, i);
        zassert_equal(responses[i].block.size, 32U);

        memcpy(received + total, responses[i].payload, responses[i].payload_length);
        total += responses[i].payload_length;
    }

    zassert_equal(total, baseline_len);
    zassert_mem_equal(received, baseline, baseline_len);
    zassert_false(responses[3].block.more);
    zassert_equal(responses[3].payload_length, baseline_len - 96U);
}

ZTEST(endpoint_block2, test_last_block)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 3U;
    request.block.more = true;
    request.block.size = 32U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTENT);
    zassert_true(response.block.present);
    zassert_equal(response.block.number, 3U);
    zassert_false(response.block.more);
    zassert_equal(response.payload_length, baseline_len - 96U);
    zassert_mem_equal(response.payload, baseline + 96U, baseline_len - 96U);
}

ZTEST(endpoint_block2, test_smaller_than_limit)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = true;
    request.block.size = 16U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTENT);
    zassert_true(response.block.present);
    zassert_equal(response.block.size, 16U);
    zassert_equal(response.payload_length, 16U);
    zassert_mem_equal(response.payload, baseline, 16U);
}

ZTEST(endpoint_block2, test_larger_than_limit)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = true;
    request.block.size = 128U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE);
}

ZTEST(endpoint_block2, test_beyond_end)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 4U;
    request.block.more = true;
    request.block.size = 32U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);
}

ZTEST(endpoint_block2, test_invalid_size)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = true;
    request.block.size = 24U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);
}



ZTEST(endpoint_block2, test_no_size)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = true;
    request.block.size = 0U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_CONTENT);
    zassert_true(response.block.present);
    zassert_equal(response.block.size, 64U);
    zassert_equal(response.payload_length, 64U);
}

ZTEST(endpoint_block2, test_size_too_small)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = true;
    request.block.size = 8U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);
}

ZTEST(endpoint_block2, test_size_too_large)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = true;
    request.block.size = 2048U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_BAD_REQUEST);
}

ZTEST(endpoint_block2, test_post_with_block)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};

    request_base(&request);
    request.code = COAP_METHOD_POST;
    request.block.present = true;
    request.block.number = 0U;
    request.block.more = true;
    request.block.size = 32U;
    request.block_size_limit = 64U;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_NOT_ALLOWED);
}

ZTEST_SUITE(endpoint_block2, NULL, NULL, setup, NULL, NULL);
