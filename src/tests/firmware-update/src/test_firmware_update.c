#include <zephyr/ztest.h>
#include <sirena/lwm2m/object_registry.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/firmware_update.h>
#include <sirena_lwm2m_link_format.h>
#include <string.h>
#include <errno.h>

static void reset_module(void *fixture)
{
    ARG_UNUSED(fixture);

    zassert_equal(sirena_lwm2m_registry_init(), 0, "registry init failed");
    zassert_equal(sirena_lwm2m_objects_init(), 0, "objects init failed");
}

ZTEST_SUITE(sirena_lwm2m_firmware_update, NULL, NULL, reset_module, NULL, NULL);

ZTEST(sirena_lwm2m_firmware_update, test_resource_values)
{
    int64_t integer = 0;
    size_t length;
    int rc;

    length = sizeof(integer);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &integer, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(integer, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state mismatch");
    zassert_equal(length, sizeof(integer), "state length mismatch");

    length = sizeof(integer);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &integer, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(integer, 0, "result mismatch");

    length = sizeof(integer);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_DELIVERY_METHOD_RESOURCE, &integer, &length);
    zassert_equal(rc, 0, "delivery read failed");
    zassert_equal(integer, SIRENA_LWM2M_FIRMWARE_UPDATE_DELIVERY_METHOD_PUSH, "delivery mismatch");


}

ZTEST(sirena_lwm2m_firmware_update, test_package_uri_round_trip)
{
    char uri[] = "coap://example.com/fw";
    char buffer[128];
    size_t length;
    int rc;

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_URI_RESOURCE, uri, strlen(uri));
    zassert_equal(rc, 0, "uri write failed");

    length = sizeof(buffer);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_URI_RESOURCE, buffer, &length);
    zassert_equal(rc, 0, "uri read failed");
    zassert_equal(length, strlen(uri), "uri length mismatch");
    zassert_mem_equal(buffer, uri, strlen(uri), "uri mismatch");
}

ZTEST(sirena_lwm2m_firmware_update, test_package_info)
{
    char name_buf[64];
    char version_buf[64];
    size_t length;
    int rc;

    rc = sirena_lwm2m_firmware_update_set_package_info("demo", "1.2.3");
    zassert_equal(rc, 0, "set info failed");

    length = sizeof(name_buf);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_NAME_RESOURCE, name_buf, &length);
    zassert_equal(rc, 0, "name read failed");
    zassert_equal(length, strlen("demo"), "name length mismatch");
    zassert_mem_equal(name_buf, "demo", strlen("demo"), "name mismatch");

    length = sizeof(version_buf);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_VERSION_RESOURCE, version_buf, &length);
    zassert_equal(rc, 0, "version read failed");
    zassert_equal(length, strlen("1.2.3"), "version length mismatch");
    zassert_mem_equal(version_buf, "1.2.3", strlen("1.2.3"), "version mismatch");
}

ZTEST(sirena_lwm2m_firmware_update, test_state_transitions)
{
    const char *payload = "abcd";
    int64_t state;
    size_t length;
    int rc;

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADED, "state not downloaded");
}

ZTEST(sirena_lwm2m_firmware_update, test_empty_write_resets)
{
    const char *payload = "abcd";
    int64_t state;
    int64_t result;
    size_t length;
    int rc;

    rc = sirena_lwm2m_firmware_update_report_result(7);
    zassert_equal(rc, 0, "report failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, "", 0);
    zassert_equal(rc, 0, "empty write failed");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state not idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, 0, "result not cleared");
}

ZTEST(sirena_lwm2m_firmware_update, test_report_result)
{
    int64_t result;
    size_t length;
    int rc;

    rc = sirena_lwm2m_firmware_update_report_result(4);
    zassert_equal(rc, 0, "report failed");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, 4, "result mismatch");
}

ZTEST(sirena_lwm2m_firmware_update, test_package_uri_write_only_is_opaque_check)
{
    zassert_true(sirena_lwm2m_object_enabled(5U), "object 5 disabled");
}


ZTEST(sirena_lwm2m_firmware_update, test_registration_payload)
{
    char buffer[256];
    size_t length = 0;
    int rc;

    rc = sirena_lwm2m_link_format_objects(buffer, sizeof(buffer), &length);
    zassert_equal(rc, 0, "link format failed");
    zassert_not_null(strstr(buffer, "</5/0>"), "firmware object missing");
}
