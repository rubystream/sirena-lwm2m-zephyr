#ifndef SIRENA_LWM2M_RFC8323_H
#define SIRENA_LWM2M_RFC8323_H

#include <stdint.h>
#include <stddef.h>
#include <errno.h>

#define SIRENA_LWM2M_RFC8323_TOKEN_MAX 8
#define SIRENA_LWM2M_RFC8323_OPTION_MAX 16

#define SIRENA_LWM2M_RFC8323_CODE_CSM 0xE1U
#define SIRENA_LWM2M_RFC8323_CODE_PING 0xE2U
#define SIRENA_LWM2M_RFC8323_CODE_PONG 0xE3U
#define SIRENA_LWM2M_RFC8323_CODE_RELEASE 0xE4U
#define SIRENA_LWM2M_RFC8323_CODE_ABORT 0xE5U

#define SIRENA_LWM2M_COAP_OPTION_LOCATION_PATH 8U
#define SIRENA_LWM2M_COAP_OPTION_OBSERVE 6U
#define SIRENA_LWM2M_COAP_OPTION_URI_PATH 11U
#define SIRENA_LWM2M_COAP_OPTION_CONTENT_FORMAT 12U
#define SIRENA_LWM2M_COAP_OPTION_ACCEPT 17U
#define SIRENA_LWM2M_COAP_OPTION_URI_QUERY 15U
#define SIRENA_LWM2M_COAP_OPTION_BLOCK1 27U
#define SIRENA_LWM2M_COAP_OPTION_BLOCK2 23U
#define SIRENA_LWM2M_COAP_OPTION_SIZE1 60U
#define SIRENA_LWM2M_RFC8323_OPTION_MAX_MESSAGE_SIZE 2U

struct sirena_lwm2m_rfc8323_option {
    uint16_t number;
    uint16_t length;
    const uint8_t *value;
};

struct sirena_lwm2m_rfc8323_message {
    uint8_t code;
    uint8_t token_length;
    const uint8_t *token;
    uint16_t option_count;
    struct sirena_lwm2m_rfc8323_option options[SIRENA_LWM2M_RFC8323_OPTION_MAX];
    size_t header_length;
    size_t frame_length;
    size_t payload_length;
    const uint8_t *payload;
};

int sirena_lwm2m_rfc8323_encode(const struct sirena_lwm2m_rfc8323_message *message,
                                uint8_t *buffer, size_t capacity, size_t *length);
int sirena_lwm2m_rfc8323_decode(const uint8_t *buffer, size_t length,
                                struct sirena_lwm2m_rfc8323_message *message);
int sirena_lwm2m_rfc8323_frame_size(const uint8_t *buffer, size_t available,
                                    size_t *frame_length);

int sirena_lwm2m_rfc8323_decode_header(const uint8_t *buffer, size_t available,
                                       struct sirena_lwm2m_rfc8323_message *message);

#endif
