#include <zephyr/ztest.h>
#include <sirena/lwm2m/block_option.h>

ZTEST(sirena_lwm2m_block_option, test_encode_decode)
{
    struct sirena_lwm2m_block_option opt = { .number = 3, .size_exponent = 2, .more = true };
    uint32_t value = 0;
    struct sirena_lwm2m_block_option dec;

    zassert_equal(sirena_lwm2m_block_option_encode(&opt, &value), 0, "encode");
    zassert_equal(value, (3U << 4U) | 0x8U | 2U, "encoding");
    zassert_equal(sirena_lwm2m_block_option_decode(value, &dec), 0, "decode");
    zassert_equal(dec.number, 3U, "number");
    zassert_equal(dec.size_exponent, 2U, "szx");
    zassert_true(dec.more, "more");
}

ZTEST(sirena_lwm2m_block_option, test_effective_size)
{
    zassert_equal(sirena_lwm2m_block_effective_size(100U, 128U), 64U, "effective");
    zassert_equal(sirena_lwm2m_block_option_size(2U), 64U, "size");
    zassert_equal(sirena_lwm2m_block_option_accept_size(64U, 64U), 0, "accept");
    zassert_true(sirena_lwm2m_block_option_accept_size(128U, 64U) != 0, "refuse");
}

ZTEST_SUITE(sirena_lwm2m_block_option, NULL, NULL, NULL, NULL, NULL);
