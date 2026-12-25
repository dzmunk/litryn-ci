#include "xhtml.h"
#include <stdint.h>
#include <string.h>

/* The length of the UTF-8 sequence at `bytes` (at most `left` bytes) and its scalar, or zero
 * when it is not one: overlong forms, surrogates and values past U+10FFFF are not. */
static size_t utf8_scalar(const unsigned char *bytes, size_t left, uint32_t *scalar)
{
    const unsigned char lead = bytes[0];
    size_t length = 0;
    uint32_t value = 0;
    uint32_t least = 0;
    if (lead < 0x80)
    {
        *scalar = lead;
        return 1;
    }
    if (lead >= 0xc2 && lead <= 0xdf)
    {
        length = 2;
        value = lead & 0x1fu;
        least = 0x80;
    }
    else if (lead >= 0xe0 && lead <= 0xef)
    {
        length = 3;
        value = lead & 0x0fu;
        least = 0x800;
    }
    else if (lead >= 0xf0 && lead <= 0xf4)
    {
        length = 4;
        value = lead & 0x07u;
        least = 0x10000;
    }
    if (!length || length > left)
    {
        return 0;
    }
    for (size_t i = 1; i < length; ++i)
    {
        if ((bytes[i] & 0xc0u) != 0x80)
        {
            return 0;
        }
        value = value << 6 | (bytes[i] & 0x3fu);
    }
    if (value < least || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
    {
        return 0;
    }
    *scalar = value;
    return length;
}

litryn_result litryn_xml_text(litryn_vector *out, const unsigned char *bytes, size_t length)
{
    if (!out || (length && !bytes))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t was = out->length;
    static const unsigned char replacement[] = {0xef, 0xbf, 0xbd};
    size_t from = 0;
    litryn_result r = LITRYN_OK;
    for (size_t at = 0; r == LITRYN_OK && at < length;)
    {
        uint32_t scalar = 0;
        const size_t n = utf8_scalar(bytes + at, length - at, &scalar);
        const char *entity = NULL;
        size_t entity_length = 0;
        if (!n || (scalar < 0x20 && scalar != 0x9 && scalar != 0xa && scalar != 0xd) ||
            scalar == 0xfffe || scalar == 0xffff)
        {
            entity = (const char *)replacement;
            entity_length = sizeof(replacement);
        }
        else if (scalar == '&' || scalar == '<' || scalar == '>' || scalar == '"' || scalar == 0xd)
        {
            entity = scalar == '&'   ? "&amp;"
                     : scalar == '<' ? "&lt;"
                     : scalar == '>' ? "&gt;"
                     : scalar == '"' ? "&quot;"
                                     : "&#xD;";
            entity_length = strlen(entity);
        }
        const size_t step = n ? n : 1;
        if (entity)
        {
            r = litryn_vector_append(out, bytes + from, at - from);
            r = r == LITRYN_OK ? litryn_vector_append(out, entity, entity_length) : r;
            from = at + step;
        }
        at += step;
    }
    r = r == LITRYN_OK ? litryn_vector_append(out, bytes + from, length - from) : r;
    if (r != LITRYN_OK)
    {
        out->length = was;
    }
    return r;
}

litryn_result litryn_xhtml_init(litryn_xhtml_writer *w, litryn_allocator allocator,
                                litryn_vector *out, size_t limit)
{
    if (!w || !out || out->element_size != 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *w = (litryn_xhtml_writer){.out = out, .limit = limit};
    const litryn_result r =
        litryn_vector_init(&w->open, allocator, sizeof(const char *), _Alignof(const char *));
    w->status = r;
    return r;
}

void litryn_xhtml_release(litryn_xhtml_writer *w)
{
    if (w)
    {
        litryn_vector_destroy(&w->open);
    }
}

/* What `call` made of the writer: the first failure is kept, and the output past its limit is
 * one. */
static litryn_result kept(litryn_xhtml_writer *w, litryn_result r)
{
    if (r == LITRYN_OK && w->out->length > w->limit)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (w->status == LITRYN_OK)
    {
        w->status = r;
    }
    return w->status;
}

static litryn_result put(litryn_xhtml_writer *w, const char *text)
{
    return litryn_vector_append(w->out, text, strlen(text));
}

static litryn_result tag(litryn_xhtml_writer *w, const char *name,
                         const litryn_xhtml_attribute *attributes, size_t count, bool block,
                         bool empty)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    if (!name || (count && !attributes))
    {
        return kept(w, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    litryn_result r = block && (w->open.length || w->out->length) ? put(w, "\n") : LITRYN_OK;
    r = r == LITRYN_OK ? put(w, "<") : r;
    r = r == LITRYN_OK ? put(w, name) : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_xhtml_attribute *a = &attributes[i];
        if (!a->name || (!a->value && a->length))
        {
            return kept(w, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        const size_t length =
            a->length == SIZE_MAX ? (a->value ? strlen((const char *)a->value) : 0) : a->length;
        r = put(w, " ");
        r = r == LITRYN_OK ? put(w, a->name) : r;
        r = r == LITRYN_OK ? put(w, "=\"") : r;
        r = r == LITRYN_OK ? litryn_xml_text(w->out, a->value, length) : r;
        r = r == LITRYN_OK ? put(w, "\"") : r;
    }
    r = r == LITRYN_OK ? put(w, empty ? "/>" : ">") : r;
    if (r == LITRYN_OK && !empty)
    {
        r = litryn_vector_push(&w->open, &name, sizeof(name));
    }
    return kept(w, r);
}

litryn_result litryn_xhtml_open(litryn_xhtml_writer *w, const char *name,
                                const litryn_xhtml_attribute *attributes, size_t count, bool block)
{
    return tag(w, name, attributes, count, block, false);
}

litryn_result litryn_xhtml_void(litryn_xhtml_writer *w, const char *name,
                                const litryn_xhtml_attribute *attributes, size_t count, bool block)
{
    return tag(w, name, attributes, count, block, true);
}

litryn_result litryn_xhtml_close(litryn_xhtml_writer *w)
{
    /* A failed writer writes nothing more, but its elements still close, so a caller closing
     * them all comes to an end. */
    if (w->status != LITRYN_OK)
    {
        w->open.length -= w->open.length != 0;
        return w->status;
    }
    if (!w->open.length)
    {
        return kept(w, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    const char *name = ((const char *const *)w->open.data)[w->open.length - 1];
    litryn_result r = put(w, "</");
    r = r == LITRYN_OK ? put(w, name) : r;
    r = r == LITRYN_OK ? put(w, ">") : r;
    if (r == LITRYN_OK)
    {
        --w->open.length;
    }
    return kept(w, r);
}

litryn_result litryn_xhtml_text(litryn_xhtml_writer *w, const unsigned char *bytes, size_t length)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    return kept(w, litryn_xml_text(w->out, bytes, length));
}

litryn_result litryn_xhtml_markup(litryn_xhtml_writer *w, const unsigned char *bytes, size_t length)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    if (length && !bytes)
    {
        return kept(w, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return kept(w, litryn_vector_append(w->out, bytes, length));
}

litryn_result litryn_xhtml_literal(litryn_xhtml_writer *w, const char *text)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    return kept(w, text ? put(w, text) : LITRYN_ERROR_INVALID_ARGUMENT);
}

size_t litryn_xhtml_depth(const litryn_xhtml_writer *w)
{
    return w->open.length;
}

litryn_result litryn_xhtml_finish(litryn_xhtml_writer *w)
{
    if (w->status == LITRYN_OK && w->open.length)
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return w->status;
}
