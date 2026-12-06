#ifndef SIRENA_LWM2M_BINDINGS_H
#define SIRENA_LWM2M_BINDINGS_H

#include <sirena/lwm2m/transport.h>
#include "sirena_lwm2m_uri.h"
#include <zephyr/net/net_ip.h>
#include <zephyr/sys/util.h>

enum sirena_lwm2m_transport_binding {
    SIRENA_LWM2M_TRANSPORT_BINDING_NONE,
    SIRENA_LWM2M_TRANSPORT_BINDING_COAP,
    SIRENA_LWM2M_TRANSPORT_BINDING_DTLS,
    SIRENA_LWM2M_TRANSPORT_BINDING_MQTT,
    SIRENA_LWM2M_TRANSPORT_BINDING_COAP_TCP,
    SIRENA_LWM2M_TRANSPORT_BINDING_COAP_TLS,
};

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP)
extern const struct sirena_lwm2m_transport_ops sirena_lwm2m_coap_transport_ops;
int sirena_lwm2m_coap_start_engine(void);
int sirena_lwm2m_coap_stop_engine(void);
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
int sirena_lwm2m_coap_bootstrap(const struct net_sockaddr_storage *address, const char *path,
                                uint16_t security_instance);
#endif
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS)
extern const struct sirena_lwm2m_transport_ops sirena_lwm2m_dtls_transport_ops;
int sirena_lwm2m_dtls_start_engine(void);
int sirena_lwm2m_dtls_stop_engine(void);
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
int sirena_lwm2m_dtls_bootstrap(const struct net_sockaddr_storage *address, const char *path,
                                uint16_t security_instance);
#endif
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TCP)
extern const struct sirena_lwm2m_transport_ops sirena_lwm2m_coap_tcp_transport_ops;
int sirena_lwm2m_coap_tcp_start_engine(void);
int sirena_lwm2m_coap_tcp_stop_engine(void);
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TLS)
extern const struct sirena_lwm2m_transport_ops sirena_lwm2m_coap_tls_transport_ops;
int sirena_lwm2m_coap_tls_start_engine(void);
int sirena_lwm2m_coap_tls_stop_engine(void);
#endif

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_TRANSPORT_MQTT)
extern const struct sirena_lwm2m_transport_ops sirena_lwm2m_mqtt_transport_ops;
int sirena_lwm2m_mqtt_start_engine(void);
int sirena_lwm2m_mqtt_stop_engine(void);
#endif

int sirena_lwm2m_transport_engine_ensure(void);
int sirena_lwm2m_transport_start_scheme(enum sirena_lwm2m_uri_scheme scheme);
int sirena_lwm2m_transport_notify_direct(uint16_t object_id, uint16_t instance_id,
                                      uint16_t resource_id);

#endif
