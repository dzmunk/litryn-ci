#include "evaluated_html.h"
#include "content_assembly.h"
#include "evaluated_assets.h"
#include "problem_text.h"
#include "snapshot_units.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct writer
{
    litryn_vector bytes;
    litryn_i64 shift; /* What a retained story's source origins moved by. */
    size_t cap, skipped;
    bool skip;
    litryn_result status;
    litryn_vector *units;  /* Optional [start, end) output ranges of reusable snapshot units. */
    litryn_vector *pieces; /* Optional litryn_section_piece: external bytes, not copied. */
    size_t external;       /* Their bytes so far: logical offsets count them. */
    /* Optional (a complete output with pieces): filled buffers, each then a piece, so the buffer
     * is never grown. The buffer then holds only bytes after every piece. */
    litryn_vector *held;
} writer;

/* Where the next byte stands in the output, counting bytes held outside the buffer. */
static size_t at(const writer *w)
{
    return w->bytes.length + w->external;
}

/* Appends one piece, or `count` offsets: in place while the vector has room, as it mostly has. */
static void piece_push(writer *w, litryn_vector *pieces, const litryn_section_piece *piece)
{
    if (w->status != LITRYN_OK)
    {
        return;
    }
    if (pieces->length < pieces->capacity)
    {
        ((litryn_section_piece *)pieces->data)[pieces->length++] = *piece;
        return;
    }
    w->status = litryn_vector_append(pieces, piece, 1);
}

static void offsets_push(writer *w, litryn_vector *offsets, const size_t *values, size_t count)
{
    if (w->status != LITRYN_OK)
    {
        return;
    }
    if (count <= offsets->capacity - offsets->length)
    {
        size_t *to = (size_t *)offsets->data + offsets->length;
        for (size_t k = 0; k < count; ++k)
        {
            to[k] = values[k];
        }
        offsets->length += count;
        return;
    }
    w->status = litryn_vector_append(offsets, values, count);
}

/* With held: the buffer's bytes become a piece of their own, and the buffer starts empty. */
static void flush_block(writer *w)
{
    if (w->status != LITRYN_OK || !w->bytes.length)
    {
        return;
    }
    /* Kept as it is: a buffer handed on before it filled (at a piece) keeps its room, which is
     * at most a block's, rather than copying its bytes to shed it. */
    w->status = litryn_vector_append(w->held, &w->bytes, 1);
    if (w->status != LITRYN_OK)
    {
        return;
    }
    const litryn_section_piece piece = {
        .at = w->external, .length = w->bytes.length, .bytes = w->bytes.data};
    const litryn_allocator allocator = w->bytes.allocator;
    w->external += w->bytes.length;
    w->bytes = (litryn_vector){0};
    w->status = litryn_vector_init(&w->bytes, allocator, 1, 1);
    piece_push(w, w->pieces, &piece);
}

static void append(writer *w, const void *s, size_t n)
{
    /* Most appends are a few bytes into reserved room: copied in place, not through a vector call
     * (the snapshot's millions of small tokens cost half a second at 440 pages that way). */
    if (w->status == LITRYN_OK && !w->skip && n <= w->bytes.capacity - w->bytes.length &&
        n <= w->cap - at(w) - w->skipped)
    {
        if (n)
        {
            memcpy((unsigned char *)w->bytes.data + w->bytes.length, s, n);
            w->bytes.length += n;
        }
        return;
    }
    if (w->status != LITRYN_OK)
    {
        return;
    }
    if (n > w->cap - at(w) - w->skipped)
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    if (w->skip)
    {
        w->skipped += n;
        return;
    }
    /* With held, a full buffer is handed on and the next is a quarter of the output so far (from
     * 64 KiB, to 4 MiB): no byte is copied again, and only the last buffer has room to spare. */
    if (w->held && n > w->bytes.capacity - w->bytes.length)
    {
        const size_t quarter = at(w) / 4 < 4194304 ? at(w) / 4 : 4194304;
        const size_t room = quarter > 65536 ? quarter : 65536;
        flush_block(w);
        if (w->status == LITRYN_OK)
        {
            w->status = litryn_vector_reserve_exact(&w->bytes, n > room ? n : room);
        }
        if (w->status != LITRYN_OK)
        {
            return;
        }
    }
    /* Grow by half rather than double: the output is the publication's largest buffer, and a
     * doubled one would hold up to twice the document at its peak. */
    if (n > w->bytes.capacity - w->bytes.length)
    {
        const size_t need = w->bytes.length + n;
        const size_t half = w->bytes.capacity / 2;
        const size_t grown =
            w->bytes.capacity > SIZE_MAX - half ? SIZE_MAX : w->bytes.capacity + half;
        w->status = litryn_vector_reserve_exact(&w->bytes,
                                                need > grown ? (need > 4096 ? need : 4096) : grown);
        if (w->status != LITRYN_OK)
        {
            return;
        }
    }
    w->status = litryn_vector_append(&w->bytes, s, n);
}

static void raw(writer *w, const char *s)
{
    append(w, s, strlen(s));
}

/* With held: length bytes at bytes, which outlive the output, stand here as a piece (the base64
 * of base64 bytes at bytes when that is nonzero, length its encoded length). */
static void refer(writer *w, const unsigned char *bytes, size_t length, size_t base64)
{
    if (w->status != LITRYN_OK || !length)
    {
        return;
    }
    if (length > w->cap - at(w) - w->skipped)
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    flush_block(w);
    if (w->status == LITRYN_OK)
    {
        const litryn_section_piece piece = {
            .at = at(w), .length = length, .bytes = bytes, .base64 = base64};
        piece_push(w, w->pieces, &piece);
        w->external += length;
    }
}

static char *digits(char s[22], litryn_u64 n)
{
    char *p = s + 22;
    do
    {
        *--p = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    return p;
}

static void number(writer *w, size_t n)
{
    char s[22];
    const char *p = digits(s, n);
    append(w, p, (size_t)(s + 22 - p));
}

static void integer(writer *w, litryn_u64 n)
{
    char s[22];
    const char *p = digits(s, n);
    raw(w, "\"");
    append(w, p, (size_t)(s + 22 - p));
    raw(w, "\"");
}

static void index_value(writer *w, size_t n)
{
    if (n == SIZE_MAX)
    {
        raw(w, "null");
    }
    else
    {
        number(w, n);
    }
}

static void hex_digits(writer *w, const unsigned char *p, size_t n)
{
    static const char digits[] = "0123456789abcdef";
    char block[512];
    size_t used = 0;
    for (size_t i = 0; i < n; ++i)
    {
        block[used++] = digits[p[i] >> 4];
        block[used++] = digits[p[i] & 15u];
        if (used == sizeof(block))
        {
            append(w, block, used);
            used = 0;
        }
    }
    append(w, block, used);
}

static void hex(writer *w, const unsigned char *p, size_t n)
{
    raw(w, "\"");
    hex_digits(w, p, n);
    raw(w, "\"");
}

static void base64_group(char *out, const unsigned char *b)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const unsigned value = ((unsigned)b[0] << 16) | ((unsigned)b[1] << 8) | b[2];
    out[0] = alphabet[value >> 18 & 63u];
    out[1] = alphabet[value >> 12 & 63u];
    out[2] = alphabet[value >> 6 & 63u];
    out[3] = alphabet[value & 63u];
}

static void base64(writer *w, const unsigned char *bytes, size_t length)
{
    char text[512];
    size_t used = 0;
    for (size_t i = 0; i < length; i += 3)
    {
        if (used == sizeof(text))
        {
            append(w, text, used);
            used = 0;
        }
        const size_t left = length - i;
        const unsigned char last[3] = {bytes[i], left > 1 ? bytes[i + 1] : 0, 0};
        base64_group(text + used, left < 3 ? last : bytes + i);
        text[used + 3] = left < 3 ? '=' : text[used + 3];
        text[used + 2] = left < 2 ? '=' : text[used + 2];
        used += 4;
    }
    append(w, text, used);
}

/* Sections with pieces: segments that stand here as they are, one piece of no directory entries. */
static void list_write(writer *w, const litryn_section_list *list)
{
    if (w->status == LITRYN_OK && list->length > w->cap - at(w) - w->skipped)
    {
        w->status = LITRYN_ERROR_LIMIT;
    }
    if (w->status == LITRYN_OK)
    {
        const litryn_section_piece piece = {
            .at = at(w), .length = list->length, .kind = LITRYN_SECTION_LIST_PIECE, .list = list};
        piece_push(w, w->pieces, &piece);
        w->external += list->length;
    }
}

/* The packet: its bytes, or its segments, in sections; a string of its base64 in a complete
 * page, which refers to the bytes where it can. */
static void packet_write(writer *w, const litryn_native_html_parts *native)
{
    const size_t length = native->packet_length;
    if (native->sections && native->packet_segments)
    {
        list_write(w, native->packet_segments);
        return;
    }
    if (native->sections)
    {
        append(w, native->packet, length);
        return;
    }
    raw(w, "\"");
    if (!w->held)
    {
        base64(w, native->packet, length);
    }
    else if (length > SIZE_MAX / 4 * 3 - 2)
    {
        w->status = LITRYN_ERROR_LIMIT;
    }
    else
    {
        /* 4 characters a 3 bytes, padded. */
        refer(w, native->packet, (length + 2) / 3 * 4, length);
    }
    raw(w, "\"");
}

static void origin(writer *w, litryn_authored_origin o)
{
    if (o.source_entry != 0)
    {
        /* In an included file (LANGUAGE §7): no range of this document's bytes. */
        raw(w, "[0,0]");
        return;
    }
    raw(w, "[");
    integer(w, (litryn_u64)o.start + (litryn_u64)(o.length ? w->shift : 0));
    raw(w, ",");
    integer(w, (litryn_u64)o.length);
    raw(w, "]");
}

static void rational(writer *w, litryn_quantity_rational r)
{
    raw(w, "[");
    integer(w, r.numerator);
    raw(w, ",");
    integer(w, r.denominator);
    raw(w, r.negative ? ",true]" : ",false]");
}

static void quantity(writer *w, litryn_quantity q)
{
    raw(w, "{\"kind\":");
    number(w, (size_t)q.kind);
    raw(w, ",\"coefficients\":[");
    switch (q.kind)
    {
        case LITRYN_QUANTITY_SCALAR:
            rational(w, q.as.scalar);
            break;
        case LITRYN_QUANTITY_LENGTH:
            rational(w, q.as.length.absolute);
            raw(w, ",");
            rational(w, q.as.length.em);
            break;
        case LITRYN_QUANTITY_RATIO:
            rational(w, q.as.ratio);
            break;
        case LITRYN_QUANTITY_ANGLE:
            rational(w, q.as.angle);
            break;
    }
    raw(w, "]}");
}

static void value(writer *w, litryn_command_value q)
{
    if (q.type == LITRYN_COMMAND_LIST)
    {
        /* Its items, each a value as a lone input's is written. */
        raw(w, "{\"list\":[");
        size_t cursor = 0;
        litryn_command_value item;
        for (bool first = true; litryn_command_list_next(q.as.string, &cursor, &item);
             first = false)
        {
            raw(w, first ? "" : ",");
            if (litryn_command_type_bytes(item.type))
            {
                raw(w, "{\"bytes\":");
                hex(w, item.as.string.data, item.as.string.length);
                raw(w, "}");
            }
            else if (item.type == LITRYN_COMMAND_BOOLEAN)
            {
                raw(w, item.as.boolean ? "true" : "false");
            }
            else
            {
                quantity(w, item.as.quantity);
            }
        }
        raw(w, "]}");
    }
    else if ((q.type == LITRYN_COMMAND_COLOR || q.type == LITRYN_COMMAND_PAINT) &&
             !q.as.string.length)
    {
        raw(w, "{\"rgb\":");
        number(w, (size_t)q.rgb);
        raw(w, "}");
    }
    else if (litryn_command_type_bytes(q.type))
    {
        raw(w, "{\"bytes\":");
        hex(w, q.as.string.data, q.as.string.length);
        raw(w, "}");
    }
    else if (q.type == LITRYN_COMMAND_BOOLEAN)
    {
        raw(w, q.as.boolean ? "true" : "false");
    }
    else if (q.type == LITRYN_COMMAND_CONTENT)
    {
        /* The authored handle is local to the lowering that allocated it. The field's
         * supplier and the caller identify this input in the publication. */
        raw(w, "{\"ordinal\":");
        number(w, q.as.content.input_ordinal);
        raw(w, ",\"identity\":");
        integer(w, q.as.content.identity);
        raw(w, ",\"version\":");
        integer(w, q.as.content.version);
        raw(w, "}");
    }
    else
    {
        quantity(w, q.as.quantity);
    }
}

static litryn_result context_data(writer *w, const litryn_evaluated_snapshot *v,
                                  litryn_typography_cursor *at, size_t i)
{
    const litryn_typography_context *c = litryn_typography_context_in(v->contexts, at, i);
    const litryn_quantity_rational r = c->values->font_size.absolute;
    /* Native inspector metadata admits 0..1e6 pt without applying a CSS
     * font to the outline surface.
     * Exact coefficients remain below.
     * Long double is display-only; no native value is rounded for inspection. */
    const long double pt = 72.0L * (long double)r.numerator / (long double)r.denominator;
    if (r.negative || r.denominator == 0 || c->values->font_size.em.numerator != 0 || pt < 0.0L ||
        pt > 1000000.0L)
    {
        return LITRYN_ERROR_LIMIT;
    }
    raw(w, "{\"family\":");
    hex(w, litryn_evaluated_text(v, c->values->font_family), c->values->font_family.length);
    raw(w, ",\"language\":");
    hex(w, litryn_evaluated_text(v, c->values->language), c->values->language.length);
    char decimal[48];
    const litryn_u64 scaled = (litryn_u64)(pt * 1000000000.0L + 0.5L);
    (void)snprintf(decimal, sizeof(decimal), "%" PRIu64 ".%09" PRIu64,
                   scaled / UINT64_C(1000000000), scaled % UINT64_C(1000000000));
    raw(w, ",\"pt\":");
    raw(w, decimal);
    raw(w, ",\"exact\":");
    rational(w, r);
    raw(w, ",\"bold\":");
    raw(w, c->values->weight == LITRYN_TYPOGRAPHY_BOLD ? "true" : "false");
    raw(w, ",\"italic\":");
    raw(w, c->values->style == LITRYN_TYPOGRAPHY_ITALIC ? "true" : "false");
    raw(w, ",\"strike\":");
    raw(w, (c->values->decoration & LITRYN_TYPOGRAPHY_STRIKE) != 0 ? "true" : "false");
    raw(w, ",\"suppliers\":[");
    size_t bases[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    litryn_typography_bases(v->contexts, at, i, bases);
    for (size_t j = 0; j < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++j)
    {
        if (j)
        {
            raw(w, ",");
        }
        raw(w, "[");
        number(w, (size_t)c->properties[j].owner.domain);
        raw(w, ",");
        number(w, (size_t)c->properties[j].rank);
        raw(w, ",");
        number(w, (size_t)c->properties[j].contribution);
        raw(w, ",");
        index_value(w, bases[j]);
        raw(w, "]");
    }
    raw(w, "]}");
    return w->status;
}

static litryn_result contexts_data(writer *w, const litryn_evaluated_snapshot *v)
{
    litryn_typography_cursor at = {0};
    for (size_t i = 0; i < v->context_count; ++i)
    {
        if (i)
        {
            raw(w, ",");
        }
        const litryn_result r = context_data(w, v, &at, i);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return w->status;
}

/* Each component's call and occurrence, the component it belongs to (null for none) and the end of
 * those that stand in it (litryn_content_component). */
static void components_data(writer *w, const litryn_evaluated_snapshot *v)
{
    litryn_content_cursor at = {0};
    for (size_t i = 0; i < v->component_count; ++i)
    {
        const litryn_content_component c = litryn_content_component_at(v->records.chunks, &at, i);
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "[");
        number(w, c.call);
        raw(w, ",");
        number(w, c.occurrence);
        raw(w, ",");
        index_value(w, c.parent);
        raw(w, ",");
        number(w, c.end);
        raw(w, "]");
    }
}

static void calls_data(writer *w, const litryn_evaluated_snapshot *v)
{
    litryn_content_cursor at = {0};
    for (size_t i = 0; i < v->call_count; ++i)
    {
        const litryn_content_call c = litryn_content_call_at(v->records.chunks, &at, i);
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "{\"identity\":");
        integer(w, c.identity);
        raw(w, ",\"appearances\":");
        number(w, c.appearances);
        raw(w, ",\"invocation\":");
        origin(w, c.whole);
        raw(w, ",\"name\":");
        origin(w, c.name);
        raw(w, ",\"header\":");
        origin(w, c.header);
        /* A problem's stand-in; absent on every other call. */
        if (c.problem)
        {
            raw(w, ",\"problem\":true");
        }
        /* Its command is a library's, not of the document's setup; absent on every other call. */
        if (c.library)
        {
            raw(w, ",\"library\":true");
        }
        raw(w, ",\"route\":[{\"name\":");
        hex(w, c.definition.data, c.definition.length);
        raw(w, ",\"ordinal\":");
        number(w, c.ordinal);
        raw(w, "}],\"fields\":[");
        for (size_t j = 0; j < c.field_count; ++j)
        {
            const litryn_content_field f =
                litryn_content_field_at(v->records.chunks, &at, c.first_field + j);
            if (j)
            {
                raw(w, ",");
            }
            raw(w, "{\"name\":");
            hex(w, f.name.data, f.name.length);
            raw(w, ",\"type\":");
            number(w, (size_t)f.type);
            raw(w, ",\"presence\":");
            number(w, (size_t)f.input.presence);
            raw(w, ",\"ordered\":");
            raw(w, f.ordered ? "true" : "false");
            raw(w, ",\"default\":");
            if (f.has_default)
            {
                value(w, f.default_value);
            }
            else
            {
                raw(w, "null");
            }
            raw(w, ",\"value\":");
            if (f.input.presence == LITRYN_COMMAND_ABSENT)
            {
                raw(w, "null");
            }
            else
            {
                value(w, f.input.value);
            }
            raw(w, ",\"origin\":");
            if (f.input.has_supplier)
            {
                origin(w, f.input.value_origin);
            }
            else
            {
                raw(w, "null");
            }
            raw(w, "}");
        }
        raw(w, "]}");
    }
}

static litryn_result semantic_data(writer *w, const litryn_evaluated_snapshot *v)
{
    raw(w, "\"text\":\"");
    litryn_text_cursor chunk = {0};
    litryn_vector held;
    litryn_result r = litryn_vector_init(&held, w->bytes.allocator, 1, 1);
    for (size_t i = 0; r == LITRYN_OK && i < v->records.chunk_count; ++i)
    {
        const litryn_text_place *place = litryn_text_place_at(&chunk, v->records.chunks, i);
        const size_t length = place->chunk->byte_count;
        if (length)
        {
            const unsigned char *text;
            r = litryn_text_shown_at(&v->records, &chunk, place->logical, length, &held, &text);
            r = r == LITRYN_OK && !text ? LITRYN_ERROR_INVALID_ARGUMENT : r;
            hex_digits(w, text, r == LITRYN_OK ? length : 0);
        }
    }
    litryn_vector_destroy(&held);
    if (r != LITRYN_OK)
    {
        return r;
    }
    raw(w, "\"");
    raw(w, ",\"paragraphs\":[");
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_text_paragraph p = litryn_text_paragraph_get(&v->records, i);
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "[");
        number(w, p.logical_start);
        raw(w, ",");
        number(w, p.logical_length);
        raw(w, ",");
        number(w, p.first_item);
        raw(w, ",");
        number(w, p.item_count);
        raw(w, ",");
        number(w, p.first_mapping);
        raw(w, ",");
        number(w, p.mapping_count);
        raw(w, "]");
    }
    raw(w, "],\"items\":[");
    litryn_text_cursor item_at = {0};
    for (size_t i = 0; i < v->item_count; ++i)
    {
        const litryn_text_item t = litryn_evaluated_item_at(v, &item_at, i);
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "[");
        number(w, t.logical_start);
        raw(w, ",");
        number(w, t.logical_length);
        raw(w, ",");
        number(w, t.context);
        raw(w, ",");
        number(w, (size_t)t.kind);
        raw(w, "]");
    }
    raw(w, "],\"contexts\":[");
    const litryn_result contexts = contexts_data(w, v);
    if (contexts != LITRYN_OK)
    {
        return contexts;
    }
    raw(w, "],\"components\":[");
    components_data(w, v);
    raw(w, "],\"mappings\":[");
    litryn_evaluated_mapping_cursor mapping_at = {0};
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(v, &mapping_at, i);
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "{\"start\":");
        number(w, m.source.logical_start);
        raw(w, ",\"length\":");
        number(w, m.source.logical_length);
        raw(w, ",\"component\":");
        index_value(w, m.placed.component);
        raw(w, ",\"domain\":");
        number(w, (size_t)m.source.owner.domain);
        raw(w, ",\"occurrence\":");
        number(w, m.source.owner.occurrence);
        raw(w, ",\"referenceCall\":");
        index_value(w, m.placed.reference_call);
        raw(w, ",\"construction\":");
        number(w, m.source.owner.construction);
        raw(w, ",\"context\":");
        number(w, m.source.context);
        raw(w, ",\"source\":");
        origin(w, m.source.origin);
        raw(w, ",\"generated\":[");
        integer(w, (litryn_u64)m.source.generated_start);
        raw(w, ",");
        integer(w, (litryn_u64)m.source.generated_length);
        raw(w, "]}");
    }
    raw(w, "],\"calls\":[");
    calls_data(w, v);
    raw(w, "]");
    return w->status;
}

/* A stretch of the sections that the next ones may refer to, whole. */
static void unit_begin(writer *w)
{
    if (w->units && w->status == LITRYN_OK)
    {
        const size_t here = at(w);
        offsets_push(w, w->units, &here, 1);
    }
}

static void unit_end(writer *w)
{
    unit_begin(w);
}

/* A number held modular, as how far on a position stands is: below zero past its half. */
static void offset(writer *w, size_t n)
{
    raw(w, n > SIZE_MAX / 2 ? "-" : "");
    number(w, n > SIZE_MAX / 2 ? 0 - n : n);
}

litryn_result litryn_evaluated_setup(const litryn_publishing *graph,
                                     const litryn_authored_result *authored,
                                     litryn_authored_origin *out)
{
    litryn_authored_handle setup;
    litryn_authored_handle second;
    *out = (litryn_authored_origin){0};
    const litryn_result s = litryn_publishing_setup(graph, authored, &setup, &second);
    return s == LITRYN_OK && litryn_authored_handle_is_valid(setup)
               ? litryn_authored_result_origin(authored, setup, 0, out)
               : s;
}

typedef struct row_output
{
    const litryn_text_sequence *chunks; /* The view's. */
    const litryn_forward_targets *edits;
    litryn_forward_cursor cursor;
    litryn_content_cursor placed, called;
    litryn_stage_count *work;
    litryn_allocator store;
    writer row;
} row_output;

/* A row's targets, each its start in the row's text and its length. */
static void row_targets(writer *w, row_output *o, const litryn_forward_row_view *row)
{
    raw(w, ",[");
    for (size_t i = 0; w->status == LITRYN_OK && i < row->count; ++i)
    {
        const litryn_forward_interval t =
            litryn_forward_interval_at(o->edits, &o->cursor, row->first + i);
        const size_t start = t.logical_start - row->logical;
        if (t.authority >= litryn_forward_authority_count(o->edits) || start > row->length ||
            t.logical_length > row->length - start)
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        raw(w, i ? "," : "");
        number(w, start);
        raw(w, ",");
        number(w, t.logical_length);
    }
    raw(w, "]");
}

/* The calls a row shows, each that stands in no other of it: its number among them, how many stand
 * in it, itself among them, and how far back the call it belongs to is, zero for none
 * (litryn_content_component). Every other stands in the last of these it is in. */
static void row_calls(writer *w, row_output *o, const litryn_forward_row_view *row)
{
    raw(w, ",[");
    for (size_t k = 0; w->status == LITRYN_OK && k < row->components; ++k)
    {
        const size_t i = row->component + k;
        const litryn_content_component c = litryn_content_component_at(o->chunks, &o->placed, i);
        /* No call is open where a row begins, or where it ends. */
        if (c.parent != SIZE_MAX && c.parent >= row->component &&
            litryn_content_component_at(o->chunks, &o->placed, c.parent).end > i)
        {
            continue;
        }
        if (c.end <= i || c.end > row->component + row->components)
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        raw(w, k ? "," : "");
        number(w, k);
        raw(w, ",");
        number(w, c.end - i);
        raw(w, ",");
        number(w, c.parent == SIZE_MAX ? 0 : i - c.parent);
    }
    raw(w, "]");
}

/* Of each of a row's calls that stands for a problem its number among them and where it is written:
 * its start from the row's source and its length, zero for one in another file. None stands in
 * it. */
static void row_standins(writer *w, row_output *o, const litryn_forward_row_view *row)
{
    bool any = false;
    for (size_t k = 0; w->status == LITRYN_OK && k < row->components; ++k)
    {
        const size_t i = row->component + k;
        const litryn_content_component c = litryn_content_component_at(o->chunks, &o->placed, i);
        const litryn_content_call call = litryn_content_call_at(o->chunks, &o->called, c.call);
        if (!call.problem)
        {
            continue;
        }
        if (c.end != i + 1)
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        const bool here = !call.whole.source_entry && call.whole.length;
        raw(w, any ? "," : ",[");
        number(w, k);
        raw(w, ",");
        offset(w, here ? call.whole.start - row->source : 0);
        raw(w, ",");
        number(w, here ? call.whole.length : 0);
        any = true;
    }
    raw(w, any ? "]" : "");
}

/* A row of a story (PUBLISHING "Update transport"), the same bytes wherever it stands:
 * [bytes, next, targets, calls, stand-ins], what is empty at its end left out. */
static void story_row(writer *w, row_output *o, size_t index)
{
    litryn_forward_row_view row;
    if (!litryn_forward_read_row(o->edits, &o->cursor, index, &row))
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
        return;
    }
    raw(w, "[");
    number(w, row.length);
    raw(w, ",");
    offset(w, row.next);
    if (row.count || row.components)
    {
        row_targets(w, o, &row);
    }
    if (row.components)
    {
        row_calls(w, o, &row);
        row_standins(w, o, &row);
    }
    raw(w, "],");
    if (o->work)
    {
        const size_t entries = litryn_stage_sum(row.count, row.components);
        o->work->made = litryn_stage_sum(litryn_stage_sum(o->work->made, entries), 1);
    }
}

static litryn_result write_row(void *user, size_t index, litryn_section_unit **out)
{
    row_output *o = user;
    writer *w = &o->row;
    w->bytes.length = 0;
    story_row(w, o, index);
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    w->cap -= w->bytes.length;
    return litryn_section_unit_create(o->store, w->bytes.data, w->bytes.length, out);
}

static void story_rows(writer *w, const litryn_native_html_story *story, litryn_stage_count *work)
{
    const litryn_forward_targets *edits = story->edits;
    const size_t rows = litryn_driver_sequence_count(edits->rows.sequence);
    row_output o = {
        .chunks = edits->text, .edits = edits, .work = work, .store = story->written_allocator};
    const litryn_snapshot_written *written = NULL;
    if (w->units && w->pieces && rows && w->status == LITRYN_OK)
    {
        written = story->target_changes ? NULL : story->written;
        if (story->writing && !written)
        {
            if (!*story->writing)
            {
                o.row.cap = w->cap - at(w) - w->skipped;
                w->status = litryn_vector_init(&o.row.bytes, w->bytes.allocator, 1, 1);
                if (w->status == LITRYN_OK)
                {
                    w->status = litryn_snapshot_write_rows(o.store, &edits->rows, story->written,
                                                           story->target_changes, write_row, &o,
                                                           o.row.cap, work, story->writing);
                }
                litryn_vector_destroy(&o.row.bytes);
                /* A failed optional hold costs the next write its reuse. */
                if (w->status == LITRYN_ERROR_OUT_OF_MEMORY)
                {
                    w->status = LITRYN_OK;
                }
            }
            written = *story->writing;
        }
    }
    if (written)
    {
        unit_begin(w);
        list_write(w, &written->list);
        unit_end(w);
    }
    for (size_t i = written ? rows : 0; w->status == LITRYN_OK && i < rows; ++i)
    {
        unit_begin(w);
        story_row(w, &o, i);
        unit_end(w);
    }
}

/* Which publication a snapshot, or an answer about one, is of. */
static void identity_data(writer *w, litryn_evaluated_identity identity)
{
    raw(w, "\"publication\":");
    integer(w, identity.publication);
    raw(w, ",\"evaluation\":");
    integer(w, identity.evaluation);
    raw(w, ",\"sourceId\":");
    integer(w, identity.source_id.value);
    raw(w, ",\"revision\":");
    integer(w, identity.revision);
    raw(w, ",\"sourceLength\":");
    integer(w, (litryn_u64)identity.source_length);
}

/* What staging and editing a story's pages read of it beside its rows: so many targets, whether it
 * has text not placed, whether it is a page's header or footer, its rows, how long their text is
 * and where the first one's source positions count from. */
static void story_head(writer *w, const litryn_native_html_story *story, size_t length)
{
    const litryn_forward_targets *edits = story->edits;
    const size_t rows = edits ? litryn_driver_sequence_count(edits->rows.sequence) : 0;
    litryn_forward_cursor cursor = {0};
    litryn_forward_row_view first = {0};
    if (rows && !litryn_forward_read_row(edits, &cursor, 0, &first))
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
        return;
    }
    raw(w, ",\"targets\":");
    number(w, edits ? litryn_forward_target_count(edits) : 0);
    raw(w, story->overset ? ",\"overset\":true" : ",\"overset\":false");
    if (edits && edits->direct && edits->own.kind == LITRYN_VISUAL_MARGIN_TEXT)
    {
        raw(w, edits->own.footer ? ",\"margin\":\"footer\"" : ",\"margin\":\"header\"");
    }
    raw(w, ",\"rows\":");
    number(w, rows);
    raw(w, ",\"bytes\":");
    number(w, rows ? length : 0);
    raw(w, ",\"start\":");
    offset(w, first.source + (size_t)(story->retained ? story->shift : 0));
}

/* What is told of a story: what story_head tells, and all else, which only an inspection reads. */
enum
{
    STORY_HEAD = 1,
    STORY_TEXT = 2
};

/* One not composed yet has no text. */
static litryn_result story_data(writer *w, const litryn_native_html_story *story,
                                litryn_u64 evaluation, unsigned told)
{
    litryn_evaluated_snapshot v = {0};
    litryn_result r = story->view ? litryn_evaluated_get(story->view, &v) : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        return r;
    }
    raw(w, "{\"id\":");
    hex(w, (const unsigned char *)story->id, strlen(story->id));
    raw(w, ",\"evaluation\":");
    integer(w, story->view && !story->retained ? v.identity.evaluation : evaluation);
    if (told & STORY_HEAD)
    {
        story_head(w, story, v.text_length);
    }
    if (told & STORY_TEXT)
    {
        w->shift = story->retained ? story->shift : 0;
        raw(w, ",");
        r = semantic_data(w, &v);
        w->shift = 0;
    }
    raw(w, "}");
    return r;
}

static litryn_result stories_data(writer *w, const litryn_native_html_story *stories, size_t count,
                                  litryn_u64 evaluation, unsigned told)
{
    raw(w, ",\"stories\":[");
    for (size_t i = 0; i < count; ++i)
    {
        raw(w, i ? "," : "");
        const litryn_result r = story_data(w, &stories[i], evaluation, told);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    raw(w, "]}");
    return w->status;
}

/* A snapshot (version 8), of a publication or of the one story `selected` alone. A complete output
 * has all of it, a publication's sections what staging and editing its pages read: the rest is
 * asked for when somebody looks at it (litryn_evaluated_inspection). */
static litryn_result data(writer *w, litryn_evaluated_identity identity,
                          const litryn_native_html_story *stories, size_t story_count,
                          bool selected, const unsigned char *source,
                          const litryn_native_html_parts *native)
{
    const bool whole = selected || !native->sections;
    raw(w, "{\"version\":8,\"native\":{\"resources\":");
    integer(w, native->resource_namespace);
    raw(w, selected ? ",\"selected\":true" : "");
    raw(w, ",\"publicationWork\":[1");
    for (size_t i = 0; i < 4; ++i)
    {
        raw(w, ",");
        number(w, native->publication_work[i]);
    }
    raw(w, "]");
    raw(w, ",\"packetEncoding\":\"base64-v1\",\"packetLength\":");
    number(w, native->packet_length);

    raw(w, ",\"packet\":");
    if (native->sections)
    {
        raw(w, "null");
    }
    else
    {
        packet_write(w, native);
    }
    raw(w, ",\"relocation\":");
    if (native->relocated)
    {
        raw(w, "[");
        number(w, native->relocation_target);
        raw(w, ",");
        number(w, native->relocation_stop);
        raw(w, "]");
    }
    else
    {
        raw(w, "null");
    }
    raw(w, ",\"relocationFocus\":");
    if (native->relocated && native->relocated_range)
    {
        number(w, native->relocation_focus);
    }
    else
    {
        raw(w, "null");
    }
    if (native->relocated && native->relocation_initial)
    {
        raw(w, ",\"relocationInitial\":true");
    }
    raw(w, native->relocated && native->relocation_reveal ? ",\"relocationReveal\":true"
                                                          : ",\"relocationReveal\":false");
    raw(w, ",\"edits\":");
    if (selected && !stories->edits)
    {
        raw(w, "null");
    }
    else
    {
        raw(w, "[");
        for (size_t i = 0; i < story_count; ++i)
        {
            if (stories[i].edits) /* None is of a story not composed yet. */
            {
                story_rows(w, &stories[i], native->counted);
            }
        }
        raw(w, "null]");
    }
    raw(w, "},");
    raw(w, "\"planReuse\":[3");
    for (size_t i = 0; i < 6; ++i)
    {
        raw(w, ",");
        number(w, native->plan_reuse[i]);
    }
    raw(w, "],");
    raw(w, "\"shapeReuse\":[1,");
    number(w, native->shape_reuse[0]);
    raw(w, ",");
    number(w, native->shape_reuse[1]);
    raw(w, "],");
    raw(w, "\"storyReuse\":[1,");
    number(w, native->story_reuse[0]);
    raw(w, ",");
    number(w, native->story_reuse[1]);
    raw(w, "],");
    raw(w, "\"pageReuse\":[1");
    for (size_t i = 0; i < sizeof(native->page_reuse) / sizeof(*native->page_reuse); ++i)
    {
        raw(w, ",");
        number(w, native->page_reuse[i]);
    }
    raw(w, "],");
    raw(w, "\"paragraphEdits\":[1");
    for (size_t i = 0; i < sizeof(native->paragraph_edits) / sizeof(*native->paragraph_edits); ++i)
    {
        raw(w, ",");
        number(w, native->paragraph_edits[i]);
    }
    raw(w, "],");
    raw(w, "\"pendingPages\":[1,");
    number(w, native->pending_pages);
    for (size_t i = 0; i < sizeof(native->stops) / sizeof(*native->stops); ++i)
    {
        raw(w, ",");
        number(w, native->stops[i]);
    }
    raw(w, "],");
    raw(w, "\"optimizerCpu\":[1");
    for (size_t i = 0; i < 4; ++i)
    {
        raw(w, ",");
        integer(w, native->optimizer_cpu[i]);
    }
    raw(w, "],");
    identity_data(w, identity);
    raw(w, ",\"setup\":");
    if (native->setup.length)
    {
        origin(w, native->setup);
    }
    else
    {
        raw(w, "null");
    }
    if (whole)
    {
        raw(w, ",\"source\":");
        hex(w, source, identity.source_length);
    }
    return stories_data(w, stories, story_count, identity.evaluation,
                        STORY_HEAD | (whole ? STORY_TEXT : 0u));
}

/* Only a section reference can name a unit whose bytes are deferred. */
static void body_bytes(writer *w, const unsigned char *bytes, size_t length)
{
    if (w->status != LITRYN_OK || !length)
    {
        return;
    }
    if (!bytes)
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else if (w->pieces && w->held)
    {
        refer(w, bytes, length, 0);
    }
    else
    {
        append(w, bytes, length);
    }
}

/* What the document element holds. Sections with pieces take a publication's pages as the segments
 * they are; a complete output refers to the bytes, those of neighbouring entries of a unit at
 * once. */
static void body_write(writer *w, const litryn_native_html_parts *native)
{
    if (w->units && w->pieces && native->body)
    {
        list_write(w, native->body);
        return;
    }
    if (!native->body)
    {
        body_bytes(w, native->svg, native->svg_length);
        return;
    }
    for (size_t j = 0; j < native->body->count; ++j)
    {
        const litryn_section_segment *s = native->body->segments[j];
        for (size_t k = 0; k < s->count;)
        {
            const litryn_section_entry *e = &s->entries[k];
            const unsigned char *bytes = litryn_section_entry_bytes(s, k);
            size_t length = 0;
            while (k < s->count && s->entries[k].unit == e->unit &&
                   s->entries[k].offset == e->offset + length)
            {
                length += s->entries[k++].length;
            }
            body_bytes(w, bytes, length);
        }
    }
}

/* Partition of body, snapshot, packet and page table into reuse units, big-endian u64 pairs of
 * kind and length: 0 never reused; 1 the outline definitions, a file's picture definition or a
 * page's paint around its lines; 2 a packet unit; 3 a snapshot unit; 4 the page table, the last
 * unit; 5 a line of a page's paint. The publication's segments say which entries stand for the
 * bytes of units kept from another publication. Bytes between units that hold none (kind 0,
 * empty) have no entry: they are neither reused nor counted, and about one stood before every
 * snapshot unit. */
static bool directory_entry(writer *w, unsigned kind, size_t length)
{
    if (!kind && !length)
    {
        return false;
    }
    unsigned char entry[LITRYN_SECTIONS_ENTRY];
    litryn_section_directory_entry(entry, kind, length);
    append(w, entry, sizeof(entry));
    return true;
}

/* The entries of what stands in the sections as segments, but where these are taken as they are,
 * with their entries. */
static void directory_write(writer *w, const litryn_native_html_parts *native, size_t pages_start,
                            size_t body_end, size_t data_end, const litryn_vector *units,
                            size_t page_table)
{
    const litryn_section_list *body = native->body;
    const litryn_section_list *packet = native->packet_segments;
    size_t walked = (body && w->pieces ? body->count : 0) + (packet ? packet->count : 0);
    size_t at = LITRYN_SECTIONS_HEADER;
    size_t entries = 0;
    if (body)
    {
        entries += directory_entry(w, 0, pages_start - at);
        at = pages_start + body->length;
    }
    for (size_t j = 0; body && !w->pieces && j < body->count; ++j)
    {
        const litryn_section_segment *s = body->segments[j];
        for (size_t k = 0; k < s->count; ++k)
        {
            entries += directory_entry(w, s->entries[k].kind, s->entries[k].length);
        }
    }
    entries += directory_entry(w, 0, body_end - at);
    at = body_end;
    const size_t *ranges = units->data;
    const litryn_section_piece *pieces = w->pieces ? w->pieces->data : NULL;
    const size_t count = w->pieces ? w->pieces->length : 0;
    size_t next = 0;
    for (size_t i = 0; i + 1 < units->length; i += 2)
    {
        entries += directory_entry(w, 0, ranges[i] - at);
        while (next < count && pieces[next].at < ranges[i])
        {
            ++next;
        }
        if (next < count && pieces[next].at == ranges[i] &&
            pieces[next].kind == LITRYN_SECTION_LIST_PIECE)
        {
            walked = litryn_stage_sum(walked, pieces[next++].list->count);
        }
        else
        {
            entries += directory_entry(w, 3, ranges[i + 1] - ranges[i]);
        }
        at = ranges[i + 1];
    }
    entries += directory_entry(w, 0, data_end - at);
    size_t previous = 0;
    for (size_t i = 0; !packet && native->packet_ends && i < native->packet_end_count; ++i)
    {
        entries += directory_entry(w, 2, native->packet_ends[i] - previous);
        previous = native->packet_ends[i];
    }
    if (!packet && !native->packet_ends)
    {
        entries += directory_entry(w, 2, native->packet_length);
    }
    entries += directory_entry(w, 4, page_table);
    if (native->counted)
    {
        native->counted->encoded = litryn_stage_sum(native->counted->encoded, entries);
        native->counted->walked = litryn_stage_sum(native->counted->walked, walked);
    }
}

/* The page table (PUBLISHING "Update transport"): big-endian u64 page count and run count, then
 * per run of pages in one state a u64 page count and the u64 state word: bit 0 exact, else
 * pending; bit 2 pending with no paint, drawn blank (litryn_native_html_parts.page_states). A
 * document whose pages are all exact is one run. */
static void be64(unsigned char *at, litryn_u64 value)
{
    for (size_t j = 8; j > 0; --j)
    {
        at[j - 1] = (unsigned char)(value & 255);
        value >>= 8;
    }
}

static unsigned page_word(const litryn_native_html_parts *native, size_t i)
{
    const unsigned state =
        native->pending_pages && native->page_states ? native->page_states[i] : 0u;
    return (state & 1u ? 0u : 1u) | (state & 2u ? 4u : 0u);
}

static size_t page_table_write(writer *w, const litryn_native_html_parts *native)
{
    const size_t pages = native->pages;
    size_t runs = 0;
    for (size_t i = 0; i < pages; ++i)
    {
        runs += !i || page_word(native, i) != page_word(native, i - 1);
    }
    unsigned char head[16];
    be64(head, pages);
    be64(head + 8, runs);
    append(w, head, sizeof(head));
    for (size_t i = 0; i < pages;)
    {
        const unsigned word = page_word(native, i);
        size_t end = i + 1;
        while (end < pages && page_word(native, end) == word)
        {
            ++end;
        }
        unsigned char run[16];
        be64(run, end - i);
        be64(run + 8, word);
        append(w, run, sizeof(run));
        i = end;
    }
    return sizeof(head) + runs * 16;
}

static litryn_result html(litryn_allocator allocator, const unsigned char *source,
                          size_t source_length, size_t output_cap, litryn_vector *out,
                          const litryn_native_html_parts *native,
                          litryn_evaluated_identity identity,
                          const litryn_native_html_story *stories, size_t story_count,
                          bool selected)
{
    if (!out || output_cap == 0 || (source_length != 0 && source == NULL) ||
        source_length != identity.source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer w = {.cap = output_cap, .status = LITRYN_OK};
    litryn_result status = litryn_vector_init(&w.bytes, allocator, 1, 1);
    if (status == LITRYN_OK && native->expected_length)
    {
        /* The last output's size and a margin: an edit that adds a few bytes would otherwise grow
         * the whole buffer by half, copying it, at the end of the write. */
        const size_t expected = native->expected_length;
        const size_t margin = expected / 64 > 65536 ? expected / 64 : 65536;
        const size_t wanted = expected > SIZE_MAX - margin ? SIZE_MAX : expected + margin;
        status = litryn_vector_reserve_exact(&w.bytes, wanted < output_cap ? wanted : output_cap);
        if (status != LITRYN_OK)
        {
            litryn_vector_destroy(&w.bytes);
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const bool sections = native->sections;
    if (!sections && native->pieces && native->held)
    {
        w.pieces = native->pieces;
        w.held = native->held;
    }
    size_t pages_start = 0;
    size_t body_end = 0;
    size_t data_end = 0;
    size_t packet_end = 0;
    size_t complete_size = 0;
    litryn_vector units = {0};
    if (sections)
    {
        status = litryn_vector_init(&units, allocator, sizeof(size_t), _Alignof(size_t));
        if (status != LITRYN_OK)
        {
            litryn_vector_destroy(&w.bytes);
            return status;
        }
        w.units = &units;
        w.pieces = native->pieces;
        static const unsigned char header[LITRYN_SECTIONS_HEADER] = "LITRYNU3";
        if (output_cap < sizeof(header))
        {
            litryn_vector_destroy(&units);
            litryn_vector_destroy(&w.bytes);
            return LITRYN_ERROR_LIMIT;
        }
        append(&w, header, sizeof(header));
        w.skip = true;
    }
    raw(&w, "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><meta "
            "http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; script-src "
            "'unsafe-inline'");
    raw(&w, " 'self' 'wasm-unsafe-eval'; connect-src 'self';");
    raw(&w, " style-src 'unsafe-inline'; img-src data:; font-src 'none'; base-uri 'none'; "
            "form-action 'none'\"><meta name=\"viewport\" "
            "content=\"width=device-width\"><title>Litryn preview</title><style>");
    for (size_t i = 0; i < sizeof(litryn_preview_css) / sizeof(*litryn_preview_css); ++i)
    {
        raw(&w, litryn_preview_css[i]);
    }
    raw(&w, "#document "
            "section[data-page]{background:white;margin:32px;padding:24px;width:max-content}"
            /* A spread's pages side by side (LANGUAGE §7), each still its own section: the
             * text_svg spread place in custom properties, margins collapsing to it. */
            "#document section[data-spread]{position:relative;padding:0;left:var(--spread-left)}"
            "#document section[data-spread=first],#document "
            "section[data-spread=next]{margin-bottom:0}#document "
            "section[data-spread=first]{margin-top:calc(32px + var(--spread-rise))}#document "
            "section[data-spread=next],#document "
            "section[data-spread=last]{margin-top:var(--spread-rise)}#document "
            "section[data-spread=last]{margin-bottom:calc(32px + var(--spread-tail))}"
            /* The editor centres the box around a spread's pages, or starts it at the left edge
             * when it is wider than the pane, so that every page can be scrolled to. */
            "html[data-litryn-editor] #document "
            "section[data-spread]{left:0;margin-left:calc(max(0px,50% - var(--spread-half)) + "
            "var(--spread-left));margin-right:0}"
            "html[data-litryn-editor] #document "
            "section[data-spread=first]{margin-top:calc(24px + var(--spread-rise))}"
            "html[data-litryn-editor] #document "
            "section[data-spread=next],html[data-litryn-editor] #document "
            "section[data-spread=last]{margin-top:var(--spread-rise)}html[data-litryn-editor] "
            "#document section[data-spread=last]{margin-bottom:calc(24px + "
            "var(--spread-tail))}html[data-litryn-editor] #document "
            "section[data-spread=first],html[data-litryn-editor] #document "
            "section[data-spread=next]{margin-bottom:0}#"
            "document "
            "svg.page{overflow:visible;display:block}"
            /* In the editor the page's paper alone is white: what stands off it is drawn on the
             * pasteboard round it, where it is selected and dragged back. */
            "html[data-litryn-editor] #document section[data-page]{background:transparent}"
            ".native-highlight{fill:#ffbf0080;stroke:none;"
            "pointer-events:none}");
    /* A problem's mark: its stand-in boxed in the problem colour (LANGUAGE "Problems and their
     * stand-ins"), over the page and never in output. */
    char mark[128];
    (void)snprintf(mark, sizeof(mark),
                   ".native-problem{fill:#%06X1f;stroke:#%06X;stroke-width:1px;"
                   "vector-effect:non-scaling-stroke;pointer-events:none}",
                   (unsigned)LITRYN_PROBLEM_COLOR, (unsigned)LITRYN_PROBLEM_COLOR);
    raw(&w, mark);
    raw(&w, "</style>");
    w.skip = false;
    raw(&w, "<header>");
    if (!selected)
    {
        raw(&w, "Live publication — native pages and story composition");
    }
    else if (*stories->id)
    {
        raw(&w, stories->overset ? "Selected story — overset text is not painted"
                                 : "Selected story — native frame layout");
    }
    else
    {
        raw(&w, stories->edits ? "Native visual edit reference — in-memory source — SVG outlines; "
                                 "forwarded Text caret/range editing"
                               : "Native document — read-only inspection — SVG outlines");
    }
    raw(&w, "</header><main><article id=\"document\" tabindex=\"0\" aria-label=\"Read-only "
            "evaluated document\">");
    pages_start = at(&w);
    if (w.status == LITRYN_OK)
    {
        body_write(&w, native);
    }

    raw(&w,
        "</article><aside><h1>Component inspection</h1><p>Native evaluation is finished. "
        "Inspection never executes Lua.</p><button id=\"clear\">Clear selection</button><nav "
        "id=\"components\" aria-label=\"Component occurrences\"></nav><section id=\"inspector\" "
        "aria-live=\"polite\"></section><pre id=\"source\" "
        "tabindex=\"0\"></pre></aside></main>");
    body_end = at(&w);
    w.skip = sections;
    raw(&w, "<script type=\"application/json\" id=\"snapshot\">");
    w.skip = false;
    if (status == LITRYN_OK)
    {
        status = data(&w, identity, stories, story_count, selected, source, native);
    }
    data_end = at(&w);
    if (sections)
    {
        packet_write(&w, native);
    }
    packet_end = at(&w);
    w.skip = sections;
    raw(&w, "</script><script>");
    for (size_t i = 0; i < sizeof(litryn_native_js) / sizeof(*litryn_native_js); ++i)
    {
        raw(&w, litryn_native_js[i]);
    }
    for (size_t i = 0; i < sizeof(litryn_preview_js) / sizeof(*litryn_preview_js); ++i)
    {
        raw(&w, litryn_preview_js[i]);
    }
    raw(&w, "</script></html>");
    if (sections && w.status == LITRYN_OK)
    {
        const size_t binary_length = packet_end - data_end;
        const size_t encoded = ((binary_length + 2) / 3) * 4;
        /* Complete HTML uses quoted base64 instead of null + binary bytes. */
        const size_t base = data_end - LITRYN_SECTIONS_HEADER + w.skipped;
        if (base > w.cap - LITRYN_SECTIONS_HEADER ||
            encoded - 2 > w.cap - LITRYN_SECTIONS_HEADER - base)
        {
            w.status = LITRYN_ERROR_LIMIT;
        }
        else
        {
            complete_size = base + encoded - 2;
        }
    }
    size_t directory = 0;
    if (status == LITRYN_OK && sections && w.status == LITRYN_OK)
    {
        w.skip = false;
        const size_t page_table = page_table_write(&w, native);
        const size_t before = w.bytes.length;
        directory_write(&w, native, pages_start, body_end, data_end, &units, page_table);
        directory = w.bytes.length - before;
    }
    litryn_vector_destroy(&units);
    if (status == LITRYN_OK)
    {
        status = w.status;
    }
    if (status == LITRYN_OK)
    {
        if (sections)
        {
            const size_t lengths[] = {body_end - LITRYN_SECTIONS_HEADER, data_end - body_end,
                                      packet_end - data_end, complete_size, directory};
            unsigned char *header = w.bytes.data;
            for (size_t i = 0; i < 5; ++i)
            {
                litryn_u64 value = lengths[i];
                for (size_t j = 8; j > 0; --j)
                {
                    header[8 + i * 8 + j - 1] = (unsigned char)(value & 255);
                    value >>= 8;
                }
            }
        }
        *out = w.bytes;
    }
    else
    {
        litryn_vector_destroy(&w.bytes);
    }
    return status;
}

litryn_result litryn_evaluated_native_html(litryn_allocator a,
                                           const litryn_native_html_story *story,
                                           const unsigned char *source, size_t source_length,
                                           const litryn_native_html_parts *parts, size_t cap,
                                           litryn_vector *out)
{
    if (!story || !story->id || (story->edits && story->edits->view != story->view) || !parts ||
        !parts->packet || !parts->packet_length || (!parts->svg && parts->svg_length) ||
        !parts->resource_namespace)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v;
    const litryn_result r = litryn_evaluated_get(story->view, &v);
    if (r != LITRYN_OK)
    {
        return r;
    }
    return html(a, source, source_length, cap, out, parts, v.identity, story, 1, true);
}

/* Refuses two stories of one id. */
static litryn_result ids_apart(litryn_allocator a, const litryn_native_html_story *stories,
                               size_t count)
{
    size_t slots = 4;
    while (slots / 2 < count)
    {
        if (slots > SIZE_MAX / 2 / sizeof(size_t))
        {
            return LITRYN_ERROR_LIMIT;
        }
        slots *= 2;
    }
    size_t *held = NULL; /* 1 + a story, at the first free slot from its id's. */
    litryn_result r = litryn_allocate(a, slots * sizeof(*held), _Alignof(size_t), (void **)&held);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(held, 0, slots * sizeof(*held));
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_u64 hash = 0;
        for (const char *c = stories[i].id; *c; ++c)
        {
            hash = litryn_section_hash_mix(hash, (unsigned char)*c);
        }
        size_t at = (size_t)hash & (slots - 1);
        while (held[at] && strcmp(stories[held[at] - 1].id, stories[i].id))
        {
            at = (at + 1) & (slots - 1);
        }
        r = held[at] ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
        held[at] = i + 1;
    }
    litryn_deallocate(a, held, slots * sizeof(*held), _Alignof(size_t));
    return r;
}

litryn_result litryn_evaluated_publication_html(
    litryn_allocator a, litryn_evaluated_identity identity, const litryn_native_html_story *stories,
    size_t count, const unsigned char *source, size_t length, const litryn_native_html_parts *parts,
    size_t cap, litryn_vector *out)
{
    if (!stories || !parts || !parts->packet_length ||
        (parts->packet_segments ? !parts->sections || !parts->pieces ||
                                      parts->packet_segments->length != parts->packet_length
                                : !parts->packet) ||
        (!parts->svg && parts->svg_length) || !parts->resource_namespace || !identity.publication ||
        !identity.evaluation || !identity.source_id.value || !identity.revision ||
        identity.source_length != length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t components = 0;
    size_t targets = 0;
    size_t text = 0;
    size_t paragraphs = 0;
    size_t items = 0;
    size_t mappings = 0;
    size_t calls = 0;
    size_t contexts = 0;
    const litryn_source *owner = NULL;
    const litryn_authored_result *authored = NULL;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_html_story *story = &stories[i];
        if (!story->id || !*story->id || !story->view != !story->edits ||
            (story->view && story->edits->view != story->view))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!story->view)
        {
            continue;
        }
        litryn_evaluated_snapshot v;
        litryn_result r = litryn_evaluated_get(story->view, &v);
        if (r != LITRYN_OK)
        {
            return r;
        }
        /* Every current story shares one owner. */
        if (!v.story_source || !v.story_authored ||
            v.identity.source_id.value != identity.source_id.value ||
            (!story->retained &&
             (v.identity.publication != identity.publication ||
              v.identity.revision != identity.revision || v.identity.source_length != length ||
              (owner && (v.story_source != owner || v.story_authored != authored)))))
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
        if (!story->retained)
        {
            owner = v.story_source;
            authored = v.story_authored;
        }
/* No fixed ceiling on a publication's counts (DEVELOPMENT "No artificial limits"): summing them
 * must only not wrap. */
#define COUNT(total, n, limit) \
    do \
    { \
        if ((n) > (limit) - (total)) \
        { \
            return LITRYN_ERROR_LIMIT; \
        } \
        (total) += (n); \
    } while (0)
        COUNT(components, v.component_count, SIZE_MAX);
        COUNT(targets, litryn_forward_target_count(story->edits), SIZE_MAX);
        COUNT(text, v.text_length, SIZE_MAX);
        COUNT(paragraphs, v.paragraph_count, SIZE_MAX);
        COUNT(items, v.item_count, SIZE_MAX);
        COUNT(mappings, v.mapping_count, SIZE_MAX);
        COUNT(calls, v.call_count, SIZE_MAX);
        COUNT(contexts, v.context_count, SIZE_MAX);
#undef COUNT
    }
    const litryn_result apart = ids_apart(a, stories, count);
    if (apart != LITRYN_OK)
    {
        return apart;
    }
    return html(a, source, length, cap, out, parts, identity, stories, count, false);
}

litryn_result litryn_evaluated_inspection(litryn_allocator a, litryn_evaluated_identity identity,
                                          const litryn_native_html_story *stories, size_t count,
                                          const unsigned char *source, size_t cap,
                                          litryn_vector *out)
{
    writer w = {.cap = cap};
    litryn_result r = litryn_vector_init(&w.bytes, a, 1, 1);
    if (r != LITRYN_OK)
    {
        return r;
    }
    raw(&w, "{\"version\":8,");
    identity_data(&w, identity);
    raw(&w, ",\"source\":");
    hex(&w, source, identity.source_length);
    r = stories_data(&w, stories, count, identity.evaluation, STORY_TEXT);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&w.bytes);
        return r;
    }
    *out = w.bytes;
    return LITRYN_OK;
}
