#include <sirena/lwm2m/bootstrap.h>
#include <sirena/lwm2m/codec.h>
#include "sirena_lwm2m_bindings.h"
#include "sirena_lwm2m_bootstrap.h"
#include "sirena_lwm2m_uri.h"
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/protocol.h>
#include <sirena/lwm2m/transport.h>
#include <zephyr/kernel.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define SIRENA_LWM2M_SECURITY_OBJECT_ID 0U
#define SIRENA_LWM2M_SECURITY_URI_RESOURCE 0U
#define SIRENA_LWM2M_SECURITY_BOOTSTRAP_RESOURCE 1U
#define SIRENA_LWM2M_BOOTSTRAP_PATH "/bs"
#define SIRENA_LWM2M_BOOTSTRAP_PATH_MAX (CONFIG_SIRENA_LWM2M_ENDPOINT_NAME_MAX + 32U)

static K_MUTEX_DEFINE(bootstrap_lock);
static bool bootstrap_claimed;
static bool bootstrap_session_active;
static bool bootstrap_step_applied;
static bool bootstrap_finished;
static int bootstrap_step_error;
static size_t bootstrap_skipped;

static int bootstrap_claim(void)
{
    int rc = 0;

    k_mutex_lock(&bootstrap_lock, K_FOREVER);
    if (bootstrap_claimed) {
        rc = -EALREADY;
    } else {
        bootstrap_claimed = true;
    }
    k_mutex_unlock(&bootstrap_lock);

    return rc;
}

static void bootstrap_release(void)
{
    k_mutex_lock(&bootstrap_lock, K_FOREVER);
    bootstrap_claimed = false;
    k_mutex_unlock(&bootstrap_lock);
}

bool sirena_lwm2m_bootstrap_session_active(void)
{
    return bootstrap_session_active;
}

bool sirena_lwm2m_bootstrap_step_applied(void)
{
    return bootstrap_step_applied;
}

bool sirena_lwm2m_bootstrap_sequence_done(void)
{
    return bootstrap_finished || bootstrap_step_error != 0;
}

void sirena_lwm2m_bootstrap_finish(void)
{
    bootstrap_finished = true;
}

int sirena_lwm2m_bootstrap_apply_delete(uint16_t object_id, uint16_t instance_id, bool object_scope)
{
    if (object_scope) {
        return sirena_lwm2m_bootstrap_delete_object(object_id);
    }

    return sirena_lwm2m_bootstrap_delete(object_id, instance_id);
}

static bool bootstrap_retryable(int rc)
{
    return rc == -ETIMEDOUT || rc == -EIO || rc == -ECONNRESET;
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
                                       uint16_t resource_id, bool has_resource,
                                       uint16_t content_format, const void *payload,
                                       size_t payload_length, size_t *skipped)
{
    size_t count = 0U;
    int rc;

    rc = sirena_lwm2m_protocol_bootstrap_write(object_id, instance_id, resource_id,
                                               has_resource, content_format, payload,
                                               payload_length, &count);
    if (rc != 0) {
        bootstrap_step_error = rc;
        bootstrap_step_applied = true;
        return rc;
    }

    bootstrap_skipped += count;
    bootstrap_step_applied = true;

    if (skipped != NULL) {
        *skipped = count;
    }

    return 0;
}

static int bootstrap_exchange(const struct net_sockaddr_storage *address, const char *path,
                              enum sirena_lwm2m_uri_scheme scheme, uint16_t security_instance)
{
    switch (scheme) {
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP)
    case SIRENA_LWM2M_URI_SCHEME_COAP:
        return sirena_lwm2m_coap_bootstrap(address, path, security_instance);
#endif
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS)
    case SIRENA_LWM2M_URI_SCHEME_COAPS:
        return sirena_lwm2m_dtls_bootstrap(address, path, security_instance);
#endif
    default:
        (void)address;
        (void)path;
        (void)security_instance;

        return -ENOTSUP;
    }
}

int sirena_lwm2m_bootstrap_session(struct sirena_lwm2m_bootstrap_result *result)
{
    uint16_t bootstrap_security = 0U;
    uint16_t management_security = 0U;
    uint16_t management_server = 0U;
    uint16_t previous_security = 0U;
    uint16_t previous_server = 0U;
    enum sirena_lwm2m_uri_scheme scheme;
    char path[SIRENA_LWM2M_BOOTSTRAP_PATH_MAX];
    char server_uri[CONFIG_SIRENA_LWM2M_SERVER_URI_MAX + 1U];
    struct net_sockaddr_storage storage;
    size_t uri_length = sizeof(server_uri);
    uint32_t attempt = 0U;
    int written;
    int rc;

    if (result == NULL) {
        return -EINVAL;
    }

    if (bootstrap_session_active) {
        return -EALREADY;
    }

    result->status = SIRENA_LWM2M_STATUS_INTERNAL_ERROR;
    result->security_instance = 0U;
    result->server_instance = 0U;
    result->skipped = 0U;

    previous_security = sirena_lwm2m_objects_active_security_instance();
    previous_server = sirena_lwm2m_objects_active_server_instance();

    rc = find_bootstrap_account(&bootstrap_security);
    if (rc != 0) {
        goto out;
    }

    (void)sirena_lwm2m_objects_set_active_account(bootstrap_security, previous_server);

    rc = sirena_lwm2m_get_string(SIRENA_LWM2M_SECURITY_OBJECT_ID, bootstrap_security,
                                 SIRENA_LWM2M_SECURITY_URI_RESOURCE, server_uri, &uri_length);
    if (rc != 0) {
        goto out;
    }

    rc = sirena_lwm2m_uri_scheme(server_uri, &scheme);
    if (rc != 0) {
        goto out;
    }

    rc = sirena_lwm2m_uri_server_address_for(bootstrap_security, &storage, scheme);
    if (rc != 0) {
        goto out;
    }

    written = snprintf(path, sizeof(path), "%s?ep=%s&pct=%u", SIRENA_LWM2M_BOOTSTRAP_PATH,
                       sirena_lwm2m_transport_endpoint_name(),
                       (unsigned int)SIRENA_LWM2M_CF_SENML_JSON);
    if (written < 0 || (size_t)written >= sizeof(path)) {
        rc = -ENOMEM;
        goto out;
    }

    rc = sirena_lwm2m_transport_start_scheme(scheme);
    if (rc != 0) {
        goto out;
    }

    bootstrap_session_active = true;

    for (attempt = 0U; attempt < CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_COUNT; ++attempt) {
        if (attempt > 0U) {
            k_msleep(CONFIG_SIRENA_LWM2M_BOOTSTRAP_RETRY_INTERVAL_MS);
        }

        bootstrap_step_applied = false;
        bootstrap_finished = false;
        bootstrap_step_error = 0;
        bootstrap_skipped = 0U;

        rc = bootstrap_exchange(&storage, path, scheme, bootstrap_security);

        if (rc == 0 && bootstrap_step_error != 0) {
            rc = bootstrap_step_error;
        }

        if (rc == 0 && !bootstrap_finished) {
            rc = -EPROTO;
        }

        if (rc == 0 || !bootstrap_retryable(rc)) {
            break;
        }
    }

    bootstrap_session_active = false;

    if (rc != 0) {
        goto out;
    }

    rc = sirena_lwm2m_objects_select_management_account(&management_security,
                                                        &management_server);
    if (rc != 0) {
        goto out;
    }

    result->status = SIRENA_LWM2M_STATUS_CHANGED;
    result->security_instance = management_security;
    result->server_instance = management_server;
    result->skipped = bootstrap_skipped;

out:
    bootstrap_session_active = false;

    if (rc != 0) {
        (void)sirena_lwm2m_objects_set_active_account(previous_security, previous_server);
    }

    bootstrap_release();

    return rc;
}

int sirena_lwm2m_bootstrap(struct sirena_lwm2m_bootstrap_result *result)
{
    int rc;

    if (result == NULL) {
        return -EINVAL;
    }

    rc = bootstrap_claim();
    if (rc != 0) {
        return rc;
    }

    rc = sirena_lwm2m_transport_bootstrap(result);
    if (rc != 0) {
        bootstrap_release();
    }

    return rc;
}
