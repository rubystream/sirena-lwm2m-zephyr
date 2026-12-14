#include "sirena/lwm2m/block_option.h"
#include <errno.h>

int sirena_lwm2m_block_option_encode(const struct sirena_lwm2m_block_option *option, uint32_t *value)
{
    if (option == NULL || value == NULL) {
        return -EINVAL;
    }
    if (!sirena_lwm2m_block_option_exponent_valid(option->size_exponent)) {
        return -EINVAL;
    }
    if (option->number > 0xFFFFFU) {
        return -EINVAL;
    }

    *value = (option->number << 4U) | (option->more ? 0x8U : 0U) |
             option->size_exponent;
    return 0;
}

int sirena_lwm2m_block_option_encode_bytes(const struct sirena_lwm2m_block_option *option,
                                           uint8_t *buffer, size_t capacity, size_t *length)
{
    uint8_t bytes[4];
    uint32_t value = 0U;
    size_t count = 0U;
    size_t i;
    int rc;

    if (buffer == NULL || length == NULL) {
        return -EINVAL;
    }

    rc = sirena_lwm2m_block_option_encode(option, &value);
    if (rc != 0) {
        return rc;
    }

    do {
        bytes[count++] = (uint8_t)(value & 0xFFU);
        value >>= 8U;
    } while (value != 0U);

    if (count > capacity) {
        return -ENOSPC;
    }

    for (i = 0U; i < count; ++i) {
        buffer[i] = bytes[count - 1U - i];
    }

    *length = count;

    return 0;
}

int sirena_lwm2m_block_option_decode(uint32_t value, struct sirena_lwm2m_block_option *option)
{
    uint8_t szx;

    if (option == NULL) {
        return -EINVAL;
    }
    szx = (uint8_t)(value & 0x7U);
    if (!sirena_lwm2m_block_option_exponent_valid(szx)) {
        return -EINVAL;
    }

    option->number = value >> 4U;
    option->size_exponent = szx;
    option->more = (value & 0x8U) != 0U;
    if (option->number > 0xFFFFFU) {
        return -EINVAL;
    }
    return 0;
}

size_t sirena_lwm2m_block_option_size(uint8_t size_exponent)
{
    if (!sirena_lwm2m_block_option_exponent_valid(size_exponent)) {
        return 0U;
    }
    return 16U << size_exponent;
}

int sirena_lwm2m_block_option_exponent(size_t size, uint8_t *size_exponent)
{
    uint8_t szx = 0U;
    size_t value = 16U;

    if (size_exponent == NULL) {
        return -EINVAL;
    }
    if (size < 16U) {
        size = 16U;
    }
    while (szx < SIRENA_LWM2M_BLOCK_OPTION_SZX_MAX && value * 2U <= size) {
        value *= 2U;
        szx++;
    }
    if (value < size) {
        return -EINVAL;
    }
    *size_exponent = szx;
    return 0;
}

bool sirena_lwm2m_block_option_exponent_valid(uint8_t size_exponent)
{
    return size_exponent <= SIRENA_LWM2M_BLOCK_OPTION_SZX_MAX;
}

int sirena_lwm2m_block_option_accept_size(size_t peer_size, size_t effective_size)
{
    if (peer_size == 0U) {
        peer_size = SIRENA_LWM2M_BLOCK_OPTION_SIZE_MIN;
    }
    if (peer_size > effective_size) {
        return -EINVAL;
    }
    return 0;
}

size_t sirena_lwm2m_block_effective_size(size_t configured, size_t ceiling)
{
    size_t rounded = 16U;

    if (configured < 16U) {
        configured = 16U;
    }
    while (rounded * 2U <= configured) {
        rounded *= 2U;
    }
    while (ceiling > 0U && rounded > ceiling / 2U && rounded > 16U) {
        rounded /= 2U;
    }
    return rounded;
}
