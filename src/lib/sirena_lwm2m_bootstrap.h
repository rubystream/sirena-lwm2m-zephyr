#ifndef SIRENA_LWM2M_BOOTSTRAP_INTERNAL_H
#define SIRENA_LWM2M_BOOTSTRAP_INTERNAL_H

#include <sirena/lwm2m/bootstrap.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int sirena_lwm2m_bootstrap_session(struct sirena_lwm2m_bootstrap_result *result);
bool sirena_lwm2m_bootstrap_session_active(void);
bool sirena_lwm2m_bootstrap_step_applied(void);
bool sirena_lwm2m_bootstrap_sequence_done(void);
void sirena_lwm2m_bootstrap_finish(void);
int sirena_lwm2m_bootstrap_apply_delete(uint16_t object_id, uint16_t instance_id, bool object_scope);
int sirena_lwm2m_bootstrap_apply_write(uint16_t object_id, uint16_t instance_id,
                                       uint16_t resource_id, bool has_resource,
                                       uint16_t content_format, const void *payload,
                                       size_t payload_length, size_t *skipped);

#endif
