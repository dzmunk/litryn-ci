#include "authored_value.h"
#include "utf8.h"
#include <stdint.h>

static litryn_result decode(const litryn_source *source, litryn_source_id id,
                            const litryn_authored_result *authored, litryn_authored_handle value,
                            litryn_flow_budget *budget, litryn_vector *bytes, size_t *source_bytes,
                            bool *valid)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(authored, value, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind != LITRYN_AUTHORED_STRING_LITERAL || info.flags != 0 || info.child_count != 0 ||
        info.entry_count != 0 || info.reference_count != 0)
    {
        return LITRYN_OK;
    }
    size_t count = 0;
    status = litryn_authored_result_string_fragment_count(authored, value, &count);
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        status = litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1);
        litryn_authored_string_fragment f;
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_string_fragment(authored, value, i, &f);
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        const size_t start = bytes->length;
        if (f.kind == LITRYN_AUTHORED_STRING_LITERAL_BYTES)
        {
            status = litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_BYTES, f.origin.length);
            if (status != LITRYN_OK)
            {
                break;
            }
            if (f.origin.length > SIZE_MAX - start || f.origin.length > SIZE_MAX - *source_bytes)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            status = litryn_vector_reserve(bytes, start + f.origin.length);
            if (status == LITRYN_OK && f.origin.length != 0)
            {
                status = litryn_authored_result_copy_origin(authored, &f.origin, id, source,
                                                            (unsigned char *)bytes->data + start);
            }
            if (status == LITRYN_OK)
            {
                bytes->length += f.origin.length;
                *source_bytes += f.origin.length;
            }
        }
        else if (f.kind == LITRYN_AUTHORED_STRING_KNOWN_ESCAPE ||
                 f.kind == LITRYN_AUTHORED_STRING_UNICODE_ESCAPE)
        {
            unsigned char encoded[4];
            const size_t length = litryn_utf8_encode_scalar(f.value, encoded);
            if (length == 0)
            {
                return LITRYN_OK;
            }
            /* The authored scalar is already decoded. Admit both its retained
             * spelling and its UTF-8 output without rereading escape bytes. */
            const size_t charge = f.origin.length > length ? f.origin.length : length;
            status = litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_BYTES, charge);
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(bytes, encoded, length);
            }
        }
        else
        {
            return LITRYN_OK;
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        const unsigned char *data = bytes->data;
        for (size_t j = start; j < bytes->length; ++j)
        {
            (void)litryn_utf8_decode_byte(&decoder, data[j]);
            if (!decoder.valid)
            {
                return LITRYN_OK;
            }
        }
    }
    if (status == LITRYN_OK)
    {
        *valid = decoder.have == 0;
    }
    return status;
}

litryn_result litryn_authored_decode_string(const litryn_source *source, litryn_source_id id,
                                            const litryn_authored_result *authored,
                                            litryn_authored_handle value,
                                            litryn_flow_budget *budget, litryn_vector *bytes,
                                            size_t *source_bytes, bool *valid)
{
    if (source == NULL || authored == NULL || bytes == NULL || bytes->element_size != 1 ||
        source_bytes == NULL || valid == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t start = bytes->length;
    bool decoded = false;
    size_t read = 0;
    const litryn_result status =
        decode(source, id, authored, value, budget, bytes, &read, &decoded);
    if (status != LITRYN_OK || !decoded)
    {
        bytes->length = start;
    }
    if (status == LITRYN_OK)
    {
        *valid = decoded;
        *source_bytes = read;
    }
    return status;
}

litryn_result litryn_authored_string_malformed(const litryn_source *source, litryn_source_id id,
                                               const litryn_authored_result *authored,
                                               litryn_authored_handle value, bool *found,
                                               litryn_authored_origin *out)
{
    if (source == NULL || authored == NULL || found == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *found = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(authored, value, &info);
    size_t count = 0;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        return status;
    }
    status = litryn_authored_result_string_fragment_count(authored, value, &count);
    for (size_t i = 0; status == LITRYN_OK && i < count && !*found; ++i)
    {
        litryn_authored_string_fragment f;
        status = litryn_authored_result_string_fragment(authored, value, i, &f);
        if (status != LITRYN_OK || f.kind != LITRYN_AUTHORED_STRING_LITERAL_BYTES)
        {
            continue;
        }
        /* An escape's bytes never continue a sequence, so a run ends with its fragment. */
        litryn_utf8_decoder decoder = {.valid = true};
        size_t sequence = 0, start = SIZE_MAX, end = 0;
        unsigned char window[64];
        for (size_t at = 0; status == LITRYN_OK && at < f.origin.length;)
        {
            litryn_authored_origin part = f.origin;
            part.start += at;
            part.length =
                f.origin.length - at < sizeof(window) ? f.origin.length - at : sizeof(window);
            status = litryn_authored_result_copy_origin(authored, &part, id, source, window);
            size_t k = 0;
            while (status == LITRYN_OK && k < part.length)
            {
                const bool fresh = decoder.have == 0;
                sequence = fresh ? at + k : sequence;
                const bool scalar = litryn_utf8_decode_byte(&decoder, window[k]);
                if (decoder.valid)
                {
                    if (scalar && start != SIZE_MAX)
                    {
                        break;
                    }
                    ++k;
                    continue;
                }
                const bool taken = fresh || (window[k] & 0xc0u) == 0x80u;
                start = start == SIZE_MAX ? sequence : start;
                end = at + k + taken;
                decoder = (litryn_utf8_decoder){.valid = true};
                k += taken;
            }
            if (k < part.length)
            {
                break; /* A scalar after the run ends it. */
            }
            at += part.length;
        }
        if (status == LITRYN_OK && decoder.have != 0 && start == SIZE_MAX)
        {
            start = sequence;
            end = f.origin.length;
        }
        else if (status == LITRYN_OK && decoder.have != 0 && end == sequence)
        {
            end = f.origin.length; /* Cut short by the fragment's end, right after the run. */
        }
        if (status == LITRYN_OK && start != SIZE_MAX)
        {
            *found = true;
            *out = f.origin;
            out->start += start;
            out->length = end - start;
        }
    }
    return status;
}

litryn_result litryn_authored_string_span(const litryn_authored_result *authored,
                                          litryn_authored_handle value, size_t start, size_t length,
                                          litryn_authored_origin *out)
{
    if (authored == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(authored, value, &info);
    size_t count = 0;
    if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        status = litryn_authored_result_string_fragment_count(authored, value, &count);
    }
    const size_t end = length && start <= SIZE_MAX - length ? start + length : start + 1;
    size_t decoded = 0, first = SIZE_MAX, last = 0;
    for (size_t i = 0; status == LITRYN_OK && i < count && decoded < end; ++i)
    {
        litryn_authored_string_fragment f;
        status = litryn_authored_result_string_fragment(authored, value, i, &f);
        if (status != LITRYN_OK)
        {
            break;
        }
        unsigned char encoded[4];
        const bool literal = f.kind == LITRYN_AUTHORED_STRING_LITERAL_BYTES;
        const size_t made = literal ? f.origin.length : litryn_utf8_encode_scalar(f.value, encoded);
        if (made && decoded + made > start)
        {
            /* Literal bytes are their own source, one for one; an escape is its spelling. */
            const size_t from =
                literal && start > decoded ? f.origin.start + (start - decoded) : f.origin.start;
            const size_t to = literal && end < decoded + made ? f.origin.start + (end - decoded)
                                                              : f.origin.start + f.origin.length;
            first = first == SIZE_MAX ? from : first;
            last = to;
        }
        decoded += made;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_origin whole = {0};
    for (size_t i = 0; status == LITRYN_OK && i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(authored, value, i, &origin);
        whole = status == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE ? origin : whole;
    }
    *out = whole;
    if (status == LITRYN_OK && first != SIZE_MAX && decoded >= end && last >= first)
    {
        out->start = first;
        out->length = last - first;
    }
    return status;
}

litryn_result litryn_authored_list_read(const litryn_authored_result *authored,
                                        litryn_authored_handle value, litryn_authored_list *out)
{
    if (!authored || !out || !litryn_authored_handle_is_valid(value))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_node_info info;
    const litryn_result status = litryn_authored_result_node(authored, value, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const bool bare = info.kind != LITRYN_AUTHORED_SEQUENCE;
    *out =
        (litryn_authored_list){.value = value, .count = bare ? 1 : info.entry_count, .bare = bare};
    return LITRYN_OK;
}

litryn_result litryn_authored_list_item(const litryn_authored_result *authored,
                                        const litryn_authored_list *list, size_t index,
                                        litryn_authored_handle *out)
{
    if (!authored || !list || !out || index >= list->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (list->bare)
    {
        *out = list->value;
        return LITRYN_OK;
    }
    litryn_authored_entry entry;
    const litryn_result status = litryn_authored_result_entry(authored, list->value, index, &entry);
    *out = status == LITRYN_OK ? entry.target : *out;
    return status;
}
