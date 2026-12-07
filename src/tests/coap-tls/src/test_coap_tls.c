#include <zephyr/ztest.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include "../../../lib/sirena_lwm2m_rfc8323.h"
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

ZTEST_SUITE(coap_tls_codec, NULL, NULL, NULL, NULL, NULL);
