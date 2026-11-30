#ifndef SIRENA_LWM2M_LINK_FORMAT_H
#define SIRENA_LWM2M_LINK_FORMAT_H

#include <stddef.h>
#include <stdint.h>

#define SIRENA_LWM2M_LINK_FORMAT_NO_EXCLUSION 0xFFFFU

int sirena_lwm2m_link_format_objects(char *buffer, size_t capacity, size_t *length,
                                     uint16_t excluded_object_id);

#endif
