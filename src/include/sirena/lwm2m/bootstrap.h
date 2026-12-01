#ifndef SIRENA_LWM2M_BOOTSTRAP_H
#define SIRENA_LWM2M_BOOTSTRAP_H

#include <stdint.h>
#include <stddef.h>
#include <zephyr/sys/util.h>

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)

#include <sirena/lwm2m/protocol.h>

struct sirena_lwm2m_bootstrap_result {
    enum sirena_lwm2m_status status;
    uint16_t security_instance;
    uint16_t server_instance;
    size_t skipped;
};

int sirena_lwm2m_bootstrap(struct sirena_lwm2m_bootstrap_result *result);

bool sirena_lwm2m_bootstrap_session_active(void);
int sirena_lwm2m_bootstrap_apply_write(uint16_t object_id, uint16_t instance_id,
                                      const void *payload, size_t payload_length,
                                      uint16_t content_format, size_t *skipped);

#endif

#endif
