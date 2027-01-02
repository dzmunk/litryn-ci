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

/* Where a piece's styles stand, past its bytes, and its size: its objects follow them. */
static size_t styles_at(size_t length)
{
    const size_t align = _Alignof(litryn_shape_style);
    return (offsetof(litryn_shape_piece, bytes) + length + align - 1) / align * align;
}

static size_t piece_size(const litryn_shape_piece *p)
{
    return styles_at(p->length) + p->style_count * sizeof(litryn_shape_style) +
           p->object_count * sizeof(litryn_shape_span);
}

litryn_result litryn_shape_piece_make(litryn_allocator allocator, const litryn_shape_piece *facts,
                                      const litryn_vector *bytes, const litryn_vector *styles,
                                      const litryn_vector *objects, litryn_shape_piece **out)
{
    if (bytes->length > UINT32_MAX || styles->length > UINT32_MAX || objects->length > UINT32_MAX ||
        styles->length * sizeof(litryn_shape_style) / sizeof(litryn_shape_style) !=
            styles->length ||
        styles->length * sizeof(litryn_shape_style) >
            SIZE_MAX - styles_at(bytes->length) - objects->length * sizeof(litryn_shape_span))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_shape_piece made = *facts;
    made.allocator = allocator;
    made.references = 1;
    made.length = bytes->length;
    made.style_count = styles->length;
    made.object_count = objects->length;
    unsigned char *memory = NULL;
    TRY(litryn_allocate(allocator, piece_size(&made), _Alignof(litryn_shape_piece),
                        (void **)&memory));
    litryn_shape_piece *piece = (litryn_shape_piece *)(void *)memory;
    litryn_shape_style *s = (litryn_shape_style *)(void *)(memory + styles_at(bytes->length));
    litryn_shape_span *o = (litryn_shape_span *)(void *)(s + styles->length);
    made.styles = s;
    made.objects = o;
    *piece = made;
    if (bytes->length)
    {
        memcpy(piece->bytes, bytes->data, bytes->length);
    }
    if (styles->length)
    {
        memcpy(s, styles->data, styles->length * sizeof(*s));
    }
    if (objects->length)
    {
        memcpy(o, objects->data, objects->length * sizeof(*o));
    }
    litryn_text_chunk_hold(piece->chunk);
    *out = piece;
    return LITRYN_OK;
}

void litryn_shape_piece_drop(litryn_shape_piece *piece)
{
    if (piece && !--piece->references)
    {
        litryn_text_chunk_drop(piece->chunk);
        litryn_deallocate(piece->allocator, piece, piece_size(piece), _Alignof(litryn_shape_piece));
    }
}

/* Where a mark's pieces stand, past its bytes, and its size. */
static size_t pieces_at(size_t length)
{
    const size_t align = _Alignof(litryn_shape_link);
    return (offsetof(litryn_shape_mark, bytes) + length + align - 1) / align * align;
}

static size_t mark_size(const litryn_shape_mark *m)
{
    return pieces_at(m->length) + m->piece_count * sizeof(litryn_shape_link);
}

litryn_result litryn_shape_mark_make(litryn_allocator allocator, const litryn_shape_mark *facts,
                                     const litryn_vector *bytes, const litryn_vector *pieces,
                                     litryn_shape_mark **out)
{
    if (bytes->length > UINT32_MAX ||
        pieces->length > (SIZE_MAX - pieces_at(bytes->length)) / sizeof(litryn_shape_link))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_shape_mark made = *facts;
    made.allocator = allocator;
    made.references = 1;
    made.length = bytes->length;
    made.piece_count = pieces->length;
    unsigned char *memory = NULL;
    TRY(litryn_allocate(allocator, mark_size(&made), _Alignof(litryn_shape_mark),
                        (void **)&memory));
    litryn_shape_mark *mark = (litryn_shape_mark *)(void *)memory;
    litryn_shape_link *links = (litryn_shape_link *)(void *)(memory + pieces_at(bytes->length));
    for (size_t k = 0; k < made.piece_count; ++k)
    {
        links[k] = ((const litryn_shape_link *)pieces->data)[k];
        ++links[k].piece->references;
        made.logical_length += links[k].piece->logical_length;
        made.item_count += links[k].piece->item_count;
        made.refaced |= links[k].piece->refaced;
    }
    made.pieces = links;
    *mark = made;
    if (bytes->length)
    {
        memcpy(mark->bytes, bytes->data, bytes->length);
    }
    *out = mark;
    return LITRYN_OK;
}

void litryn_shape_mark_drop(litryn_shape_mark *mark)
{
    if (mark && !--mark->references)
    {
        for (size_t k = 0; k < mark->piece_count; ++k)
        {
            litryn_shape_piece_drop(mark->pieces[k].piece);
        }
        litryn_deallocate(mark->allocator, mark, mark_size(mark), _Alignof(litryn_shape_mark));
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

litryn_result litryn_shape_sign_records(const litryn_text_chunk *c, const litryn_shape_piece *p,
                                        litryn_shape_signer *out)
{
    const size_t shift = p->chunk_logical;
    TRY(litryn_shape_sign_number(out, p->logical_length));
    TRY(litryn_shape_sign_bytes(out, c->bytes + shift, p->logical_length));
    TRY(litryn_shape_sign_number(out, p->item_count));
    for (size_t i = 0; i < p->item_count; ++i)
    {
        const litryn_text_item_record record = litryn_text_chunk_item(c, p->chunk_item + i);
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

/* The chunk part of a piece's signature: among its bytes, or else signed from its chunk into
 * `scratch`. */
static litryn_result records_of(const litryn_shape_piece *p, litryn_vector *scratch,
                                const unsigned char **bytes, size_t *length)
{
    if (p->records)
    {
        *bytes = p->bytes;
        *length = p->records;
        return LITRYN_OK;
    }
    if (!p->chunk)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_clear(scratch);
    litryn_shape_signer w = {.out = scratch};
    TRY(litryn_shape_sign_records(p->chunk, p, &w));
    TRY(litryn_shape_sign_end(&w));
    *bytes = scratch->data;
    *length = scratch->length;
    return LITRYN_OK;
}

/* Whether the chunks of two pieces of equal lengths and as many items give them the same chunk part
 * (litryn_shape_sign_records). */
static bool same_records(const litryn_shape_piece *a, const litryn_shape_piece *c)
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

static litryn_result same_piece(const litryn_shape_piece *a, const litryn_shape_piece *c,
                                litryn_vector scratch[2], bool *same)
{
    *same =
        a == c || (a->logical_length == c->logical_length && a->item_count == c->item_count &&
                   a->length - a->records == c->length - c->records &&
                   !memcmp(a->bytes + a->records, c->bytes + c->records, a->length - a->records));
    if (a == c || !*same)
    {
        return LITRYN_OK;
    }
    if (a->chunk && c->chunk)
    {
        /* One chunk: one place gives equal parts, and another a different `where` among the
         * bytes just compared (sign_piece). */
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

litryn_result litryn_shape_same_signature(const litryn_shape_mark *a, const litryn_shape_mark *c,
                                          litryn_vector scratch[2], bool *same)
{
    *same = a->piece_count == c->piece_count && a->logical_length == c->logical_length &&
            a->item_count == c->item_count && a->length == c->length &&
            !memcmp(a->bytes, c->bytes, a->length);
    for (size_t k = 0; *same && k < a->piece_count; ++k)
    {
        *same = a->pieces[k].joins == c->pieces[k].joins;
        if (*same)
        {
            TRY(same_piece(a->pieces[k].piece, c->pieces[k].piece, scratch, same));
        }
    }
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
static bool read_supplier(const litryn_shape_piece *p, size_t *at, litryn_u64 *supplier)
{
    bool read = true;
    for (size_t k = 0; k < 4; ++k) /* The last of its fields (litryn_shape_sign_records). */
    {
        read = read && read_number(p->bytes, p->records, at, supplier);
    }
    return read;
}

/* Item i of a piece that holds its chunk. */
static litryn_shape_item held_item(const litryn_shape_piece *p, size_t i)
{
    const litryn_text_item_record item = litryn_text_chunk_item(p->chunk, p->chunk_item + i);
    const size_t supplier =
        item.mapping_count ? litryn_text_chunk_supplier(p->chunk, item.first_mapping) : UINT32_MAX;
    return (litryn_shape_item){.length = (litryn_u32)item.logical_length,
                               .supplier = (litryn_u32)supplier,
                               .mapping_count = (litryn_u32)item.mapping_count,
                               .kind = item.kind,
                               .mappings = item.first_mapping};
}

/* The next item of one that does not, as litryn_shape_sign_records wrote it at *at, left past
 * it. */
static bool read_item(const litryn_shape_piece *p, size_t *at, litryn_shape_item *out)
{
    litryn_u64 head[5];
    litryn_u64 first = UINT32_MAX;
    bool read = true;
    for (size_t k = 0; k < sizeof(head) / sizeof(*head); ++k)
    {
        read = read && read_number(p->bytes, p->records, at, &head[k]);
    }
    const size_t mappings = *at;
    for (litryn_u64 j = 0; read && j < head[4]; ++j)
    {
        litryn_u64 supplier = 0;
        read = read_supplier(p, at, &supplier);
        first = j ? first : supplier;
    }
    if (read)
    {
        *out = (litryn_shape_item){.length = (litryn_u32)head[2],
                                   .supplier = (litryn_u32)first,
                                   .mapping_count = (litryn_u32)head[4],
                                   .kind = (litryn_text_item_kind)head[0],
                                   .mappings = mappings};
    }
    return read;
}

/* Where a piece's text stands among its bytes, which say its chunk. */
static bool read_text(const litryn_shape_piece *p, size_t *at)
{
    litryn_u64 length = 0;
    *at = 0;
    return read_number(p->bytes, p->records, at, &length) && length == p->logical_length &&
           length <= p->records - *at;
}

litryn_result litryn_shape_text_of(const litryn_shape_mark *m, litryn_vector *items,
                                   litryn_shape_text *out)
{
    bool held = true;
    for (size_t k = 0; held && k < m->piece_count; ++k)
    {
        held = m->pieces[k].piece->chunk != NULL;
    }
    *out = (litryn_shape_text){.mark = m};
    if (held)
    {
        return LITRYN_OK;
    }
    litryn_vector_clear(items);
    for (size_t k = 0; k < m->piece_count; ++k)
    {
        const litryn_shape_piece *p = m->pieces[k].piece;
        size_t at = 0;
        litryn_u64 count = p->item_count;
        if (!p->chunk)
        {
            const bool read = read_text(p, &at);
            at += p->logical_length;
            if (!read || !read_number(p->bytes, p->records, &at, &count) || count != p->item_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t i = 0; i < p->item_count; ++i)
        {
            litryn_shape_item item;
            if (p->chunk)
            {
                item = held_item(p, i);
            }
            else if (!read_item(p, &at, &item))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(litryn_vector_append(items, &item, 1));
        }
    }
    out->items = items->data;
    return LITRYN_OK;
}

/* A text on its way from its start or from its end, item by item. */
typedef struct reading
{
    const litryn_shape_text *text;
    bool to_end;
    size_t pieces; /* Passed, all of them, and of the next one its items, objects and bytes. */
    size_t item, object, bytes;
    size_t items;        /* All items passed, */
    size_t apart;        /* and how many of them are no part of what is compared. */
    litryn_u32 supplier; /* Of the last one, UINT32_MAX for none or one of another piece. */
} reading;

static const litryn_shape_link *link_of(const reading *r)
{
    const litryn_shape_mark *m = r->text->mark;
    return &m->pieces[r->to_end ? m->piece_count - 1 - r->pieces : r->pieces];
}

/* Brings it to a piece with an item to read; false where none is left. */
static bool reads_on(reading *r)
{
    const size_t count = r->text->mark->piece_count;
    while (r->pieces < count && r->item == link_of(r)->piece->item_count)
    {
        ++r->pieces;
        r->item = r->object = r->bytes = 0;
        r->supplier = UINT32_MAX;
    }
    return r->pieces < count;
}

static litryn_shape_item item_of(const reading *r)
{
    const litryn_shape_piece *p = link_of(r)->piece;
    if (r->text->items)
    {
        return r->text->items[r->to_end ? r->text->mark->item_count - 1 - r->items : r->items];
    }
    return held_item(p, r->to_end ? p->item_count - 1 - r->item : r->item);
}

static litryn_shape_style style_of(const litryn_shape_piece *p, litryn_u32 supplier)
{
    return supplier < p->style_count ? p->styles[supplier] : (litryn_shape_style){0};
}

/* Whether its next item, whose style is `s`, stands in the script of the one before it, or in none
 * as that one, and the same of a \\nobreak body (litryn_shape_link.joins). */
static unsigned joins_of(const reading *r, litryn_shape_style s)
{
    if (!r->item && r->items > r->apart)
    {
        const litryn_shape_link *link = link_of(r);
        return link[r->to_end ? 1 : 0].joins & ~(1u << LITRYN_SHAPE_OWN);
    }
    const litryn_shape_style before = style_of(link_of(r)->piece, r->supplier);
    return (unsigned)(s.script == before.script) << LITRYN_SHAPE_SCRIPT |
           (unsigned)(s.nobreak == before.nobreak) << LITRYN_SHAPE_NOBREAK;
}

/* Whether the next items of two texts, of suppliers `x` and `y`, can stand for each other as those
 * before them do: both in the same style, from a paragraph's start on its first line too, and both
 * or neither in a \\nobreak body, in the one of the item before and in its script. */
static bool same_style(const reading *was, litryn_u32 x, const reading *now, litryn_u32 y)
{
    if (was->item && now->item && x == was->supplier && y == now->supplier)
    {
        return true;
    }
    const litryn_shape_style s = style_of(link_of(was)->piece, x);
    const litryn_shape_style t = style_of(link_of(now)->piece, y);
    return s.values == t.values && (was->to_end || s.twin == t.twin) && s.raised == t.raised &&
           s.depth == t.depth && !s.nobreak == !t.nobreak && joins_of(was, s) == joins_of(now, t);
}

/* The style of the supplier of the mapping at *at, one of an item's, left past it. */
static litryn_shape_style next_style(const litryn_shape_piece *p, size_t *at)
{
    litryn_u64 supplier = UINT32_MAX;
    if (p->chunk)
    {
        supplier = litryn_text_chunk_supplier(p->chunk, (*at)++);
    }
    else
    {
        (void)read_supplier(p, at, &supplier); /* It was read before, whole. */
    }
    return style_of(p, (litryn_u32)supplier);
}

/* Whether as many suppliers gave two items, a space's one after another, in the same styles. */
static bool same_suppliers(const litryn_shape_piece *was, const litryn_shape_item *x,
                           const litryn_shape_piece *now, const litryn_shape_item *y)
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

/* Whether the next inline objects of two texts are the same. */
static bool same_object(const reading *was, const reading *now)
{
    const litryn_shape_piece *a = link_of(was)->piece;
    const litryn_shape_piece *c = link_of(now)->piece;
    if (was->object >= a->object_count || now->object >= c->object_count)
    {
        return false;
    }
    const litryn_shape_span x =
        a->objects[was->to_end ? a->object_count - 1 - was->object : was->object];
    const litryn_shape_span y =
        c->objects[now->to_end ? c->object_count - 1 - now->object : now->object];
    return x.end - x.start == y.end - y.start &&
           !memcmp(a->bytes + x.start, c->bytes + y.start, x.end - x.start);
}

/* The bytes of a piece's text. */
static const unsigned char *bytes_of(const litryn_shape_piece *p)
{
    size_t at = 0;
    if (p->chunk)
    {
        return p->chunk->bytes + p->chunk_logical;
    }
    (void)read_text(p, &at); /* It was read before (litryn_shape_text_of). */
    return p->bytes + at;
}

static bool tab_next(const reading *r)
{
    const litryn_shape_piece *p = link_of(r)->piece;
    return bytes_of(p)[r->to_end ? p->logical_length - 1 - r->bytes : r->bytes] == '\t';
}

/* Whether two bytes of two texts are equal or, where `numbers` are, two digits. */
static bool same_byte(unsigned char a, unsigned char c, bool numbers)
{
    return a == c || (numbers && a >= '0' && a <= '9' && c >= '0' && c <= '9');
}

/* How many of the first or the last `count` bytes of two texts are equal (same_byte), whole
 * characters. */
static size_t same_bytes(const unsigned char *a, const unsigned char *c, size_t count, bool to_end,
                         bool numbers)
{
    enum
    {
        BLOCK = 64
    };

    size_t n = 0;
    for (bool same = true; same && n < count;)
    {
        while (count - n >= BLOCK && !(to_end ? memcmp(a - n - BLOCK, c - n - BLOCK, BLOCK)
                                              : memcmp(a + n, c + n, BLOCK)))
        {
            n += BLOCK;
        }
        const size_t end = count - n < BLOCK ? count : n + BLOCK;
        while (same && n < end)
        {
            same = to_end ? same_byte(a[-(ptrdiff_t)n - 1], c[-(ptrdiff_t)n - 1], numbers)
                          : same_byte(a[n], c[n], numbers);
            n += same;
        }
    }
    /* A character starts where the equal bytes stop, or starts with the first of them. */
    while (n && (to_end || n < count) && ((to_end ? *(a - n) : a[n] & c[n]) & 0xC0u) == 0x80u)
    {
        --n;
    }
    return n;
}

/* How far past the first or the last `from` bytes of a piece its next digits begin and end, from
 * its k-th on, which is left past them; SIZE_MAX for none. */
static void next_digits(const litryn_shape_piece *p, size_t *k, size_t from, bool to_end,
                        size_t out[2])
{
    out[0] = out[1] = SIZE_MAX;
    for (; *k < p->digits && out[1] == SIZE_MAX; ++*k)
    {
        const litryn_text_digits *d = &p->chunk->digits[to_end ? p->digits - 1 - *k : *k];
        const size_t start = d->start - p->chunk_logical;
        const size_t near = to_end ? p->logical_length - start - d->length : start;
        if (near + d->length > from)
        {
            out[0] = near > from ? near - from : 0;
            out[1] = near + d->length - from;
        }
    }
}

/* How many of the `count` bytes past those of two pieces are digits read where they are shown in
 * both or in neither. */
static size_t same_digits(const litryn_shape_piece *a, size_t from_a, const litryn_shape_piece *c,
                          size_t from_c, size_t count, bool to_end)
{
    if (!a->digits && !c->digits)
    {
        return count;
    }
    if (!a->chunk || !c->chunk)
    {
        return 0;
    }
    size_t i = 0;
    size_t j = 0;
    for (;;)
    {
        size_t x[2];
        size_t y[2];
        next_digits(a, &i, from_a, to_end, x);
        next_digits(c, &j, from_c, to_end, y);
        for (size_t k = 0; k < 2; ++k)
        {
            const size_t first = x[k] < y[k] ? x[k] : y[k];
            if (first >= count)
            {
                return count;
            }
            if (x[k] != y[k])
            {
                return first;
            }
        }
    }
}

/* A place among the bytes of a text, from its start or from its end: the pieces passed and the
 * bytes of the next one. */
typedef struct byte_place
{
    size_t pieces, bytes;
} byte_place;

static const litryn_shape_piece *piece_at(const litryn_shape_mark *m, bool to_end, byte_place *p)
{
    for (;;)
    {
        const litryn_shape_piece *piece =
            m->pieces[to_end ? m->piece_count - 1 - p->pieces : p->pieces].piece;
        if (p->bytes < piece->logical_length)
        {
            return piece;
        }
        p->bytes -= piece->logical_length;
        ++p->pieces;
    }
}

/* How many bytes two texts have in common past `x` and `y`, which are left there: at most `count`,
 * which both have. */
static size_t same_stretch(const litryn_shape_mark *a, byte_place *x, const litryn_shape_mark *c,
                           byte_place *y, size_t count, bool to_end, bool numbers)
{
    size_t n = 0;
    while (n < count)
    {
        const litryn_shape_piece *p = piece_at(a, to_end, x);
        const litryn_shape_piece *q = piece_at(c, to_end, y);
        const size_t left = p->logical_length - x->bytes;
        const size_t more = q->logical_length - y->bytes;
        size_t room = count - n < left ? count - n : left;
        room = room < more ? room : more;
        const size_t digits = numbers ? room : same_digits(p, x->bytes, q, y->bytes, room, to_end);
        const size_t same =
            same_bytes(bytes_of(p) + (to_end ? left : x->bytes),
                       bytes_of(q) + (to_end ? more : y->bytes), digits, to_end, numbers);
        n += same;
        x->bytes += same;
        y->bytes += same;
        if (same < room)
        {
            break;
        }
    }
    return n;
}

/* Whether two texts go on with the same whole piece, one or two of one chunk in the same styles
 * with the same objects, which joins the text before it in the same way. */
static bool same_whole(const reading *was, const reading *now)
{
    const litryn_shape_piece *p = link_of(was)->piece;
    const litryn_shape_piece *q = link_of(now)->piece;
    if (was->item || now->item || !p->chunk || p->chunk != q->chunk)
    {
        return false;
    }
    const bool same =
        p == q ||
        (p->chunk_logical == q->chunk_logical && p->chunk_item == q->chunk_item &&
         p->logical_length == q->logical_length && p->item_count == q->item_count &&
         p->length == q->length && !memcmp(p->bytes, q->bytes, p->length) &&
         p->style_count == q->style_count &&
         (!p->style_count || !memcmp(p->styles, q->styles, p->style_count * sizeof(*p->styles))));
    const litryn_shape_style style =
        same && p->item_count ? style_of(p, item_of(was).supplier) : (litryn_shape_style){0};
    return same && joins_of(was, style) == joins_of(now, style);
}

/* Past the piece it is at the start of. */
static void pass_piece(reading *r)
{
    const litryn_shape_piece *p = link_of(r)->piece;
    r->item = p->item_count;
    r->items += p->item_count;
}

/* Past an item, one of an inline object or not. */
static void pass_item(reading *r, const litryn_shape_item *item)
{
    ++r->item;
    ++r->items;
    r->object += item->kind == LITRYN_TEXT_ITEM_OBJECT;
    r->bytes += item->length;
    r->supplier = item->supplier;
}

/* An item that shows nothing: white space taken away at the end of its paragraph. */
static bool bare(const litryn_shape_item *item)
{
    return item->kind == LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY && !item->length;
}

/* Past the bare ones of two items the texts end with, which one of them has alone: what is compared
 * ends before them. */
static bool pass_bare(reading *was, const litryn_shape_item *i, reading *now,
                      const litryn_shape_item *j)
{
    if (!bare(i) && !bare(j))
    {
        return false;
    }
    if (bare(i))
    {
        pass_item(was, i);
    }
    if (bare(j))
    {
        pass_item(now, j);
    }
    was->apart = was->items;
    now->apart = now->items;
    was->supplier = now->supplier = UINT32_MAX;
    return true;
}

size_t litryn_shape_text_common(const litryn_shape_text *was, const litryn_shape_text *now,
                                bool to_end, bool numbers, size_t limit, size_t apart[2])
{
    const litryn_shape_mark *a = was->mark;
    const litryn_shape_mark *c = now->mark;
    const bool tabs = a->tabs == c->tabs && !memcmp(a->bytes, c->bytes, a->tabs);
    reading r = {.text = was, .to_end = to_end, .supplier = UINT32_MAX};
    reading s = {.text = now, .to_end = to_end, .supplier = UINT32_MAX};
    /* What the items passed have, and how much of it is known to read the same: a piece passed
     * whole does. */
    size_t length = 0;
    size_t read = 0;
    byte_place x = {0};
    byte_place y = {0};
    while (length < limit && reads_on(&r) && reads_on(&s))
    {
        const litryn_shape_piece *p = link_of(&r)->piece;
        if (tabs && p->logical_length <= limit - length && same_whole(&r, &s))
        {
            const size_t behind = length - read;
            const size_t same = same_stretch(a, &x, c, &y, behind, to_end, numbers);
            if (same < behind)
            {
                apart[0] = r.apart;
                apart[1] = s.apart;
                return read + same;
            }
            x.bytes += p->logical_length;
            y.bytes += p->logical_length;
            length += p->logical_length;
            read = length;
            pass_piece(&r);
            pass_piece(&s);
            continue;
        }
        const litryn_shape_item i = item_of(&r);
        const litryn_shape_item j = item_of(&s);
        if (i.kind != j.kind || !same_style(&r, i.supplier, &s, j.supplier) ||
            !same_suppliers(p, &i, link_of(&s)->piece, &j) ||
            (i.kind == LITRYN_TEXT_ITEM_OBJECT && !same_object(&r, &s)) ||
            (!tabs && i.length == 1 && tab_next(&r)))
        {
            if (to_end && !length && pass_bare(&r, &i, &s, &j))
            {
                continue;
            }
            break;
        }
        length += i.length < j.length ? i.length : j.length;
        if (i.length != j.length)
        {
            break;
        }
        pass_item(&r, &i);
        pass_item(&s, &j);
    }
    apart[0] = r.apart;
    apart[1] = s.apart;
    length = length < limit ? length : limit;
    return read + same_stretch(a, &x, c, &y, length - read, to_end, numbers);
}
