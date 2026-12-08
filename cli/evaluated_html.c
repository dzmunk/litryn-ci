#include "evaluated_html.h"
#include "evaluated_assets.h"
#include "problem_text.h"
#include <inttypes.h>
#include <stdarg.h>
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
    if (w->status == LITRYN_OK)
    {
        w->status = litryn_vector_append(w->pieces, &piece, 1);
    }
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
        w->status = litryn_vector_append(w->pieces, &piece, 1);
        w->external += length;
    }
}

litryn_result litryn_section_unit_create(litryn_allocator a, const unsigned char *bytes,
                                         size_t length, litryn_section_unit **out)
{
    if (length > SIZE_MAX - sizeof(litryn_section_unit))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_section_unit *u = NULL;
    const litryn_result made =
        litryn_allocate(a, sizeof(*u) + length, _Alignof(litryn_section_unit), (void **)&u);
    if (made != LITRYN_OK)
    {
        return made;
    }
    *u = (litryn_section_unit){.allocator = a, .references = 1, .length = length};
    if (length)
    {
        memcpy(u + 1, bytes, length);
    }
    *out = u;
    return LITRYN_OK;
}

void litryn_section_unit_hold(litryn_section_unit *u)
{
    ++u->references;
}

void litryn_section_unit_drop(litryn_section_unit *u)
{
    if (u && !--u->references)
    {
        litryn_deallocate(u->allocator, u, sizeof(*u) + u->length, _Alignof(litryn_section_unit));
    }
}

/* Sections: a unit's bytes, which outlive the output, stand here as a piece of `kind` the output
 * holds a reference for, instead of a copy. */
static void refer_unit(writer *w, litryn_section_unit *u, unsigned kind)
{
    if (w->status != LITRYN_OK || w->skip || !u->length)
    {
        return;
    }
    if (u->length > w->cap - at(w) - w->skipped)
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    const litryn_section_piece piece = {.at = at(w),
                                        .length = u->length,
                                        .bytes = litryn_section_unit_bytes(u),
                                        .kind = kind,
                                        .held = u};
    w->status = litryn_vector_append(w->pieces, &piece, 1);
    w->external += u->length;
}

/* Decimal digits of n before s + 22, returning where they begin; no formatted print, since
 * these run for every record of a publication. */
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

static void hex(writer *w, const unsigned char *p, size_t n)
{
    raw(w, "\"");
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
    raw(w, "\"");
}

/* Base64 streamed across the packet's units: up to two bytes wait for the next unit. */
typedef struct base64_writer
{
    writer *output;
    unsigned char pending[3];
    size_t count;
} base64_writer;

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

static void base64_feed(base64_writer *p, const unsigned char *bytes, size_t length)
{
    char text[512];
    size_t used = 0;
    size_t i = 0;
    while (p->count && p->count < 3 && i < length)
    {
        p->pending[p->count++] = bytes[i++];
    }
    if (p->count == 3)
    {
        base64_group(text, p->pending);
        used = 4;
        p->count = 0;
    }
    for (; length - i >= 3; i += 3)
    {
        if (used == sizeof(text))
        {
            append(p->output, text, used);
            used = 0;
        }
        base64_group(text + used, bytes + i);
        used += 4;
    }
    append(p->output, text, used);
    while (i < length)
    {
        p->pending[p->count++] = bytes[i++];
    }
}

static void base64_finish(base64_writer *p)
{
    if (!p->count)
    {
        return;
    }
    const size_t pending = p->count;
    while (p->count < 3)
    {
        p->pending[p->count++] = 0;
    }
    char text[4];
    base64_group(text, p->pending);
    text[3] = '=';
    if (pending == 1)
    {
        text[2] = '=';
    }
    append(p->output, text, 4);
    p->count = 0;
}

/* The packet's raw bytes, unit by unit: a kept unit's retained bytes (in binary output referred
 * to when the writer collects pieces), every other unit's from the packet. Base64 in a complete
 * page; in binary output `ends` receives the end of each unit relative to the packet's start. */
static void packet_text(writer *w, const litryn_native_html_parts *native, bool binary,
                        litryn_vector *ends)
{
    const unsigned char *bytes = native->packet;
    const size_t length = native->packet_length;
    if (!binary)
    {
        raw(w, "\"");
    }
    if (!binary && w->held && !native->packet_reuse)
    {
        /* The packet itself, written out as its base64 (4 characters a 3 bytes, padded). */
        if (length > SIZE_MAX / 4 * 3 - 2)
        {
            w->status = LITRYN_ERROR_LIMIT;
            return;
        }
        refer(w, bytes, (length + 2) / 3 * 4, length);
        raw(w, "\"");
        return;
    }
    base64_writer b = {.output = w};
    const size_t start = at(w);
    const size_t units = native->packet_ends ? native->packet_end_count : 1;
    size_t i = 0;
    size_t absent = 0; /* Bytes of units the packet leaves out before i: i - absent is in bytes. */
    for (size_t unit = 0; unit < units && w->status == LITRYN_OK; ++unit)
    {
        const size_t end = native->packet_ends ? native->packet_ends[unit] : length;
        const litryn_native_html_kept_unit *kept =
            native->packet_reuse && native->packet_reuse[unit].bytes ? &native->packet_reuse[unit]
                                                                     : NULL;
        const unsigned char *data = kept ? kept->bytes : bytes + i - absent;
        const size_t count = kept ? kept->length : end - i;
        if (kept && kept->absent)
        {
            absent += end - i;
        }
        if (!binary)
        {
            base64_feed(&b, data, count);
        }
        else if (kept && w->pieces && kept->external && !w->skip)
        {
            if (count > w->cap - at(w) - w->skipped)
            {
                w->status = LITRYN_ERROR_LIMIT;
            }
            else
            {
                const litryn_section_piece piece = {
                    .at = at(w), .length = count, .unit = unit, .bytes = data, .kind = 2};
                w->status = litryn_vector_append(w->pieces, &piece, 1);
                w->external += count;
            }
        }
        else
        {
            append(w, data, count);
        }
        i = end;
        if (binary && ends && w->status == LITRYN_OK)
        {
            const size_t unit_end = at(w) - start;
            w->status = litryn_vector_append(ends, &unit_end, 1);
        }
    }
    if (!binary)
    {
        base64_finish(&b);
        raw(w, "\"");
    }
}

static void slice(writer *w, const litryn_evaluated_snapshot *v, litryn_evaluated_bytes b)
{
    hex(w, b.length == 0 ? NULL : v->bytes + b.offset, b.length);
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

static void value(writer *w, const litryn_evaluated_snapshot *v, litryn_command_value q,
                  litryn_evaluated_bytes s)
{
    if (q.type == LITRYN_COMMAND_LIST)
    {
        /* Its items, each a value as a lone input's is written. */
        const litryn_command_bytes list = {.data = s.length ? v->bytes + s.offset : NULL,
                                           .length = s.length};
        raw(w, "{\"list\":[");
        size_t cursor = 0;
        litryn_command_value item;
        for (bool first = true; litryn_command_list_next(list, &cursor, &item); first = false)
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
    else if ((q.type == LITRYN_COMMAND_COLOR || q.type == LITRYN_COMMAND_PAINT) && !s.length)
    {
        raw(w, "{\"rgb\":");
        number(w, (size_t)q.rgb);
        raw(w, "}");
    }
    else if (litryn_command_type_bytes(q.type))
    {
        raw(w, "{\"bytes\":");
        slice(w, v, s);
        raw(w, "}");
    }
    else if (q.type == LITRYN_COMMAND_BOOLEAN)
    {
        raw(w, q.as.boolean ? "true" : "false");
    }
    else if (q.type == LITRYN_COMMAND_CONTENT)
    {
        raw(w, "{\"ordinal\":");
        number(w, q.as.content.input_ordinal);
        raw(w, ",\"identity\":");
        integer(w, q.as.content.identity);
        raw(w, ",\"version\":");
        integer(w, q.as.content.version);
        raw(w, ",\"handle\":");
        number(w, q.as.content.content.index);
        raw(w, "}");
    }
    else
    {
        quantity(w, q.as.quantity);
    }
}

static litryn_result contexts_data(writer *w, const litryn_evaluated_snapshot *v)
{
    for (size_t i = 0; i < v->context_count; ++i)
    {
        const litryn_typography_context c = v->contexts[i];
        const litryn_quantity_rational r = c.values->font_size.absolute;
        /* Native inspector metadata admits 0..1e6 pt without applying a CSS
         * font to the outline surface.
         * Exact coefficients remain below.
         * Long double is display-only; no native value is rounded for inspection. */
        const long double pt = 72.0L * (long double)r.numerator / (long double)r.denominator;
        if (r.negative || r.denominator == 0 || c.values->font_size.em.numerator != 0 ||
            pt < 0.0L || pt > 1000000.0L)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "{\"family\":");
        hex(w, v->context_text + c.values->font_family.offset, c.values->font_family.length);
        raw(w, ",\"language\":");
        hex(w, v->context_text + c.values->language.offset, c.values->language.length);
        char decimal[48];
        const litryn_u64 scaled = (litryn_u64)(pt * 1000000000.0L + 0.5L);
        (void)snprintf(decimal, sizeof(decimal), "%" PRIu64 ".%09" PRIu64,
                       scaled / UINT64_C(1000000000), scaled % UINT64_C(1000000000));
        raw(w, ",\"pt\":");
        raw(w, decimal);
        raw(w, ",\"exact\":");
        rational(w, r);
        raw(w, ",\"bold\":");
        raw(w, c.values->weight == LITRYN_TYPOGRAPHY_BOLD ? "true" : "false");
        raw(w, ",\"italic\":");
        raw(w, c.values->style == LITRYN_TYPOGRAPHY_ITALIC ? "true" : "false");
        raw(w, ",\"strike\":");
        raw(w, (c.values->decoration & LITRYN_TYPOGRAPHY_STRIKE) != 0 ? "true" : "false");
        raw(w, ",\"suppliers\":[");
        for (size_t j = 0; j < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++j)
        {
            if (j)
            {
                raw(w, ",");
            }
            raw(w, "[");
            number(w, (size_t)c.properties[j].owner.domain);
            raw(w, ",");
            number(w, (size_t)c.properties[j].rank);
            raw(w, ",");
            number(w, (size_t)c.properties[j].contribution);
            raw(w, ",");
            index_value(w, litryn_typography_basis(v->contexts, v->context_count, i,
                                                   (litryn_typography_property)j));
            raw(w, "]");
        }
        raw(w, "]}");
    }
    return w->status;
}

/* Whether contexts_data writes the same bytes for both views: every value it writes compared.
 * A context whose properties record and parent equal the other's, below a prefix of such
 * contexts, writes the same suppliers: its basis walks read only its ancestors, which stand
 * before it (litryn_typography_basis), so its properties are not compared one by one. */
static bool contexts_equal(const litryn_evaluated_snapshot *x, const litryn_evaluated_snapshot *y)
{
    if (x->context_count != y->context_count)
    {
        return false;
    }
    if (x->contexts == y->contexts && x->context_text == y->context_text)
    {
        return true; /* One store's contexts, held by both views. */
    }
    bool same_prefix = true;
    for (size_t i = 0; i < x->context_count; ++i)
    {
        const litryn_typography_values *a = x->contexts[i].values;
        const litryn_typography_values *b = y->contexts[i].values;
        const litryn_quantity_rational p = a->font_size.absolute;
        const litryn_quantity_rational q = b->font_size.absolute;
        if (p.numerator != q.numerator || p.denominator != q.denominator ||
            p.negative != q.negative || a->font_size.em.numerator != b->font_size.em.numerator ||
            a->font_family.length != b->font_family.length ||
            a->language.length != b->language.length ||
            (a->weight == LITRYN_TYPOGRAPHY_BOLD) != (b->weight == LITRYN_TYPOGRAPHY_BOLD) ||
            (a->style == LITRYN_TYPOGRAPHY_ITALIC) != (b->style == LITRYN_TYPOGRAPHY_ITALIC) ||
            ((a->decoration ^ b->decoration) & LITRYN_TYPOGRAPHY_STRIKE) != 0 ||
            (a->font_family.length &&
             memcmp(x->context_text + a->font_family.offset,
                    y->context_text + b->font_family.offset, a->font_family.length)) ||
            (a->language.length &&
             memcmp(x->context_text + a->language.offset, y->context_text + b->language.offset,
                    a->language.length)))
        {
            return false;
        }
        same_prefix =
            same_prefix && x->contexts[i].parent == y->contexts[i].parent &&
            (x->contexts[i].properties == y->contexts[i].properties ||
             !memcmp(x->contexts[i].properties, y->contexts[i].properties,
                     LITRYN_TYPOGRAPHY_PROPERTY_COUNT * sizeof(*x->contexts[i].properties)));
        for (size_t j = 0; !same_prefix && j < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++j)
        {
            const litryn_typography_provenance *s = &x->contexts[i].properties[j];
            const litryn_typography_provenance *t = &y->contexts[i].properties[j];
            if (s->owner.domain != t->owner.domain || s->rank != t->rank ||
                s->contribution != t->contribution ||
                litryn_typography_basis(x->contexts, x->context_count, i,
                                        (litryn_typography_property)j) !=
                    litryn_typography_basis(y->contexts, y->context_count, i,
                                            (litryn_typography_property)j))
            {
                return false;
            }
        }
    }
    return true;
}

litryn_result litryn_snapshot_contexts_match(const litryn_evaluated_view *last,
                                             const litryn_evaluated_view *now, bool *equal)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || !equal || litryn_evaluated_get(last, &x) != LITRYN_OK ||
        litryn_evaluated_get(now, &y) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *equal = contexts_equal(&x, &y);
    return LITRYN_OK;
}

static void components_data(writer *w, const litryn_evaluated_snapshot *v)
{
    for (size_t i = 0; i < v->component_count; ++i)
    {
        const litryn_evaluated_component c = v->components[i];
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "[");
        number(w, c.call);
        raw(w, ",");
        index_value(w, c.parent);
        raw(w, ",");
        number(w, c.outermost);
        raw(w, ",");
        number(w, c.end);
        raw(w, ",");
        number(w, c.occurrence);
        raw(w, "]");
    }
}

static void calls_data(writer *w, const litryn_evaluated_snapshot *v)
{
    for (size_t i = 0; i < v->call_count; ++i)
    {
        const litryn_evaluated_call c = v->calls[i];
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "{\"identity\":");
        integer(w, c.identity);
        raw(w, ",\"appearances\":");
        number(w, c.occurrence_count);
        raw(w, ",\"invocation\":");
        origin(w, c.whole);
        raw(w, ",\"name\":");
        origin(w, c.name);
        raw(w, ",\"header\":");
        origin(w, c.header);
        /* A problem's stand-in, which the editor marks on the page; absent on every other call. */
        if (c.problem)
        {
            raw(w, ",\"problem\":true");
        }
        /* A library's setup has offsets in that library's bytes, not this document's. */
        raw(w, ",\"setup\":");
        if (c.setup.library_call)
        {
            raw(w, "null,\"payload\":null");
        }
        else
        {
            origin(w, c.setup.whole);
            raw(w, ",\"payload\":");
            origin(w, c.setup.payload);
        }
        raw(w, ",\"route\":[");
        for (size_t j = 0; j < c.definition_count; ++j)
        {
            const litryn_evaluated_definition d = v->definitions[c.first_definition + j];
            if (j)
            {
                raw(w, ",");
            }
            raw(w, "{\"name\":");
            slice(w, v, d.name);
            raw(w, ",\"ordinal\":");
            number(w, d.ordinal);
            raw(w, "}");
        }
        raw(w, "],\"fields\":[");
        for (size_t j = 0; j < c.field_count; ++j)
        {
            const litryn_evaluated_field f = v->fields[c.first_field + j];
            if (j)
            {
                raw(w, ",");
            }
            raw(w, "{\"name\":");
            slice(w, v, f.name);
            raw(w, ",\"type\":");
            number(w, (size_t)f.type);
            raw(w, ",\"presence\":");
            number(w, (size_t)f.input.presence);
            raw(w, ",\"ordered\":");
            raw(w, f.ordered ? "true" : "false");
            raw(w, ",\"default\":");
            if (f.has_default)
            {
                value(w, v, f.default_value, f.default_string);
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
                value(w, v, f.input.value, f.string);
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
    raw(w, "\"text\":");
    hex(w, v->text, v->text_length);
    raw(w, ",\"paragraphs\":[");
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_text_paragraph p = v->paragraphs[i];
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
    size_t item_at = 0;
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
    size_t mapping_at = 0;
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
        index_value(w, m.component);
        raw(w, ",\"domain\":");
        number(w, (size_t)m.source.owner.domain);
        raw(w, ",\"occurrence\":");
        number(w, m.source.owner.occurrence);
        raw(w, ",\"referenceCall\":");
        index_value(w, v->occurrences[m.source.owner.occurrence].source.reference_call);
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
    raw(w, "]}");
    return w->status;
}

/* Snapshot 4: one story's semantic data as units whose bytes do not depend on where the
 * story's text sits. A unit holds a paragraph with the text, items and mappings since
 * the previous one, relative to its own start; `bindings` carries its source, occurrence,
 * construction and context bases. Cumulative positions follow from the unit order. */
static void unit_begin(writer *w)
{
    if (w->units && w->status == LITRYN_OK)
    {
        const size_t here = at(w);
        w->status = litryn_vector_append(w->units, &here, 1);
    }
}

static void unit_end(writer *w)
{
    unit_begin(w);
}

typedef struct chunk_bases
{
    litryn_u64 source;
    size_t occurrence, construction, context;
} chunk_bases;

/* The bases of the records [first_item, item_end) and [first_mapping, mapping_end): chunk c's,
 * found when the view built it, when they are exactly its records (a story's origins all lie in
 * its source once shifted, so the least shifted is the least shifted by as much). */
static chunk_bases chunk_bases_of(const litryn_evaluated_snapshot *v, size_t c, size_t first_item,
                                  size_t item_end, size_t first_mapping, size_t mapping_end,
                                  litryn_i64 shift)
{
    chunk_bases b = {UINT64_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    const litryn_text_chunk_place *places = v->records.chunks;
    if (c < v->records.chunk_count && places[c].item == first_item &&
        places[c].mapping == first_mapping &&
        places[c].item + places[c].chunk->item_count == item_end &&
        places[c].mapping + places[c].chunk->mapping_count == mapping_end)
    {
        const litryn_evaluated_chunk_bases *k = &v->bases[c];
        const litryn_u64 moved =
            k->source == UINT64_MAX ? UINT64_MAX : k->source + (litryn_u64)shift;
        b = (chunk_bases){moved < k->empty_source ? moved : k->empty_source, k->occurrence,
                          k->construction, k->context};
    }
    else
    {
        size_t at = 0;
        for (size_t i = first_item; i < item_end; ++i)
        {
            const size_t context = litryn_evaluated_item_at(v, &at, i).context;
            b.context = context < b.context ? context : b.context;
        }
        at = 0;
        for (size_t i = first_mapping; i < mapping_end; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(&v->records, &at, i);
            const litryn_u64 start =
                (litryn_u64)m.origin.start + (litryn_u64)(m.origin.length ? shift : 0);
            b.source = start < b.source && !m.origin.source_entry ? start : b.source;
            b.occurrence = m.owner.occurrence < b.occurrence ? m.owner.occurrence : b.occurrence;
            b.construction =
                m.owner.construction < b.construction ? m.owner.construction : b.construction;
            b.context = m.context < b.context ? m.context : b.context;
        }
    }
    return (chunk_bases){
        b.source == UINT64_MAX ? 0 : b.source, b.occurrence == SIZE_MAX ? 0 : b.occurrence,
        b.construction == SIZE_MAX ? 0 : b.construction, b.context == SIZE_MAX ? 0 : b.context};
}

/* Signed where a value may precede its unit: nothing here assumes source order. */
static void relative(writer *w, size_t value, size_t base)
{
    if (value >= base)
    {
        number(w, value - base);
    }
    else
    {
        raw(w, "-");
        number(w, base - value);
    }
}

static void chunk_data(writer *w, const litryn_evaluated_snapshot *v,
                       const litryn_text_paragraph *p, size_t text_start, size_t text_end,
                       size_t first_item, size_t item_end, size_t first_mapping, size_t mapping_end,
                       const chunk_bases *b)
{
    unit_begin(w);
    raw(w, "{\"t\":");
    hex(w, v->text + text_start, text_end - text_start);
    raw(w, ",\"p\":");
    if (p)
    {
        raw(w, "[");
        relative(w, p->logical_start, text_start);
        raw(w, ",");
        number(w, p->logical_length);
        raw(w, ",");
        relative(w, p->first_item, first_item);
        raw(w, ",");
        number(w, p->item_count);
        raw(w, ",");
        relative(w, p->first_mapping, first_mapping);
        raw(w, ",");
        number(w, p->mapping_count);
        raw(w, "]");
    }
    else
    {
        raw(w, "null");
    }
    raw(w, ",\"i\":[");
    size_t at = 0;
    for (size_t i = first_item; i < item_end; ++i)
    {
        const litryn_text_item t = litryn_evaluated_item_at(v, &at, i);
        raw(w, i == first_item ? "[" : ",[");
        relative(w, t.logical_start, text_start);
        raw(w, ",");
        number(w, t.logical_length);
        raw(w, ",");
        relative(w, t.context, b->context);
        raw(w, ",");
        number(w, (size_t)t.kind);
        raw(w, "]");
    }
    raw(w, "],\"m\":[");
    for (size_t i = first_mapping; i < mapping_end; ++i)
    {
        const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(v, &at, i);
        raw(w, i == first_mapping ? "[" : ",[");
        relative(w, m.source.logical_start, text_start);
        raw(w, ",");
        number(w, m.source.logical_length);
        raw(w, ",");
        index_value(w, m.component);
        raw(w, ",");
        number(w, (size_t)m.source.owner.domain);
        raw(w, ",");
        relative(w, m.source.owner.occurrence, b->occurrence);
        raw(w, ",");
        index_value(w, v->occurrences[m.source.owner.occurrence].source.reference_call);
        raw(w, ",");
        relative(w, m.source.owner.construction, b->construction);
        raw(w, ",");
        relative(w, m.source.context, b->context);
        raw(w, ",");
        /* An included file's text has no range of this document's bytes (LANGUAGE §7). */
        const bool foreign = m.source.origin.source_entry != 0;
        integer(w, foreign ? 0
                           : (litryn_u64)m.source.origin.start +
                                 (litryn_u64)(m.source.origin.length ? w->shift : 0) - b->source);
        raw(w, ",");
        integer(w, foreign ? 0 : (litryn_u64)m.source.origin.length);
        raw(w, ",");
        integer(w, (litryn_u64)m.source.generated_start);
        raw(w, ",");
        integer(w, (litryn_u64)m.source.generated_length);
        raw(w, "]");
    }
    raw(w, "]},");
    unit_end(w);
}

/* Bases and contents visit the same ranges in the same order, once each. */
typedef struct chunk_range
{
    size_t text, item, mapping;
} chunk_range;

static chunk_range chunk_end(const litryn_evaluated_snapshot *v, const litryn_text_paragraph *p,
                             chunk_range at)
{
    chunk_range end = at;
    if (p)
    {
        end.text = p->logical_start + p->logical_length;
        end.item = p->first_item + p->item_count;
        end.mapping = p->first_mapping + p->mapping_count;
    }
    else
    {
        end = (chunk_range){v->text_length, v->item_count, v->mapping_count};
    }
    end.text = end.text < at.text ? at.text : end.text;
    end.item = end.item < at.item ? at.item : end.item;
    end.mapping = end.mapping < at.mapping ? at.mapping : end.mapping;
    return end;
}

/* Chunk i's ranges, as story_chunks visits them. */
static void chunk_ranges_of(const litryn_evaluated_snapshot *v, chunk_range *starts, size_t count)
{
    chunk_range from = {0};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_text_paragraph *p = i < v->paragraph_count ? &v->paragraphs[i] : NULL;
        starts[i] = from;
        from = chunk_end(v, p, from);
    }
    starts[count] = from;
}

/* Whether chunk_data writes the same bytes for chunk i of x and chunk j of y: its values compared,
 * not written. Fresh views only (no shift). */
static bool chunk_equal(const litryn_evaluated_snapshot *x, const chunk_range *xs, size_t i,
                        const litryn_evaluated_snapshot *y, const chunk_range *ys, size_t j,
                        bool held)
{
    const chunk_range xa = xs[i];
    const chunk_range xe = xs[i + 1];
    const chunk_range ya = ys[j];
    const chunk_range ye = ys[j + 1];
    const litryn_text_paragraph *xp = i < x->paragraph_count ? &x->paragraphs[i] : NULL;
    const litryn_text_paragraph *yp = j < y->paragraph_count ? &y->paragraphs[j] : NULL;
    /* Both views hold the same chunk as these records: the text is its own, the same bytes. */
    const bool both = held && i < x->records.chunk_count && j < y->records.chunk_count &&
                      x->records.chunks[i].chunk == y->records.chunks[j].chunk &&
                      x->records.chunks[i].logical == xa.text &&
                      y->records.chunks[j].logical == ya.text;
    if (!xp != !yp || xe.text - xa.text != ye.text - ya.text ||
        xe.item - xa.item != ye.item - ya.item ||
        xe.mapping - xa.mapping != ye.mapping - ya.mapping ||
        /* An empty story's text has no storage, which memcmp may not be given. */
        (!both && xe.text > xa.text &&
         memcmp(x->text + xa.text, y->text + ya.text, xe.text - xa.text)))
    {
        return false;
    }
    if (xp &&
        (xp->logical_start - xa.text != yp->logical_start - ya.text ||
         xp->logical_length != yp->logical_length ||
         xp->first_item - xa.item != yp->first_item - ya.item || xp->item_count != yp->item_count ||
         xp->first_mapping - xa.mapping != yp->first_mapping - ya.mapping ||
         xp->mapping_count != yp->mapping_count))
    {
        return false;
    }
    const chunk_bases xb = chunk_bases_of(x, i, xa.item, xe.item, xa.mapping, xe.mapping, 0);
    const chunk_bases yb = chunk_bases_of(y, j, ya.item, ye.item, ya.mapping, ye.mapping, 0);
    if (held && i < x->records.chunk_count && j < y->records.chunk_count &&
        x->records.chunks[i].chunk == y->records.chunks[j].chunk &&
        x->records.chunks[i].item == xa.item && y->records.chunks[j].item == ya.item &&
        x->records.chunks[i].mapping == xa.mapping && y->records.chunks[j].mapping == ya.mapping &&
        x->records.chunks[i].chunk->item_count == xe.item - xa.item &&
        x->records.chunks[i].chunk->mapping_count == xe.mapping - xa.mapping)
    {
        /* The same chunk, held by both views: the same records. What a mapping writes beyond its
         * record is its supplier's, relative to the bases; an item's context is its first
         * mapping's supplier's. */
        const litryn_text_chunk *c = x->records.chunks[i].chunk;
        const litryn_text_supplier *ss = x->records.suppliers + x->records.chunks[i].supplier;
        const litryn_text_supplier *ts = y->records.suppliers + y->records.chunks[j].supplier;
        for (size_t k = 0; k < c->supplier_count; ++k)
        {
            const litryn_text_supplier *s = &ss[k];
            const litryn_text_supplier *t = &ts[k];
            const litryn_evaluated_occurrence *so = &x->occurrences[s->owner.occurrence];
            const litryn_evaluated_occurrence *to = &y->occurrences[t->owner.occurrence];
            if (s->owner.domain != t->owner.domain ||
                s->owner.occurrence - xb.occurrence != t->owner.occurrence - yb.occurrence ||
                so->component != to->component ||
                so->source.reference_call != to->source.reference_call ||
                s->owner.construction - xb.construction !=
                    t->owner.construction - yb.construction ||
                s->context - xb.context != t->context - yb.context ||
                (litryn_u64)s->origin_base - xb.source != (litryn_u64)t->origin_base - yb.source)
            {
                return false;
            }
        }
        return true;
    }
    size_t xi = 0;
    size_t yi = 0;
    for (size_t k = 0; k < xe.item - xa.item; ++k)
    {
        const litryn_text_item s = litryn_evaluated_item_at(x, &xi, xa.item + k);
        const litryn_text_item t = litryn_evaluated_item_at(y, &yi, ya.item + k);
        if (s.logical_start - xa.text != t.logical_start - ya.text ||
            s.logical_length != t.logical_length ||
            s.context - xb.context != t.context - yb.context || s.kind != t.kind)
        {
            return false;
        }
    }
    for (size_t k = 0; k < xe.mapping - xa.mapping; ++k)
    {
        const litryn_evaluated_mapping mx = litryn_evaluated_mapping_at(x, &xi, xa.mapping + k);
        const litryn_evaluated_mapping my = litryn_evaluated_mapping_at(y, &yi, ya.mapping + k);
        const litryn_evaluated_mapping *m = &mx;
        const litryn_evaluated_mapping *n = &my;
        if (m->source.logical_start - xa.text != n->source.logical_start - ya.text ||
            m->source.logical_length != n->source.logical_length || m->component != n->component ||
            m->source.owner.domain != n->source.owner.domain ||
            m->source.owner.occurrence - xb.occurrence !=
                n->source.owner.occurrence - yb.occurrence ||
            x->occurrences[m->source.owner.occurrence].source.reference_call !=
                y->occurrences[n->source.owner.occurrence].source.reference_call ||
            m->source.owner.construction - xb.construction !=
                n->source.owner.construction - yb.construction ||
            m->source.context - xb.context != n->source.context - yb.context ||
            (litryn_u64)m->source.origin.start - xb.source !=
                (litryn_u64)n->source.origin.start - yb.source ||
            m->source.origin.length != n->source.origin.length ||
            m->source.generated_start != n->source.generated_start ||
            m->source.generated_length != n->source.generated_length)
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_snapshot_chunks_match(const litryn_evaluated_view *last,
                                           const litryn_evaluated_view *now, size_t *match,
                                           size_t count, bool verify)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || !match || litryn_evaluated_get(last, &x) != LITRYN_OK ||
        litryn_evaluated_get(now, &y) != LITRYN_OK || count != y.paragraph_count + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t old_count = x.paragraph_count + 1;
    if (old_count > SIZE_MAX / sizeof(chunk_range) - 1 ||
        count > SIZE_MAX / sizeof(chunk_range) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_allocator a = litryn_allocator_system();
    chunk_range *xs = NULL;
    chunk_range *ys = NULL;
    litryn_result s = litryn_allocate(a, (old_count + 1) * sizeof(chunk_range),
                                      _Alignof(chunk_range), (void **)&xs);
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range),
                            (void **)&ys);
    }
    if (s == LITRYN_OK)
    {
        chunk_ranges_of(&x, xs, old_count);
        chunk_ranges_of(&y, ys, count);
        for (size_t i = 0; i < count && s == LITRYN_OK; ++i)
        {
            match[i] = SIZE_MAX;
            const size_t from_end = count - i;
            const size_t candidates[2] = {i,
                                          from_end <= old_count ? old_count - from_end : SIZE_MAX};
            for (size_t c = 0; c < 2; ++c)
            {
                const size_t j = candidates[c];
                if (j >= old_count)
                {
                    continue;
                }
                const bool equal = chunk_equal(&y, ys, i, &x, xs, j, true);
                if (verify && equal != chunk_equal(&y, ys, i, &x, xs, j, false))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT; /* A held chunk's shortcut disagrees. */
                    break;
                }
                if (equal)
                {
                    match[i] = j;
                    break;
                }
            }
        }
    }
    litryn_deallocate(a, ys, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    litryn_deallocate(a, xs, (old_count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    return s;
}

litryn_result litryn_snapshot_chunks_in_place(const litryn_evaluated_view *last,
                                              const litryn_evaluated_view *now, size_t *match,
                                              size_t count, bool verify, size_t *changed)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || !match || !changed || litryn_evaluated_get(last, &x) != LITRYN_OK ||
        litryn_evaluated_get(now, &y) != LITRYN_OK || count != y.paragraph_count + 1 ||
        x.paragraph_count != y.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > SIZE_MAX / sizeof(chunk_range) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_allocator a = litryn_allocator_system();
    chunk_range *xs = NULL;
    chunk_range *ys = NULL;
    litryn_result s =
        litryn_allocate(a, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range), (void **)&xs);
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range),
                            (void **)&ys);
    }
    *changed = 0;
    if (s == LITRYN_OK)
    {
        chunk_ranges_of(&x, xs, count);
        chunk_ranges_of(&y, ys, count);
        /* A view that took the last one's records but for one paragraph's states every other
         * chunk the last one's, moved past it: each writes as it did, relative to its bases. */
        size_t spliced = SIZE_MAX;
        if (!litryn_evaluated_taken_from(now, last, &spliced))
        {
            spliced = SIZE_MAX;
        }
        for (size_t i = 0; i < count && s == LITRYN_OK; ++i)
        {
            const bool stated = spliced != SIZE_MAX && i != spliced;
            const bool equal = stated || chunk_equal(&y, ys, i, &x, xs, i, true);
            if (verify && equal != chunk_equal(&y, ys, i, &x, xs, i, false))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT; /* A held chunk's shortcut disagrees. */
            }
            match[i] = equal ? i : SIZE_MAX;
            *changed += !equal;
        }
    }
    litryn_deallocate(a, ys, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    litryn_deallocate(a, xs, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    return s;
}

static litryn_result story_chunks(writer *w, const litryn_evaluated_snapshot *v,
                                  const litryn_native_html_story *story)
{
    raw(w, "\"bindings\":[");
    chunk_range at = {0};
    for (size_t i = 0; i <= v->paragraph_count; ++i)
    {
        const litryn_text_paragraph *p = i < v->paragraph_count ? &v->paragraphs[i] : NULL;
        const chunk_range end = chunk_end(v, p, at);
        const chunk_bases b =
            chunk_bases_of(v, i, at.item, end.item, at.mapping, end.mapping, w->shift);
        raw(w, i ? ",[" : "[");
        integer(w, b.source);
        raw(w, ",");
        number(w, b.occurrence);
        raw(w, ",");
        number(w, b.construction);
        raw(w, ",");
        number(w, b.context);
        raw(w, "]");
        at = end;
    }
    raw(w, "],\"chunks\":[");
    at = (chunk_range){0};
    const bool kept = story && story->chunk_units && story->chunk_count == v->paragraph_count + 1;
    for (size_t i = 0; i <= v->paragraph_count; ++i)
    {
        const litryn_text_paragraph *p = i < v->paragraph_count ? &v->paragraphs[i] : NULL;
        const chunk_range end = chunk_end(v, p, at);
        const size_t start = w->bytes.length + w->external;
        litryn_section_unit *known = kept ? story->chunk_units[i] : NULL;
        if (known)
        {
            /* Written before for this view, or for one whose chunk is equal: sections refer to its
             * unit, unread. */
            unit_begin(w);
            if (w->units && w->pieces)
            {
                refer_unit(w, known, 3);
            }
            else
            {
                append(w, litryn_section_unit_bytes(known), known->length);
            }
            unit_end(w);
        }
        else
        {
            const chunk_bases b =
                chunk_bases_of(v, i, at.item, end.item, at.mapping, end.mapping, w->shift);
            chunk_data(w, v, p, at.text, end.text, at.item, end.item, at.mapping, end.mapping, &b);
        }
        if (story && story->chunk_ranges && w->status == LITRYN_OK)
        {
            const size_t range[2] = {start, w->bytes.length + w->external};
            w->status = litryn_vector_append(story->chunk_ranges, range, 2);
        }
        at = end;
    }
    raw(w, "null],\"contexts\":");
    unit_begin(w);
    raw(w, "[");
    const size_t contexts_start = w->bytes.length + w->external;
    if (story && story->contexts_known)
    {
        /* Written before for an equal list of contexts. */
        append(w, story->contexts_bytes, story->contexts_length);
    }
    else
    {
        const litryn_result contexts = contexts_data(w, v);
        if (contexts != LITRYN_OK)
        {
            return contexts;
        }
    }
    if (story && story->contexts_range && w->status == LITRYN_OK)
    {
        story->contexts_range[0] = contexts_start;
        story->contexts_range[1] = w->bytes.length + w->external;
    }
    raw(w, "],");
    unit_end(w);
    raw(w, "\"components\":");
    unit_begin(w);
    raw(w, "[");
    components_data(w, v);
    raw(w, "],");
    unit_end(w);
    raw(w, "\"calls\":");
    unit_begin(w);
    raw(w, "[");
    calls_data(w, v);
    raw(w, "]");
    unit_end(w);
    raw(w, "}");
    return w->status;
}

size_t litryn_source_chunk_end(const unsigned char *source, size_t length, size_t at)
{
    size_t end = at;
    while (end < length && end - at < 4096 &&
           !(end >= at + 2 && source[end - 1] == '\n' && source[end - 2] == '\n'))
    {
        ++end;
    }
    return end;
}

/* Source hex as units cut after each blank line, at most 4 KiB: a chunk known before is referred
 * to (litryn_native_html_parts.source_units), the others written. */
static void source_chunks(writer *w, const unsigned char *source, size_t length,
                          const litryn_native_html_parts *native)
{
    raw(w, ",\"sourceChunks\":[");
    const size_t *cuts = native->source_cuts;
    const size_t count = native->source_chunk_count;
    if (cuts && (cuts[0] || cuts[count] != length))
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
        return;
    }
    size_t at = 0;
    for (size_t k = 0; at < length; ++k)
    {
        if (cuts && (k >= count || cuts[k + 1] <= at))
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        const size_t end = cuts ? cuts[k + 1] : litryn_source_chunk_end(source, length, at);
        litryn_section_unit *known = cuts && native->source_units ? native->source_units[k] : NULL;
        const size_t start = w->bytes.length + w->external;
        unit_begin(w);
        if (known && w->units && w->pieces)
        {
            refer_unit(w, known, 3);
        }
        else
        {
            hex(w, source + at, end - at);
            raw(w, ",");
        }
        unit_end(w);
        if (native->source_ranges && w->status == LITRYN_OK)
        {
            const size_t range[2] = {start, w->bytes.length + w->external};
            w->status = litryn_vector_append(native->source_ranges, range, 2);
        }
        at = end;
    }
    raw(w, "null]");
}

static void target_data(writer *w, const litryn_evaluated_snapshot *v,
                        const litryn_forward_targets *edits, size_t component_base, bool *first)
{
    const litryn_forward_target *targets = edits->targets.data;
    for (size_t i = 0; i < edits->targets.length; ++i)
    {
        if (!*first)
        {
            raw(w, ",");
        }
        *first = false;
        const litryn_forward_target t = targets[i];
        const litryn_visual_authority authority =
            ((const litryn_visual_authority *)edits->authorities.data)[t.authority];
        raw(w, "[");
        number(w, t.logical_start);
        raw(w, ",");
        number(w, t.logical_length);
        raw(w, ",");
        if (authority.kind == LITRYN_VISUAL_DIRECT_STORY)
        {
            raw(w, "null,");
            hex(w, (const unsigned char *)"story", 5);
        }
        else
        {
            const litryn_evaluated_forward f = v->forwards[authority.scope.forward];
            number(w, component_base + f.component);
            raw(w, ",");
            hex(w, v->bytes + v->fields[f.field].name.offset, v->fields[f.field].name.length);
        }
        raw(w, "]");
    }
}

static litryn_result data(writer *w, const litryn_evaluated_snapshot *v,
                          litryn_evaluated_identity identity,
                          const litryn_native_html_story *stories, size_t story_count,
                          const unsigned char *source, size_t length,
                          const litryn_native_html_parts *native)
{
    const bool chunked = stories && !native->flat_snapshot;
    raw(w, chunked ? "{\"version\":4," : stories ? "{\"version\":3," : "{\"version\":2,");
    raw(w, "\"native\":{\"resources\":");
    integer(w, native->resource_namespace);
    raw(w, ",\"measure\":");
    integer(w, native->measure);
    raw(w, ",\"pageExtent\":");
    integer(w, native->page_extent);
    if (native->story_id)
    {
        raw(w, ",\"story\":");
        hex(w, (const unsigned char *)native->story_id, strlen(native->story_id));
        raw(w, native->overset ? ",\"overset\":true" : ",\"overset\":false");
    }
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
        packet_text(w, native, false, NULL);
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
    raw(w, native->relocated && native->relocation_reveal ? ",\"relocationReveal\":true"
                                                          : ",\"relocationReveal\":false");
    raw(w, ",\"edits\":");
    if (!native->edits && !stories)
    {
        raw(w, "null");
    }
    else
    {
        raw(w, "[");
        bool first = true;
        if (!stories)
        {
            target_data(w, v, native->edits, 0, &first);
        }
        size_t component_base = 0;
        for (size_t i = 0; i < story_count; ++i)
        {
            litryn_evaluated_snapshot child;
            const litryn_result status = litryn_evaluated_get(stories[i].view, &child);
            if (status != LITRYN_OK)
            {
                return status;
            }
            target_data(w, &child, stories[i].edits, component_base, &first);
            component_base += child.component_count;
        }
        raw(w, "]");
    }
    raw(w, "},");
    raw(w, "\"planReuse\":[2");
    for (size_t i = 0; i < 5; ++i)
    {
        raw(w, ",");
        number(w, native->plan_reuse[i]);
    }
    raw(w, "],");
    raw(w, "\"storyReuse\":[1,");
    number(w, native->story_reuse[0]);
    raw(w, ",");
    number(w, native->story_reuse[1]);
    raw(w, "],");
    raw(w, "\"pageReuse\":[1");
    for (size_t i = 0; i < 5; ++i)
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
    raw(w, "\"optimizerCpu\":[1");
    for (size_t i = 0; i < 4; ++i)
    {
        raw(w, ",");
        integer(w, native->optimizer_cpu[i]);
    }
    raw(w, "],");
    raw(w, "\"publication\":");
    integer(w, identity.publication);
    raw(w, ",\"evaluation\":");
    integer(w, identity.evaluation);
    raw(w, ",\"sourceId\":");
    integer(w, identity.source_id.value);
    raw(w, ",\"revision\":");
    integer(w, identity.revision);
    raw(w, ",\"sourceLength\":");
    integer(w, (litryn_u64)length);
    if (chunked)
    {
        source_chunks(w, source, length, native);
    }
    else
    {
        raw(w, ",\"source\":");
        hex(w, source, length);
    }
    if (!stories)
    {
        raw(w, ",");
        return semantic_data(w, v);
    }
    raw(w, ",\"stories\":[");
    for (size_t i = 0; i < story_count; ++i)
    {
        if (i)
        {
            raw(w, ",");
        }
        litryn_evaluated_snapshot child;
        const litryn_result status = litryn_evaluated_get(stories[i].view, &child);
        if (status != LITRYN_OK)
        {
            return status;
        }
        raw(w, "{\"id\":");
        hex(w, (const unsigned char *)stories[i].id, strlen(stories[i].id));
        raw(w, ",\"evaluation\":");
        integer(w, stories[i].retained ? identity.evaluation : child.identity.evaluation);
        raw(w, ",\"targets\":");
        number(w, stories[i].edits->targets.length);
        raw(w, stories[i].overset ? ",\"overset\":true," : ",\"overset\":false,");
        w->shift = stories[i].retained ? stories[i].shift : 0;
        const litryn_result rendered =
            chunked ? story_chunks(w, &child, &stories[i]) : semantic_data(w, &child);
        w->shift = 0;
        if (rendered != LITRYN_OK)
        {
            return rendered;
        }
    }
    raw(w, "]}");
    return w->status;
}

#define SECTIONS_HEADER 48u

/* The length of page's paint standing outside svg, or zero. */
static size_t external_paint(const litryn_native_html_parts *native, size_t page)
{
    return native->external_paint && native->external_paint[page]
               ? native->external_paint_lengths[page]
               : 0;
}

/* The svg, with each page's paint it leaves out in place: a piece, or copied without pieces. */
static void svg_write(writer *w, const litryn_native_html_parts *native)
{
    if (w->held && !native->external_paint)
    {
        refer(w, native->svg, native->svg_length, 0);
        return;
    }
    size_t from = 0;
    for (size_t i = 0; native->external_paint && i + 1 < native->page_span_count; i += 2)
    {
        const size_t page = i / 2;
        const unsigned char *paint = native->external_paint[page];
        if (!paint)
        {
            continue;
        }
        const size_t start = native->page_spans[i];
        if (start < from || start != native->page_spans[i + 1] || start > native->svg_length)
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        append(w, native->svg + from, start - from);
        from = start;
        const size_t length = native->external_paint_lengths[page];
        if (w->pieces && !w->skip && w->status == LITRYN_OK)
        {
            if (length > w->cap - at(w) - w->skipped)
            {
                w->status = LITRYN_ERROR_LIMIT;
                return;
            }
            const litryn_section_piece piece = {
                .at = at(w), .length = length, .unit = page, .bytes = paint, .kind = 1};
            w->status = litryn_vector_append(w->pieces, &piece, 1);
            w->external += length;
        }
        else
        {
            append(w, paint, length);
        }
    }
    append(w, native->svg + from, native->svg_length - from);
}

/* Partition of body, snapshot and packet into reuse units, big-endian u64 pairs of kind
 * and length: 0 never reused; 1 the outline definitions, a file's picture definition or a page's
 * paint; 2 a packet unit; 3 a snapshot unit. The n-th unit of a kind corresponds to the n-th of
 * that kind in another publication, except where the worker maps a unit to an earlier one. Bytes
 * between units that hold none (kind 0, empty) have no entry: they are neither reused nor counted,
 * and about one stood before every snapshot unit. */
static void directory_entry(writer *w, unsigned kind, size_t length)
{
    if (!kind && !length)
    {
        return;
    }
    unsigned char entry[16] = {0};
    litryn_u64 value = length;
    entry[7] = (unsigned char)kind;
    for (size_t j = 16; j > 8; --j)
    {
        entry[j - 1] = (unsigned char)(value & 255);
        value >>= 8;
    }
    append(w, entry, sizeof(entry));
}

static void directory_write(writer *w, const litryn_native_html_parts *native, size_t svg_start,
                            size_t body_end, size_t data_end, const litryn_vector *packet_ends,
                            const litryn_vector *units)
{
    size_t at = SECTIONS_HEADER;
    if (native->definitions[1] > native->definitions[0])
    {
        const size_t start = svg_start + native->definitions[0];
        const size_t end = svg_start + native->definitions[1];
        directory_entry(w, 0, start - at);
        directory_entry(w, 1, end - start);
        at = end;
    }
    for (size_t i = 0; native->image_spans && i + 1 < native->image_span_count; i += 2)
    {
        const size_t start = svg_start + native->image_spans[i];
        const size_t end = svg_start + native->image_spans[i + 1];
        directory_entry(w, 0, start - at);
        directory_entry(w, 1, end - start);
        at = end;
    }
    size_t outside = 0; /* Paint before this page standing outside svg. */
    for (size_t i = 0; i + 1 < native->page_span_count; i += 2)
    {
        const size_t start = svg_start + native->page_spans[i] + outside;
        outside += external_paint(native, i / 2);
        const size_t end = svg_start + native->page_spans[i + 1] + outside;
        directory_entry(w, 0, start - at);
        directory_entry(w, 1, end - start);
        at = end;
    }
    directory_entry(w, 0, body_end - at);
    at = body_end;
    const size_t *ranges = units->data;
    for (size_t i = 0; i + 1 < units->length; i += 2)
    {
        directory_entry(w, 0, ranges[i] - at);
        directory_entry(w, 3, ranges[i + 1] - ranges[i]);
        at = ranges[i + 1];
    }
    directory_entry(w, 0, data_end - at);
    const size_t *ends = packet_ends->data;
    size_t previous = 0;
    for (size_t i = 0; i < packet_ends->length; ++i)
    {
        directory_entry(w, 2, ends[i] - previous);
        previous = ends[i];
    }
}

static litryn_result html(litryn_allocator allocator, const litryn_evaluated_view *view,
                          const unsigned char *source, size_t source_length, size_t output_cap,
                          litryn_vector *out, const litryn_native_html_parts *native,
                          litryn_evaluated_identity identity,
                          const litryn_native_html_story *stories, size_t story_count)
{
    if (!out || output_cap == 0 || (source_length != 0 && source == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v = {0};
    litryn_result status = LITRYN_OK;
    /* A publication with no story has neither stories nor a view; it is still a document. */
    if (!stories)
    {
        status = litryn_evaluated_get(view, &v);
        if (status != LITRYN_OK)
        {
            return status;
        }
        identity = v.identity;
    }
    if (source_length != identity.source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer w = {.cap = output_cap, .status = LITRYN_OK};
    status = litryn_vector_init(&w.bytes, allocator, 1, 1);
    if (status == LITRYN_OK && native && native->expected_length)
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
    size_t svg_start = 0;
    size_t body_end = 0;
    size_t data_end = 0;
    size_t packet_end = 0;
    size_t complete_size = 0;
    litryn_vector packet_ends = {0};
    litryn_vector units = {0};
    if (sections)
    {
        status = litryn_vector_init(&packet_ends, allocator, sizeof(size_t), _Alignof(size_t));
        if (status == LITRYN_OK)
        {
            status = litryn_vector_init(&units, allocator, sizeof(size_t), _Alignof(size_t));
        }
        if (status != LITRYN_OK)
        {
            litryn_vector_destroy(&packet_ends);
            litryn_vector_destroy(&w.bytes);
            return status;
        }
        w.units = &units;
        w.pieces = native->pieces;
        static const unsigned char header[SECTIONS_HEADER] = "LITRYNU2";
        if (output_cap < sizeof(header))
        {
            litryn_vector_destroy(&packet_ends);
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
    if (stories)
    {
        raw(&w, "Live publication — native pages and story composition");
    }
    else if (native->story_id)
    {
        raw(&w, native->overset ? "Selected story — overset text is not painted"
                                : "Selected story — native frame layout");
    }
    else
    {
        raw(&w, native->edits ? "Native visual edit reference — in-memory source — SVG outlines; "
                                "forwarded Text caret/range editing"
                              : "Native document — read-only inspection — SVG outlines");
    }
    raw(&w, "</header><main><article id=\"document\" tabindex=\"0\" aria-label=\"Read-only "
            "evaluated document\">");
    svg_start = at(&w);
    if (w.status == LITRYN_OK)
    {
        svg_write(&w, native);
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
    status = data(&w, &v, identity, stories, story_count, source, source_length, native);
    data_end = at(&w);
    if (sections)
    {
        packet_text(&w, native, true, &packet_ends);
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
        const size_t base = data_end - SECTIONS_HEADER + w.skipped;
        if (base > w.cap - SECTIONS_HEADER || encoded - 2 > w.cap - SECTIONS_HEADER - base)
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
        const size_t before = w.bytes.length;
        directory_write(&w, native, svg_start, body_end, data_end, &packet_ends, &units);
        directory = w.bytes.length - before;
    }
    litryn_vector_destroy(&packet_ends);
    litryn_vector_destroy(&units);
    if (status == LITRYN_OK)
    {
        status = w.status;
    }
    if (status == LITRYN_OK)
    {
        if (sections)
        {
            const size_t lengths[] = {body_end - SECTIONS_HEADER, data_end - body_end,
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

static litryn_result target_check(const litryn_evaluated_view *v,
                                  const litryn_forward_targets *edits, const char *story_id)
{
    if (edits)
    {
        const litryn_forward_targets *t = edits;
        litryn_evaluated_snapshot snapshot;
        litryn_result status = litryn_evaluated_get(v, &snapshot);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (t->view != v || t->targets.element_size != sizeof(litryn_forward_target) ||
            t->targets.length > t->targets.capacity || (t->targets.length && !t->targets.data) ||
            t->authorities.element_size != sizeof(litryn_visual_authority) ||
            t->authorities.length > t->authorities.capacity ||
            (t->authorities.length && !t->authorities.data))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < t->targets.length; ++i)
        {
            const litryn_forward_target target =
                ((const litryn_forward_target *)t->targets.data)[i];
            if (target.authority >= t->authorities.length ||
                target.logical_start > snapshot.text_length ||
                target.logical_length > snapshot.text_length - target.logical_start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_visual_authority authority =
                ((const litryn_visual_authority *)t->authorities.data)[target.authority];
            if (authority.kind == LITRYN_VISUAL_FORWARD_INPUT)
            {
                if (authority.scope.forward >= snapshot.forward_count ||
                    snapshot.forwards[authority.scope.forward].field >= snapshot.field_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            else if (authority.kind == LITRYN_VISUAL_DIRECT_STORY)
            {
                if (!story_id || !snapshot.story_source)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            else
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_evaluated_native_html(litryn_allocator a, const litryn_evaluated_view *v,
                                           const unsigned char *s, size_t source_length,
                                           const litryn_native_html_parts *parts, size_t cap,
                                           litryn_vector *out)
{
    if (!parts || !parts->packet || !parts->packet_length || (!parts->svg && parts->svg_length) ||
        !parts->resource_namespace || !parts->measure || !parts->page_extent)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((parts->story_id && !*parts->story_id) || (parts->overset && !parts->story_id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result checked = target_check(v, parts->edits, parts->story_id);
    if (checked != LITRYN_OK)
    {
        return checked;
    }
    return html(a, v, s, source_length, cap, out, parts, (litryn_evaluated_identity){0}, NULL, 0);
}

litryn_result litryn_evaluated_publication_html(
    litryn_allocator a, litryn_evaluated_identity identity, const litryn_native_html_story *stories,
    size_t count, const unsigned char *source, size_t length, const litryn_native_html_parts *parts,
    size_t cap, litryn_vector *out)
{
    if (!stories || !parts || !parts->packet || !parts->packet_length ||
        (!parts->svg && parts->svg_length) || !parts->resource_namespace || !parts->measure ||
        !parts->page_extent || parts->story_id || parts->edits || parts->overset ||
        !identity.publication || !identity.evaluation || !identity.source_id.value ||
        !identity.revision || identity.source_length != length)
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
        if (!story->id || !*story->id || !story->edits)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t j = 0; j < i; ++j)
        {
            if (!strcmp(story->id, stories[j].id) || story->view == stories[j].view)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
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
        r = target_check(story->view, story->edits, story->id);
        if (r != LITRYN_OK)
        {
            return r;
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
        COUNT(targets, story->edits->targets.length, SIZE_MAX);
        COUNT(text, v.text_length, SIZE_MAX);
        COUNT(paragraphs, v.paragraph_count, SIZE_MAX);
        COUNT(items, v.item_count, SIZE_MAX);
        COUNT(mappings, v.mapping_count, SIZE_MAX);
        COUNT(calls, v.call_count, SIZE_MAX);
        COUNT(contexts, v.context_count, SIZE_MAX);
#undef COUNT
    }
    return html(a, NULL, source, length, cap, out, parts, identity, stories, count);
}
