#include <zephyr/ztest.h>
#include <zephyr/kernel.h>
#include <zephyr/net/coap.h>
#include <zephyr/net/coap_client.h>
#include <zephyr/net/coap_service.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/util.h>
#include "sirena_lwm2m_coap_endpoint.h"
#include <sirena/lwm2m/codec.h>
#include <sirena/lwm2m/bootstrap.h>
#include <sirena/lwm2m/coap.h>
#include <sirena/lwm2m/object_registry.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/firmware_update.h>
#include <sirena/lwm2m/protocol.h>
#include <sirena/lwm2m/transport.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
static struct sirena_lwm2m_firmware_update_callbacks firmware_callbacks;
#endif

#define PEER_LIFETIME 300U
#define PEER_LIFETIME_UPDATED 600U
#define PEER_LIFETIME_NOTIFIED 900U
#define PEER_ENDPOINT_NAME "sirena-protocol-test"

#define PEER_SECURITY_OBJECT_ID 0U
#define PEER_SERVER_OBJECT_ID 1U
#define PEER_DEVICE_OBJECT_ID 3U
#define PEER_INSTANCE_ID 0U

#define PEER_SERVER_URI_RESOURCE 0U
#define PEER_SERVER_LIFETIME_RESOURCE 1U
#define PEER_SERVER_EXECUTE_RESOURCE 8U
#define PEER_SERVER_BINDING_RESOURCE 6U
#define PEER_SERVER_BINDING_NAME_RESOURCE 7U
#define PEER_DEVICE_REBOOT_RESOURCE 4U

#define PEER_LOCATION "rd"
#define PEER_LOCATION_ID "1"
#define PEER_PAYLOAD_MAX 256

struct peer_capture {
    int count;
    int code;
    int content_format;
    int observe;
    int type;
    int block1;
    uint8_t token[COAP_TOKEN_MAX_LEN];
    uint8_t token_length;
    uint8_t payload[PEER_PAYLOAD_MAX];
    size_t payload_length;
};

struct guarded_path {
    uint16_t path[3];
    uint16_t guard[3];
};

static struct peer_capture peer_capture;
static struct net_sockaddr_storage peer_client_address;
static net_socklen_t peer_client_address_length;
static bool peer_registered;
static char peer_registration_query[128];
static char peer_register_payload[PEER_PAYLOAD_MAX];
static size_t peer_register_payload_length;
static uint16_t peer_port;
static char server_uri[64];
static struct coap_client peer_client;
static int peer_socket = -1;
static K_SEM_DEFINE(peer_semaphore, 0, 64);

static bool peer_execute_called;
static uint16_t peer_execute_object_id;
static uint16_t peer_execute_resource_id;

static void peer_execute_handler(uint16_t object_id, uint16_t instance_id,
                                 uint16_t resource_id, void *user_data)
{
    (void)instance_id;
    (void)user_data;

    peer_execute_called = true;
    peer_execute_object_id = object_id;
    peer_execute_resource_id = resource_id;
}

static int peer_reply(struct coap_resource *resource, struct coap_packet *request,
                       struct net_sockaddr *addr, net_socklen_t addr_len, uint8_t code,
                       const char *const *location)
{
    uint8_t buffer[64];
    uint8_t token[COAP_TOKEN_MAX_LEN];
    uint8_t token_length = coap_header_get_token(request, token);
    uint8_t type = coap_header_get_type(request) == COAP_TYPE_CON ? COAP_TYPE_ACK
                                                                    : COAP_TYPE_NON_CON;
    struct coap_packet response;
    int rc;
    int i;

    rc = coap_packet_init(&response, buffer, sizeof(buffer), COAP_VERSION_1, type, token_length,
                           token, code, coap_header_get_id(request));
    if (rc < 0) {
        return rc;
    }

    for (i = 0; location != NULL && location[i] != NULL; ++i) {
        rc = coap_packet_append_option(&response, COAP_OPTION_LOCATION_PATH,
                                       (const uint8_t *)location[i],
                                       (uint16_t)strlen(location[i]));
        if (rc < 0) {
            return rc;
        }
    }

    return coap_resource_send(resource, &response, addr, addr_len, NULL);
}

static int peer_register_post(struct coap_resource *resource, struct coap_packet *request,
                              struct net_sockaddr *addr, net_socklen_t addr_len)
{
    static const char *const location[] = { PEER_LOCATION, PEER_LOCATION_ID, NULL };
    struct coap_option options[8];
    const uint8_t *payload;
    uint16_t payload_length = 0U;
    size_t length = 0U;
    int count;
    int i;

    peer_registered = true;
    memcpy(&peer_client_address, addr, sizeof(peer_client_address));
    peer_client_address_length = addr_len;

    peer_registration_query[0] = '\0';
    count = coap_find_options(request, COAP_OPTION_URI_QUERY, options, 8);
    for (i = 0; i < count && i < 8; ++i) {
        int written = snprintf(peer_registration_query + length,
                               sizeof(peer_registration_query) - length, "%s%.*s",
                               length > 0U ? "&" : "", (int)options[i].len,
                               (const char *)options[i].value);

        if (written < 0 || (size_t)written >= sizeof(peer_registration_query) - length) {
            break;
        }

        length += (size_t)written;
    }

    payload = coap_packet_get_payload(request, &payload_length);
    if (payload != NULL && payload_length < sizeof(peer_register_payload)) {
        memcpy(peer_register_payload, payload, payload_length);
        peer_register_payload_length = payload_length;
    }

    return peer_reply(resource, request, addr, addr_len, COAP_RESPONSE_CODE_CREATED, location);
}

COAP_SERVICE_DEFINE(peer_service, "127.0.0.1", &peer_port, 0);

static const char *const peer_register_path[] = { PEER_LOCATION, NULL };
COAP_RESOURCE_DEFINE(peer_register_resource, peer_service, {
    .path = peer_register_path,
    .post = peer_register_post,
});

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
static bool peer_bootstrap_received;
static char peer_bootstrap_query[64];
static struct net_sockaddr_storage peer_bootstrap_client_address;
static net_socklen_t peer_bootstrap_client_address_length;
static K_SEM_DEFINE(peer_bootstrap_semaphore, 0, 4);

static bool peer_bootstrap_silent;
static size_t peer_bootstrap_count;
static uint32_t peer_bootstrap_lifetime;
static uint8_t peer_bootstrap_token[COAP_TOKEN_MAX_LEN];
static uint8_t peer_bootstrap_token_length;

static int peer_bootstrap_post(struct coap_resource *resource, struct coap_packet *request,
                                struct net_sockaddr *addr, net_socklen_t addr_len)
{
    struct coap_option options[4];
    size_t length = 0U;
    int found;
    int i;
    int rc;

    peer_bootstrap_received = true;
    memcpy(&peer_bootstrap_client_address, addr, sizeof(peer_bootstrap_client_address));
    peer_bootstrap_client_address_length = addr_len;

    found = coap_find_options(request, COAP_OPTION_URI_QUERY, options, ARRAY_SIZE(options));
    for (i = 0; i < found && i < (int)ARRAY_SIZE(options); ++i) {
        int written = snprintf(peer_bootstrap_query + length,
                               sizeof(peer_bootstrap_query) - length, "%s%.*s",
                               length > 0U ? "&" : "", (int)options[i].len,
                               (const char *)options[i].value);

        if (written < 0 || (size_t)written >= sizeof(peer_bootstrap_query) - length) {
            break;
        }

        length += (size_t)written;
    }

    {
        uint8_t token[COAP_TOKEN_MAX_LEN];
        uint8_t token_length = coap_header_get_token(request, token);

        if (token_length != peer_bootstrap_token_length ||
            memcmp(token, peer_bootstrap_token, token_length) != 0) {
            peer_bootstrap_count++;
            memcpy(peer_bootstrap_token, token, token_length);
            peer_bootstrap_token_length = token_length;
        }
    }

    if (peer_bootstrap_silent) {
        return 0;
    }

    rc = peer_reply(resource, request, addr, addr_len, COAP_RESPONSE_CODE_CREATED, NULL);
    k_sem_give(&peer_bootstrap_semaphore);

    return rc;
}

static const char *const peer_bootstrap_path[] = { "bs", NULL };
COAP_RESOURCE_DEFINE(peer_bootstrap_resource, peer_service, {
    .path = peer_bootstrap_path,
    .post = peer_bootstrap_post,
});
#endif

static void peer_response_handler(const struct coap_client_response_data *data, void *user_data)
{
    (void)user_data;

    peer_capture.count++;
    peer_capture.code = data->result_code;
    peer_capture.content_format = -1;
    peer_capture.observe = -1;
    peer_capture.type = -1;
    peer_capture.block1 = -1;
    peer_capture.token_length = 0U;
    peer_capture.payload_length = 0U;

    if (data->packet != NULL) {
        peer_capture.content_format = coap_get_option_int(data->packet, COAP_OPTION_CONTENT_FORMAT);
        peer_capture.observe = coap_get_option_int(data->packet, COAP_OPTION_OBSERVE);
        peer_capture.block1 = coap_get_option_int(data->packet, COAP_OPTION_BLOCK1);
        peer_capture.token_length = coap_header_get_token(data->packet, peer_capture.token);
        peer_capture.type = coap_header_get_type(data->packet);
    }

    if (data->payload != NULL && data->payload_len < sizeof(peer_capture.payload)) {
        memcpy(peer_capture.payload, data->payload, data->payload_len);
        peer_capture.payload_length = data->payload_len;
    }

    k_sem_give(&peer_semaphore);
}

static int peer_request_at(const struct net_sockaddr *address, enum coap_method method,
                           const char *path, uint16_t content_format, const void *payload,
                           size_t payload_length, const uint16_t *accept, size_t accept_count,
                           int observe, struct coap_client_request *request)
{
    struct coap_client_request req = {0};
    size_t i;
    int rc;

    req.method = method;
    req.confirmable = true;
    req.fmt = (enum coap_content_format)content_format;
    req.payload = payload;
    req.len = payload_length;
    req.cb = peer_response_handler;
    req.user_data = NULL;

    if (strlen(path) >= sizeof(req.path)) {
        return -EINVAL;
    }

    strcpy(req.path, path);

    for (i = 0U; i < accept_count; ++i) {
        req.options[req.num_options].code = COAP_OPTION_ACCEPT;
        req.options[req.num_options].len = 2U;
        req.options[req.num_options].value[0] = (uint8_t)(accept[i] >> 8);
        req.options[req.num_options].value[1] = (uint8_t)(accept[i] & 0xFFU);
        req.num_options++;
    }

    if (observe >= 0) {
        req.options[req.num_options].code = COAP_OPTION_OBSERVE;
        req.options[req.num_options].len = 1U;
        req.options[req.num_options].value[0] = (uint8_t)observe;
        req.num_options++;
    }

    rc = coap_client_req(&peer_client, peer_socket, address, &req, NULL);
    if (rc != 0) {
        return rc;
    }

    if (request != NULL) {
        *request = req;
    }

    rc = k_sem_take(&peer_semaphore, K_SECONDS(10));
    if (rc != 0) {
        return -ETIMEDOUT;
    }

    return 0;
}

static int peer_request(enum coap_method method, const char *path, uint16_t content_format,
                         const void *payload, size_t payload_length, const uint16_t *accept,
                         size_t accept_count, int observe, struct coap_client_request *request)
{
    return peer_request_at(net_sad(&peer_client_address), method, path, content_format, payload,
                           payload_length, accept, accept_count, observe, request);
}

static int peer_register(void)
{
    int rc;

    rc = sirena_lwm2m_coap_set_endpoint_name(PEER_ENDPOINT_NAME);
    zassert_equal(rc, 0, "endpoint name rejected");

    rc = sirena_lwm2m_transport_register();
    zassert_equal(rc, 0, "registration failed: %d", rc);
    zassert_true(peer_registered, "the peer received no registration");

    return 0;
}

static size_t peer_encode_integer(uint16_t object_id, uint16_t resource_id, int64_t value,
                                   uint8_t *buffer, size_t capacity)
{
    struct sirena_lwm2m_codec_value codec_value = {
        .object_id = object_id,
        .instance_id = PEER_INSTANCE_ID,
        .resource_id = resource_id,
        .id = resource_id,
        .type = SIRENA_LWM2M_VALUE_INTEGER,
    };
    size_t length = capacity;
    int rc;

    codec_value.data.integer = value;

    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_TLV, &codec_value, 1U, buffer, &length);
    zassert_equal(rc, 0, "the tlv encoding failed: %d", rc);

    return length;
}

static int64_t peer_decode_integer(uint16_t expected_resource_id, uint16_t *content_format)
{
    struct sirena_lwm2m_codec_value values[4];
    size_t count = ARRAY_SIZE(values);
    int rc;

    rc = sirena_lwm2m_codec_decode(SIRENA_LWM2M_CF_TLV, SIRENA_LWM2M_VALUE_INTEGER,
                                    peer_capture.payload, peer_capture.payload_length,
                                    values, &count);
    zassert_equal(rc, 0, "the tlv decoding failed: %d", rc);
    zassert_equal(count, 1U, "unexpected value count");
    zassert_equal(values[0].type, SIRENA_LWM2M_VALUE_INTEGER, "unexpected value type");
    zassert_equal(values[0].id, expected_resource_id,
                  "the encoded value carries an unexpected resource id");
    zassert_equal(values[0].resource_id, expected_resource_id,
                  "the decoded value carries an unexpected resource id");

    if (content_format != NULL) {
        *content_format = peer_capture.content_format;
    }

    return values[0].data.integer;
}

static void *suite_setup(void)
{
    struct net_sockaddr_in address;
    net_socklen_t length = sizeof(address);
    int rc;

    rc = coap_service_start(&peer_service);
    zassert_equal(rc, 0, "peer service start failed: %d", rc);

    memset(&address, 0, sizeof(address));
    address.sin_family = NET_AF_INET;
    rc = zsock_getsockname(peer_service.data->sock_fd, (struct net_sockaddr *)&address, &length);
    zassert_equal(rc, 0, "peer port lookup failed: %d", rc);

    rc = snprintf(server_uri, sizeof(server_uri), "coap://127.0.0.1:%u",
                  net_ntohs(address.sin_port));
    zassert_true(rc > 0 && rc < (int)sizeof(server_uri), "server uri build failed");

    peer_socket = zsock_socket(NET_AF_INET, NET_SOCK_DGRAM, NET_IPPROTO_UDP);
    zassert_true(peer_socket >= 0, "peer socket creation failed");

    rc = coap_client_init(&peer_client, "sirena_lwm2m_test_peer");
    zassert_equal(rc, 0, "peer client init failed: %d", rc);

    return NULL;
}

static void test_before(void *fixture)
{
    struct sirena_lwm2m_provisioning provisioning = {
        .server_uri = server_uri,
        .security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
        .short_server_id = 1U,
        .lifetime = PEER_LIFETIME,
        .binding = "U",
    };
    int rc;

    (void)fixture;

    memset(&peer_capture, 0, sizeof(peer_capture));
    peer_registered = false;
    peer_execute_called = false;
    peer_execute_object_id = 0U;
    peer_execute_resource_id = 0U;
    k_sem_reset(&peer_semaphore);

    rc = sirena_lwm2m_coap_stop();
    zassert_equal(rc, 0, "transport stop failed: %d", rc);

    rc = sirena_lwm2m_registry_init();
    zassert_equal(rc, 0, "registry init failed");

    rc = sirena_lwm2m_objects_init();
    zassert_equal(rc, 0, "objects init failed");

    rc = sirena_lwm2m_set_execute_handler(peer_execute_handler, NULL);
    zassert_equal(rc, 0, "execute handler registration failed");

    rc = sirena_lwm2m_provision(&provisioning);
    zassert_equal(rc, 0, "provisioning failed: %d", rc);

    rc = sirena_lwm2m_coap_start();
    zassert_equal(rc, 0, "transport start failed: %d", rc);
}

ZTEST_SUITE(sirena_lwm2m_protocol, NULL, suite_setup, test_before, NULL, NULL);

ZTEST(sirena_lwm2m_protocol, test_read_returns_the_resource_value)
{
    int64_t value;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_TLV,
                  "the response must use the preferred content format");

    value = peer_decode_integer(PEER_SERVER_LIFETIME_RESOURCE, NULL);
    zassert_equal(value, PEER_LIFETIME, "unexpected resource value");
}

ZTEST(sirena_lwm2m_protocol, test_read_of_an_unknown_resource_is_not_found)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/3/0/99", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_path_with_too_many_segments_is_refused)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1/0", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "the client did not survive the refused path: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
}

ZTEST(sirena_lwm2m_protocol, test_path_parser_stays_inside_the_destination)
{
    struct guarded_path guarded = {
        .path = { 0xAAAAU, 0xBBBBU, 0xCCCCU },
        .guard = { 0xDDDDU, 0xEEEEU, 0xFFFFU },
    };
    struct coap_packet request;
    uint8_t buffer[128];
    uint8_t token[COAP_TOKEN_MAX_LEN];
    size_t count = 0U;
    int rc;

    rc = coap_packet_init(&request, buffer, sizeof(buffer), COAP_VERSION_1, COAP_TYPE_CON,
                           sizeof(token), token, COAP_METHOD_GET, 1U);
    zassert_equal(rc, 0, "the request could not be built: %d", rc);

    rc = coap_packet_set_path(&request, "/1/0/1/0");
    zassert_equal(rc, 0, "the path could not be set: %d", rc);

    rc = sirena_lwm2m_coap_endpoint_parse_path(&request, guarded.path,
                                                ARRAY_SIZE(guarded.path), &count);
    zassert_true(rc != 0, "a path with too many segments must be refused");
    zassert_equal(count, 0U, "a refused path must not report a segment count");
    zassert_equal(guarded.guard[0], 0xDDDDU, "the parser wrote past the destination");
    zassert_equal(guarded.guard[1], 0xEEEEU, "the parser wrote past the destination");
    zassert_equal(guarded.guard[2], 0xFFFFU, "the parser wrote past the destination");
}

ZTEST(sirena_lwm2m_protocol, test_read_of_a_resource_that_cannot_be_read)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/8", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ALLOWED, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_write_updates_the_resource)
{
    uint8_t payload[PEER_PAYLOAD_MAX];
    int64_t lifetime = 0;
    size_t payload_length;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    payload_length = peer_encode_integer(PEER_SERVER_OBJECT_ID, PEER_SERVER_LIFETIME_RESOURCE,
                                         PEER_LIFETIME_UPDATED, payload, sizeof(payload));

    rc = peer_request(COAP_METHOD_PUT, "/1/0/1", SIRENA_LWM2M_CF_TLV, payload, payload_length,
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_write_to_a_read_only_resource_is_refused)
{
    uint8_t payload[PEER_PAYLOAD_MAX];
    char uri[64];
    size_t uri_length = sizeof(uri);
    size_t payload_length;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    payload_length = peer_encode_integer(PEER_SECURITY_OBJECT_ID, PEER_SERVER_URI_RESOURCE, 1,
                                         payload, sizeof(payload));

    rc = peer_request(COAP_METHOD_PUT, "/0/0/0", SIRENA_LWM2M_CF_TLV, payload, payload_length,
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ALLOWED, "unexpected response code");

    rc = sirena_lwm2m_get_string(PEER_SECURITY_OBJECT_ID, PEER_INSTANCE_ID,
                                  PEER_SERVER_URI_RESOURCE, uri, &uri_length);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_str_equal(uri, server_uri, "the stored value was changed");
}

ZTEST(sirena_lwm2m_protocol, test_write_with_an_undecodable_content_format_is_refused)
{
    static const uint8_t payload[] = { '{"bn":"/1/0/"}' };
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_PUT, "/1/0/1", SIRENA_LWM2M_CF_LINK_FORMAT, payload,
                      sizeof(payload), NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_UNSUPPORTED_CONTENT_FORMAT,
                  "unexpected response code");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME, "the stored value was changed");
}

ZTEST(sirena_lwm2m_protocol, test_execute_invokes_the_handler)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_POST, "/3/0/4", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "execute request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");
    zassert_true(peer_execute_called, "the execute handler was not called");
    zassert_equal(peer_execute_object_id, PEER_DEVICE_OBJECT_ID, "unexpected object id");
    zassert_equal(peer_execute_resource_id, PEER_DEVICE_REBOOT_RESOURCE, "unexpected resource id");
}

ZTEST(sirena_lwm2m_protocol, test_execute_of_a_resource_that_cannot_be_executed)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_POST, "/1/0/1", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "execute request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ALLOWED, "unexpected response code");
    zassert_false(peer_execute_called, "the execute handler must not be called");
}

ZTEST(sirena_lwm2m_protocol, test_negotiation_uses_an_acceptable_format)
{
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_JSON };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, accepted, ARRAY_SIZE(accepted),
                      -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_JSON,
                  "the response must use the acceptable content format");
    zassert_true(peer_capture.payload_length > 0U, "the response must carry a payload");
    zassert_not_null(strstr((const char *)peer_capture.payload, "300"),
                     "the payload must carry the resource value");
}

ZTEST(sirena_lwm2m_protocol, test_negotiation_refuses_an_unsupported_format)
{
    static const uint16_t accepted[] = { 12345U };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, accepted, ARRAY_SIZE(accepted),
                      -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ACCEPTABLE,
                  "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_negotiation_refuses_a_format_the_codec_cannot_encode)
{
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_PLAIN_TEXT };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, accepted, ARRAY_SIZE(accepted),
                      -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ACCEPTABLE,
                  "a format the codec cannot encode for the resource must be refused");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_negotiation_uses_the_plain_text_format_for_a_string)
{
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_PLAIN_TEXT };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/7", 0U, NULL, 0U, accepted, ARRAY_SIZE(accepted),
                      -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_PLAIN_TEXT,
                  "the response must carry the content format of the representation");
    zassert_true(peer_capture.payload_length > 0U, "the response must carry a payload");
    zassert_equal(memcmp(peer_capture.payload, "U", 1U), 0,
                  "the payload must carry the resource value");
}

ZTEST(sirena_lwm2m_protocol, test_negotiation_refuses_an_accept_list_it_cannot_hold)
{
    static const uint16_t accepted[] = {
        SIRENA_LWM2M_CF_TLV, SIRENA_LWM2M_CF_JSON, SIRENA_LWM2M_CF_CBOR,
        SIRENA_LWM2M_CF_SENML_JSON, SIRENA_LWM2M_CF_SENML_CBOR,
    };
    int rc;

    zassert_true(ARRAY_SIZE(accepted) > CONFIG_SIRENA_LWM2M_ACCEPTED_FORMATS_MAX,
                 "the test must exceed the accepted format capacity");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, accepted, ARRAY_SIZE(accepted),
                      -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ACCEPTABLE,
                  "an accept list the client cannot hold must be refused");
}

ZTEST(sirena_lwm2m_protocol, test_write_does_not_negotiate_on_the_acceptable_formats)
{
    static const uint16_t accepted[] = { 12345U };
    uint8_t payload[PEER_PAYLOAD_MAX];
    int64_t lifetime = 0;
    size_t payload_length;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    payload_length = peer_encode_integer(PEER_SERVER_OBJECT_ID, PEER_SERVER_LIFETIME_RESOURCE,
                                         PEER_LIFETIME_UPDATED, payload, sizeof(payload));

    rc = peer_request(COAP_METHOD_PUT, "/1/0/1", SIRENA_LWM2M_CF_TLV, payload, payload_length,
                      accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_negotiation_without_accept_uses_the_preferred_format)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, CONFIG_SIRENA_LWM2M_PREFERRED_CONTENT_FORMAT,
                  "the response must use the preferred content format");
}

ZTEST(sirena_lwm2m_protocol, test_observe_registers_and_notifies)
{
    struct coap_client_request observe_request;
    uint8_t token[COAP_TOKEN_MAX_LEN];
    uint8_t token_length;
    int64_t value;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, NULL, 0U, 0, &observe_request);
    zassert_equal(rc, 0, "observe request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_true(peer_capture.observe >= 0, "the response must carry the observe option");

    token_length = peer_capture.token_length;
    memcpy(token, peer_capture.token, token_length);

    value = peer_decode_integer(PEER_SERVER_LIFETIME_RESOURCE, NULL);
    zassert_equal(value, PEER_LIFETIME, "unexpected resource value");

    rc = sirena_lwm2m_set_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, PEER_LIFETIME_NOTIFIED);
    zassert_equal(rc, 0, "the value update failed");

    rc = sirena_lwm2m_notify_resource(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                      PEER_SERVER_LIFETIME_RESOURCE);
    zassert_equal(rc, 1, "the notification must reach the observation: %d", rc);

    rc = k_sem_take(&peer_semaphore, K_SECONDS(10));
    zassert_equal(rc, 0, "no notification was received");

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected notification code");
    zassert_equal(peer_capture.type, COAP_TYPE_CON,
                  "the notification must be a confirmable message");
    zassert_equal(peer_capture.token_length, token_length, "the notification token length differs");
    zassert_equal(memcmp(peer_capture.token, token, token_length), 0,
                  "the notification must reuse the observation token");

    value = peer_decode_integer(PEER_SERVER_LIFETIME_RESOURCE, NULL);
    zassert_equal(value, PEER_LIFETIME_NOTIFIED, "the notification carries a stale value");
}

ZTEST(sirena_lwm2m_protocol, test_observation_capacity_is_bounded)
{
    size_t i;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    for (i = 0U; i < CONFIG_SIRENA_LWM2M_MAX_OBSERVATIONS; ++i) {
        rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, NULL, 0U, 0, NULL);
        zassert_equal(rc, 0, "observe request failed: %d", rc);
        zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    }

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, NULL, 0U, 0, NULL);
    zassert_equal(rc, 0, "observe request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_SERVICE_UNAVAILABLE,
                  "an observation beyond the capacity must be refused");
}

ZTEST(sirena_lwm2m_protocol, test_cancelled_observation_stops_the_notifications)
{
    struct coap_client_request observe_request;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, NULL, 0U, 0, &observe_request);
    zassert_equal(rc, 0, "observe request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");

    rc = coap_client_deregister_observe(&peer_client, &observe_request);
    zassert_equal(rc, 0, "the observation could not be cancelled: %d", rc);

    rc = k_sem_take(&peer_semaphore, K_SECONDS(10));
    zassert_equal(rc, 0, "no answer to the cancellation was received");

    rc = sirena_lwm2m_set_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, PEER_LIFETIME_NOTIFIED);
    zassert_equal(rc, 0, "the value update failed");

    rc = sirena_lwm2m_notify_resource(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                      PEER_SERVER_LIFETIME_RESOURCE);
    zassert_equal(rc, 0, "a cancelled observation must not be notified: %d", rc);

    rc = k_sem_take(&peer_semaphore, K_MSEC(500));
    zassert_not_equal(rc, 0, "a cancelled observation must not be notified");
}

static int peer_request_attr(const char *path, const char *query)
{
    struct coap_client_request req = {0};
    int rc;

    req.method = COAP_METHOD_PUT;
    req.confirmable = true;
    req.cb = peer_response_handler;
    req.user_data = NULL;

    if (strlen(path) >= sizeof(req.path)) {
        return -EINVAL;
    }
    strcpy(req.path, path);

    req.options[req.num_options].code = COAP_OPTION_URI_QUERY;
    req.options[req.num_options].len = (uint16_t)strlen(query);
    memcpy(req.options[req.num_options].value, query, strlen(query));
    req.num_options++;

    rc = coap_client_req(&peer_client, peer_socket, net_sad(&peer_client_address), &req, NULL);
    if (rc != 0) {
        return rc;
    }

    rc = k_sem_take(&peer_semaphore, K_SECONDS(10));
    if (rc != 0) {
        return -ETIMEDOUT;
    }

    return 0;
}

ZTEST(sirena_lwm2m_protocol, test_write_attributes_resource_path_returns_changed)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = sirena_lwm2m_set_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, PEER_LIFETIME);
    zassert_equal(rc, 0, "setup value rejected");

    rc = peer_request_attr("/1/0/1", "pmin=5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
                 "unexpected response code %d", peer_capture.code);
}

ZTEST(sirena_lwm2m_protocol, test_write_attributes_instance_path_returns_changed)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_attr("/1/0", "pmin=5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
                 "unexpected response code %d", peer_capture.code);
}

ZTEST(sirena_lwm2m_protocol, test_write_attributes_object_path_returns_changed)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_attr("/1", "pmin=5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
                 "unexpected response code %d", peer_capture.code);
}

ZTEST(sirena_lwm2m_protocol, test_write_attributes_invalid_numeric_returns_bad_request)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_attr("/1/0/1", "gt=abc");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                 "unexpected response code %d", peer_capture.code);

    rc = peer_request_attr("/1/0/1", "gt=NaN");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                 "unexpected response code %d", peer_capture.code);

    rc = peer_request_attr("/1/0/1", "gt=Infinity");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                 "unexpected response code %d", peer_capture.code);

    rc = peer_request_attr("/1/0/1", "gt=0x10");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                 "unexpected response code %d", peer_capture.code);
}

ZTEST(sirena_lwm2m_protocol, test_write_attributes_pmin_not_uint_returns_bad_request)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_attr("/1/0/1", "pmin=-1");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                 "unexpected response code %d", peer_capture.code);

    rc = peer_request_attr("/1/0/1", "pmin=0x10");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                 "unexpected response code %d", peer_capture.code);
}

ZTEST(sirena_lwm2m_protocol, test_write_attributes_invalid_range_returns_bad_request)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_attr("/1/0/1", "pmin=10");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
                 "unexpected response code %d", peer_capture.code);

    rc = peer_request_attr("/1/0/1", "pmax=5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                 "unexpected response code %d", peer_capture.code);
}

ZTEST(sirena_lwm2m_protocol, test_write_attributes_unknown_path_returns_not_found)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_attr("/999/0/1", "pmin=5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND,
                 "unexpected response code %d", peer_capture.code);

    rc = peer_request_attr("/1/999/1", "pmin=5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND,
                 "unexpected response code %d", peer_capture.code);

    rc = peer_request_attr("/999", "pmin=5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND,
                 "unexpected response code %d", peer_capture.code);
}

ZTEST(sirena_lwm2m_protocol, test_write_attributes_persists_attributes)
{
    struct sirena_lwm2m_resource_attributes attrs;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = sirena_lwm2m_set_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, PEER_LIFETIME);
    zassert_equal(rc, 0, "setup value rejected");

    rc = peer_request_attr("/1/0/1", "pmin=7");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
                 "unexpected response code %d", peer_capture.code);

    rc = sirena_lwm2m_get_resource_attributes(PEER_SERVER_OBJECT_ID,
                                             PEER_INSTANCE_ID,
                                             PEER_SERVER_LIFETIME_RESOURCE, &attrs);
    zassert_equal(rc, 0, "get attributes failed: %d", rc);
    zassert_true(attrs.has_pmin, "pmin not persisted");
    zassert_equal(attrs.pmin, 7U, "pmin value mismatch");
}

ZTEST(sirena_lwm2m_protocol, test_post_with_query_unknown_key_returns_bad_request)
{
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_attr("/1/0/1", "foo=bar");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                 "unexpected response code %d", peer_capture.code);
}

ZTEST(sirena_lwm2m_protocol, test_discover_base_returns_link_format)
{
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_LINK_FORMAT };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/3/0", 0U, NULL, 0U, accepted,
                      ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "discover request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT,
                  "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_LINK_FORMAT,
                  "unexpected content format");
    zassert_true(peer_capture.payload_length > 0U, "the response must carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_discover_with_attributes_includes_them)
{
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_LINK_FORMAT };
    char payload[PEER_PAYLOAD_MAX + 1];
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = sirena_lwm2m_set_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, PEER_LIFETIME);
    zassert_equal(rc, 0, "setup value rejected");

    rc = peer_request_attr("/1/0/1", "pmin=5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
                 "unexpected response code %d", peer_capture.code);

    rc = peer_request_attr("/1/0/1", "pmax=10");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);

    rc = peer_request_attr("/1/0/1", "gt=2.5");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);

    rc = peer_request_attr("/1/0/1", "lt=9.0");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);

    rc = peer_request_attr("/1/0/1", "st=1");
    zassert_equal(rc, 0, "write-attributes request failed: %d", rc);

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, accepted,
                      ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "discover request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT,
                  "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_LINK_FORMAT,
                  "unexpected content format");

    memcpy(payload, peer_capture.payload, peer_capture.payload_length);
    payload[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(payload, "</1/0/1>;pmin=5;pmax=10;gt=2.5;lt=9;st=1"),
                      "attributes missing from link format: %s", payload);
}

ZTEST(sirena_lwm2m_protocol, test_discover_without_attributes_omits_them)
{
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_LINK_FORMAT };
    char payload[PEER_PAYLOAD_MAX + 1];
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, accepted,
                      ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "discover request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT,
                  "unexpected response code");

    memcpy(payload, peer_capture.payload, peer_capture.payload_length);
    payload[peer_capture.payload_length] = '\0';

    zassert_is_null(strstr(payload, ";pmin="), "unexpected attributes: %s", payload);
    zassert_not_null(strstr(payload, "</1/0/1>"), "resource missing: %s", payload);
}

ZTEST(sirena_lwm2m_protocol, test_read_mixed_accept_yields_value)
{
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_TLV,
                                         SIRENA_LWM2M_CF_LINK_FORMAT };
    int64_t value;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_GET, "/1/0/1", 0U, NULL, 0U, accepted,
                      ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT,
                  "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_TLV,
                  "the response must use the preferred content format");

    value = peer_decode_integer(PEER_SERVER_LIFETIME_RESOURCE, NULL);
    zassert_equal(value, PEER_LIFETIME, "unexpected resource value");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_returns_every_requested_value)
{
    static const char payload[] = "[{\"n\":\"/1/0/1\"},{\"n\":\"/3/0/1\"}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_SENML_JSON,
                  "the response must use the senml json content format");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"/1/0/1\""), "the first target is missing: %s", response);
    zassert_not_null(strstr(response, "\"/3/0/1\""), "the second target is missing: %s", response);
    zassert_not_null(strstr(response, "\"v\":300"), "the lifetime value is missing: %s", response);
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_resolves_a_senml_base_name)
{
    static const char payload[] = "[{\"bn\":\"/1/0/\",\"n\":\"1\"},{\"bn\":\"/1/0/\",\"n\":\"7\"}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"bn\":\"/1/0/\""), "the base name is missing: %s", response);
    zassert_not_null(strstr(response, "\"n\":\"1\""), "the first target is missing: %s", response);
    zassert_not_null(strstr(response, "\"n\":\"7\""), "the second target is missing: %s", response);
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_without_an_accept_option_uses_senml_json)
{
    static const char payload[] = "[{\"n\":\"/1/0/1\"}]";
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_SENML_JSON,
                  "the response must use the first encodable composite format");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_refuses_an_unsupported_content_format)
{
    static const char payload[] = "[{\"n\":\"/1/0/1\"}]";
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_TLV, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_UNSUPPORTED_CONTENT_FORMAT,
                  "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_refuses_an_oversized_accept_list)
{
    static const char payload[] = "[{\"n\":\"/1/0/1\"}]";
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_SENML_JSON,
                                         SIRENA_LWM2M_CF_SENML_CBOR,
                                         SIRENA_LWM2M_CF_JSON,
                                         SIRENA_LWM2M_CF_CBOR,
                                         SIRENA_LWM2M_CF_TLV };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ACCEPTABLE,
                  "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_of_an_unknown_target_is_not_found)
{
    static const char payload[] = "[{\"n\":\"/1/0/1\"},{\"n\":\"/1/0/99\"}]";
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_honors_the_acceptable_formats)
{
    static const char payload[] = "[{\"n\":\"/1/0/1\"}]";
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_SENML_CBOR };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_SENML_CBOR,
                  "the response must use the acceptable composite format");
    zassert_true(peer_capture.payload_length > 0U, "the response must carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_accepts_a_senml_cbor_payload)
{
    struct sirena_lwm2m_codec_value request_value = {
        .object_id = PEER_SERVER_OBJECT_ID,
        .instance_id = PEER_INSTANCE_ID,
        .resource_id = PEER_SERVER_LIFETIME_RESOURCE,
        .id = PEER_SERVER_LIFETIME_RESOURCE,
        .type = SIRENA_LWM2M_VALUE_INTEGER,
    };
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_SENML_CBOR };
    uint8_t payload[PEER_PAYLOAD_MAX];
    size_t payload_length = sizeof(payload);
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    request_value.data.integer = PEER_LIFETIME;

    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_SENML_CBOR, &request_value, 1U, payload,
                                    &payload_length);
    zassert_equal(rc, 0, "the senml cbor encoding failed: %d", rc);

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_CBOR, payload,
                      payload_length, accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_SENML_CBOR,
                  "the response must use the senml cbor content format");
    zassert_true(peer_capture.payload_length > 0U, "the response must carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_of_a_resource_that_cannot_be_read)
{
    static const char payload[] = "[{\"n\":\"/1/0/8\"}]";
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ALLOWED, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_with_a_malformed_target_is_refused)
{
    static const char payload[] = "[{\"n\":\"not-a-path\"}]";
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_skips_a_format_it_does_not_support)
{
    static const char payload[] = "[{\"n\":\"/1/0/1\"}]";
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_TLV, SIRENA_LWM2M_CF_SENML_CBOR };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_SENML_CBOR,
                  "the response must use the first supported composite format");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_refuses_an_accept_list_without_a_composite_format)
{
    static const char payload[] = "[{\"n\":\"/1/0/1\"}]";
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_TLV };
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ACCEPTABLE,
                  "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_of_an_instance_target_is_not_found)
{
    static const char payload[] = "[{\"n\":\"/1/0\"}]";
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_applies_every_target)
{
    static const char payload[] =
        "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600},{\"bn\":\"/1/0/\",\"n\":\"6\",\"v\":true}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int64_t lifetime = 0;
    uint8_t binding[1] = {0};
    size_t binding_length = sizeof(binding);
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_SENML_JSON,
                  "the response must carry the composite content format");
    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":204"),
                     "the response must carry a status per target");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");

    rc = sirena_lwm2m_get(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID, PEER_SERVER_BINDING_RESOURCE,
                          binding, &binding_length);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_true(binding[0] != 0U, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_reports_a_read_only_target)
{
    static const char payload[] =
        "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600},{\"bn\":\"/1/0/\",\"n\":\"0\",\"v\":\"urn:x\"}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");
    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":405"),
                     "the response must report the refused target");
    zassert_not_null(strstr(response, "\"v\":204"),
                     "the response must report the applied target");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the other target was not written");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_reports_an_execute_only_target)
{
    static const char payload[] =
        "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600},{\"bn\":\"/1/0/\",\"n\":\"8\",\"v\":1}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");
    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":405"),
                     "the response must report the refused target");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the other target was not written");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_reports_a_mismatched_value)
{
    static const char payload[] =
        "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":\"not-a-number\"},{\"bn\":\"/1/0/\",\"n\":\"6\",\"v\":true}]";
    char response[PEER_PAYLOAD_MAX + 1];
    uint8_t binding[1] = {0};
    size_t binding_length = sizeof(binding);
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");
    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":400"),
                     "the response must report the mismatched target");

    rc = sirena_lwm2m_get(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID, PEER_SERVER_BINDING_RESOURCE,
                          binding, &binding_length);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_true(binding[0] != 0U, "the other target was not written");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_reports_an_unknown_target)
{
    static const char payload[] =
        "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600},{\"bn\":\"/1/0/\",\"n\":\"99\",\"v\":1}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");
    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":404"),
                     "the response must report the unknown target");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the other target was not written");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_refuses_an_unsupported_content_format)
{
    static const char payload[] = "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600}]";
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_TLV, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_UNSUPPORTED_CONTENT_FORMAT,
                  "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_accepts_a_senml_cbor_payload)
{
    struct sirena_lwm2m_codec_value request_value = {
        .object_id = PEER_SERVER_OBJECT_ID,
        .instance_id = PEER_INSTANCE_ID,
        .resource_id = PEER_SERVER_LIFETIME_RESOURCE,
        .id = PEER_SERVER_LIFETIME_RESOURCE,
        .type = SIRENA_LWM2M_VALUE_INTEGER,
    };
    char response[PEER_PAYLOAD_MAX + 1];
    uint8_t payload[PEER_PAYLOAD_MAX];
    size_t payload_length = sizeof(payload);
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    request_value.data.integer = PEER_LIFETIME_UPDATED;

    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_SENML_CBOR, &request_value, 1U, payload,
                                    &payload_length);
    zassert_equal(rc, 0, "the senml cbor encoding failed: %d", rc);

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_CBOR, payload,
                      payload_length, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":204"), "the response must carry a status per target");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_accepts_a_canonical_senml_pack)
{
    static const char payload[] =
        "{\"bn\":\"/1/0/\",\"e\":[{\"n\":\"1\",\"v\":600},{\"n\":\"6\",\"v\":true}]}";
    char response[PEER_PAYLOAD_MAX + 1];
    uint8_t binding[1] = {0};
    size_t binding_length = sizeof(binding);
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":204"), "the response must carry a status per target");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");

    rc = sirena_lwm2m_get(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID, PEER_SERVER_BINDING_RESOURCE,
                          binding, &binding_length);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_true(binding[0] != 0U, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_resolves_a_relative_name_against_the_request)
{
    static const char payload[] = "[{\"n\":\"1\",\"v\":600}]";
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_reports_a_value_of_the_wrong_type)
{
    static const char payload[] =
        "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":\"600\"},{\"bn\":\"/1/0/\",\"n\":\"6\",\"v\":true}]";
    uint8_t binding[1] = {0};
    size_t binding_length = sizeof(binding);
    int64_t lifetime = 0;
    char response[PEER_PAYLOAD_MAX + 1];
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":400"),
                     "the response must report the mismatched target");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME, "the mismatched target was written");

    rc = sirena_lwm2m_get(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID, PEER_SERVER_BINDING_RESOURCE,
                          binding, &binding_length);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_true(binding[0] != 0U, "the other target was not written");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_accepts_a_multi_record_senml_cbor_payload)
{
    struct sirena_lwm2m_codec_value request_values[3] = {
        {
            .object_id = PEER_SERVER_OBJECT_ID,
            .instance_id = PEER_INSTANCE_ID,
            .resource_id = PEER_SERVER_LIFETIME_RESOURCE,
            .id = PEER_SERVER_LIFETIME_RESOURCE,
            .type = SIRENA_LWM2M_VALUE_INTEGER,
        },
        {
            .object_id = PEER_SERVER_OBJECT_ID,
            .instance_id = PEER_INSTANCE_ID,
            .resource_id = PEER_SERVER_BINDING_RESOURCE,
            .id = PEER_SERVER_BINDING_RESOURCE,
            .type = SIRENA_LWM2M_VALUE_BOOLEAN,
        },
        {
            .object_id = PEER_SERVER_OBJECT_ID,
            .instance_id = PEER_INSTANCE_ID,
            .resource_id = PEER_SERVER_BINDING_NAME_RESOURCE,
            .id = PEER_SERVER_BINDING_NAME_RESOURCE,
            .type = SIRENA_LWM2M_VALUE_STRING,
        },
    };
    char response[PEER_PAYLOAD_MAX + 1];
    uint8_t payload[PEER_PAYLOAD_MAX];
    size_t payload_length = sizeof(payload);
    size_t statuses = 0U;
    size_t offset;
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    request_values[0].data.integer = PEER_LIFETIME_UPDATED;
    request_values[1].data.boolean = true;
    request_values[2].data.string.value = "udp";
    request_values[2].data.string.length = 3U;

    rc = sirena_lwm2m_codec_encode(SIRENA_LWM2M_CF_SENML_CBOR, request_values, 3U, payload,
                                    &payload_length);
    zassert_equal(rc, 0, "the senml cbor encoding failed: %d", rc);

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_CBOR, payload,
                      payload_length, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    for (offset = 0U; offset + 6U <= peer_capture.payload_length; offset++) {
        if (strncmp(response + offset, "\"v\":204", 6U) == 0) {
            statuses++;
        }
    }

    zassert_equal(statuses, 3U, "the response must carry a status per target");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_applies_a_record_level_base_name)
{
    static const char payload[] = "[{\"bn\":\"/3/0/\",\"n\":\"1\",\"v\":\"other\"}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"bn\":\"/3/0/\""),
                     "the record base name must address the target");
    zassert_not_null(strstr(response, "\"v\":405"),
                     "the read-only target must be refused");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_keeps_a_record_base_name_local)
{
    static const char payload[] =
        "[{\"bn\":\"/3/0/\",\"n\":\"1\",\"v\":\"other\"},{\"n\":\"1\",\"v\":600}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":405"),
                     "the record with its own base name must address the other object");
    zassert_not_null(strstr(response, "\"v\":204"),
                     "the record without a base name must address the request path");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_refuses_an_oversized_accept_list)
{
    static const char payload[] = "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600}]";
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_SENML_JSON,
                                         SIRENA_LWM2M_CF_SENML_CBOR,
                                         SIRENA_LWM2M_CF_JSON,
                                         SIRENA_LWM2M_CF_CBOR,
                                         SIRENA_LWM2M_CF_TLV };
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ACCEPTABLE,
                  "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME, "a refused request must not write");
}

ZTEST(sirena_lwm2m_protocol, test_read_composite_of_a_path_with_too_many_segments_is_not_found)
{
    static const char payload[] = "[{\"n\":\"/1/0/1/0\"}]";
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_FETCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite read request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_of_a_path_with_too_many_segments_is_not_found)
{
    static const char payload[] =
        "[{\"bn\":\"/1/0/\",\"n\":\"1/0\",\"v\":600},{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600}]";
    char response[PEER_PAYLOAD_MAX + 1];
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":404"),
                     "the response must report the unresolvable target");
    zassert_not_null(strstr(response, "\"v\":204"),
                     "the other target must still be applied");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the other target was not written");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_reports_a_value_that_does_not_fit)
{
    static const char payload[] =
        "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":\"1234567890123456789012345678901234567890123456789012345678901234567890\"},"
        "{\"bn\":\"/1/0/\",\"n\":\"6\",\"v\":true}]";
    char response[PEER_PAYLOAD_MAX + 1];
    uint8_t binding[1] = {0};
    size_t binding_length = sizeof(binding);
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":400"),
                     "the response must report the value that does not fit");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME, "the refused target was written");

    rc = sirena_lwm2m_get(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID, PEER_SERVER_BINDING_RESOURCE,
                          binding, &binding_length);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_true(binding[0] != 0U, "the other target was not written");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_honors_the_acceptable_formats)
{
    static const char payload[] = "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600}]";
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_SENML_CBOR };
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");
    zassert_equal(peer_capture.content_format, SIRENA_LWM2M_CF_SENML_CBOR,
                  "the response must use the acceptable composite format");
    zassert_true(peer_capture.payload_length > 0U, "the response must carry a payload");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME_UPDATED, "the stored value was not updated");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_reports_a_cbor_value_that_does_not_fit)
{
    uint8_t payload[256];
    uint8_t binding[1] = {0};
    size_t binding_length = sizeof(binding);
    size_t offset = 0U;
    size_t index;
    char response[PEER_PAYLOAD_MAX + 1];
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    payload[offset++] = 0xA2U;
    payload[offset++] = 0x62U;
    payload[offset++] = (uint8_t)'b';
    payload[offset++] = (uint8_t)'n';
    payload[offset++] = 0x66U;
    memcpy(&payload[offset], "/1/0/", 6U);
    offset += 6U;
    payload[offset++] = 0x61U;
    payload[offset++] = (uint8_t)'e';
    payload[offset++] = 0x82U;
    payload[offset++] = 0xA2U;
    payload[offset++] = 0x61U;
    payload[offset++] = (uint8_t)'n';
    payload[offset++] = 0x61U;
    payload[offset++] = (uint8_t)'1';
    payload[offset++] = 0x61U;
    payload[offset++] = (uint8_t)'v';
    payload[offset++] = 0x78U;
    payload[offset++] = 100U;
    for (index = 0U; index < 100U; index++) {
        payload[offset++] = (uint8_t)('0' + (index % 10U));
    }
    payload[offset++] = 0xA2U;
    payload[offset++] = 0x61U;
    payload[offset++] = (uint8_t)'n';
    payload[offset++] = 0x61U;
    payload[offset++] = (uint8_t)'6';
    payload[offset++] = 0x61U;
    payload[offset++] = (uint8_t)'v';
    payload[offset++] = 0xF5U;

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_CBOR, payload, offset,
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    memcpy(response, peer_capture.payload, peer_capture.payload_length);
    response[peer_capture.payload_length] = '\0';

    zassert_not_null(strstr(response, "\"v\":400"),
                     "the response must report the value that does not fit");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME, "the refused target was written");

    rc = sirena_lwm2m_get(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID, PEER_SERVER_BINDING_RESOURCE,
                          binding, &binding_length);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_true(binding[0] != 0U, "the other target was not written");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_with_a_malformed_payload_is_refused)
{
    static const char payload[] = "[{\"bn\":\"/1/0/\",\"n\":";
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST, "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME, "a refused request must not write");
}

ZTEST(sirena_lwm2m_protocol, test_write_composite_refuses_an_accept_list_without_a_composite_format)
{
    static const char payload[] = "[{\"bn\":\"/1/0/\",\"n\":\"1\",\"v\":600}]";
    static const uint16_t accepted[] = { SIRENA_LWM2M_CF_TLV };
    int64_t lifetime = 0;
    int rc;

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_IPATCH, "/1/0", SIRENA_LWM2M_CF_SENML_JSON, payload,
                      sizeof(payload) - 1U, accepted, ARRAY_SIZE(accepted), -1, NULL);
    zassert_equal(rc, 0, "composite write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ACCEPTABLE,
                  "unexpected response code");
    zassert_equal(peer_capture.payload_length, 0U, "a failure must not carry a payload");

    rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, PEER_INSTANCE_ID,
                                   PEER_SERVER_LIFETIME_RESOURCE, &lifetime);
    zassert_equal(rc, 0, "the stored value is not readable");
    zassert_equal(lifetime, PEER_LIFETIME, "a refused request must not write");
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
static int peer_request_block(const char *path, const uint8_t *payload, size_t payload_length,
                               uint32_t block_num, bool more, size_t total_size, bool first,
                               unsigned int block_size)
{
    struct coap_client_request req = {0};
    uint8_t block_value[4];
    size_t configured = block_size < 16U ? 16U : block_size;
    unsigned int szx = 0U;
    uint32_t raw;
    int rc;

    while (16U << (szx + 1U) <= configured && szx < 6U) {
        szx++;
    }

    raw = (block_num << 4) | ((more ? 1U : 0U) << 3) | szx;

    req.method = COAP_METHOD_PUT;
    req.confirmable = true;
    req.cb = peer_response_handler;
    req.user_data = NULL;
    req.fmt = COAP_CONTENT_FORMAT_APP_OCTET_STREAM;
    req.payload = payload;
    req.len = payload_length;

    if (strlen(path) >= sizeof(req.path)) {
        return -EINVAL;
    }
    strcpy(req.path, path);

    req.options[req.num_options].code = COAP_OPTION_BLOCK1;
    req.options[req.num_options].len = 4U;
    block_value[0] = (uint8_t)((raw >> 24) & 0xFFU);
    block_value[1] = (uint8_t)((raw >> 16) & 0xFFU);
    block_value[2] = (uint8_t)((raw >> 8) & 0xFFU);
    block_value[3] = (uint8_t)(raw & 0xFFU);
    memcpy(req.options[req.num_options].value, block_value, 4U);
    req.num_options++;

    if (first && total_size > 0U) {
        uint32_t size1 = (uint32_t)total_size;
        req.options[req.num_options].code = COAP_OPTION_SIZE1;
        req.options[req.num_options].len = 4U;
        req.options[req.num_options].value[0] = (uint8_t)((size1 >> 24) & 0xFFU);
        req.options[req.num_options].value[1] = (uint8_t)((size1 >> 16) & 0xFFU);
        req.options[req.num_options].value[2] = (uint8_t)((size1 >> 8) & 0xFFU);
        req.options[req.num_options].value[3] = (uint8_t)(size1 & 0xFFU);
        req.num_options++;
    }

    rc = coap_client_req(&peer_client, peer_socket, net_sad(&peer_client_address), &req, NULL);
    if (rc != 0) {
        return rc;
    }

    rc = k_sem_take(&peer_semaphore, K_SECONDS(10));
    if (rc != 0) {
        return -ETIMEDOUT;
    }

    return 0;
}

static uint8_t firmware_received[64];
static size_t firmware_received_length;

static void firmware_chunk_cb(const void *data, size_t length, void *user_data)
{
    (void)user_data;

    memcpy(firmware_received, data, length);
    firmware_received_length = length;
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_write_reaches_application)
{
    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    int64_t state = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.chunk = firmware_chunk_cb;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_received_length = 0U;
    memset(firmware_received, 0, sizeof(firmware_received));

    rc = peer_request(COAP_METHOD_PUT, "/5/0/0", SIRENA_LWM2M_CF_OPAQUE, payload, sizeof(payload),
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "write request failed: %d", rc);

    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    zassert_equal(firmware_received_length, sizeof(payload), "chunk length mismatch");
    zassert_mem_equal(firmware_received, payload, sizeof(payload), "chunk bytes mismatch");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADED, "state not downloaded");
}

#define PEER_FIRMWARE_BLOCK_SIZE 64U
#define PEER_FIRMWARE_SZX 2U

static uint8_t firmware_multi_received[256];
static size_t firmware_multi_length;
static size_t firmware_multi_total;

static int peer_block1_value(uint32_t block_num, bool more)
{
    return (int)((block_num << 4) | ((more ? 1U : 0U) << 3) | PEER_FIRMWARE_SZX);
}

static void firmware_multi_begin_cb(size_t total_size, void *user_data)
{
    (void)user_data;
    firmware_multi_total = total_size;
}

static void firmware_multi_chunk_cb(const void *data, size_t length, void *user_data)
{
    (void)user_data;
    memcpy(&firmware_multi_received[firmware_multi_length], data, length);
    firmware_multi_length += length;
}

static void firmware_test_fill_block(uint8_t *block, size_t offset)
{
    size_t i;

    for (i = 0U; i < PEER_FIRMWARE_BLOCK_SIZE; i++) {
        block[i] = (uint8_t)((i + offset) & 0xFFU);
    }
}

static void firmware_test_fill_blocks(uint8_t *block0, uint8_t *block1, uint8_t *expected,
                                     const void *tail, size_t tail_length)
{
    firmware_test_fill_block(block0, 0U);
    firmware_test_fill_block(block1, PEER_FIRMWARE_BLOCK_SIZE);
    memcpy(expected, block0, PEER_FIRMWARE_BLOCK_SIZE);
    memcpy(expected + PEER_FIRMWARE_BLOCK_SIZE, block1, PEER_FIRMWARE_BLOCK_SIZE);
    if (tail != NULL && tail_length != 0U) {
        memcpy(expected + 2U * PEER_FIRMWARE_BLOCK_SIZE, tail, tail_length);
    }
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_multi_block)
{
    uint8_t block0[PEER_FIRMWARE_BLOCK_SIZE];
    uint8_t block1[PEER_FIRMWARE_BLOCK_SIZE];
    uint8_t block2[] = {0x08, 0x09, 0x0A, 0x0B, 0x0C};
    uint8_t expected[2U * PEER_FIRMWARE_BLOCK_SIZE + sizeof(block2)];
    int64_t state = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.begin = firmware_multi_begin_cb;
    firmware_callbacks.chunk = firmware_multi_chunk_cb;
    firmware_callbacks.complete = NULL;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_multi_length = 0U;
    memset(firmware_multi_received, 0, sizeof(firmware_multi_received));
    firmware_multi_total = 0U;

    firmware_test_fill_blocks(block0, block1, expected, block2, sizeof(block2));

    rc = peer_request_block("/5/0/0", block0, sizeof(block0), 0U, true, sizeof(expected), true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block0 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "unexpected response code for block0");
    zassert_equal(peer_capture.block1, peer_block1_value(0U, true),
                  "the continue response must echo the block option");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADING, "state not downloading during transfer");

    rc = peer_request_block("/5/0/0", block1, sizeof(block1), 1U, true, sizeof(expected), false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block1 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "unexpected response code for block1");
    zassert_equal(peer_capture.block1, peer_block1_value(1U, true),
                  "the continue response must echo the block option");

    rc = peer_request_block("/5/0/0", block2, sizeof(block2), 2U, false, sizeof(expected), false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block2 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code for final block");
    zassert_equal(peer_capture.block1, peer_block1_value(2U, false),
                  "the final response must echo the block option");

    zassert_equal(firmware_multi_length, sizeof(expected), "reassembled length mismatch");
    zassert_mem_equal(firmware_multi_received, expected, sizeof(expected), "reassembled bytes mismatch");
    zassert_equal(firmware_multi_total, sizeof(expected), "begin total size mismatch");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADED, "state not downloaded");
}

static bool oversized_firmware_chunk_reached;

static void oversized_firmware_chunk_cb(const void *data, size_t length, void *user_data)
{
    (void)data;
    (void)length;
    (void)user_data;
    oversized_firmware_chunk_reached = true;
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_block_too_large)
{
    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    int64_t state = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.chunk = oversized_firmware_chunk_cb;

    oversized_firmware_chunk_reached = false;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_block("/5/0/0", payload, sizeof(payload), 0U, true, sizeof(payload), true,
                            128U);
    zassert_equal(rc, 0, "oversized block request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE,
                  "unexpected response code for oversized block");

    zassert_false(oversized_firmware_chunk_reached,
                  "an oversized block must not reach the application");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state must stay idle");
}

static size_t firmware_failure_fail_count;
static enum sirena_lwm2m_firmware_update_result firmware_failure_fail_result;
static size_t firmware_failure_complete_count;
static size_t firmware_failure_chunk_count;
static size_t firmware_failure_begin_count;

static void firmware_failure_begin_cb(size_t total_size, void *user_data)
{
    ARG_UNUSED(total_size);
    ARG_UNUSED(user_data);
    firmware_failure_begin_count++;
}

static void firmware_failure_chunk_cb(const void *data, size_t length, void *user_data)
{
    ARG_UNUSED(data);
    ARG_UNUSED(length);
    ARG_UNUSED(user_data);
    firmware_failure_chunk_count++;
}

static void firmware_failure_complete_cb(void *user_data)
{
    ARG_UNUSED(user_data);
    firmware_failure_complete_count++;
}

static void firmware_failure_fail_cb(enum sirena_lwm2m_firmware_update_result result, void *user_data)
{
    ARG_UNUSED(user_data);
    firmware_failure_fail_count++;
    firmware_failure_fail_result = result;
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_cap_exceeded_aborts)
{
    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    int64_t state = 0;
    int64_t result = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.begin = firmware_failure_begin_cb;
    firmware_callbacks.chunk = firmware_failure_chunk_cb;
    firmware_callbacks.complete = firmware_failure_complete_cb;
    firmware_callbacks.fail = firmware_failure_fail_cb;

    firmware_failure_fail_count = 0U;
    firmware_failure_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    firmware_failure_complete_count = 0U;
    firmware_failure_chunk_count = 0U;
    firmware_failure_begin_count = 0U;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request_block("/5/0/0", payload, sizeof(payload), 0U, true, 512U, true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "cap request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE,
                  "unexpected response code for oversized transfer");

    zassert_equal(firmware_failure_chunk_count, 0U, "no chunk may reach the application");
    zassert_equal(firmware_failure_complete_count, 0U, "transfer must not complete");
    zassert_equal(firmware_failure_fail_count, 1U, "application must be told the transfer failed");
    zassert_equal(firmware_failure_fail_result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE,
                  "wrong failure result");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state must be idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE, "result must be not enough space");
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_wrong_block_number_refused)
{
    uint8_t block0[PEER_FIRMWARE_BLOCK_SIZE];
    uint8_t block1[PEER_FIRMWARE_BLOCK_SIZE];
    int64_t state = 0;
    int64_t result = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.complete = firmware_failure_complete_cb;
    firmware_callbacks.fail = firmware_failure_fail_cb;

    firmware_failure_complete_count = 0U;
    firmware_failure_fail_count = 0U;
    firmware_failure_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_test_fill_block(block0, 0U);
    firmware_test_fill_block(block1, PEER_FIRMWARE_BLOCK_SIZE);

    rc = peer_request_block("/5/0/0", block0, sizeof(block0), 0U, true, 2U * PEER_FIRMWARE_BLOCK_SIZE, true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block0 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "unexpected response code for block0");

    rc = peer_request_block("/5/0/0", block1, sizeof(block1), 2U, true, 2U * PEER_FIRMWARE_BLOCK_SIZE, false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "wrong block request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                  "a wrong block number must be refused");

    zassert_equal(firmware_failure_complete_count, 0U, "transfer must not complete");
    zassert_equal(firmware_failure_fail_count, 0U, "the running transfer must not fail");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADING,
                  "the running transfer must stay in the downloading state");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE, "the result must stay none");

    rc = peer_request_block("/5/0/0", block1, sizeof(block1), 1U, true, 2U * PEER_FIRMWARE_BLOCK_SIZE, false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block1 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE,
                  "the transfer must continue after a wrong block number");
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_second_transfer_refused)
{
    uint8_t block0[PEER_FIRMWARE_BLOCK_SIZE];
    uint8_t block1[PEER_FIRMWARE_BLOCK_SIZE];
    uint8_t block2[] = {0x08, 0x09, 0x0A, 0x0B, 0x0C};
    uint8_t expected[2U * PEER_FIRMWARE_BLOCK_SIZE + sizeof(block2)];
    int64_t state = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.complete = firmware_failure_complete_cb;

    firmware_failure_complete_count = 0U;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_test_fill_blocks(block0, block1, expected, block2, sizeof(block2));

    rc = peer_request_block("/5/0/0", block0, sizeof(block0), 0U, true, sizeof(expected), true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block0 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "unexpected response code for block0");

    rc = peer_request_block("/5/0/0", block0, sizeof(block0), 0U, true, sizeof(expected), true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "second transfer request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST,
                  "a second transfer must be refused");

    rc = peer_request_block("/5/0/0", block1, sizeof(block1), 1U, true, sizeof(expected), false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block1 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "unexpected response code for block1");

    rc = peer_request_block("/5/0/0", block2, sizeof(block2), 2U, false, sizeof(expected), false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block2 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code for final block");

    zassert_equal(firmware_failure_complete_count, 1U, "complete must fire only for the running transfer");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_DOWNLOADED, "state not downloaded");
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_running_total_cap)
{
    uint8_t block[PEER_FIRMWARE_BLOCK_SIZE];
    int64_t state = 0;
    int64_t result = 0;
    size_t length;
    size_t b;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.begin = firmware_failure_begin_cb;
    firmware_callbacks.chunk = firmware_failure_chunk_cb;
    firmware_callbacks.complete = firmware_failure_complete_cb;
    firmware_callbacks.fail = firmware_failure_fail_cb;

    firmware_failure_fail_count = 0U;
    firmware_failure_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    firmware_failure_complete_count = 0U;
    firmware_failure_chunk_count = 0U;
    firmware_failure_begin_count = 0U;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_test_fill_block(block, 0U);

    for (b = 0U; b < 5U; b++) {
        rc = peer_request_block("/5/0/0", block, sizeof(block), b, true, 0U, false,
                                PEER_FIRMWARE_BLOCK_SIZE);
        zassert_equal(rc, 0, "block request failed: %d", rc);
        if (b == 4U) {
            zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE,
                          "cap crossing must be refused with 4.13");
        } else {
            zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE,
                          "expected continue for block %u", b);
        }
    }

    zassert_equal(firmware_failure_complete_count, 0U, "transfer must not complete");
    zassert_equal(firmware_failure_fail_count, 1U, "application must be told the transfer failed");
    zassert_equal(firmware_failure_fail_result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE,
                  "wrong failure result");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state must be idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE, "result must be not enough space");

    rc = peer_request_block("/5/0/0", block, sizeof(block), 0U, true, 2U * PEER_FIRMWARE_BLOCK_SIZE, true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "restart block request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "client must accept a new transfer");
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_truncated)
{
    uint8_t block0[PEER_FIRMWARE_BLOCK_SIZE];
    uint8_t block1[32];
    int64_t state = 0;
    int64_t result = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.fail = firmware_failure_fail_cb;
    firmware_callbacks.complete = firmware_failure_complete_cb;

    firmware_failure_fail_count = 0U;
    firmware_failure_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    firmware_failure_complete_count = 0U;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_test_fill_block(block0, 0U);

    rc = peer_request_block("/5/0/0", block0, sizeof(block0), 0U, true, 2U * PEER_FIRMWARE_BLOCK_SIZE, true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block0 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "unexpected response code for block0");

    rc = peer_request_block("/5/0/0", block1, sizeof(block1), 1U, false, 2U * PEER_FIRMWARE_BLOCK_SIZE, false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "final block request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_BAD_REQUEST, "truncated transfer must be 4.00");

    zassert_equal(firmware_failure_complete_count, 0U, "transfer must not complete");
    zassert_equal(firmware_failure_fail_count, 1U, "application must be told the transfer failed");
    zassert_equal(firmware_failure_fail_result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE,
                  "wrong failure result");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state must be idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE, "result must be invalid package");

    rc = peer_request_block("/5/0/0", block0, sizeof(block0), 0U, true, sizeof(block0), true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "restart request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "client must accept a new transfer");
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_plain_write_during_transfer)
{
    uint8_t block0[PEER_FIRMWARE_BLOCK_SIZE];
    uint8_t block1[PEER_FIRMWARE_BLOCK_SIZE];
    uint8_t tail[] = {0x08, 0x09, 0x0A};
    uint8_t payload[] = {0xAA, 0xBB};
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.complete = firmware_failure_complete_cb;

    firmware_failure_complete_count = 0U;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_test_fill_block(block0, 0U);
    firmware_test_fill_block(block1, PEER_FIRMWARE_BLOCK_SIZE);

    rc = peer_request_block("/5/0/0", block0, sizeof(block0), 0U, true, 2U * PEER_FIRMWARE_BLOCK_SIZE + sizeof(tail), true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block0 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "unexpected response code for block0");

    rc = peer_request(COAP_METHOD_PUT, "/5/0/0", SIRENA_LWM2M_CF_OPAQUE, payload, sizeof(payload),
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "plain write request failed: %d", rc);
    zassert_not_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "plain write must be refused");

    rc = peer_request_block("/5/0/0", block1, sizeof(block1), 1U, true, 2U * PEER_FIRMWARE_BLOCK_SIZE + sizeof(tail), false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block1 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "running transfer must continue");

    rc = peer_request_block("/5/0/0", tail, sizeof(tail), 2U, false, 2U * PEER_FIRMWARE_BLOCK_SIZE + sizeof(tail), false,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "final block request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "running transfer must complete");
    zassert_equal(firmware_failure_complete_count, 1U, "complete must fire once");
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_empty_write_resets)
{
    uint8_t block[PEER_FIRMWARE_BLOCK_SIZE];
    int64_t state = 0;
    int64_t result = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.fail = firmware_failure_fail_cb;

    firmware_failure_fail_count = 0U;
    firmware_failure_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_test_fill_block(block, 0U);

    rc = peer_request_block("/5/0/0", block, sizeof(block), 0U, true, 512U, true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "cap request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_REQUEST_TOO_LARGE,
                  "expected cap refusal");

    rc = peer_request(COAP_METHOD_PUT, "/5/0/0", SIRENA_LWM2M_CF_OPAQUE, NULL, 0U,
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "empty write request failed: %d", rc);

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state must be idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE, "result must be none");

    rc = peer_request_block("/5/0/0", block, sizeof(block), 0U, true, sizeof(block), true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "post-empty block request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "client must accept a transfer after empty write");
}

ZTEST(sirena_lwm2m_protocol, test_firmware_package_empty_write_during_transfer)
{
    uint8_t block[PEER_FIRMWARE_BLOCK_SIZE];
    int64_t state = 0;
    int64_t result = 0;
    size_t length;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.fail = firmware_failure_fail_cb;
    firmware_callbacks.complete = firmware_failure_complete_cb;

    firmware_failure_fail_count = 0U;
    firmware_failure_fail_result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
    firmware_failure_complete_count = 0U;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    firmware_test_fill_block(block, 0U);

    rc = peer_request_block("/5/0/0", block, sizeof(block), 0U, true, 2U * PEER_FIRMWARE_BLOCK_SIZE, true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "block0 request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE, "unexpected response code for block0");

    rc = peer_request(COAP_METHOD_PUT, "/5/0/0", SIRENA_LWM2M_CF_OPAQUE, NULL, 0U,
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "empty write request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code for empty write");

    zassert_equal(firmware_failure_fail_count, 1U, "the application must be told the transfer was abandoned");
    zassert_equal(firmware_failure_fail_result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE,
                  "wrong failure result");
    zassert_equal(firmware_failure_complete_count, 0U, "the abandoned transfer must not complete");

    length = sizeof(state);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, &state, &length);
    zassert_equal(rc, 0, "state read failed");
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state must be idle");

    length = sizeof(result);
    rc = sirena_lwm2m_get(5U, 0U, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, &result, &length);
    zassert_equal(rc, 0, "result read failed");
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE,
                  "the abandoned transfer must leave the invalid package result");

    rc = peer_request_block("/5/0/0", block, sizeof(block), 0U, true, sizeof(block), true,
                            PEER_FIRMWARE_BLOCK_SIZE);
    zassert_equal(rc, 0, "post-empty block request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTINUE,
                  "the client must accept a transfer after an empty write during a transfer");
}

static int peer_firmware_install_calls;

static bool peer_firmware_install_cb(const char *name, const char *version, void *user_data)
{
    (void)name;
    (void)version;
    (void)user_data;
    peer_firmware_install_calls++;
    return true;
}

ZTEST(sirena_lwm2m_protocol, test_firmware_update_execute_through_peer)
{
    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    int64_t state = 0;
    int64_t result = 0;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.install = peer_firmware_install_cb;
    peer_firmware_install_calls = 0;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_PUT, "/5/0/0", SIRENA_LWM2M_CF_OPAQUE, payload, sizeof(payload),
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "write request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");

    rc = peer_request(COAP_METHOD_POST, "/5/0/2", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "execute request failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED, "unexpected response code");
    zassert_equal(peer_firmware_install_calls, 1, "install not invoked");

    rc = peer_request(COAP_METHOD_GET, "/5/0/3", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "state read failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    state = peer_decode_integer(SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, NULL);
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_UPDATING, "state mismatch");

    rc = sirena_lwm2m_firmware_update_report_result(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE);
    zassert_equal(rc, 0, "report failed: %d", rc);

    rc = peer_request(COAP_METHOD_GET, "/5/0/3", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "state read failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    state = peer_decode_integer(SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, NULL);
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state mismatch");

    rc = peer_request(COAP_METHOD_GET, "/5/0/5", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "result read failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    result = peer_decode_integer(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, NULL);
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE, "result mismatch");
}

static bool peer_firmware_refuse_install_cb(const char *name, const char *version, void *user_data)
{
    (void)name;
    (void)version;
    (void)user_data;
    peer_firmware_install_calls++;
    return false;
}

ZTEST(sirena_lwm2m_protocol, test_firmware_update_refused_through_peer)
{
    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    int64_t state = 0;
    int64_t result = 0;
    int rc;

    memset(&firmware_callbacks, 0, sizeof(firmware_callbacks));
    firmware_callbacks.install = peer_firmware_refuse_install_cb;
    peer_firmware_install_calls = 0;

    rc = sirena_lwm2m_firmware_update_register(&firmware_callbacks, NULL);
    zassert_equal(rc, 0, "register failed");

    rc = peer_register();
    zassert_equal(rc, 0, "registration failed");

    rc = peer_request(COAP_METHOD_PUT, "/5/0/0", SIRENA_LWM2M_CF_OPAQUE, payload, sizeof(payload),
                      NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "write request failed: %d", rc);

    rc = peer_request(COAP_METHOD_POST, "/5/0/2", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "execute request failed: %d", rc);
    zassert_equal(peer_firmware_install_calls, 1, "install not invoked");

    rc = peer_request(COAP_METHOD_GET, "/5/0/3", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "state read failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    state = peer_decode_integer(SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE, NULL);
    zassert_equal(state, SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_IDLE, "state mismatch");

    rc = peer_request(COAP_METHOD_GET, "/5/0/5", 0U, NULL, 0U, NULL, 0U, -1, NULL);
    zassert_equal(rc, 0, "result read failed: %d", rc);
    zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT, "unexpected response code");
    result = peer_decode_integer(SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_RESOURCE, NULL);
    zassert_equal(result, SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_SUPPORTED, "result mismatch");
}
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
ZTEST(sirena_lwm2m_protocol, test_server_initiated_bootstrap_is_refused)
{
	int rc;

	rc = peer_register();
	zassert_equal(rc, 0, "registration failed");

	rc = peer_request(COAP_METHOD_POST, "/bs", 0U, NULL, 0U, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "bootstrap request failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_IMPLEMENTED,
		      "unexpected response code");
}
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TEST_BOOTSTRAP_RETRY)
ZTEST(sirena_lwm2m_protocol, test_bootstrap_retries_a_failed_attempt)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = server_uri,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 1U,
		.lifetime = PEER_LIFETIME,
		.binding = "U",
	};
	struct sirena_lwm2m_bootstrap_result result;
	int rc;

	rc = sirena_lwm2m_provision_instance(&provisioning, 0U, true);
	zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

	rc = sirena_lwm2m_coap_set_endpoint_name(PEER_ENDPOINT_NAME);
	zassert_equal(rc, 0, "endpoint name rejected: %d", rc);

	peer_bootstrap_silent = true;
	peer_bootstrap_count = 0U;
	peer_bootstrap_token_length = 0U;

	rc = sirena_lwm2m_bootstrap(&result);
	zassert_equal(rc, -ETIMEDOUT, "the exhausted retries must be reported");
	zassert_true(peer_bootstrap_count >= CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_COUNT,
		     "the client did not retry the failed attempt");
	zassert_true(peer_bootstrap_count <= CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_COUNT + 1U,
		     "the client retried more often than the bound allows");

	peer_bootstrap_silent = false;
}
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
ZTEST(sirena_lwm2m_protocol, test_a_restored_account_registers_without_a_bootstrap)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = server_uri,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 7U,
		.lifetime = PEER_LIFETIME,
		.binding = "U",
	};
	int rc;

	rc = sirena_lwm2m_provision_instance(&provisioning, 1U, false);
	zassert_equal(rc, 0, "the restored account provisioning failed: %d", rc);

	rc = peer_register();
	zassert_equal(rc, 0, "registration failed: %d", rc);

	zassert_not_null(strstr(peer_register_payload, "</1/1>"),
			 "the registration does not carry the restored account: %s",
			 peer_register_payload);
}
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
static struct sirena_lwm2m_bootstrap_result bootstrap_result;
static struct sirena_lwm2m_bootstrap_result second_result;
static int bootstrap_rc;
K_THREAD_STACK_DEFINE(bootstrap_stack, 2048);

static void bootstrap_thread(void *first, void *second, void *third)
{
	(void)first;
	(void)second;
	(void)third;

	bootstrap_rc = sirena_lwm2m_bootstrap(&bootstrap_result);
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TEST_BOOTSTRAP_FULL)
ZTEST(sirena_lwm2m_protocol, test_bootstrap_receives_an_account_and_registers_with_it)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = server_uri,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 1U,
		.lifetime = PEER_LIFETIME,
		.binding = "U",
	};
	struct k_thread bootstrap_worker;
	char payload[512];
	int written;
	int rc;

	rc = sirena_lwm2m_provision_instance(&provisioning, 0U, true);
	zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

	rc = sirena_lwm2m_coap_set_endpoint_name(PEER_ENDPOINT_NAME);
	zassert_equal(rc, 0, "endpoint name rejected: %d", rc);

	peer_bootstrap_received = false;
	peer_bootstrap_silent = false;
	peer_bootstrap_count = 0U;
	peer_bootstrap_token_length = 0U;
	peer_bootstrap_lifetime = PEER_LIFETIME;
	peer_bootstrap_query[0] = '\0';
	peer_register_payload_length = 0U;
	k_sem_reset(&peer_bootstrap_semaphore);

	bootstrap_rc = -EINPROGRESS;
	k_thread_create(&bootstrap_worker, bootstrap_stack, 2048, bootstrap_thread, NULL, NULL, NULL,
			K_PRIO_PREEMPT(4), 0, K_NO_WAIT);

	rc = k_sem_take(&peer_bootstrap_semaphore, K_SECONDS(10));
	zassert_equal(rc, 0, "the peer received no bootstrap request");
	zassert_true(peer_bootstrap_received, "the peer received no bootstrap request");
	zassert_not_null(strstr(peer_bootstrap_query, "ep=sirena-protocol-test"),
			 "the bootstrap request names no endpoint: %s", peer_bootstrap_query);
	zassert_not_null(strstr(peer_bootstrap_query, "pct="),
			 "the bootstrap request states no content format: %s", peer_bootstrap_query);

	rc = sirena_lwm2m_bootstrap(&second_result);
	zassert_equal(rc, -EALREADY, "a second bootstrap was not refused");

	written = snprintf(payload, sizeof(payload),
			   "[{\"bn\":\"/0/1/\",\"n\":\"0\",\"v\":\"%s\"},"
			   "{\"bn\":\"/0/1/\",\"n\":\"2\",\"v\":3},"
			   "{\"bn\":\"/0/1/\",\"n\":\"17\",\"v\":1},"
			   "{\"bn\":\"/1/1/\",\"n\":\"0\",\"v\":1},"
			   "{\"bn\":\"/1/1/\",\"n\":\"1\",\"v\":%u}]",
			   server_uri, peer_bootstrap_lifetime);
	zassert_true(written > 0 && written < (int)sizeof(payload), "the payload build failed");

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_PUT, "/0/1",
			     SIRENA_LWM2M_CF_SENML_JSON, payload, (size_t)written, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap write failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
		      "unexpected bootstrap write answer: %d", peer_capture.code);

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_POST, "/", 0U, NULL,
			     0U, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap finish failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
		      "unexpected bootstrap finish answer: %d", peer_capture.code);

	rc = k_thread_join(&bootstrap_worker, K_SECONDS(20));
	zassert_equal(rc, 0, "the bootstrap did not finish");

	zassert_equal(bootstrap_rc, 0, "the bootstrap failed: %d", bootstrap_rc);
	zassert_equal(bootstrap_result.security_instance, 1U, "unexpected security instance");
	zassert_equal(bootstrap_result.server_instance, 1U, "unexpected server instance");
	zassert_equal(bootstrap_result.skipped, 1U, "unexpected skipped resource count");

	zassert_true(peer_registered, "the peer received no registration");
	zassert_not_null(strstr(peer_register_payload, "</1/1>"),
			 "the registration does not carry the management account: %s",
			 peer_register_payload);
}
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TEST_BOOTSTRAP_FULL)
ZTEST(sirena_lwm2m_protocol, test_the_bootstrap_account_survives_until_the_application_erases_it)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = server_uri,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 1U,
		.lifetime = PEER_LIFETIME,
		.binding = "U",
	};
	struct sirena_lwm2m_bootstrap_result result;
	struct k_thread bootstrap_worker;
	char payload[512];
	uint8_t material[16];
	size_t length;
	int written;
	int rc;

	rc = sirena_lwm2m_provision_instance(&provisioning, 0U, true);
	zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

	written = snprintf(payload, sizeof(payload),
			   "[{\"bn\":\"/0/1/\",\"n\":\"0\",\"v\":\"%s\"},"
			   "{\"bn\":\"/0/1/\",\"n\":\"2\",\"v\":3},"
			   "{\"bn\":\"/1/1/\",\"n\":\"0\",\"v\":1},"
			   "{\"bn\":\"/1/1/\",\"n\":\"1\",\"v\":%u}]",
			   server_uri, PEER_LIFETIME);
	zassert_true(written > 0 && written < (int)sizeof(payload), "the payload build failed");

	bootstrap_rc = -EINPROGRESS;
	k_thread_create(&bootstrap_worker, bootstrap_stack, 2048, bootstrap_thread, NULL, NULL, NULL,
			K_PRIO_PREEMPT(4), 0, K_NO_WAIT);

	rc = k_sem_take(&peer_bootstrap_semaphore, K_SECONDS(10));
	zassert_equal(rc, 0, "the peer received no bootstrap request");

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_PUT, "/0/1",
			     SIRENA_LWM2M_CF_SENML_JSON, payload, (size_t)written, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap write failed: %d", rc);

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_POST, "/", 0U, NULL,
			     0U, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap finish failed: %d", rc);

	rc = k_thread_join(&bootstrap_worker, K_SECONDS(20));
	zassert_equal(rc, 0, "the bootstrap did not finish");
	zassert_equal(bootstrap_rc, 0, "the bootstrap failed: %d", bootstrap_rc);

	{
		char uri[64];

		length = sizeof(uri);
		rc = sirena_lwm2m_get_string(PEER_SECURITY_OBJECT_ID, 0U, 0U, uri, &length);
		zassert_equal(rc, 0, "the uri of the bootstrap account could not be read");
		zassert_true(length > 0U, "the module erased the bootstrap account on its own");
	}

	rc = sirena_lwm2m_erase_account(0U);
	zassert_equal(rc, 0, "the account erase failed: %d", rc);

	length = sizeof(material);
	rc = sirena_lwm2m_get_opaque(PEER_SECURITY_OBJECT_ID, 0U, 3U, material, &length);
	zassert_equal(rc, 0, "the identity of the bootstrap account could not be read");
	zassert_equal(length, 0U, "the erase left the credential material in place");
}
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TEST_BOOTSTRAP_FULL)
ZTEST(sirena_lwm2m_protocol, test_bootstrap_answers_every_step_of_the_sequence)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = server_uri,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 1U,
		.lifetime = PEER_LIFETIME,
		.binding = "U",
	};
	struct k_thread bootstrap_worker;
	uint16_t accepted[1];
	char payload[512];
	int written;
	int rc;

	rc = sirena_lwm2m_provision_instance(&provisioning, 0U, true);
	zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

	rc = sirena_lwm2m_coap_set_endpoint_name(PEER_ENDPOINT_NAME);
	zassert_equal(rc, 0, "endpoint name rejected: %d", rc);

	written = snprintf(payload, sizeof(payload),
			   "[{\"bn\":\"/0/1/\",\"n\":\"0\",\"v\":\"%s\"},"
			   "{\"bn\":\"/0/1/\",\"n\":\"2\",\"v\":3},"
			   "{\"bn\":\"/1/1/\",\"n\":\"0\",\"v\":1},"
			   "{\"bn\":\"/1/1/\",\"n\":\"1\",\"v\":%u}]",
			   server_uri, PEER_LIFETIME);
	zassert_true(written > 0 && written < (int)sizeof(payload), "the payload build failed");

	peer_bootstrap_received = false;
	peer_bootstrap_query[0] = '\0';
	k_sem_reset(&peer_bootstrap_semaphore);

	bootstrap_rc = -EINPROGRESS;
	k_thread_create(&bootstrap_worker, bootstrap_stack, 2048, bootstrap_thread, NULL, NULL, NULL,
			K_PRIO_PREEMPT(4), 0, K_NO_WAIT);

	rc = k_sem_take(&peer_bootstrap_semaphore, K_SECONDS(10));
	zassert_equal(rc, 0, "the peer received no bootstrap request");

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_DELETE, "/0", 0U,
			     NULL, 0U, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap delete failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_DELETED,
		      "unexpected bootstrap delete answer: %d", peer_capture.code);

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_DELETE, "/0/0", 0U,
			     NULL, 0U, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap account delete failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_ALLOWED,
		      "unexpected bootstrap account delete answer: %d", peer_capture.code);

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_PUT, "/0/1",
			     SIRENA_LWM2M_CF_SENML_JSON, payload, (size_t)written, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap write failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
		      "unexpected bootstrap write answer: %d", peer_capture.code);

	accepted[0] = COAP_CONTENT_FORMAT_APP_LINK_FORMAT;
	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_GET, "/3/0", 0U, NULL,
			     0U, accepted, 1U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap discover failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT,
		      "unexpected bootstrap discover answer: %d", peer_capture.code);
	zassert_true(peer_capture.payload_length > 0U, "the discover carries no payload");
	zassert_equal(peer_capture.content_format, COAP_CONTENT_FORMAT_APP_LINK_FORMAT,
		      "unexpected discover content format");

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_GET, "/", 0U, NULL,
			     0U, accepted, 1U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap discover failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CONTENT,
		      "unexpected bootstrap discover answer: %d", peer_capture.code);
	zassert_true(peer_capture.payload_length > 0U, "the discover carries no payload");

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_GET, "/9/9", 0U, NULL,
			     0U, accepted, 1U, -1, NULL);
	zassert_equal(rc, 0, "the unknown discover failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_NOT_FOUND,
		      "unexpected unknown discover answer: %d", peer_capture.code);

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_POST, "/", 0U, NULL,
			     0U, NULL, 0U, -1, NULL);
	zassert_equal(rc, 0, "the bootstrap finish failed: %d", rc);
	zassert_equal(peer_capture.code, COAP_RESPONSE_CODE_CHANGED,
		      "unexpected bootstrap finish answer: %d", peer_capture.code);

	rc = k_thread_join(&bootstrap_worker, K_SECONDS(20));
	zassert_equal(rc, 0, "the bootstrap did not finish");

	zassert_equal(bootstrap_rc, 0, "the bootstrap failed: %d", bootstrap_rc);
	zassert_equal(bootstrap_result.security_instance, 1U, "unexpected security instance");
	zassert_equal(bootstrap_result.server_instance, 1U, "unexpected server instance");
}
#endif


#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TEST_BOOTSTRAP_ROTATION)
static int peer_bootstrap_round(struct sirena_lwm2m_bootstrap_result *result, uint32_t lifetime)
{
	char payload[512];
	struct k_thread worker;
	int written;
	int rc;

	written = snprintf(payload, sizeof(payload),
			   "[{\"bn\":\"/0/1/\",\"n\":\"0\",\"v\":\"%s\"},"
			   "{\"bn\":\"/0/1/\",\"n\":\"2\",\"v\":3},"
			   "{\"bn\":\"/1/1/\",\"n\":\"0\",\"v\":1},"
			   "{\"bn\":\"/1/1/\",\"n\":\"1\",\"v\":%u}]",
			   server_uri, lifetime);
	if (written <= 0 || (size_t)written >= sizeof(payload)) {
		return -EINVAL;
	}

	bootstrap_rc = -EINPROGRESS;
	k_thread_create(&worker, bootstrap_stack, 2048, bootstrap_thread, NULL, NULL, NULL,
			K_PRIO_PREEMPT(4), 0, K_NO_WAIT);

	rc = k_sem_take(&peer_bootstrap_semaphore, K_SECONDS(10));
	if (rc != 0) {
		return rc;
	}

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_PUT, "/0/1",
			     SIRENA_LWM2M_CF_SENML_JSON, payload, (size_t)written, NULL, 0U, -1, NULL);
	if (rc != 0) {
		return rc;
	}

	rc = peer_request_at(net_sad(&peer_bootstrap_client_address), COAP_METHOD_POST, "/", 0U, NULL,
			     0U, NULL, 0U, -1, NULL);
	if (rc != 0) {
		return rc;
	}

	rc = k_thread_join(&worker, K_SECONDS(20));
	if (rc != 0) {
		return rc;
	}

	if (result != NULL) {
		*result = bootstrap_result;
	}

	return bootstrap_rc;
}

ZTEST(sirena_lwm2m_protocol, test_a_device_that_bootstraps_again_replaces_its_management_account)
{
	struct sirena_lwm2m_provisioning bootstrap_account = {
		.server_uri = server_uri,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 1U,
		.lifetime = PEER_LIFETIME,
		.binding = "U",
	};
	struct sirena_lwm2m_provisioning second_bootstrap_account = {
		.server_uri = server_uri,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 2U,
		.lifetime = PEER_LIFETIME,
		.binding = "U",
	};
	struct sirena_lwm2m_bootstrap_result result;
	int64_t lifetime = 0;
	int rc;

	rc = sirena_lwm2m_provision_instance(&bootstrap_account, 0U, true);
	zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

	rc = sirena_lwm2m_coap_set_endpoint_name(PEER_ENDPOINT_NAME);
	zassert_equal(rc, 0, "endpoint name rejected: %d", rc);

	rc = peer_bootstrap_round(&result, PEER_LIFETIME);
	zassert_equal(rc, 0, "the first bootstrap failed: %d", rc);

	rc = sirena_lwm2m_erase_account(0U);
	zassert_equal(rc, 0, "the account erase failed: %d", rc);

	rc = sirena_lwm2m_provision_instance(&second_bootstrap_account, 2U, true);
	zassert_equal(rc, 0, "the second bootstrap account provisioning failed: %d", rc);

	peer_bootstrap_lifetime = PEER_LIFETIME_UPDATED;

	rc = peer_bootstrap_round(&result, PEER_LIFETIME_UPDATED);
	zassert_equal(rc, 0, "the second bootstrap failed: %d", rc);
	zassert_equal(result.security_instance, 1U, "unexpected security instance");
	zassert_equal(result.server_instance, 1U, "unexpected server instance");

	rc = sirena_lwm2m_get_integer(PEER_SERVER_OBJECT_ID, 1U, 1U, &lifetime);
	zassert_equal(rc, 0, "the lifetime of the management account could not be read");
	zassert_equal(lifetime, PEER_LIFETIME_UPDATED,
		      "the second bootstrap did not replace the management account");

	rc = sirena_lwm2m_transport_register();
	zassert_equal(rc, 0, "the registration failed: %d", rc);
	zassert_true(peer_registered, "the peer received no registration");
	zassert_not_null(strstr(peer_registration_query, "lt=600"),
			 "the registration does not carry the replaced account: %s",
			 peer_registration_query);
}
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TEST_BOOTSTRAP_TIMEOUT)
ZTEST(sirena_lwm2m_protocol, test_bootstrap_step_timeout_is_bounded)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = server_uri,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 1U,
		.lifetime = PEER_LIFETIME,
		.binding = "U",
	};
	struct k_thread bootstrap_worker;
	int rc;

	rc = sirena_lwm2m_provision_instance(&provisioning, 0U, true);
	zassert_equal(rc, 0, "the bootstrap account provisioning failed: %d", rc);

	rc = sirena_lwm2m_coap_set_endpoint_name(PEER_ENDPOINT_NAME);
	zassert_equal(rc, 0, "endpoint name rejected: %d", rc);

	peer_bootstrap_received = false;
	k_sem_reset(&peer_bootstrap_semaphore);

	bootstrap_rc = -EINPROGRESS;
	k_thread_create(&bootstrap_worker, bootstrap_stack, 2048, bootstrap_thread, NULL, NULL, NULL,
			K_PRIO_PREEMPT(4), 0, K_NO_WAIT);

	rc = k_sem_take(&peer_bootstrap_semaphore, K_SECONDS(10));
	zassert_equal(rc, 0, "the peer received no bootstrap request");

	rc = k_thread_join(&bootstrap_worker, K_SECONDS(20));
	zassert_equal(rc, 0, "the bootstrap did not finish");
	zassert_equal(bootstrap_rc, -ETIMEDOUT, "the step timeout was not reported");
}
#endif
#endif
