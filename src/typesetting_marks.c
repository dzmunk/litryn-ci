#include "typesetting_marks.h"
#include <stddef.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* Where a mark's styles stand, past its bytes, and its size: its objects follow them. */
static size_t styles_at(size_t length)
{
    const size_t align = _Alignof(litryn_shape_style);
    return (offsetof(litryn_shape_mark, bytes) + length + align - 1) / align * align;
}

static size_t size_of(const litryn_shape_mark *m)
{
    return styles_at(m->length) + m->style_count * sizeof(litryn_shape_style) +
           m->object_count * sizeof(litryn_shape_span);
}

litryn_result litryn_shape_mark_make(litryn_allocator allocator, const litryn_shape_mark *facts,
                                     const litryn_vector *bytes, const litryn_vector *styles,
                                     const litryn_vector *objects, litryn_shape_mark **out)
{
    if (bytes->length > UINT32_MAX || styles->length > UINT32_MAX || objects->length > UINT32_MAX ||
        styles->length * sizeof(litryn_shape_style) / sizeof(litryn_shape_style) !=
            styles->length ||
        styles->length * sizeof(litryn_shape_style) >
            SIZE_MAX - styles_at(bytes->length) - objects->length * sizeof(litryn_shape_span))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_shape_mark made = *facts;
    made.allocator = allocator;
    made.references = 1;
    made.length = bytes->length;
    made.style_count = styles->length;
    made.object_count = objects->length;
    unsigned char *memory = NULL;
    TRY(litryn_allocate(allocator, size_of(&made), _Alignof(litryn_shape_mark), (void **)&memory));
    litryn_shape_mark *mark = (litryn_shape_mark *)(void *)memory;
    litryn_shape_style *s = (litryn_shape_style *)(void *)(memory + styles_at(bytes->length));
    litryn_shape_span *o = (litryn_shape_span *)(void *)(s + styles->length);
    made.styles = s;
    made.objects = o;
    *mark = made;
    if (bytes->length)
    {
        memcpy(mark->bytes, bytes->data, bytes->length);
    }
    if (styles->length)
    {
        memcpy(s, styles->data, styles->length * sizeof(*s));
    }
    if (objects->length)
    {
        memcpy(o, objects->data, objects->length * sizeof(*o));
    }
    litryn_text_chunk_hold(mark->chunk);
    *out = mark;
    return LITRYN_OK;
}

void litryn_shape_mark_drop(litryn_shape_mark *mark)
{
    if (mark && !--mark->references)
    {
        litryn_text_chunk_drop(mark->chunk);
        litryn_deallocate(mark->allocator, mark, size_of(mark), _Alignof(litryn_shape_mark));
    }
}

static litryn_block_metric measure(const void *entry)
{
    (void)entry;
    return (litryn_block_metric){0};
}

static void hold(void *entry)
{
    ++(*(litryn_shape_mark **)entry)->references;
}

static void let_go(void *entry)
{
    litryn_shape_mark_drop(*(litryn_shape_mark **)entry);
}

litryn_result litryn_shape_marks_init(litryn_blocks *marks, litryn_allocator allocator)
{
    return litryn_blocks_init_held(marks, allocator, sizeof(litryn_shape_mark *), measure, hold,
                                   let_go);
}

const litryn_shape_mark *litryn_shape_mark_at(const litryn_blocks *marks, size_t i)
{
    return *(litryn_shape_mark *const *)litryn_blocks_get(marks, i);
}

litryn_result litryn_shape_marks_follow(litryn_blocks *marks, const litryn_blocks *was,
                                        const litryn_vector *runs, const litryn_vector *made,
                                        const litryn_vector *replaced)
{
    const litryn_edit_range all = {0, 0, made->length};
    const litryn_edit_range *changes = was ? runs->data : &all;
    const size_t count = was ? runs->length : 1;
    const size_t end = was ? was->count : 0;
    litryn_shape_mark *const *fresh = made->data;
    const litryn_shape_probe *other = replaced->data;
    size_t used = 0;
    size_t swapped = 0;
    size_t old = 0;
    for (size_t k = 0; k <= count; ++k)
    {
        const size_t stop = k < count ? changes[k].start : end;
        if (stop < old || stop > end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Kept: the old numbers and the new ones advance together up to the next run. */
        while (old < stop)
        {
            const size_t next = swapped < replaced->length ? other[swapped].at : SIZE_MAX;
            if (next < marks->count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t kept = next - marks->count < stop - old ? next - marks->count : stop - old;
            TRY(litryn_blocks_share(marks, was, old, kept));
            old += kept;
            if (old < stop)
            {
                TRY(litryn_blocks_append(marks, &other[swapped++].mark));
                ++old;
            }
        }
        if (k < count)
        {
            if (changes[k].length > made->length - used || changes[k].end < stop)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t i = 0; i < changes[k].length; ++i)
            {
                TRY(litryn_blocks_append(marks, &fresh[used++]));
            }
            old = changes[k].end;
        }
    }
    if (used != made->length || swapped != replaced->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_blocks_finish(marks);
}

/* ---- Signatures. ---- */

litryn_result litryn_shape_sign_end(litryn_shape_signer *w)
{
    const litryn_result s = w->n ? litryn_vector_append(w->out, w->buffer, w->n) : LITRYN_OK;
    w->n = 0;
    return s;
}

size_t litryn_shape_signed(const litryn_shape_signer *w)
{
    return w->out->length + w->n;
}

litryn_result litryn_shape_sign_bytes(litryn_shape_signer *w, const void *bytes, size_t length)
{
    if (length > sizeof(w->buffer) - w->n)
    {
        TRY(litryn_shape_sign_end(w));
        if (length > sizeof(w->buffer))
        {
            return litryn_vector_append(w->out, bytes, length);
        }
    }
    if (length)
    {
        memcpy(w->buffer + w->n, bytes, length);
        w->n += length;
    }
    return LITRYN_OK;
}

litryn_result litryn_shape_sign_numbers(litryn_shape_signer *w, const litryn_u64 *values,
                                        size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (sizeof(w->buffer) - w->n < 10)
        {
            TRY(litryn_shape_sign_end(w));
        }
        litryn_u64 value = values[i];
        do
        {
            w->buffer[w->n++] = (unsigned char)((value & 0x7fu) | (value > 0x7fu ? 0x80u : 0u));
            value >>= 7;
        } while (value);
    }
    return LITRYN_OK;
}

litryn_result litryn_shape_sign_number(litryn_shape_signer *w, litryn_u64 value)
{
    return litryn_shape_sign_numbers(w, &value, 1);
}

litryn_result litryn_shape_sign_records(const litryn_text_chunk *c, const litryn_shape_mark *m,
                                        litryn_shape_signer *out)
{
    const size_t shift = m->chunk_logical;
    TRY(litryn_shape_sign_number(out, m->logical_length));
    TRY(litryn_shape_sign_bytes(out, c->bytes + shift, m->logical_length));
    TRY(litryn_shape_sign_number(out, m->item_count));
    for (size_t i = 0; i < m->item_count; ++i)
    {
        const litryn_text_item_record record = litryn_text_chunk_item(c, m->chunk_item + i);
        const litryn_text_item_record *item = &record;
        const litryn_u64 head[] = {(litryn_u64)item->kind, item->logical_start - shift,
                                   item->logical_length, (litryn_u64)item->suppression,
                                   item->mapping_count};
        TRY(litryn_shape_sign_numbers(out, head, sizeof(head) / sizeof(head[0])));
        for (size_t j = 0; j < item->mapping_count; ++j)
        {
            const litryn_text_mapping_record mapping =
                litryn_text_chunk_mapping(c, item->first_mapping + j);
            const litryn_text_mapping_record *mp = &mapping;
            const litryn_u64 fields[] = {mp->logical_start - shift, mp->logical_length,
                                         (litryn_u64)mp->role, mp->supplier};
            TRY(litryn_shape_sign_numbers(out, fields, sizeof(fields) / sizeof(fields[0])));
        }
    }
    for (size_t i = 0; i < c->digits_count; ++i)
    {
        const litryn_u64 digits[] = {c->digits[i].start - shift, c->digits[i].length};
        TRY(litryn_shape_sign_numbers(out, digits, sizeof(digits) / sizeof(*digits)));
    }
    return LITRYN_OK;
}

/* The chunk part of a mark's signature: among its bytes, or else signed from its chunk into
 * `scratch`. */
static litryn_result records_of(const litryn_shape_mark *m, litryn_vector *scratch,
                                const unsigned char **bytes, size_t *length)
{
    if (m->records)
    {
        *bytes = m->bytes;
        *length = m->records;
        return LITRYN_OK;
    }
    if (!m->chunk)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_clear(scratch);
    litryn_shape_signer w = {.out = scratch};
    TRY(litryn_shape_sign_records(m->chunk, m, &w));
    TRY(litryn_shape_sign_end(&w));
    *bytes = scratch->data;
    *length = scratch->length;
    return LITRYN_OK;
}

/* Whether the chunks of two marks of equal lengths and as many items give them the same chunk part
 * (litryn_shape_sign_records). */
static bool same_records(const litryn_shape_mark *a, const litryn_shape_mark *c)
{
    bool same =
        a->digits == c->digits && !memcmp(a->chunk->bytes + a->chunk_logical,
                                          c->chunk->bytes + c->chunk_logical, a->logical_length);
    for (size_t i = 0; same && i < a->digits; ++i)
    {
        const litryn_text_digits *x = &a->chunk->digits[i];
        const litryn_text_digits *y = &c->chunk->digits[i];
        same = x->start - a->chunk_logical == y->start - c->chunk_logical && x->length == y->length;
    }
    for (size_t i = 0; same && i < a->item_count; ++i)
    {
        const litryn_text_item_record x = litryn_text_chunk_item(a->chunk, a->chunk_item + i);
        const litryn_text_item_record y = litryn_text_chunk_item(c->chunk, c->chunk_item + i);
        same = x.kind == y.kind && x.suppression == y.suppression &&
               x.logical_start - a->chunk_logical == y.logical_start - c->chunk_logical &&
               x.logical_length == y.logical_length && x.mapping_count == y.mapping_count;
        for (size_t j = 0; same && j < x.mapping_count; ++j)
        {
            const litryn_text_mapping_record p =
                litryn_text_chunk_mapping(a->chunk, x.first_mapping + j);
            const litryn_text_mapping_record q =
                litryn_text_chunk_mapping(c->chunk, y.first_mapping + j);
            same = p.logical_start - a->chunk_logical == q.logical_start - c->chunk_logical &&
                   p.logical_length == q.logical_length && p.role == q.role &&
                   p.supplier == q.supplier;
        }
    }
    return same;
}

litryn_result litryn_shape_same_signature(const litryn_shape_mark *a, const litryn_shape_mark *c,
                                          litryn_vector scratch[2], bool *same)
{
    *same = a->logical_length == c->logical_length && a->item_count == c->item_count &&
            a->length - a->records == c->length - c->records &&
            memcmp(a->bytes + a->records, c->bytes + c->records, a->length - a->records) == 0;
    if (!*same)
    {
        return LITRYN_OK;
    }
    if (a->chunk && c->chunk)
    {
        /* One chunk: one place gives equal parts, and another a different `where` among the
         * bytes just compared (sign_suppliers). */
        *same = a->chunk == c->chunk
                    ? a->chunk_logical == c->chunk_logical && a->chunk_item == c->chunk_item
                    : same_records(a, c);
        return LITRYN_OK;
    }
    const unsigned char *a_bytes;
    const unsigned char *c_bytes;
    size_t a_length;
    size_t c_length;
    TRY(records_of(a, &scratch[0], &a_bytes, &a_length));
    TRY(records_of(c, &scratch[1], &c_bytes, &c_length));
    *same = a_length == c_length && (!a_length || memcmp(a_bytes, c_bytes, a_length) == 0);
    return LITRYN_OK;
}

/* ---- Texts compared. ---- */

/* A number of a signature (litryn_shape_sign_numbers). */
static bool read_number(const unsigned char *bytes, size_t length, size_t *at, litryn_u64 *out)
{
    litryn_u64 value = 0;
    for (unsigned shift = 0; *at < length && shift < 64; shift += 7)
    {
        const unsigned char byte = bytes[(*at)++];
        value |= (litryn_u64)(byte & 0x7fu) << shift;
        if (!(byte & 0x80u))
        {
            *out = value;
            return true;
        }
    }
    return false;
}

/* The supplier of the mapping signed at *at, left past it. */
static bool read_supplier(const litryn_shape_mark *m, size_t *at, litryn_u64 *supplier)
{
    bool read = true;
    for (size_t k = 0; k < 4; ++k) /* The last of its fields (litryn_shape_sign_records). */
    {
        read = read && read_number(m->bytes, m->records, at, supplier);
    }
    return read;
}

litryn_result litryn_shape_text_of(const litryn_shape_mark *m, litryn_vector *items,
                                   litryn_shape_text *out)
{
    *out = (litryn_shape_text){.mark = m};
    if (m->chunk)
    {
        out->bytes = m->chunk->bytes + m->chunk_logical;
        return LITRYN_OK;
    }
    /* As litryn_shape_sign_records wrote them. */
    size_t at = 0;
    litryn_u64 length = 0;
    litryn_u64 count = 0;
    if (!read_number(m->bytes, m->records, &at, &length) || length != m->logical_length ||
        length > m->records - at)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->bytes = m->bytes + at;
    at += (size_t)length;
    if (!read_number(m->bytes, m->records, &at, &count) || count != m->item_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_clear(items);
    for (litryn_u64 i = 0; i < count; ++i)
    {
        litryn_u64 head[5];
        litryn_u64 first = UINT32_MAX;
        bool read = true;
        for (size_t k = 0; k < sizeof(head) / sizeof(*head); ++k)
        {
            read = read && read_number(m->bytes, m->records, &at, &head[k]);
        }
        const size_t mappings = at;
        for (litryn_u64 j = 0; read && j < head[4]; ++j)
        {
            litryn_u64 supplier = 0;
            read = read_supplier(m, &at, &supplier);
            first = j ? first : supplier;
        }
        if (!read)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_shape_item item = {.length = (litryn_u32)head[2],
                                        .supplier = (litryn_u32)first,
                                        .mapping_count = (litryn_u32)head[4],
                                        .kind = (litryn_text_item_kind)head[0],
                                        .mappings = mappings};
        TRY(litryn_vector_append(items, &item, 1));
    }
    out->items = items->data;
    return LITRYN_OK;
}

static litryn_shape_item item_of(const litryn_shape_text *t, size_t i)
{
    if (t->items)
    {
        return t->items[i];
    }
    const litryn_text_chunk *c = t->mark->chunk;
    const litryn_text_item_record item = litryn_text_chunk_item(c, t->mark->chunk_item + i);
    const size_t supplier =
        item.mapping_count ? litryn_text_chunk_supplier(c, item.first_mapping) : UINT32_MAX;
    return (litryn_shape_item){.length = (litryn_u32)item.logical_length,
                               .supplier = (litryn_u32)supplier,
                               .mapping_count = (litryn_u32)item.mapping_count,
                               .kind = item.kind,
                               .mappings = item.first_mapping};
}

static litryn_shape_style style_of(const litryn_shape_mark *m, litryn_u32 supplier)
{
    return supplier < m->style_count ? m->styles[supplier] : (litryn_shape_style){0};
}

/* Whether an item in a supplier's text can stand for one in another's, the items before the two,
 * of suppliers `a` and `c`, standing for each other: both in the same style, from a paragraph's
 * start (`!to_end`) on its first line too, both or neither in the script of the one before, and
 * both or neither in a \\nobreak body, and in the one of the one before. */
static bool same_style(const litryn_shape_text *was, litryn_u32 a, litryn_u32 x,
                       const litryn_shape_text *now, litryn_u32 c, litryn_u32 y, bool to_end)
{
    const litryn_shape_style s = style_of(was->mark, x);
    const litryn_shape_style t = style_of(now->mark, y);
    const litryn_shape_style before = style_of(was->mark, a);
    const litryn_shape_style next = style_of(now->mark, c);
    return s.values == t.values && (to_end || s.twin == t.twin) && s.raised == t.raised &&
           s.depth == t.depth && (s.script == before.script) == (t.script == next.script) &&
           !s.nobreak == !t.nobreak && (s.nobreak == before.nobreak) == (t.nobreak == next.nobreak);
}

/* The style of the supplier of the mapping at *at, one of an item's, left past it. */
static litryn_shape_style next_style(const litryn_shape_text *t, size_t *at)
{
    litryn_u64 supplier = UINT32_MAX;
    if (t->items)
    {
        (void)read_supplier(t->mark, at, &supplier); /* It was read before, whole. */
    }
    else
    {
        supplier = litryn_text_chunk_supplier(t->mark->chunk, (*at)++);
    }
    return style_of(t->mark, (litryn_u32)supplier);
}

/* Whether as many suppliers gave two items, a space's one after another, in the same styles. */
static bool same_suppliers(const litryn_shape_text *was, const litryn_shape_item *x,
                           const litryn_shape_text *now, const litryn_shape_item *y)
{
    size_t a = x->mappings;
    size_t c = y->mappings;
    bool same = x->mapping_count == y->mapping_count;
    for (size_t j = 0; same && x->mapping_count > 1 && j < x->mapping_count; ++j)
    {
        same = next_style(was, &a).values == next_style(now, &c).values;
    }
    return same;
}

/* Whether inline object k of one text, counted from its start or to its end, is that of the
 * other. */
static bool same_object(const litryn_shape_mark *a, const litryn_shape_mark *c, size_t k,
                        bool to_end)
{
    if (k >= a->object_count || k >= c->object_count)
    {
        return false;
    }
    const litryn_shape_span x = a->objects[to_end ? a->object_count - 1 - k : k];
    const litryn_shape_span y = c->objects[to_end ? c->object_count - 1 - k : k];
    return x.end - x.start == y.end - y.start &&
           !memcmp(a->bytes + x.start, c->bytes + y.start, x.end - x.start);
}

/* How many of the first or the last `count` bytes of two texts are equal, whole characters. */
static size_t same_bytes(const unsigned char *a, const unsigned char *c, size_t count, bool to_end)
{
    enum
    {
        BLOCK = 64
    };

    size_t n = 0;
    while (count - n >= BLOCK &&
           !(to_end ? memcmp(a - n - BLOCK, c - n - BLOCK, BLOCK) : memcmp(a + n, c + n, BLOCK)))
    {
        n += BLOCK;
    }
    while (n < count && (to_end ? a[-(ptrdiff_t)n - 1] == c[-(ptrdiff_t)n - 1] : a[n] == c[n]))
    {
        ++n;
    }
    /* A character starts where the equal bytes stop, or starts with the first of them. */
    while (n && (to_end || n < count) && ((to_end ? *(a - n) : a[n] & c[n]) & 0xC0u) == 0x80u)
    {
        --n;
    }
    return n;
}

/* How far digits k of a paragraph, from its start or its end, are from there, and past them:
 * SIZE_MAX for none. */
static void digits_at(const litryn_shape_mark *m, size_t k, bool to_end, size_t out[2])
{
    out[0] = out[1] = SIZE_MAX;
    if (k < m->digits)
    {
        const litryn_text_digits *d = &m->chunk->digits[to_end ? m->digits - 1 - k : k];
        const size_t start = d->start - m->chunk_logical;
        out[0] = to_end ? m->logical_length - start - d->length : start;
        out[1] = out[0] + d->length;
    }
}

/* How many of the first or the last `count` bytes of two texts are digits read where they are shown
 * in both or in neither. */
static size_t same_digits(const litryn_shape_mark *a, const litryn_shape_mark *c, size_t count,
                          bool to_end)
{
    if (!a->digits && !c->digits)
    {
        return count;
    }
    if (!a->chunk || !c->chunk)
    {
        return 0;
    }
    for (size_t k = 0; k < a->digits || k < c->digits; ++k)
    {
        size_t x[2];
        size_t y[2];
        digits_at(a, k, to_end, x);
        digits_at(c, k, to_end, y);
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t first = x[i] < y[i] ? x[i] : y[i];
            if (first >= count)
            {
                return count;
            }
            if (x[i] != y[i])
            {
                return first;
            }
        }
    }
    return count;
}

size_t litryn_shape_text_common(const litryn_shape_text *was, const litryn_shape_text *now,
                                bool to_end, size_t limit)
{
    const litryn_shape_mark *a = was->mark;
    const litryn_shape_mark *c = now->mark;
    const bool tabs =
        a->tabs == c->tabs && !memcmp(a->bytes + a->records, c->bytes + c->records, a->tabs);
    size_t length = 0;
    size_t objects = 0;
    litryn_u32 before[2] = {UINT32_MAX, UINT32_MAX}; /* The suppliers of the last two items. */
    for (size_t k = 0; k < a->item_count && k < c->item_count && length < limit; ++k)
    {
        const litryn_shape_item x = item_of(was, to_end ? a->item_count - 1 - k : k);
        const litryn_shape_item y = item_of(now, to_end ? c->item_count - 1 - k : k);
        if (x.kind != y.kind ||
            ((x.supplier != before[0] || y.supplier != before[1]) &&
             !same_style(was, before[0], x.supplier, now, before[1], y.supplier, to_end)) ||
            !same_suppliers(was, &x, now, &y))
        {
            break;
        }
        if (x.kind == LITRYN_TEXT_ITEM_OBJECT && !same_object(a, c, objects++, to_end))
        {
            break;
        }
        if (!tabs && x.length == 1 &&
            was->bytes[to_end ? a->logical_length - 1 - length : length] == '\t')
        {
            break;
        }
        length += x.length < y.length ? x.length : y.length;
        if (x.length != y.length)
        {
            break;
        }
        before[0] = x.supplier;
        before[1] = y.supplier;
    }
    length = same_digits(a, c, length < limit ? length : limit, to_end);
    return same_bytes(was->bytes + (to_end ? a->logical_length : 0),
                      now->bytes + (to_end ? c->logical_length : 0), length, to_end);
}
