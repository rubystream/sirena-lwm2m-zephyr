#ifndef SIRENA_LWM2M_COAP_TCP_H
#define SIRENA_LWM2M_COAP_TCP_H

#include <stddef.h>

int sirena_lwm2m_coap_tcp_set_endpoint_name(const char *name);
int sirena_lwm2m_coap_tcp_start(void);
int sirena_lwm2m_coap_tcp_stop(void);
int sirena_lwm2m_coap_tcp_get_location_path(char *buffer, size_t *length);

#endif
