#ifndef SIRENA_LWM2M_ENDPOINT_H
#define SIRENA_LWM2M_ENDPOINT_H

#include <sirena/lwm2m/object_registry.h>
#include <sirena/lwm2m/protocol.h>
#include <zephyr/net/net_ip.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SIRENA_LWM2M_ENDPOINT_PATH_SEGMENTS 3
#define SIRENA_LWM2M_ENDPOINT_QUERY_MAX 16
#define SIRENA_LWM2M_ENDPOINT_TOKEN_MAX 8

struct sirena_lwm2m_endpoint_parameter {
    const char *value;
    size_t length;
};

struct sirena_lwm2m_endpoint_block {
    bool present;
    uint32_t number;
    bool more;
    size_t size;
};

struct sirena_lwm2m_endpoint_request {
    uint8_t code;
    uint16_t path[SIRENA_LWM2M_ENDPOINT_PATH_SEGMENTS];
    size_t path_count;
    bool content_format_present;
    uint16_t content_format;
    const uint8_t *payload;
    size_t payload_length;
    size_t payload_total_length;
    size_t (*payload_reader)(void *context, void *buffer, size_t size);
    void *payload_reader_context;
    size_t payload_block_size;
    uint8_t *payload_block_buffer;
    struct sirena_lwm2m_endpoint_block block;
    size_t block_size_limit;
    size_t block_total_limit;
    size_t block_total_length;
    const uint16_t *accepted;
    size_t accepted_count;
    bool accepted_error;
    bool observe_present;
    uint32_t observe_value;
    struct sirena_lwm2m_endpoint_parameter query[SIRENA_LWM2M_ENDPOINT_QUERY_MAX];
    size_t query_count;
    const uint8_t *token;
    uint8_t token_length;
    bool composite_supported;
    bool observe_supported;
    const struct net_sockaddr_storage *peer;
    net_socklen_t peer_length;
};

struct sirena_lwm2m_endpoint_response {
    uint8_t code;
    bool content_format_present;
    uint16_t content_format;
    const void *payload;
    size_t payload_length;
    struct sirena_lwm2m_endpoint_block block;
    bool observe;
    uint32_t observe_sequence;
};

struct sirena_lwm2m_endpoint_observer {
    bool used;
    uint8_t token[SIRENA_LWM2M_ENDPOINT_TOKEN_MAX];
    uint8_t token_length;
    uint16_t object_id;
    uint16_t instance_id;
    uint16_t resource_id;
    uint16_t content_format;
    uint32_t sequence;
    int64_t last_notify_ms;
    struct net_sockaddr_storage peer;
    net_socklen_t peer_length;
};

uint8_t sirena_lwm2m_endpoint_status_code(enum sirena_lwm2m_status status);
bool sirena_lwm2m_endpoint_is_firmware_package(const struct sirena_lwm2m_endpoint_request *request);
int sirena_lwm2m_endpoint_path_segment(const char *segment, size_t length, uint16_t *value);
int sirena_lwm2m_endpoint_execute(const struct sirena_lwm2m_endpoint_request *request,
                                   struct sirena_lwm2m_endpoint_response *response);
struct sirena_lwm2m_endpoint_observer *sirena_lwm2m_endpoint_observer_at(size_t index);
void sirena_lwm2m_endpoint_observers_reset(void);
void sirena_lwm2m_endpoint_blocks_reset(void);

#endif
