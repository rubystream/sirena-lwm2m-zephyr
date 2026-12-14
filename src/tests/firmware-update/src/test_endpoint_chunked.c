#include <zephyr/ztest.h>
#include <sirena/lwm2m/object_registry.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/firmware_update.h>
#include <sirena_lwm2m_endpoint.h>
#include <string.h>
#include <zephyr/net/coap.h>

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
    (void)sirena_lwm2m_firmware_update_reset();
}

ZTEST(endpoint_chunked, test_success_delivers_bytes)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};
    const char *data = "hello";
    uint16_t path[3] = {5U, 0U, 0U};

    request.code = 3U;
    request.path[0] = path[0];
    request.path[1] = path[1];
    request.path[2] = path[2];
    request.path_count = 3U;
    request.payload_total_length = strlen(data);
    request.payload_reader = fake_reader;
    request.payload_reader_context = (void *)data;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, 0x44);
}

ZTEST(endpoint_chunked, test_non_firmware_refused)
{
    struct sirena_lwm2m_endpoint_request request = {0};
    struct sirena_lwm2m_endpoint_response response = {0};
    const char *data = "hello";

    request.code = 3U;
    request.path[0] = 1U;
    request.path[1] = 0U;
    request.path[2] = 0U;
    request.path_count = 3U;
    request.payload_total_length = strlen(data);
    request.payload_reader = fake_reader;
    request.payload_reader_context = (void *)data;

    zassert_equal(sirena_lwm2m_endpoint_execute(&request, &response), 0);
    zassert_equal(response.code, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE);
}

ZTEST_SUITE(endpoint_chunked, NULL, NULL, setup, NULL, NULL);
