#ifndef SIRENA_LWM2M_OBJECT_REGISTRY_INTERNAL_H
#define SIRENA_LWM2M_OBJECT_REGISTRY_INTERNAL_H

#include <sirena/lwm2m/object_registry.h>

int sirena_lwm2m_set_bootstrap(uint16_t object_id, uint16_t instance_id,
                               uint16_t resource_id, const void *buffer, size_t length);

#endif
