#include <zephyr/ztest.h>
#include <sirena/lwm2m/object_registry.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/firmware_update.h>
#include <sirena_lwm2m_link_format.h>
#include <string.h>
#include <errno.h>

static struct sirena_lwm2m_firmware_update_callbacks firmware_callbacks;

#define EVENT_BEGIN 0
#define EVENT_CHUNK 1
#define EVENT_COMPLETE 2

static int event_sequence[8];
static size_t event_count;
static size_t begin_size_seen;

static int chunk_state_rc;
static int64_t chunk_state_value;

static void reading_chunk_cb(const void *data, size_t length, void *user_data)
{
    size_t len = sizeof(chunk_state_value);

    ARG_UNUSED(data);
    ARG_UNUSED(length);
    ARG_UNUSED(user_data);

    chunk_state_rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE,
                                     &chunk_state_value, &len);
}

static void sequence_begin_cb(size_t total_size, void *user_data)
{
    ARG_UNUSED(user_data);
    begin_size_seen = total_size;
    event_sequence[event_count++] = EVENT_BEGIN;
}

static void sequence_chunk_cb(const void *data, size_t length, void *user_data)
{
    ARG_UNUSED(data);
    ARG_UNUSED(length);
    ARG_UNUSED(user_data);
    event_sequence[event_count++] = EVENT_CHUNK;
}

static void sequence_complete_cb(void *user_data)
{
    ARG_UNUSED(user_data);
    event_sequence[event_count++] = EVENT_COMPLETE;
}

static int install_calls;
static char install_name_seen[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_NAME_MAX + 1U];
static char install_version_seen[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_VERSION_MAX + 1U];

static bool install_cb(const char *name, const char *version, void *user_data)
{
    ARG_UNUSED(user_data);
    install_calls++;
    strcpy(install_name_seen, (name != NULL) ? name : "");
    strcpy(install_version_seen, (version != NULL) ? version : "");
    return true;
}

static bool refuse_install_cb(const char *name, const char *version, void *user_data)
{
    ARG_UNUSED(name);
    ARG_UNUSED(version);
    ARG_UNUSED(user_data);
    install_calls++;
    return false;
}

static bool report_inside_install_cb(const char *name, const char *version, void *user_data)
{
    ARG_UNUSED(name);
    ARG_UNUSED(version);
    ARG_UNUSED(user_data);
    install_calls++;
    (void)sirena_lwm2m_firmware_update_report_result(
        SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE);
    return false;
}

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
    zassert_equal(integer, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE, "result mismatch");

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

    rc = sirena_lwm2m_firmware_update_report_result(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_VERSION);
    zassert_equal(rc, -EINVAL, "report refused");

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
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE, "result not cleared");
}

ZTEST(sirena_lwm2m_firmware_update, test_report_result)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t result;
    int64_t state;
    size_t length;
    int rc;

    install_calls = 0;
    firmware_callbacks.install = install_cb;
    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");

    rc = sirena_lwm2m_firmware_update_report_result(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_SIGNATURE);
    zassert_equal(rc, 0, "report failed");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_SIGNATURE, "result mismatch");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state not idle");
}

ZTEST(sirena_lwm2m_firmware_update, test_firmware_update_object_enabled)
{
    zassert_true(sirena_lwm2m_object_enabled(5U), "object 5 disabled");
}


ZTEST(sirena_lwm2m_firmware_update, test_registration_payload)
{
    char buffer[256];
    size_t length = 0;
    int rc;

    rc = sirena_lwm2m_link_format_objects(buffer, sizeof(buffer), &length,
                                          SIRENA_LWM2M_LINK_FORMAT_NO_EXCLUSION);
    zassert_equal(rc, 0, "link format failed");
    zassert_not_null(strstr(buffer, "</5/0>"), "firmware object missing");
}

ZTEST(sirena_lwm2m_firmware_update, test_registration_payload_excludes_the_object)
{
    char buffer[256];
    size_t length = 0U;
    int rc;

    rc = sirena_lwm2m_link_format_objects(buffer, sizeof(buffer), &length,
                                          SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID);
    zassert_equal(rc, 0, "link format failed");
    zassert_is_null(strstr(buffer, "</5/0>"), "an excluded object must not be advertised");
}


ZTEST(sirena_lwm2m_firmware_update, test_state_while_transfer_runs)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t state;
    size_t length;
    int rc;

    firmware_callbacks.chunk = reading_chunk_cb;
    chunk_state_rc = -1;
    chunk_state_value = -1;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    zassert_equal(chunk_state_rc, 0, "state read inside chunk failed");
    zassert_equal(chunk_state_value, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADING,
                  "state not downloading during transfer");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADED, "state not downloaded");
}

ZTEST(sirena_lwm2m_firmware_update, test_callback_sequence)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int rc;

    event_count = 0U;
    begin_size_seen = 0U;

    firmware_callbacks.begin = sequence_begin_cb;
    firmware_callbacks.chunk = sequence_chunk_cb;
    firmware_callbacks.complete = sequence_complete_cb;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    zassert_equal(event_count, 3U, "unexpected event count");
    zassert_equal(event_sequence[0], EVENT_BEGIN, "begin not first");
    zassert_equal(event_sequence[1], EVENT_CHUNK, "chunk not second");
    zassert_equal(event_sequence[2], EVENT_COMPLETE, "complete not last");
    zassert_equal(begin_size_seen, strlen(payload), "begin size mismatch");
}

ZTEST(sirena_lwm2m_firmware_update, test_access_modes)
{
    int64_t value = 42;
    char uri[] = "u";
    char data[] = {1, 2};
    char buffer[16];
    size_t length;
    int rc;

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, data, sizeof(data));
    zassert_equal(rc, 0, "package write failed");

    length = sizeof(buffer);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, buffer, &length);
    zassert_equal(rc, -ENOTSUP, "package read accepted");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_URI_RESOURCE, uri, strlen(uri));
    zassert_equal(rc, 0, "uri write failed");
    length = sizeof(buffer);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_URI_RESOURCE, buffer, &length);
    zassert_equal(rc, 0, "uri read failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "update execute failed");

    length = sizeof(value);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, &value, &length);
    zassert_equal(rc, -ENOTSUP, "update read accepted");
    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, &value, sizeof(value));
    zassert_equal(rc, -ENOTSUP, "update write accepted");

    {
        uint16_t ids[] = {3U, 5U, 6U, 7U, 9U};
        size_t i;
        for (i = 0U; i < ARRAY_SIZE(ids); i++) {
            length = sizeof(value);
            if (ids[i] == 6U || ids[i] == 7U) {
                length = sizeof(buffer);
                rc = sirena_lwm2m_get(5U, 0U, ids[i], buffer, &length);
            } else {
                rc = sirena_lwm2m_get(5U, 0U, ids[i], &value, &length);
            }
            zassert_equal(rc, 0, "resource read failed");
            rc = sirena_lwm2m_set(5U, 0U, ids[i], &value, sizeof(value));
            zassert_equal(rc, -ENOTSUP, "resource write accepted");
        }
    }
}


ZTEST(sirena_lwm2m_firmware_update, test_execute_invokes_install)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t state;
    size_t length;
    int rc;

    install_calls = 0;
    memset(install_name_seen, 0, sizeof(install_name_seen));
    memset(install_version_seen, 0, sizeof(install_version_seen));
    firmware_callbacks.install = install_cb;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_firmware_update_set_package_info("pkg", "1.0");
    zassert_equal(rc, 0, "set package info failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");
    zassert_equal(install_calls, 1, "install not invoked");
    zassert_equal(strcmp(install_name_seen, "pkg"), 0, "install name mismatch");
    zassert_equal(strcmp(install_version_seen, "1.0"), 0, "install version mismatch");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_UPDATING, "state not updating");
}

ZTEST(sirena_lwm2m_firmware_update, test_execute_without_install_callback)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t state;
    int64_t result;
    size_t length;
    int rc;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state not idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED, "result mismatch");
}

ZTEST(sirena_lwm2m_firmware_update, test_execute_refused_wrong_state)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t result_before = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    int64_t result_after;
    size_t length;
    int rc;

    rc = sirena_lwm2m_firmware_update_register(NULL, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");

    length = sizeof(result_before);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result_before, &length);
    zassert_equal(rc, 0, "result read failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, -ENOTSUP, "execute accepted in wrong state");

    length = sizeof(result_after);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result_after, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result_after, result_before, "result changed on refused execute");
}

ZTEST(sirena_lwm2m_firmware_update, test_refused_installation)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t state;
    int64_t result;
    size_t length;
    int rc;

    install_calls = 0;
    firmware_callbacks.install = refuse_install_cb;
    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");
    zassert_equal(install_calls, 1, "install not invoked");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state not idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED, "result mismatch");
}

ZTEST(sirena_lwm2m_firmware_update, test_successful_installation)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t state;
    int64_t result;
    size_t length;
    int rc;

    firmware_callbacks.install = install_cb;
    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");

    rc = sirena_lwm2m_firmware_update_report_result(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE);
    zassert_equal(rc, 0, "report failed");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state not idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE, "result mismatch");
}

ZTEST(sirena_lwm2m_firmware_update, test_failed_installation)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t state;
    int64_t result;
    size_t length;
    int rc;

    firmware_callbacks.install = install_cb;
    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");

    rc = sirena_lwm2m_firmware_update_report_result(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED);
    zassert_equal(rc, 0, "report failed");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state not idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED, "result mismatch");
}

ZTEST(sirena_lwm2m_firmware_update, test_application_reports_inside_the_install_callback)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t state;
    int64_t result;
    size_t length;
    int rc;

    install_calls = 0;
    firmware_callbacks.install = report_inside_install_cb;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");
    zassert_equal(install_calls, 1, "install not invoked");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state not idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE,
                  "the result the application reported must survive the refusal");
}

ZTEST(sirena_lwm2m_firmware_update, test_empty_write_recovers_from_the_updating_state)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int64_t state;
    int64_t result;
    size_t length;
    int rc;

    install_calls = 0;
    firmware_callbacks.install = install_cb;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_UPDATING, "state not updating");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, "", 0U);
    zassert_equal(rc, 0, "empty write failed");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state not idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE, "result not cleared");
}

ZTEST(sirena_lwm2m_firmware_update, test_install_without_package_info)
{
    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    const char *payload = "abcd";
    int rc;

    install_calls = 0;
    memset(install_name_seen, 0, sizeof(install_name_seen));
    memset(install_version_seen, 0, sizeof(install_version_seen));
    firmware_callbacks.install = install_cb;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = sirena_lwm2m_set(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_PACKAGE_RESOURCE, payload, strlen(payload));
    zassert_equal(rc, 0, "package write failed");

    rc = sirena_lwm2m_execute(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_UPDATE_RESOURCE, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");
    zassert_equal(strcmp(install_name_seen, ""), 0, "the package name must be empty");
    zassert_equal(strcmp(install_version_seen, ""), 0, "the package version must be empty");
}
