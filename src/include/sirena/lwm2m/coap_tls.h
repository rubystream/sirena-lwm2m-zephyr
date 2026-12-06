#ifndef SIRENA_LWM2M_COAP_TLS_H
#define SIRENA_LWM2M_COAP_TLS_H

#include <stddef.h>

int sirena_lwm2m_coap_tls_set_endpoint_name(const char *name);
int sirena_lwm2m_coap_tls_start(void);
int sirena_lwm2m_coap_tls_stop(void);
int sirena_lwm2m_coap_tls_get_location_path(char *buffer, size_t *length);

#endif
