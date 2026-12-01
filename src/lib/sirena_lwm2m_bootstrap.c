#include <sirena/lwm2m/bootstrap.h>
#include "sirena_lwm2m_uri.h"
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/codec.h>
#include <zephyr/kernel.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>

#define SIRENA_LWM2M_SECURITY_OBJECT_ID 0U
#define SIRENA_LWM2M_SERVER_OBJECT_ID 1U
#define SIRENA_LWM2M_SECURITY_URI_RESOURCE 0U
#define SIRENA_LWM2M_SECURITY_BOOTSTRAP_RESOURCE 1U

static bool bootstrap_session_active;
static size_t bootstrap_skipped;

bool sirena_lwm2m_bootstrap_session_active(void)
{
    return bootstrap_session_active;
}

static int find_bootstrap_account(uint16_t *security_instance)
{
    size_t i;

    for (i = 0U; i < CONFIG_SIRENA_LWM2M_SECURITY_INSTANCES; ++i) {
        bool bootstrap = false;
        int rc;

        rc = sirena_lwm2m_get_boolean(SIRENA_LWM2M_SECURITY_OBJECT_ID, (uint16_t)i,
                                      SIRENA_LWM2M_SECURITY_BOOTSTRAP_RESOURCE, &bootstrap);
        if (rc != 0) {
            continue;
        }

        if (bootstrap) {
            *security_instance = (uint16_t)i;
            return 0;
        }
    }

    return -ENOENT;
}

int sirena_lwm2m_bootstrap_apply_write(uint16_t object_id, uint16_t instance_id,
                                      const void *payload, size_t payload_length,
                                      uint16_t content_format, size_t *skipped)
{
    (void)object_id;
    (void)instance_id;
    (void)payload;
    (void)payload_length;
    (void)content_format;
    if (skipped != NULL) {
        *skipped = 0U;
    }

    return -ENOTSUP;
}

int sirena_lwm2m_bootstrap_session(struct sirena_lwm2m_bootstrap_result *result)
{
    uint16_t bootstrap_security = 0U;
    uint16_t management_security = 0U;
    uint16_t management_server = 0U;
    char path[CONFIG_SIRENA_LWM2M_LOCATION_PATH_MAX + 1U];
    enum sirena_lwm2m_uri_scheme scheme;
    char server_uri[CONFIG_SIRENA_LWM2M_SERVER_URI_MAX + 1U];
    size_t uri_length = sizeof(server_uri);
    struct net_sockaddr_storage storage;
    int rc;

    if (result == NULL) {
        return -EINVAL;
    }

    result->status = SIRENA_LWM2M_STATUS_INTERNAL_ERROR;
    result->security_instance = 0U;
    result->server_instance = 0U;
    result->skipped = 0U;

    rc = find_bootstrap_account(&bootstrap_security);
    if (rc != 0) {
        return rc;
    }

    rc = sirena_lwm2m_get_string(SIRENA_LWM2M_SECURITY_OBJECT_ID, bootstrap_security,
                                 SIRENA_LWM2M_SECURITY_URI_RESOURCE, server_uri, &uri_length);
    if (rc != 0) {
        return rc;
    }

    rc = sirena_lwm2m_uri_scheme(server_uri, &scheme);
    if (rc != 0) {
        return rc;
    }

    rc = sirena_lwm2m_uri_server_address_for(bootstrap_security, &storage, scheme);
    if (rc != 0) {
        return rc;
    }

    snprintf(path, sizeof(path), "/bs?ep=%s&pct=%d",
             sirena_lwm2m_transport_endpoint_name(),
             CONFIG_SIRENA_LWM2M_PREFERRED_CONTENT_FORMAT);

    (void)path;
    (void)storage;

    bootstrap_session_active = true;
    bootstrap_skipped = 0U;

    bootstrap_session_active = false;

    rc = sirena_lwm2m_objects_select_management_account(&management_security, &management_server);
    if (rc != 0) {
        return rc;
    }

    result->status = SIRENA_LWM2M_STATUS_CHANGED;
    result->security_instance = management_security;
    result->server_instance = management_server;
    result->skipped = bootstrap_skipped;

    return 0;
}

int sirena_lwm2m_bootstrap(struct sirena_lwm2m_bootstrap_result *result)
{
    if (result == NULL) {
        return -EINVAL;
    }

    return sirena_lwm2m_transport_bootstrap(result);
}
