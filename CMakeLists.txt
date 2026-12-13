cmake_minimum_required(VERSION 3.20.0)

zephyr_library_named(sirena_lwm2m)

zephyr_include_directories(src/include)

if(CONFIG_SIRENA_LWM2M)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_object_registry.c
        src/lib/sirena_lwm2m_codec.c
        src/lib/sirena_lwm2m_block_option.c
        src/lib/sirena_lwm2m_objects.c
        src/lib/sirena_lwm2m_engine.c
        src/lib/sirena_lwm2m_protocol.c
        src/lib/sirena_lwm2m_transport.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_firmware_update.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_bootstrap.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP OR CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_coap_endpoint.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP OR CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS OR CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TCP OR CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TLS)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_endpoint.c
        src/lib/sirena_lwm2m_exchange.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP OR CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS OR CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TCP OR CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TLS OR CONFIG_SIRENA_LWM2M_TRANSPORT_MQTT)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_link_format.c
        src/lib/sirena_lwm2m_uri.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS OR CONFIG_SIRENA_LWM2M_TRANSPORT_MQTT OR CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TLS)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_credentials.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_MQTT)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_mqtt.c
        src/lib/sirena_lwm2m_mqtt_payload.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_coap.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TCP)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_coap_tcp.c
        src/lib/sirena_lwm2m_rfc8323.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_COAP_TLS)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_coap_tls.c
        src/lib/sirena_lwm2m_rfc8323.c
    )
endif()

if(CONFIG_SIRENA_LWM2M_TRANSPORT_DTLS)
    zephyr_library_sources(
        src/lib/sirena_lwm2m_dtls.c
    )
    zephyr_library_link_libraries_ifdef(CONFIG_MBEDTLS_BUILTIN mbedtls_iface)
endif()
