#include "sirena_lwm2m_rfc8323.h"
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

static int parse_extended(uint8_t nibble, const uint8_t *source, size_t available, uint16_t *value,
                          size_t *consumed)
{
    if (nibble <= 12U) {
        *value = nibble;
        *consumed = 0U;
        return 0;
    }
    if (nibble == 13U) {
        if (available < 1U) {
            return -EINVAL;
        }
        *value = (uint16_t)source[0] + 13U;
        *consumed = 1U;
        return 0;
    }
    if (nibble == 14U) {
        if (available < 2U) {
            return -EINVAL;
        }
        *value = (uint16_t)((source[0] << 8) | source[1]) + 269U;
        *consumed = 2U;
        return 0;
    }
    return -EINVAL;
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

int sirena_lwm2m_rfc8323_decode(const uint8_t *buffer, size_t length,
                                struct sirena_lwm2m_rfc8323_message *message)
{
    size_t cursor;
    uint8_t len_field;
    uint8_t tkl;
    size_t extended_bytes = 0U;
    uint32_t opt_payload_len = 0U;
    size_t total_expected;
    uint8_t code;
    uint16_t previous_number = 0U;
    size_t option_bytes;
    size_t option_cursor;
    bool have_marker = false;

    if (buffer == NULL || message == NULL || length == 0U) {
        return -EINVAL;
    }

    memset(message, 0, sizeof(*message));

    len_field = (buffer[0] >> 4) & 0x0F;
    tkl = buffer[0] & 0x0F;

    if (tkl > SIRENA_LWM2M_RFC8323_TOKEN_MAX) {
        return -EINVAL;
    }

    if (len_field <= 12U) {
        opt_payload_len = len_field;
        extended_bytes = 0U;
    } else if (len_field == 13U) {
        if (length < 2U) {
            return -EINVAL;
        }
        opt_payload_len = (uint32_t)buffer[1] + 13U;
        extended_bytes = 1U;
    } else if (len_field == 14U) {
        if (length < 3U) {
            return -EINVAL;
        }
        opt_payload_len = (uint32_t)((buffer[1] << 8) | buffer[2]) + 269U;
        extended_bytes = 2U;
    } else {
        if (length < 5U) {
            return -EINVAL;
        }
        opt_payload_len = ((uint32_t)buffer[1] << 24) | ((uint32_t)buffer[2] << 16) |
                           ((uint32_t)buffer[3] << 8) | (uint32_t)buffer[4];
        opt_payload_len += 65805U;
        extended_bytes = 4U;
    }

    total_expected = 1U + extended_bytes + 1U + tkl + opt_payload_len;
    if (total_expected != length) {
        return -EINVAL;
    }

    cursor = 1U + extended_bytes;
    code = buffer[cursor];
    ++cursor;

    message->code = code;
    message->token_length = tkl;
    if (tkl > 0U) {
        message->token = &buffer[cursor];
    }
    cursor += tkl;

    option_bytes = opt_payload_len;
    option_cursor = cursor;

    if (option_bytes > 0U) {
        size_t consumed = 0U;
        uint16_t option_count = 0U;

        while (consumed < option_bytes) {
            if (buffer[option_cursor + consumed] == 0xFFU) {
                have_marker = true;
                ++consumed;
                break;
            }

            if (option_count >= SIRENA_LWM2M_RFC8323_OPTION_MAX) {
                return -EINVAL;
            }

            uint8_t option_byte = buffer[option_cursor + consumed];
            uint8_t delta_nibble = option_byte >> 4;
            uint8_t length_nibble = option_byte & 0x0F;

            if (delta_nibble == 15U || length_nibble == 15U) {
                return -EINVAL;
            }

            size_t ext = 1U;
            uint16_t delta_value = 0U;
            uint16_t length_value = 0U;
            size_t delta_consumed = 0U;
            size_t length_consumed = 0U;

            if (parse_extended(delta_nibble, buffer + option_cursor + consumed + 1U,
                               option_bytes - consumed - 1U, &delta_value, &delta_consumed) != 0) {
                return -EINVAL;
            }
            ext += delta_consumed;

            if (parse_extended(length_nibble, buffer + option_cursor + consumed + ext,
                               option_bytes - consumed - ext, &length_value, &length_consumed) != 0) {
                return -EINVAL;
            }
            ext += length_consumed;

            if (consumed + ext + length_value > option_bytes) {
                return -EINVAL;
            }

            uint16_t number = (uint16_t)(previous_number + delta_value);

            if (option_count > 0U && number < previous_number) {
                return -EINVAL;
            }

            message->options[option_count].number = number;
            message->options[option_count].length = length_value;
            message->options[option_count].value =
                (length_value > 0U) ? &buffer[option_cursor + consumed + ext] : NULL;
            ++option_count;
            message->option_count = option_count;

            consumed += ext + length_value;
            previous_number = number;
        }

        if (have_marker) {
            size_t payload_len = option_bytes - consumed;

            if (payload_len > 0U) {
                message->payload = &buffer[option_cursor + consumed];
            }
            message->payload_length = payload_len;
        }
    }

    return 0;
}
