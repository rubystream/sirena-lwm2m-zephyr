#ifndef SIRENA_LWM2M_BLOCK_OPTION_H
#define SIRENA_LWM2M_BLOCK_OPTION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <errno.h>

#define SIRENA_LWM2M_BLOCK_OPTION_SZX_MIN 0U
#define SIRENA_LWM2M_BLOCK_OPTION_SZX_MAX 6U
#define SIRENA_LWM2M_BLOCK_OPTION_SIZE_MIN 16U

struct sirena_lwm2m_block_option {
    uint32_t number;
    uint8_t size_exponent;
    bool more;
};

int sirena_lwm2m_block_option_encode(const struct sirena_lwm2m_block_option *option,
                                    uint32_t *value);
int sirena_lwm2m_block_option_encode_bytes(const struct sirena_lwm2m_block_option *option,
                                           uint8_t *buffer, size_t capacity, size_t *length);
int sirena_lwm2m_block_option_decode(uint32_t value,
                                    struct sirena_lwm2m_block_option *option);

size_t sirena_lwm2m_block_option_size(uint8_t size_exponent);
int sirena_lwm2m_block_option_exponent(size_t size, uint8_t *size_exponent);

bool sirena_lwm2m_block_option_exponent_valid(uint8_t size_exponent);

int sirena_lwm2m_block_option_accept_size(size_t peer_size, size_t effective_size);

size_t sirena_lwm2m_block_effective_size(size_t configured, size_t ceiling);

#endif
