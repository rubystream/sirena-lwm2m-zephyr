#include <zephyr/ztest.h>
#include <zephyr/sys/util.h>
#include <sirena/lwm2m/codec.h>
#include <string.h>
#include <errno.h>

ZTEST(sirena_lwm2m_codec, test_supported_and_mime)
{
    uint16_t fmt = 0;
    zassert_true(sirena_lwm2m_content_format_supported(SIRENA_LWM2M_CF_TLV),
                 "tlv supported");
    zassert_equal(sirena_lwm2m_content_format_from_mime(
                      "application/vnd.oma.lwm2m+tlv", &fmt), 0,
                  "mime parse failed");
    zassert_equal(fmt, SIRENA_LWM2M_CF_TLV, "mime mismatch");
    zassert_str_equal(sirena_lwm2m_content_format_to_mime(
                          SIRENA_LWM2M_CF_PLAIN_TEXT), "text/plain");
}

ZTEST(sirena_lwm2m_codec, test_plain_roundtrip)
{
    struct sirena_lwm2m_codec_value v;
    char out[64];
    size_t len = sizeof(out);
    char in[] = "hello";
    int rc;

    memset(&v, 0, sizeof(v));
    v.id = 0;
    v.type = SIRENA_LWM2M_VALUE_STRING;
    v.data.string.value = in;
    v.data.string.length = strlen(in);
    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_PLAIN_TEXT, &v, 1, out,
                                   &len);
    zassert_equal(rc, 0, "encode failed");
    zassert_equal(len, 5U, "len wrong");
    zassert_mem_equal(out, "hello", 5, "content wrong");

    struct sirena_lwm2m_codec_value dec[1];
    size_t count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_PLAIN_TEXT,
                                   SIRENA_LWM2M_VALUE_STRING, out, len, dec,
                                   &count);
    zassert_equal(rc, 0, "decode failed");
    zassert_equal(count, 1U, "count wrong");
    zassert_equal(dec[0].data.string.length, 5U, "dec len wrong");
}

ZTEST(sirena_lwm2m_codec, test_opaque_roundtrip)
{
    uint8_t data[] = {1,2,3};
    uint8_t out[64];
    size_t len = sizeof(out);
    struct sirena_lwm2m_codec_value v;
    int rc;
    memset(&v,0,sizeof(v));
    v.id=1;
    v.type=SIRENA_LWM2M_VALUE_OPAQUE;
    v.data.opaque.value=data;
    v.data.opaque.length=3;
    rc=sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_OPAQUE,&v,1,out,&len);
    zassert_equal(rc,0,"enc");
    zassert_equal(len,3U,"len");

    struct sirena_lwm2m_codec_value dec[1];
    size_t count=1;
    rc=sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_OPAQUE,
                               SIRENA_LWM2M_VALUE_OPAQUE,out,len,dec,&count);
    zassert_equal(rc,0,"dec");
    zassert_equal(dec[0].data.opaque.length,3U,"deco len");
}

ZTEST(sirena_lwm2m_codec, test_tlv_roundtrip)
{
    struct sirena_lwm2m_codec_value v;
    uint8_t out[64];
    size_t len=sizeof(out);
    int rc;
    memset(&v,0,sizeof(v));
    v.id=5;
    v.type=SIRENA_LWM2M_VALUE_INTEGER;
    v.data.integer=42;
    rc=sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_TLV,&v,1,out,&len);
    zassert_equal(rc,0,"enc");
    zassert_true(len>0,"empty");

    struct sirena_lwm2m_codec_value dec[1];
    size_t count=1;
    rc=sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                               SIRENA_LWM2M_VALUE_INTEGER,out,len,dec,&count);
    zassert_equal(rc,0,"dec");
    zassert_equal(count,1U,"count");
    zassert_equal(dec[0].id,5U,"id");
    zassert_equal(dec[0].data.integer,42,"val");
}

ZTEST(sirena_lwm2m_codec, test_cbor_roundtrip_dispatch)
{
    struct sirena_lwm2m_codec_value v;
    uint8_t out[64];
    size_t len=sizeof(out);
    int rc;
    memset(&v,0,sizeof(v));
    v.id=2;
    v.type=SIRENA_LWM2M_VALUE_OPAQUE;
    const uint8_t d[]={0xAB,0xCD};
    v.data.opaque.value=d;
    v.data.opaque.length=2;

    rc=sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_CBOR,&v,1,out,&len);
    zassert_equal(rc,0,"enc");

    struct sirena_lwm2m_codec_value dec[1];
    size_t count=1;
    rc=sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_CBOR,
                               SIRENA_LWM2M_VALUE_OPAQUE,out,len,dec,&count);
    zassert_equal(rc, 0, "dec");
}

ZTEST(sirena_lwm2m_codec, test_json_contains_value)
{
    struct sirena_lwm2m_codec_value v;
    char out[64];
    size_t len=sizeof(out);
    int rc;
    memset(&v,0,sizeof(v));
    v.id=5;
    v.type=SIRENA_LWM2M_VALUE_INTEGER;
    v.data.integer=42;
    rc=sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_SENML_JSON,&v,1,out,&len);
    zassert_equal(rc,0,"enc");
    zassert_true(strstr(out,"42")!=NULL,"missing value");
}

ZTEST(sirena_lwm2m_codec, test_senml_json_decodes_the_typed_value_keys)
{
    struct sirena_lwm2m_senml_record records[3];
    const char payload[] =
        "[{\"n\":\"/0/0/0\",\"vs\":\"coap://192.168.0.1:5683\"},"
        "{\"n\":\"/0/0/1\",\"vb\":false},"
        "{\"n\":\"/0/0/2\",\"v\":3}]";
    size_t count = ARRAY_SIZE(records);
    int rc;

    rc = sirena_lwm2m_codec_decode_senml_records(SIRENA_LWM2M_CF_SENML_JSON, payload,
                                                  sizeof(payload) - 1U, records, &count);
    zassert_equal(rc, 0, "the typed senml json payload was refused");
    zassert_equal(count, 3U, "unexpected record count");

    zassert_true(records[0].has_value, "the string record carries no value");
    zassert_true(records[0].value_is_string, "the string record is not a string");
    zassert_equal(records[0].value_length, 23U, "unexpected string length");
    zassert_mem_equal(records[0].value, "coap://192.168.0.1:5683", 23, "unexpected string");

    zassert_true(records[1].has_value, "the boolean record carries no value");
    zassert_false(records[1].value_is_string, "the boolean record is a string");
    zassert_equal(records[1].value_length, 5U, "unexpected boolean length");
    zassert_mem_equal(records[1].value, "false", 5, "unexpected boolean");

    zassert_true(records[2].has_value, "the integer record carries no value");
    zassert_false(records[2].value_is_string, "the integer record is a string");
    zassert_equal(records[2].value_length, 1U, "unexpected integer length");
    zassert_mem_equal(records[2].value, "3", 1, "unexpected integer");
}

ZTEST(sirena_lwm2m_codec, test_senml_json_decodes_the_base64_opaque_value)
{
    struct sirena_lwm2m_senml_record records[1];
    const char payload[] = "[{\"n\":\"/0/0/3\",\"vd\":\"AQIDBAU=\"}]";
    const uint8_t expected[] = {0x01, 0x02, 0x03, 0x04, 0x05};
    size_t count = ARRAY_SIZE(records);
    int rc;

    rc = sirena_lwm2m_codec_decode_senml_records(SIRENA_LWM2M_CF_SENML_JSON, payload,
                                                  sizeof(payload) - 1U, records, &count);
    zassert_equal(rc, 0, "the opaque senml json payload was refused");
    zassert_equal(count, 1U, "unexpected record count");
    zassert_true(records[0].has_value, "the opaque record carries no value");
    zassert_equal(records[0].value_length, sizeof(expected), "unexpected opaque length");
    zassert_mem_equal(records[0].value, expected, sizeof(expected), "unexpected opaque");
}

ZTEST(sirena_lwm2m_codec, test_malformed_and_dispatch)
{
    char out[64];
    size_t len=sizeof(out);
    struct sirena_lwm2m_codec_value v;
    memset(&v,0,sizeof(v));
    v.type=SIRENA_LWM2M_VALUE_STRING;
    v.data.string.value="x";
    v.data.string.length=1;
    int rc=sirena_lwm2m_codec_encode(999,&v,1,out,&len);
    zassert_equal(rc,-ENOTSUP,"bad format accepted");

    uint16_t accepted[]={SIRENA_LWM2M_CF_OPAQUE,SIRENA_LWM2M_CF_TLV};
    int chosen=sirena_lwm2m_content_format_negotiate(accepted,2,
                                                         SIRENA_LWM2M_CF_TLV,
                                                         SIRENA_LWM2M_VALUE_INTEGER);
    zassert_equal(chosen,SIRENA_LWM2M_CF_TLV,"negotiate failed");
}

ZTEST(sirena_lwm2m_codec, test_tlv_truncated_decode)
{
    struct sirena_lwm2m_codec_value v;
    uint8_t out[64];
    size_t len = sizeof(out);
    int rc;
    memset(&v, 0, sizeof(v));
    v.id = 5;
    v.type = SIRENA_LWM2M_VALUE_INTEGER;
    v.data.integer = 42;
    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_TLV, &v, 1, out, &len);
    zassert_equal(rc, 0, "enc");

    struct sirena_lwm2m_codec_value dec[1];
    size_t count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_INTEGER, out, len - 1, dec,
                                   &count);
    zassert_not_equal(rc, 0, "truncated accepted");
}

ZTEST(sirena_lwm2m_codec, test_capacity_overflow)
{
    struct sirena_lwm2m_codec_value v;
    uint8_t out[1];
    size_t len = sizeof(out);
    int rc;
    memset(&v, 0, sizeof(v));
    v.id = 5;
    v.type = SIRENA_LWM2M_VALUE_INTEGER;
    v.data.integer = 42;
    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_TLV, &v, 1, out, &len);
    zassert_equal(rc, -ENOMEM, "overflow not rejected");
}

ZTEST(sirena_lwm2m_codec, test_negotiate_failure)
{
    uint16_t accepted[] = {999};
    int chosen = sirena_lwm2m_content_format_negotiate(accepted, 1, SIRENA_LWM2M_CF_TLV,
                                                        SIRENA_LWM2M_VALUE_INTEGER);
    zassert_equal(chosen, -ENOTSUP, "negotiate accepted unsupported");
    chosen = sirena_lwm2m_content_format_negotiate(NULL, 0, SIRENA_LWM2M_CF_PLAIN_TEXT,
                                                    SIRENA_LWM2M_VALUE_INTEGER);
    zassert_equal(chosen, SIRENA_LWM2M_CF_TLV, "negotiate did not fall back");
    chosen = sirena_lwm2m_content_format_negotiate(NULL, 0, SIRENA_LWM2M_CF_PLAIN_TEXT,
                                                    SIRENA_LWM2M_VALUE_NONE);
    zassert_equal(chosen, -ENOTSUP, "negotiate none");
}

ZTEST(sirena_lwm2m_codec, test_negotiate_refuses_a_format_the_codec_cannot_encode)
{
    uint16_t accepted[] = {SIRENA_LWM2M_CF_PLAIN_TEXT};
    int chosen = sirena_lwm2m_content_format_negotiate(accepted, 1, SIRENA_LWM2M_CF_TLV,
                                                        SIRENA_LWM2M_VALUE_INTEGER);
    zassert_equal(chosen, -ENOTSUP, "the plain text format cannot encode an integer");
    chosen = sirena_lwm2m_content_format_negotiate(accepted, 1, SIRENA_LWM2M_CF_TLV,
                                                    SIRENA_LWM2M_VALUE_STRING);
    zassert_equal(chosen, SIRENA_LWM2M_CF_PLAIN_TEXT, "the plain text format encodes a string");
    zassert_true(sirena_lwm2m_codec_can_encode(SIRENA_LWM2M_CF_TLV,
                                                 SIRENA_LWM2M_VALUE_INTEGER),
                 "the tlv format encodes an integer");
    zassert_false(sirena_lwm2m_codec_can_encode(SIRENA_LWM2M_CF_OPAQUE,
                                                  SIRENA_LWM2M_VALUE_STRING),
                  "the opaque format does not encode a string");
}

ZTEST(sirena_lwm2m_codec, test_tlv_16bit_id)
{
    struct sirena_lwm2m_codec_value v;
    uint8_t out[64];
    size_t len = sizeof(out);
    int rc;
    memset(&v, 0, sizeof(v));
    v.id = 300;
    v.type = SIRENA_LWM2M_VALUE_INTEGER;
    v.data.integer = 7;
    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_TLV, &v, 1, out, &len);
    zassert_equal(rc, 0, "enc");

    struct sirena_lwm2m_codec_value dec[1];
    size_t count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_INTEGER, out, len, dec,
                                   &count);
    zassert_equal(rc, 0, "dec");
    zassert_equal(count, 1U, "count");
    zassert_equal(dec[0].id, 300U, "id");
    zassert_equal(dec[0].data.integer, 7, "val");
}

ZTEST(sirena_lwm2m_codec, test_encode_zero_count_rejected)
{
    struct sirena_lwm2m_codec_value v;
    char out[8];
    size_t len = sizeof(out);
    memset(&v, 0, sizeof(v));
    int rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_TLV, &v, 0, out, &len);
    zassert_equal(rc, -EINVAL, "zero count accepted");
}

ZTEST(sirena_lwm2m_codec, test_string_float_encode)
{
    struct sirena_lwm2m_codec_value v[2];
    char out[64];
    size_t len = sizeof(out);
    int rc;
    memset(v, 0, sizeof(v));
    v[0].id = 1;
    v[0].type = SIRENA_LWM2M_VALUE_STRING;
    v[0].data.string.value = "abc";
    v[0].data.string.length = 3;
    v[1].id = 2;
    v[1].type = SIRENA_LWM2M_VALUE_FLOAT;
    v[1].data.floating_point = 1.5;
    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_JSON, v, 2, out, &len);
    zassert_equal(rc, 0, "enc");
    zassert_true(strstr(out, "abc") != NULL, "string missing");
    zassert_true(strstr(out, "1.5") != NULL, "float missing");
}

ZTEST(sirena_lwm2m_codec, test_tlv_integer_uses_eight_bytes)
{
    struct sirena_lwm2m_codec_value v;
    uint8_t out[64];
    size_t len = sizeof(out);
    int rc;
    memset(&v, 0, sizeof(v));
    v.id = 5;
    v.type = SIRENA_LWM2M_VALUE_INTEGER;
    v.data.integer = 42;
    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_TLV, &v, 1, out, &len);
    zassert_equal(rc, 0, "enc");
    zassert_equal(len, 11U, "an integer takes a type byte, an id, a length and eight bytes");

    struct sirena_lwm2m_codec_value dec[1];
    size_t count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_INTEGER, out, len, dec,
                                   &count);
    zassert_equal(rc, 0, "dec");
    zassert_equal(count, 1U, "count");
    zassert_equal(dec[0].type, SIRENA_LWM2M_VALUE_INTEGER, "type");
    zassert_equal(dec[0].data.integer, 42, "val");
}

ZTEST(sirena_lwm2m_codec, test_tlv_integer_accepts_the_minimal_widths)
{
    static const uint8_t one_byte[] = {0xC1, 0x05, 0x2A};
    static const uint8_t two_bytes[] = {0xC2, 0x05, 0x01, 0x02};
    static const uint8_t four_bytes[] = {0xC4, 0x05, 0x00, 0x00, 0x01, 0x00};
    static const uint8_t eight_bytes[] = {0xC8, 0x05, 0x08, 0x00, 0x00, 0x00,
                                          0x00, 0x00, 0x00, 0x01, 0x00};
    struct sirena_lwm2m_codec_value dec[1];
    size_t count = 1;
    int rc;

    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_INTEGER, one_byte,
                                   sizeof(one_byte), dec, &count);
    zassert_equal(rc, 0, "the one byte integer is refused");
    zassert_equal(dec[0].type, SIRENA_LWM2M_VALUE_INTEGER, "type");
    zassert_equal(dec[0].data.integer, 42, "val");

    count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_INTEGER, two_bytes,
                                   sizeof(two_bytes), dec, &count);
    zassert_equal(rc, 0, "the two byte integer is refused");
    zassert_equal(dec[0].data.integer, 258, "val");

    count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_INTEGER, four_bytes,
                                   sizeof(four_bytes), dec, &count);
    zassert_equal(rc, 0, "the four byte integer is refused");
    zassert_equal(dec[0].data.integer, 256, "val");

    count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_INTEGER, eight_bytes,
                                   sizeof(eight_bytes), dec, &count);
    zassert_equal(rc, 0, "the eight byte integer is refused");
    zassert_equal(dec[0].data.integer, 256, "val");
}

ZTEST(sirena_lwm2m_codec, test_tlv_type_comes_from_the_object_model)
{
    struct sirena_lwm2m_codec_value v;
    uint8_t out[64];
    size_t len = sizeof(out);
    int rc;
    memset(&v, 0, sizeof(v));
    v.id = 5;
    v.type = SIRENA_LWM2M_VALUE_FLOAT;
    v.data.floating_point = 1.5;
    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_TLV, &v, 1, out, &len);
    zassert_equal(rc, 0, "enc");
    zassert_equal(len, 11U, "a float takes eight bytes");

    struct sirena_lwm2m_codec_value dec[1];
    size_t count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_FLOAT, out, len, dec,
                                   &count);
    zassert_equal(rc, 0, "dec");
    zassert_equal(dec[0].type, SIRENA_LWM2M_VALUE_FLOAT, "type");
    zassert_equal(dec[0].data.floating_point, 1.5, "val");

    count = 1;
    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV,
                                   SIRENA_LWM2M_VALUE_INTEGER, out, len, dec,
                                   &count);
    zassert_equal(rc, 0, "dec");
    zassert_equal(dec[0].type, SIRENA_LWM2M_VALUE_INTEGER,
                  "the expected type decides, not the length");
}

ZTEST(sirena_lwm2m_codec, test_negotiate_multi_uses_the_preferred_composite_format)
{
    struct sirena_lwm2m_codec_value values[2] = {
        { .type = SIRENA_LWM2M_VALUE_INTEGER },
        { .type = SIRENA_LWM2M_VALUE_INTEGER },
    };
    uint16_t selected = 0U;

    zassert_equal(sirena_lwm2m_content_format_negotiate_multi(NULL, 0U,
                                                              SIRENA_LWM2M_CF_SENML_CBOR,
                                                              values, 2U, &selected),
                   0, "the preferred composite format must be used");
    zassert_equal(selected, SIRENA_LWM2M_CF_SENML_CBOR, "unexpected format");
}

ZTEST(sirena_lwm2m_codec, test_negotiate_multi_falls_back_to_the_first_encodable_format)
{
    struct sirena_lwm2m_codec_value values[2] = {
        { .type = SIRENA_LWM2M_VALUE_INTEGER },
        { .type = SIRENA_LWM2M_VALUE_INTEGER },
    };
    uint16_t selected = 0U;

    zassert_equal(sirena_lwm2m_content_format_negotiate_multi(NULL, 0U, SIRENA_LWM2M_CF_TLV,
                                                              values, 2U, &selected),
                   0, "the negotiation must fall back to a composite format");
    zassert_equal(selected, SIRENA_LWM2M_CF_SENML_JSON, "unexpected format");
}

ZTEST(sirena_lwm2m_codec, test_negotiate_multi_skips_a_format_it_does_not_support)
{
    struct sirena_lwm2m_codec_value values[2] = {
        { .type = SIRENA_LWM2M_VALUE_INTEGER },
        { .type = SIRENA_LWM2M_VALUE_INTEGER },
    };
    const uint16_t accepted[] = { SIRENA_LWM2M_CF_TLV, SIRENA_LWM2M_CF_SENML_CBOR };
    uint16_t selected = 0U;

    zassert_equal(sirena_lwm2m_content_format_negotiate_multi(accepted, ARRAY_SIZE(accepted),
                                                              SIRENA_LWM2M_CF_TLV, values, 2U,
                                                              &selected),
                   0, "the negotiation must pick the first supported composite format");
    zassert_equal(selected, SIRENA_LWM2M_CF_SENML_CBOR, "unexpected format");
}

ZTEST(sirena_lwm2m_codec, test_negotiate_multi_refuses_a_list_without_a_composite_format)
{
    struct sirena_lwm2m_codec_value values[2] = {
        { .type = SIRENA_LWM2M_VALUE_INTEGER },
        { .type = SIRENA_LWM2M_VALUE_INTEGER },
    };
    const uint16_t accepted[] = { SIRENA_LWM2M_CF_TLV, SIRENA_LWM2M_CF_JSON };
    uint16_t selected = 0U;

    zassert_equal(sirena_lwm2m_content_format_negotiate_multi(accepted, ARRAY_SIZE(accepted),
                                                              SIRENA_LWM2M_CF_TLV, values, 2U,
                                                              &selected),
                   -ENOTSUP, "a list without a composite format must be refused");
    zassert_equal(selected, 0U, "a refused negotiation must not select a format");
}

ZTEST(sirena_lwm2m_codec, test_senml_cbor_decodes_the_numeric_labels)
{
    struct sirena_lwm2m_senml_record records[1];
    const uint8_t payload[] = {
        0x81, 0xA2, 0x00, 0x66, '/', '0', '/', '0', '/', '0', 0x02, 0x03
    };
    size_t count = ARRAY_SIZE(records);
    int rc;

    rc = sirena_lwm2m_codec_decode_senml_records(SIRENA_LWM2M_CF_SENML_CBOR, payload,
                                                  sizeof(payload), records, &count);
    zassert_equal(rc, 0, "the numeric senml cbor payload was refused");
    zassert_equal(count, 1U, "unexpected record count");
    zassert_true(records[0].has_value, "the record carries no value");
    zassert_false(records[0].value_is_string, "the integer record is a string");
    zassert_equal(records[0].value_length, 1U, "unexpected value length");
    zassert_mem_equal(records[0].value, "3", 1, "unexpected value");
}

ZTEST(sirena_lwm2m_codec, test_senml_cbor_decodes_the_typed_value_keys)
{
    struct sirena_lwm2m_senml_record records[3];
    const uint8_t payload[] = {
        0x81, 0xA2, 0x00, 0x66, '/', '0', '/', '0', '/', '1', 0x03, 0x64, 't', 'r', 'u', 'e',
        0x81, 0xA2, 0x00, 0x66, '/', '0', '/', '0', '/', '2', 0x04, 0xF4,
        0x81, 0xA2, 0x00, 0x66, '/', '0', '/', '0', '/', '3', 0x08, 0x43, 0x01, 0x02, 0x03
    };
    /* The decoder expects a single array envelope, so build one instead. */
    const uint8_t wrapped[] = {
        0x83,
        0xA2, 0x00, 0x66, '/', '0', '/', '0', '/', '1', 0x03, 0x64, 't', 'r', 'u', 'e',
        0xA2, 0x00, 0x66, '/', '0', '/', '0', '/', '2', 0x04, 0xF4,
        0xA2, 0x00, 0x66, '/', '0', '/', '0', '/', '3', 0x08, 0x43, 0x01, 0x02, 0x03
    };
    size_t count = ARRAY_SIZE(records);
    const uint8_t expected[] = { 0x01, 0x02, 0x03 };
    int rc;

    (void)payload;

    rc = sirena_lwm2m_codec_decode_senml_records(SIRENA_LWM2M_CF_SENML_CBOR, wrapped,
                                                  sizeof(wrapped), records, &count);
    zassert_equal(rc, 0, "the typed senml cbor payload was refused");
    zassert_equal(count, 3U, "unexpected record count");

    zassert_true(records[0].has_value, "the string record carries no value");
    zassert_true(records[0].value_is_string, "the string record is not a string");
    zassert_equal(records[0].value_length, 4U, "unexpected string length");
    zassert_mem_equal(records[0].value, "true", 4, "unexpected string");

    zassert_true(records[1].has_value, "the boolean record carries no value");
    zassert_false(records[1].value_is_string, "the boolean record is a string");
    zassert_equal(records[1].value_length, 5U, "unexpected boolean length");
    zassert_mem_equal(records[1].value, "false", 5, "unexpected boolean");

    zassert_true(records[2].has_value, "the opaque record carries no value");
    zassert_equal(records[2].value_length, sizeof(expected), "unexpected opaque length");
    zassert_mem_equal(records[2].value, expected, sizeof(expected), "unexpected opaque");
}

ZTEST(sirena_lwm2m_codec, test_senml_cbor_decodes_a_numeric_pack_base)
{
    struct sirena_lwm2m_senml_record records[1];
    const uint8_t payload[] = {
        0xA2, 0x21, 0x65, '/', '0', '/', '0', '/', 0x61, 'e',
        0x81, 0xA2, 0x00, 0x61, '0', 0x02, 0x03
    };
    size_t count = ARRAY_SIZE(records);
    int rc;

    rc = sirena_lwm2m_codec_decode_senml_records(SIRENA_LWM2M_CF_SENML_CBOR, payload,
                                                  sizeof(payload), records, &count);
    zassert_equal(rc, 0, "the numeric pack payload was refused");
    zassert_equal(count, 1U, "unexpected record count");
    zassert_mem_equal(records[0].path, "/0/0/0", 6, "unexpected record path");
}

ZTEST_SUITE(sirena_lwm2m_codec, NULL, NULL, NULL, NULL, NULL);
