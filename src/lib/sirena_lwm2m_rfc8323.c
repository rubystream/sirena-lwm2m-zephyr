#include "sirena_lwm2m_rfc8323.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

static uint8_t option_nibble_value(uint16_t value)
{
    if (value >= 269U) {
        return 14U;
    }
    if (value >= 13U) {
        return 13U;
    }
    return (uint8_t)value;
}

int sirena_lwm2m_rfc8323_frame_size(const uint8_t *buffer, size_t available,
                                    size_t *frame_length)
{
    uint8_t len_field;
    uint8_t tkl;
    uint32_t opt_payload_len = 0U;
    size_t extended_bytes = 0U;

    if (buffer == NULL || frame_length == NULL || available < 1U) {
        return -EINVAL;
    }

    len_field = (buffer[0] >> 4) & 0x0F;
    tkl = buffer[0] & 0x0F;

    if (tkl > SIRENA_LWM2M_RFC8323_TOKEN_MAX) {
        return -EINVAL;
    }

    if (len_field <= 12U) {
        opt_payload_len = len_field;
        extended_bytes = 0U;
    } else if (len_field == 13U) {
        if (available < 2U) {
            return -ENOMEM;
        }
        opt_payload_len = (uint32_t)buffer[1] + 13U;
        extended_bytes = 1U;
    } else if (len_field == 14U) {
        if (available < 3U) {
            return -ENOMEM;
        }
        opt_payload_len = (uint32_t)((buffer[1] << 8) | buffer[2]) + 269U;
        extended_bytes = 2U;
    } else {
        if (available < 5U) {
            return -ENOMEM;
        }
        opt_payload_len = ((uint32_t)buffer[1] << 24) | ((uint32_t)buffer[2] << 16) |
                           ((uint32_t)buffer[3] << 8) | (uint32_t)buffer[4];
        opt_payload_len += 65805U;
        extended_bytes = 4U;
    }

    *frame_length = 1U + extended_bytes + 1U + tkl + opt_payload_len;
    if (*frame_length > available) {
        return -ENOMEM;
    }
    return 0;
}

int sirena_lwm2m_rfc8323_encode(const struct sirena_lwm2m_rfc8323_message *message,
                                uint8_t *buffer, size_t capacity, size_t *length)
{
    size_t options_length = 0U;
    uint16_t previous_number = 0U;
    uint16_t i;
    size_t payload_and_options;
    uint8_t len_field;
    size_t extended_bytes = 0U;
    size_t total;
    size_t cursor;

    if (message == NULL || buffer == NULL || length == NULL) {
        return -EINVAL;
    }
    if (message->token_length > SIRENA_LWM2M_RFC8323_TOKEN_MAX) {
        return -EINVAL;
    }
    if (message->option_count > SIRENA_LWM2M_RFC8323_OPTION_MAX) {
        return -EINVAL;
    }
    if (message->token_length > 0U && message->token == NULL) {
        return -EINVAL;
    }
    if (message->payload_length > 0U && message->payload == NULL) {
        return -EINVAL;
    }

    for (i = 0U; i < message->option_count; ++i) {
        uint16_t delta;
        const struct sirena_lwm2m_rfc8323_option *opt = &message->options[i];

        if (i > 0U && opt->number < previous_number) {
            return -EINVAL;
        }
        if (opt->value == NULL && opt->length != 0U) {
            return -EINVAL;
        }

        delta = opt->number - previous_number;
        options_length += 1U;
        if (delta >= 269U) {
            options_length += 2U;
        } else if (delta >= 13U) {
            options_length += 1U;
        }
        if (opt->length >= 269U) {
            options_length += 2U;
        } else if (opt->length >= 13U) {
            options_length += 1U;
        }
        options_length += opt->length;
        previous_number = opt->number;
    }

    payload_and_options = options_length;
    if (message->payload_length > 0U) {
        payload_and_options += 1U + message->payload_length;
    }

    if (payload_and_options <= 12U) {
        len_field = (uint8_t)payload_and_options;
    } else if (payload_and_options <= 268U) {
        len_field = 13U;
        extended_bytes = 1U;
    } else if (payload_and_options <= 65804U) {
        len_field = 14U;
        extended_bytes = 2U;
    } else {
        len_field = 15U;
        extended_bytes = 4U;
    }

    total = 1U + extended_bytes + 1U + message->token_length + options_length;
    if (message->payload_length > 0U) {
        total += 1U + message->payload_length;
    }

    if (total > capacity) {
        return -ENOMEM;
    }

    cursor = 0U;
    buffer[cursor] = (uint8_t)((len_field << 4) | (message->token_length & 0x0F));
    cursor = 1U + extended_bytes;

    if (len_field == 13U) {
        buffer[1] = (uint8_t)(payload_and_options - 13U);
        cursor = 2U;
    } else if (len_field == 14U) {
        buffer[1] = (uint8_t)((payload_and_options - 269U) >> 8);
        buffer[2] = (uint8_t)(payload_and_options - 269U);
        cursor = 3U;
    } else if (len_field == 15U) {
        uint32_t value = (uint32_t)(payload_and_options - 65805U);

        buffer[1] = (uint8_t)(value >> 24);
        buffer[2] = (uint8_t)(value >> 16);
        buffer[3] = (uint8_t)(value >> 8);
        buffer[4] = (uint8_t)value;
        cursor = 5U;
    }

    buffer[cursor] = message->code;
    ++cursor;

    for (i = 0U; i < message->token_length; ++i) {
        buffer[cursor + i] = message->token[i];
    }
    cursor += message->token_length;

    previous_number = 0U;
    for (i = 0U; i < message->option_count; ++i) {
        const struct sirena_lwm2m_rfc8323_option *opt = &message->options[i];
        uint16_t delta = opt->number - previous_number;
        uint8_t length_nibble = option_nibble_value(opt->length);
        uint8_t delta_nibble = option_nibble_value(delta);

        buffer[cursor] = (uint8_t)((delta_nibble << 4) | (length_nibble & 0x0F));
        ++cursor;

        if (delta_nibble == 13U) {
            buffer[cursor] = (uint8_t)(delta - 13U);
            ++cursor;
        } else if (delta_nibble == 14U) {
            buffer[cursor] = (uint8_t)((delta - 269U) >> 8);
            ++cursor;
            buffer[cursor] = (uint8_t)(delta - 269U);
            ++cursor;
        }

        if (length_nibble == 13U) {
            buffer[cursor] = (uint8_t)(opt->length - 13U);
            ++cursor;
        } else if (length_nibble == 14U) {
            buffer[cursor] = (uint8_t)((opt->length - 269U) >> 8);
            ++cursor;
            buffer[cursor] = (uint8_t)(opt->length - 269U);
            ++cursor;
        }

        if (opt->length > 0U) {
            memcpy(buffer + cursor, opt->value, opt->length);
        }
        cursor += opt->length;
        previous_number = opt->number;
    }

    if (message->payload_length > 0U) {
        buffer[cursor] = 0xFFU;
        ++cursor;
        memcpy(buffer + cursor, message->payload, message->payload_length);
        cursor += message->payload_length;
    }

    *length = cursor;
    return 0;
}

int sirena_lwm2m_rfc8323_decode_header(const uint8_t *buffer, size_t available,
                                       struct sirena_lwm2m_rfc8323_message *message)
{
    size_t cursor;
    uint8_t len_field;
    uint8_t tkl;
    size_t extended_bytes = 0U;
    uint32_t opt_payload_len = 0U;
    size_t options_start;
    size_t options_end;
    uint16_t previous_number = 0U;
    uint16_t option_count = 0U;

    if (buffer == NULL || message == NULL) {
        return -EINVAL;
    }

    if (available < 1U) {
        return -ENOMEM;
    }

    memset(message, 0, sizeof(*message));

    len_field = (buffer[0] >> 4) & 0x0FU;
    tkl = buffer[0] & 0x0FU;

    if (tkl > SIRENA_LWM2M_RFC8323_TOKEN_MAX) {
        return -EINVAL;
    }

    if (len_field <= 12U) {
        opt_payload_len = len_field;
    } else if (len_field == 13U) {
        if (available < 2U) {
            return -ENOMEM;
        }
        opt_payload_len = (uint32_t)buffer[1] + 13U;
        extended_bytes = 1U;
    } else if (len_field == 14U) {
        if (available < 3U) {
            return -ENOMEM;
        }
        opt_payload_len = (uint32_t)((buffer[1] << 8) | buffer[2]) + 269U;
        extended_bytes = 2U;
    } else {
        if (available < 5U) {
            return -ENOMEM;
        }
        opt_payload_len = ((uint32_t)buffer[1] << 24) | ((uint32_t)buffer[2] << 16) |
                          ((uint32_t)buffer[3] << 8) | (uint32_t)buffer[4];
        opt_payload_len += 65805U;
        extended_bytes = 4U;
    }

    options_start = 1U + extended_bytes + 1U + tkl;
    if ((size_t)opt_payload_len > SIZE_MAX - options_start) {
        return -EINVAL;
    }
    options_end = options_start + opt_payload_len;
    message->frame_length = options_end;

    if (available < options_start) {
        return -ENOMEM;
    }

    message->code = buffer[1U + extended_bytes];
    message->token_length = tkl;
    if (tkl > 0U) {
        message->token = &buffer[options_start - tkl];
    }

    cursor = options_start;
    while (cursor < options_end) {
        uint8_t option_byte;
        uint8_t delta_nibble;
        uint8_t length_nibble;
        size_t header_bytes = 1U;
        size_t value_position;
        uint16_t delta_value;
        uint16_t length_value;

        if (cursor >= available) {
            return -ENOMEM;
        }

        option_byte = buffer[cursor];
        if (option_byte == 0xFFU) {
            message->header_length = cursor + 1U;
            message->payload_length = options_end - (cursor + 1U);
            return 0;
        }

        delta_nibble = option_byte >> 4;
        length_nibble = option_byte & 0x0FU;

        if (delta_nibble == 15U || length_nibble == 15U) {
            return -EINVAL;
        }

        if (delta_nibble == 13U) {
            header_bytes += 1U;
        } else if (delta_nibble == 14U) {
            header_bytes += 2U;
        }
        if (length_nibble == 13U) {
            header_bytes += 1U;
        } else if (length_nibble == 14U) {
            header_bytes += 2U;
        }

        if (cursor + header_bytes > options_end) {
            return -EINVAL;
        }
        if (cursor + header_bytes > available) {
            return -ENOMEM;
        }

        value_position = cursor + 1U;
        if (delta_nibble == 13U) {
            delta_value = (uint16_t)buffer[value_position] + 13U;
            value_position += 1U;
        } else if (delta_nibble == 14U) {
            delta_value = (uint16_t)((buffer[value_position] << 8) | buffer[value_position + 1U]) +
                          269U;
            value_position += 2U;
        } else {
            delta_value = delta_nibble;
        }

        if (length_nibble == 13U) {
            length_value = (uint16_t)buffer[value_position] + 13U;
            value_position += 1U;
        } else if (length_nibble == 14U) {
            length_value =
                (uint16_t)((buffer[value_position] << 8) | buffer[value_position + 1U]) + 269U;
            value_position += 2U;
        } else {
            length_value = length_nibble;
        }

        if (value_position + length_value > options_end) {
            return -EINVAL;
        }
        if (value_position + length_value > available) {
            return -ENOMEM;
        }
        if (option_count >= SIRENA_LWM2M_RFC8323_OPTION_MAX) {
            return -EINVAL;
        }

        if (option_count > 0U && (uint16_t)(previous_number + delta_value) < previous_number) {
            return -EINVAL;
        }

        message->options[option_count].number = (uint16_t)(previous_number + delta_value);
        message->options[option_count].length = length_value;
        message->options[option_count].value = length_value > 0U ? &buffer[value_position] : NULL;
        ++option_count;
        message->option_count = option_count;
        previous_number = message->options[option_count - 1U].number;

        cursor = value_position + length_value;
    }

    message->header_length = options_end;
    message->payload_length = 0U;
    return 0;
}

int sirena_lwm2m_rfc8323_decode(const uint8_t *buffer, size_t length,
                                struct sirena_lwm2m_rfc8323_message *message)
{
    struct sirena_lwm2m_rfc8323_message decoded;
    int rc;

    if (message == NULL) {
        return -EINVAL;
    }

    rc = sirena_lwm2m_rfc8323_decode_header(buffer, length, &decoded);
    if (rc != 0) {
        return rc;
    }

    if (decoded.frame_length != length) {
        return -EINVAL;
    }

    if (decoded.payload_length > 0U) {
        decoded.payload = &buffer[decoded.header_length];
    }

    *message = decoded;
    return 0;
}
