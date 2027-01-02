#include "eight_bytes.h"
#include "hash_slot.h"
#include "litryn/vector.h"
#include "math_parse.h"
#include "record_room.h"
#include "source_cursor.h"
#include "space_kind.h"
#include "text_flow.h"
#include "text_notes.h"
#include "unicode_word.h"
#include "utf8.h"
#include <string.h>

typedef struct frame
{
    size_t context, expected_children, children;
    bool paragraph;
} frame;

typedef litryn_text_flow_builder builder;

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK || b->report.outcome != LITRYN_TEXT_ITEMIZED) \
        { \
            return status_; \
        } \
    } while (0)

/* Status only: the chunk helpers run outside any builder. */
#define PASS(expression) \
    do \
    { \
        const litryn_result pass_ = (expression); \
        if (pass_ != LITRYN_OK) \
        { \
            return pass_; \
        } \
    } while (0)

static bool same_owner(litryn_flow_owner a, litryn_flow_owner b)
{
    return a.domain == b.domain && a.occurrence == b.occurrence && a.construction == b.construction;
}

static void chunk_release(litryn_text_chunk *c)
{
    if (c && !--c->references)
    {
        litryn_deallocate(c->allocator, c, c->bytes_held, _Alignof(litryn_text_chunk));
    }
}

/* What a chunk is made from beyond the scratch records: whether its paragraph goes on past it,
 * and, when it can be kept, the fragments it was built from and what building it charged. */
typedef struct chunk_source
{
    const litryn_typography_fragment *fragments;
    size_t fragment_count;
    bool parted, keepable;
    litryn_text_locate_fn locate;
    void *locate_user;
    litryn_text_chunk_charges charges;
} chunk_source;

static bool supplier_is(litryn_text_itemization *r, size_t k, litryn_flow_owner owner,
                        litryn_authored_handle text, size_t context)
{
    const litryn_text_supplier *s = &((const litryn_text_supplier *)r->suppliers.data)[k];
    ++r->suppliers_compared;
    return same_owner(s->owner, owner) && litryn_authored_handle_equal(s->text, text) &&
           s->context == context;
}

/* Where the open chunk's table of suppliers has the ordinal of this one, plus one, or the empty
 * place it would take. */
static size_t *supplier_place(litryn_text_itemization *r, litryn_flow_owner owner,
                              litryn_authored_handle text, size_t context)
{
    size_t *places = r->supplier_places.data;
    const size_t mask = r->supplier_places.length - 1;
    const litryn_u64 key =
        (((litryn_u64)owner.occurrence * 31 + owner.construction) * 31 + context) * 31 + text.index;
    size_t at = litryn_hash_slot(key, mask);
    while (places[at] && !supplier_is(r, places[at] - 1, owner, text, context))
    {
        at = (at + 1) & mask;
    }
    return &places[at];
}

/* The open chunk has no supplier yet. */
static void suppliers_clear(litryn_text_itemization *r)
{
    litryn_vector_clear(&r->suppliers);
    litryn_vector_clear(&r->supplier_places);
}

/* One more supplier, which the open chunk has not yet, in a table at least twice as large. */
static litryn_result supplier_add(litryn_text_itemization *r, const litryn_text_supplier *made)
{
    PASS(litryn_vector_append(&r->suppliers, made, 1));
    const litryn_text_supplier *ss = r->suppliers.data;
    const size_t count = r->suppliers.length;
    size_t from = count - 1;
    if (r->supplier_places.length / 2 < count)
    {
        const size_t size = r->supplier_places.length ? r->supplier_places.length * 2 : 4;
        PASS(litryn_vector_reserve(&r->supplier_places, size));
        memset(r->supplier_places.data, 0, size * sizeof(size_t));
        r->supplier_places.length = size;
        from = 0;
    }
    for (size_t k = from; k < count; ++k)
    {
        *supplier_place(r, ss[k].owner, ss[k].text, ss[k].context) = k + 1;
    }
    return LITRYN_OK;
}

/* The open chunk's supplier a mapping or fragment names: added when new unless `find` (then
 * SIZE_MAX when absent). */
static litryn_result supplier_of(litryn_text_itemization *r, litryn_flow_owner owner,
                                 litryn_authored_handle text, size_t context, size_t origin,
                                 bool find, size_t *out)
{
    const size_t count = r->suppliers.length;
    size_t k = r->supplier_last;
    if (k >= count || !supplier_is(r, k, owner, text, context))
    {
        const size_t place = count ? *supplier_place(r, owner, text, context) : 0;
        if (!place && find)
        {
            *out = SIZE_MAX;
            return LITRYN_OK;
        }
        const litryn_text_supplier made = {
            .owner = owner, .text = text, .context = context, .origin_base = origin};
        PASS(place ? LITRYN_OK : supplier_add(r, &made));
        k = place ? place - 1 : count;
        r->supplier_last = k;
    }
    *out = k;
    return LITRYN_OK;
}

static bool within(size_t start, size_t length, size_t total)
{
    return start <= total && length <= total - start;
}

/* Each supplier's reach (litryn_text_chunk_reach) into `out`, and whether the chunk has them:
 * false for a record outside the chunk or a mapping into an included file. */
static bool chunk_reaches(litryn_text_chunk *c, litryn_text_chunk_reach *out)
{
    for (size_t k = 0; k < c->supplier_count; ++k)
    {
        out[k] = (litryn_text_chunk_reach){INT64_MAX, INT64_MAX,  INT64_MIN, false,
                                           false,     UINT32_MAX, INT64_MIN};
    }
    size_t previous = 0;
    c->ordered_suppliers = true;
    for (size_t i = 0; i < c->mapping_count; ++i)
    {
        const litryn_text_mapping_record record = litryn_text_chunk_mapping(c, i);
        const litryn_text_mapping_record *m = &record;
        if (m->supplier >= c->supplier_count ||
            !within(m->logical_start, m->logical_length, c->byte_count) || m->source_entry ||
            m->origin_length > (size_t)INT64_MAX / 2)
        {
            return false;
        }
        /* An origin before its supplier's base wraps: as a signed offset it is negative. */
        const size_t half = SIZE_MAX / 2;
        if ((m->origin_start <= half && m->origin_start > (size_t)INT64_MAX / 2) ||
            (m->origin_start > half && SIZE_MAX - m->origin_start > (size_t)INT64_MAX / 2))
        {
            return false;
        }
        const int64_t start = m->origin_start <= half ? (int64_t)m->origin_start
                                                      : -(int64_t)(SIZE_MAX - m->origin_start) - 1;
        litryn_text_chunk_reach *r = &out[m->supplier];
        int64_t *least = m->origin_length ? &r->start : &r->empty_start;
        *least = start < *least ? start : *least;
        const int64_t end = start + (int64_t)m->origin_length;
        r->end = end > r->end ? end : r->end;
        if (m->origin_length)
        {
            r->written_end = end > r->written_end ? end : r->written_end;
        }
        if (m->logical_length)
        {
            if (previous > m->supplier || m->logical_start >= UINT32_MAX)
            {
                c->ordered_suppliers = false;
            }
            else if (r->first_logical == UINT32_MAX)
            {
                r->first_logical = (litryn_u32)m->logical_start;
            }
            previous = m->supplier;
        }
        r->mapped = true;
    }
    for (size_t i = 0; i < c->item_count; ++i)
    {
        const litryn_text_item_record record = litryn_text_chunk_item(c, i);
        const litryn_text_item_record *item = &record;
        if (!within(item->logical_start, item->logical_length, c->byte_count) ||
            !within(item->first_mapping, item->mapping_count, c->mapping_count))
        {
            return false;
        }
        if (item->mapping_count)
        {
            out[litryn_text_chunk_supplier(c, item->first_mapping)].itemed = true;
        }
    }
    return true;
}

/* Scratch mapping m as its chunk's record, its supplier already made. */
static litryn_result mapping_record(litryn_text_itemization *r, size_t bytes_from,
                                    const litryn_text_mapping *m, litryn_text_mapping_record *out)
{
    size_t k;
    PASS(supplier_of(r, m->owner, m->text, m->context, 0, true, &k));
    if (k == SIZE_MAX || m->logical_start < bytes_from)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_supplier *ss = r->suppliers.data;
    *out = (litryn_text_mapping_record){.supplier = k,
                                        .generated_start = m->generated_start,
                                        .generated_length = m->generated_length,
                                        .fragment_index = m->fragment_index,
                                        .source_entry = m->origin.source_entry,
                                        .origin_occurrence = m->origin.occurrence,
                                        .origin_role = m->origin.role,
                                        .origin_start = m->origin.start - ss[k].origin_base,
                                        .origin_length = m->origin.length,
                                        .logical_start = m->logical_start - bytes_from,
                                        .logical_length = m->logical_length,
                                        .role = m->role};
    return LITRYN_OK;
}

/* Scratch item t as its chunk's record, its mappings from `base` on. */
static litryn_result item_record(const litryn_text_itemization *r, size_t bytes_from, size_t base,
                                 const litryn_text_item *t, litryn_text_item_record *out)
{
    const size_t mappings = r->mappings.length;
    const litryn_text_mapping *ms = r->mappings.data;
    if (t->logical_start < bytes_from || t->first_mapping < base ||
        t->first_mapping + t->mapping_count > base + mappings ||
        (t->mapping_count && ms[t->first_mapping - base].context != t->context))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_text_item_record){.kind = t->kind,
                                     .suppression = t->suppression,
                                     .logical_start = t->logical_start - bytes_from,
                                     .logical_length = t->logical_length,
                                     .first_mapping = t->first_mapping - base,
                                     .mapping_count = t->mapping_count};
    return LITRYN_OK;
}

/* The scratch records and the bytes since the open chunk began as one chunk, its suppliers in
 * r->suppliers. */
static litryn_result chunk_make(litryn_text_itemization *r, const chunk_source *source,
                                litryn_text_chunk **out)
{
    const size_t items = r->items.length;
    const size_t mappings = r->mappings.length;
    const size_t digits = r->digits.length;
    const size_t bytes_from = r->chunk_logical;
    const size_t text = r->bytes.length;
    const litryn_text_mapping *ms = r->mappings.data;
    litryn_result status = LITRYN_OK;
    suppliers_clear(r);
    for (size_t i = 0; status == LITRYN_OK && i < mappings; ++i)
    {
        size_t k;
        status =
            supplier_of(r, ms[i].owner, ms[i].text, ms[i].context, ms[i].origin.start, false, &k);
    }
    const size_t suppliers = r->suppliers.length;
    /* Its records packed, unless a number does not fit. */
    const litryn_text_item *is = r->items.data;
    const size_t base = r->mapping_count; /* Mappings already in chunks. */
    bool wide = false;
    for (size_t i = 0; status == LITRYN_OK && !wide && i < mappings; ++i)
    {
        litryn_text_mapping_record m;
        status = mapping_record(r, bytes_from, &ms[i], &m);
        litryn_text_mapping_packed packed;
        wide = status == LITRYN_OK && !litryn_text_mapping_pack(&m, &packed);
    }
    for (size_t i = 0; status == LITRYN_OK && !wide && i < items; ++i)
    {
        litryn_text_item_record t;
        status = item_record(r, bytes_from, base, &is[i], &t);
        litryn_text_item_packed packed;
        wide = status == LITRYN_OK && !litryn_text_item_pack(&t, &packed);
    }
    /* Its fragments and locators only when every fragment names a supplier with a record and every
     * Text has a locator. */
    bool keepable = status == LITRYN_OK && source->keepable && source->fragment_count;
    const size_t fragments = keepable ? source->fragment_count : 0;
    /* Where its records go, those with 64-bit numbers first; packed ones are 4-byte aligned. */
    size_t total = sizeof(litryn_text_chunk);
    bool fits = true;
#define ROOM(count, type) litryn_record_room(&total, count, sizeof(type), _Alignof(type), &fits)
    const size_t locators_at = ROOM(keepable ? suppliers : 0, litryn_u64);
    const size_t reaches_at = ROOM(suppliers, litryn_text_chunk_reach);
    const size_t digits_at = ROOM(digits, litryn_text_digits);
    const size_t fragments_at = ROOM(fragments, litryn_text_fragment_record);
    const size_t items_at =
        wide ? ROOM(items, litryn_text_item_record) : ROOM(items, litryn_text_item_packed);
    const size_t mappings_at = wide ? ROOM(mappings, litryn_text_mapping_record)
                                    : ROOM(mappings, litryn_text_mapping_packed);
    const size_t bytes_at = ROOM(text, unsigned char);
#undef ROOM
    status = status == LITRYN_OK && !fits ? LITRYN_ERROR_OVERFLOW : status;
    unsigned char *memory = NULL;
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(r->chunk_allocator, total, _Alignof(litryn_text_chunk),
                                 (void **)&memory);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_text_chunk *c = (litryn_text_chunk *)(void *)memory;
    litryn_u64 *lr = (litryn_u64 *)(void *)(memory + locators_at);
    litryn_text_chunk_reach *rr = (litryn_text_chunk_reach *)(void *)(memory + reaches_at);
    litryn_text_digits *dr = (litryn_text_digits *)(void *)(memory + digits_at);
    litryn_text_fragment_record *fr =
        (litryn_text_fragment_record *)(void *)(memory + fragments_at);
    void *ir = memory + items_at;
    void *mr = memory + mappings_at;
    unsigned char *br = memory + bytes_at;
    *c = (litryn_text_chunk){.allocator = r->chunk_allocator,
                             .references = 1,
                             .bytes_held = total,
                             .item_count = items,
                             .mapping_count = mappings,
                             .byte_count = text,
                             .supplier_count = suppliers,
                             .fragment_count = fragments,
                             .digits_count = digits,
                             .packed_items = wide ? NULL : (litryn_text_item_packed *)ir,
                             .packed_mappings = wide ? NULL : (litryn_text_mapping_packed *)mr,
                             .wide_items = wide ? (litryn_text_item_record *)ir : NULL,
                             .wide_mappings = wide ? (litryn_text_mapping_record *)mr : NULL,
                             .bytes = br,
                             .digits = dr,
                             .goes_on = litryn_text_build_goes_on(&r->chunks),
                             .parted = source->parted,
                             .fragments = fr,
                             .locators = keepable ? lr : NULL,
                             .charges = source->charges};
    const litryn_text_supplier *ss = r->suppliers.data;
    for (size_t i = 0; status == LITRYN_OK && i < mappings; ++i)
    {
        litryn_text_mapping_record m;
        status = mapping_record(r, bytes_from, &ms[i], &m);
        c->malformed |= litryn_text_stands_as_mark(ms[i].role);
        if (status == LITRYN_OK && wide)
        {
            ((litryn_text_mapping_record *)mr)[i] = m;
        }
        else if (status == LITRYN_OK)
        {
            (void)litryn_text_mapping_pack(&m, &((litryn_text_mapping_packed *)mr)[i]);
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < items; ++i)
    {
        litryn_text_item_record t;
        status = item_record(r, bytes_from, base, &is[i], &t);
        if (status == LITRYN_OK && wide)
        {
            ((litryn_text_item_record *)ir)[i] = t;
        }
        else if (status == LITRYN_OK)
        {
            (void)litryn_text_item_pack(&t, &((litryn_text_item_packed *)ir)[i]);
        }
    }
    for (size_t i = 0; i < digits; ++i)
    {
        dr[i] = ((const litryn_text_digits *)r->digits.data)[i];
        dr[i].start -= bytes_from;
    }
    for (size_t i = 0; status == LITRYN_OK && i < fragments; ++i)
    {
        const litryn_typography_fragment *f = &source->fragments[i];
        size_t k;
        status = supplier_of(r, f->owner, f->text, f->context, 0, true, &k);
        if (status == LITRYN_OK && k == SIZE_MAX)
        {
            keepable = false; /* It made no record: kept by none. */
            break;
        }
        fr[i] = (litryn_text_fragment_record){.supplier = k,
                                              .fragment_index = f->fragment_index,
                                              .kind = f->authored.kind,
                                              .value = f->authored.value,
                                              .domain = f->owner.domain,
                                              .origin_start =
                                                  f->authored.origin.start - ss[k].origin_base,
                                              .origin_length = f->authored.origin.length};
    }
    for (size_t k = 0; status == LITRYN_OK && keepable && k < suppliers; ++k)
    {
        litryn_u64 token = 0;
        if (litryn_authored_handle_is_valid(ss[k].text) &&
            (!source->locate(source->locate_user, ss[k].text, &token) || !token))
        {
            keepable = false;
        }
        lr[k] = token;
    }
    if (status != LITRYN_OK)
    {
        chunk_release(c);
        return status;
    }
    c->keepable = keepable;
    if (!keepable)
    {
        c->fragment_count = 0;
        c->locators = NULL;
    }
    c->reaches = chunk_reaches(c, rr) ? rr : NULL;
    if (text)
    {
        memcpy(br, r->bytes.data, text);
        c->soft_hyphen = litryn_text_soft_hyphen(br, text);
    }
    *out = c;
    return LITRYN_OK;
}

size_t litryn_text_itemization_paragraphs(const litryn_text_itemization *r)
{
    return litryn_text_build_begun(&r->chunks) - r->ended + (r->open.record != NULL);
}

bool litryn_text_flow_step_back(const litryn_text_itemization *r, litryn_text_flow_back *k)
{
    const bool begun = k->begun;
    k->begun = true;
    if (!begun && r->open.record)
    {
        k->at = r->open;
        k->record = (litryn_text_paragraph_record *)(uintptr_t)r->open.record;
        k->index = litryn_text_build_begun(&r->chunks);
        return true;
    }
    if (!litryn_text_build_back_begun(&r->chunks, &k->chunk))
    {
        return false;
    }
    k->at = litryn_text_place_paragraph(&k->chunk.at);
    k->record = litryn_text_part_record(k->chunk.at.part);
    k->index = k->chunk.at.paragraph;
    return true;
}

litryn_result litryn_text_itemization_paragraph(litryn_text_itemization *r, litryn_text_cursor *c,
                                                size_t i, litryn_text_paragraph *out,
                                                litryn_text_paragraph_record **record)
{
    litryn_text_place place;
    PASS(litryn_text_build_place_begun(&r->chunks, c, i, &place));
    *out = litryn_text_place_paragraph(&place);
    if (record)
    {
        *record = litryn_text_part_record(place.part);
    }
    return out->record ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Whether a supplier's text is a footnote's mark, which stands in a context of its own. */
static bool marks_note(const litryn_typography_store *s, litryn_typography_cursor *at,
                       const litryn_text_supplier *x)
{
    const litryn_typography_context *c = x->owner.domain == LITRYN_FLOW_GENERATED
                                             ? litryn_typography_context_in(s, at, x->context)
                                             : NULL;
    return c && c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
}

/* Tells the chunks which footnotes' marks begin in `c`, the one that is next, and whether the body
 * of one begins with the open paragraph, which it ends. */
static litryn_result tell_notes(litryn_text_itemization *r, const litryn_text_chunk *c)
{
    const litryn_typography_store *store = litryn_typography_store_of(r->typography);
    const litryn_text_supplier *of = r->suppliers.data;
    litryn_typography_cursor at = {0};
    bool marked = false;
    for (size_t k = 0; !marked && k < c->supplier_count; ++k)
    {
        marked = marks_note(store, &at, &of[k]);
    }
    for (size_t i = 0; marked && i < c->mapping_count; ++i)
    {
        const litryn_text_mapping_record m = litryn_text_chunk_mapping(c, i);
        const litryn_text_supplier *x = &of[m.supplier];
        if (m.logical_length && x->context + 1 != r->mark && marks_note(store, &at, x))
        {
            r->mark = x->context + 1;
            PASS(litryn_text_build_note(&r->chunks, r->chunk_allocator, false, m.logical_start));
        }
    }
    if (!r->open.record || !litryn_text_notes_count(litryn_text_sequence_notes(r->chunks.made)))
    {
        return LITRYN_OK; /* The bodies follow the marks. */
    }
    const size_t body = litryn_typography_note_round(store, &at, r->open.context, true);
    if (body == LITRYN_TYPOGRAPHY_NONE)
    {
        return LITRYN_OK;
    }
    litryn_text_back before = {0};
    const bool goes_on =
        litryn_text_build_back_begun(&r->chunks, &before) &&
        litryn_typography_note_round(
            store, &at, litryn_text_place_context_of(&before.at, before.at.part->paragraph.context),
            true) == body;
    return goes_on ? LITRYN_OK : litryn_text_build_note(&r->chunks, r->chunk_allocator, true, 0);
}

/* A chunk of the open chunk's suppliers after those before it, holding the paragraph that begins
 * in it if there is one, and the records it holds. */
static litryn_result chunk_add(litryn_text_itemization *r, const litryn_text_chunk *c)
{
    litryn_text_paragraph p = r->open;
    p.logical_start -= r->chunk_logical;
    p.first_item -= r->item_count;
    p.first_mapping -= r->mapping_count;
    PASS(tell_notes(r, c));
    PASS(litryn_text_build_add(&r->chunks, r->chunk_allocator,
                               &(litryn_text_made){.chunk = c,
                                                   .suppliers = r->suppliers.data,
                                                   .paragraph = p.record ? &p : NULL,
                                                   .objects = r->objects.data,
                                                   .object_count = r->objects.length,
                                                   .typography = r->typography}));
    if (r->objects.length) /* The part holds them now. */
    {
        litryn_vector_clear(&r->objects);
        litryn_held_text_destroy(&r->names);
        litryn_held_text_init(&r->names, r->allocator);
    }
    if (p.record) /* The chunk's part holds its block now. */
    {
        litryn_typography_paragraph_release(r->typography, p.record->paragraph_defaults);
        r->open.record = NULL;
    }
    r->item_count += c->item_count;
    r->mapping_count += c->mapping_count;
    r->chunk_logical += c->byte_count;
    litryn_vector_clear(&r->bytes);
    return LITRYN_OK;
}

/* The records since the last chunk, and the bytes since it, as the next chunk, which ends where
 * its paragraph does or is parted (litryn_text_flow_part); the last holds what follows the last
 * paragraph. The scratch vectors then hold only what follows. */
static litryn_result chunk_records(litryn_text_itemization *r, const chunk_source *source)
{
    litryn_text_chunk *c = NULL;
    PASS(chunk_make(r, source, &c));
    const litryn_result added = chunk_add(r, c);
    chunk_release(c); /* Held by the sequence. */
    PASS(added);
    litryn_vector_clear(&r->items);
    litryn_vector_clear(&r->mappings);
    litryn_vector_clear(&r->digits);
    return LITRYN_OK;
}

static litryn_result chunk_trailing(litryn_text_itemization *r)
{
    if (r->open.record || r->ended || litryn_text_build_goes_on(&r->chunks))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const chunk_source none = {0};
    PASS(chunk_records(r, &none));
    r->ended = true;
    litryn_vector_destroy(&r->bytes);
    litryn_vector_destroy(&r->items);
    litryn_vector_destroy(&r->mappings);
    litryn_vector_destroy(&r->digits);
    return LITRYN_OK;
}

/* A slot of the chunks offered: its token zero while it is empty, its chunk NULL where two share
 * the token. */
typedef struct offered_chunk
{
    litryn_u64 token;
    litryn_text_chunk *chunk;
} offered_chunk;

/* The token a chunk is found by: its first fragment's Text locator with one. */
static litryn_u64 chunk_key(const litryn_text_chunk *c)
{
    for (size_t i = 0; i < c->fragment_count; ++i)
    {
        const litryn_u64 token = c->locators[c->fragments[i].supplier];
        if (token)
        {
            return token;
        }
    }
    return 0;
}

/* The token's slot, or the empty one it would take. */
static offered_chunk *offered_at(const litryn_vector *offered, litryn_u64 token)
{
    offered_chunk *slots = offered->data;
    const size_t mask = offered->length - 1;
    size_t k = litryn_hash_slot(token, mask);
    while (slots[k].token && slots[k].token != token)
    {
        k = (k + 1) & mask;
    }
    return &slots[k];
}

/* Room for so many chunks offered in all: a power of two of slots, at least twice as many. */
static litryn_result offered_room(litryn_vector *offered, size_t count)
{
    size_t slots = offered->length ? offered->length : 4;
    while (slots / 2 < count)
    {
        if (slots > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        slots *= 2;
    }
    if (slots == offered->length)
    {
        return LITRYN_OK;
    }
    litryn_vector grown;
    PASS(litryn_vector_init(&grown, offered->allocator, sizeof(offered_chunk),
                            _Alignof(offered_chunk)));
    PASS(litryn_vector_reserve_exact(&grown, slots));
    memset(grown.data, 0, slots * sizeof(offered_chunk));
    grown.length = slots;
    const offered_chunk *was = offered->data;
    for (size_t k = 0; k < offered->length; ++k)
    {
        if (was[k].token)
        {
            *offered_at(&grown, was[k].token) = was[k];
        }
    }
    litryn_vector_destroy(offered);
    *offered = grown;
    return LITRYN_OK;
}

litryn_result litryn_text_flow_offer(litryn_text_flow_builder *b,
                                     const litryn_text_sequence *previous, size_t from, size_t to)
{
    if (from >= to || !b->locate)
    {
        return LITRYN_OK;
    }
    PASS(offered_room(&b->offered, b->offered_count + (to - from)));
    litryn_text_cursor at = {0};
    for (size_t i = from; i < to; ++i)
    {
        litryn_text_chunk *c =
            (litryn_text_chunk *)(void *)litryn_text_place_at(&at, previous, i)->chunk;
        const litryn_u64 token = c->keepable ? chunk_key(c) : 0;
        if (!token)
        {
            continue;
        }
        offered_chunk *slot = offered_at(&b->offered, token);
        b->offered_count += !slot->token;
        slot->chunk = !slot->token || slot->chunk == c ? c : NULL;
        slot->token = token;
    }
    return LITRYN_OK;
}

void litryn_text_flow_release(litryn_text_flow_builder *b)
{
    litryn_vector_destroy(&b->log);
    litryn_vector_destroy(&b->offered);
    litryn_vector_destroy(&b->labels);
}

#undef PASS

/* The open chunk, with what came before its paragraph since the last, closed: the paragraph is
 * finished, or `parted` here. */
static litryn_result chunk_close(builder *b, bool parted)
{
    litryn_text_itemization *r = b->result;
    const litryn_text_paragraph_record *p = r->open.record;
    if (b->pending != r->items.length || !p != litryn_text_build_goes_on(&r->chunks))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    chunk_source source = {.fragments = b->log.data,
                           .fragment_count = b->log.length,
                           .parted = parted,
                           .locate = b->locate,
                           .locate_user = b->locate_user,
                           .keepable =
                               b->keepable && (!p || (p->kind == LITRYN_TEXT_PARAGRAPH_TEXT &&
                                                      !p->heading_level && !p->list_marker))};
    if (source.keepable && b->budget)
    {
        source.charges =
            (litryn_text_chunk_charges){.visits = b->budget->visits - b->charged.visits,
                                        .bytes = b->budget->bytes - b->charged.bytes,
                                        .records = b->budget->records - b->charged.records,
                                        .logical = b->budget->logical - b->charged.logical};
    }
    source.charges.fragments = b->report.work.fragments - b->worked.fragments;
    source.charges.source_spans = b->report.work.source_spans - b->worked.source_spans;
    source.charges.source_bytes = b->report.work.source_bytes - b->worked.source_bytes;
    const litryn_result status = chunk_records(r, &source);
    litryn_vector_clear(&b->log);
    b->keepable = false;
    b->pending = 0;
    b->group = SIZE_MAX;
    return status;
}

static litryn_result fragment_materialize(builder *b, const litryn_typography_fragment *fragment);

/* The logged fragments built in order, as they would have been as they came. */
static litryn_result replay(builder *b)
{
    b->deferring = false;
    const litryn_typography_fragment *fs = b->log.data;
    for (size_t i = 0; i < b->log.length; ++i)
    {
        TRY(fragment_materialize(b, &fs[i]));
    }
    return LITRYN_OK;
}

static bool same_key(const litryn_text_supplier *a, const litryn_typography_fragment *f)
{
    return same_owner(a->owner, f->owner) && litryn_authored_handle_equal(a->text, f->text) &&
           a->context == f->context;
}

/* Where a header's or a footer's lines sit, by the text of the paragraph that ends: left, centre
 * and right parts between tabs start at the start (LANGUAGE "Headers and footers"). */
static void place_parts(litryn_text_itemization *r, const unsigned char *text, size_t length)
{
    litryn_composition_placement *placement = &r->open_record.paragraph_composition.placement;
    if (*placement == LITRYN_COMPOSITION_PLACE_PARTS)
    {
        *placement = memchr(text, '\t', length) ? LITRYN_COMPOSITION_PLACE_START
                                                : LITRYN_COMPOSITION_PLACE_CENTER;
    }
}

/* Whether a forced line end is the last of a chunk. */
static bool line_ends(const litryn_text_chunk *c)
{
    return c->item_count &&
           litryn_text_chunk_item(c, c->item_count - 1).kind == LITRYN_TEXT_ITEM_HARD_BREAK;
}

/* The open chunk, ending before what begins with `next` (OTHER: with its paragraph), as the one
 * offered that its logged fragments match, if one does: the same fragments of the same Texts (by
 * locator), each supplier's origins laid out as there, its suppliers this evaluation's. Its records
 * are then that chunk's, its charges replayed. A locator names one node for its domain's life and
 * pages are immutable, so a Text whose bytes changed is a new node with a new locator: equal
 * locators and origin lengths are equal bytes. Records read no context's values (verbatim text,
 * which reads its literal mode, is never kept), only which fragments share a supplier, checked
 * here, and on which side of it the paragraph goes on, and before what: with no forced line end at
 * its end it has a space that shows there before a word, and none before a space. */
static litryn_result keep(builder *b, litryn_text_flow_next next, bool *kept)
{
    *kept = false;
    litryn_text_itemization *r = b->result;
    const litryn_typography_fragment *fs = b->log.data;
    const size_t n = b->log.length;
    litryn_u64 key = 0;
    for (size_t i = 0; i < n && !key; ++i)
    {
        if (litryn_authored_handle_is_valid(fs[i].text) &&
            !b->locate(b->locate_user, fs[i].text, &key))
        {
            return LITRYN_OK;
        }
    }
    litryn_text_chunk *c = key ? offered_at(&b->offered, key)->chunk : NULL;
    if (!c || c->fragment_count != n || r->items.length || r->mappings.length || r->bytes.length ||
        c->goes_on != litryn_text_build_goes_on(&r->chunks) ||
        c->parted != (next != LITRYN_TEXT_FLOW_OTHER) ||
        (c->parted && !line_ends(c) &&
         (next == LITRYN_TEXT_FLOW_LINE ||
          (litryn_text_chunk_item(c, c->item_count - 1).kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE) !=
              (next == LITRYN_TEXT_FLOW_WORD))))
    {
        return LITRYN_OK;
    }
    suppliers_clear(r);
    TRY(litryn_vector_reserve(&r->suppliers, c->supplier_count));
    litryn_text_supplier *made = r->suppliers.data;
    for (size_t j = 0; j < c->supplier_count; ++j)
    {
        made[j] =
            (litryn_text_supplier){.owner = {.domain = LITRYN_FLOW_MIXED}, .context = SIZE_MAX};
    }
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_text_fragment_record *x = &c->fragments[i];
        const litryn_typography_fragment *f = &fs[i];
        if (x->supplier >= c->supplier_count || x->kind != f->authored.kind ||
            x->value != f->authored.value || x->fragment_index != f->fragment_index ||
            x->domain != f->owner.domain || x->origin_length != f->authored.origin.length)
        {
            return LITRYN_OK;
        }
        litryn_text_supplier *t = &made[x->supplier];
        const size_t base = f->authored.origin.start - x->origin_start;
        if (t->context == SIZE_MAX)
        {
            litryn_u64 token = 0;
            if (litryn_authored_handle_is_valid(f->text) &&
                !b->locate(b->locate_user, f->text, &token))
            {
                return LITRYN_OK;
            }
            if (token != c->locators[x->supplier])
            {
                return LITRYN_OK;
            }
            *t = (litryn_text_supplier){
                .owner = f->owner, .text = f->text, .context = f->context, .origin_base = base};
        }
        else if (!same_key(t, f) || t->origin_base != base)
        {
            return LITRYN_OK;
        }
        /* Building merges a fragment into the last mapping by occurrence, context, index and
         * contiguity alone (literal_chunk); fragments of two suppliers that could merge now
         * might not have before. */
        const litryn_typography_fragment *e = i ? &fs[i - 1] : NULL;
        if (e && c->fragments[i - 1].supplier != x->supplier &&
            e->owner.occurrence == f->owner.occurrence && e->context == f->context &&
            e->fragment_index == f->fragment_index &&
            e->authored.origin.start + e->authored.origin.length == f->authored.origin.start)
        {
            return LITRYN_OK;
        }
    }
    /* Every supplier named, and named apart: as building would have found them. */
    for (size_t j = 0; j < c->supplier_count; ++j)
    {
        const litryn_text_supplier t = made[j];
        size_t found = SIZE_MAX;
        if (t.context != SIZE_MAX)
        {
            TRY(supplier_of(r, t.owner, t.text, t.context, t.origin_base, false, &found));
        }
        if (found != j)
        {
            return LITRYN_OK;
        }
    }
    const litryn_text_chunk_charges *q = &c->charges;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, q->visits));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, q->bytes));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, q->records));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_LOGICAL, q->logical));
    b->report.work.fragments += q->fragments;
    b->report.work.source_spans += q->source_spans;
    b->report.work.source_bytes += q->source_bytes;
    if (r->open.record)
    {
        r->open.logical_length = c->byte_count;
        r->open.item_count = c->item_count;
        r->open.mapping_count = c->mapping_count;
        place_parts(r, c->bytes, c->byte_count);
    }
    TRY(chunk_add(r, c));
    ++b->report.work.kept_chunks;
    *kept = true;
    return LITRYN_OK;
}

static litryn_result refuse(builder *b, litryn_text_itemize_outcome outcome)
{
    b->report.outcome = outcome;
    return LITRYN_OK;
}

/* Bytes of a Text in [from, to) that are not set as the characters they are. */
typedef struct apart_run
{
    size_t from, to;
    bool line_end; /* A character that ends the line; otherwise a run that is no text. */
} apart_run;

/* The first bytes in [from, past) of `own`'s that are not set as the characters they are: a
 * character that ends the line (litryn_utf8_line_end_at), or the maximal run that is no text
 * (litryn_utf8_no_text_at). Both ends are `past` when there is none. Each byte is read once up to
 * its end and the scalar after it. */
static litryn_result apart_next(const litryn_source *own, size_t from, size_t past, apart_run *out)
{
    *out = (apart_run){.from = past, .to = past};
    if (from >= past)
    {
        return LITRYN_OK;
    }
    litryn_source_cursor cursor;
    const litryn_result sought = litryn_source_cursor_seek(own, from, &cursor);
    if (sought != LITRYN_OK)
    {
        return sought;
    }
    litryn_utf8_decoder decoder = {.valid = true};
    size_t at = from;
    size_t sequence = from;
    while (at < past)
    {
        const unsigned char *bytes;
        size_t count;
        if (!litryn_source_cursor_span(&cursor, &bytes, &count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        count = count > past - at ? past - at : count;
        for (size_t i = 0; i < count;)
        {
            const bool fresh = decoder.have == 0;
            if (fresh && out->from == past)
            {
                i += litryn_utf8_set_length(bytes + i, count - i);
                if (i == count)
                {
                    break;
                }
            }
            sequence = fresh ? at + i : sequence;
            const bool scalar = litryn_utf8_decode_byte(&decoder, bytes[i]);
            /* A byte that cannot continue the sequence begins none of it: the sequence ends
             * before it, and the byte is read again as a sequence's first. */
            const bool taken = decoder.valid || fresh || (bytes[i] & 0xc0u) == 0x80u;
            const bool text = scalar && litryn_utf8_text_at(decoder.bytes, sizeof(decoder.bytes));
            if (text && out->from != past)
            {
                return LITRYN_OK;
            }
            i += taken;
            if (text && litryn_utf8_line_end_at(decoder.bytes, sizeof(decoder.bytes)))
            {
                *out = (apart_run){.from = sequence, .to = at + i, .line_end = true};
                return LITRYN_OK;
            }
            if (!decoder.valid || (scalar && !text))
            {
                out->from = out->from == past ? sequence : out->from;
                out->to = at + i;
                decoder = (litryn_utf8_decoder){.valid = true};
            }
        }
        litryn_source_cursor_advance(&cursor, count);
        at += count;
    }
    if (decoder.have != 0)
    {
        /* A sequence cut short by the text's end. */
        out->from = out->from == past ? sequence : out->from;
        out->to = past;
    }
    return LITRYN_OK;
}

/* True paragraph and hard-break edges suppress ordinary whitespace across
 * presentation wrappers. No wrapper text is copied. */
static litryn_result flush(builder *b, litryn_text_suppression edge)
{
    litryn_text_itemization *r = b->result;
    litryn_text_item *items = r->items.data;
    litryn_text_mapping *maps = r->mappings.data;
    litryn_text_suppression reason = edge;
    if (b->leading)
    {
        reason = b->after_break   ? LITRYN_TEXT_SUPPRESSION_HARD_BREAK
                 : b->after_tab   ? LITRYN_TEXT_SUPPRESSION_TAB
                 : b->after_fixed ? LITRYN_TEXT_SUPPRESSION_FIXED_SPACE
                                  : LITRYN_TEXT_SUPPRESSION_PARAGRAPH_START;
    }
    for (size_t i = b->pending; i < r->items.length; ++i)
    {
        litryn_text_item *item = &items[i];
        item->logical_start = litryn_text_itemization_length(r);
        item->suppression = reason;
        item->kind = reason == LITRYN_TEXT_SUPPRESSION_NONE ? LITRYN_TEXT_ITEM_ORDINARY_SPACE
                                                            : LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY;
        item->logical_length = reason == LITRYN_TEXT_SUPPRESSION_NONE ? 1 : 0;
        if (item->logical_length != 0)
        {
            const unsigned char space = ' ';
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_LOGICAL, 1));
            TRY(litryn_vector_append(&r->bytes, &space, 1));
        }
        for (size_t j = item->first_mapping - r->mapping_count;
             j < item->first_mapping - r->mapping_count + item->mapping_count; ++j)
        {
            maps[j].logical_start = item->logical_start;
            maps[j].logical_length = item->logical_length;
            maps[j].role = item->kind;
        }
    }
    b->pending = r->items.length;
    b->group = SIZE_MAX;
    return LITRYN_OK;
}

static litryn_result contribution(builder *b, const litryn_typography_fragment *fragment,
                                  litryn_authored_origin origin, litryn_text_item_kind kind,
                                  const unsigned char *bytes, size_t length)
{
    litryn_text_itemization *r = b->result;
    const bool ordinary = kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE;
    /* Ordinary spaces on either side of a tab merge into it (LANGUAGE §4), as at a break, and
     * likewise beside a fixed-width `\\space(kind)` (§8); the explicit `\\space` is one of them. */
    const bool tab = kind == LITRYN_TEXT_ITEM_TEXT && length == 1 && bytes[0] == '\t';
    const bool fixed = kind == LITRYN_TEXT_ITEM_TEXT && b->fixed_space;
    b->fixed_space = false;
    if (!ordinary)
    {
        TRY(flush(b, kind == LITRYN_TEXT_ITEM_HARD_BREAK ? LITRYN_TEXT_SUPPRESSION_HARD_BREAK
                     : tab                               ? LITRYN_TEXT_SUPPRESSION_TAB
                     : fixed                             ? LITRYN_TEXT_SUPPRESSION_FIXED_SPACE
                                                         : LITRYN_TEXT_SUPPRESSION_NONE));
    }
    size_t index = b->group;
    if (!ordinary || index == SIZE_MAX)
    {
        const litryn_text_item item = {.kind = kind,
                                       .logical_start = litryn_text_itemization_length(r),
                                       .logical_length = ordinary ? 0 : length,
                                       .context = fragment->context,
                                       .first_mapping = r->mapping_count + r->mappings.length};
        index = r->items.length;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
        TRY(litryn_vector_append(&r->items, &item, 1));
        if (ordinary)
        {
            b->group = index;
        }
    }
    litryn_text_item *item = &((litryn_text_item *)r->items.data)[index];
    const litryn_text_mapping map = {
        .owner = fragment->owner,
        .generated_start = fragment->owner.domain == LITRYN_FLOW_GENERATED ? origin.start : 0,
        .generated_length = fragment->owner.domain == LITRYN_FLOW_GENERATED ? origin.length : 0,
        .text = fragment->text,
        .fragment_index = fragment->fragment_index,
        .origin =
            fragment->owner.domain == LITRYN_FLOW_GENERATED ? (litryn_authored_origin){0} : origin,
        .context = fragment->context,
        .logical_start = item->logical_start,
        .logical_length = item->logical_length,
        .role = kind};
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&r->mappings, &map, 1));
    ++item->mapping_count;
    if (!ordinary)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_LOGICAL, length));
        TRY(litryn_vector_append(&r->bytes, bytes, length));
        b->after_break = kind == LITRYN_TEXT_ITEM_HARD_BREAK;
        b->after_tab = tab;
        b->after_fixed = fixed;
        b->leading = b->after_break || tab || fixed;
        b->pending = r->items.length;
    }
    return LITRYN_OK;
}

/* Merge only contiguous portions of the very same literal fragment, a word and the space before it
 * too (literal). Source piece boundaries are storage artifacts, not item or mapping boundaries. */
static litryn_result literal_chunk(builder *b, const litryn_typography_fragment *fragment,
                                   litryn_authored_origin origin, bool ordinary,
                                   const unsigned char *bytes)
{
    litryn_text_itemization *r = b->result;
    if (!ordinary && r->items.length != 0 && b->pending == r->items.length)
    {
        litryn_text_item *item = &((litryn_text_item *)r->items.data)[r->items.length - 1];
        litryn_text_mapping *map =
            &((litryn_text_mapping *)r->mappings.data)[r->mappings.length - 1];
        if (fragment->owner.domain == LITRYN_FLOW_AUTHORED &&
            map->owner.domain == LITRYN_FLOW_AUTHORED &&
            map->owner.occurrence == fragment->owner.occurrence &&
            item->kind == LITRYN_TEXT_ITEM_TEXT && item->mapping_count == 1 &&
            map->role == LITRYN_TEXT_ITEM_TEXT && map->context == fragment->context &&
            map->fragment_index == fragment->fragment_index &&
            map->origin.start + map->origin.length == origin.start)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_LOGICAL, origin.length));
            TRY(litryn_vector_append(&r->bytes, bytes, origin.length));
            item->logical_length += origin.length;
            map->logical_length += origin.length;
            map->origin.length += origin.length;
            return LITRYN_OK;
        }
    }
    if (ordinary && b->group != SIZE_MAX)
    {
        litryn_text_mapping *map =
            &((litryn_text_mapping *)r->mappings.data)[r->mappings.length - 1];
        if (fragment->owner.domain == LITRYN_FLOW_AUTHORED &&
            map->owner.domain == LITRYN_FLOW_AUTHORED &&
            map->owner.occurrence == fragment->owner.occurrence &&
            map->context == fragment->context && map->fragment_index == fragment->fragment_index &&
            map->origin.start + map->origin.length == origin.start)
        {
            map->origin.length += origin.length;
            return LITRYN_OK;
        }
    }
    return contribution(b, fragment, origin,
                        ordinary ? LITRYN_TEXT_ITEM_ORDINARY_SPACE : LITRYN_TEXT_ITEM_TEXT, bytes,
                        ordinary ? 0 : origin.length);
}

/* Byte classes of literal text. Ordinary display joins spaces and tabs into
 * collapsible separators; a literal group's payload also carries its line
 * endings as data, which ordinary display joins too, so it never splits a
 * paragraph. Inside \verb each space/tab is one exact space; inside \verbatim
 * each line ending is also one forced break. */
typedef enum literal_class
{
    LITERAL_TEXT = 0,
    LITERAL_ORDINARY,
    LITERAL_SPACE,
    LITERAL_BREAK,
    LITERAL_TAB /* Inside \\verbatim a tab is a tab, aligned by its paragraph's stops. */
} literal_class;

static literal_class classify(unsigned char byte, bool verbatim, litryn_typography_literal mode)
{
    if (byte == '\t' && verbatim && mode == LITRYN_TYPOGRAPHY_LITERAL_LISTING)
    {
        return LITERAL_TAB;
    }
    if (byte == ' ' || byte == '\t')
    {
        return verbatim && mode != LITRYN_TYPOGRAPHY_LITERAL_NONE ? LITERAL_SPACE
                                                                  : LITERAL_ORDINARY;
    }
    if (verbatim && (byte == '\n' || byte == '\r'))
    {
        return mode == LITRYN_TYPOGRAPHY_LITERAL_LISTING ? LITERAL_BREAK : LITERAL_ORDINARY;
    }
    return LITERAL_TEXT;
}

/* Whether a space of ordinary text stands between two words of it, at bytes[at], where one ended:
 * the byte after it is a word's. `count` bytes are in the piece of the source that `cursor` stands
 * at, and `more` of the text follow them. */
static bool between_words(const litryn_source_cursor *cursor, const unsigned char *bytes, size_t at,
                          size_t count, size_t more, bool verbatim)
{
    const unsigned char *next = bytes + at + 1;
    size_t length = count - at - 1;
    if (!length && more)
    {
        litryn_source_cursor beyond = *cursor;
        litryn_source_cursor_advance(&beyond, count);
        length = litryn_source_cursor_span(&beyond, &next, &length) ? length : 0;
    }
    return length && classify(*next, verbatim, LITRYN_TYPOGRAPHY_LITERAL_NONE) == LITERAL_TEXT;
}

static bool indent_byte(unsigned char byte)
{
    return byte == ' ' || byte == '\t';
}

/* One U+FFFD mapped to all of `run`, a mapping of its own that no text joins: a run that is no text
 * (LANGUAGE "Problems and their stand-ins", 3380), or what layout failed at (`role`). */
static litryn_result replacement(builder *b, const litryn_typography_fragment *fragment,
                                 litryn_authored_origin run, litryn_text_item_kind role)
{
    static const unsigned char character[3] = {0xefu, 0xbfu, 0xbdu};
    TRY(contribution(b, fragment, run, LITRYN_TEXT_ITEM_TEXT, character, sizeof(character)));
    litryn_text_itemization *r = b->result;
    ((litryn_text_mapping *)r->mappings.data)[r->mappings.length - 1].role = role;
    return LITRYN_OK;
}

/* A forced line end (`\\newline`) that `part` of the fragment's text stands for. */
static litryn_result line_end(builder *b, const litryn_typography_fragment *fragment,
                              litryn_authored_origin part)
{
    static const unsigned char newline = '\n';
    return contribution(b, fragment, part, LITRYN_TEXT_ITEM_HARD_BREAK, &newline, 1);
}

const litryn_text_blank *litryn_text_blank_at(const litryn_text_blank *all, size_t count,
                                              const litryn_authored_origin *at)
{
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_authored_origin *is = &all[middle].at;
        const bool before = is->source_entry != at->source_entry
                                ? is->source_entry < at->source_entry
                                : is->start <= at->start;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    return low && litryn_authored_origin_holds(all[low - 1].at, *at) ? &all[low - 1] : NULL;
}

/* Whether what `fragment` sets, written at `o`, stands as U+FFFD (litryn_text_flow_builder.blank).
 */
static bool blank_at(const builder *b, const litryn_typography_fragment *fragment,
                     const litryn_authored_origin *o)
{
    return b->blank_count && fragment->owner.domain == LITRYN_FLOW_AUTHORED && o->length &&
           litryn_text_blank_at(b->blank, b->blank_count, o);
}

static litryn_result literal(builder *b, const litryn_typography_fragment *fragment)
{
    if (blank_at(b, fragment, &fragment->authored.origin))
    {
        return replacement(b, fragment, fragment->authored.origin, LITRYN_TEXT_ITEM_UNSET);
    }
    const bool verbatim = fragment->authored.kind == LITRYN_AUTHORED_TEXT_VERBATIM;
    litryn_typography_literal mode = LITRYN_TYPOGRAPHY_LITERAL_NONE;
    size_t skip = 0; /* Indentation still to leave unshown on this line. */
    if (verbatim)
    {
        const litryn_typography_context *context =
            litryn_typography_context_at(b->result->typography, fragment->context);
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        mode = context->literal;
        skip = context->listing_indent;
    }
    const size_t shared = skip;
    litryn_authored_origin origin = fragment->authored.origin;
    /* Its own file's bytes: an included file's text is never read at the main file's offsets. */
    const litryn_source *own =
        litryn_authored_result_origin_source(litryn_typography_authored(b->result->typography),
                                             &origin, b->result->source.id, b->source);
    if (!own)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    litryn_source_cursor cursor;
    TRY(litryn_source_cursor_seek(own, origin.start, &cursor));
    size_t remaining = origin.length;
    const size_t past = origin.start + origin.length;
    apart_run apart;
    size_t apart_left = 0; /* Of the last such bytes, those the cursor has still to pass. */
    TRY(apart_next(own, origin.start, past, &apart));
    bool carriage_return = false; /* A CRLF pair may straddle storage pieces, */
    bool word = false;            /* and the words of a text, one of which ended last. */
    while (remaining != 0)
    {
        const unsigned char *bytes;
        size_t count;
        if (!litryn_source_cursor_span(&cursor, &bytes, &count))
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
        }
        if (count > remaining)
        {
            count = remaining;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, count));
        ++b->report.work.source_spans;
        b->report.work.source_bytes += count;
        size_t start = 0;
        while (start < count)
        {
            if (apart_left == 0 && origin.start == apart.from)
            {
                litryn_authored_origin run = origin;
                run.length = apart.to - apart.from;
                TRY(apart.line_end ? line_end(b, fragment, run)
                                   : replacement(b, fragment, run, LITRYN_TEXT_ITEM_MALFORMED));
                carriage_return = word = false;
                skip = 0;
                apart_left = run.length;
                TRY(apart_next(own, apart.to, past, &apart));
            }
            if (apart_left != 0)
            {
                const size_t taken = count - start < apart_left ? count - start : apart_left;
                start += taken;
                origin.start += taken;
                apart_left -= taken;
                continue;
            }
            if (skip != 0 && indent_byte(bytes[start]))
            {
                /* Unshown: suppressed ordinary space, so its bytes stay mapped. */
                size_t end = start;
                do
                {
                    --skip;
                    ++end;
                } while (end < count && origin.start + (end - start) < apart.from && skip != 0 &&
                         indent_byte(bytes[end]));
                litryn_authored_origin part = origin;
                part.length = end - start;
                TRY(literal_chunk(b, fragment, part, true, bytes + start));
                carriage_return = word = false;
                origin.start += part.length;
                start = end;
                continue;
            }
            /* The text up to the next bytes set apart, in this piece and past it. */
            const size_t whole = apart.from - origin.start;
            const size_t most = whole < count - start ? start + whole : count;
            const size_t more = whole - (most - start);
            literal_class kind = classify(bytes[start], verbatim, mode);
            size_t end = start;
            /* A single space between two words is theirs, wherever pieces of the source meet. */
            if (kind == LITERAL_ORDINARY && word && bytes[start] == ' ' &&
                between_words(&cursor, bytes, start, most, more, verbatim))
            {
                kind = LITERAL_TEXT;
            }
            skip = kind == LITERAL_BREAK ? shared : 0;
            do
            {
                ++end;
                end += kind == LITERAL_TEXT && mode == LITRYN_TYPOGRAPHY_LITERAL_NONE
                           ? litryn_eight_words(bytes + end, most - end)
                           : 0;
            } while ((kind == LITERAL_TEXT || kind == LITERAL_ORDINARY) && end < most &&
                     (classify(bytes[end], verbatim, mode) == kind ||
                      (kind == LITERAL_TEXT && bytes[end] == ' ' &&
                       mode == LITRYN_TYPOGRAPHY_LITERAL_NONE &&
                       between_words(&cursor, bytes, end, most, more, verbatim))));
            litryn_authored_origin part = origin;
            part.length = end - start;
            if (kind == LITERAL_SPACE)
            {
                static const unsigned char space = ' ';
                TRY(contribution(b, fragment, part, LITRYN_TEXT_ITEM_EXPLICIT_SPACE, &space, 1));
            }
            else if (kind == LITERAL_TAB)
            {
                static const unsigned char tab = '\t';
                TRY(contribution(b, fragment, part, LITRYN_TEXT_ITEM_TEXT, &tab, 1));
            }
            else if (kind == LITERAL_BREAK && carriage_return && bytes[start] == '\n')
            {
                /* The LF of CRLF belongs to the break its CR started. */
                litryn_text_mapping *map =
                    &((litryn_text_mapping *)
                          b->result->mappings.data)[b->result->mappings.length - 1];
                map->origin.length += 1;
            }
            else if (kind == LITERAL_BREAK)
            {
                TRY(line_end(b, fragment, part));
            }
            else
            {
                TRY(literal_chunk(b, fragment, part, kind == LITERAL_ORDINARY, bytes + start));
            }
            carriage_return = kind == LITERAL_BREAK && bytes[start] == '\r';
            word = kind == LITERAL_TEXT;
            origin.start += part.length;
            start = end;
        }
        litryn_source_cursor_advance(&cursor, count);
        remaining -= count;
    }
    return LITRYN_OK;
}

static size_t scalar_bytes(litryn_u32 scalar, unsigned char bytes[4])
{
    if (scalar > 0x10ffffu || (scalar >= 0xd800u && scalar <= 0xdfffu))
    {
        return 0;
    }
    size_t count = scalar < 0x80u ? 1 : scalar < 0x800u ? 2 : scalar < 0x10000u ? 3 : 4;
    if (count == 1)
    {
        bytes[0] = (unsigned char)scalar;
    }
    else
    {
        for (size_t i = count - 1; i != 0; --i)
        {
            bytes[i] = (unsigned char)(0x80u | (scalar & 0x3fu));
            scalar >>= 6;
        }
        bytes[0] = (unsigned char)((count == 2 ? 0xc0u : count == 3 ? 0xe0u : 0xf0u) | scalar);
    }
    return count;
}

static litryn_result fragment_materialize(builder *b, const litryn_typography_fragment *fragment)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->report.work.fragments;
    const litryn_authored_text_fragment atom = fragment->authored;
    if (!litryn_authored_result_origin_fits(litryn_typography_authored(b->result->typography),
                                            &atom.origin))
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    if (atom.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
        atom.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
    {
        return literal(b, fragment);
    }
    unsigned char bytes[4];
    size_t count = scalar_bytes(atom.value, bytes);
    if (count == 0)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_UTF8);
    }
    if (atom.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION &&
        blank_at(b, fragment, &atom.origin))
    {
        return replacement(b, fragment, atom.origin, LITRYN_TEXT_ITEM_UNSET);
    }
    litryn_text_item_kind kind;
    switch (atom.kind)
    {
        case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
            kind = LITRYN_TEXT_ITEM_TEXT;
            break;
        case LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE:
            /* `\\space(kind)` is a fixed-width space: text that never stretches. `\\tab` is text
             * too, a U+0009 whose advance its line's stops decide. */
            kind = atom.value == ' ' ? LITRYN_TEXT_ITEM_EXPLICIT_SPACE : LITRYN_TEXT_ITEM_TEXT;
            b->fixed_space = atom.value != ' ' && atom.value != '\t';
            break;
        case LITRYN_AUTHORED_TEXT_HARD_BREAK:
            kind = LITRYN_TEXT_ITEM_HARD_BREAK;
            break;
        case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
        case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
            kind = LITRYN_TEXT_ITEM_ORDINARY_SPACE;
            break;
        default:
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    if ((kind == LITRYN_TEXT_ITEM_HARD_BREAK && atom.value != '\n') ||
        ((kind == LITRYN_TEXT_ITEM_EXPLICIT_SPACE || kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE) &&
         atom.value != ' '))
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    return contribution(b, fragment, atom.origin, kind, bytes, count);
}

/* The digits of the labels in the open chunk, whose paragraph ends with it unless it is `parted`:
 * each its text need not hold itself is a 0 in it, read where it is shown (litryn_text_digits). */
static litryn_result settle_digits(builder *b, bool parted)
{
    litryn_text_itemization *r = b->result;
    if (!b->labels.length)
    {
        return LITRYN_OK;
    }
    const bool goes_on = !r->open.record;
    const size_t start = goes_on ? r->chunk_logical : r->open.logical_start;
    const size_t first = goes_on ? 0 : r->open.first_item - r->item_count;
    unsigned char *bytes = (unsigned char *)r->bytes.data + (start - r->chunk_logical);
    const litryn_composition_spec *own = &b->paragraph_composition;
    litryn_label_run *runs = b->labels.data;
    const litryn_label_question question = {.typography = r->typography,
                                            .bytes = bytes,
                                            .start = start,
                                            .length = litryn_text_itemization_length(r) - start,
                                            .before = goes_on,
                                            .after = parted,
                                            .marker = b->list_marker && !goes_on && !parted,
                                            .items =
                                                (const litryn_text_item *)r->items.data + first,
                                            .item_count = r->items.length - first,
                                            .composition = own->present ? own : NULL,
                                            .runs = runs,
                                            .run_count = b->labels.length};
    TRY(b->digits(b->digits_user, &question));
    for (size_t i = 0; i < b->labels.length; ++i)
    {
        const litryn_text_digits *at = &runs[i].at;
        unsigned char *shown = bytes + (at->start - start);
        litryn_label_digits_mark(&runs[i].own, shown, at->length);
        for (size_t k = 0; k < at->length;)
        {
            size_t to = k;
            while (to < at->length && shown[to] == '0')
            {
                ++to;
            }
            if (to > k)
            {
                const litryn_text_digits late = {.element = at->element,
                                                 .start = at->start + k,
                                                 .length = to - k,
                                                 .from = at->from + k};
                TRY(litryn_vector_append(&r->digits, &late, 1));
            }
            if (to < at->length)
            {
                shown[to] &= 0x7fu;
            }
            k = to + 1;
        }
    }
    litryn_vector_clear(&b->labels);
    return LITRYN_OK;
}

static litryn_result end_paragraph(builder *b)
{
    if (b->paragraph == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    if (b->deferring)
    {
        bool kept = false;
        TRY(keep(b, LITRYN_TEXT_FLOW_OTHER, &kept));
        if (kept)
        {
            b->deferring = b->keepable = false;
            b->paragraph = SIZE_MAX;
            litryn_vector_clear(&b->log);
            return LITRYN_OK;
        }
        TRY(replay(b));
    }
    TRY(flush(b, LITRYN_TEXT_SUPPRESSION_PARAGRAPH_END));
    litryn_text_itemization *r = b->result;
    litryn_text_paragraph *p = &r->open;
    b->paragraph = SIZE_MAX;
    if (!p->record) /* In the chunk it began in, and it has text. */
    {
        TRY(settle_digits(b, false));
        return chunk_close(b, false);
    }
    p->logical_length = litryn_text_itemization_length(r) - p->logical_start;
    p->item_count = r->item_count + r->items.length - p->first_item;
    p->mapping_count = r->mapping_count + r->mappings.length - p->first_mapping;
    if (p->logical_length == 0)
    {
        litryn_typography_paragraph_release(r->typography, p->record->paragraph_defaults);
        /* The separator and the break it took go to the paragraph that is next after all: the
         * indentation before a list opens such a one. */
        b->separated |= p->record->separated_before;
        b->pending_break = p->record->written_break ? p->record->written_break : b->pending_break;
        p->record = NULL; /* Its records go with the next paragraph's chunk. */
        b->keepable = false;
        return LITRYN_OK;
    }
    TRY(settle_digits(b, false));
    place_parts(r, (const unsigned char *)r->bytes.data + (p->logical_start - r->chunk_logical),
                p->logical_length);
    return chunk_close(b, false);
}

/* The block that ended between a paragraph in context `before` and one beginning in `here`, a part
 * of `scope`, which goes on from it (LANGUAGE §12): of those that may stand inside a paragraph the
 * outermost round the first and not round the second, SIZE_MAX for none. */
static size_t block_ended(const litryn_typography_store *store, size_t before, size_t here,
                          size_t scope)
{
    litryn_typography_cursor read = {0};
    size_t block = SIZE_MAX;
    bool inner = false;
    /* What is round the paragraph before and not round the one beginning has ended between them,
     * and nothing else has: an item's text goes on from a list in it, never from its own list.
     * Each context's parent comes before it, so the walk ends where the two meet. */
    while (before != here)
    {
        const bool ended = before > here;
        size_t *const at = ended ? &before : &here;
        const litryn_typography_context *c = litryn_typography_context_in(store, &read, *at);
        const size_t parent = c && *at ? litryn_typography_parent(store, c, *at) : *at;
        if (parent >= *at || *at == scope)
        {
            return SIZE_MAX;
        }
        if (ended && (c->inner_block || litryn_typography_scope(store, c, *at) == *at))
        {
            block = *at;
            inner = c->inner_block;
        }
        *at = parent;
    }
    return inner ? block : SIZE_MAX;
}

bool litryn_text_flow_continues(const builder *b, size_t scope)
{
    const litryn_text_itemization *r = b->result;
    litryn_text_flow_back back = {0};
    return !b->separated && !b->heading_level && !b->list_marker &&
           litryn_text_flow_step_back(r, &back) &&
           block_ended(litryn_typography_store_of(r->typography), back.at.context, b->flow_context,
                       scope) != SIZE_MAX;
}

/* Whether the paragraph beginning in `context` takes no first indent its scope inherits
 * (litryn_text_paragraph.unindented): walking back over the paragraphs before it, the contexts
 * each leaves before this one's are the elements that end between them. One whose `indent-next`
 * is false unindents it; one that is a figure or a footnote, a list's or note's marker, or an
 * anchored object's paragraph, is passed over; else the nearest paragraph is ordinary text before
 * it. None before it, or a note this one opens, makes it the first of its text. */
static bool unindented(const builder *b, size_t context)
{
    const litryn_typography_result *t = b->result->typography;
    const litryn_typography_context *own = litryn_typography_context_at(t, context);
    const size_t scope_at =
        own ? litryn_typography_scope(litryn_typography_store_of(t), own, context) : 0;
    const litryn_typography_context *scope =
        scope_at ? litryn_typography_context_at(t, scope_at) : NULL;
    if (!own || (scope && scope->first_indent_own))
    {
        return false; /* Its own first indent stands. */
    }
    return litryn_text_flow_unindents(b, context);
}

bool litryn_text_flow_unindents(const builder *b, size_t context)
{
    const litryn_text_itemization *r = b->result;
    const litryn_typography_result *t = r->typography;
    const litryn_typography_store *store = litryn_typography_store_of(t);
    litryn_text_flow_back back = {0};
    while (litryn_text_flow_step_back(r, &back))
    {
        const litryn_text_paragraph_record *p = back.at.record;
        /* A marker belongs to the paragraph after it; an anchored object stands aside. */
        bool passed =
            p->list_marker || (p->object && (p->object_place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED));
        /* Each context's parent comes before it: the walk meets at their nearest common one. */
        size_t before = back.at.context;
        size_t at = context;
        while (before != at)
        {
            const bool left = before > at;
            const litryn_typography_context *c =
                litryn_typography_context_at(t, left ? before : at);
            const size_t parent =
                c ? litryn_typography_parent(store, c, left ? before : at) : SIZE_MAX;
            if (parent >= (left ? before : at))
            {
                return false;
            }
            if (!left && c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
            {
                return true; /* The first paragraph of a footnote. */
            }
            if (left && c->unindent_next)
            {
                return true;
            }
            passed |= left && c->passed_over;
            if (left)
            {
                before = parent;
            }
            else
            {
                at = parent;
            }
        }
        if (!passed)
        {
            return false;
        }
    }
    return true;
}

/* The scope's paragraph block becomes `block`, held in place of the one it had. */
static void hold_scope(builder *b, const litryn_publishing_paragraph *block)
{
    litryn_typography_paragraph_hold(block);
    if (b->paragraph_defaults)
    {
        litryn_typography_paragraph_release(b->result->typography, b->paragraph_defaults);
    }
    b->paragraph_defaults = block;
}

/* The `\\break` before the paragraph being begun (litryn_text_flow_break). */
static unsigned char take_break(builder *b)
{
    const unsigned char taken = b->pending_break;
    b->pending_break = 0;
    return taken;
}

litryn_result litryn_text_flow_break(builder *b, unsigned char transition)
{
    if (!transition || transition > 5)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(end_paragraph(b));
    b->separated = true;
    b->pending_break = transition;
    return LITRYN_OK;
}

/* A chunk of the open paragraph begins, which can be kept where nothing stands before that. */
static void begin_chunk(builder *b)
{
    const litryn_text_itemization *r = b->result;
    litryn_vector_clear(&b->log);
    b->keepable = b->locate && !r->items.length && !r->mappings.length && !r->bytes.length;
    b->charged = b->budget ? *b->budget : (litryn_flow_budget){0};
    b->worked = b->report.work;
    b->deferring = b->keepable && b->offered_count;
}

static litryn_result begin_paragraph(builder *b)
{
    litryn_text_itemization *r = b->result;
    const bool continues = litryn_text_flow_continues(b, b->paragraph_scope);
    const bool separated = b->separated;
    b->separated = false;
    /* A continuation is no paragraph's start (LANGUAGE §12, "Paragraphs"): it takes neither its
     * style's drop cap nor its first-line style. */
    const litryn_publishing_paragraph *defaults =
        b->paragraph_defaults ? b->paragraph_defaults : &litryn_typography_no_paragraph;
    if (continues &&
        ((defaults->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) || defaults->drop_cap ||
         defaults->cap_from_scope || defaults->first_line_from_scope))
    {
        litryn_publishing_paragraph continued = *defaults;
        continued.specified &= ~(1u << LITRYN_PUBLISHING_DROP_CAP);
        continued.drop_cap = 0;
        continued.cap_from_scope = 0;
        continued.first_line_from_scope = 0;
        TRY(litryn_typography_paragraph_intern(r->typography, &continued, &defaults));
    }
    else
    {
        litryn_typography_paragraph_hold(defaults);
    }
    r->open_record = (litryn_text_paragraph_record){
        .paragraph_defaults = defaults,
        .written_break = take_break(b),
        .continues = continues,
        .unindented = !continues && !b->list_marker && unindented(b, b->flow_context),
        .separated_before = separated,
        .paragraph_composition = b->paragraph_composition,
        .lone_placement = b->lone_placement,
        .heading_level = b->heading_level,
        .list_marker = b->list_marker};
    const litryn_text_paragraph paragraph = {.record = &r->open_record,
                                             .identity = b->identity,
                                             .owner = b->flow_owner,
                                             .context = b->flow_context,
                                             .logical_start = litryn_text_itemization_length(r),
                                             .first_item = r->item_count + r->items.length,
                                             .first_mapping =
                                                 r->mapping_count + r->mappings.length};
    b->paragraph = litryn_text_itemization_paragraphs(r);
    const litryn_result status = litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1);
    if (status != LITRYN_OK)
    {
        litryn_typography_paragraph_release(r->typography, defaults);
        return status;
    }
    r->open = paragraph;
    b->leading = true;
    b->after_break = b->after_tab = b->after_fixed = b->fixed_space = false;
    begin_chunk(b);
    return LITRYN_OK;
}

static litryn_result leave(builder *b, frame current)
{
    if (b->flow_context != 0 && current.children != current.expected_children)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH);
    }
    if (current.paragraph)
    {
        TRY(end_paragraph(b));
        b->flow_context = 0;
    }
    return LITRYN_OK;
}

static litryn_result build(builder *b, litryn_vector *stack)
{
    litryn_text_itemization *r = b->result;
    const litryn_authored_result *authored = litryn_typography_authored(r->typography);
    size_t fragment_index = 0;
    const size_t fragment_count = litryn_typography_fragment_count(r->typography);
    const litryn_typography_store *store = litryn_typography_store_of(r->typography);
    litryn_typography_cursor at = {0};
    for (size_t i = 1; i < litryn_typography_context_count(r->typography); ++i)
    {
        /* Read in place: a context is about 1.7 KB, and every edit itemizes every one. */
        const litryn_typography_context *context = litryn_typography_context_in(store, &at, i);
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t parent = litryn_typography_parent(store, context, i);
        ++b->report.work.contexts;
        while (stack->length != 0)
        {
            frame *top = &((frame *)stack->data)[stack->length - 1];
            if (top->context == parent)
            {
                ++top->children;
                break;
            }
            TRY(leave(b, *top));
            --stack->length;
        }
        if (parent >= i || (stack->length == 0 && parent != 0))
        {
            return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
        }
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(authored, context->owner, &info));
        frame current = {.context = i, .expected_children = info.child_count};
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            current.expected_children = 1; /* Typography proves the sole Style Content argument. */
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH && b->flow_context == 0)
        {
            b->identity = litryn_typography_owner_of(store, &at, i);
            b->flow_owner = context->owner;
            b->flow_context = i;
            current.paragraph = true;
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            TRY(end_paragraph(b));
        }
        TRY(litryn_text_flow_context(b, i));
        TRY(litryn_vector_append(stack, &current, 1));
        if (stack->length > b->report.work.stack_peak)
        {
            b->report.work.stack_peak = stack->length;
        }
        if (info.kind == LITRYN_AUTHORED_TEXT)
        {
            if (b->flow_context == 0)
            {
                return refuse(b, LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH);
            }
            if (b->paragraph == SIZE_MAX)
            {
                TRY(begin_paragraph(b));
            }
            size_t count;
            TRY(litryn_authored_result_text_fragment_count(authored, context->owner, &count));
            for (size_t j = 0; j < count; ++j)
            {
                litryn_typography_fragment fragment;
                if (fragment_index == fragment_count)
                {
                    return refuse(b, LITRYN_TEXT_ITEMIZE_INCOMPLETE_PARAGRAPH);
                }
                TRY(litryn_typography_get_fragment(r->typography, fragment_index++, &fragment));
                if (fragment.context != i || fragment.fragment_index != j)
                {
                    return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
                }
                TRY(fragment_materialize(b, &fragment));
            }
        }
    }
    while (stack->length != 0)
    {
        TRY(leave(b, ((frame *)stack->data)[--stack->length]));
    }
    return fragment_index == fragment_count ? LITRYN_OK
                                            : refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
}

litryn_result litryn_text_itemize(litryn_allocator allocator, const litryn_source *source,
                                  litryn_source_id source_id,
                                  const litryn_typography_result *typography,
                                  litryn_text_itemize_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || source == NULL || typography == NULL ||
        out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_result *authored = litryn_typography_authored(typography);
    litryn_result status = litryn_authored_result_validate_source(authored, 0, source_id, source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_text_itemization *result = NULL;
    status = litryn_allocate(allocator, sizeof(*result), _Alignof(litryn_text_itemization),
                             (void **)&result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *result = (litryn_text_itemization){.allocator = allocator,
                                        .chunk_allocator = allocator,
                                        .typography = typography,
                                        .has_source = true};
    litryn_held_text_init(&result->names, allocator);
    builder b = {.source = source,
                 .result = result,
                 .paragraph = SIZE_MAX,
                 .group = SIZE_MAX,
                 .report = {.outcome = LITRYN_TEXT_ITEMIZED}};
    litryn_vector stack = {0};
    status = litryn_typography_source(typography, &result->source);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->bytes, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->items, allocator, sizeof(litryn_text_item),
                                    _Alignof(litryn_text_item));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->mappings, allocator, sizeof(litryn_text_mapping),
                                    _Alignof(litryn_text_mapping));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->digits, allocator, sizeof(litryn_text_digits),
                                    _Alignof(litryn_text_digits));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->suppliers, allocator, sizeof(litryn_text_supplier),
                                    _Alignof(litryn_text_supplier));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->supplier_places, allocator, sizeof(size_t),
                                    _Alignof(size_t));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->objects, allocator, sizeof(litryn_text_object),
                                    _Alignof(litryn_text_object));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&stack, allocator, sizeof(frame), _Alignof(frame));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b, &stack);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TEXT_ITEMIZED)
    {
        status = chunk_trailing(result);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TEXT_ITEMIZED)
    {
        status = litryn_text_itemization_seal(result);
    }
    hold_scope(&b, &litryn_typography_no_paragraph);
    litryn_vector_destroy(&stack);
    b.report.work.paragraphs = litryn_text_itemization_paragraphs(result);
    b.report.work.items = result->item_count + result->items.length;
    b.report.work.mapping_pieces = result->mapping_count + result->mappings.length;
    b.report.work.logical_bytes = litryn_text_itemization_length(result);
    b.report.work.suppliers_compared = result->suppliers_compared;
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TEXT_ITEMIZED)
    {
        b.report.result = result;
    }
    else
    {
        litryn_text_itemization_destroy(result);
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

void litryn_text_itemization_destroy(litryn_text_itemization *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_vector_destroy(&result->bytes);
    litryn_vector_destroy(&result->items);
    litryn_vector_destroy(&result->mappings);
    litryn_vector_destroy(&result->digits);
    litryn_text_build_destroy(&result->chunks);
    litryn_vector_destroy(&result->suppliers);
    litryn_vector_destroy(&result->supplier_places);
    litryn_vector_destroy(&result->objects);
    litryn_held_text_destroy(&result->names);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_text_itemization));
}

litryn_result litryn_text_flow_init(builder *b, litryn_allocator allocator,
                                    const litryn_typography_result *typography)
{
    litryn_text_itemization *r = NULL;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_text_itemization), (void **)&r));
    *r = (litryn_text_itemization){
        .allocator = allocator, .chunk_allocator = allocator, .typography = typography};
    litryn_held_text_init(&r->names, allocator);
    b->result = r;
    b->paragraph = b->group = SIZE_MAX;
    TRY(litryn_vector_init(&b->log, allocator, sizeof(litryn_typography_fragment),
                           _Alignof(litryn_typography_fragment)));
    TRY(litryn_vector_init(&b->offered, allocator, sizeof(offered_chunk), _Alignof(offered_chunk)));
    TRY(litryn_vector_init(&b->labels, allocator, sizeof(litryn_label_run),
                           _Alignof(litryn_label_run)));
    if (litryn_typography_authored(typography) != NULL)
    {
        TRY(litryn_typography_source(typography, &r->source));
        r->has_source = true;
    }
    TRY(litryn_vector_init(&r->bytes, allocator, 1, 1));
    TRY(litryn_vector_init(&r->items, allocator, sizeof(litryn_text_item),
                           _Alignof(litryn_text_item)));
    TRY(litryn_vector_init(&r->mappings, allocator, sizeof(litryn_text_mapping),
                           _Alignof(litryn_text_mapping)));
    TRY(litryn_vector_init(&r->digits, allocator, sizeof(litryn_text_digits),
                           _Alignof(litryn_text_digits)));
    TRY(litryn_vector_init(&r->suppliers, allocator, sizeof(litryn_text_supplier),
                           _Alignof(litryn_text_supplier)));
    TRY(litryn_vector_init(&r->supplier_places, allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&r->objects, allocator, sizeof(litryn_text_object),
                           _Alignof(litryn_text_object)));
    return LITRYN_OK;
}

litryn_result litryn_text_flow_fragment(builder *b, const litryn_typography_fragment *fragment)
{
    b->generated_lines = 0;
    b->generated_cr = false;
    if (b->paragraph == SIZE_MAX)
    {
        TRY(begin_paragraph(b));
    }
    const bool foreign = fragment->owner.domain != LITRYN_FLOW_AUTHORED &&
                         fragment->owner.domain != LITRYN_FLOW_SOURCE_TRIVIA;
    if (b->keepable && (fragment->authored.kind == LITRYN_AUTHORED_TEXT_VERBATIM || foreign))
    {
        b->keepable = false; /* Its records read the context's literal mode or a generator. */
        if (b->deferring)
        {
            TRY(replay(b));
        }
    }
    if (b->keepable)
    {
        TRY(litryn_vector_append(&b->log, fragment, 1));
    }
    return b->deferring ? LITRYN_OK : fragment_materialize(b, fragment);
}

static litryn_result scope_boundary(builder *b, bool separates)
{
    if (b->inline_only)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INLINE_ONLY);
    }
    TRY(end_paragraph(b));
    b->separated |= separates;
    b->generated_lines = 0;
    b->generated_cr = false;
    return LITRYN_OK;
}

litryn_result litryn_text_flow_boundary(builder *b)
{
    return scope_boundary(b, true);
}

/* The paragraph scope of context `at`, `context` it. */
static size_t scope_of(const builder *b, const litryn_typography_context *context, size_t at)
{
    return litryn_typography_scope(litryn_typography_store_of(b->result->typography), context, at);
}

/* The builder in `context`'s paragraph scope. */
static void in_scope(builder *b, const litryn_typography_context *context, size_t at)
{
    b->paragraph_scope = scope_of(b, context, at);
    hold_scope(b, context->paragraph_defaults);
    b->paragraph_composition = context->paragraph_composition;
    b->lone_placement = context->lone_placement;
}

litryn_result litryn_text_flow_context(builder *b, size_t index)
{
    const litryn_typography_context *context =
        litryn_typography_context_at(b->result->typography, index);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (scope_of(b, context, index) != b->paragraph_scope)
    {
        TRY(scope_boundary(b, false));
        in_scope(b, context, index);
    }
    else if (!context->paragraph_scope.held)
    {
        /* Text in no paragraph scope takes the root's paragraph properties, the document
         * style's (LANGUAGE §6). */
        hold_scope(b, context->paragraph_defaults);
    }
    return LITRYN_OK;
}

litryn_result litryn_text_flow_rescope(builder *b, size_t index)
{
    const litryn_typography_context *context =
        litryn_typography_context_at(b->result->typography, index);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(end_paragraph(b));
    /* Blank text that made no paragraph is of what stands before, and not the next one's. */
    litryn_vector_clear(&b->result->items);
    litryn_vector_clear(&b->result->mappings);
    litryn_vector_clear(&b->log);
    b->pending = 0;
    b->group = SIZE_MAX;
    b->flow_context = index;
    const size_t scope = scope_of(b, context, index);
    if (scope != b->paragraph_scope)
    {
        b->paragraph_scope = scope;
        hold_scope(b, context->paragraph_defaults);
        b->paragraph_composition = context->paragraph_composition;
        b->lone_placement = context->lone_placement;
    }
    else if (!context->paragraph_scope.held)
    {
        hold_scope(b, context->paragraph_defaults);
    }
    return LITRYN_OK;
}

/* Boundaries have generated ownership, never invented source offsets or authority. Ordinary
 * paragraph quotas still apply. */
litryn_result litryn_text_flow_heading(builder *b, unsigned level)
{
    const unsigned ended = b->heading_level;
    if (level > 6 || (level != 0) == (ended != 0) || b->inline_only)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
    }
    TRY(litryn_text_flow_boundary(b));
    b->heading_level = level;
    if (level)
    {
        b->heading_first = litryn_text_itemization_paragraphs(b->result);
        return LITRYN_OK;
    }
    litryn_text_flow_back back = {0};
    const bool one = litryn_text_itemization_paragraphs(b->result) == b->heading_first + 1 &&
                     litryn_text_flow_step_back(b->result, &back);
    const litryn_text_paragraph_record *p = one ? back.at.record : NULL;
    return p && (p->kind == LITRYN_TEXT_PARAGRAPH_TEXT || p->transient) && p->heading_level == ended
               ? LITRYN_OK
               : refuse(b, LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE);
}

/* Whether the white space of a stand-in's text that starts at bytes[at], up to *end, is prose's:
 * one space, tab or line ending between two words, or, where a paragraph may end, a blank line. */
static bool prose_blank(const unsigned char *bytes, size_t length, size_t at, bool paragraphs,
                        size_t *end)
{
    size_t lines = 0;
    size_t i = at;
    for (; i < length && classify(bytes[i], true, LITRYN_TYPOGRAPHY_LITERAL_CODE) != LITERAL_TEXT;
         ++i)
    {
        lines += bytes[i] == '\r' || (bytes[i] == '\n' && (i == at || bytes[i - 1] != '\r'));
    }
    *end = i;
    return i - at == 1 || (i - at == 2 && bytes[at] == '\r' && lines == 1) ||
           (paragraphs && lines > 1);
}

/* How many of generated text's bytes are a word: characters of text that are neither white space
 * nor end the line. */
static size_t word_length(const unsigned char *bytes, size_t length)
{
    size_t end = 0;
    for (size_t step = 1; step && end < length; end += step)
    {
        const unsigned char *at = bytes + end;
        const size_t left = length - end;
        const bool ends = *at <= ' ' || litryn_utf8_line_end_at(at, left);
        step = *at > ' ' && *at <= '~' ? 1 : ends ? 0 : litryn_utf8_text_at(at, left);
    }
    return end;
}

/* The first bytes fragment `f` is set as, at most `room` of them, four or more: none where it is
 * neither text nor a space. */
static litryn_result fragment_begins(const litryn_authored_result *authored, litryn_source_id id,
                                     const litryn_source *source,
                                     const litryn_authored_text_fragment *f, unsigned char *bytes,
                                     size_t room, size_t *length)
{
    const litryn_source *own;
    *length = 0;
    switch (f->kind)
    {
        case LITRYN_AUTHORED_TEXT_LITERAL_BYTES:
            own = litryn_authored_result_origin_source(authored, &f->origin, id, source);
            if (!own)
            {
                return LITRYN_OK; /* Refused where it is set. */
            }
            *length = f->origin.length < room ? f->origin.length : room;
            return litryn_source_copy(own, litryn_source_revision(own), f->origin.start, *length,
                                      bytes);
        case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
            *length = litryn_utf8_encode_scalar(f->value, bytes);
            return LITRYN_OK;
        case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
        case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
            *bytes = ' ';
            *length = 1;
            return LITRYN_OK;
        default:
            return LITRYN_OK;
    }
}

/* What the Text `text` begins with (litryn_text_flow_begins). */
static litryn_result text_begins(const litryn_authored_result *authored, litryn_source_id id,
                                 const litryn_source *source, litryn_authored_handle text,
                                 litryn_text_flow_next *out)
{
    unsigned char bytes[5] = {0}; /* A space, and the character after it. */
    size_t length = 0;
    size_t count = 0;
    *out = LITRYN_TEXT_FLOW_OTHER;
    litryn_result status = litryn_authored_result_text_fragment_count(authored, text, &count);
    bool more = true;
    for (size_t i = 0; status == LITRYN_OK && i < count && more; ++i)
    {
        litryn_authored_text_fragment f;
        size_t took = 0;
        status = litryn_authored_result_text_fragment(authored, text, i, &f);
        if (status == LITRYN_OK && f.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
        {
            *out = LITRYN_TEXT_FLOW_LINE;
            return LITRYN_OK;
        }
        status = status == LITRYN_OK ? fragment_begins(authored, id, source, &f, bytes + length,
                                                       sizeof(bytes) - length, &took)
                                     : status;
        more = !length && took == 1 && *bytes == ' ';
        length += took;
    }
    const size_t space = *bytes == ' ';
    if (word_length(bytes + space, length - space))
    {
        *out = space                                        ? LITRYN_TEXT_FLOW_SPACE
               : litryn_unicode_joins_before(bytes, length) ? LITRYN_TEXT_FLOW_OTHER
                                                            : LITRYN_TEXT_FLOW_WORD;
    }
    return status;
}

litryn_result litryn_text_flow_begins(const litryn_authored_result *authored, litryn_source_id id,
                                      const litryn_source *source, litryn_authored_handle node,
                                      litryn_text_flow_next *out)
{
    *out = LITRYN_TEXT_FLOW_OTHER;
    bool own = true;
    for (bool more = true; more; own = false)
    {
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_node(authored, node, &info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        switch (info.kind)
        {
            case LITRYN_AUTHORED_TEXT:
                status = text_begins(authored, id, source, node, out);
                *out = own || *out != LITRYN_TEXT_FLOW_SPACE ? *out : LITRYN_TEXT_FLOW_OTHER;
                return status;
            case LITRYN_AUTHORED_MATH:
                *out = LITRYN_TEXT_FLOW_WORD;
                return LITRYN_OK;
            case LITRYN_AUTHORED_EMPHASIS:
            case LITRYN_AUTHORED_STRONG:
            case LITRYN_AUTHORED_STRIKE:
            case LITRYN_AUTHORED_UNDERLINE:
            case LITRYN_AUTHORED_SUPERSCRIPT:
            case LITRYN_AUTHORED_SUBSCRIPT:
            case LITRYN_AUTHORED_CONTENT:
                more = info.child_count != 0;
                break;
            default:
                more = false;
                break;
        }
        status = more ? litryn_authored_result_child(authored, node, 0, &node) : LITRYN_OK;
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

/* Whether text holds a right-to-left override (U+202E), which has a say in how all that stands
 * after it in its paragraph is read. */
static bool overrides(const unsigned char *bytes, size_t length)
{
    const unsigned char *const end = bytes + length;
    const unsigned char *at = length ? memchr(bytes, 0xae, length) : NULL;
    while (at && !(at - bytes >= 2 && at[-1] == 0x80 && at[-2] == 0xe2))
    {
        ++at;
        at = memchr(at, 0xae, (size_t)(end - at));
    }
    return at != NULL;
}

/* Whether mapping `m` is of the text in `context` itself: of a Text there, whose own context is one
 * in it, or of white space between two. */
static bool own_text(const builder *b, const litryn_text_mapping *m, size_t context)
{
    const litryn_typography_result *typography = b->result->typography;
    const litryn_typography_context *c = litryn_typography_context_at(typography, m->context);
    return m->context == context ||
           (c && litryn_authored_handle_is_valid(m->text) &&
            litryn_typography_parent(litryn_typography_store_of(typography), c, m->context) ==
                context);
}

/* Whether the open chunk, all of it built, may end before what begins with `next`: a forced line
 * end or a space before it is all of the text in `context`. */
static bool parts_before(const builder *b, litryn_text_flow_next next, size_t context)
{
    const litryn_text_itemization *r = b->result;
    const unsigned char *bytes = r->bytes.data;
    const bool spaced = b->pending != r->items.length;
    const bool ended = b->after_break && !spaced;
    if (!r->items.length || overrides(bytes, r->bytes.length) ||
        (!ended && (b->leading || next == LITRYN_TEXT_FLOW_LINE ||
                    spaced != (next == LITRYN_TEXT_FLOW_WORD) ||
                    (!spaced && litryn_unicode_joins_after(bytes, r->bytes.length)))))
    {
        return false;
    }
    const litryn_text_mapping *maps = r->mappings.data;
    bool own = true;
    for (size_t j = spaced ? ((const litryn_text_item *)r->items.data)[b->pending].first_mapping -
                                 r->mapping_count
                           : r->mappings.length - ended;
         own && j < r->mappings.length; ++j)
    {
        own = own_text(b, &maps[j], context);
    }
    return own;
}

litryn_result litryn_text_flow_part(builder *b, litryn_text_flow_next next, size_t context,
                                    bool *parted)
{
    *parted = false;
    if (b->paragraph == SIZE_MAX || next == LITRYN_TEXT_FLOW_OTHER ||
        (b->heading_level && b->paragraph != b->heading_first) || b->list_marker ||
        b->inline_only || b->paragraph_composition.placement == LITRYN_COMPOSITION_PLACE_PARTS ||
        (b->deferring && !b->log.length))
    {
        return LITRYN_OK;
    }
    if (b->deferring)
    {
        TRY(keep(b, next, parted));
        TRY(*parted ? LITRYN_OK : replay(b));
    }
    if (!*parted && parts_before(b, next, context))
    {
        TRY(flush(b, LITRYN_TEXT_SUPPRESSION_NONE));
        TRY(settle_digits(b, true));
        TRY(chunk_close(b, true));
        *parted = true;
    }
    if (*parted)
    {
        litryn_text_flow_resume(b);
    }
    return LITRYN_OK;
}

void litryn_text_flow_resume(builder *b)
{
    const litryn_text_build *chunks = &b->result->chunks;
    const bool goes_on = litryn_text_build_goes_on(chunks);
    litryn_text_flow_back back = {0};
    const bool open = goes_on && litryn_text_flow_step_back(b->result, &back);
    b->paragraph = goes_on ? litryn_text_build_begun(chunks) - 1 : SIZE_MAX;
    /* A heading is one paragraph, the one parted here. */
    b->heading_level = open ? back.at.record->heading_level : 0;
    b->heading_first = b->heading_level ? b->paragraph : 0;
    b->pending = 0;
    b->group = SIZE_MAX;
    b->after_tab = b->after_fixed = b->fixed_space = false;
    b->leading = b->after_break = goes_on && line_ends(chunks->last.part->chunk);
    litryn_vector_clear(&b->log);
    b->keepable = b->deferring = false;
    if (goes_on)
    {
        begin_chunk(b);
    }
}

/* The digits of the text's last `length` bytes, which are the generated text's from `at` on, as
 * far as its label goes: the label's (litryn_label_run). */
static litryn_result note_digits(builder *b, const litryn_text_label *label, size_t at,
                                 size_t length)
{
    if (!label->element || !b->digits || at >= label->length)
    {
        return LITRYN_OK;
    }
    const litryn_text_itemization *r = b->result;
    const unsigned char *bytes = (const unsigned char *)r->bytes.data + (r->bytes.length - length);
    const size_t first = litryn_text_itemization_length(r) - length;
    const size_t end = length < label->length - at ? length : label->length - at;
    for (size_t from = 0; from < end;)
    {
        size_t to = from;
        while (to < end && litryn_label_digit(bytes[to]))
        {
            ++to;
        }
        if (to > from)
        {
            const litryn_label_run run = {.at = {.element = label->element,
                                                 .start = first + from,
                                                 .length = to - from,
                                                 .from = label->from + at + from},
                                          .label = label->number};
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
            TRY(litryn_vector_append(&b->labels, &run, 1));
        }
        from = to + 1;
    }
    return LITRYN_OK;
}

/* Generated bytes whose origins start at base within the whole generated text, which begins with
 * `label`. */
static litryn_result generated_at(builder *b, const litryn_typography_fragment *fragment,
                                  const unsigned char *bytes, size_t length, size_t base,
                                  const litryn_text_label *label)
{
    if (b->deferring)
    {
        TRY(replay(b));
    }
    b->keepable = false;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, length));
    /* doc.verb's and doc.verbatim's text is literal, as a literal group's (classify): each space
     * one exact space, and in a listing each tab a tab and each line ending a forced break. A
     * Lua string has no closer, so all of its bytes show: no shared indentation is left unshown.
     * A stand-in's is prose's where its white space may be: however long, it is set as text is. */
    const litryn_typography_context *context =
        litryn_typography_context_at(b->result->typography, fragment->context);
    const litryn_typography_literal mode =
        context ? context->literal : LITRYN_TYPOGRAPHY_LITERAL_NONE;
    const bool paragraphs = !b->heading_level && !b->inline_only;
    size_t blank_end = 0;
    bool prose = true;
    size_t at = 0;
    while (at < length)
    {
        const unsigned char c = bytes[at];
        if (mode == LITRYN_TYPOGRAPHY_LITERAL_STAND_IN && at >= blank_end)
        {
            prose = prose_blank(bytes, length, at, paragraphs, &blank_end);
        }
        const literal_class kind = mode == LITRYN_TYPOGRAPHY_LITERAL_NONE ||
                                           (mode == LITRYN_TYPOGRAPHY_LITERAL_STAND_IN && prose)
                                       ? LITERAL_TEXT
                                       : classify(c, true, mode);
        /* A list's marker is one line: what ends one elsewhere is a space in it. */
        const size_t line = litryn_utf8_line_end_at(bytes + at, length - at);
        const bool ends_line = line && !b->list_marker;
        const size_t no_text = litryn_utf8_no_text_at(bytes + at, length - at);
        if (ends_line || no_text || kind == LITERAL_SPACE || kind == LITERAL_TAB ||
            kind == LITERAL_BREAK)
        {
            const bool pair = c == '\r' && at + 1 < length && bytes[at + 1] == '\n';
            const size_t end = at + (line ? line : no_text ? no_text : pair ? 2 : 1);
            if (b->paragraph == SIZE_MAX)
            {
                TRY(begin_paragraph(b));
                b->keepable = b->deferring = false;
            }
            const litryn_authored_origin range = {.start = base + at, .length = end - at};
            if (no_text)
            {
                TRY(replacement(b, fragment, range, LITRYN_TEXT_ITEM_MALFORMED));
            }
            else if (ends_line || kind == LITERAL_BREAK)
            {
                TRY(line_end(b, fragment, range));
            }
            else
            {
                const unsigned char shown = kind == LITERAL_SPACE ? ' ' : '\t';
                TRY(contribution(b, fragment, range,
                                 kind == LITERAL_SPACE ? LITRYN_TEXT_ITEM_EXPLICIT_SPACE
                                                       : LITRYN_TEXT_ITEM_TEXT,
                                 &shown, 1));
            }
            b->generated_lines = 0;
            b->generated_cr = false;
            at = end;
            continue;
        }
        const size_t word = word_length(bytes + at, length - at);
        const bool ordinary = !word;
        const size_t end = at + (word ? word : line ? line : 1);
        if (word)
        {
            b->generated_lines = 0;
            b->generated_cr = false;
        }
        else if ((c == '\r' || c == '\n') && kind == LITERAL_TEXT)
        {
            if (!(b->generated_cr && c == '\n'))
            {
                ++b->generated_lines;
            }
            b->generated_cr = c == '\r';
            if (b->generated_lines >= 2)
            {
                TRY(litryn_text_flow_boundary(b));
                b->generated_lines = 2;
                b->generated_cr = c == '\r';
                at = end;
                continue;
            }
        }
        else
        {
            b->generated_cr = false;
        }
        if (b->paragraph == SIZE_MAX)
        {
            TRY(begin_paragraph(b));
            b->keepable = b->deferring = false; /* Generated: no identity survives evaluations. */
        }
        const litryn_authored_origin range = {.start = base + at, .length = end - at};
        TRY(contribution(b, fragment, range,
                         ordinary ? LITRYN_TEXT_ITEM_ORDINARY_SPACE : LITRYN_TEXT_ITEM_TEXT,
                         bytes + at, ordinary ? 0 : end - at));
        TRY(ordinary ? LITRYN_OK : note_digits(b, label, base + at, end - at));
        at = end;
    }
    return LITRYN_OK;
}

litryn_result litryn_text_flow_generated_space(builder *b,
                                               const litryn_typography_fragment *fragment,
                                               litryn_u32 scalar, const unsigned char *kind_name,
                                               size_t kind_length)
{
    if (kind_name)
    {
        scalar = litryn_space_kind_scalar(kind_name, kind_length);
    }
    if (b->deferring)
    {
        TRY(replay(b));
    }
    b->keepable = false;
    unsigned char bytes[4];
    const size_t count = scalar_bytes(scalar, bytes);
    if (count == 0 || (scalar != '\n' && !litryn_space_scalar_valid(scalar)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, count));
    if (b->paragraph == SIZE_MAX)
    {
        TRY(begin_paragraph(b));
        b->keepable = b->deferring = false;
    }
    /* As the source atom (fragment): `\\space` an explicit space, a kind's fixed-width text. */
    const litryn_text_item_kind kind = scalar == '\n'  ? LITRYN_TEXT_ITEM_HARD_BREAK
                                       : scalar == ' ' ? LITRYN_TEXT_ITEM_EXPLICIT_SPACE
                                                       : LITRYN_TEXT_ITEM_TEXT;
    b->fixed_space = kind == LITRYN_TEXT_ITEM_TEXT && scalar != '\t';
    b->generated_lines = 0;
    b->generated_cr = false;
    return contribution(b, fragment, (litryn_authored_origin){.start = 0, .length = 0}, kind, bytes,
                        count);
}

static const litryn_text_label unlabelled = {0};

litryn_result litryn_text_flow_generated(builder *b, const litryn_typography_fragment *fragment,
                                         const unsigned char *bytes, size_t length)
{
    return generated_at(b, fragment, bytes, length, 0, &unlabelled);
}

litryn_result litryn_text_flow_generated_title(builder *b,
                                               const litryn_typography_fragment *fragment,
                                               const unsigned char *bytes, size_t length,
                                               litryn_text_label label, size_t title)
{
    size_t at = title < length ? title : length;
    /* Its label's `{tab}` is a tab, set at the paragraph's next stop (LANGUAGE §8), where in
     * other generated text a tab is a space. */
    size_t from = 0;
    do
    {
        const unsigned char *tab = memchr(bytes + from, '\t', at - from);
        const size_t end = tab ? (size_t)(tab - bytes) : at;
        TRY(generated_at(b, fragment, bytes + from, end - from, from, &label));
        if (tab)
        {
            static const unsigned char character = '\t';
            if (b->paragraph == SIZE_MAX)
            {
                TRY(begin_paragraph(b));
                b->keepable = b->deferring = false;
            }
            TRY(contribution(b, fragment, (litryn_authored_origin){.start = end, .length = 1},
                             LITRYN_TEXT_ITEM_TEXT, &character, 1));
        }
        from = end + (tab != NULL);
    } while (from < at);
    while (at < length)
    {
        const unsigned char *open = memchr(bytes + at, LITRYN_SEMANTIC_MATH_OPEN, length - at);
        const size_t text_end = open ? (size_t)(open - bytes) : length;
        TRY(generated_at(b, fragment, bytes + at, text_end - at, at, &unlabelled));
        if (!open)
        {
            break;
        }
        const unsigned char *close =
            memchr(open + 1, LITRYN_SEMANTIC_MATH_CLOSE, length - text_end - 1);
        if (!close)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Titles mark maths whole. */
        }
        /* The maths as its heading or caption sets it: one object of its line, typeset again. */
        const size_t start = text_end + 1;
        const size_t end = (size_t)(close - bytes);
        const litryn_text_object object = {.math = true};
        TRY(litryn_text_flow_inline_object(
            b, fragment, (litryn_authored_origin){.start = start, .length = end - start}, &object,
            bytes + start, end - start));
        at = end + 1;
    }
    return LITRYN_OK;
}

static litryn_result empty_paragraph(builder *b, litryn_flow_owner identity,
                                     litryn_authored_handle marker, size_t context,
                                     litryn_authored_origin origin,
                                     const litryn_text_paragraph_record *object)
{
    /* A generated figure holds this place with no source, and so no marker or target of any kind.
     */
    const bool generated = identity.domain == LITRYN_FLOW_GENERATED &&
                           !litryn_authored_handle_is_valid(marker) && !origin.length;
    if (identity.occurrence == SIZE_MAX ||
        context >= litryn_typography_context_count(b->result->typography) ||
        (!generated &&
         (identity.domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(marker) ||
          !origin.length || origin.role != LITRYN_AUTHORED_ORIGIN_WHOLE || !b->result->has_source ||
          !litryn_authored_result_origin_fits(litryn_typography_authored(b->result->typography),
                                              &origin))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->inline_only)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INLINE_ONLY);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_EMPTY, 1));
    TRY(end_paragraph(b));
    const litryn_publishing_paragraph *defaults =
        b->paragraph_defaults ? b->paragraph_defaults : &litryn_typography_no_paragraph;
    litryn_typography_paragraph_hold(defaults);
    litryn_text_itemization *r = b->result;
    r->open_record = object ? *object : (litryn_text_paragraph_record){0};
    r->open_record.paragraph_defaults = defaults;
    r->open_record.written_break = take_break(b);
    r->open_record.paragraph_composition = b->paragraph_composition;
    r->open_record.lone_placement = object ? object->lone_placement : b->lone_placement;
    r->open_record.kind = LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY;
    const litryn_text_paragraph p = {.record = &r->open_record,
                                     .identity = identity,
                                     .owner = marker,
                                     .context = context,
                                     .logical_start = litryn_text_itemization_length(r),
                                     .first_item = b->result->item_count + b->result->items.length,
                                     .first_mapping =
                                         b->result->mapping_count + b->result->mappings.length,
                                     .marker_origin = origin};
    const litryn_result status = litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1);
    if (status != LITRYN_OK)
    {
        litryn_typography_paragraph_release(r->typography, defaults);
        return status;
    }
    r->open = p;
    b->generated_lines = 0;
    b->generated_cr = false;
    return chunk_close(b, false);
}

litryn_result litryn_text_flow_persistent_empty(builder *b, litryn_flow_owner identity,
                                                litryn_authored_handle marker, size_t context,
                                                litryn_authored_origin origin)
{
    return empty_paragraph(b, identity, marker, context, origin, NULL);
}

litryn_text_flow_mark litryn_text_flow_mark_body(const builder *b)
{
    return (litryn_text_flow_mark){.paragraphs = litryn_text_itemization_paragraphs(b->result),
                                   .bytes = litryn_text_itemization_length(b->result),
                                   .open = b->paragraph != SIZE_MAX};
}

/* Whether a fragment is spaces that collapse. A run of them is an atom, one alone literal text. */
static bool ordinary_spaces(const builder *b, const litryn_typography_fragment *fragment)
{
    const litryn_authored_text_fragment *f = &fragment->authored;
    if (f->kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES || f->origin.length != 1)
    {
        return f->kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
               f->kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE;
    }
    const litryn_source *own =
        litryn_authored_result_origin_source(litryn_typography_authored(b->result->typography),
                                             &f->origin, b->result->source.id, b->source);
    litryn_source_cursor cursor;
    const unsigned char *byte;
    size_t count;
    return own && litryn_source_cursor_seek(own, f->origin.start, &cursor) == LITRYN_OK &&
           litryn_source_cursor_span(&cursor, &byte, &count) && count && *byte == ' ';
}

bool litryn_text_flow_body_empty(const builder *b, litryn_text_flow_mark mark)
{
    const litryn_text_itemization *r = b->result;
    const size_t count = litryn_text_itemization_paragraphs(r);
    litryn_text_flow_back label = {0};
    bool labelled = mark.open && mark.paragraphs;
    while (labelled && (!label.begun || label.index + 1 > mark.paragraphs))
    {
        labelled = litryn_text_flow_step_back(r, &label);
    }
    labelled = labelled && label.index + 1 == mark.paragraphs;
    if (litryn_text_itemization_length(r) != mark.bytes ||
        (labelled && label.at.record->transient && label.at.marker_origin.length))
    {
        return false; /* An empty paragraph's marker stands after its label. */
    }
    if (count == mark.paragraphs)
    {
        return true;
    }
    /* The body's own paragraph, open and holding only spaces: it goes at its end. */
    if (count != mark.paragraphs + 1 || b->paragraph != mark.paragraphs)
    {
        return false;
    }
    const litryn_typography_fragment *fs = b->log.data;
    for (size_t i = 0; b->deferring && i < b->log.length; ++i)
    {
        if (!ordinary_spaces(b, &fs[i]))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_text_flow_empty_body(builder *b, litryn_text_flow_mark mark,
                                          litryn_flow_owner identity, litryn_authored_handle body,
                                          size_t context, litryn_authored_origin origin)
{
    litryn_text_itemization *r = b->result;
    if (identity.occurrence == SIZE_MAX || identity.domain != LITRYN_FLOW_AUTHORED ||
        context >= litryn_typography_context_count(r->typography) ||
        !litryn_authored_handle_is_valid(body) ||
        (origin.length && (!mark.open || !mark.paragraphs || b->paragraph == SIZE_MAX)) ||
        origin.role != LITRYN_AUTHORED_ORIGIN_WHOLE || !r->has_source ||
        !litryn_authored_result_origin_fits(litryn_typography_authored(r->typography), &origin) ||
        !litryn_text_flow_body_empty(b, mark))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->inline_only)
    {
        return refuse(b, LITRYN_TEXT_ITEMIZE_INLINE_ONLY);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_EMPTY, 1));
    const bool labelled = mark.open && mark.paragraphs;
    if (!labelled)
    {
        TRY(end_paragraph(b)); /* One of collapsed spaces goes. */
        TRY(begin_paragraph(b));
        b->keepable = b->deferring = false;
    }
    else if (b->paragraph != SIZE_MAX)
    {
        /* The space after the number or label stands before the first letter. */
        TRY(flush(b, LITRYN_TEXT_SUPPRESSION_NONE));
    }
    if (!r->open.record)
    {
        /* The body's own scope ended the label's line. */
        return litryn_text_build_caret(&r->chunks, identity, body, origin)
                   ? LITRYN_OK
                   : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_paragraph *p = &r->open;
    p->identity = identity;
    p->owner = body;
    p->marker_origin = origin;
    r->open_record.transient = true;
    if (labelled)
    {
        return origin.length ? end_paragraph(b) : LITRYN_OK;
    }
    p->context = context;
    r->open_record.kind = LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY;
    b->paragraph = SIZE_MAX;
    b->generated_lines = 0;
    b->generated_cr = false;
    return chunk_close(b, false);
}

litryn_result litryn_text_flow_marker(builder *b, const litryn_typography_fragment *fragment,
                                      const unsigned char *bytes, size_t length,
                                      litryn_text_label label)
{
    TRY(end_paragraph(b));
    const litryn_publishing_paragraph *defaults = b->paragraph_defaults;
    b->paragraph_defaults = &litryn_typography_no_paragraph;
    b->list_marker = true;
    const litryn_result status = generated_at(b, fragment, bytes, length, 0, &label);
    b->paragraph_defaults = defaults;
    TRY(status);
    TRY(end_paragraph(b));
    b->list_marker = false;
    return LITRYN_OK;
}

/* An object's wrap as its record has it, its places counted from the object's. */
static litryn_publishing_wrap counted_from(litryn_publishing_wrap wrap, litryn_authored_origin own)
{
    return litryn_text_wrap_moved(
        wrap, (litryn_text_moved){.entry = own.source_entry, .by = -(litryn_i64)own.start});
}

litryn_result litryn_text_flow_object(builder *b, litryn_flow_owner identity,
                                      litryn_authored_handle owner, size_t context,
                                      litryn_authored_origin origin,
                                      const litryn_text_object *object, unsigned place)
{
    litryn_text_paragraph_record p = {
        .object = true,
        .object_width = object->width,
        .object_height = object->height,
        .object_share = object->share,
        .object_resource = object->artwork ? object->resource : "",
        .object_artwork = object->artwork,
        .object_sized = object->sized,
        .object_fit = object->fit,
        .object_align = object->align,
        .object_clip = object->clip,
        .object_place = (unsigned short)place,
        .lone_placement = (unsigned char)(1u + (place & LITRYN_TYPOGRAPHY_ALIGN_MASK)),
        .object_nudged = object->nudged,
        .object_wrap = counted_from(object->wrap, origin)};
    memcpy(p.object_digest, object->digest, sizeof(p.object_digest));
    if (object->nudged)
    {
        p.object_nudge[0] = object->nudge[0];
        p.object_nudge[1] = object->nudge[1];
    }
    return empty_paragraph(b, identity, owner, context, origin, &p);
}

/* Whether text of the open paragraph stands before the place the flow is at. */
static bool text_begun(const builder *b)
{
    const litryn_text_itemization *r = b->result;
    return !r->open.record || litryn_text_itemization_length(r) > r->open.logical_start;
}

litryn_result litryn_text_flow_holds_text(builder *b, bool *out)
{
    *out = false;
    if (b->paragraph == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    /* Its logged fragments built first, as the object after them builds them (no chunk keeps a
     * paragraph holding an object). */
    if (b->deferring)
    {
        TRY(replay(b));
    }
    *out = text_begun(b);
    return LITRYN_OK;
}

litryn_result litryn_text_flow_inline_object(builder *b, const litryn_typography_fragment *fragment,
                                             litryn_authored_origin origin,
                                             const litryn_text_object *object,
                                             const unsigned char *math, size_t math_length)
{
    if (b->deferring)
    {
        TRY(replay(b));
    }
    b->generated_lines = 0;
    b->generated_cr = false;
    if (b->paragraph == SIZE_MAX)
    {
        TRY(begin_paragraph(b));
    }
    /* Its records name no fragment a later walk could check, and its values are no record's. */
    b->keepable = b->deferring = false;
    if ((object->math && b->no_maths) || blank_at(b, fragment, &origin))
    {
        return replacement(b, fragment, origin, LITRYN_TEXT_ITEM_UNSET);
    }
    static const unsigned char stands[] = {0xEF, 0xBF, 0xBC}; /* U+FFFC */
    litryn_text_object record = *object;
    record.math_breaks = 0;
    record.origin = origin;
    record.wrap = counted_from(object->wrap, origin);
    record.notation = (const unsigned char *)"";
    TRY(litryn_held_text_copy(&b->result->names, record.artwork ? record.resource : NULL,
                              &record.resource));
    if (record.math && !record.display)
    {
        /* Inline maths breaks where TeX breaks it: a U+FFFC per piece and per space between two
         * (math_parse.h), one item. Notation a parse refuses is refused where it is set. */
        static const unsigned char none[1] = {0};
        litryn_math_tree tree = {0};
        litryn_math_parse_report parsed = {0};
        TRY(litryn_math_parse(b->result->allocator, math_length ? math : none, math_length, false,
                              &tree, &parsed));
        litryn_result s =
            parsed.problem == LITRYN_MATH_PARSED
                ? litryn_math_breaks(b->result->allocator, &tree, false, NULL, &record.math_breaks)
                : LITRYN_OK;
        litryn_math_tree_destroy(&tree);
        TRY(s);
    }
    /* One beside its line that starts a paragraph leaves it starting: a space after it is at the
     * paragraph's edge. */
    const bool starts = record.margin != LITRYN_TEXT_EDGE_NONE && !text_begun(b);
    const size_t length = litryn_text_object_length(&record);
    unsigned char held[3 * 15];
    unsigned char *bytes = held;
    if (length > sizeof(held))
    {
        TRY(litryn_allocate(b->result->allocator, length, 1, (void **)&bytes));
    }
    for (size_t i = 0; i < length; i += sizeof(stands))
    {
        memcpy(bytes + i, stands, sizeof(stands));
    }
    const litryn_result made =
        contribution(b, fragment, origin, LITRYN_TEXT_ITEM_OBJECT, bytes, length);
    if (bytes != held)
    {
        litryn_deallocate(b->result->allocator, bytes, length, 1);
    }
    TRY(made);
    b->leading = b->leading || starts;
    record.start = b->result->bytes.length - length; /* After a space. */
    if (record.math)
    {
        /* Its face's family, as its context resolved `math-font` (LANGUAGE §6). */
        const litryn_typography_context *context =
            litryn_typography_context_at(b->result->typography, fragment->context);
        const char *family = NULL;
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_typography_get_text(b->result->typography, context->values->math_font, &family));
        record.math_length = math_length;
        record.math_family_length = context->values->math_font.length;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, math_length));
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, record.math_family_length));
        if (math_length + record.math_family_length)
        {
            char *notation = NULL;
            TRY(litryn_held_text_make(&b->result->names, math_length + record.math_family_length,
                                      &notation));
            memcpy(notation, math_length ? math : (const unsigned char *)"", math_length);
            memcpy(notation + math_length, record.math_family_length ? family : "",
                   record.math_family_length);
            record.notation = (const unsigned char *)notation;
        }
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&b->result->objects, &record, 1);
}

litryn_result litryn_text_flow_generated_paragraph(builder *b,
                                                   const litryn_typography_fragment *fragment,
                                                   const unsigned char *bytes, size_t length,
                                                   litryn_text_label label, size_t title)
{
    TRY(end_paragraph(b));
    TRY(litryn_text_flow_generated_title(b, fragment, bytes, length, label, title));
    return end_paragraph(b);
}

litryn_result litryn_text_flow_generated_tabbed(builder *b,
                                                const litryn_typography_fragment *fragment,
                                                const unsigned char *before, size_t n,
                                                litryn_text_label label, size_t title,
                                                const unsigned char *after, size_t m)
{
    TRY(end_paragraph(b));
    TRY(litryn_text_flow_generated_title(b, fragment, before, n, label, title));
    static const unsigned char tab = '\t';
    if (b->paragraph == SIZE_MAX)
    {
        TRY(begin_paragraph(b));
        b->keepable = b->deferring = false;
    }
    TRY(contribution(b, fragment, (litryn_authored_origin){.start = n, .length = 0},
                     LITRYN_TEXT_ITEM_TEXT, &tab, 1));
    TRY(litryn_text_flow_generated(b, fragment, after, m));
    return end_paragraph(b);
}

litryn_result litryn_text_flow_equation(builder *b, const litryn_typography_fragment *generated,
                                        const litryn_typography_fragment *maths,
                                        litryn_authored_origin origin,
                                        const unsigned char *notation, size_t length,
                                        const unsigned char *number, size_t number_length,
                                        litryn_text_label label, bool at_start)
{
    TRY(end_paragraph(b));
    static const unsigned char tab = '\t';
    TRY(begin_paragraph(b));
    b->keepable = b->deferring = false;
    if (!at_start)
    {
        TRY(contribution(b, generated, (litryn_authored_origin){0}, LITRYN_TEXT_ITEM_TEXT, &tab,
                         1));
    }
    const litryn_text_object object = {.math = true, .display = true};
    TRY(litryn_text_flow_inline_object(b, maths, origin, &object, notation, length));
    if (number_length)
    {
        TRY(contribution(b, generated, (litryn_authored_origin){.start = 1}, LITRYN_TEXT_ITEM_TEXT,
                         &tab, 1));
        TRY(generated_at(b, generated, number, number_length, 0, &label));
    }
    return end_paragraph(b);
}

litryn_result litryn_text_flow_finish(builder *b)
{
    TRY(end_paragraph(b));
    TRY(chunk_trailing(b->result));
    hold_scope(b, &litryn_typography_no_paragraph);
    return LITRYN_OK;
}

litryn_result litryn_text_itemization_get(const litryn_text_itemization *result,
                                          litryn_text_itemization_view *out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_sequence *chunks = litryn_text_itemization_chunks(result);
    *out = (litryn_text_itemization_view){
        .typography = result->typography,
        .contexts = litryn_typography_store_of(result->typography),
        .has_source = result->has_source,
        .source = result->source,
        .utf8_length = litryn_text_itemization_length(result),
        .paragraph_count = litryn_text_itemization_paragraphs(result),
        .item_count = result->item_count,
        .mapping_count = result->mapping_count,
        .chunks = chunks,
        .chunk_count = litryn_text_sequence_count(chunks),
        .near = chunks ? &((litryn_text_itemization *)result)->near : NULL,
        .chunk_allocator = result->chunk_allocator};
    return LITRYN_OK;
}

const litryn_text_sequence *litryn_text_itemization_chunks(const litryn_text_itemization *r)
{
    return r && r->sealed ? r->chunks.made : NULL;
}

litryn_result litryn_text_itemization_lasting(litryn_text_itemization *r, litryn_allocator chunks)
{
    if (litryn_text_build_count(&r->chunks) || r->sealed || !litryn_allocator_is_valid(chunks))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r->chunk_allocator = chunks;
    return LITRYN_OK;
}

litryn_result litryn_text_itemization_seal(litryn_text_itemization *r)
{
    if (r->sealed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result finished = litryn_text_build_finish(&r->chunks);
    if (finished != LITRYN_OK)
    {
        return finished;
    }
    /* The open paragraph is now in the chunks. A view holding the sealed
     * text does not need the builder's high-water buffers. */
    litryn_vector_destroy(&r->items);
    litryn_vector_destroy(&r->mappings);
    litryn_vector_destroy(&r->digits);
    litryn_vector_destroy(&r->suppliers);
    litryn_vector_destroy(&r->supplier_places);
    r->sealed = true;
    return LITRYN_OK;
}

size_t litryn_text_itemization_lasting_bytes(const litryn_text_itemization *r)
{
    return litryn_text_sequence_bytes(r->chunks.made);
}

const litryn_typography_context *
litryn_text_paragraph_context(const litryn_text_itemization_view *v, size_t i)
{
    const size_t at = litryn_text_paragraph_get(v, i).context;
    const litryn_typography_context *context = litryn_text_context_at(v, at);
    const size_t scope = context ? litryn_typography_scope(v->contexts, context, at) : 0;
    return scope ? litryn_text_context_at(v, scope)
                 : litryn_typography_body_context(v->contexts, at);
}

/* Whether a paragraph is text of scope `scope` itself: no heading, marker or object, and in no
 * block of its own. */
static bool plain_text(const litryn_text_itemization_view *v, const litryn_text_paragraph *q,
                       size_t scope)
{
    const litryn_text_paragraph_record *text = q->record;
    const litryn_typography_context *c = litryn_text_context_at(v, q->context);
    return c && litryn_typography_scope(v->contexts, c, q->context) == scope &&
           text->kind == LITRYN_TEXT_PARAGRAPH_TEXT && !text->heading_level && !text->list_marker &&
           !text->object;
}

bool litryn_text_paragraph_led(const litryn_text_itemization_view *v, size_t i)
{
    litryn_text_cursor read = {0};
    const litryn_text_paragraph own = litryn_text_paragraph_at(v, &read, i);
    const litryn_typography_context *c = own.record ? litryn_text_context_at(v, own.context) : NULL;
    if (!i || !c || !own.record->continues)
    {
        return false;
    }
    const size_t scope = litryn_typography_scope(v->contexts, c, own.context);
    const size_t block = block_ended(v->contexts, litryn_text_paragraph_at(v, &read, i - 1).context,
                                     own.context, scope);
    const size_t first =
        block == SIZE_MAX ? 0 : litryn_text_sequence_first_in(v->chunks, block, i - 1);
    if (!first || litryn_text_paragraph_at(v, &read, first).record->separated_before)
    {
        return false;
    }
    const litryn_text_paragraph before = litryn_text_paragraph_at(v, &read, first - 1);
    return plain_text(v, &before, scope);
}

litryn_text_mapping litryn_text_mapping_word(const litryn_text_itemization_view *v,
                                             litryn_text_cursor *c, litryn_text_mapping m,
                                             size_t at)
{
    const unsigned char *const text =
        m.role == LITRYN_TEXT_ITEM_TEXT && m.origin.length == m.logical_length
            ? litryn_text_bytes_at(v, c, m.logical_start, m.logical_length)
            : NULL;
    if (!text)
    {
        return m;
    }
    size_t start = at - m.logical_start;
    size_t end = start + 1;
    if (text[start] == ' ')
    {
        m.role = LITRYN_TEXT_ITEM_ORDINARY_SPACE;
    }
    else
    {
        const unsigned char *const past = memchr(text + end, ' ', m.logical_length - end);
        end = past ? (size_t)(past - text) : m.logical_length;
        while (start && text[start - 1] != ' ')
        {
            --start;
        }
    }
    m.origin.start += start;
    m.logical_start += start;
    m.origin.length = m.logical_length = end - start;
    return m;
}

size_t litryn_text_item_search(const litryn_text_itemization_view *v, litryn_text_cursor *at,
                               litryn_text_item_bound b, size_t x, size_t hint, size_t *probes)
{
    if (!v->item_count)
    {
        return 0;
    }
    if (hint < v->item_count)
    {
        ++*probes;
        if (litryn_text_item_reaches(litryn_text_place_of_item(at, v->chunks, hint), hint, b, x))
        {
            if (!hint)
            {
                return hint;
            }
            ++*probes;
            if (!litryn_text_item_reaches(litryn_text_place_of_item(at, v->chunks, hint - 1),
                                          hint - 1, b, x))
            {
                return hint;
            }
        }
        else
        {
            const size_t next = hint + 1;
            if (next == v->item_count)
            {
                return next;
            }
            ++*probes;
            if (litryn_text_item_reaches(litryn_text_place_of_item(at, v->chunks, next), next, b,
                                         x))
            {
                return next;
            }
        }
    }
    /* No item of a chunk before the first one reaching x does. */
    const litryn_text_place *c =
        litryn_text_cursor_seek_byte(at, v->chunks, x, b != LITRYN_TEXT_ITEM_ENDS_PAST);
    size_t low = c->item;
    for (;;)
    {
        const size_t end = c->item + c->chunk->item_count;
        size_t high = end;
        while (low < high)
        {
            const size_t mid = low + (high - low) / 2;
            ++*probes;
            if (litryn_text_item_reaches(c, mid, b, x))
            {
                high = mid;
            }
            else
            {
                low = mid + 1;
            }
        }
        if (low < end || low == v->item_count)
        {
            return low;
        }
        c = litryn_text_place_of_item(at, v->chunks, low);
    }
}

static bool same_rational(litryn_quantity_rational a, litryn_quantity_rational b)
{
    return a.numerator == b.numerator && a.denominator == b.denominator && a.negative == b.negative;
}

static bool same_length(litryn_quantity_length a, litryn_quantity_length b)
{
    return same_rational(a.absolute, b.absolute) && same_rational(a.em, b.em);
}

/* Two wraps alike: their kind, side and gap, never where they are written. */
static bool same_wrap(const litryn_publishing_wrap *a, const litryn_publishing_wrap *b)
{
    if (a->kind != b->kind || a->side != b->side || a->gap.set != b->gap.set)
    {
        return false;
    }
    for (size_t e = 0; e < 6; ++e)
    {
        if (((a->gap.set >> e) & 1u) && !same_length(a->gap.v[e], b->gap.v[e]))
        {
            return false;
        }
    }
    return true;
}

bool litryn_text_objects_equal(const litryn_text_itemization_view *a,
                               const litryn_text_itemization_view *b)
{
    const litryn_text_itemization_view x = *a;
    const litryn_text_itemization_view y = *b;
    litryn_text_object_cursor o = litryn_text_sequence_object(x.chunks, 0);
    litryn_text_object_cursor q = litryn_text_sequence_object(y.chunks, 0);
    for (; o.object && q.object; litryn_text_object_next(&o), litryn_text_object_next(&q))
    {
        if (o.object != q.object &&
            (o.logical_start != q.logical_start || !litryn_text_object_same(o.object, q.object) ||
             !same_wrap(&o.object->wrap, &q.object->wrap)))
        {
            return false;
        }
    }
    return !o.object && !q.object;
}

bool litryn_text_itemization_equal(const litryn_text_itemization *a,
                                   const litryn_text_itemization *b)
{
    litryn_text_itemization_view x;
    litryn_text_itemization_view y;
    if (!a || !b || litryn_text_itemization_get(a, &x) != LITRYN_OK ||
        litryn_text_itemization_get(b, &y) != LITRYN_OK || x.utf8_length != y.utf8_length ||
        x.paragraph_count != y.paragraph_count || x.item_count != y.item_count ||
        x.mapping_count != y.mapping_count ||
        (x.utf8_length && !litryn_text_sequence_reads_same(x.chunks, y.chunks)))
    {
        return false;
    }
    if (!litryn_text_objects_equal(&x, &y))
    {
        return false;
    }
    for (size_t i = 0; i < x.paragraph_count; ++i)
    {
        const litryn_text_paragraph p = litryn_text_paragraph_get(&x, i);
        const litryn_text_paragraph q = litryn_text_paragraph_get(&y, i);
        if (!litryn_text_paragraph_same(&p, &q))
        {
            return false;
        }
    }
    litryn_text_cursor xa = {0};
    litryn_text_cursor ya = {0};
    for (size_t i = 0; i < x.item_count; ++i)
    {
        const litryn_text_item s = litryn_text_item_at(&x, &xa, i);
        const litryn_text_item t = litryn_text_item_at(&y, &ya, i);
        if (s.kind != t.kind || s.suppression != t.suppression ||
            s.logical_start != t.logical_start || s.logical_length != t.logical_length ||
            s.context != t.context || s.first_mapping != t.first_mapping ||
            s.mapping_count != t.mapping_count)
        {
            return false;
        }
    }
    for (size_t i = 0; i < x.mapping_count; ++i)
    {
        const litryn_text_mapping s = litryn_text_mapping_at(&x, &xa, i);
        const litryn_text_mapping t = litryn_text_mapping_at(&y, &ya, i);
        if (!same_owner(s.owner, t.owner) || s.generated_start != t.generated_start ||
            s.generated_length != t.generated_length ||
            !litryn_authored_handle_equal(s.text, t.text) || s.fragment_index != t.fragment_index ||
            s.origin.source_entry != t.origin.source_entry || s.origin.start != t.origin.start ||
            s.origin.length != t.origin.length || s.origin.role != t.origin.role ||
            s.origin.occurrence != t.origin.occurrence || s.context != t.context ||
            s.logical_start != t.logical_start || s.logical_length != t.logical_length ||
            s.role != t.role)
        {
            return false;
        }
    }
    return true;
}

void litryn_text_chunk_hold(const litryn_text_chunk *c)
{
    if (c)
    {
        ++((litryn_text_chunk *)(void *)c)->references;
    }
}

void litryn_text_chunk_drop(const litryn_text_chunk *c)
{
    chunk_release((litryn_text_chunk *)(void *)c);
}
