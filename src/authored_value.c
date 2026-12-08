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
