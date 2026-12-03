#include <zephyr/ztest.h>
#include <zephyr/sys/util.h>
#include <sirena/lwm2m/object_registry.h>
#include <sirena/lwm2m/objects.h>
#include <string.h>
#include <errno.h>

#define SECURITY_OBJECT_ID 0U
#define SERVER_OBJECT_ID 1U
#define DEVICE_OBJECT_ID 3U

#define GUARD_BYTE 0xA5

struct resource_expectation {
    uint16_t id;
    enum sirena_lwm2m_value_type type;
    uint8_t operations;
};

static const struct resource_expectation security_required[] = {
    { 0U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 1U, SIRENA_LWM2M_VALUE_BOOLEAN, SIRENA_LWM2M_OP_READ },
    { 2U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 3U, SIRENA_LWM2M_VALUE_OPAQUE, SIRENA_LWM2M_OP_READ },
    { 4U, SIRENA_LWM2M_VALUE_OPAQUE, SIRENA_LWM2M_OP_READ },
    { 5U, SIRENA_LWM2M_VALUE_OPAQUE, SIRENA_LWM2M_OP_READ },
    { 10U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
};

static const struct resource_expectation server_required[] = {
    { 0U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 1U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
    { 6U, SIRENA_LWM2M_VALUE_BOOLEAN, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
    { 7U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
    { 8U, SIRENA_LWM2M_VALUE_NONE, SIRENA_LWM2M_OP_EXEC },
};

static const struct resource_expectation device_required[] = {
    { 0U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 1U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 2U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 3U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 4U, SIRENA_LWM2M_VALUE_NONE, SIRENA_LWM2M_OP_EXEC },
    { 11U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 16U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 17U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 18U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 19U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
};

static const struct resource_expectation security_optional[] = {
    { 6U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 7U, SIRENA_LWM2M_VALUE_OPAQUE, SIRENA_LWM2M_OP_READ },
    { 8U, SIRENA_LWM2M_VALUE_OPAQUE, SIRENA_LWM2M_OP_READ },
    { 9U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 11U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 12U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 13U, SIRENA_LWM2M_VALUE_UNSIGNED, SIRENA_LWM2M_OP_READ },
    { 14U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 15U, SIRENA_LWM2M_VALUE_UNSIGNED, SIRENA_LWM2M_OP_READ },
    { 22U, SIRENA_LWM2M_VALUE_UNSIGNED, SIRENA_LWM2M_OP_READ },
    { 23U, SIRENA_LWM2M_VALUE_UNSIGNED, SIRENA_LWM2M_OP_READ },
    { 24U, SIRENA_LWM2M_VALUE_UNSIGNED, SIRENA_LWM2M_OP_READ },
    { 28U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 29U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 30U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ },
    { 17U, SIRENA_LWM2M_VALUE_OBJECT_LINK, SIRENA_LWM2M_OP_READ },
    { 26U, SIRENA_LWM2M_VALUE_OBJECT_LINK, SIRENA_LWM2M_OP_READ },
};

static const struct resource_expectation server_optional[] = {
    { 2U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
    { 3U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
    { 4U, SIRENA_LWM2M_VALUE_NONE, SIRENA_LWM2M_OP_EXEC },
    { 5U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
};

static const struct resource_expectation device_optional[] = {
    { 5U, SIRENA_LWM2M_VALUE_NONE, SIRENA_LWM2M_OP_EXEC },
    { 9U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 10U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 12U, SIRENA_LWM2M_VALUE_NONE, SIRENA_LWM2M_OP_EXEC },
    { 13U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
    { 14U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
    { 15U, SIRENA_LWM2M_VALUE_STRING, SIRENA_LWM2M_OP_READ | SIRENA_LWM2M_OP_WRITE },
    { 20U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
    { 21U, SIRENA_LWM2M_VALUE_INTEGER, SIRENA_LWM2M_OP_READ },
};

static const uint16_t security_unimplemented[] = { 16U, 18U, 19U, 20U, 21U,
                                                    25U, 27U };
static const uint16_t device_unimplemented[] = { 6U, 7U, 8U, 22U };

static int execute_calls;
static uint16_t execute_object;
static uint16_t execute_instance;
static uint16_t execute_resource;
static void *execute_user_data;

static void handle_execute(uint16_t object_id, uint16_t instance_id, uint16_t resource_id,
                           void *user_data)
{
    execute_calls++;
    execute_object = object_id;
    execute_instance = instance_id;
    execute_resource = resource_id;
    execute_user_data = user_data;
}

static void reset_module(void *fixture)
{
    ARG_UNUSED(fixture);

    zassert_equal(sirena_lwm2m_registry_init(), 0, "registry init failed");
    zassert_equal(sirena_lwm2m_objects_init(), 0, "objects init failed");
    sirena_lwm2m_set_execute_handler(NULL, NULL);
    execute_calls = 0;
    execute_object = 0U;
    execute_instance = 0U;
    execute_resource = 0U;
    execute_user_data = NULL;
}

static bool resource_present(uint16_t object_id, uint16_t resource_id)
{
    struct sirena_lwm2m_resource *resource;

    return sirena_lwm2m_find_resource(object_id, 0U, resource_id, &resource) == 0;
}

static void assert_expectation(uint16_t object_id,
                                const struct resource_expectation *expectation)
{
    struct sirena_lwm2m_resource *resource;

    zassert_equal(sirena_lwm2m_find_resource(object_id, 0U, expectation->id, &resource), 0,
                  "object %u resource %u missing", object_id, expectation->id);
    zassert_equal(resource->type, expectation->type,
                  "object %u resource %u type mismatch", object_id, expectation->id);
    zassert_equal(resource->operations, expectation->operations,
                  "object %u resource %u access mode mismatch", object_id, expectation->id);
}

static void assert_expectations(uint16_t object_id,
                                 const struct resource_expectation *expectations,
                                 size_t count)
{
    size_t i;

    for (i = 0U; i < count; ++i) {
        assert_expectation(object_id, &expectations[i]);
    }
}

static void assert_resource_count(uint16_t object_id, size_t expected)
{
    struct sirena_lwm2m_instance *instance;

    zassert_equal(sirena_lwm2m_find_instance(object_id, 0U, &instance), 0,
                  "object %u instance missing", object_id);
    zassert_equal(instance->resource_count, expected,
                  "object %u resource count mismatch", object_id);
}

ZTEST(sirena_lwm2m_objects, test_mandatory_resources_registered)
{
    struct sirena_lwm2m_instance *instance;

    zassert_equal(sirena_lwm2m_find_instance(SECURITY_OBJECT_ID, 0U, &instance), 0,
                  "security instance missing");
    zassert_equal(sirena_lwm2m_find_instance(SERVER_OBJECT_ID, 0U, &instance), 0,
                  "server instance missing");
    zassert_equal(sirena_lwm2m_find_instance(DEVICE_OBJECT_ID, 0U, &instance), 0,
                  "device instance missing");

    assert_expectations(SECURITY_OBJECT_ID, security_required, ARRAY_SIZE(security_required));
    assert_expectations(SERVER_OBJECT_ID, server_required, ARRAY_SIZE(server_required));
    assert_expectations(DEVICE_OBJECT_ID, device_required, ARRAY_SIZE(device_required));
}

ZTEST(sirena_lwm2m_objects, test_required_resource_sets_are_complete)
{
    size_t expected;

    expected = ARRAY_SIZE(security_required);
    if (IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_SECURITY_OPTIONAL)) {
        expected += ARRAY_SIZE(security_optional);
    }
    assert_resource_count(SECURITY_OBJECT_ID, expected);

    expected = ARRAY_SIZE(server_required);
    if (IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_SERVER_OPTIONAL)) {
        expected += ARRAY_SIZE(server_optional);
    }
    assert_resource_count(SERVER_OBJECT_ID, expected);

    expected = ARRAY_SIZE(device_required);
    if (IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_DEVICE_OPTIONAL)) {
        expected += ARRAY_SIZE(device_optional);
    }
    assert_resource_count(DEVICE_OBJECT_ID, expected);
}

ZTEST(sirena_lwm2m_objects, test_optional_resources_follow_configuration)
{
    size_t i;

    for (i = 0U; i < ARRAY_SIZE(security_optional); ++i) {
        bool present = resource_present(SECURITY_OBJECT_ID, security_optional[i].id);

        zassert_equal(present, IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_SECURITY_OPTIONAL),
                      "security resource %u configuration mismatch",
                      security_optional[i].id);
        if (present) {
            assert_expectation(SECURITY_OBJECT_ID, &security_optional[i]);
        }
    }

    for (i = 0U; i < ARRAY_SIZE(server_optional); ++i) {
        bool present = resource_present(SERVER_OBJECT_ID, server_optional[i].id);

        zassert_equal(present, IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_SERVER_OPTIONAL),
                      "server resource %u configuration mismatch", server_optional[i].id);
        if (present) {
            assert_expectation(SERVER_OBJECT_ID, &server_optional[i]);
        }
    }

    for (i = 0U; i < ARRAY_SIZE(device_optional); ++i) {
        bool present = resource_present(DEVICE_OBJECT_ID, device_optional[i].id);

        zassert_equal(present, IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_DEVICE_OPTIONAL),
                      "device resource %u configuration mismatch", device_optional[i].id);
        if (present) {
            assert_expectation(DEVICE_OBJECT_ID, &device_optional[i]);
        }
    }
}

ZTEST(sirena_lwm2m_objects, test_unimplemented_resources_absent)
{
    size_t i;

    for (i = 0U; i < ARRAY_SIZE(security_unimplemented); ++i) {
        zassert_false(resource_present(SECURITY_OBJECT_ID, security_unimplemented[i]),
                      "security resource %u must not be registered",
                      security_unimplemented[i]);
    }

    for (i = 0U; i < ARRAY_SIZE(device_unimplemented); ++i) {
        zassert_false(resource_present(DEVICE_OBJECT_ID, device_unimplemented[i]),
                      "device resource %u must not be registered", device_unimplemented[i]);
    }
}

ZTEST(sirena_lwm2m_objects, test_object_enabled)
{
    zassert_true(sirena_lwm2m_object_enabled(SECURITY_OBJECT_ID), "security disabled");
    zassert_true(sirena_lwm2m_object_enabled(SERVER_OBJECT_ID), "server disabled");
    zassert_true(sirena_lwm2m_object_enabled(DEVICE_OBJECT_ID), "device disabled");

    zassert_false(sirena_lwm2m_object_enabled(2U), "object 2 enabled");
    zassert_false(sirena_lwm2m_object_enabled(4U), "object 4 enabled");
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    zassert_true(sirena_lwm2m_object_enabled(5U), "object 5 disabled");
#else
    zassert_false(sirena_lwm2m_object_enabled(5U), "object 5 enabled");
#endif
    zassert_false(sirena_lwm2m_object_enabled(99U), "object 99 enabled");
}

ZTEST(sirena_lwm2m_objects, test_typed_round_trip)
{
    char text[64];
    size_t length;
    uint8_t opaque[16];
    int64_t integer;
    bool boolean;
    int rc;

    rc = sirena_lwm2m_set_string(SECURITY_OBJECT_ID, 0U, 0U, "coaps://example.com");
    zassert_equal(rc, 0, "set string failed");
    length = sizeof(text);
    rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 0U, 0U, text, &length);
    zassert_equal(rc, 0, "get string failed");
    zassert_equal(length, strlen("coaps://example.com"), "string length mismatch");
    zassert_true(strcmp(text, "coaps://example.com") == 0, "string mismatch");

    rc = sirena_lwm2m_set_integer(SERVER_OBJECT_ID, 0U, 1U, 300);
    zassert_equal(rc, 0, "set integer failed");
    rc = sirena_lwm2m_get_integer(SERVER_OBJECT_ID, 0U, 1U, &integer);
    zassert_equal(rc, 0, "get integer failed");
    zassert_equal(integer, 300, "integer mismatch");

    rc = sirena_lwm2m_set_boolean(SERVER_OBJECT_ID, 0U, 6U, true);
    zassert_equal(rc, 0, "set boolean failed");
    rc = sirena_lwm2m_get_boolean(SERVER_OBJECT_ID, 0U, 6U, &boolean);
    zassert_equal(rc, 0, "get boolean failed");
    zassert_true(boolean, "boolean mismatch");

    rc = sirena_lwm2m_set_opaque(SECURITY_OBJECT_ID, 0U, 3U, "identity-bytes", 13U);
    zassert_equal(rc, 0, "set opaque failed");
    length = sizeof(opaque);
    rc = sirena_lwm2m_get_opaque(SECURITY_OBJECT_ID, 0U, 3U, opaque, &length);
    zassert_equal(rc, 0, "get opaque failed");
    zassert_equal(length, 13U, "opaque length mismatch");
    zassert_mem_equal(opaque, "identity-bytes", 13U, "opaque mismatch");
}

ZTEST(sirena_lwm2m_objects, test_type_mismatch_rejected)
{
    int rc;

    rc = sirena_lwm2m_set_string(SERVER_OBJECT_ID, 0U, 1U, "lifetime");
    zassert_equal(rc, -EINVAL, "string on integer accepted");

    rc = sirena_lwm2m_set_integer(SECURITY_OBJECT_ID, 0U, 0U, 5);
    zassert_equal(rc, -EINVAL, "integer on string accepted");

    rc = sirena_lwm2m_set_boolean(SECURITY_OBJECT_ID, 0U, 3U, true);
    zassert_equal(rc, -EINVAL, "boolean on opaque accepted");

    rc = sirena_lwm2m_set_opaque(SERVER_OBJECT_ID, 0U, 7U, "U", 1U);
    zassert_equal(rc, -EINVAL, "opaque on string accepted");
}

ZTEST(sirena_lwm2m_objects, test_unknown_targets_rejected)
{
    int64_t integer;
    int rc;

    rc = sirena_lwm2m_set_string(9U, 0U, 0U, "uri");
    zassert_equal(rc, -ENOENT, "unknown object accepted");

    rc = sirena_lwm2m_set_string(SECURITY_OBJECT_ID, 7U, 0U, "uri");
    zassert_equal(rc, -ENOENT, "unknown instance accepted");

    rc = sirena_lwm2m_set_string(SECURITY_OBJECT_ID, 0U, 99U, "uri");
    zassert_equal(rc, -ENOENT, "unknown resource accepted");

    rc = sirena_lwm2m_get_integer(9U, 0U, 0U, &integer);
    zassert_equal(rc, -ENOENT, "unknown object read accepted");
}

ZTEST(sirena_lwm2m_objects, test_capacity_overflow_rejected)
{
    static char oversized[CONFIG_SIRENA_LWM2M_CERTIFICATE_MAX + 8U];
    uint8_t guarded[32];
    size_t small = 4U;
    int rc;

    memset(oversized, 'u', sizeof(oversized) - 1U);
    oversized[sizeof(oversized) - 1U] = '\0';

    rc = sirena_lwm2m_set_string(SECURITY_OBJECT_ID, 0U, 0U, oversized);
    zassert_equal(rc, -ENOMEM, "oversized string accepted");

    rc = sirena_lwm2m_set_opaque(SECURITY_OBJECT_ID, 0U, 3U, oversized, sizeof(oversized));
    zassert_equal(rc, -ENOMEM, "oversized opaque accepted");

    rc = sirena_lwm2m_set_string(SECURITY_OBJECT_ID, 0U, 0U, "coaps://example.com");
    zassert_equal(rc, 0, "set string failed");

    memset(guarded, GUARD_BYTE, sizeof(guarded));
    rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 0U, 0U, (char *)guarded, &small);
    zassert_equal(rc, -ENOMEM, "small buffer accepted");
    zassert_equal(guarded[0], GUARD_BYTE, "buffer overwritten");
    zassert_equal(guarded[1], GUARD_BYTE, "buffer overwritten");
    zassert_equal(guarded[2], GUARD_BYTE, "buffer overwritten");
    zassert_equal(guarded[3], GUARD_BYTE, "buffer overwritten");
}

ZTEST(sirena_lwm2m_objects, test_server_path_rejects_read_only_resources)
{
    int64_t value = 42;
    int rc;

    rc = sirena_lwm2m_set(SECURITY_OBJECT_ID, 0U, 0U, "coaps://example.com", 18U);
    zassert_equal(rc, -ENOTSUP, "server write to read-only resource accepted");

    rc = sirena_lwm2m_set(SERVER_OBJECT_ID, 0U, 0U, &value, sizeof(value));
    zassert_equal(rc, -ENOTSUP, "server write to read-only resource accepted");

    rc = sirena_lwm2m_set(SERVER_OBJECT_ID, 0U, 8U, &value, sizeof(value));
    zassert_equal(rc, -ENOTSUP, "server write to execute-only resource accepted");
}

ZTEST(sirena_lwm2m_objects, test_application_path_writes_read_only_resource)
{
    int64_t value = 42;
    int64_t read_back;
    size_t length;
    int rc;

    rc = sirena_lwm2m_set_integer(SERVER_OBJECT_ID, 0U, 0U, value);
    zassert_equal(rc, 0, "application write to read-only resource failed");

    rc = sirena_lwm2m_get_integer(SERVER_OBJECT_ID, 0U, 0U, &read_back);
    zassert_equal(rc, 0, "read back failed");
    zassert_equal(read_back, value, "stored value mismatch");

    rc = sirena_lwm2m_set_integer(SERVER_OBJECT_ID, 0U, 1U, 300);
    zassert_equal(rc, 0, "application write failed");

    length = sizeof(read_back);
    rc = sirena_lwm2m_get(SERVER_OBJECT_ID, 0U, 1U, &read_back, &length);
    zassert_equal(rc, 0, "server read failed");
    zassert_equal(length, sizeof(read_back), "server read length mismatch");
    zassert_equal(read_back, 300, "paths disagree on stored value");
}

ZTEST(sirena_lwm2m_objects, test_execute_only_resource_not_writable)
{
    int rc;

    rc = sirena_lwm2m_set_integer(SERVER_OBJECT_ID, 0U, 8U, 1);
    zassert_equal(rc, -ENOTSUP, "application write to execute-only resource accepted");

    rc = sirena_lwm2m_set_integer(DEVICE_OBJECT_ID, 0U, 4U, 1);
    zassert_equal(rc, -ENOTSUP, "application write to execute-only resource accepted");
}

ZTEST(sirena_lwm2m_objects, test_execute_handler_invoked)
{
    static int marker;
    int rc;

    rc = sirena_lwm2m_execute(SERVER_OBJECT_ID, 0U, 8U, NULL, 0U);
    zassert_equal(rc, -ENOTSUP, "execute without handler accepted");

    sirena_lwm2m_set_execute_handler(handle_execute, &marker);
    rc = sirena_lwm2m_execute(SERVER_OBJECT_ID, 0U, 8U, NULL, 0U);
    zassert_equal(rc, 0, "execute failed");
    zassert_equal(execute_calls, 1, "handler not called");
    zassert_equal(execute_object, SERVER_OBJECT_ID, "wrong object id");
    zassert_equal(execute_instance, 0U, "wrong instance id");
    zassert_equal(execute_resource, 8U, "wrong resource id");
    zassert_equal(execute_user_data, &marker, "wrong user data");

    rc = sirena_lwm2m_execute(DEVICE_OBJECT_ID, 0U, 4U, NULL, 0U);
    zassert_equal(rc, 0, "device execute failed");
    zassert_equal(execute_calls, 2, "handler not called");
    zassert_equal(execute_object, DEVICE_OBJECT_ID, "wrong object id");
    zassert_equal(execute_resource, 4U, "wrong resource id");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_server_reads_false)
{
    bool value = true;
    int rc;

    rc = sirena_lwm2m_get_boolean(SECURITY_OBJECT_ID, 0U, 1U, &value);
    zassert_equal(rc, 0, "get bootstrap flag failed");
    zassert_false(value, "bootstrap flag not false");
}

ZTEST(sirena_lwm2m_objects, test_provisioning_populates_objects)
{
    static const struct sirena_lwm2m_provisioning provisioning = {
        .server_uri = "coaps://example.com",
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_PSK,
        .identity = "identity",
        .identity_length = 8U,
        .server_public_key = "public-key",
        .server_public_key_length = 10U,
        .secret_key = "secret",
        .secret_key_length = 6U,
        .short_server_id = 42,
        .lifetime = 300,
        .binding = "U",
    };
    uint8_t opaque[16];
    char text[64];
    size_t length;
    int64_t integer;
    bool value;
    int rc;

    rc = sirena_lwm2m_provision(&provisioning);
    zassert_equal(rc, 0, "provisioning failed");

    length = sizeof(text);
    rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 0U, 0U, text, &length);
    zassert_equal(rc, 0, "get uri failed");
    zassert_true(strcmp(text, "coaps://example.com") == 0, "uri mismatch");

    rc = sirena_lwm2m_get_integer(SECURITY_OBJECT_ID, 0U, 2U, &integer);
    zassert_equal(rc, 0, "get mode failed");
    zassert_equal(integer, SIRENA_LWM2M_SECURITY_MODE_PSK, "mode mismatch");

    length = sizeof(opaque);
    rc = sirena_lwm2m_get_opaque(SECURITY_OBJECT_ID, 0U, 3U, opaque, &length);
    zassert_equal(rc, 0, "get identity failed");
    zassert_equal(length, 8U, "identity length mismatch");
    zassert_mem_equal(opaque, "identity", 8U, "identity mismatch");

    length = sizeof(opaque);
    rc = sirena_lwm2m_get_opaque(SECURITY_OBJECT_ID, 0U, 4U, opaque, &length);
    zassert_equal(rc, 0, "get public key failed");
    zassert_equal(length, 10U, "public key length mismatch");

    length = sizeof(opaque);
    rc = sirena_lwm2m_get_opaque(SECURITY_OBJECT_ID, 0U, 5U, opaque, &length);
    zassert_equal(rc, 0, "get secret key failed");
    zassert_equal(length, 6U, "secret key mismatch");

    rc = sirena_lwm2m_get_integer(SECURITY_OBJECT_ID, 0U, 10U, &integer);
    zassert_equal(rc, 0, "get security short server id failed");
    zassert_equal(integer, 42, "security short server id mismatch");

    rc = sirena_lwm2m_get_integer(SERVER_OBJECT_ID, 0U, 0U, &integer);
    zassert_equal(rc, 0, "get server short server id failed");
    zassert_equal(integer, 42, "server short server id mismatch");

    rc = sirena_lwm2m_get_integer(SERVER_OBJECT_ID, 0U, 1U, &integer);
    zassert_equal(rc, 0, "get lifetime failed");
    zassert_equal(integer, 300, "lifetime mismatch");

    length = sizeof(text);
    rc = sirena_lwm2m_get_string(SERVER_OBJECT_ID, 0U, 7U, text, &length);
    zassert_equal(rc, 0, "get binding failed");
    zassert_true(strcmp(text, "U") == 0, "binding mismatch");

    rc = sirena_lwm2m_get_boolean(SECURITY_OBJECT_ID, 0U, 1U, &value);
    zassert_equal(rc, 0, "get bootstrap flag failed");
    zassert_false(value, "bootstrap flag not false");
}

ZTEST(sirena_lwm2m_objects, test_provisioning_rejects_invalid_input)
{
    struct sirena_lwm2m_provisioning provisioning = {
        .server_uri = "coaps://example.com",
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 1,
        .lifetime = 300,
        .binding = "U",
    };
    int rc;

    rc = sirena_lwm2m_provision(NULL);
    zassert_equal(rc, -EINVAL, "null provisioning accepted");

    provisioning.security_mode = 4;
    rc = sirena_lwm2m_provision(&provisioning);
    zassert_equal(rc, -EINVAL, "unsupported security mode accepted");

    provisioning.security_mode = SIRENA_LWM2M_SECURITY_MODE_RPK;
    rc = sirena_lwm2m_provision(&provisioning);
    zassert_equal(rc, 0, "supported security mode rejected");
}


ZTEST(sirena_lwm2m_objects, test_bootstrap_write_applies_read_only)
{
    char text[64];
    size_t length;
    int rc;
    size_t skipped = 0U;
    struct sirena_lwm2m_value value = {
        .type = SIRENA_LWM2M_VALUE_STRING,
        .data.string = { .value = "bs-uri", .length = 6U },
    };
    struct sirena_lwm2m_bootstrap_record record = {
        .object_id = SECURITY_OBJECT_ID,
        .instance_id = 0U,
        .resource_id = 0U,
        .value = &value,
    };

    rc = sirena_lwm2m_set(SECURITY_OBJECT_ID, 0U, 0U, "blocked", 7U);
    zassert_equal(rc, -ENOTSUP, "management write to read-only resource accepted");

    rc = sirena_lwm2m_bootstrap_write(&record, 1U, &skipped);
    zassert_equal(rc, 0, "bootstrap write to read-only resource failed");
    zassert_equal(skipped, 0U, "unexpected skipped count");

    length = sizeof(text);
    rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 0U, 0U, text, &length);
    zassert_equal(rc, 0, "read back failed");
    zassert_true(strcmp(text, "bs-uri") == 0, "stored value mismatch");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_write_keeps_the_flag_of_the_server)
{
    struct sirena_lwm2m_provisioning bootstrap_account = {
        .server_uri = "coap://127.0.0.1:5683",
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 1U,
        .lifetime = 300U,
        .binding = "U",
    };
    struct sirena_lwm2m_value uri = {
        .type = SIRENA_LWM2M_VALUE_STRING,
        .data.string = { .value = "coap://127.0.0.1:5684", .length = 21U },
    };
    struct sirena_lwm2m_value flag = {
        .type = SIRENA_LWM2M_VALUE_BOOLEAN,
        .data.boolean = true,
    };
    struct sirena_lwm2m_bootstrap_record records[2] = {
        { .object_id = SECURITY_OBJECT_ID, .instance_id = 1U, .resource_id = 0U,
          .value = &uri },
        { .object_id = SECURITY_OBJECT_ID, .instance_id = 1U, .resource_id = 1U,
          .value = &flag },
    };
    size_t skipped = 0U;
    bool bootstrap = false;
    int rc;

    rc = sirena_lwm2m_provision_instance(&bootstrap_account, 1U, true);
    zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

    rc = sirena_lwm2m_bootstrap_write(records, 2U, &skipped);
    zassert_equal(rc, 0, "the bootstrap write failed: %d", rc);

    rc = sirena_lwm2m_get_boolean(SECURITY_OBJECT_ID, 1U, 1U, &bootstrap);
    zassert_equal(rc, 0, "the bootstrap flag read failed: %d", rc);
    zassert_true(bootstrap, "the bootstrap flag of the server was dropped");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_write_clears_the_flag_it_does_not_carry)
{
    struct sirena_lwm2m_provisioning bootstrap_account = {
        .server_uri = "coap://127.0.0.1:5683",
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 1U,
        .lifetime = 300U,
        .binding = "U",
    };
    struct sirena_lwm2m_value uri = {
        .type = SIRENA_LWM2M_VALUE_STRING,
        .data.string = { .value = "coap://127.0.0.1:5684", .length = 21U },
    };
    struct sirena_lwm2m_bootstrap_record record = {
        .object_id = SECURITY_OBJECT_ID,
        .instance_id = 1U,
        .resource_id = 0U,
        .value = &uri,
    };
    size_t skipped = 0U;
    bool bootstrap = false;
    int rc;

    rc = sirena_lwm2m_provision_instance(&bootstrap_account, 1U, true);
    zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

    rc = sirena_lwm2m_bootstrap_write(&record, 1U, &skipped);
    zassert_equal(rc, 0, "the bootstrap write failed: %d", rc);

    rc = sirena_lwm2m_get_boolean(SECURITY_OBJECT_ID, 1U, 1U, &bootstrap);
    zassert_equal(rc, 0, "the bootstrap flag read failed: %d", rc);
    zassert_false(bootstrap, "the bootstrap flag of the account survived the write");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_write_creates_instance)
{
    struct sirena_lwm2m_instance *instance;
    char text[64];
    size_t length;
    int rc;
    size_t skipped = 0U;
    struct sirena_lwm2m_value value = {
        .type = SIRENA_LWM2M_VALUE_STRING,
        .data.string = { .value = "new-uri", .length = 7U },
    };
    struct sirena_lwm2m_bootstrap_record record = {
        .object_id = SECURITY_OBJECT_ID,
        .instance_id = 1U,
        .resource_id = 0U,
        .value = &value,
    };

    rc = sirena_lwm2m_bootstrap_write(&record, 1U, &skipped);
    zassert_equal(rc, 0, "bootstrap write failed");

    rc = sirena_lwm2m_find_instance(SECURITY_OBJECT_ID, 1U, &instance);
    zassert_equal(rc, 0, "instance not created");

    length = sizeof(text);
    rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 1U, 0U, text, &length);
    zassert_equal(rc, 0, "read back failed");
    zassert_true(strcmp(text, "new-uri") == 0, "stored value mismatch");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_write_skips_unimplemented)
{
    int rc;
    size_t skipped = 0U;
    struct sirena_lwm2m_value implemented_value = {
        .type = SIRENA_LWM2M_VALUE_INTEGER,
        .data.integer = 42,
    };
    struct sirena_lwm2m_value unimplemented_value = {
        .type = SIRENA_LWM2M_VALUE_STRING,
        .data.string = { .value = "x", .length = 1U },
    };
    struct sirena_lwm2m_bootstrap_record records[] = {
        {
            .object_id = SECURITY_OBJECT_ID,
            .instance_id = 0U,
            .resource_id = 2U,
            .value = &implemented_value,
        },
        {
            .object_id = SECURITY_OBJECT_ID,
            .instance_id = 0U,
            .resource_id = 16U,
            .value = &unimplemented_value,
        },
    };
    int64_t stored = 0;

    rc = sirena_lwm2m_bootstrap_write(records, 2U, &skipped);
    zassert_equal(rc, 0, "bootstrap write failed");
    zassert_equal(skipped, 1U, "unimplemented resource not counted");

    rc = sirena_lwm2m_get_integer(SECURITY_OBJECT_ID, 0U, 2U, &stored);
    zassert_equal(rc, 0, "read back failed");
    zassert_equal(stored, 42, "implemented resource not applied");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_delete_protects_device)
{
    struct sirena_lwm2m_instance *instance;
    int rc;

    rc = sirena_lwm2m_bootstrap_delete(DEVICE_OBJECT_ID, 0U);
    zassert_equal(rc, -ENOTSUP, "device bootstrap delete accepted");

    rc = sirena_lwm2m_find_instance(DEVICE_OBJECT_ID, 0U, &instance);
    zassert_equal(rc, 0, "device instance removed");

    rc = sirena_lwm2m_bootstrap_delete(SECURITY_OBJECT_ID, 0U);
    zassert_equal(rc, 0, "security bootstrap delete failed");
    rc = sirena_lwm2m_find_instance(SECURITY_OBJECT_ID, 0U, &instance);
    zassert_equal(rc, -ENOENT, "security instance not removed");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_delete_protects_the_bootstrap_account)
{
    struct sirena_lwm2m_provisioning bootstrap_account = {
        .server_uri = "coap://127.0.0.1:5683",
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 1U,
        .lifetime = 300U,
        .binding = "U",
    };
    struct sirena_lwm2m_provisioning management_account = {
        .server_uri = "coap://127.0.0.1:5684",
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 2U,
        .lifetime = 600U,
        .binding = "U",
    };
    struct sirena_lwm2m_instance *instance;
    char text[64];
    size_t length;
    int rc;

    rc = sirena_lwm2m_provision_instance(&bootstrap_account, 1U, true);
    zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

    rc = sirena_lwm2m_provision_instance(&management_account, 0U, false);
    zassert_equal(rc, 0, "the management account provisioning failed: %d", rc);

    rc = sirena_lwm2m_bootstrap_delete(SECURITY_OBJECT_ID, 1U);
    zassert_equal(rc, -ENOTSUP, "the bootstrap account delete accepted");

    rc = sirena_lwm2m_find_instance(SECURITY_OBJECT_ID, 1U, &instance);
    zassert_equal(rc, 0, "the bootstrap account instance removed");

    rc = sirena_lwm2m_bootstrap_delete_object(SECURITY_OBJECT_ID);
    zassert_equal(rc, 0, "the security object delete failed: %d", rc);

    rc = sirena_lwm2m_find_instance(SECURITY_OBJECT_ID, 1U, &instance);
    zassert_equal(rc, 0, "the bootstrap account instance removed by the object delete");

    rc = sirena_lwm2m_find_instance(SECURITY_OBJECT_ID, 0U, &instance);
    zassert_equal(rc, -ENOENT, "the management account instance not removed");

    length = sizeof(text);
    rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 1U, 0U, text, &length);
    zassert_equal(rc, 0, "the bootstrap account read failed");
    zassert_str_equal(text, bootstrap_account.server_uri, "the bootstrap account uri changed");
}

ZTEST(sirena_lwm2m_objects, test_provisioning_keeps_every_account)
{
    struct sirena_lwm2m_provisioning bootstrap_account = {
        .server_uri = "coap://127.0.0.1:5683",
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 1U,
        .lifetime = 300U,
        .binding = "U",
    };
    struct sirena_lwm2m_provisioning management_account = {
        .server_uri = "coap://127.0.0.1:5684",
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 2U,
        .lifetime = 600U,
        .binding = "U",
    };
    char text[64];
    size_t length;
    bool bootstrap = false;
    int64_t lifetime = 0;
    int rc;

    rc = sirena_lwm2m_provision_instance(&bootstrap_account, 0U, true);
    zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

    rc = sirena_lwm2m_provision_instance(&management_account, 1U, false);
    zassert_equal(rc, 0, "the management account provisioning failed: %d", rc);

    rc = sirena_lwm2m_get_boolean(SECURITY_OBJECT_ID, 0U, 1U, &bootstrap);
    zassert_equal(rc, 0, "the bootstrap flag read failed");
    zassert_true(bootstrap, "the bootstrap account lost its flag");

    length = sizeof(text);
    rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 0U, 0U, text, &length);
    zassert_equal(rc, 0, "the bootstrap account read failed");
    zassert_str_equal(text, bootstrap_account.server_uri, "the bootstrap account uri changed");

    length = sizeof(text);
    rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 1U, 0U, text, &length);
    zassert_equal(rc, 0, "the management account read failed");
    zassert_str_equal(text, management_account.server_uri, "the management account uri changed");

    rc = sirena_lwm2m_get_integer(SERVER_OBJECT_ID, 1U, 1U, &lifetime);
    zassert_equal(rc, 0, "the management lifetime read failed");
    zassert_equal(lifetime, 600, "the management lifetime changed");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_write_refuses_a_full_account_table)
{
    size_t skipped = 0U;
    struct sirena_lwm2m_value value = {
        .type = SIRENA_LWM2M_VALUE_STRING,
        .data.string = { .value = "x", .length = 1U },
    };
    struct sirena_lwm2m_bootstrap_record record = {
        .object_id = SECURITY_OBJECT_ID,
        .instance_id = CONFIG_SIRENA_LWM2M_SECURITY_INSTANCES,
        .resource_id = 0U,
        .value = &value,
    };
    int rc;

    rc = sirena_lwm2m_bootstrap_write(&record, 1U, &skipped);
    zassert_equal(rc, -ENOMEM, "a write beyond the account table was accepted");
}

ZTEST(sirena_lwm2m_objects, test_bootstrap_write_refuses_a_value_that_does_not_fit)
{
    static char oversized[CONFIG_SIRENA_LWM2M_SERVER_URI_MAX + 1U];
    size_t skipped = 0U;
    struct sirena_lwm2m_value value = {
        .type = SIRENA_LWM2M_VALUE_STRING,
        .data.string = { .value = oversized, .length = sizeof(oversized) },
    };
    struct sirena_lwm2m_bootstrap_record record = {
        .object_id = SECURITY_OBJECT_ID,
        .instance_id = 0U,
        .resource_id = 0U,
        .value = &value,
    };
    int rc;

    memset(oversized, 'x', sizeof(oversized));

    rc = sirena_lwm2m_bootstrap_write(&record, 1U, &skipped);
    zassert_equal(rc, -ENOMEM, "a value that does not fit the buffer was accepted");
}

ZTEST(sirena_lwm2m_objects, test_erase_account_removes_the_credential_material)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = "coaps://127.0.0.1:5684",
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_PSK,
		.identity = "identity",
		.identity_length = 8U,
		.secret_key = "0123456789abcdef",
		.secret_key_length = 16U,
		.short_server_id = 1U,
		.lifetime = 300U,
		.binding = "U",
	};
	uint8_t material[16];
	size_t length;
	int rc;

	rc = sirena_lwm2m_provision_instance(&provisioning, 0U, true);
	zassert_equal(rc, 0, "the account provisioning failed: %d", rc);

	length = sizeof(material);
	rc = sirena_lwm2m_get_opaque(SECURITY_OBJECT_ID, 0U, 5U, material, &length);
	zassert_equal(rc, 0, "the secret key read failed");
	zassert_equal(length, 16U, "unexpected secret key length");

	rc = sirena_lwm2m_erase_account(0U);
	zassert_equal(rc, 0, "the account erase failed: %d", rc);

	length = sizeof(material);
	rc = sirena_lwm2m_get_opaque(SECURITY_OBJECT_ID, 0U, 5U, material, &length);
	zassert_equal(rc, 0, "the secret key read failed");
	zassert_equal(length, 0U, "the secret key survived the erase");

	length = sizeof(material);
	rc = sirena_lwm2m_get_opaque(SECURITY_OBJECT_ID, 0U, 3U, material, &length);
	zassert_equal(rc, 0, "the identity read failed");
	zassert_equal(length, 0U, "the identity survived the erase");

	length = sizeof(material);
	rc = sirena_lwm2m_get_opaque(SECURITY_OBJECT_ID, 0U, 4U, material, &length);
	zassert_equal(rc, 0, "the trust anchor read failed");
	zassert_equal(length, 0U, "the trust anchor survived the erase");

	{
		char uri[64];
		bool bootstrap = true;

		length = sizeof(uri);
		rc = sirena_lwm2m_get_string(SECURITY_OBJECT_ID, 0U, 0U, uri, &length);
		zassert_equal(rc, 0, "the uri read failed");
		zassert_equal(length, 0U, "the erase left the uri of the account");

		rc = sirena_lwm2m_get_boolean(SECURITY_OBJECT_ID, 0U, 1U, &bootstrap);
		zassert_equal(rc, 0, "the bootstrap flag read failed");
		zassert_false(bootstrap, "the erased account is still the bootstrap account");
	}
}

ZTEST_SUITE(sirena_lwm2m_objects, NULL, NULL, reset_module, NULL, NULL);
