#include "affine.h"
#include "authored_value.h"
#include "document_config.h"
#include "library.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "source_cursor.h"
#include "space_kind.h"
#include "typography_build.h"
#include "typography_internal.h"
#include "utf8.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* A context being made (append_context): its own record and the parts it shares, which it
 * interns once made (litryn_typography_pool). */
typedef struct staged
{
    litryn_typography_context head;
    litryn_typography_values values;
    litryn_typography_provenance properties[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
} staged;

/* A pooled record's header (litryn_typography_pool), before it at POOL_HEAD bytes. */
typedef struct pool_head
{
    litryn_u64 hash;
    size_t refs;
} pool_head;

#define POOL_ALIGN _Alignof(max_align_t)
#define POOL_HEAD ((sizeof(pool_head) + POOL_ALIGN - 1) / POOL_ALIGN * POOL_ALIGN)

/* Where a removed record stood in a pool's table (never a record). */
static const unsigned char removed_mark;

static pool_head *head_of(const void *record)
{
    return (pool_head *)(void *)((unsigned char *)(uintptr_t)record - POOL_HEAD);
}

/* A block's header, before its first slot: the block before it and its slot count. */
typedef struct pool_block
{
    unsigned char *previous;
    size_t capacity;
} pool_block;

#define POOL_BLOCK_HEAD ((sizeof(pool_block) + POOL_ALIGN - 1) / POOL_ALIGN * POOL_ALIGN)

static void pool_init(litryn_typography_pool *p, litryn_allocator allocator, size_t size)
{
    *p = (litryn_typography_pool){.allocator = allocator,
                                  .size = size,
                                  .slot = POOL_HEAD +
                                          (size + POOL_ALIGN - 1) / POOL_ALIGN * POOL_ALIGN};
}

static void pool_destroy(litryn_typography_pool *p)
{
    for (unsigned char *block = p->block; block;)
    {
        pool_block head;
        memcpy(&head, block, sizeof(head));
        litryn_deallocate(p->allocator, block, POOL_BLOCK_HEAD + head.capacity * p->slot,
                          POOL_ALIGN);
        block = head.previous;
    }
    litryn_deallocate(p->allocator, (void *)p->table, p->table_size * sizeof(*p->table),
                      _Alignof(const void *));
}

static size_t pool_bytes(const litryn_typography_pool *p)
{
    return p->bytes + p->table_size * sizeof(*p->table);
}

/* Equal records hash alike; a record is compared whole, so one whose padding differs is merely
 * not shared. A record of properties is kilobytes and every paragraph's context interns one, so
 * four lanes hash 32 bytes at a time, independent multiplications, then fold. */
static litryn_u64 record_hash(const void *record, size_t size)
{
    const unsigned char *bytes = record;
    const litryn_u64 prime = UINT64_C(0x100000001b3);
    litryn_u64 lane[4] = {UINT64_C(0x9e3779b97f4a7c15) ^ size, UINT64_C(0xc2b2ae3d27d4eb4f),
                          UINT64_C(0x165667b19e3779f9), UINT64_C(0x27d4eb2f165667c5)};
    size_t i = 0;
    for (; i + 32 <= size; i += 32)
    {
        for (size_t k = 0; k < 4; ++k)
        {
            litryn_u64 word;
            memcpy(&word, bytes + i + 8 * k, 8);
            lane[k] = (lane[k] ^ word) * prime;
            lane[k] ^= lane[k] >> 29;
        }
    }
    litryn_u64 h = lane[0];
    for (size_t k = 1; k < 4; ++k)
    {
        h = (h ^ lane[k]) * prime;
        h ^= h >> 29;
    }
    for (; i + 8 <= size; i += 8)
    {
        litryn_u64 word;
        memcpy(&word, bytes + i, 8);
        h = (h ^ word) * UINT64_C(0x100000001b3);
        h ^= h >> 29;
    }
    for (; i < size; ++i)
    {
        h = (h ^ bytes[i]) * UINT64_C(0x100000001b3);
    }
    return h;
}

/* Where `record` stands in a table (NULL: the first empty place its hash probes). */
static size_t table_find(const void *const *table, size_t size, litryn_u64 hash, const void *record)
{
    size_t at = (size_t)hash & (size - 1);
    while (table[at] != record)
    {
        at = (at + 1) & (size - 1);
    }
    return at;
}

/* A table four times the live records, at least 64 places, its removed places dropped. */
static litryn_result pool_rehash(litryn_typography_pool *p)
{
    size_t size = 64;
    while (size < 4 * (p->live + 1))
    {
        if (size > SIZE_MAX / 2 / sizeof(*p->table))
        {
            return LITRYN_ERROR_LIMIT;
        }
        size *= 2;
    }
    const void **table = NULL;
    const litryn_result status = litryn_allocate(p->allocator, size * sizeof(*table),
                                                 _Alignof(const void *), (void **)&table);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < size; ++i)
    {
        table[i] = NULL;
    }
    for (size_t i = 0; i < p->table_size; ++i)
    {
        if (p->table[i] && p->table[i] != &removed_mark)
        {
            table[table_find(table, size, head_of(p->table[i])->hash, NULL)] = p->table[i];
        }
    }
    litryn_deallocate(p->allocator, (void *)p->table, p->table_size * sizeof(*p->table),
                      _Alignof(const void *));
    p->table = table;
    p->table_size = size;
    p->removed = 0;
    return LITRYN_OK;
}

/* The pool's record equal to `record`, with one more context pointing at it: an existing one,
 * else a copy of it. */
static litryn_result pool_intern(litryn_typography_pool *p, const void *record, const void **out)
{
    if (2 * (p->live + p->removed + 1) > p->table_size)
    {
        const litryn_result status = pool_rehash(p);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    const litryn_u64 hash = record_hash(record, p->size);
    size_t at = (size_t)hash & (p->table_size - 1), removed = SIZE_MAX;
    for (; p->table[at]; at = (at + 1) & (p->table_size - 1))
    {
        if (p->table[at] == &removed_mark)
        {
            removed = removed == SIZE_MAX ? at : removed;
        }
        else if (!p->distinct && head_of(p->table[at])->hash == hash &&
                 !memcmp(p->table[at], record, p->size))
        {
            ++head_of(p->table[at])->refs;
            *out = p->table[at];
            return LITRYN_OK;
        }
    }
    unsigned char *made = p->free;
    if (made)
    {
        memcpy(&p->free, made, sizeof(p->free));
    }
    else
    {
        if (!p->block || p->used == p->capacity)
        {
            const size_t capacity = !p->block                                    ? 2
                                    : p->capacity < LITRYN_TYPOGRAPHY_POOL_BLOCK ? 2 * p->capacity
                                                                                 : p->capacity;
            if (capacity > (SIZE_MAX - POOL_BLOCK_HEAD) / p->slot)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            const size_t bytes = POOL_BLOCK_HEAD + capacity * p->slot;
            unsigned char *block = NULL;
            const litryn_result status =
                litryn_allocate(p->allocator, bytes, POOL_ALIGN, (void **)&block);
            if (status != LITRYN_OK)
            {
                return status;
            }
            const pool_block head = {.previous = p->block, .capacity = capacity};
            memcpy(block, &head, sizeof(head));
            p->block = block;
            p->capacity = capacity;
            p->used = 0;
            p->bytes += bytes;
        }
        made = p->block + POOL_BLOCK_HEAD + p->used++ * p->slot + POOL_HEAD;
    }
    memcpy(made, record, p->size);
    *head_of(made) = (pool_head){.hash = hash, .refs = 1};
    if (removed != SIZE_MAX)
    {
        at = removed;
        --p->removed;
    }
    p->table[at] = made;
    ++p->live;
    *out = made;
    return LITRYN_OK;
}

/* One context fewer points at `record` (NULL none): with none left, it is removed. */
static void pool_release(litryn_typography_pool *p, const void *record)
{
    if (record == NULL || --head_of(record)->refs != 0)
    {
        return;
    }
    p->table[table_find(p->table, p->table_size, head_of(record)->hash, record)] = &removed_mark;
    --p->live;
    ++p->removed;
    unsigned char *freed = (unsigned char *)(uintptr_t)record;
    memcpy(freed, &p->free, sizeof(p->free));
    p->free = freed;
}

/* One more context points at `record` (NULL none). */
static void pool_hold(const void *record)
{
    if (record != NULL)
    {
        ++head_of(record)->refs;
    }
}

/* The slot of a store's string table holding the string of `length` bytes at `bytes` with hash
 * `hash`, or the empty slot it would take. */
static size_t string_slot(const litryn_typography_store *s, const unsigned char *bytes,
                          size_t length, litryn_u64 hash)
{
    size_t at = (size_t)hash & (s->string_slots - 1);
    for (; s->strings[at].length; at = (at + 1) & (s->string_slots - 1))
    {
        const litryn_typography_string *t = &s->strings[at];
        if (t->hash == hash && t->length == length &&
            !memcmp((const unsigned char *)s->text.data + t->offset, bytes, length))
        {
            break;
        }
    }
    return at;
}

/* Room in a store's string table for one more string: at most half full. */
static litryn_result string_room(litryn_typography_store *s)
{
    if (s->string_count < s->string_slots / 2)
    {
        return LITRYN_OK;
    }
    const size_t slots = s->string_slots ? s->string_slots * 2 : 16;
    if (slots > SIZE_MAX / sizeof(litryn_typography_string))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_typography_string *table = NULL;
    const litryn_result status = litryn_allocate(
        s->allocator, slots * sizeof(*table), _Alignof(litryn_typography_string), (void **)&table);
    if (status != LITRYN_OK)
    {
        return status;
    }
    memset(table, 0, slots * sizeof(*table));
    for (size_t i = 0; i < s->string_slots; ++i)
    {
        if (s->strings[i].length)
        {
            size_t at = (size_t)s->strings[i].hash & (slots - 1);
            while (table[at].length)
            {
                at = (at + 1) & (slots - 1);
            }
            table[at] = s->strings[i];
        }
    }
    litryn_deallocate(s->allocator, s->strings, s->string_slots * sizeof(*table),
                      _Alignof(litryn_typography_string));
    s->strings = table;
    s->string_slots = slots;
    return LITRYN_OK;
}

/* The string a store's text holds from `start` to its end, interned: an equal string it holds
 * already is that one, the bytes from `start` dropped, else these bytes are a string of its own.
 * An empty string is {0, 0}. */
static litryn_result text_intern(litryn_typography_store *s, size_t start,
                                 litryn_typography_text *out)
{
    const size_t length = s->text.length - start;
    if (!length)
    {
        *out = (litryn_typography_text){0};
        return LITRYN_OK;
    }
    const litryn_result status = string_room(s);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const unsigned char *bytes = (const unsigned char *)s->text.data + start;
    const litryn_u64 hash = record_hash(bytes, length);
    litryn_typography_string *t = &s->strings[string_slot(s, bytes, length, hash)];
    if (t->length)
    {
        s->text.length = start;
    }
    else
    {
        *t = (litryn_typography_string){.offset = start, .length = length, .hash = hash};
        ++s->string_count;
    }
    *out = (litryn_typography_text){.offset = t->offset, .length = t->length};
    return LITRYN_OK;
}

static void plain_paragraph(litryn_publishing_paragraph *out);

/* The store's paragraph record equal to `block`, its style names held again in the store's names
 * (which outlive the graph that named them), so equal names are one pointer, and its padding zero,
 * so the pool compares records as it compares bytes. */
static litryn_result paragraph_intern(litryn_typography_store *store,
                                      const litryn_publishing_paragraph *block, const void **out)
{
    litryn_publishing_paragraph held = *block;
    litryn_result status = LITRYN_OK;
    if (held.drop_cap_style)
    {
        status = litryn_held_names_copy(&store->records->names, held.drop_cap_style,
                                        &held.drop_cap_style);
    }
    if (status == LITRYN_OK && held.first_line_style)
    {
        status = litryn_held_names_copy(&store->records->names, held.first_line_style,
                                        &held.first_line_style);
    }
    plain_paragraph(&held);
    return status == LITRYN_OK ? pool_intern(&store->records->paragraphs, &held, out) : status;
}

/* An expression in Content or a style. The graph supplies shared values; none exists without it. */
litryn_result litryn_typography_evaluate_named(builder *b, litryn_authored_handle value,
                                               litryn_quantity_evaluation *out)
{
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    return litryn_quantity_evaluate_named(b->result->allocator, b->request->source,
                                          b->request->source_id, b->request->authored, value, names,
                                          b->budget, out);
}

litryn_result litryn_typography_whole(builder *b, litryn_authored_handle node,
                                      litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, node, &info));
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(b->request->authored, node, i, &origin));
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = origin;
            return LITRYN_OK;
        }
    }
    return structure_error(b, node);
}

litryn_result litryn_typography_copy_origin(builder *b, litryn_authored_origin origin, void *out)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, origin.length));
    TRY(litryn_authored_result_copy_origin(b->request->authored, &origin, b->request->source_id,
                                           b->request->source, out));
    b->resolution.work.source_bytes += origin.length;
    return LITRYN_OK;
}

litryn_result litryn_typography_name(builder *b, litryn_authored_handle node, char *bytes,
                                     size_t capacity, bool *fits)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->resolution.work.name_queries;
    litryn_authored_name value;
    size_t count;
    TRY(litryn_authored_result_name(b->request->authored, node, &value));
    TRY(litryn_authored_result_name_segment_count(b->request->authored, value, &count));
    *fits = false;
    if (count == 1)
    {
        litryn_authored_origin origin;
        TRY(litryn_authored_result_name_segment(b->request->authored, value, 0, &origin));
        if (origin.length < capacity)
        {
            TRY(litryn_typography_copy_origin(b, origin, bytes));
            bytes[origin.length] = '\0';
            *fits = true;
        }
    }
    return LITRYN_OK;
}

/* A name that may be qualified by a \use, `id` or `house.id`, held whole in the builder's names
 * however long: "" and not fitting for any other count of segments. */
static litryn_result held_name(builder *b, litryn_authored_handle node, const char **out,
                               bool *fits)
{
    litryn_authored_name value;
    size_t count;
    *out = "";
    TRY(litryn_authored_result_name(b->request->authored, node, &value));
    TRY(litryn_authored_result_name_segment_count(b->request->authored, value, &count));
    *fits = count == 1 || count == 2;
    if (!*fits)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->resolution.work.name_queries;
    litryn_authored_origin first;
    litryn_authored_origin last;
    TRY(litryn_authored_result_name_segment(b->request->authored, value, 0, &first));
    TRY(litryn_authored_result_name_segment(b->request->authored, value, count - 1, &last));
    if (count == 2 && first.length > SIZE_MAX - 1 - last.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t length = count == 2 ? first.length + 1 + last.length : first.length;
    if (!length)
    {
        return LITRYN_OK;
    }
    char *at = NULL;
    TRY(litryn_held_text_make(&b->names, length, &at));
    TRY(litryn_typography_copy_origin(b, first, at));
    if (count == 2)
    {
        at[first.length] = '.';
        TRY(litryn_typography_copy_origin(b, last, at + first.length + 1));
    }
    *out = at;
    return LITRYN_OK;
}

/* A one-segment name held whole in the builder's names: not fitting for any other count. */
litryn_result litryn_typography_held_one(builder *b, litryn_authored_handle node, const char **out,
                                         bool *fits)
{
    TRY(held_name(b, node, out, fits));
    *fits = *fits && !strchr(*out, '.');
    return LITRYN_OK;
}

/* A declared name (a style, a value, an artwork) as the document names it, held whole in the
 * builder's names: in a library's artwork a one-segment name is the library's, `lead-in` there
 * `house.lead-in` (LANGUAGE §7). "" and not fitting for a name of no or three segments or more. */
litryn_result litryn_typography_declared_name(builder *b, litryn_authored_handle node,
                                              const char **out, bool *fits)
{
    TRY(held_name(b, node, out, fits));
    if (!*fits || !**out || !b->request->publishing || strchr(*out, '.'))
    {
        return LITRYN_OK;
    }
    litryn_authored_name value;
    litryn_authored_origin at;
    TRY(litryn_authored_result_name(b->request->authored, node, &value));
    TRY(litryn_authored_result_name_segment(b->request->authored, value, 0, &at));
    return litryn_typography_library_qualified(b, at, out);
}

/* A one-segment name written at `at` in a library's artwork, `name`, as `house.name`, held in the
 * builder's names; elsewhere as it is. */
litryn_result litryn_typography_library_qualified(builder *b, litryn_authored_origin at,
                                                  const char **out)
{
    const char *library = litryn_publishing_library_at(b->request->publishing, at);
    if (!library || strchr(*out, '.'))
    {
        return LITRYN_OK;
    }
    const size_t a = strlen(library), n = strlen(*out);
    if (n > SIZE_MAX - 1 - a)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *joined = NULL;
    TRY(litryn_held_text_make(&b->names, a + 1 + n, &joined));
    memcpy(joined, library, a);
    joined[a] = '.';
    memcpy(joined + a + 1, *out, n);
    *out = joined;
    return LITRYN_OK;
}

litryn_result litryn_typography_append_candidate(builder *b, litryn_typography_property property,
                                                 litryn_typography_contribution kind,
                                                 litryn_authored_handle supplier,
                                                 litryn_authored_handle value)
{
    const candidate item = {
        .property = property,
        .rank = kind == LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION ? LITRYN_TYPOGRAPHY_DOCUMENT_DEFAULT
                : kind == LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION  ? LITRYN_TYPOGRAPHY_NAMED_STYLE
                                                                : LITRYN_TYPOGRAPHY_LOCAL_OVERRIDE,
        .kind = kind,
        .supplier = supplier,
        .value = value};
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->candidates, &item, 1));
    ++b->resolution.work.candidates;
    return LITRYN_OK;
}

/* Both source containers supply the same finite property vocabulary. */
/* A text line property's decoration bit and its line. */
static litryn_u32 line_bit(litryn_typography_property property)
{
    return property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE  ? LITRYN_TYPOGRAPHY_UNDERLINE
           : property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ? LITRYN_TYPOGRAPHY_OVERLINE
                                                         : LITRYN_TYPOGRAPHY_STRIKE;
}

static litryn_typography_line *line_of(litryn_typography_values *values,
                                       litryn_typography_property property)
{
    return property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE  ? &values->underline
           : property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ? &values->overline
                                                         : &values->strike;
}

/* A property sets or clears its own line, and leaves the others as inherited; `true` is the
 * face's line in the text's colour. */
static void set_line(staged *context, litryn_typography_property property, bool on)
{
    const litryn_u32 bit = line_bit(property);
    context->values.decoration =
        on ? context->values.decoration | bit : context->values.decoration & ~bit;
    *line_of(&context->values, property) = (litryn_typography_line){0};
}

static litryn_result merge_text_line(builder *b, const candidate *item, staged *context,
                                     const litryn_line_value *written);
static litryn_result gradient_index(builder *b, const litryn_gradient *read, litryn_u32 *out);

/* A gradient's first stop, which previews it: its sRGB and its ink. */
void litryn_typography_first_stop(const litryn_stop_table *stops, const litryn_gradient *g,
                                  litryn_u32 *rgb, litryn_ink *ink)
{
    const litryn_gradient_stop *first = NULL;
    size_t count = 0;
    if (litryn_stop_table_gradient(stops, g->stops, &first, &count) && count)
    {
        *rgb = first->rgb;
        *ink = first->ink;
    }
}

/* `g`'s stops, read in `from`, copied into `out` (initialized here) to be changed and held again in
 * the store's lists (litryn_typography_hold_stops). */
litryn_result litryn_typography_copy_stops(builder *b, const litryn_stop_table *from,
                                           const litryn_gradient *g, litryn_vector *out)
{
    const litryn_gradient_stop *stops = NULL;
    size_t count = 0;
    TRY(litryn_vector_init(out, b->result->allocator, sizeof(litryn_gradient_stop),
                           _Alignof(litryn_gradient_stop)));
    const litryn_result status =
        litryn_stop_table_gradient(from, g->stops, &stops, &count) && count == g->count
            ? litryn_vector_append(out, stops, count)
            : LITRYN_ERROR_INVALID_ARGUMENT;
    if (status != LITRYN_OK)
    {
        litryn_vector_destroy(out);
    }
    return status;
}

/* `stops` (litryn_typography_copy_stops) held in the store's lists as `g`'s, `status` the changes'
 * outcome; `stops` destroyed either way. */
litryn_result litryn_typography_hold_stops(builder *b, litryn_vector *stops, litryn_gradient *g,
                                           litryn_result status)
{
    status = status == LITRYN_OK
                 ? litryn_stop_table_intern_gradient(&b->result->store->records->stop_lists,
                                                     stops->data, stops->length, &g->stops)
                 : status;
    litryn_vector_destroy(stops);
    return status;
}

/* `underline:`, `overline:` or `strike:` written as a line (LANGUAGE §5, §6): a paint, a line's
 * name or a record of its paint, width, offset, dash and (an underline's or an overline's) skip,
 * merging by part with the line it overrides, or with the face's line in the text's colour where
 * none is drawn. */
static litryn_result resolve_text_line(builder *b, const candidate *item, staged *context)
{
    enum
    {
        TEXT_LINE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_OFFSET | LITRYN_LINE_DASH |
            LITRYN_LINE_SKIP
    };

    /* A strike is never cut, so it takes no `skip`. */
    const unsigned accepted = line_bit(item->property) == LITRYN_TYPOGRAPHY_STRIKE
                                  ? (unsigned)TEXT_LINE & ~(unsigned)LITRYN_LINE_SKIP
                                  : (unsigned)TEXT_LINE;

    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_line_value line;
    litryn_line_evaluation e;
    TRY(litryn_line_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                             b->request->authored, item->value, accepted,
                             names ? &scope.lines : NULL, names, b->budget,
                             &b->result->store->records->stop_lists, &line, &e));
    if (e.outcome != LITRYN_LINE_EVALUATED && e.outcome != LITRYN_LINE_NOT_LINE)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.at, item->property);
    }
    if (e.named &&
        ((line.written & ~accepted) || ((line.written & LITRYN_LINE_PAINT) && !line.painted)))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item->value, item->property);
    }
    const litryn_authored_handle paint =
        e.outcome == LITRYN_LINE_NOT_LINE ? item->value : e.values[0];
    if (litryn_authored_handle_is_valid(paint))
    {
        /* A colour or a gradient (LANGUAGE §5), the gradient spanning the text's frame as
         * gradient text's does. */
        litryn_gradient read = {0};
        litryn_color_evaluation col = {0};
        TRY(litryn_gradient_evaluate(
            b->result->allocator, b->request->source, b->request->source_id, b->request->authored,
            paint, names ? &scope.gradients : NULL, names ? &scope.colors : NULL, names, b->budget,
            &b->result->store->records->stop_lists, &read, &col));
        if (col.outcome != LITRYN_COLOR_INVALID &&
            !(col.outcome == LITRYN_COLOR_EVALUATED && read.count))
        {
            read = (litryn_gradient){0};
            TRY(litryn_color_evaluate(b->result->allocator, b->request->source,
                                      b->request->source_id, b->request->authored, paint,
                                      names ? &scope.colors : NULL, names, b->budget, &col));
        }
        if (col.outcome != LITRYN_COLOR_EVALUATED)
        {
            return refuse(b,
                          col.outcome == LITRYN_COLOR_INVALID
                              ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                              : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                          col.outcome == LITRYN_COLOR_INVALID ? col.at : paint, item->property);
        }
        line.written |= LITRYN_LINE_PAINT;
        line.rgb = col.rgb;
        line.ink = col.ink;
        line.gradient = read;
    }
    return merge_text_line(b, item, context, &line);
}

/* A text line's written parts over the line it overrides (resolve_text_line), its paint resolved:
 * `rgb` and `ink` where `written` holds its paint. */
static litryn_result merge_text_line(builder *b, const candidate *item, staged *context,
                                     const litryn_line_value *written)
{
    const litryn_line_value line = *written;
    const litryn_u32 bit = line_bit(item->property);
    litryn_typography_line next = (context->values.decoration & bit)
                                      ? *line_of(&context->values, item->property)
                                      : (litryn_typography_line){0};
    if (line.written & LITRYN_LINE_PAINT)
    {
        next.color = LITRYN_TYPOGRAPHY_COLOR_SET | line.rgb;
        next.ink = line.ink;
        next.gradient = 0;
        if (line.gradient.count)
        {
            /* Its first stop previews it, never the built-in black's overprint. */
            TRY(gradient_index(b, &line.gradient, &next.gradient));
            next.ink.flags = (unsigned char)(next.ink.flags & ~LITRYN_INK_BLACK);
        }
    }
    if (line.written & LITRYN_LINE_WIDTH)
    {
        next.width = line.width;
        next.set |= LITRYN_TYPOGRAPHY_LINE_WIDTH;
    }
    if (line.written & LITRYN_LINE_OFFSET)
    {
        next.offset = line.offset;
        next.set |= LITRYN_TYPOGRAPHY_LINE_OFFSET;
    }
    if (line.written & LITRYN_LINE_DASH)
    {
        /* `dash: []` is solid. */
        next.dash_count = line.dash_count;
        next.dash = line.dash;
        next.set = line.dash_count ? next.set | LITRYN_TYPOGRAPHY_LINE_DASH
                                   : next.set & ~(unsigned)LITRYN_TYPOGRAPHY_LINE_DASH;
    }
    if (line.written & LITRYN_LINE_SKIP)
    {
        next.set = line.skip ? next.set & ~(unsigned)LITRYN_TYPOGRAPHY_LINE_WHOLE
                             : next.set | LITRYN_TYPOGRAPHY_LINE_WHOLE;
    }
    context->values.decoration |= bit;
    *line_of(&context->values, item->property) = next;
    return LITRYN_OK;
}

/* The typography property of a presentation property; PROPERTY_COUNT for none. */
litryn_typography_property litryn_typography_typography_property(litryn_presentation_property id)
{
    static const litryn_typography_property properties[] = {
        LITRYN_TYPOGRAPHY_FONT_FAMILY,
        LITRYN_TYPOGRAPHY_FONT_SIZE,
        LITRYN_TYPOGRAPHY_LANGUAGE,
        LITRYN_TYPOGRAPHY_FONT_WEIGHT,
        LITRYN_TYPOGRAPHY_FONT_STYLE,
        LITRYN_TYPOGRAPHY_UNDERLINE_LINE,
        LITRYN_TYPOGRAPHY_OVERLINE_LINE,
        LITRYN_TYPOGRAPHY_TEXT_COLOR,
        LITRYN_TYPOGRAPHY_CAPS,
        LITRYN_TYPOGRAPHY_FIGURES,
        LITRYN_TYPOGRAPHY_FIGURE_SPACING,
        LITRYN_TYPOGRAPHY_LIGATURES,
        LITRYN_TYPOGRAPHY_DISCRETIONARY_LIGATURES,
        LITRYN_TYPOGRAPHY_KERNING,
        LITRYN_TYPOGRAPHY_FRACTIONS,
        LITRYN_TYPOGRAPHY_ORDINALS,
        LITRYN_TYPOGRAPHY_SWASH,
        LITRYN_TYPOGRAPHY_STYLISTIC_SETS,
        LITRYN_TYPOGRAPHY_TRACKING,
        LITRYN_TYPOGRAPHY_MATH_FONT,
        LITRYN_TYPOGRAPHY_STRIKE_LINE,
        LITRYN_TYPOGRAPHY_OVERPRINT,
        LITRYN_TYPOGRAPHY_TEXT_STROKE,
        LITRYN_TYPOGRAPHY_BASELINE_SHIFT,
        LITRYN_TYPOGRAPHY_HORIZONTAL_SCALE,
        LITRYN_TYPOGRAPHY_VERTICAL_SCALE,
        LITRYN_TYPOGRAPHY_SLANT,
        LITRYN_TYPOGRAPHY_FONT_WIDTH,
        LITRYN_TYPOGRAPHY_FEATURES};
    _Static_assert(sizeof(properties) / sizeof(*properties) == LITRYN_PRESENTATION_PROPERTY_COUNT,
                   "one typography property per presentation property");
    return (size_t)id < sizeof(properties) / sizeof(*properties) ? properties[id]
                                                                 : LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
}

litryn_result litryn_typography_collect_property(builder *b, litryn_authored_entry entry,
                                                 litryn_authored_entry_kind role,
                                                 litryn_typography_contribution kind)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->resolution.work.property_bindings;
    char spelling[32] = {0}; /* `discretionary-ligatures`, the longest name, fits. */
    bool fits = false;
    litryn_authored_node_info binding;
    TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
    if (entry.kind != role || binding.kind != LITRYN_AUTHORED_BINDING || binding.entry_count != 1 ||
        binding.child_count != 0 || binding.reference_count != 0)
    {
        return structure_error(b, entry.target);
    }
    TRY(litryn_typography_name(b, entry.target, spelling, sizeof(spelling), &fits));
    litryn_typography_property property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    if (fits)
    {
        property = litryn_typography_typography_property(
            litryn_presentation_property_name((const unsigned char *)spelling, strlen(spelling)));
    }
    if (property == LITRYN_TYPOGRAPHY_PROPERTY_COUNT)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target, property);
    }
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
    if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE)
    {
        return structure_error(b, entry.target);
    }
    TRY(litryn_typography_append_candidate(b, property, kind, entry.target, value.target));
    return LITRYN_OK;
}

bool litryn_typography_box_refused(const builder *b)
{
    return b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED;
}

static litryn_result box_none(builder *b, litryn_authored_handle h, bool *none)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    *none = false;
    if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(b->request->authored, h, &sentinel));
        *none = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
    }
    return LITRYN_OK;
}

static void merge_text_stroke(staged *context, const litryn_line_value *written);

/* `text-stroke:` (LANGUAGE §5, §6): `none`, a paint, a line's name or a record of its paint,
 * width and join, merging by part with the stroke it overrides; a paint left out is the text's
 * colour and a width left out 1pt. */
static litryn_result resolve_text_stroke(builder *b, const candidate *item, staged *context)
{
    enum
    {
        TEXT_STROKE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_JOIN
    };

    bool none = false;
    TRY(box_none(b, item->value, &none));
    if (none)
    {
        context->values.stroked = false;
        context->values.text_stroke = (litryn_typography_line){0};
        return LITRYN_OK;
    }
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_line_value line;
    litryn_line_evaluation e;
    TRY(litryn_line_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                             b->request->authored, item->value, TEXT_STROKE,
                             names ? &scope.lines : NULL, names, b->budget,
                             &b->result->store->records->stop_lists, &line, &e));
    if (e.outcome != LITRYN_LINE_EVALUATED && e.outcome != LITRYN_LINE_NOT_LINE)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.at, item->property);
    }
    if (e.named && ((line.written & ~(unsigned)TEXT_STROKE) ||
                    ((line.written & LITRYN_LINE_PAINT) && !line.painted) || line.gradient.count))
    {
        /* A text-stroke has one colour: a line painting a gradient is out of range. */
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item->value, item->property);
    }
    const litryn_authored_handle paint =
        e.outcome == LITRYN_LINE_NOT_LINE ? item->value : e.values[0];
    if (litryn_authored_handle_is_valid(paint))
    {
        litryn_color_evaluation col;
        TRY(litryn_color_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                  b->request->authored, paint, names ? &scope.colors : NULL, names,
                                  b->budget, &col));
        if (col.outcome != LITRYN_COLOR_EVALUATED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                          col.outcome == LITRYN_COLOR_INVALID ? col.at : paint, item->property);
        }
        line.written |= LITRYN_LINE_PAINT;
        line.rgb = col.rgb;
        line.ink = col.ink;
    }
    merge_text_stroke(context, &line);
    return LITRYN_OK;
}

/* A text stroke's written parts over the stroke it overrides (resolve_text_stroke), its paint
 * resolved: `rgb` and `ink` where `written` holds its paint. A library's style's arrives so. */
static void merge_text_stroke(staged *context, const litryn_line_value *written)
{
    const litryn_line_value line = *written;
    litryn_typography_line next =
        context->values.stroked ? context->values.text_stroke : (litryn_typography_line){0};
    if (line.written & LITRYN_LINE_PAINT)
    {
        next.color = LITRYN_TYPOGRAPHY_COLOR_SET | line.rgb;
        next.ink = line.ink;
    }
    if (line.written & LITRYN_LINE_WIDTH)
    {
        next.width = line.width;
        next.set |= LITRYN_TYPOGRAPHY_LINE_WIDTH;
    }
    if (line.written & LITRYN_LINE_JOIN)
    {
        next.join = line.join;
        next.set |= LITRYN_TYPOGRAPHY_LINE_JOIN;
    }
    context->values.stroked = true;
    context->values.text_stroke = next;
}

void litryn_typography_printed(const litryn_typography_values *values, litryn_u32 *color,
                               litryn_ink *ink)
{
    const unsigned char o = values->overprint;
    *color = values->color;
    *ink = values->ink;
    if (o == LITRYN_TYPOGRAPHY_OVERPRINT_UNSET)
    {
        return;
    }
    if (!*color)
    {
        *color = LITRYN_TYPOGRAPHY_COLOR_SET;
        *ink = (litryn_ink){.space = LITRYN_INK_CMYK,
                            .flags = LITRYN_INK_BLACK,
                            .value = {0, 0, 0, LITRYN_INK_ONE}};
    }
    ink->flags |= o == LITRYN_TYPOGRAPHY_OVERPRINT_FILL || o == LITRYN_TYPOGRAPHY_OVERPRINT_BOTH
                      ? LITRYN_INK_OVERPRINT
                      : LITRYN_INK_KNOCKOUT;
}

bool litryn_typography_stroke_printed(const litryn_typography_values *values, litryn_u32 *color,
                                      litryn_ink *ink)
{
    *color = 0;
    *ink = (litryn_ink){0};
    if (!values->stroked)
    {
        return false;
    }
    *color = values->text_stroke.color ? values->text_stroke.color : values->color;
    *ink = values->text_stroke.color ? values->text_stroke.ink : values->ink;
    if (!*color)
    {
        /* The built-in black by name, so how it prints has a colour to travel with. */
        *color = LITRYN_TYPOGRAPHY_COLOR_SET;
        *ink = (litryn_ink){.space = LITRYN_INK_CMYK,
                            .flags = LITRYN_INK_BLACK,
                            .value = {0, 0, 0, LITRYN_INK_ONE}};
    }
    const unsigned char o = values->overprint;
    ink->flags &= (unsigned char)~(LITRYN_INK_OVERPRINT | LITRYN_INK_KNOCKOUT);
    ink->flags |= o == LITRYN_TYPOGRAPHY_OVERPRINT_STROKE || o == LITRYN_TYPOGRAPHY_OVERPRINT_BOTH
                      ? LITRYN_INK_OVERPRINT
                      : LITRYN_INK_KNOCKOUT;
    return true;
}

/* A paint: a colour, a tint, `none` (*painted false) or a gradient (LANGUAGE §5), a fill's or a
 * line's alike. */
litryn_result litryn_typography_box_paint(builder *b, litryn_authored_handle h, bool *painted,
                                          unsigned rgb[3], litryn_ink *ink,
                                          litryn_gradient *gradient)
{
    bool none;
    TRY(box_none(b, h, &none));
    *painted = !none;
    if (none)
    {
        return LITRYN_OK;
    }
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_gradient read = {0};
    litryn_color_evaluation col = {0};
    TRY(litryn_gradient_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                 b->request->authored, h, names ? &scope.gradients : NULL,
                                 names ? &scope.colors : NULL, names, b->budget,
                                 &b->result->store->records->stop_lists, &read, &col));
    if (col.outcome == LITRYN_COLOR_INVALID)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, col.at,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (col.outcome == LITRYN_COLOR_EVALUATED)
    {
        *gradient = read;
    }
    else
    {
        TRY(litryn_color_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                  b->request->authored, h, names ? &scope.colors : NULL, names,
                                  b->budget, &col));
        if (col.outcome != LITRYN_COLOR_EVALUATED)
        {
            return refuse(
                b,
                col.outcome == LITRYN_COLOR_INVALID ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                                                    : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                col.outcome == LITRYN_COLOR_INVALID ? col.at : h, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    for (size_t i = 0; i < 3; ++i)
    {
        rgb[i] = (col.rgb >> (16 - 8 * i)) & 0xffu;
    }
    *ink = col.ink;
    return LITRYN_OK;
}

/* A length of the box: absolute, zero or more (positive when `positive`). */
litryn_result litryn_typography_box_length(builder *b, litryn_authored_handle h, bool positive,
                                           litryn_quantity_length *out)
{
    litryn_quantity_evaluation e;
    TRY(litryn_typography_evaluate_named(b, h, &e));
    if (e.outcome != LITRYN_QUANTITY_EVALUATED || e.value.kind != LITRYN_QUANTITY_LENGTH)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (e.value.as.length.absolute.negative || e.value.as.length.em.numerator ||
        (positive && !e.value.as.length.absolute.numerator))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = e.value.as.length;
    return LITRYN_OK;
}

/* The document's style, the root of text inheritance: the `\\document` call's own text properties,
 * then the chain its `style:` names, are the document defaults, a library's included. */
static bool root_style(builder *b, litryn_authored_handle child);

/* The single binding value of `key`, or null. Unknown keys refuse: the closed
 * option names are given by the caller as a NULL-terminated list. */
/* Whether artwork owner `artwork` of the graph declares an input named `key`. */
litryn_result litryn_typography_artwork_input(builder *b, size_t artwork, const char *key,
                                              bool *out)
{
    *out = false;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    for (size_t k = 0; k < view.input_count && !*out; ++k)
    {
        *out = view.inputs[k].owner == artwork && !strcmp(view.inputs[k].id, key);
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_native_options(builder *b, litryn_authored_handle node, shape *out,
                                               const char *const *keys,
                                               litryn_authored_handle *values, bool body)
{
    const litryn_authored_node_info info = out->info;
    size_t count = 0;
    /* `id`, `target`, `of` and `file` are subjects (LANGUAGE §2): the first argument gives one
     * without its name, as in `\\figure(wall, …)`, `\\link(method)`, `\\contents(\\heading)`
     * and `\\image("wall.png", …)`, and its name is no option. */
    size_t subject = SIZE_MAX;
    while (keys[count])
    {
        if (!strcmp(keys[count], "id") || !strcmp(keys[count], "target") ||
            !strcmp(keys[count], "of") || !strcmp(keys[count], "file"))
        {
            subject = count;
        }
        values[count++] = litryn_authored_handle_null();
    }
    size_t arguments = 0;
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (litryn_publishing_omits(b->request->publishing, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (!body || out->body_entry != LITRYN_TYPOGRAPHY_NONE)
            {
                return structure_error(b, entry.target);
            }
            out->body_entry = i;
            out->body = entry.target;
            continue;
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        const bool positional = entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                                argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT &&
                                arguments == 0 && subject != SIZE_MAX;
        ++arguments;
        if ((entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
             argument.kind != LITRYN_AUTHORED_BINDING) &&
            !positional)
        {
            return structure_error(b, entry.target);
        }
        if (own_issue(argument) || argument.entry_count != 1)
        {
            return structure_error(b, entry.target);
        }
        char key[32] = {0};
        bool fits = false;
        size_t field = subject;
        if (!positional)
        {
            TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
            field = 0;
            /* A key spelled "=name" is that option by name only, never a subject. */
            while (field < count && (!fits || field == subject ||
                                     strcmp(key, keys[field] + (keys[field][0] == '='))))
            {
                ++field;
            }
        }
        if (field == count && fits && litryn_typography_own_property(out, node, key))
        {
            continue; /* A property written on the element (litryn_typography_collect_for_id reads
                         it). */
        }
        if (field == count && fits && b->inputs_of)
        {
            /* An input of the artwork this use places, which the graph reads (text_uses). */
            bool input = false;
            TRY(litryn_typography_artwork_input(b, b->inputs_of - 1, key, &input));
            if (input)
            {
                continue;
            }
        }
        if (field == count)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (litryn_authored_handle_is_valid(values[field]))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE)
        {
            return structure_error(b, entry.target);
        }
        values[field] = value.target;
    }
    if (body && out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    if (body)
    {
        litryn_authored_node_info content;
        TRY(litryn_authored_result_node(b->request->authored, out->body, &content));
        if (content.kind != LITRYN_AUTHORED_CONTENT || content.entry_count != 0 ||
            content.reference_count != 0 || own_issue(content))
        {
            return structure_error(b, out->body);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_value_kind(builder *b, litryn_authored_handle value,
                                           litryn_authored_kind expected)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    if (v.kind != expected || own_issue(v))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

/* A Symbol naming an element, style or kind, held whole in the builder's names: "" when
 * refused. */
litryn_result litryn_typography_value_symbol(builder *b, litryn_authored_handle value,
                                             const char **id)
{
    *id = "";
    TRY(litryn_typography_value_kind(b, value, LITRYN_AUTHORED_SYMBOL));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool fits = false;
    TRY(held_name(b, value, id, &fits));
    return fits ? LITRYN_OK
                : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                         LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* One of a closed set of words, `numbered` or `title`: never qualified by a library, since it
 * names no declaration. */
litryn_result litryn_typography_value_word(builder *b, litryn_authored_handle value,
                                           char word[WORD_BYTES])
{
    TRY(litryn_typography_value_kind(b, value, LITRYN_AUTHORED_SYMBOL));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool fits = false;
    TRY(litryn_typography_name(b, value, word, WORD_BYTES, &fits));
    return fits ? LITRYN_OK
                : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                         LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* A list body holds only \\item children and layout whitespace. */
litryn_result litryn_typography_only_children(builder *b, litryn_authored_handle body,
                                              litryn_authored_core_form core)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
        if (litryn_publishing_omits(b->request->publishing, child))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            TRY(litryn_typography_only_children(b, child, core));
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_TEXT)
        {
            /* Only layout whitespace may separate the children. */
            bool blank;
            TRY(litryn_typography_table_blank(b, child, &blank));
            if (!blank)
            {
                return structure_error(b, child);
            }
            continue;
        }
        litryn_authored_construct_info construct = {0};
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
        }
        if (child_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || construct.core_form != core)
        {
            return structure_error(b, child);
        }
    }
    return LITRYN_OK;
}

/* The `key: value` binding written among `node`'s options, or null. */
litryn_result litryn_typography_written_binding(builder *b, litryn_authored_handle node,
                                                const char *key, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, node, &info));
    for (size_t i = 0; i < info.entry_count && !litryn_authored_handle_is_valid(*out); ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            argument.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        char spelled[32] = {0};
        bool fits = false;
        TRY(litryn_typography_name(b, entry.target, spelled, sizeof(spelled), &fits));
        *out = fits && !strcmp(spelled, key) ? entry.target : *out;
    }
    return LITRYN_OK;
}

/* The value of the option `key` written on `node`, or null. */
litryn_result litryn_typography_written_value(builder *b, litryn_authored_handle node,
                                              const char *key, litryn_authored_handle *out)
{
    TRY(litryn_typography_written_binding(b, node, key, out));
    if (!litryn_authored_handle_is_valid(*out))
    {
        return LITRYN_OK;
    }
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(b->request->authored, *out, 0, &value));
    *out = value.kind == LITRYN_AUTHORED_ENTRY_VALUE ? value.target : *out;
    return LITRYN_OK;
}

/* An anchored object (LANGUAGE §5): a \\group placed as a figure's picture is, a bare \\image or
 * an artwork's use, at its written or natural size, by its anchor: on its own lines (`above`), at
 * its column's top or bottom, in a margin, or in its line (no anchor, or `inline`); a drawn shape
 * or a visual command's call likewise, at its natural size. */
litryn_result litryn_typography_anchored_object(builder *b, litryn_authored_handle node,
                                                bool placed_use, shape *out)
{
    char spelling[8] = {0};
    bool fits = placed_use;
    bool drawn = false;
    if (!placed_use)
    {
        TRY(litryn_typography_name(b, node, spelling, sizeof(spelling), &fits));
        TRY(litryn_typography_drawn_shape(b, node, &drawn));
    }
    if (!drawn &&
        (!fits || (!placed_use && strcmp(spelling, "group") && strcmp(spelling, "image"))))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_SIZE, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    TRY(litryn_typography_collect_figure_visual(b, node, out, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED || !out->inline_object)
    {
        out->figure = b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
        out->object_place |= LITRYN_TYPOGRAPHY_OBJECT_ANCHORED;
        return LITRYN_OK;
    }
    /* In its line (`inline`), in any text: a heading's, a caption's or a note's too, whose
     * titles read its words alone (contents, running heads, bookmarks), and a table's
     * header and footer rows, repeated with their lines after each break. */
    return LITRYN_OK;
}

/* Collection reads structure/names only: no property decoding, winner selection,
 * inherited-size evaluation, editing profile, or font resources. */
/* Whether a candidate collected for this node sets property p. */
static bool sets(const builder *b, litryn_typography_property p)
{
    const candidate *items = b->candidates.data;
    for (size_t i = 0; i < b->candidates.length; ++i)
    {
        if (items[i].property == p)
        {
            return true;
        }
    }
    return false;
}

/* \\emph's and \\strong's look (LANGUAGE §6 "Built-in looks"): their `for:` styles, then the
 * native look (`italic: toggle`, `font-weight: 700`) where those leave its one property unset, a
 * built-in style below every declared one. */
static litryn_result native_look(builder *b, const char *command, litryn_typography_property p,
                                 litryn_typography_contribution k, litryn_authored_handle node)
{
    TRY(litryn_typography_collect_for(b, command, 0, "", node, litryn_authored_handle_null(), NULL,
                                      NULL, NULL));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED || sets(b, p))
    {
        return LITRYN_OK;
    }
    return litryn_typography_append_candidate(b, p, k, node, node);
}

static litryn_result collect(builder *b, litryn_authored_handle node, shape *out)
{
    *out = (shape){.body_entry = LITRYN_TYPOGRAPHY_NONE,
                   .body = litryn_authored_handle_null(),
                   .local_composition = litryn_authored_handle_null(),
                   .own_style = litryn_authored_handle_null(),
                   .label_value = litryn_authored_handle_null()};
    litryn_vector_clear(&b->candidates);
    TRY(litryn_authored_result_node(b->request->authored, node, &out->info));
    ++b->resolution.work.nodes;
    const litryn_authored_node_info info = out->info;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(b->request->authored, node, &construct));
        bool placed_use = false; /* A use of an artwork written in text, not in a figure. */
        if (construct.core_form == LITRYN_AUTHORED_CORE_HEADING && construct.complete &&
            info.child_count == 0 && info.reference_count == 0)
        {
            return litryn_typography_collect_heading(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_NONE && b->request->publishing)
        {
            /* `\\body` in an artwork frame's text (LANGUAGE §3): a scope that changes
             * nothing, whose body is the use's (nothing for a use without one). */
            bool text_body = false;
            litryn_authored_handle use_body;
            TRY(litryn_publishing_text_body(b->request->publishing, b->request->source,
                                            b->request->source_id, b->request->authored,
                                            b->request->story, node, &text_body, &use_body));
            if (text_body)
            {
                out->style = litryn_authored_handle_is_valid(use_body);
                out->body = use_body;
                return LITRYN_OK;
            }
            /* A string input's name there (LANGUAGE §3): its use's string, shown as text. */
            bool text_input = false;
            const char *given = NULL;
            TRY(litryn_publishing_text_input(b->request->publishing, b->request->source,
                                             b->request->source_id, b->request->authored,
                                             b->request->story, node, &text_input, &given));
            if (text_input)
            {
                out->leaf = true;
                return litryn_typography_generated_text(b, out, given, "");
            }
            bool shown = false;
            TRY(litryn_typography_collect_shared_text(b, node, &construct, out, &shown));
            if (shown)
            {
                return LITRYN_OK;
            }
            /* A use of an artwork written directly in a figure's body is its picture, which the
             * figure reads; anywhere else in text it is an object in its line (below). */
            TRY(litryn_typography_artwork_use(b, node, &placed_use));
            if (placed_use)
            {
                bool figured = false;
                for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE && !figured;)
                {
                    const litryn_typography_context *c =
                        &((const litryn_typography_context *)b->result->store->contexts.data)[at];
                    litryn_authored_node_info scope_node = {0};
                    if (litryn_authored_handle_is_valid(c->owner))
                    {
                        TRY(litryn_authored_result_node(b->request->authored, c->owner,
                                                        &scope_node));
                    }
                    if (scope_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                    {
                        litryn_authored_construct_info scope;
                        TRY(litryn_authored_result_construct(b->request->authored, c->owner,
                                                             &scope));
                        figured = scope.core_form == LITRYN_AUTHORED_CORE_FIGURE;
                        break;
                    }
                    at = c->parent;
                }
                if (figured)
                {
                    out->figure_visual = true;
                    return LITRYN_OK;
                }
            }
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL)
        {
            /* Read by its figure, which places the object; nothing of its own to lay out. */
            out->figure_visual = true;
            return LITRYN_OK;
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED || placed_use)
        {
            return litryn_typography_anchored_object(b, node, placed_use, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_NOTE ||
            construct.core_form == LITRYN_AUTHORED_CORE_ENDNOTES)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return construct.core_form == LITRYN_AUTHORED_CORE_NOTE
                       ? litryn_typography_collect_note(b, node, out)
                       : litryn_typography_collect_endnotes(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_CONTENTS)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return litryn_typography_collect_contents(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_BREAK)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return litryn_typography_collect_break(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_TABLE ||
            construct.core_form == LITRYN_AUTHORED_CORE_ROW ||
            construct.core_form == LITRYN_AUTHORED_CORE_CELL)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return construct.core_form == LITRYN_AUTHORED_CORE_TABLE
                       ? litryn_typography_collect_table(b, node, out)
                   : construct.core_form == LITRYN_AUTHORED_CORE_ROW
                       ? litryn_typography_collect_row(b, node, out)
                       : litryn_typography_collect_cell(b, node, out);
        }
        if ((construct.core_form >= LITRYN_AUTHORED_CORE_LINK &&
             construct.core_form <= LITRYN_AUTHORED_CORE_CAPTION) ||
            construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT ||
            construct.core_form == LITRYN_AUTHORED_CORE_TODAY)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            switch (construct.core_form)
            {
                case LITRYN_AUTHORED_CORE_LINK:
                    return litryn_typography_collect_link(b, node, out);
                case LITRYN_AUTHORED_CORE_REF:
                    return litryn_typography_reference_shape(b, node, out);
                case LITRYN_AUTHORED_CORE_PAGE_NUMBER:
                    return litryn_typography_collect_page_number(b, node, false, out);
                case LITRYN_AUTHORED_CORE_PAGE_COUNT:
                    return litryn_typography_collect_page_number(b, node, true, out);
                case LITRYN_AUTHORED_CORE_TODAY:
                    return litryn_typography_collect_today(b, node, out);
                case LITRYN_AUTHORED_CORE_LIST:
                    return litryn_typography_collect_list(b, node, out);
                case LITRYN_AUTHORED_CORE_ITEM:
                    return litryn_typography_collect_item(b, node, out);
                case LITRYN_AUTHORED_CORE_FIGURE:
                    return litryn_typography_collect_figure(b, node, out);
                default:
                    return litryn_typography_collect_caption(b, node, out);
            }
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_EQUATION && construct.complete &&
            info.child_count == 0 && info.reference_count == 0 && !own_issue(info))
        {
            return litryn_typography_collect_equation(b, node, out);
        }
        if ((construct.core_form == LITRYN_AUTHORED_CORE_CODE ||
             construct.core_form == LITRYN_AUTHORED_CORE_LISTING) &&
            construct.complete && info.child_count == 0 && info.reference_count == 0 &&
            !own_issue(info))
        {
            return litryn_typography_collect_literal_command(
                b, node, out, construct.core_form == LITRYN_AUTHORED_CORE_LISTING);
        }
        const bool block = construct.core_form == LITRYN_AUTHORED_CORE_BLOCK;
        if ((construct.core_form != LITRYN_AUTHORED_CORE_STYLE && !block) || !construct.complete ||
            info.child_count != 0 || info.reference_count != 0)
        {
            return structure_error(b, node);
        }
        char spelling[16] = {0};
        bool fits = false;
        TRY(litryn_typography_name(b, node, spelling, sizeof(spelling), &fits));
        if (fits && !block && !strcmp(spelling, "color"))
        {
            return litryn_typography_collect_color(b, node, out);
        }
        if (fits && !block && !strcmp(spelling, "nobreak"))
        {
            return litryn_typography_collect_nobreak(b, node, out);
        }
        if (fits && block && !strcmp(spelling, "quote"))
        {
            return litryn_typography_collect_quote(b, node, out);
        }
        if (fits && block && (!strcmp(spelling, "title") || !strcmp(spelling, "author")))
        {
            return litryn_typography_collect_title(b, node, spelling[0] == 'a', out);
        }
        if (!fits || strcmp(spelling, block ? "block" : "format") != 0)
        {
            return structure_error(b, node);
        }
        out->style = true;
        out->paragraph = out->container = block;
        bool named = false;
        bool own_paragraph_written = false;
        unsigned own_box = 0;
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
            if (litryn_publishing_omits(b->request->publishing, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
                {
                    return structure_error(b, node);
                }
                out->body_entry = i;
                out->body = entry.target;
                continue;
            }
            litryn_authored_node_info argument;
            TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
            if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
            {
                /* The subject: the named style this scope applies, written first. */
                if (named || i != 0)
                {
                    return structure_error(b, entry.target);
                }
                named = true;
                TRY(litryn_typography_collect_named(
                    b, entry.target, out->paragraph ? &out->paragraph_defaults : NULL,
                    out->paragraph ? &out->paragraph_composition : NULL,
                    out->paragraph ? &out->paragraph_style : NULL));
                continue;
            }
            if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                argument.kind != LITRYN_AUTHORED_BINDING)
            {
                return structure_error(b, entry.target);
            }
            char key[24] = {0};
            bool key_fits = false;
            TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &key_fits));
            const litryn_property_class kind =
                key_fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                         : LITRYN_PROPERTY_UNKNOWN;
            if (kind == LITRYN_PROPERTY_BOX && block)
            {
                /* The paragraph box is a \\block's own option (LANGUAGE §3, §6). */
                size_t k = 0;
                while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, k), key))
                {
                    ++k;
                }
                litryn_authored_entry value;
                TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
                if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || (own_box & (1u << k)))
                {
                    return structure_error(b, entry.target);
                }
                own_box |= 1u << k;
                TRY(litryn_typography_box_own(b, out, (unsigned)k, value.target));
                continue;
            }
            if (kind == LITRYN_PROPERTY_COUNTER || kind == LITRYN_PROPERTY_BOX ||
                ((kind == LITRYN_PROPERTY_PARAGRAPH || kind == LITRYN_PROPERTY_COMPOSITION) &&
                 !block))
            {
                /* Paragraph and composition properties belong to the structural \\block. */
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (kind == LITRYN_PROPERTY_PARAGRAPH)
            {
                /* Read by the graph as a style's are, applied over the block's style below. */
                own_paragraph_written = true;
                continue;
            }
            if (kind == LITRYN_PROPERTY_COMPOSITION)
            {
                /* A block's composition is its own flat options: the scope's call,
                 * read for its composition-class bindings. */
                out->local_composition = node;
            }
            else
            {
                TRY(litryn_typography_collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                                       LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION));
            }
        }
        litryn_publishing_paragraph written;
        if (own_paragraph_written &&
            !litryn_publishing_element_paragraph(b->request->publishing, node, &written))
        {
            return structure_error(b, node);
        }
        for (unsigned field = 0;
             own_paragraph_written && field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
        {
            /* The block's own paragraph properties over its style's (LANGUAGE §6 step 1). */
            if (written.specified & (1u << field))
            {
                litryn_typography_paragraph_field(&out->paragraph_defaults, &written, field);
            }
        }
        if (litryn_authored_handle_is_valid(out->local_composition))
        {
            if (!b->request->publishing)
            {
                return structure_error(b, node);
            }
            litryn_composition_resolution resolved;
            TRY(litryn_typography_scope_composition(
                b, out->paragraph_style && out->paragraph_style[0] ? out->paragraph_style : NULL,
                out->local_composition, &resolved));
            if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            out->paragraph_composition = resolved.spec;
        }
        if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
        {
            return structure_error(b, node);
        }
        litryn_authored_node_info body;
        TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
        if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
            body.reference_count != 0 || own_issue(body))
        {
            return structure_error(b, out->body);
        }
        /* Its `indent-after` (LANGUAGE §4): its own over its style's, as its paragraph's are. */
        if (block)
        {
            TRY(litryn_typography_indent_after_value(b, node));
        }
        const unsigned after = 1u << LITRYN_PUBLISHING_INDENT_AFTER;
        out->takes_indent_after = block;
        out->indent_after_set = block && (out->paragraph_defaults.specified & after);
        out->indent_after = out->paragraph_defaults.indent_after;
        /* Duplicate contributions are diagnosed by selection before own issues. */
        return LITRYN_OK;
    }
    if (own_issue(info) || info.entry_count != 0 || info.reference_count != 0)
    {
        return structure_error(b, node);
    }
    switch (info.kind)
    {
        case LITRYN_AUTHORED_PARAGRAPH_SEPARATOR:
            /* A row's `|`: what follows is its next cell (LANGUAGE §8). Typography reaches them in
             * order, so the next one is looked for first. */
            for (size_t n = 0, count = b->separators.length; b->row && n < count; ++n)
            {
                const size_t k = (b->cell_ordinal + n) % count;
                if (litryn_authored_handle_equal(
                        ((const litryn_authored_handle *)b->separators.data)[k], node))
                {
                    b->cell_ordinal = (unsigned)k + 1;
                    break;
                }
            }
            return LITRYN_OK;
        case LITRYN_AUTHORED_PARAGRAPH:
            return litryn_typography_bare_cell(b, node, out);
        case LITRYN_AUTHORED_CONTENT:
        case LITRYN_AUTHORED_TEXT:
            return LITRYN_OK;
        case LITRYN_AUTHORED_STRONG:
            return native_look(b, "strong", LITRYN_TYPOGRAPHY_FONT_WEIGHT,
                               LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION, node);
        case LITRYN_AUTHORED_EMPHASIS:
            return native_look(b, "emph", LITRYN_TYPOGRAPHY_FONT_STYLE,
                               LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION, node);
        case LITRYN_AUTHORED_STRIKE:
            return litryn_typography_append_candidate(b, LITRYN_TYPOGRAPHY_TEXT_DECORATION,
                                                      LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION, node,
                                                      node);
        case LITRYN_AUTHORED_UNDERLINE:
            return litryn_typography_append_candidate(b, LITRYN_TYPOGRAPHY_UNDERLINE_LINE,
                                                      LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION,
                                                      node, node);
        case LITRYN_AUTHORED_MATH:
            /* Inline maths (LANGUAGE §12): an object of its line, in a note's, a table cell's,
             * a heading's, a caption's or a prose script's text as in any paragraph's (a
             * heading's or caption's title carries its notation, which contents entries, running
             * heads and title references set again; a script sets it at the script's size). */
            out->math = true;
            return LITRYN_OK;
        case LITRYN_AUTHORED_SUPERSCRIPT:
        case LITRYN_AUTHORED_SUBSCRIPT:
            /* A prose script (LANGUAGE §12): a position its text takes, no property. */
            out->position = info.kind == LITRYN_AUTHORED_SUPERSCRIPT
                                ? LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT
                                : LITRYN_TYPOGRAPHY_POSITION_SUBSCRIPT;
            return LITRYN_OK;
        default:
            return structure_error(b, node);
    }
}

/* Precedence is per property on the current extent. Parent inheritance is a
 * fallback, not a second local rank-8 candidate. This gives the documented inner
 * explicit scope relation without source-order tie breaking. */
static litryn_result select_winners(builder *b, size_t winners[LITRYN_TYPOGRAPHY_PROPERTY_COUNT])
{
    const candidate *items = b->candidates.data;
    for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
    {
        winners[p] = LITRYN_TYPOGRAPHY_NONE;
        bool conflict = false;
        for (size_t i = 0; i < b->candidates.length; ++i)
        {
            if ((size_t)items[i].property != p)
            {
                continue;
            }
            if (winners[p] == LITRYN_TYPOGRAPHY_NONE || items[i].rank > items[winners[p]].rank)
            {
                winners[p] = i;
                conflict = false;
            }
            else if (items[i].rank == items[winners[p]].rank)
            {
                conflict = true;
            }
        }
        if (conflict)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, items[winners[p]].supplier,
                          (litryn_typography_property)p);
        }
    }
    return LITRYN_OK;
}

#define FEATURE(name) (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_##name)

/* The shaping features each OpenType property owns, in presentation order from `caps`. */
static const litryn_u64 opentype_owned[] = {FEATURE(SMCP) | FEATURE(C2SC) | FEATURE(CAPITALS),
                                            FEATURE(LNUM) | FEATURE(ONUM),
                                            FEATURE(PNUM) | FEATURE(TNUM),
                                            FEATURE(LIGA) | FEATURE(CLIG),
                                            FEATURE(DLIG),
                                            FEATURE(KERN) | FEATURE(OPTICAL),
                                            FEATURE(FRAC),
                                            FEATURE(ORDN),
                                            FEATURE(SWSH),
                                            ((UINT64_C(1) << 20) - 1)
                                                << LITRYN_TYPOGRAPHY_FEATURE_SS01};

/* The features an OpenType property's word (litryn_presentation_choice) turns on and off. */
static void opentype_choice(litryn_typography_property property, unsigned index, litryn_u64 *on,
                            litryn_u64 *off)
{
    static const litryn_u64 words[][4] = {
        /* caps: `all` sets letters as their capitals, a change of letters, not of glyphs. */
        {0, FEATURE(SMCP), FEATURE(SMCP) | FEATURE(C2SC), FEATURE(CAPITALS)},
        {0, FEATURE(LNUM), FEATURE(ONUM)}, /* figures */
        {0, FEATURE(PNUM), FEATURE(TNUM)}, /* figure-spacing */
    };
    *on = *off = 0;
    if (property == LITRYN_TYPOGRAPHY_KERNING)
    {
        *off = index ? FEATURE(KERN) : 0;        /* `none`, `optical` */
        *on = index == 2 ? FEATURE(OPTICAL) : 0; /* `optical`: the outlines' spacing */
    }
    else if (property <= LITRYN_TYPOGRAPHY_FIGURE_SPACING && index < 4)
    {
        *on = words[property - LITRYN_TYPOGRAPHY_CAPS][index];
    }
}

/* A Boolean OpenType property (ligatures, discretionary-ligatures, fractions, ordinals, swash):
 * the features it turns on and off; ligatures are on by the face's default. */
static void opentype_switch(litryn_typography_property property, bool truth, litryn_u64 *on,
                            litryn_u64 *off)
{
    const litryn_u64 owned = opentype_owned[property - LITRYN_TYPOGRAPHY_CAPS];
    *on = property == LITRYN_TYPOGRAPHY_LIGATURES || !truth ? 0 : owned;
    *off = property == LITRYN_TYPOGRAPHY_LIGATURES && !truth ? owned : 0;
}

static void set_features(litryn_typography_values *values, litryn_typography_property property,
                         litryn_u64 on, litryn_u64 off)
{
    const litryn_u64 owned = opentype_owned[property - LITRYN_TYPOGRAPHY_CAPS];
    values->features_on = (values->features_on & ~owned) | on;
    values->features_off = (values->features_off & ~owned) | off;
}

/* One OpenType property (LANGUAGE §6) over the inherited features: the bits it owns are
 * replaced by what its value asks. A value it does not take is refused at the value. */
static litryn_result resolve_opentype(builder *b, candidate item, litryn_typography_values *values)
{
    litryn_u64 on = 0, off = 0;
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &v));
    bool valid = false;
    if (item.property == LITRYN_TYPOGRAPHY_STYLISTIC_SETS)
    {
        /* A list of set numbers, 1 to 20: [1, 3], or one, 3; [] asks for none. */
        litryn_authored_list sets;
        TRY(litryn_authored_list_read(b->request->authored, item.value, &sets));
        valid = true;
        for (size_t i = 0; valid && i < sets.count; ++i)
        {
            litryn_authored_handle set = litryn_authored_handle_null();
            TRY(litryn_authored_list_item(b->request->authored, &sets, i, &set));
            litryn_quantity_evaluation q;
            TRY(litryn_typography_evaluate_named(b, set, &q));
            const litryn_quantity_rational *r = &q.value.as.scalar;
            valid = q.outcome == LITRYN_QUANTITY_EVALUATED &&
                    q.value.kind == LITRYN_QUANTITY_SCALAR && !r->negative && r->denominator == 1 &&
                    r->numerator >= 1 && r->numerator <= 20;
            on |= valid ? UINT64_C(1) << (LITRYN_TYPOGRAPHY_FEATURE_SS01 + r->numerator - 1) : 0;
        }
    }
    else if (v.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL)
    {
        /* ligatures, discretionary-ligatures, fractions, ordinals, swash. */
        litryn_u32 truth = 0;
        TRY(litryn_authored_result_scalar(b->request->authored, item.value, &truth));
        valid = item.property >= LITRYN_TYPOGRAPHY_LIGATURES &&
                item.property != LITRYN_TYPOGRAPHY_KERNING;
        opentype_switch(item.property, truth != 0, &on, &off);
    }
    else if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        char word[24] = {0};
        bool fits = false;
        TRY(litryn_typography_name(b, item.value, word, sizeof(word), &fits));
        unsigned index = 0;
        valid =
            fits && litryn_presentation_choice(
                        (litryn_presentation_property)(LITRYN_PRESENTATION_CAPS +
                                                       (item.property - LITRYN_TYPOGRAPHY_CAPS)),
                        (const unsigned char *)word, strlen(word), &index);
        if (valid)
        {
            opentype_choice(item.property, index, &on, &off);
        }
    }
    else if (v.kind == LITRYN_AUTHORED_SENTINEL_LITERAL &&
             item.property == LITRYN_TYPOGRAPHY_KERNING)
    {
        litryn_u32 sentinel = 0;
        TRY(litryn_authored_result_scalar(b->request->authored, item.value, &sentinel));
        valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
        opentype_choice(item.property, 1, &on, &off); /* `none` */
    }
    if (!valid)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    set_features(values, item.property, on, off);
    return LITRYN_OK;
}

/* `features: ["zero", "-calt"]` (LANGUAGE §6): a list of strings, one written alone without
 * brackets, each a tag no other property
 * sets, on, or off written `-tag`, kept as a canonical list in the pool
 * (litryn_presentation_features_canonical) that replaces any the text inherits; `[]` is none. A
 * value not a list is a type error, an entry not a string a type error at the entry, an entry not
 * a tag (or a tag written twice) an invalid value at it, and a tag another property sets
 * LITRYN_TYPOGRAPHY_OWNED_FEATURE at it. */
static litryn_result resolve_features(builder *b, candidate item, litryn_typography_values *values)
{
    litryn_authored_list tags;
    TRY(litryn_authored_list_read(b->request->authored, item.value, &tags));
    litryn_vector *pool = &b->result->store->text;
    const size_t start = pool->length;
    for (size_t i = 0; i < tags.count; ++i)
    {
        litryn_authored_entry e = {0};
        TRY(litryn_authored_list_item(b->request->authored, &tags, i, &e.target));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info s;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &s));
        if (s.kind != LITRYN_AUTHORED_STRING_LITERAL)
        {
            pool->length = start;
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, e.target, item.property);
        }
        /* Decoded after the entries so far, read, then replaced by its canonical entry. */
        const size_t at = pool->length;
        bool valid = false;
        size_t source_bytes = 0;
        TRY(litryn_authored_decode_string(b->request->source, b->request->source_id,
                                          b->request->authored, e.target, b->budget, pool,
                                          &source_bytes, &valid));
        b->resolution.work.source_bytes += source_bytes;
        unsigned char entry[LITRYN_PRESENTATION_FEATURE_BYTES];
        const litryn_presentation_feature_outcome read =
            valid && !s.flags && !s.child_count && !s.entry_count && !s.reference_count
                ? litryn_presentation_feature((const unsigned char *)pool->data + at,
                                              pool->length - at, entry)
                : LITRYN_PRESENTATION_FEATURE_INVALID;
        pool->length = at;
        if (read != LITRYN_PRESENTATION_FEATURE_VALID)
        {
            pool->length = start;
            return refuse(b,
                          read == LITRYN_PRESENTATION_FEATURE_OWNED
                              ? LITRYN_TYPOGRAPHY_OWNED_FEATURE
                              : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                          e.target, item.property);
        }
        TRY(litryn_vector_append(pool, entry, sizeof(entry)));
    }
    if (!litryn_presentation_features_sort((unsigned char *)pool->data + start, tags.count))
    {
        pool->length = start;
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    b->resolution.work.decoded_bytes += pool->length - start;
    return text_intern(b->result->store, start, &values->features);
}

static litryn_result finish_text(builder *b, size_t start, litryn_authored_handle supplier,
                                 litryn_typography_property property, litryn_typography_text *out)
{
    const size_t length = b->result->store->text.length - start;
    if (length == 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, supplier, property);
    }
    unsigned char *bytes = (unsigned char *)b->result->store->text.data + start;
    if ((property == LITRYN_TYPOGRAPHY_FONT_FAMILY
             ? !litryn_presentation_family_list(bytes, length, NULL)
             : !litryn_presentation_valid_text(bytes, length, true, NULL)) ||
        (property == LITRYN_TYPOGRAPHY_LANGUAGE && !litryn_presentation_language(bytes, length)))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, supplier, property);
    }
    b->resolution.work.decoded_bytes += length;
    return text_intern(b->result->store, start, out);
}

static litryn_result append_origin(builder *b, litryn_authored_origin origin)
{
    if (origin.length == 0)
    {
        return LITRYN_OK;
    }
    if (origin.length > SIZE_MAX - b->result->store->text.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t start = b->result->store->text.length;
    TRY(litryn_vector_reserve(&b->result->store->text, start + origin.length));
    TRY(litryn_typography_copy_origin(b, origin,
                                      (unsigned char *)b->result->store->text.data + start));
    b->result->store->text.length += origin.length;
    return LITRYN_OK;
}

static litryn_result decode_text(builder *b, candidate item, litryn_typography_text *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
    const size_t start = b->result->store->text.length;
    if (info.kind == LITRYN_AUTHORED_SYMBOL && item.property == LITRYN_TYPOGRAPHY_LANGUAGE)
    {
        litryn_authored_name symbol;
        size_t count;
        TRY(litryn_authored_result_name(b->request->authored, item.value, &symbol));
        TRY(litryn_authored_result_name_segment_count(b->request->authored, symbol, &count));
        if (count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
        }
        litryn_authored_origin origin;
        TRY(litryn_authored_result_name_segment(b->request->authored, symbol, 0, &origin));
        TRY(append_origin(b, origin));
    }
    else if (info.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        bool valid = false;
        size_t source_bytes = 0;
        TRY(litryn_authored_decode_string(b->request->source, b->request->source_id,
                                          b->request->authored, item.value, b->budget,
                                          &b->result->store->text, &source_bytes, &valid));
        b->resolution.work.source_bytes += source_bytes;
        if (!valid)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
        }
    }
    else if (info.kind == LITRYN_AUTHORED_SEQUENCE &&
             item.property == LITRYN_TYPOGRAPHY_FONT_FAMILY)
    {
        /* A `font-family` list: its families in order, each a string (LANGUAGE "Selection"). */
        litryn_vector *pool = &b->result->store->text;
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry e;
            TRY(litryn_authored_result_entry(b->request->authored, item.value, i, &e));
            litryn_authored_node_info name;
            TRY(litryn_authored_result_node(b->request->authored, e.target, &name));
            if (name.kind != LITRYN_AUTHORED_STRING_LITERAL)
            {
                pool->length = start;
                return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, e.target, item.property);
            }
            if (i)
            {
                const unsigned char separator = LITRYN_FONT_FAMILY_SEPARATOR;
                TRY(litryn_vector_append(pool, &separator, 1));
            }
            bool valid = false;
            size_t source_bytes = 0;
            TRY(litryn_authored_decode_string(b->request->source, b->request->source_id,
                                              b->request->authored, e.target, b->budget, pool,
                                              &source_bytes, &valid));
            b->resolution.work.source_bytes += source_bytes;
            if (!valid || name.flags || name.child_count || name.entry_count ||
                name.reference_count)
            {
                pool->length = start;
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.target, item.property);
            }
        }
        return finish_text(b, start, item.value, item.property, out);
    }
    else
    {
        return refuse(b,
                      info.kind == LITRYN_AUTHORED_LUA
                          ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                          : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                      item.value, item.property);
    }
    if (info.flags != 0 || info.child_count != 0 || info.entry_count != 0 ||
        info.reference_count != 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    return finish_text(b, start, item.value, item.property, out);
}

static litryn_result resolve_length(builder *b, candidate item, litryn_quantity_length value,
                                    litryn_quantity_length basis, litryn_quantity_length *out)
{
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_resolve_em(value, basis, &outcome, out));
    b->resolution.quantity_outcome = outcome;
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b,
                      outcome == LITRYN_QUANTITY_OVERFLOW
                          ? LITRYN_TYPOGRAPHY_OVERFLOW
                          : LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR,
                      item.value, item.property);
    }
    if (out->absolute.numerator == 0 || out->absolute.negative)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    return LITRYN_OK;
}

static litryn_result resolve_size(builder *b, candidate item, litryn_quantity_length basis,
                                  litryn_quantity_length *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
    if (info.kind != LITRYN_AUTHORED_NUMBER_LITERAL && info.kind != LITRYN_AUTHORED_UNARY &&
        info.kind != LITRYN_AUTHORED_BINARY &&
        !((info.kind == LITRYN_AUTHORED_SYMBOL ||
           info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION) &&
          b->request->publishing))
    {
        const bool unsupported = info.kind == LITRYN_AUTHORED_LUA ||
                                 (info.kind == LITRYN_AUTHORED_SYMBOL && !b->request->publishing);
        return refuse(b,
                      unsupported ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                                  : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                      item.value, item.property);
    }
    litryn_quantity_evaluation evaluated;
    TRY(litryn_typography_evaluate_named(b, item.value, &evaluated));
    b->resolution.work.quantity_nodes += evaluated.nodes_visited;
    b->resolution.work.quantity_spelling_bytes += evaluated.spelling_bytes;
    b->resolution.quantity_outcome = evaluated.outcome;
    if (evaluated.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        litryn_typography_outcome outcome = LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE;
        switch (evaluated.outcome)
        {
            case LITRYN_QUANTITY_OVERFLOW:
                outcome = LITRYN_TYPOGRAPHY_OVERFLOW;
                break;
            case LITRYN_QUANTITY_CONTEXT_REQUIRED:
            case LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED:
                outcome = LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR;
                break;
            case LITRYN_QUANTITY_TYPE_ERROR:
                outcome = LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR;
                break;
            case LITRYN_QUANTITY_UNKNOWN_NAME:
            case LITRYN_QUANTITY_INVALID_VALUE:
            case LITRYN_QUANTITY_DIVIDE_BY_ZERO:
                outcome = LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE;
                break;
            default:
                break;
        }
        return refuse(b, outcome, item.value, item.property);
    }
    if (evaluated.value.kind != LITRYN_QUANTITY_LENGTH)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, item.value, item.property);
    }
    return resolve_length(b, item, evaluated.value.as.length, basis, out);
}

/* A character transform's admitted value (litryn_content_transform_valid) into `values`, each none
 * all zero: a zero baseline shift's parts, a 100% scale and a zero slant. */
static litryn_result set_transform(litryn_typography_values *values,
                                   litryn_typography_property property, litryn_quantity q)
{
    const litryn_quantity_rational zero = {0};
    if (property == LITRYN_TYPOGRAPHY_FONT_WIDTH)
    {
        /* `font-width` chooses the face (LANGUAGE §6): 100% is the normal width, zero. */
        unsigned thousandths = 0;
        if (!litryn_content_font_width(q, &thousandths))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        values->width = litryn_typography_width_of(thousandths);
    }
    else if (property == LITRYN_TYPOGRAPHY_BASELINE_SHIFT)
    {
        values->baseline_shift.absolute =
            q.as.length.absolute.numerator ? q.as.length.absolute : zero;
        values->baseline_shift.em = q.as.length.em.numerator ? q.as.length.em : zero;
    }
    else if (property == LITRYN_TYPOGRAPHY_SLANT)
    {
        values->slant = q.as.angle.numerator ? q.as.angle : zero;
        values->slant_tangent = 0;
        if (values->slant.numerator)
        {
            return litryn_affine_tangent(values->slant.numerator, values->slant.denominator,
                                         values->slant.negative, &values->slant_tangent);
        }
    }
    else
    {
        const bool unit = q.as.ratio.numerator == q.as.ratio.denominator;
        *(property == LITRYN_TYPOGRAPHY_HORIZONTAL_SCALE ? &values->horizontal_scale
                                                         : &values->vertical_scale) =
            unit ? zero : q.as.ratio;
    }
    return LITRYN_OK;
}

/* `baseline-shift`, `horizontal-scale`, `vertical-scale`, `slant` and `font-width` (§6): a quantity
 * of the property's kind within its range (litryn_content_transform_valid), kept exact. A value of
 * another kind is the wrong type; one outside the range is invalid, located at the value. */
static litryn_result resolve_transform(builder *b, candidate item, litryn_typography_values *values)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
    if (info.kind != LITRYN_AUTHORED_NUMBER_LITERAL && info.kind != LITRYN_AUTHORED_UNARY &&
        info.kind != LITRYN_AUTHORED_BINARY &&
        !((info.kind == LITRYN_AUTHORED_SYMBOL ||
           info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION) &&
          b->request->publishing))
    {
        return refuse(b,
                      info.kind == LITRYN_AUTHORED_LUA
                          ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                          : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                      item.value, item.property);
    }
    litryn_quantity_evaluation q;
    TRY(litryn_typography_evaluate_named(b, item.value, &q));
    b->resolution.work.quantity_nodes += q.nodes_visited;
    b->resolution.work.quantity_spelling_bytes += q.spelling_bytes;
    b->resolution.quantity_outcome = q.outcome;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b,
                      q.outcome == LITRYN_QUANTITY_OVERFLOW
                          ? LITRYN_TYPOGRAPHY_OVERFLOW
                          : (q.outcome == LITRYN_QUANTITY_TYPE_ERROR
                                 ? LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR
                                 : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE),
                      item.value, item.property);
    }
    const litryn_quantity_kind kind =
        item.property == LITRYN_TYPOGRAPHY_BASELINE_SHIFT ? LITRYN_QUANTITY_LENGTH
        : item.property == LITRYN_TYPOGRAPHY_SLANT        ? LITRYN_QUANTITY_ANGLE
                                                          : LITRYN_QUANTITY_RATIO;
    if (q.value.kind != kind)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, item.value, item.property);
    }
    const litryn_presentation_property id =
        (litryn_presentation_property)(LITRYN_PRESENTATION_BASELINE_SHIFT +
                                       (item.property - LITRYN_TYPOGRAPHY_BASELINE_SHIFT));
    if (!litryn_content_transform_valid(id, q.value))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    return set_transform(values, item.property, q.value);
}

/* `tracking` (LANGUAGE §6): fixed letter spacing, an em length of the text's own size, from
 * -0.1em to 1em, kept exact; layout resolves it against each run's size. An absolute length is the
 * wrong kind; zero is none. */
static litryn_result resolve_tracking(builder *b, candidate item, litryn_typography_values *values)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
    if (info.kind != LITRYN_AUTHORED_NUMBER_LITERAL && info.kind != LITRYN_AUTHORED_UNARY &&
        info.kind != LITRYN_AUTHORED_BINARY &&
        !((info.kind == LITRYN_AUTHORED_SYMBOL ||
           info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION) &&
          b->request->publishing))
    {
        return refuse(b,
                      info.kind == LITRYN_AUTHORED_LUA
                          ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                          : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                      item.value, item.property);
    }
    litryn_quantity_evaluation q;
    TRY(litryn_typography_evaluate_named(b, item.value, &q));
    b->resolution.work.quantity_nodes += q.nodes_visited;
    b->resolution.work.quantity_spelling_bytes += q.spelling_bytes;
    b->resolution.quantity_outcome = q.outcome;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b,
                      q.outcome == LITRYN_QUANTITY_OVERFLOW
                          ? LITRYN_TYPOGRAPHY_OVERFLOW
                          : (q.outcome == LITRYN_QUANTITY_TYPE_ERROR
                                 ? LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR
                                 : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE),
                      item.value, item.property);
    }
    const litryn_quantity_rational em = q.value.as.length.em;
    if (q.value.kind != LITRYN_QUANTITY_LENGTH || q.value.as.length.absolute.numerator != 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, item.value, item.property);
    }
    /* -1/10 <= em <= 1. */
    const bool in_range =
        em.numerator == 0 ||
        (em.negative ? em.numerator <= UINT64_MAX / 10 && em.numerator * 10 <= em.denominator
                     : em.numerator <= em.denominator);
    if (!in_range)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    values->tracking = em.numerator ? em : (litryn_quantity_rational){0};
    return LITRYN_OK;
}

/* A typed OpenType property (a library's style, Lua): its word, Boolean or sets, as source's. */
static litryn_result apply_typed_opentype(candidate item, litryn_typography_values *values)
{
    litryn_u64 on = 0, off = 0;
    if (item.property == LITRYN_TYPOGRAPHY_STYLISTIC_SETS)
    {
        on = (litryn_u64)(item.typed.as.choice & ((1u << 20) - 1u))
             << LITRYN_TYPOGRAPHY_FEATURE_SS01;
    }
    else if (item.property <= LITRYN_TYPOGRAPHY_FIGURE_SPACING ||
             item.property == LITRYN_TYPOGRAPHY_KERNING)
    {
        opentype_choice(item.property, item.typed.as.choice, &on, &off);
    }
    else
    {
        opentype_switch(item.property, item.typed.as.boolean, &on, &off);
    }
    set_features(values, item.property, on, off);
    return LITRYN_OK;
}

/* A library's ink as the document's: its spot ink is the document's ink of its name, which the
 * graph added from the library (merge_library). */
static litryn_result keep_gradient(builder *b, const litryn_gradient *read, staged *context);

/* Text's colour as a gradient (LANGUAGE §5), in place or by a `\\let` gradient's name: kept
 * once in the result (values.gradient), its first stop previewing it and printing as its ink,
 * without the built-in black's overprint (a gradient is never that black). *gradient false, and
 * nothing set, when the value is no gradient; a gradient written wrongly is refused. */
static litryn_result text_gradient(builder *b, const candidate *item, staged *context,
                                   bool *gradient)
{
    *gradient = false;
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_gradient read = {0};
    litryn_color_evaluation col = {0};
    TRY(litryn_gradient_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                 b->request->authored, item->value, names ? &scope.gradients : NULL,
                                 names ? &scope.colors : NULL, names, b->budget,
                                 &b->result->store->records->stop_lists, &read, &col));
    if (col.outcome == LITRYN_COLOR_INVALID)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, col.at, item->property);
    }
    if (col.outcome != LITRYN_COLOR_EVALUATED || !read.count)
    {
        return LITRYN_OK;
    }
    *gradient = true;
    return keep_gradient(b, &read, context);
}

/* `read` kept once in the result's gradients: *out its index plus one there. */
static litryn_result gradient_index(builder *b, const litryn_gradient *read, litryn_u32 *out)
{
    size_t at = 0;
    const litryn_gradient *kept = b->result->store->gradients.data;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           b->result->store->gradients.length + 1));
    while (at < b->result->store->gradients.length && !litryn_gradient_equal(&kept[at], read))
    {
        ++at;
    }
    if (at == b->result->store->gradients.length)
    {
        if (at >= UINT32_MAX - 1)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
        TRY(litryn_vector_append(&b->result->store->gradients, read, 1));
    }
    *out = (litryn_u32)at + 1;
    return LITRYN_OK;
}

/* The text's colour is `read`, its stops in the store's lists, kept once in the result
 * (values.gradient), its first stop previewing it and printing as its ink, never the built-in
 * black's overprint. */
static litryn_result keep_gradient(builder *b, const litryn_gradient *read, staged *context)
{
    TRY(gradient_index(b, read, &context->values.gradient));
    litryn_u32 rgb = 0;
    context->values.ink = (litryn_ink){0};
    litryn_typography_first_stop(&b->result->store->records->stop_lists, read, &rgb,
                                 &context->values.ink);
    context->values.color = LITRYN_TYPOGRAPHY_COLOR_SET | (rgb & 0xffffffu);
    context->values.ink.flags = (unsigned char)(context->values.ink.flags & ~LITRYN_INK_BLACK);
    return LITRYN_OK;
}

static litryn_result library_ink(builder *b, litryn_authored_handle subject,
                                 const litryn_library_paint *paint, litryn_ink *out)
{
    *out = paint->ink;
    if (paint->ink.space != LITRYN_INK_SPOT)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, subject);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.spot_count));
    for (size_t i = 0; i < view.spot_count; ++i)
    {
        if (!strcmp(view.spots[i].name, paint->spot))
        {
            out->spot = (litryn_u32)i;
            return LITRYN_OK;
        }
    }
    return structure_error(b, subject);
}

/* A gradient of the library's graph `library`, its stops held in the store's lists, each spot
 * stop's ink found by its name (library_ink). */
static litryn_result library_gradient(builder *b, litryn_authored_handle subject,
                                      const litryn_publishing *library, litryn_gradient *g)
{
    litryn_publishing_view view;
    if (litryn_publishing_get(library, &view) != LITRYN_OK)
    {
        return structure_error(b, subject);
    }
    litryn_vector stops;
    TRY(litryn_typography_copy_stops(b, view.stops, g, &stops));
    litryn_gradient_stop *stop = stops.data;
    litryn_result status = LITRYN_OK;
    for (size_t k = 0; status == LITRYN_OK && k < stops.length; ++k)
    {
        litryn_library_paint paint = {.ink = stop[k].ink};
        if (paint.ink.space == LITRYN_INK_SPOT)
        {
            if (paint.ink.spot >= view.spot_count)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            memcpy(paint.spot, view.spots[paint.ink.spot].name, sizeof(paint.spot));
        }
        status = library_ink(b, subject, &paint, &stop[k].ink);
    }
    return litryn_typography_hold_stops(b, &stops, g, status);
}

/* A generated colour given by name (`doc.color{color = 'rust'}`): a built-in, or the document's
 * `\\let` colour of that name, of any space, printing as its ink, or gradient, painting the text as
 * source's `color:` does; any other name is refused. */
static litryn_result named_text_color(builder *b, candidate item, staged *context)
{
    const char *name = "";
    TRY(litryn_held_text_hold(&b->names, item.typed.as.text.data, item.typed.as.text.length,
                              &name));
    litryn_u32 rgb = 0;
    litryn_ink ink = {0};
    if (!litryn_color_builtin(name, &rgb, &ink))
    {
        litryn_publishing_view view;
        if (!b->request->publishing ||
            litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                               view.value_count + view.field_count));
        const litryn_publishing_value *v = litryn_typography_graph_value(&view, name, strlen(name));
        if (v && v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT)
        {
            /* `color = 'tide'`, a gradient, held in the store's lists. */
            litryn_gradient held = v->gradient;
            TRY(litryn_stop_table_translate_gradient(&b->result->store->records->stop_lists,
                                                     view.stops, held.stops, &held.stops));
            return keep_gradient(b, &held, context);
        }
        if (!v && litryn_color_release(name, &rgb, &ink))
        {
            /* The release's own, below every declaration. */
        }
        else if (!v || v->kind != LITRYN_PUBLISHING_VALUE_COLOR)
        {
            return refuse(b,
                          v ? LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR
                            : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                          item.value, item.property);
        }
        else
        {
            rgb = v->rgb;
            ink = v->ink;
        }
    }
    context->values.color = LITRYN_TYPOGRAPHY_COLOR_SET | rgb;
    context->values.gradient = 0;
    context->values.ink = ink;
    return LITRYN_OK;
}

/* A name Lua's text stroke gives (litryn_content_property.stroke): a built-in colour or the
 * document's `\\let` colour, as a paint's name reads, or, where `line` (the whole stroke), a
 * `\\let` line whose parts are a text stroke's (resolve_text_stroke); `out` its paint resolved. */
static litryn_result stroke_named(builder *b, const candidate *item, bool line,
                                  litryn_line_value *out)
{
    enum
    {
        TEXT_STROKE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_JOIN
    };

    const char *name = "";
    TRY(litryn_held_text_hold(&b->names, item->typed.as.text.data, item->typed.as.text.length,
                              &name));
    *out = (litryn_line_value){.written = LITRYN_LINE_PAINT, .painted = true};
    if (litryn_color_builtin(name, &out->rgb, &out->ink))
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item->value, item->property);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    const litryn_publishing_value *v = litryn_typography_graph_value(&view, name, strlen(name));
    if (!v && litryn_color_release(name, &out->rgb, &out->ink))
    {
        return LITRYN_OK;
    }
    if (v && v->kind == LITRYN_PUBLISHING_VALUE_COLOR)
    {
        out->rgb = v->rgb;
        out->ink = v->ink;
        return LITRYN_OK;
    }
    if (v && line && v->kind == LITRYN_PUBLISHING_VALUE_LINE &&
        !(v->line.written & ~(unsigned)TEXT_STROKE) &&
        (!(v->line.written & LITRYN_LINE_PAINT) || v->line.painted) && !v->line.gradient.count)
    {
        *out = v->line;
        return LITRYN_OK;
    }
    return refuse(
        b, v ? LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
        item->value, item->property);
}

/* Lua's text stroke (litryn_content_property.stroke): `none`, a name, or a line record merging by
 * part with the stroke it overrides, as source's `text-stroke:` (resolve_text_stroke). */
static litryn_result lua_text_stroke(builder *b, const candidate *item, staged *context)
{
    const litryn_content_property *p = &item->typed;
    if (!p->named && !p->stroke.written)
    {
        context->values.stroked = false;
        context->values.text_stroke = (litryn_typography_line){0};
        return LITRYN_OK;
    }
    litryn_line_value line = {0};
    if (!p->stroke.written)
    {
        TRY(stroke_named(b, item, true, &line));
    }
    else if (p->stroke.written & LITRYN_CONTENT_STROKE_PAINT)
    {
        if (p->named)
        {
            TRY(stroke_named(b, item, false, &line));
        }
        else
        {
            line = (litryn_line_value){.written = LITRYN_LINE_PAINT,
                                       .painted = true,
                                       .rgb = p->stroke.color & UINT32_C(0xffffff)};
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (p->stroke.written & LITRYN_CONTENT_STROKE_WIDTH)
    {
        line.written |= LITRYN_LINE_WIDTH;
        line.width = p->stroke.width;
    }
    if (p->stroke.written & LITRYN_CONTENT_STROKE_JOIN)
    {
        line.written |= LITRYN_LINE_JOIN;
        line.join = p->stroke.join;
    }
    merge_text_stroke(context, &line);
    return LITRYN_OK;
}

static litryn_result apply_winner(builder *b, candidate item, size_t parent, staged *context)
{
    /* Zeroed first, padding too, and then set member by member: equal provenance is equal bytes
     * (litryn_typography_pool). */
    litryn_typography_provenance *provenance = &context->properties[item.property];
    memset(provenance, 0, sizeof(*provenance));
    provenance->owner = b->owner;
    provenance->property_index = item.property_index;
    provenance->route = LITRYN_TYPOGRAPHY_LOCAL;
    provenance->rank = item.rank;
    provenance->contribution = item.kind;
    provenance->supplier = item.supplier;
    provenance->value = item.value;
    provenance->configuration = litryn_authored_handle_null();
    provenance->style_binding = litryn_authored_handle_null();
    provenance->style_value = litryn_authored_handle_null();
    if (item.kind == LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION)
    {
        provenance->configuration = b->configuration;
        provenance->style_binding = b->style_binding;
        provenance->style_value = b->style_value;
    }
    provenance->has_origin = !item.native;
    if (!item.native)
    {
        /* Member by member: the record's padding stays zero. */
        litryn_authored_origin origin;
        TRY(litryn_typography_whole(b, item.value, &origin));
        provenance->origin.source_entry = origin.source_entry;
        provenance->origin.start = origin.start;
        provenance->origin.length = origin.length;
        provenance->origin.role = origin.role;
        provenance->origin.occurrence = origin.occurrence;
    }
    if (item.kind == LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION)
    {
        context->values.weight = LITRYN_TYPOGRAPHY_BOLD;
    }
    else if (item.kind == LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION)
    {
        /* \emph's default style is `italic: toggle` (LANGUAGE §6): upright inside italic. */
        context->values.style = context->values.style == LITRYN_TYPOGRAPHY_ITALIC
                                    ? LITRYN_TYPOGRAPHY_NORMAL_STYLE
                                    : LITRYN_TYPOGRAPHY_ITALIC;
    }
    else if (item.kind == LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION)
    {
        set_line(context, LITRYN_TYPOGRAPHY_STRIKE_LINE, true); /* \\strike is `strike: true`. */
    }
    else if (item.kind == LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION)
    {
        set_line(context, LITRYN_TYPOGRAPHY_UNDERLINE_LINE, true); /* `underline: true`. */
    }
    else
    {
        if (item.native && item.property >= LITRYN_TYPOGRAPHY_CAPS &&
            item.property <= LITRYN_TYPOGRAPHY_STYLISTIC_SETS)
        {
            return apply_typed_opentype(item, &context->values);
        }
        if (item.native && item.property == LITRYN_TYPOGRAPHY_FEATURES)
        {
            /* A library's or Lua's list, canonical as source's (litryn_presentation_features_sort).
             */
            const size_t length = item.typed.as.text.length;
            if (!litryn_presentation_features_canonical(item.typed.as.text.data, length))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value,
                              item.property);
            }
            const size_t start = b->result->store->text.length;
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, length));
            if (length)
            {
                TRY(litryn_vector_append(&b->result->store->text, item.typed.as.text.data, length));
            }
            return text_intern(b->result->store, start, &context->values.features);
        }
        if (item.native)
        {
            if (item.property == LITRYN_TYPOGRAPHY_FONT_FAMILY ||
                item.property == LITRYN_TYPOGRAPHY_LANGUAGE ||
                item.property == LITRYN_TYPOGRAPHY_MATH_FONT)
            {
                const size_t start = b->result->store->text.length;
                TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES,
                                       item.typed.as.text.length));
                TRY(litryn_vector_append(&b->result->store->text, item.typed.as.text.data,
                                         item.typed.as.text.length));
                litryn_typography_text *destination =
                    item.property == LITRYN_TYPOGRAPHY_FONT_FAMILY ? &context->values.font_family
                    : item.property == LITRYN_TYPOGRAPHY_LANGUAGE  ? &context->values.language
                                                                   : &context->values.math_font;
                TRY(finish_text(b, start, item.value, item.property, destination));
            }
            else if (item.property >= LITRYN_TYPOGRAPHY_BASELINE_SHIFT &&
                     item.property <= LITRYN_TYPOGRAPHY_FONT_WIDTH)
            {
                /* A library's or Lua's, checked as source's (litryn_content_transform_valid). */
                TRY(set_transform(&context->values, item.property, item.typed.as.size));
            }
            else if (item.property == LITRYN_TYPOGRAPHY_TRACKING)
            {
                const litryn_quantity_rational em = item.typed.as.size.as.length.em;
                context->values.tracking = em.numerator ? em : (litryn_quantity_rational){0};
            }
            else if (item.property == LITRYN_TYPOGRAPHY_FONT_SIZE)
            {
                const litryn_quantity_length basis =
                    ((const litryn_typography_context *)b->result->store->contexts.data)[parent]
                        .values->font_size;
                TRY(resolve_length(b, item, item.typed.as.size.as.length, basis,
                                   &context->values.font_size));
                provenance->parent_basis = true;
            }
            else if (item.property == LITRYN_TYPOGRAPHY_TEXT_COLOR && item.typed.named)
            {
                /* Lua's colour by name, as a paint's name reads: its preview and its ink. */
                TRY(named_text_color(b, item, context));
            }
            else if (item.property == LITRYN_TYPOGRAPHY_TEXT_COLOR)
            {
                /* A typed colour: Lua's is an sRGB record; a library's style's prints as it says.
                 */
                context->values.color = item.typed.as.color;
                context->values.ink = (litryn_ink){0};
                context->values.gradient = 0;
                if (item.library && item.library->gradient.count)
                {
                    /* A library's gradient, each spot stop's ink found by its name. */
                    litryn_gradient read = item.library->gradient;
                    TRY(library_gradient(b, item.supplier,
                                         litryn_library_module_view(item.library->module).graph,
                                         &read));
                    TRY(keep_gradient(b, &read, context));
                }
                else if (item.library)
                {
                    TRY(library_ink(b, item.supplier, &item.library->color, &context->values.ink));
                }
            }
            else if (item.property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE ||
                     item.property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ||
                     item.property == LITRYN_TYPOGRAPHY_STRIKE_LINE)
            {
                const size_t at = item.property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE  ? 0
                                  : item.property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ? 1
                                                                                     : 2;
                if (item.library && item.library->lined[at])
                {
                    /* A library's style's line, its paint's ink as the document's. */
                    litryn_line_value line = item.library->lines[at];
                    TRY(library_ink(b, item.supplier, &item.library->line_paint[at], &line.ink));
                    /* Its dash, the library's graph's list, held in the store's. */
                    const litryn_library_view library =
                        litryn_library_module_view(item.library->module);
                    TRY(litryn_stop_table_translate_dash(
                        &b->result->store->records->stop_lists,
                        litryn_publishing_stop_lists(library.graph), line.dash, &line.dash));
                    return merge_text_line(b, &item, context, &line);
                }
                set_line(context, item.property, item.typed.as.boolean);
            }
            else if (item.property == LITRYN_TYPOGRAPHY_TEXT_STROKE)
            {
                /* A library's style's stroke, its paint's ink as the document's, or its `none`;
                 * Lua's as source's. */
                if (item.library && item.library->lined[3])
                {
                    litryn_line_value line = item.library->lines[3];
                    TRY(library_ink(b, item.supplier, &item.library->line_paint[3], &line.ink));
                    merge_text_stroke(context, &line);
                }
                else if (!item.library)
                {
                    TRY(lua_text_stroke(b, &item, context));
                }
                else
                {
                    context->values.stroked = false;
                    context->values.text_stroke = (litryn_typography_line){0};
                }
            }
            else if (item.property == LITRYN_TYPOGRAPHY_OVERPRINT)
            {
                /* A library's style's word, 0 to 3 for `none`, `fill`, `stroke` and `both`. */
                context->values.overprint =
                    (unsigned char)(LITRYN_TYPOGRAPHY_OVERPRINT_NONE + item.typed.as.choice);
            }
            else if (item.property == LITRYN_TYPOGRAPHY_FONT_WEIGHT)
            {
                /* A library's or Lua's weight, 1 to 1000, checked as source's. */
                context->values.weight = litryn_typography_weight_of(item.typed.as.choice);
            }
            else
            {
                /* A library's or Lua's italic: true, false or toggle, as source's. */
                const bool italic = item.typed.as.choice == LITRYN_CONTENT_ITALIC_TOGGLE
                                        ? context->values.style != LITRYN_TYPOGRAPHY_ITALIC
                                        : item.typed.as.choice == LITRYN_CONTENT_ITALIC;
                context->values.style =
                    italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE;
            }
            return LITRYN_OK;
        }
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(b->request->authored, item.supplier, &info));
        if (own_issue(info))
        {
            return structure_error(b, item.supplier);
        }
        if (item.property == LITRYN_TYPOGRAPHY_TRACKING)
        {
            TRY(resolve_tracking(b, item, &context->values));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_FEATURES)
        {
            TRY(resolve_features(b, item, &context->values));
        }
        else if (item.property >= LITRYN_TYPOGRAPHY_BASELINE_SHIFT &&
                 item.property <= LITRYN_TYPOGRAPHY_FONT_WIDTH)
        {
            TRY(resolve_transform(b, item, &context->values));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_MATH_FONT)
        {
            /* A family name, as `font-family`; shaping finds its face (LANGUAGE §12). */
            TRY(decode_text(b, item, &context->values.math_font));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_TEXT_STROKE)
        {
            TRY(resolve_text_stroke(b, &item, context));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        else if (item.property == LITRYN_TYPOGRAPHY_OVERPRINT)
        {
            /* `none`, `fill`, `stroke` or `both`, as a drawn shape's (LANGUAGE §5). */
            bool none = false;
            TRY(box_none(b, item.value, &none));
            char word[8] = {0};
            bool fits = false;
            TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
            if (!none && info.kind == LITRYN_AUTHORED_SYMBOL)
            {
                TRY(litryn_typography_name(b, item.value, word, sizeof(word), &fits));
            }
            const unsigned char read = none                    ? LITRYN_TYPOGRAPHY_OVERPRINT_NONE
                                       : !fits                 ? LITRYN_TYPOGRAPHY_OVERPRINT_UNSET
                                       : !strcmp(word, "fill") ? LITRYN_TYPOGRAPHY_OVERPRINT_FILL
                                       : !strcmp(word, "stroke")
                                           ? LITRYN_TYPOGRAPHY_OVERPRINT_STROKE
                                       : !strcmp(word, "both") ? LITRYN_TYPOGRAPHY_OVERPRINT_BOTH
                                                               : LITRYN_TYPOGRAPHY_OVERPRINT_UNSET;
            if (read == LITRYN_TYPOGRAPHY_OVERPRINT_UNSET)
            {
                return refuse(b,
                              none || info.kind == LITRYN_AUTHORED_SYMBOL
                                  ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                                  : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                              item.value, item.property);
            }
            context->values.overprint = read;
        }
        else if (item.property >= LITRYN_TYPOGRAPHY_CAPS &&
                 item.property <= LITRYN_TYPOGRAPHY_STYLISTIC_SETS)
        {
            TRY(resolve_opentype(b, item, &context->values));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_FONT_FAMILY)
        {
            TRY(decode_text(b, item, &context->values.font_family));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_LANGUAGE)
        {
            TRY(decode_text(b, item, &context->values.language));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_FONT_SIZE)
        {
            const litryn_typography_context *ancestor =
                &((const litryn_typography_context *)b->result->store->contexts.data)[parent];
            TRY(resolve_size(b, item, ancestor->values->font_size, &context->values.font_size));
            provenance->parent_basis = true;
        }
        else if (item.property == LITRYN_TYPOGRAPHY_TEXT_COLOR)
        {
            /* Any colour value (LANGUAGE §5): a record, a built-in, a `\\let` colour, a tint,
             * or a gradient (text_gradient). */
            bool gradient = false;
            TRY(text_gradient(b, &item, context, &gradient));
            if (gradient || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            litryn_publishing_names scope;
            const litryn_quantity_names *names =
                litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                             b->request->source_id, b->request->authored);
            litryn_color_evaluation col;
            TRY(litryn_color_evaluate(b->result->allocator, b->request->source,
                                      b->request->source_id, b->request->authored, item.value,
                                      names ? &scope.colors : NULL, names, b->budget, &col));
            if (col.outcome != LITRYN_COLOR_EVALUATED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                              col.outcome == LITRYN_COLOR_INVALID ? col.at : item.value,
                              item.property);
            }
            context->values.color = LITRYN_TYPOGRAPHY_COLOR_SET | col.rgb;
            context->values.ink = col.ink;
            context->values.gradient = 0;
        }
        else if (item.property == LITRYN_TYPOGRAPHY_FONT_WEIGHT)
        {
            /* A whole number from 1 to 1000 (LANGUAGE §6), the face a declared weight or a
             * variable face's `wght` coordinate gives. */
            litryn_quantity_evaluation q;
            TRY(litryn_typography_evaluate_named(b, item.value, &q));
            const litryn_quantity_rational *r = &q.value.as.scalar;
            if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, item.value, item.property);
            }
            if (r->negative || r->denominator != 1 || !r->numerator ||
                r->numerator > LITRYN_TYPOGRAPHY_WEIGHT_MAX)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value,
                              item.property);
            }
            context->values.weight = litryn_typography_weight_of((unsigned)r->numerator);
        }
        else if ((item.property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE ||
                  item.property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ||
                  item.property == LITRYN_TYPOGRAPHY_STRIKE_LINE) &&
                 litryn_authored_result_node(b->request->authored, item.value, &info) ==
                     LITRYN_OK &&
                 info.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL && info.kind != LITRYN_AUTHORED_LUA)
        {
            TRY(resolve_text_line(b, &item, context));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        else
        {
            TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
            if (item.property == LITRYN_TYPOGRAPHY_FONT_STYLE &&
                info.kind == LITRYN_AUTHORED_SYMBOL)
            {
                /* `italic: toggle` (LANGUAGE §6): italic over upright text, upright inside
                 * italic, the style it would have without this setting. */
                char word[8] = {0};
                bool fits = false;
                TRY(litryn_typography_name(b, item.value, word, sizeof(word), &fits));
                if (!fits || strcmp(word, "toggle") != 0)
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value,
                                  item.property);
                }
                context->values.style = context->values.style == LITRYN_TYPOGRAPHY_ITALIC
                                            ? LITRYN_TYPOGRAPHY_NORMAL_STYLE
                                            : LITRYN_TYPOGRAPHY_ITALIC;
                return LITRYN_OK;
            }
            if (info.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL)
            {
                return refuse(b,
                              info.kind == LITRYN_AUTHORED_LUA
                                  ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                                  : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                              item.value, item.property);
            }
            if (info.flags != 0)
            {
                return structure_error(b, item.value);
            }
            litryn_u32 value;
            TRY(litryn_authored_result_scalar(b->request->authored, item.value, &value));
            if (value > 1)
            {
                return structure_error(b, item.value);
            }
            if (item.property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE ||
                item.property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ||
                item.property == LITRYN_TYPOGRAPHY_STRIKE_LINE)
            {
                set_line(context, item.property, value != 0);
            }
            else if (item.property == LITRYN_TYPOGRAPHY_FONT_WEIGHT)
            {
                context->values.weight =
                    value ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT;
            }
            else
            {
                context->values.style =
                    value ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE;
            }
        }
    }
    return LITRYN_OK;
}

/* Text in a gradient (LANGUAGE §5): its underline, overline and strike drawn in the text's
 * colour paint its gradient, spanning the same frame, but a text-stroke has one colour: one without
 * its own paint is refused (LITRYN_TYPOGRAPHY_GRADIENT_LINE) where this context writes the colour
 * or the stroke; a conflict both inherit was refused where it arose. */
static litryn_result gradient_lines(builder *b, const size_t *winners, const staged *context)
{
    const litryn_typography_values *v = &context->values;
    if (!v->gradient || !v->stroked || v->text_stroke.color)
    {
        return LITRYN_OK;
    }
    const size_t at = winners[LITRYN_TYPOGRAPHY_TEXT_STROKE] != LITRYN_TYPOGRAPHY_NONE
                          ? winners[LITRYN_TYPOGRAPHY_TEXT_STROKE]
                          : winners[LITRYN_TYPOGRAPHY_TEXT_COLOR];
    if (at == LITRYN_TYPOGRAPHY_NONE)
    {
        return LITRYN_OK;
    }
    const candidate *item = &((const candidate *)b->candidates.data)[at];
    return refuse(b, LITRYN_TYPOGRAPHY_GRADIENT_LINE,
                  litryn_authored_handle_is_valid(item->value) ? item->value : item->supplier,
                  item->property);
}

/* A record with its padding zero (litryn_typography_pool compares records whole, so a record
 * whose padding differs is merely not shared): copied whole, so no member is lost, then each
 * quantity remade part by part and each gap between members zeroed. A member added to these
 * records must be listed here, or it is zeroed: the assertions catch one wider than the padding it
 * would sit in (a gap is narrower than the record's alignment and than the next member, the tail
 * only rounds the last member's end up to the alignment), not one that fits in padding. */
#define PLAIN_GAP(type, record, before, after) \
    do \
    { \
        _Static_assert( \
            offsetof(type, after) - offsetof(type, before) - sizeof(((type *)0)->before) < \
                    _Alignof(type) && \
                offsetof(type, after) - offsetof(type, before) - sizeof(((type *)0)->before) < \
                    sizeof(((type *)0)->after), \
            "a member of " #type " between " #before " and " #after " is unlisted"); \
        memset((unsigned char *)(record) + offsetof(type, before) + sizeof((record)->before), 0, \
               offsetof(type, after) - offsetof(type, before) - sizeof((record)->before)); \
    } while (0)
#define PLAIN_TAIL(type, record, last) \
    do \
    { \
        _Static_assert(sizeof(type) == (offsetof(type, last) + sizeof(((type *)0)->last) + \
                                        _Alignof(type) - 1) / \
                                           _Alignof(type) * _Alignof(type), \
                       "a member of " #type " after " #last " is unlisted"); \
        memset((unsigned char *)(record) + offsetof(type, last) + sizeof((record)->last), 0, \
               sizeof(type) - offsetof(type, last) - sizeof((record)->last)); \
    } while (0)

static void plain_rational(litryn_quantity_rational *r)
{
    PLAIN_GAP(litryn_quantity_rational, r, numerator, denominator);
    PLAIN_GAP(litryn_quantity_rational, r, denominator, negative);
    PLAIN_TAIL(litryn_quantity_rational, r, negative);
}

static void plain_length(litryn_quantity_length *l)
{
    plain_rational(&l->absolute);
    PLAIN_GAP(litryn_quantity_length, l, absolute, em);
    plain_rational(&l->em);
    PLAIN_TAIL(litryn_quantity_length, l, em);
}

static void plain_line(litryn_typography_line *line)
{
    PLAIN_GAP(litryn_typography_line, line, color, ink);
    PLAIN_GAP(litryn_typography_line, line, ink, set);
    PLAIN_GAP(litryn_typography_line, line, set, width);
    plain_length(&line->width);
    PLAIN_GAP(litryn_typography_line, line, width, offset);
    plain_length(&line->offset);
    PLAIN_GAP(litryn_typography_line, line, offset, dash_count);
    PLAIN_GAP(litryn_typography_line, line, dash_count, dash);
    PLAIN_GAP(litryn_typography_line, line, dash, join);
    PLAIN_GAP(litryn_typography_line, line, join, gradient);
    PLAIN_TAIL(litryn_typography_line, line, gradient);
}

/* Every pair of members has its gap zeroed, so no target's padding is missed (a gap is empty
 * where the target has none). */
static void plain_values(litryn_typography_values *out, const litryn_typography_values *in)
{
    typedef litryn_typography_values v;
    memcpy(out, in, sizeof(*out));
    PLAIN_GAP(v, out, font_family, font_size);
    plain_length(&out->font_size);
    PLAIN_GAP(v, out, font_size, language);
    PLAIN_GAP(v, out, language, weight);
    PLAIN_GAP(v, out, weight, width);
    PLAIN_GAP(v, out, width, style);
    PLAIN_GAP(v, out, style, decoration);
    PLAIN_GAP(v, out, decoration, color);
    PLAIN_GAP(v, out, color, ink);
    PLAIN_GAP(v, out, ink, gradient);
    PLAIN_GAP(v, out, gradient, underline);
    plain_line(&out->underline);
    PLAIN_GAP(v, out, underline, overline);
    plain_line(&out->overline);
    PLAIN_GAP(v, out, overline, strike);
    plain_line(&out->strike);
    PLAIN_GAP(v, out, strike, features_on);
    PLAIN_GAP(v, out, features_on, features_off);
    PLAIN_GAP(v, out, features_off, features);
    PLAIN_GAP(v, out, features, tracking);
    plain_rational(&out->tracking);
    PLAIN_GAP(v, out, tracking, position);
    PLAIN_GAP(v, out, position, math_font);
    PLAIN_GAP(v, out, math_font, overprint);
    PLAIN_GAP(v, out, overprint, stroked);
    PLAIN_GAP(v, out, stroked, text_stroke);
    plain_line(&out->text_stroke);
    PLAIN_GAP(v, out, text_stroke, baseline_shift);
    plain_length(&out->baseline_shift);
    PLAIN_GAP(v, out, baseline_shift, horizontal_scale);
    plain_rational(&out->horizontal_scale);
    PLAIN_GAP(v, out, horizontal_scale, vertical_scale);
    plain_rational(&out->vertical_scale);
    PLAIN_GAP(v, out, vertical_scale, slant);
    plain_rational(&out->slant);
    PLAIN_GAP(v, out, slant, slant_tangent);
    PLAIN_TAIL(v, out, slant_tangent);
}

static void plain_paragraph(litryn_publishing_paragraph *out)
{
    typedef litryn_publishing_paragraph p;
    PLAIN_GAP(p, out, specified, lengths);
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++i)
    {
        plain_length(&out->lengths[i]);
    }
    PLAIN_GAP(p, out, lengths, break_before);
    PLAIN_GAP(p, out, break_before, keep_with_next);
    PLAIN_GAP(p, out, keep_with_next, keep_together);
    PLAIN_GAP(p, out, keep_together, indent_after);
    PLAIN_GAP(p, out, indent_after, balance_lines);
    PLAIN_GAP(p, out, balance_lines, hyphenate_across);
    PLAIN_GAP(p, out, hyphenate_across, orphans);
    PLAIN_GAP(p, out, orphans, widows);
    PLAIN_GAP(p, out, widows, start_indent);
    plain_length(&out->start_indent);
    PLAIN_GAP(p, out, start_indent, first_indent);
    plain_length(&out->first_indent);
    PLAIN_GAP(p, out, first_indent, end_indent);
    plain_length(&out->end_indent);
    PLAIN_GAP(p, out, end_indent, tab_size);
    plain_length(&out->tab_size);
    PLAIN_GAP(p, out, tab_size, tab_stops);
    PLAIN_GAP(p, out, tab_stops, drop_cap);
    PLAIN_GAP(p, out, drop_cap, drop_cap_letters);
    PLAIN_GAP(p, out, drop_cap_letters, drop_cap_style);
    PLAIN_GAP(p, out, drop_cap_style, drop_cap_context);
    PLAIN_GAP(p, out, drop_cap_context, split);
    PLAIN_GAP(p, out, split, split_gutter);
    plain_length(&out->split_gutter);
    PLAIN_GAP(p, out, split_gutter, span);
    PLAIN_GAP(p, out, span, first_line_style);
    PLAIN_GAP(p, out, first_line_style, first_line_context);
    PLAIN_GAP(p, out, first_line_context, baseline_grid_align);
    PLAIN_GAP(p, out, baseline_grid_align, marker);
    PLAIN_GAP(p, out, marker, marker_gap);
    plain_length(&out->marker_gap);
    PLAIN_GAP(p, out, marker_gap, hyphenate_min_word);
    PLAIN_GAP(p, out, hyphenate_min_word, hyphenate_before);
    PLAIN_GAP(p, out, hyphenate_before, hyphenate_after);
    PLAIN_GAP(p, out, hyphenate_after, hyphenate_limit);
    PLAIN_GAP(p, out, hyphenate_limit, hyphenate_capitals_whole);
    PLAIN_GAP(p, out, hyphenate_capitals_whole, box_painted);
    PLAIN_GAP(p, out, box_painted, hyphenate_zone);
    plain_length(&out->hyphenate_zone);
    PLAIN_GAP(p, out, hyphenate_zone, box);
    PLAIN_TAIL(p, out, box);
}

/* Its record appended: the parts it shares interned (one copy of each distinct record, DEVELOPMENT
 * "No artificial limits"), its paragraph block its parent's, held once more. */
static litryn_result commit_context(builder *b, staged *context, size_t *out_context)
{
    litryn_typography_store *store = b->result->store;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_reserve(&store->contexts, store->contexts.length + 1));
    if (!context->head.paragraph_style)
    {
        context->head.paragraph_style =
            ""; /* Its paragraph scope's holds a name (finish_context). */
    }
    /* A record equal to the last context's properties, or to its parent's values (a context its
     * styles leave as it inherits), is that one held again, unhashed: the pool would find it. */
    const void *properties = NULL;
    if (!store->records->properties.distinct && b->last_properties &&
        !memcmp(b->last_properties, context->properties, store->records->properties.size))
    {
        properties = b->last_properties;
        pool_hold(properties);
    }
    else
    {
        TRY(pool_intern(&store->records->properties, context->properties, &properties));
    }
    b->last_properties = properties;
    context->head.properties = properties;
    const void *values = NULL;
    litryn_typography_values plain;
    plain_values(&plain, &context->values);
    const litryn_typography_context *parent =
        context->head.parent < store->contexts.length
            ? &((const litryn_typography_context *)store->contexts.data)[context->head.parent]
            : NULL;
    if (!store->records->values.distinct && parent && parent->values &&
        !memcmp(parent->values, &plain, store->records->values.size))
    {
        values = parent->values;
        pool_hold(values);
    }
    else
    {
        TRY(pool_intern(&store->records->values, &plain, &values));
    }
    context->head.values = values;
    if (store->records->paragraphs.distinct && context->head.paragraph_defaults)
    {
        /* The control: a copy of its parent's (litryn_typography_request.distinct_records). */
        TRY(paragraph_intern(store, context->head.paragraph_defaults, &properties));
        context->head.paragraph_defaults = properties;
    }
    else
    {
        pool_hold(context->head.paragraph_defaults);
    }
    *out_context = store->contexts.length;
    TRY(litryn_vector_append(&store->contexts, &context->head, 1));
    ++b->resolution.work.contexts;
    return LITRYN_OK;
}

/* Context `at`'s values made `values` (interned), the ones it had released. */
static litryn_result set_values(builder *b, size_t at, const litryn_typography_values *values)
{
    litryn_typography_store *store = b->result->store;
    litryn_typography_values plain;
    plain_values(&plain, values);
    const void *made = NULL;
    TRY(pool_intern(&store->records->values, &plain, &made));
    litryn_typography_context *c = &((litryn_typography_context *)store->contexts.data)[at];
    pool_release(&store->records->values, c->values);
    c->values = made;
    return LITRYN_OK;
}

/* Context `at`'s paragraph block made `paragraph` (interned), the one it had released. */
static litryn_result set_paragraph(builder *b, size_t at,
                                   const litryn_publishing_paragraph *paragraph)
{
    litryn_typography_store *store = b->result->store;
    const void *made = NULL;
    TRY(paragraph_intern(store, paragraph, &made));
    litryn_typography_context *c = &((litryn_typography_context *)store->contexts.data)[at];
    pool_release(&store->records->paragraphs, c->paragraph_defaults);
    c->paragraph_defaults = made;
    return LITRYN_OK;
}

static litryn_result append_context(builder *b, litryn_authored_handle node, size_t parent,
                                    bool invalid_owner, size_t *out_context)
{
    size_t winners[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    TRY(select_winners(b, winners));
    if (invalid_owner)
    {
        return structure_error(b, node);
    }
    /* A copy of its parent's, the parts it shares copied whole (padding too, so that equal
     * records stay equal bytes and share). */
    const litryn_typography_context *from =
        &((const litryn_typography_context *)b->result->store->contexts.data)[parent];
    staged context;
    memcpy(&context.head, from, sizeof(context.head));
    memcpy(&context.values, from->values, sizeof(context.values));
    memcpy(context.properties, from->properties, sizeof(context.properties));
    context.head.owner = node;
    context.head.identity = b->owner;
    context.head.parent = parent;
    context.head.note = b->note_key;
    context.head.table_ordinal = context.head.table_kind > 1 ? b->cell_ordinal : 0;
    for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
    {
        context.properties[p].route = LITRYN_TYPOGRAPHY_INHERITED;
        context.properties[p].parent_basis = false;
        if (winners[p] != LITRYN_TYPOGRAPHY_NONE)
        {
            const candidate item = ((const candidate *)b->candidates.data)[winners[p]];
            TRY(apply_winner(b, item, parent, &context));
        }
    }
    TRY(gradient_lines(b, winners, &context));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    TRY(commit_context(b, &context, out_context));
    return LITRYN_OK;
}

/* What authored and generated constructs share once their shape is known: nesting, the exact
 * indent step, heading role defaults, and the context with its paragraph scope. */
/* A paragraph property its own styles leave unset is the enclosing text element's, and at the
 * root the document style's (LANGUAGE §6, resolution step 4): every paragraph field but the
 * first-line style, which never inherits (the paragraph box is no field and never inherits). */
static void inherit_paragraph(litryn_publishing_paragraph *into,
                              const litryn_publishing_paragraph *from, bool start_indent)
{
    for (unsigned field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
    {
        const unsigned bit = 1u << field;
        if (field == LITRYN_PUBLISHING_FIRST_LINE_STYLE || field == LITRYN_PUBLISHING_MARKER ||
            field == LITRYN_PUBLISHING_INDENT_AFTER ||
            (field == LITRYN_PUBLISHING_START_INDENT && !start_indent) ||
            !(from->specified & bit) || (into->specified & bit))
        {
            continue;
        }
        litryn_typography_paragraph_field(into, from, field);
        into->specified |= bit;
    }
}

/* A table's start and end indents (LANGUAGE §6 step 4) and its space after, its own or inherited,
 * each `em` of the table's font size: the table stands in the measure the indents leave, and its
 * rows and cells take none of them (finish_context). */
static litryn_result table_lengths(builder *b, litryn_authored_handle node, size_t at)
{
    const litryn_typography_context *context =
        &((const litryn_typography_context *)b->result->store->contexts.data)[at];
    const litryn_publishing_paragraph *d = context->paragraph_defaults;
    litryn_table *table = (litryn_table *)b->result->store->tables.data + b->table;
    const unsigned fields[3] = {LITRYN_PUBLISHING_START_INDENT, LITRYN_PUBLISHING_END_INDENT,
                                LITRYN_PUBLISHING_SPACE_AFTER};
    const litryn_quantity_length values[3] = {d->start_indent, d->end_indent,
                                              d->lengths[LITRYN_PUBLISHING_SPACE_AFTER]};
    litryn_quantity_length *const out[3] = {&table->indent[0], &table->indent[1],
                                            &table->space_after};
    for (size_t k = 0; k < 3; ++k)
    {
        *out[k] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        if (k == 2 &&
            !litryn_publishing_paragraph_default(LITRYN_PUBLISHING_SPACE_AFTER, 0, out[k]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!(d->specified & (1u << fields[k])))
        {
            continue;
        }
        litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
        TRY(litryn_quantity_resolve_em(values[k], context->values->font_size, &outcome, out[k]));
        if (outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
}

/* Adds the enclosing scope's start or end indent (`bit`), its em of that scope's own font size
 * (LANGUAGE §6), to a scope's own; where it has none, nothing. */
static litryn_result add_indent(builder *b, litryn_authored_handle node,
                                const litryn_typography_context *parent, unsigned bit,
                                litryn_quantity_length *own)
{
    const litryn_publishing_paragraph *around = parent->paragraph_defaults;
    if (!(around->specified & bit))
    {
        return LITRYN_OK;
    }
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
    litryn_quantity_length enclosing = {0};
    TRY(litryn_quantity_resolve_em(
        bit == 1u << LITRYN_PUBLISHING_START_INDENT ? around->start_indent : around->end_indent,
        parent->values->font_size, &outcome, &enclosing));
    litryn_quantity sum = {0};
    if (outcome == LITRYN_QUANTITY_EVALUATED)
    {
        const litryn_quantity x = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = *own};
        const litryn_quantity y = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = enclosing};
        TRY(litryn_quantity_binary(x, y, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum));
    }
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *own = sum.as.length;
    return LITRYN_OK;
}

/* add_indent of an enclosing item's; outside an item, nothing. */
static litryn_result add_enclosing(builder *b, litryn_authored_handle node,
                                   const litryn_typography_context *parent, unsigned bit,
                                   litryn_quantity_length *own)
{
    return parent->list_item ? add_indent(b, node, parent, bit, own) : LITRYN_OK;
}

static litryn_result finish_context(builder *b, litryn_authored_handle node, size_t parent,
                                    shape *out_shape, size_t *out_context)
{
    /* A first indent hanging into a start indent of the other unit: their sum, decided once the
     * scope's font size is known. */
    litryn_quantity_length hang = {0};
    bool hang_pending = false;
    bool first_indent_own = false;
    const litryn_typography_context parent_context =
        ((const litryn_typography_context *)b->result->store->contexts.data)[parent];
    if (out_shape->paragraph && parent_context.paragraph_scope && !parent_context.list_item &&
        !parent_context.container)
    {
        return structure_error(b, node);
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* Exact indent: the enclosing item's plus a declared or native default step. */
        const unsigned bit = 1u << LITRYN_PUBLISHING_START_INDENT;
        litryn_quantity_length own = out_shape->paragraph_defaults.start_indent;
        if (out_shape->list_item && !(out_shape->paragraph_defaults.specified & bit))
        {
            own = (litryn_quantity_length){.absolute = {1, 4, false}, .em = {0, 1, false}};
        }
        else if (parent_context.list_item && !(out_shape->paragraph_defaults.specified & bit))
        {
            /* Unset is no quantity: a scope of its own in an item (an equation, a verbatim
             * listing, a \block) adds nothing to the item's indent. */
            own = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        }
        TRY(add_enclosing(b, node, &parent_context, bit, &own));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        out_shape->paragraph_defaults.start_indent = own;
        if (own.absolute.numerator || own.em.numerator)
        {
            out_shape->paragraph_defaults.specified |= bit;
        }
        const unsigned end = 1u << LITRYN_PUBLISHING_END_INDENT;
        if (out_shape->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE &&
            !(out_shape->paragraph_defaults.specified & end))
        {
            /* A quote is indented at both sides alike (LANGUAGE "Built-in looks"). */
            litryn_quantity_length *step = &out_shape->paragraph_defaults.end_indent;
            *step = (litryn_quantity_length){.absolute = {1, 4, false}, .em = {0, 1, false}};
            TRY(add_enclosing(b, node, &parent_context, end, step));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            out_shape->paragraph_defaults.specified |= end;
        }
        /* Its first indent is its own where its own options or styles set it (LANGUAGE §4); its
         * `indent-after` is its element's alone (unindent_next), in no paragraph record. */
        first_indent_own =
            (out_shape->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)) != 0;
        out_shape->paragraph_defaults.specified &= ~(1u << LITRYN_PUBLISHING_INDENT_AFTER);
        out_shape->paragraph_defaults.indent_after = false;
        /* What its own styles leave unset it takes from the enclosing scope; a list item's start
         * indent is the sum above. A table's rows and cells take theirs below. */
        if (out_shape->table_kind < 2)
        {
            inherit_paragraph(&out_shape->paragraph_defaults, parent_context.paragraph_defaults,
                              !out_shape->list_item && !parent_context.list_item);
            own = out_shape->paragraph_defaults.start_indent;
        }
        /* A hanging first line stops at the start edge (LANGUAGE §4): its first indent is
         * never more negative than the start indent it hangs into. A drop cap's paragraph takes
         * no first indent. */
        const litryn_publishing_paragraph *d = &out_shape->paragraph_defaults;
        const litryn_quantity_length first = d->first_indent;
        if ((d->specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)) &&
            ((first.absolute.negative && first.absolute.numerator) ||
             (first.em.negative && first.em.numerator)) &&
            !((d->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && d->drop_cap))
        {
            /* No start indent (an unset one is no valid quantity) leaves nothing to hang into. */
            bool past = !own.absolute.numerator && !own.em.numerator;
            if (!past)
            {
                const litryn_quantity x = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = own};
                const litryn_quantity y = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = first};
                litryn_quantity sum;
                litryn_quantity_outcome outcome;
                TRY(litryn_quantity_binary(x, y, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum));
                /* Past the edge where one part is negative and the other is not positive; an
                 * absolute part against an em one waits for the scope's font size (below). */
                const litryn_quantity_length t = sum.as.length;
                const bool absolute_below = t.absolute.negative && t.absolute.numerator;
                const bool em_below = t.em.negative && t.em.numerator;
                const bool absolute_above = !t.absolute.negative && t.absolute.numerator;
                const bool em_above = !t.em.negative && t.em.numerator;
                past = outcome != LITRYN_QUANTITY_EVALUATED || (absolute_below && !em_above) ||
                       (em_below && !absolute_above);
                if (!past && ((absolute_below && em_above) || (em_below && absolute_above)))
                {
                    hang = t;
                    hang_pending = true;
                }
            }
            if (past)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INDENT_PAST_EDGE, node,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
    }
    if (out_shape->table_kind && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* A table holds no table (LANGUAGE "Where blocks stand"), and its rows and cells take the
         * paragraph properties of what encloses them where their own styles set none, but the
         * table's indents, which place the table itself in its measure (table_indents). */
        if (out_shape->table_kind == 1 && parent_context.table_kind > 1)
        {
            return structure_error(b, node);
        }
        if (out_shape->table_kind > 1)
        {
            for (unsigned field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
            {
                const unsigned bit = 1u << field;
                if ((field == LITRYN_PUBLISHING_START_INDENT ||
                     field == LITRYN_PUBLISHING_FIRST_INDENT ||
                     field == LITRYN_PUBLISHING_END_INDENT) &&
                    parent_context.table_kind == 1)
                {
                    continue;
                }
                if (field == LITRYN_PUBLISHING_INDENT_AFTER)
                {
                    continue; /* Its element's own (LANGUAGE §4). */
                }
                if ((parent_context.paragraph_defaults->specified & bit) &&
                    !(out_shape->paragraph_defaults.specified & bit))
                {
                    litryn_typography_paragraph_field(&out_shape->paragraph_defaults,
                                                      parent_context.paragraph_defaults, field);
                    out_shape->paragraph_defaults.specified |= bit;
                }
            }
        }
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* Its paragraph box (LANGUAGE §6): its own, or the enclosing scope's, which a block
         * with a box draws around all of it. A table, its rows and its cells take none: their
         * boxes are their own. A box in a cell stands in the cell's measure; one inside another
         * box, or in a cell turned a quarter, is not drawn (LANGUAGE "Where blocks stand"). */
        out_shape->paragraph_defaults.box =
            out_shape->table_kind ? 0 : parent_context.paragraph_defaults->box;
        out_shape->paragraph_defaults.box_painted =
            !out_shape->table_kind && parent_context.paragraph_defaults->box_painted;
        /* A footnote's notes stand in its column's footnote area, which takes no box of its
         * own: its rule is its text owner's (litryn_typography_note_rule). */
        const bool note = out_shape->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE;
        for (unsigned k = 0; note && k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if (out_shape->box_set & (1u << k))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_NOTE_BOX,
                              (out_shape->box_library & (1u << k)) ? out_shape->box_at[k]
                                                                   : out_shape->box[k],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
        const bool rule = note && !parent_context.paragraph_defaults->box;
        if (out_shape->box_set || rule)
        {
            const litryn_table_part *cell =
                parent_context.table_kind == 3
                    ? litryn_typography_table_part_at(b->result, parent_context.table_at)
                    : NULL;
            if (out_shape->box_set &&
                (parent_context.paragraph_defaults->box || (cell && (cell->turn & 1u))))
            {
                return structure_error(b, node);
            }
            litryn_paragraph_box box;
            TRY(litryn_typography_box_read(b, out_shape, NULL, LITRYN_TYPOGRAPHY_BOX_PARAGRAPH,
                                           NULL, &box));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            if (rule)
            {
                litryn_publishing_view view;
                TRY(litryn_publishing_get(b->request->publishing, &view));
                if (b->request->story >= view.story_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                litryn_typography_note_rule(&view.stories[b->request->story].notes, &box);
            }
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
            TRY(litryn_vector_append(&b->result->store->boxes, &box, 1));
            out_shape->paragraph_defaults.box = b->result->store->boxes.length;
            out_shape->paragraph_defaults.box_painted = box.paint.paints != 0;
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        TRY(litryn_typography_text_look(b, &out_shape->look, parent, node, out_shape->look_set));
    }
    if (out_shape->position && parent_context.script_depth == UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(append_context(b, node, parent, own_issue(out_shape->info), out_context));
    if (hang_pending)
    {
        /* Both em parts of this paragraph's own font size (LANGUAGE §6). */
        const litryn_typography_context *context =
            &((const litryn_typography_context *)b->result->store->contexts.data)[*out_context];
        litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
        litryn_quantity_length resolved = {0};
        TRY(litryn_quantity_resolve_em(hang, context->values->font_size, &outcome, &resolved));
        if (outcome != LITRYN_QUANTITY_EVALUATED ||
            (resolved.absolute.negative && resolved.absolute.numerator))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INDENT_PAST_EDGE, node,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    if (out_shape->position)
    {
        /* A script in a script is a level deeper (typesetting sets it from the chain). */
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->store->contexts.data)[*out_context];
        context->script_depth = parent_context.script_depth + 1;
        b->result->store->nested_scripts |= context->script_depth > 1;
        litryn_typography_values scripted;
        memcpy(&scripted, context->values, sizeof(scripted));
        scripted.position = out_shape->position;
        TRY(set_values(b, *out_context, &scripted));
    }
    /* Its first-line twin (litryn_typography_context.first_line): an inline context's own
     * properties, the candidates just applied, over its parent's twin. */
    ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].first_line = 0;
    if (!out_shape->paragraph && parent_context.first_line &&
        b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        size_t twin;
        TRY(append_context(b, node, parent_context.first_line - 1, false, &twin));
        litryn_typography_context *contexts = b->result->store->contexts.data;
        contexts[*out_context].first_line = twin + 1;
        contexts[twin].script_depth = contexts[*out_context].script_depth;
        if (contexts[twin].values->position != contexts[*out_context].values->position)
        {
            litryn_typography_values scripted;
            memcpy(&scripted, contexts[twin].values, sizeof(scripted));
            scripted.position = contexts[*out_context].values->position;
            TRY(set_values(b, twin, &scripted));
        }
    }
    if (out_shape->paragraph)
    {
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->store->contexts.data)[*out_context];
        if (!out_shape->paragraph_composition.present && parent_context.paragraph_scope)
        {
            /* Nothing of its own: the enclosing scope's composition, every field (LANGUAGE
             * §6 step 4), as its paragraph properties are. */
            out_shape->paragraph_composition = parent_context.paragraph_composition;
        }
        context->paragraph_scope = *out_context;
        context->paragraph_composition = out_shape->paragraph_composition;
        context->lone_placement = out_shape->align_written ? 0 : out_shape->lone_placement;
        context->title_after = out_shape->title_after;
        /* Held again in the store, which outlives the graph and the build that named it. */
        context->paragraph_style = "";
        if (out_shape->paragraph_style && out_shape->paragraph_style[0])
        {
            TRY(litryn_held_names_copy(&b->result->store->records->names,
                                       out_shape->paragraph_style, &context->paragraph_style));
        }
        context->local_composition = out_shape->local_composition;
        context->list_item = out_shape->list_item;
        context->container = out_shape->container;
        context->first_indent_own = first_indent_own;
        TRY(set_paragraph(b, *out_context, &out_shape->paragraph_defaults));
    }
    /* The paragraph after it takes no inherited first indent where its `indent-after` is false,
     * a heading's, a title's and an author's unless set (LANGUAGE §4); an element only, never one
     * its children copy. */
    ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].unindent_next =
        out_shape->takes_indent_after &&
        (out_shape->indent_after_set
             ? !out_shape->indent_after
             : out_shape->heading_level != 0 ||
                   out_shape->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_TITLE ||
                   out_shape->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_AUTHOR);
    ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].passed_over =
        out_shape->figure || out_shape->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE;
    ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].inner_block =
        out_shape->list ||
        (out_shape->figure && !(out_shape->object_place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED)) ||
        out_shape->equation || out_shape->table_kind == 1 ||
        out_shape->literal == LITRYN_TYPOGRAPHY_LITERAL_LISTING ||
        out_shape->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE;
    if (out_shape->table_kind)
    {
        /* A table's own scope is outside its rows; a row's or cell's is its part. */
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->store->contexts.data)[*out_context];
        context->table_kind = out_shape->table_kind;
        context->table_at =
            out_shape->table_kind == 1 ? (uint32_t)(b->table + 1) : out_shape->table_part;
        context->table_ordinal = out_shape->table_kind > 1 ? b->cell_ordinal : 0;
        if (out_shape->table_kind == 1 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(table_lengths(b, node, *out_context));
        }
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        (out_shape->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE)))
    {
        /* Its first line's style (LANGUAGE §4): the scope's twin, its text with that style's
         * text properties over it; the scope's inline contexts make theirs from it. */
        litryn_vector_clear(&b->candidates);
        TRY(litryn_typography_collect_named_id(b, out_shape->paragraph_defaults.first_line_style,
                                               node, NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        size_t twin;
        TRY(append_context(b, node, *out_context, false, &twin));
        litryn_typography_context *contexts = b->result->store->contexts.data;
        litryn_publishing_paragraph lined;
        memcpy(&lined, contexts[*out_context].paragraph_defaults, sizeof(lined));
        lined.first_line_context = twin + 1;
        TRY(set_paragraph(b, *out_context, &lined));
        TRY(set_paragraph(b, twin, &lined));
        contexts[*out_context].first_line = twin + 1;
        contexts[twin].first_line = 0;
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        (out_shape->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_DROP_CAP_STYLE)))
    {
        /* Its drop cap's style (LANGUAGE §4): a context of the scope's text with that
         * style's text properties over it, which the cap letters take; over the first line's,
         * which holds the cap, when the scope has one. */
        litryn_vector_clear(&b->candidates);
        TRY(litryn_typography_collect_named_id(b, out_shape->paragraph_defaults.drop_cap_style,
                                               node, NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        const size_t first_line =
            ((const litryn_typography_context *)b->result->store->contexts.data)[*out_context]
                .first_line;
        size_t cap;
        TRY(append_context(b, node, first_line ? first_line - 1 : *out_context, false, &cap));
        litryn_typography_context *contexts = b->result->store->contexts.data;
        /* The scope, its cap and its first line's twin hold the same block, which names the
         * cap. */
        litryn_publishing_paragraph capped;
        memcpy(&capped, contexts[*out_context].paragraph_defaults, sizeof(capped));
        capped.drop_cap_context = cap + 1;
        TRY(set_paragraph(b, *out_context, &capped));
        TRY(set_paragraph(b, cap, &capped));
        contexts[cap].first_line = 0;
        if (contexts[*out_context].first_line)
        {
            TRY(set_paragraph(b, contexts[*out_context].first_line - 1, &capped));
        }
    }
    if (out_shape->label_style && out_shape->label_style[0] &&
        b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* Its label's style (LANGUAGE §8): a context of its text with that style's text
         * properties over it, which its generated label takes, as a drop cap's letters take
         * theirs. */
        litryn_vector_clear(&b->candidates);
        /* An unknown style is reported at the value naming it, where the element writes one. */
        TRY(litryn_typography_collect_named_id(
            b, out_shape->label_style,
            litryn_authored_handle_is_valid(out_shape->label_value) ? out_shape->label_value : node,
            NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        size_t label;
        TRY(append_context(b, node, *out_context, false, &label));
        litryn_typography_context *labelled =
            (litryn_typography_context *)b->result->store->contexts.data + label;
        labelled->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_NONE;
        labelled->first_line = 0; /* The label's style is the label's, on any line. */
        out_shape->label_context = label + 1;
    }
    /* A context starts as a copy of its parent's; the structure it stands for is its own. */
    ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].semantic =
        LITRYN_TYPOGRAPHY_SEMANTIC_NONE;
    ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].field_call =
        out_shape->field_call_set ? out_shape->field_call : (litryn_authored_origin){0};
    ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].field_ordinal =
        out_shape->field_ordinal;
    if (out_shape->semantic)
    {
        litryn_typography_store *store = b->result->store;
        litryn_typography_text text = {0};
        litryn_typography_text held = {0};
        size_t at = store->text.length;
        if (out_shape->semantic_text_length)
        {
            TRY(litryn_vector_append(&store->text, out_shape->semantic_text,
                                     out_shape->semantic_text_length));
        }
        TRY(text_intern(store, at, &text));
        const char *label = out_shape->semantic_label ? out_shape->semantic_label : "";
        at = store->text.length;
        TRY(litryn_vector_append(&store->text, label, strlen(label)));
        TRY(text_intern(store, at, &held));
        litryn_typography_context *context =
            &((litryn_typography_context *)store->contexts.data)[*out_context];
        context->semantic = out_shape->semantic;
        context->semantic_label = held;
        context->semantic_text = text.offset;
        context->semantic_text_length = text.length;
        context->semantic_has_text = out_shape->semantic_text != NULL;
    }
    if (out_shape->list)
    {
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->store->contexts.data)[*out_context];
        context->list_depth = parent_context.list_depth + 1;
        context->list_ordered = out_shape->list_ordered;
        context->list_start = out_shape->list_start;
        context->list_native = out_shape->list_native;
    }
    if (out_shape->labelled)
    {
        /* Its label joins the store's text, which the contexts inside it read. */
        litryn_vector *text = &b->result->store->text;
        const size_t start = text->length;
        TRY(out_shape->label_length
                ? litryn_vector_append(text, (const char *)b->generated.data + out_shape->label_at,
                                       out_shape->label_length)
                : LITRYN_OK);
        litryn_typography_text label = {0};
        TRY(text_intern(b->result->store, start, &label));
        ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].item_label =
            label;
    }
    if (out_shape->literal != LITRYN_TYPOGRAPHY_LITERAL_NONE)
    {
        ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].literal =
            out_shape->literal;
    }
    if (out_shape->nobreak)
    {
        ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].nobreak = true;
    }
    return out_shape->today ? litryn_typography_today_text(b, out_shape, *out_context) : LITRYN_OK;
}

/* The scope a text owner's `text-style:` value `style` makes under its text's root context
 * `parent`: a \\block of that style with no option of its own (collect's block). */
static litryn_result text_style_scope(builder *b, litryn_authored_handle style, size_t parent,
                                      size_t *out_context)
{
    if (b->budget == NULL)
    {
        b->owner = (litryn_flow_owner){.domain = LITRYN_FLOW_AUTHORED,
                                       .occurrence = b->result->store->contexts.length};
    }
    shape scope = {.body_entry = LITRYN_TYPOGRAPHY_NONE,
                   .body = litryn_authored_handle_null(),
                   .local_composition = litryn_authored_handle_null(),
                   .own_style = litryn_authored_handle_null(),
                   .label_value = litryn_authored_handle_null()};
    litryn_vector_clear(&b->candidates);
    TRY(litryn_authored_result_node(b->request->authored, style, &scope.info));
    ++b->resolution.work.nodes;
    scope.paragraph = scope.container = true;
    b->shape = &scope;
    b->parent = parent;
    b->note_key = 0;
    TRY(litryn_typography_collect_named_value(
        b, style, &scope.paragraph_defaults, &scope.paragraph_composition, &scope.paragraph_style));
    b->shape = NULL;
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    return finish_context(b, style, parent, &scope, out_context);
}

/* The scope a header's or a footer's text starts in (LANGUAGE "Headers and footers"), under its
 * root context `parent`: its `for: \\header` or `for: \\footer` styles, and what they leave unset
 * 0.85em, centred, or from the start where a paragraph holds a tab, whose first stop centres at
 * the middle and whose second ends at the end. */
static litryn_result margin_text_scope(builder *b, bool footer, size_t parent, size_t *out_context)
{
    if (b->budget == NULL)
    {
        b->owner = (litryn_flow_owner){.domain = LITRYN_FLOW_AUTHORED,
                                       .occurrence = b->result->store->contexts.length};
    }
    const litryn_authored_handle none = litryn_authored_handle_null();
    shape scope = {.body_entry = LITRYN_TYPOGRAPHY_NONE,
                   .body = none,
                   .local_composition = none,
                   .own_style = none,
                   .label_value = none,
                   .paragraph = true,
                   .container = true,
                   .look = {.size = {17, 20}}};
    litryn_vector_clear(&b->candidates);
    b->shape = &scope;
    b->parent = parent;
    b->note_key = 0;
    TRY(litryn_typography_collect_for(b, footer ? "footer" : "header", 0, "", none, none,
                                      &scope.paragraph_defaults, &scope.paragraph_style,
                                      scope.look_set));
    b->shape = NULL;
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!scope.align_written)
    {
        if (!scope.paragraph_composition.present)
        {
            litryn_composition_resolution resolved;
            TRY(litryn_typography_scope_composition(b, NULL, none, &resolved));
            scope.paragraph_composition = resolved.spec;
            scope.paragraph_composition.present = scope.paragraph_composition.optimized = true;
        }
        scope.paragraph_composition.justify = false;
        scope.paragraph_composition.placement = LITRYN_COMPOSITION_PLACE_PARTS;
        litryn_composition_settle(&scope.paragraph_composition);
    }
    if (!(scope.paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_TAB_STOPS)))
    {
        scope.paragraph_defaults.specified |= 1u << LITRYN_PUBLISHING_TAB_STOPS;
        scope.paragraph_defaults.tab_stops = LITRYN_TAB_LIST_EQUATION;
    }
    return finish_context(b, b->root_content, parent, &scope, out_context);
}

litryn_result litryn_typography_contents_entry(builder *b, litryn_authored_handle node, size_t at,
                                               const shape *of, unsigned level, unsigned deep,
                                               size_t *context)
{
    if (at >= b->result->store->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t parent =
        ((const litryn_typography_context *)b->result->store->contexts.data)[at].parent;
    if (parent >= b->result->store->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    shape entry = *of;
    entry.paragraph_defaults = (litryn_publishing_paragraph){0};
    entry.paragraph_style = NULL;
    litryn_vector_clear(&b->candidates);
    b->shape = &entry;
    b->parent = parent;
    b->note_key = 0;
    TRY(litryn_typography_contents_paragraph(b, node, level, &entry));
    b->shape = NULL;
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const unsigned bit = 1u << LITRYN_PUBLISHING_START_INDENT;
    if (deep && !(entry.paragraph_defaults.specified & bit))
    {
        /* A quarter inch a level, in from the indent the contents stands at. */
        const litryn_typography_context outer =
            ((const litryn_typography_context *)b->result->store->contexts.data)[parent];
        litryn_quantity_length *own = &entry.paragraph_defaults.start_indent;
        const unsigned common = deep % 4 == 0 ? 4 : deep % 2 == 0 ? 2 : 1;
        *own = (litryn_quantity_length){.absolute = {deep / common, 4 / common, false},
                                        .em = {0, 1, false}};
        TRY(outer.list_item ? LITRYN_OK : add_indent(b, node, &outer, bit, own));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        entry.paragraph_defaults.specified |= bit;
    }
    return finish_context(b, node, parent, &entry, context);
}

litryn_result litryn_typography_build_authored(builder *b, litryn_authored_handle node,
                                               size_t parent, shape *out_shape, size_t *out_context)
{
    if (b->budget == NULL)
    {
        b->owner = (litryn_flow_owner){.domain = LITRYN_FLOW_AUTHORED,
                                       .occurrence = b->result->store->contexts.length};
    }
    b->shape = out_shape;
    b->parent = parent;
    b->note_key = 0;
    litryn_vector_clear(&b->box_layers); /* No shape before this one reads its box again. */
    TRY(collect(b, node, out_shape));
    b->shape = NULL;
    if (litryn_authored_handle_equal(node, b->root_content))
    {
        TRY(litryn_typography_collect_defaults(b));
        if (b->request->publishing)
        {
            litryn_publishing_view view;
            TRY(litryn_publishing_get(b->request->publishing, &view));
            const litryn_publishing_story *story = &view.stories[b->request->story];
            /* The document style's paragraph properties are the root of paragraph inheritance
             * (LANGUAGE §6): the story's, as the graph resolved them from it. */
            inherit_paragraph(&out_shape->paragraph_defaults, &story->paragraph, true);
        }
    }
    TRY(finish_context(b, node, parent, out_shape, out_context));
    if (litryn_authored_handle_equal(node, b->root_content) && !out_shape->paragraph &&
        b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* The root's text outside any block takes them too (litryn_text_flow paragraph scope 0). */
        TRY(set_paragraph(b, *out_context, &out_shape->paragraph_defaults));
    }
    if (litryn_authored_handle_equal(node, b->root_content) && b->request->publishing &&
        b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        litryn_publishing_view view;
        TRY(litryn_publishing_get(b->request->publishing, &view));
        const litryn_authored_handle style = view.stories[b->request->story].text_style_node;
        const unsigned char margin_text = view.stories[b->request->story].margin_text;
        if (margin_text)
        {
            TRY(margin_text_scope(b, margin_text == LITRYN_PUBLISHING_FOOTER_TEXT, *out_context,
                                  out_context));
        }
        else if (litryn_authored_handle_is_valid(style))
        {
            /* Its owner's `text-style:` (LANGUAGE §4, §6): the text's scope, as a \\block of
             * that style round all of it is; what the root's walk enters is this scope. */
            TRY(text_style_scope(b, style, *out_context, out_context));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_build_baseline(builder *b)
{
    const litryn_typography_baseline *input = &b->request->baseline;
    const litryn_authored_handle none = litryn_authored_handle_null();
    /* Zeroed whole, padding too, so equal records are equal bytes (litryn_typography_pool). */
    staged context;
    memset(&context, 0, sizeof(context));
    context.head.identity = (litryn_flow_owner){.domain = LITRYN_FLOW_BASELINE};
    context.head.owner = none;
    context.head.parent = LITRYN_TYPOGRAPHY_NONE;
    litryn_typography_values *values = &context.values;
    size_t start = b->result->store->text.length;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, input->font_family_length));
    TRY(litryn_vector_append(&b->result->store->text, input->font_family,
                             input->font_family_length));
    TRY(finish_text(b, start, none, LITRYN_TYPOGRAPHY_FONT_FAMILY, &values->font_family));
    start = b->result->store->text.length;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, input->language_length));
    TRY(litryn_vector_append(&b->result->store->text, input->language, input->language_length));
    TRY(finish_text(b, start, none, LITRYN_TYPOGRAPHY_LANGUAGE, &values->language));
    const litryn_quantity quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                                      .as.length = input->font_size};
    bool equal;
    if (litryn_quantity_equal(quantity, quantity, &equal) != LITRYN_OK ||
        input->font_size.em.numerator != 0 || input->font_size.absolute.numerator == 0 ||
        input->font_size.absolute.negative)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                      LITRYN_TYPOGRAPHY_FONT_SIZE);
    }
    if (input->weight > LITRYN_TYPOGRAPHY_WEIGHT_MAX || input->weight == 400)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                      LITRYN_TYPOGRAPHY_FONT_WEIGHT);
    }
    if (input->style != LITRYN_TYPOGRAPHY_NORMAL_STYLE && input->style != LITRYN_TYPOGRAPHY_ITALIC)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                      LITRYN_TYPOGRAPHY_FONT_STYLE);
    }
    if ((input->decoration & ~(LITRYN_TYPOGRAPHY_STRIKE | LITRYN_TYPOGRAPHY_UNDERLINE |
                               LITRYN_TYPOGRAPHY_OVERLINE)) != 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                      LITRYN_TYPOGRAPHY_TEXT_DECORATION);
    }
    values->font_size = input->font_size;
    values->weight = input->weight;
    values->style = input->style;
    values->decoration = input->decoration;
    for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
    {
        litryn_typography_provenance *provenance = &context.properties[p];
        provenance->owner = (litryn_flow_owner){.domain = LITRYN_FLOW_BASELINE};
        provenance->route = LITRYN_TYPOGRAPHY_BASELINE;
        provenance->rank = LITRYN_TYPOGRAPHY_ENGINE_DEFAULT;
        provenance->contribution = LITRYN_TYPOGRAPHY_BASELINE_CONTRIBUTION;
        provenance->baseline_origin = input->origin_id;
        provenance->supplier = provenance->value = provenance->configuration =
            provenance->style_binding = provenance->style_value = none;
    }
    size_t at;
    TRY(commit_context(b, &context, &at));
    litryn_publishing_paragraph unset;
    memset(&unset, 0, sizeof(unset));
    return set_paragraph(b, at, &unset);
}

static litryn_result validate_literal(builder *b, litryn_authored_origin origin,
                                      litryn_authored_handle owner)
{
    const litryn_source *own = litryn_authored_result_origin_source(
        b->request->authored, &origin, b->request->source_id, b->request->source);
    if (!own || !litryn_authored_result_origin_fits(b->request->authored, &origin))
    {
        return structure_error(b, owner);
    }
    litryn_source_cursor cursor;
    TRY(litryn_source_cursor_seek(own, origin.start, &cursor));
    size_t remaining = origin.length;
    litryn_utf8_decoder decoder = {.valid = true};
    while (remaining != 0)
    {
        const unsigned char *bytes;
        size_t length;
        if (!litryn_source_cursor_span(&cursor, &bytes, &length))
        {
            return structure_error(b, owner);
        }
        if (length > remaining)
        {
            length = remaining;
        }
        for (size_t i = 0; i < length; ++i)
        {
            (void)litryn_utf8_decode_byte(&decoder, bytes[i]);
            if (!decoder.valid)
            {
                return structure_error(b, owner);
            }
        }
        b->resolution.work.source_bytes += length;
        litryn_source_cursor_advance(&cursor, length);
        remaining -= length;
    }
    return decoder.have == 0 ? LITRYN_OK : structure_error(b, owner);
}

static litryn_result project_text(builder *b, litryn_authored_handle node, size_t context)
{
    size_t count;
    size_t logical = 0;
    TRY(litryn_authored_result_text_fragment_count(b->request->authored, node, &count));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_typography_fragment fragment = {
            .owner = ((const litryn_typography_context *)b->result->store->contexts.data)[context]
                         .identity,
            .text = node,
            .fragment_index = i,
            .context = context,
            .logical_start = logical};
        TRY(litryn_authored_result_text_fragment(b->request->authored, node, i,
                                                 &fragment.authored));
        switch (fragment.authored.kind)
        {
            case LITRYN_AUTHORED_TEXT_LITERAL_BYTES:
            case LITRYN_AUTHORED_TEXT_VERBATIM:
                TRY(validate_literal(b, fragment.authored.origin, node));
                fragment.logical_length = fragment.authored.origin.length;
                break;
            case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
            {
                unsigned char bytes[4];
                fragment.logical_length = litryn_utf8_encode_scalar(fragment.authored.value, bytes);
                if (fragment.logical_length == 0)
                {
                    return structure_error(b, node);
                }
                break;
            }
            case LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE:
                fragment.logical_length = litryn_space_scalar_length(fragment.authored.value);
                break;
            case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
            case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
            case LITRYN_AUTHORED_TEXT_HARD_BREAK:
                fragment.logical_length = 1;
                break;
            default:
                return structure_error(b, node);
        }
        if (logical > SIZE_MAX - fragment.logical_length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        logical += fragment.logical_length;
        TRY(litryn_vector_append(&b->result->fragments, &fragment, 1));
        ++b->resolution.work.fragments;
    }
    return LITRYN_OK;
}

typedef struct frame
{
    litryn_authored_handle node;
    size_t parent, context, next;
    shape shape;
    bool entered;
} frame;

static litryn_result walk(builder *b, litryn_vector *stack)
{
    while (stack->length != 0)
    {
        frame *top = &((frame *)stack->data)[stack->length - 1];
        if (!top->entered)
        {
            TRY(litryn_typography_build_authored(b, top->node, top->parent, &top->shape,
                                                 &top->context));
            top->entered = true;
            if (top->shape.info.kind == LITRYN_AUTHORED_TEXT)
            {
                TRY(project_text(b, top->node, top->context));
            }
        }
        const size_t count = top->shape.style ? 1 : top->shape.info.child_count;
        if (top->next == count)
        {
            --stack->length;
            continue;
        }
        litryn_authored_handle child;
        if (top->shape.style)
        {
            child = top->shape.body;
        }
        else
        {
            TRY(litryn_authored_result_child(b->request->authored, top->node, top->next, &child));
        }
        ++top->next;
        if (litryn_authored_handle_equal(child, b->configuration) ||
            (litryn_authored_handle_equal(top->node, b->root_content) && root_style(b, child)))
        {
            continue; /* The document's configuration and its style declarations decide, not show.
                       */
        }
        const frame next = {.node = child, .parent = top->context};
        TRY(litryn_vector_append(stack, &next, 1));
    }
    return LITRYN_OK;
}

/* A `\\style` declaration directly at the root: read through the document style, never laid out. */
static bool root_style(builder *b, litryn_authored_handle child)
{
    litryn_authored_node_info n;
    char spelled[8] = {0};
    bool fits = false;
    return litryn_authored_result_node(b->request->authored, child, &n) == LITRYN_OK &&
           n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
           litryn_typography_name(b, child, spelled, sizeof(spelled), &fits) == LITRYN_OK && fits &&
           !strcmp(spelled, "style");
}

/* Whether the root's own issues refuse it. With a publication, a later \\document is the problem
 * of that declaration, which its graph left out, and the root reads as written without it
 * (LANGUAGE §7). */
static litryn_result root_issue(builder *b, litryn_authored_handle root,
                                litryn_authored_node_info info, bool *out)
{
    *out = own_issue(info);
    for (size_t i = 0; *out && b->request->publishing && i < info.issue_count; ++i)
    {
        litryn_authored_issue issue;
        TRY(litryn_authored_result_issue(b->request->authored, root, i, &issue));
        if (issue.domain != LITRYN_AUTHORED_ISSUE_LOWERING ||
            issue.code != LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT)
        {
            return LITRYN_OK;
        }
    }
    if (*out && b->request->publishing)
    {
        info.issue_count = 0;
        info.flags &= ~(litryn_u32)(LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_HAS_ISSUES);
        *out = own_issue(info);
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_build_root(builder *b)
{
    const litryn_authored_result *authored = b->request->authored;
    const litryn_authored_handle root = litryn_authored_result_root(authored);
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, root, &info));
    bool refused = false;
    TRY(root_issue(b, root, info, &refused));
    if (refused)
    {
        return structure_error(b, root);
    }
    litryn_authored_reference body;
    TRY(litryn_authored_result_reference(authored, root, 0, &body));
    if (body.kind != LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT)
    {
        return structure_error(b, root);
    }
    b->root_content = body.target;
    litryn_document_config config;
    if (b->request->publishing)
    {
        TRY(litryn_publishing_bind(b->request->publishing, b->request->source,
                                   b->request->source_id, authored, b->request->story,
                                   &b->root_content));
        TRY(litryn_document_config_publishing(b->request->source, b->request->source_id, authored,
                                              b->budget, b->request->publishing, b->request->story,
                                              &config));
    }
    else
    {
        TRY(litryn_document_config_collect(b->request->source, b->request->source_id, authored,
                                           b->budget, &config));
    }
    ++b->resolution.work.configuration_queries;
    b->resolution.work.configuration_options += config.options;
    b->resolution.work.source_bytes += config.source_bytes;
    b->resolution.work.name_queries += config.options;
    if (config.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        litryn_typography_outcome outcome = LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE;
        if (config.outcome == LITRYN_DOCUMENT_CONFIG_STRUCTURE)
        {
            outcome = LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE;
        }
        else if (config.outcome == LITRYN_DOCUMENT_CONFIG_TYPE)
        {
            outcome = LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR;
        }
        else if (config.outcome == LITRYN_DOCUMENT_CONFIG_CONFLICT)
        {
            outcome = LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION;
        }
        return refuse(b, outcome, config.subject, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    b->configuration = config.declaration;
    b->style_binding = config.style_binding;
    b->style_value = config.style_value;
    return LITRYN_OK;
}

static litryn_result build(builder *b, litryn_vector *stack)
{
    const litryn_authored_result *authored = b->request->authored;
    TRY(litryn_typography_build_root(b));
    TRY(litryn_typography_build_baseline(b));
    litryn_authored_handle node = b->root_content;
    size_t parent = 0;
    for (size_t i = 0; i < b->request->path_length; ++i)
    {
        shape current_shape;
        size_t context;
        TRY(litryn_typography_build_authored(b, node, parent, &current_shape, &context));
        const litryn_typography_edge edge = b->request->path[i];
        if (edge.entry)
        {
            if (!current_shape.style || edge.index != current_shape.body_entry)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            node = current_shape.body;
        }
        else
        {
            if (current_shape.style || edge.index >= current_shape.info.child_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(litryn_authored_result_child(authored, node, edge.index, &node));
        }
        parent = context;
        ++b->resolution.work.ancestry_edges;
    }
    const frame first = {.node = node, .parent = parent};
    TRY(litryn_vector_append(stack, &first, 1));
    return walk(b, stack);
}

static void records_drop(litryn_typography_records *r)
{
    if (r == NULL || --r->references != 0)
    {
        return;
    }
    pool_destroy(&r->properties);
    pool_destroy(&r->paragraphs);
    pool_destroy(&r->values);
    litryn_held_names_destroy(&r->names);
    litryn_tab_table_destroy(&r->tab_lists);
    litryn_stop_table_destroy(&r->stop_lists);
    litryn_protrusion_tables_destroy(&r->protrusion);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_typography_records));
}

static litryn_result records_create(litryn_allocator allocator, bool distinct,
                                    const litryn_publishing *graph, litryn_typography_records **out)
{
    litryn_typography_records *r = NULL;
    const litryn_result status =
        litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_typography_records), (void **)&r);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *r = (litryn_typography_records){.allocator = allocator, .references = 1};
    *out = r;
    pool_init(&r->properties, allocator,
              LITRYN_TYPOGRAPHY_PROPERTY_COUNT * sizeof(litryn_typography_provenance));
    pool_init(&r->paragraphs, allocator, sizeof(litryn_publishing_paragraph));
    pool_init(&r->values, allocator, sizeof(litryn_typography_values));
    litryn_held_names_init(&r->names, allocator);
    r->properties.distinct = r->paragraphs.distinct = r->values.distinct = distinct;
    litryn_result made = litryn_tab_table_init(&r->tab_lists, allocator);
    if (made == LITRYN_OK)
    {
        made = litryn_stop_table_init(&r->stop_lists, allocator);
    }
    if (made == LITRYN_OK)
    {
        made = litryn_protrusion_tables_init(&r->protrusion, allocator);
    }
    if (made == LITRYN_OK && graph)
    {
        made = litryn_tab_table_copy(&r->tab_lists, litryn_publishing_tab_lists(graph));
    }
    if (made == LITRYN_OK && graph)
    {
        made = litryn_stop_table_copy(&r->stop_lists, litryn_publishing_stop_lists(graph));
    }
    return made;
}

/* A store's own vectors, empty. */
static litryn_result store_vectors(litryn_typography_store *store, litryn_allocator allocator)
{
    litryn_result made =
        litryn_vector_init(&store->contexts, allocator, sizeof(litryn_typography_context),
                           _Alignof(litryn_typography_context));
    if (made == LITRYN_OK)
    {
        made = litryn_vector_init(&store->boxes, allocator, sizeof(litryn_paragraph_box),
                                  _Alignof(litryn_paragraph_box));
    }
    if (made == LITRYN_OK)
    {
        made = litryn_vector_init(&store->tables, allocator, sizeof(litryn_table),
                                  _Alignof(litryn_table));
    }
    if (made == LITRYN_OK)
    {
        made = litryn_vector_init(&store->table_parts, allocator, sizeof(litryn_table_part),
                                  _Alignof(litryn_table_part));
    }
    if (made == LITRYN_OK)
    {
        made = litryn_vector_init(&store->table_widths, allocator, sizeof(litryn_table_width),
                                  _Alignof(litryn_table_width));
    }
    if (made == LITRYN_OK)
    {
        made = litryn_vector_init(&store->table_cells, allocator, sizeof(litryn_table_cell),
                                  _Alignof(litryn_table_cell));
    }
    if (made == LITRYN_OK)
    {
        made = litryn_vector_init(&store->gradients, allocator, sizeof(litryn_gradient),
                                  _Alignof(litryn_gradient));
    }
    return made != LITRYN_OK ? made : litryn_vector_init(&store->text, allocator, 1, 1);
}

static litryn_result store_create(litryn_allocator allocator, bool distinct,
                                  const litryn_publishing *graph, litryn_typography_store **out)
{
    litryn_typography_store *store = NULL;
    const litryn_result status = litryn_allocate(
        allocator, sizeof(*store), _Alignof(litryn_typography_store), (void **)&store);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *store = (litryn_typography_store){.allocator = allocator, .references = 1};
    *out = store;
    const litryn_result made = records_create(allocator, distinct, graph, &store->records);
    return made != LITRYN_OK ? made : store_vectors(store, allocator);
}

litryn_result litryn_typography_store_rename(litryn_typography_store *store,
                                             const litryn_typography_provenance *properties,
                                             litryn_typography_rename_fn rename, void *user,
                                             const litryn_typography_provenance **out)
{
    *out = properties;
    if (!properties)
    {
        return LITRYN_OK;
    }
    /* Copied whole, padding too, so equal records stay equal bytes. */
    litryn_typography_provenance renamed[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    memcpy(renamed, properties, sizeof(renamed));
    bool any = false;
    for (size_t i = 0; i < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++i)
    {
        litryn_authored_handle *named[] = {&renamed[i].supplier, &renamed[i].value,
                                           &renamed[i].configuration, &renamed[i].style_binding,
                                           &renamed[i].style_value};
        for (size_t k = 0; k < sizeof(named) / sizeof(named[0]); ++k)
        {
            any |= litryn_authored_handle_is_valid(*named[k]) && rename(user, named[k]);
        }
    }
    const void *interned = properties;
    const litryn_result status =
        any ? pool_intern(&store->records->properties, renamed, &interned) : LITRYN_OK;
    *out = interned;
    return status;
}

litryn_result litryn_typography_store_derive(const litryn_typography_store *base, size_t contexts,
                                             litryn_typography_store **out)
{
    if (base == NULL || out == NULL || contexts > base->contexts.length ||
        base->records->properties.distinct)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    litryn_typography_store *store = NULL;
    litryn_result made = litryn_allocate(base->allocator, sizeof(*store),
                                         _Alignof(litryn_typography_store), (void **)&store);
    if (made != LITRYN_OK)
    {
        return made;
    }
    *store = (litryn_typography_store){.allocator = base->allocator,
                                       .references = 1,
                                       .records = base->records,
                                       .nested_scripts = base->nested_scripts};
    ++base->records->references;
    made = store_vectors(store, base->allocator);
#define COPY(name, count) \
    made = made == LITRYN_OK ? litryn_vector_reserve_exact(&store->name, (count)) : made; \
    made = made == LITRYN_OK ? litryn_vector_append(&store->name, base->name.data, (count)) : made
    COPY(contexts, contexts);
    COPY(text, base->text.length);
#undef COPY
    if (made == LITRYN_OK && base->string_slots)
    {
        made = litryn_allocate(base->allocator, base->string_slots * sizeof(*store->strings),
                               _Alignof(litryn_typography_string), (void **)&store->strings);
        if (made == LITRYN_OK)
        {
            memcpy(store->strings, base->strings, base->string_slots * sizeof(*store->strings));
            store->string_slots = base->string_slots;
            store->string_count = base->string_count;
        }
    }
    if (made != LITRYN_OK)
    {
        litryn_typography_store_drop(store);
        return made;
    }
    *out = store;
    return LITRYN_OK;
}

litryn_typography_numbered litryn_typography_store_numbered(const litryn_typography_store *store)
{
    return (litryn_typography_numbered){.boxes = store->boxes.length,
                                        .tables = store->tables.length,
                                        .table_parts = store->table_parts.length,
                                        .table_widths = store->table_widths.length,
                                        .table_cells = store->table_cells.length,
                                        .gradients = store->gradients.length};
}

litryn_result litryn_typography_store_take(litryn_typography_store *store,
                                           const litryn_typography_store *from,
                                           const litryn_typography_numbered *start,
                                           const litryn_typography_numbered *end)
{
    if (store == NULL || from == NULL || start == NULL || end == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_vector *sources[] = {&from->boxes,        &from->tables,      &from->table_parts,
                                      &from->table_widths, &from->table_cells, &from->gradients};
    litryn_vector *targets[] = {&store->boxes,        &store->tables,      &store->table_parts,
                                &store->table_widths, &store->table_cells, &store->gradients};
    const size_t starts[] = {start->boxes,        start->tables,      start->table_parts,
                             start->table_widths, start->table_cells, start->gradients};
    const size_t ends[] = {end->boxes,        end->tables,      end->table_parts,
                           end->table_widths, end->table_cells, end->gradients};

    enum
    {
        KINDS = sizeof(starts) / sizeof(*starts)
    };

    for (size_t k = 0; k < KINDS; ++k)
    {
        if (starts[k] > ends[k] || ends[k] > sources[k]->length || targets[k]->length != starts[k])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t k = 0; k < KINDS; ++k)
    {
        const litryn_result made = litryn_vector_reserve(targets[k], ends[k]);
        if (made != LITRYN_OK)
        {
            return made;
        }
    }
    for (size_t k = 0; k < KINDS; ++k)
    {
        if (ends[k] > starts[k])
        {
            /* Reserved: it cannot fail. */
            (void)litryn_vector_append(targets[k],
                                       (const unsigned char *)sources[k]->data +
                                           starts[k] * sources[k]->element_size,
                                       ends[k] - starts[k]);
        }
    }
    return LITRYN_OK;
}

bool litryn_typography_gradients_equal(const litryn_typography_store *a,
                                       const litryn_typography_store *b, size_t start, size_t end)
{
    if (end > a->gradients.length || end > b->gradients.length)
    {
        return false;
    }
    const litryn_gradient *x = a->gradients.data;
    const litryn_gradient *y = b->gradients.data;
    for (size_t i = start; i < end; ++i)
    {
        if (!litryn_gradient_equal(&x[i], &y[i]))
        {
            return false;
        }
    }
    return true;
}

size_t litryn_typography_basis(const litryn_typography_context *contexts, size_t count, size_t at,
                               litryn_typography_property property)
{
    /* A parent stands before its child, so each step goes down and the walk ends. */
    while (at < count && contexts[at].properties[property].route == LITRYN_TYPOGRAPHY_INHERITED)
    {
        if (contexts[at].parent >= at)
        {
            return LITRYN_TYPOGRAPHY_NONE;
        }
        at = contexts[at].parent;
    }
    return at < count && contexts[at].properties[property].parent_basis ? contexts[at].parent
                                                                        : LITRYN_TYPOGRAPHY_NONE;
}

/* Its strings as litryn_typography_store_strings gives them: its text's length, its text, and the
 * table cutting it into strings, which equal bytes cut into other strings would not match. */
litryn_result litryn_typography_store_strings(const litryn_typography_store *s, litryn_vector *out)
{
    const size_t length = s->text.length;
    litryn_result status = litryn_vector_append(out, &length, sizeof(length));
    status = status == LITRYN_OK ? litryn_vector_append(out, s->text.data, length) : status;
    return status == LITRYN_OK
               ? litryn_vector_append(out, s->strings, s->string_slots * sizeof(*s->strings))
               : status;
}

bool litryn_typography_store_same_strings(const litryn_typography_store *s, const void *strings,
                                          size_t bytes)
{
    const unsigned char *at = strings;
    if (!s || !at)
    {
        return false;
    }
    const size_t length = s->text.length;
    const size_t table = s->string_slots * sizeof(*s->strings);
    return bytes == sizeof(length) + length + table && !memcmp(at, &length, sizeof(length)) &&
           (!length || !memcmp(at + sizeof(length), s->text.data, length)) &&
           (!table || !memcmp(at + sizeof(length) + length, s->strings, table));
}

/* A records set's bytes; none for none (a store whose records were not made). */
static size_t records_bytes(const litryn_typography_records *r)
{
    return r ? pool_bytes(&r->properties) + pool_bytes(&r->paragraphs) + pool_bytes(&r->values) +
                   litryn_held_names_bytes(&r->names) + litryn_tab_table_bytes(&r->tab_lists) +
                   litryn_stop_table_bytes(&r->stop_lists) +
                   litryn_protrusion_tables_bytes(&r->protrusion)
             : 0;
}

size_t litryn_typography_store_bytes(const litryn_typography_store *s)
{
    return s ? sizeof(*s) + s->contexts.capacity * s->contexts.element_size + s->text.capacity +
                   s->string_slots * sizeof(litryn_typography_string) +
                   s->boxes.capacity * s->boxes.element_size +
                   s->tables.capacity * s->tables.element_size +
                   s->table_parts.capacity * s->table_parts.element_size +
                   s->table_widths.capacity * s->table_widths.element_size +
                   s->table_cells.capacity * s->table_cells.element_size +
                   s->gradients.capacity * s->gradients.element_size + records_bytes(s->records)
             : 0;
}

const litryn_publishing_paragraph litryn_typography_no_paragraph;

litryn_result litryn_typography_paragraph_intern(const litryn_typography_result *result,
                                                 const litryn_publishing_paragraph *block,
                                                 const litryn_publishing_paragraph **out)
{
    if (!result || !result->store || !block || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const void *made = NULL;
    const litryn_result status = paragraph_intern(result->store, block, &made);
    *out = status == LITRYN_OK ? made : NULL;
    return status;
}

void litryn_typography_context_hold(const litryn_typography_context *context)
{
    pool_hold(context->properties);
    pool_hold(context->values);
    litryn_typography_paragraph_hold(context->paragraph_defaults);
}

void litryn_typography_paragraph_hold(const litryn_publishing_paragraph *block)
{
    if (block != &litryn_typography_no_paragraph)
    {
        pool_hold(block);
    }
}

void litryn_typography_paragraph_release(const litryn_typography_result *result,
                                         const litryn_publishing_paragraph *block)
{
    if (result && result->store && block != &litryn_typography_no_paragraph)
    {
        pool_release(&result->store->records->paragraphs, block);
    }
}

size_t litryn_typography_store_holders(const void *record)
{
    return record && record != &litryn_typography_no_paragraph ? head_of(record)->refs : 0;
}

const litryn_typography_store *litryn_typography_store_of(const litryn_typography_result *result)
{
    return result ? result->store : NULL;
}

void litryn_typography_store_hold(const litryn_typography_store *store)
{
    if (store)
    {
        ++((litryn_typography_store *)(void *)store)->references;
    }
}

struct litryn_typography_identity
{
    litryn_allocator allocator;
    size_t references;
    litryn_typography_store *store; /* The store it is now, if that lives; not held. */
};

const litryn_typography_identity *
litryn_typography_store_identity(const litryn_typography_store *store)
{
    return store ? store->identity : NULL;
}

static bool movable(const litryn_typography_identity *own)
{
    return own != NULL && own->references == 1;
}

/* Whether `allocator` frees what `identity` was made with: holders share only such an identity. */
static bool shareable(const litryn_typography_identity *identity, litryn_allocator allocator)
{
    return identity->allocator.user == allocator.user &&
           identity->allocator.allocate == allocator.allocate &&
           identity->allocator.deallocate == allocator.deallocate;
}

litryn_result litryn_typography_identity_reserve(litryn_allocator allocator,
                                                 const litryn_typography_store *store,
                                                 const litryn_typography_identity *own,
                                                 litryn_typography_identity **spare)
{
    if (store == NULL || spare == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *spare = NULL;
    if (store->identity != NULL || (movable(own) && shareable(own, allocator)))
    {
        return LITRYN_OK;
    }
    litryn_typography_identity *made = NULL;
    const litryn_result status = litryn_allocate(
        allocator, sizeof(*made), _Alignof(litryn_typography_identity), (void **)&made);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *made = (litryn_typography_identity){.allocator = allocator, .references = 1};
    *spare = made;
    return LITRYN_OK;
}

const litryn_typography_identity *
litryn_typography_identity_take(litryn_allocator allocator, const litryn_typography_store *store,
                                const litryn_typography_identity *own,
                                litryn_typography_identity *spare)
{
    litryn_typography_store *s = (litryn_typography_store *)(void *)store;
    litryn_typography_identity *mine = (litryn_typography_identity *)(void *)own;
    if (s->identity != NULL)
    {
        litryn_typography_identity *held = shareable(s->identity, allocator) ? s->identity : NULL;
        if (held != NULL)
        {
            ++held->references;
        }
        litryn_typography_identity_drop(mine);
        litryn_typography_identity_drop(spare);
        return held;
    }
    if (movable(mine) && shareable(mine, allocator))
    {
        /* Its only holder leaves its store for this one. */
        litryn_typography_identity_drop(spare);
        spare = mine;
        if (spare->store != NULL)
        {
            spare->store->identity = NULL;
        }
    }
    else
    {
        litryn_typography_identity_drop(mine);
    }
    spare->store = s;
    s->identity = spare;
    return spare;
}

void litryn_typography_identity_drop(const litryn_typography_identity *identity)
{
    litryn_typography_identity *i = (litryn_typography_identity *)(void *)identity;
    if (i != NULL && --i->references == 0)
    {
        if (i->store != NULL)
        {
            i->store->identity = NULL;
        }
        litryn_deallocate(i->allocator, i, sizeof(*i), _Alignof(litryn_typography_identity));
    }
}

void litryn_typography_store_drop(const litryn_typography_store *store)
{
    litryn_typography_store *s = (litryn_typography_store *)(void *)store;
    if (s == NULL || --s->references != 0)
    {
        return;
    }
    if (s->identity != NULL)
    {
        s->identity->store = NULL;
    }
    litryn_vector_destroy(&s->contexts);
    litryn_vector_destroy(&s->boxes);
    litryn_vector_destroy(&s->tables);
    litryn_vector_destroy(&s->table_parts);
    litryn_vector_destroy(&s->table_widths);
    litryn_vector_destroy(&s->table_cells);
    litryn_vector_destroy(&s->gradients);
    litryn_vector_destroy(&s->text);
    litryn_deallocate(s->allocator, s->strings, s->string_slots * sizeof(*s->strings),
                      _Alignof(litryn_typography_string));
    records_drop(s->records);
    litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_typography_store));
}

const litryn_typography_context *litryn_typography_store_contexts(const litryn_typography_store *s,
                                                                  size_t *count)
{
    *count = s ? s->contexts.length : 0;
    return s ? s->contexts.data : NULL;
}

const litryn_tab_table *litryn_typography_tab_lists(const litryn_typography_result *result)
{
    return result && result->store ? &result->store->records->tab_lists : NULL;
}

const litryn_protrusion_tables *
litryn_typography_protrusion_tables(const litryn_typography_result *result)
{
    return result && result->store ? &result->store->records->protrusion : NULL;
}

const litryn_stop_table *litryn_typography_stop_lists(const litryn_typography_result *result)
{
    return result && result->store ? &result->store->records->stop_lists : NULL;
}

const unsigned char *litryn_typography_store_text(const litryn_typography_store *s, size_t *length)
{
    *length = s ? s->text.length : 0;
    return s ? s->text.data : NULL;
}

litryn_result litryn_typography_resolve(litryn_allocator allocator,
                                        const litryn_typography_request *request,
                                        litryn_typography_resolution *out)
{
    if (request == NULL || out == NULL || !litryn_allocator_is_valid(allocator) ||
        request->source == NULL || request->authored == NULL ||
        (request->path_length != 0 && request->path == NULL) ||
        (request->baseline.font_family_length != 0 && request->baseline.font_family == NULL) ||
        (request->baseline.language_length != 0 && request->baseline.language == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_result_validate_source(
        request->authored, 0, request->source_id, request->source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_typography_result *result = NULL;
    status = litryn_allocate(allocator, sizeof(*result), _Alignof(litryn_typography_result),
                             (void **)&result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *result = (litryn_typography_result){
        .allocator = allocator, .authored = request->authored, .has_source = true};
    builder b = {.request = request,
                 .result = result,
                 .resolution = {.outcome = LITRYN_TYPOGRAPHY_RESOLVED,
                                .subject = litryn_authored_handle_null(),
                                .property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT}};
    litryn_held_text_init(&b.names, allocator);
    litryn_vector stack = {0};
    status = litryn_authored_result_source(request->authored, 0, &result->source);
    if (status == LITRYN_OK)
    {
        status =
            store_create(allocator, request->distinct_records, request->publishing, &result->store);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&result->fragments, allocator, sizeof(litryn_typography_fragment),
                               _Alignof(litryn_typography_fragment));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.candidates, allocator, sizeof(candidate), _Alignof(candidate));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.matching, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.box_layers, allocator, sizeof(litryn_typography_box_layer),
                                    _Alignof(litryn_typography_box_layer));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.box_order, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.separators, allocator, sizeof(litryn_authored_handle),
                                    _Alignof(litryn_authored_handle));
    }
    for (size_t k = 0; k < 2 && status == LITRYN_OK; ++k)
    {
        status = litryn_vector_init(&b.spanned[k], allocator, sizeof(litryn_table_spanned),
                                    _Alignof(litryn_table_spanned));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&stack, allocator, sizeof(frame), _Alignof(frame));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b, &stack);
    }
    litryn_vector_destroy(&stack);
    litryn_vector_destroy(&b.candidates);
    litryn_vector_destroy(&b.matching);
    litryn_vector_destroy(&b.box_layers);
    litryn_vector_destroy(&b.box_order);
    litryn_vector_destroy(&b.separators);
    litryn_vector_destroy(&b.spanned[0]);
    litryn_vector_destroy(&b.spanned[1]);
    litryn_held_text_destroy(&b.names);
    if (status == LITRYN_OK && b.resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        b.resolution.result = result;
    }
    else
    {
        litryn_typography_destroy(result);
    }
    if (status == LITRYN_OK)
    {
        *out = b.resolution;
    }
    return status;
}

void litryn_typography_destroy(litryn_typography_result *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_typography_store_drop(result->store);
    litryn_vector_destroy(&result->fragments);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_typography_result));
}

bool litryn_typography_nested_scripts(const litryn_typography_result *result)
{
    return result != NULL && result->store->nested_scripts;
}

size_t litryn_typography_context_count(const litryn_typography_result *result)
{
    return result == NULL ? 0 : result->store->contexts.length;
}

size_t litryn_typography_fragment_count(const litryn_typography_result *result)
{
    return result == NULL ? 0 : result->fragments.length;
}

const unsigned char *litryn_typography_semantic_text(const litryn_typography_result *result,
                                                     const litryn_typography_context *context)
{
    return (const unsigned char *)result->store->text.data + context->semantic_text;
}

const char *litryn_typography_semantic_label(const litryn_typography_result *result,
                                             const litryn_typography_context *context,
                                             size_t *length)
{
    *length = context->semantic_label.length;
    return (const char *)result->store->text.data + context->semantic_label.offset;
}

litryn_result litryn_typography_get_context(const litryn_typography_result *result, size_t index,
                                            litryn_typography_context *out)
{
    if (result == NULL || out == NULL || index >= result->store->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_typography_context *)result->store->contexts.data)[index];
    return LITRYN_OK;
}

const litryn_typography_context *
litryn_typography_context_at(const litryn_typography_result *result, size_t index)
{
    return result && index < result->store->contexts.length
               ? &((const litryn_typography_context *)result->store->contexts.data)[index]
               : NULL;
}

/* The outermost \\nobreak context holding `index` (its text's contexts inherit `nobreak`), or
 * SIZE_MAX outside one. */
static size_t nobreak_body(const litryn_typography_result *result, size_t index)
{
    size_t body = SIZE_MAX;
    const size_t count = result ? result->store->contexts.length : 0;
    for (size_t at = index, steps = 0; at < count && steps < count; ++steps)
    {
        const litryn_typography_context *c =
            &((const litryn_typography_context *)result->store->contexts.data)[at];
        if (!c->nobreak)
        {
            break;
        }
        body = at;
        if (c->parent == at)
        {
            break;
        }
        at = c->parent;
    }
    return body;
}

bool litryn_typography_nobreak_joins(const litryn_typography_result *result, size_t before,
                                     size_t after)
{
    const size_t body = nobreak_body(result, before);
    return body != SIZE_MAX && body == nobreak_body(result, after);
}

litryn_result litryn_typography_get_fragment(const litryn_typography_result *result, size_t index,
                                             litryn_typography_fragment *out)
{
    if (result == NULL || out == NULL || index >= result->fragments.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_typography_fragment *)result->fragments.data)[index];
    return LITRYN_OK;
}

litryn_result litryn_typography_get_text(const litryn_typography_result *result,
                                         litryn_typography_text text, const char **out)
{
    if (result == NULL || out == NULL || text.offset > result->store->text.length ||
        text.length > result->store->text.length - text.offset)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (const char *)result->store->text.data + text.offset;
    return LITRYN_OK;
}

const litryn_authored_result *litryn_typography_authored(const litryn_typography_result *result)
{
    return result == NULL ? NULL : result->authored;
}

litryn_result litryn_typography_source(const litryn_typography_result *result,
                                       litryn_authored_source_entry *out)
{
    if (result == NULL || out == NULL || !result->has_source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = result->source;
    return LITRYN_OK;
}

litryn_result litryn_typography_build_init(builder *b, litryn_allocator allocator,
                                           litryn_allocator contexts)
{
    return litryn_typography_build_init_on(b, allocator, contexts, NULL);
}

litryn_result litryn_typography_build_init_on(builder *b, litryn_allocator allocator,
                                              litryn_allocator contexts,
                                              litryn_typography_store *store)
{
    litryn_typography_result *r = NULL;
    const litryn_result made =
        litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_typography_result), (void **)&r);
    if (made != LITRYN_OK)
    {
        litryn_typography_store_drop(store);
        return made;
    }
    *r = (litryn_typography_result){.allocator = allocator,
                                    .authored = b->request->authored,
                                    .has_source = b->request->authored != NULL,
                                    .store = store};
    b->result = r;
    b->last_properties = NULL;
    if (!store)
    {
        TRY(store_create(contexts, b->request->distinct_records, b->request->publishing,
                         &r->store));
    }
    TRY(litryn_vector_init(&r->fragments, allocator, sizeof(litryn_typography_fragment),
                           _Alignof(litryn_typography_fragment)));
    TRY(litryn_vector_init(&b->candidates, allocator, sizeof(candidate), _Alignof(candidate)));
    TRY(litryn_vector_init(&b->matching, allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b->box_layers, allocator, sizeof(litryn_typography_box_layer),
                           _Alignof(litryn_typography_box_layer)));
    TRY(litryn_vector_init(&b->box_order, allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b->separators, allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    for (size_t k = 0; k < 2; ++k)
    {
        TRY(litryn_vector_init(&b->spanned[k], allocator, sizeof(litryn_table_spanned),
                               _Alignof(litryn_table_spanned)));
    }
    TRY(litryn_vector_init(&b->figure_alt, allocator, 1, 1));
    TRY(litryn_vector_init(&b->generated, allocator, 1, 1));
    litryn_held_text_init(&b->names, allocator);
    TRY(litryn_vector_init(&b->field_calls, allocator, sizeof(field_call), _Alignof(field_call)));
    if (b->request->authored != NULL)
    {
        TRY(litryn_authored_result_source(b->request->authored, 0, &r->source));
    }
    return LITRYN_OK;
}

static bool setting_text(const litryn_content_value *value, litryn_content_handle node,
                         const char *key, char *out, size_t capacity)
{
    litryn_content_setting s;
    if (!litryn_content_setting_find(value, node, key, &s) || s.text_length >= capacity)
    {
        return false;
    }
    if (s.text_length) /* An empty setting's text is NULL. */
    {
        memcpy(out, s.text, s.text_length);
    }
    out[s.text_length] = 0;
    return true;
}

/* A setting's text held whole in the builder's names: "" when it has none. */
litryn_result litryn_typography_setting_name(builder *b, const litryn_content_value *value,
                                             litryn_content_handle node, const char *key,
                                             const char **out)
{
    litryn_content_setting s;
    *out = "";
    return litryn_content_setting_find(value, node, key, &s)
               ? litryn_held_text_hold(&b->names, s.text, s.text_length, out)
               : LITRYN_OK;
}

static litryn_result native_style(builder *b, const litryn_content_value *value,
                                  litryn_content_handle node, litryn_content_node info, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    const char *id = "";
    if (info.style_name_length)
    {
        if (!b->request->publishing || info.property_count)
        {
            return structure_error(b, none);
        }
        TRY(litryn_held_text_hold(&b->names, info.style_name, info.style_name_length, &id));
    }
    if (!info.paragraph_style)
    {
        return litryn_typography_collect_named_id(b, id, none, NULL);
    }
    if (!b->request->publishing)
    {
        return structure_error(b, none);
    }
    /* doc.block, as \block (collect): a paragraph scope whose body is block text (LANGUAGE
     * §9, `takes: blocks`), so headings, lists, tables, figures, equations and blocks, authored
     * or generated, stand in it as in a story. */
    out->style = out->paragraph = out->container = true;
    if (id[0])
    {
        out->paragraph_style = id;
        TRY(litryn_typography_collect_named_id(b, id, none, &out->paragraph_defaults));
    }
    litryn_composition_resolution composition = {0};
    TRY(litryn_typography_scope_composition(b, id[0] ? id : NULL, none, &composition));
    litryn_document_config_outcome outcome = composition.outcome;
    for (size_t i = 0; i < info.setting_count && outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_setting s;
        TRY(litryn_content_setting_at(value, node, i, &s));
        static const char prefix[] = "composition.";
        if (strncmp(s.key, prefix, sizeof(prefix) - 1))
        {
            return structure_error(b, none);
        }
        const char *path = s.key + sizeof(prefix) - 1;
        const bool symbol = s.kind == LITRYN_CONTENT_SETTING_SYMBOL;
        /* A Lua Boolean, as `hyphenate = true`, is the word source writes. */
        const bool boolean = s.kind == LITRYN_CONTENT_SETTING_BOOLEAN;
        const unsigned char *word =
            boolean ? (const unsigned char *)(s.boolean ? "true" : "false") : s.text;
        outcome = litryn_composition_apply(&composition.spec, path, symbol || boolean ? word : NULL,
                                           boolean ? (s.boolean ? 4u : 5u) : s.text_length,
                                           s.kind == LITRYN_CONTENT_SETTING_QUANTITY ? &s.quantity
                                                                                     : NULL);
    }
    if (outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        outcome = litryn_composition_validate(&composition.spec);
    }
    if (outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, composition.subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->paragraph_composition = composition.spec;
    out->paragraph_composition.present = out->paragraph_composition.optimized = true;
    return LITRYN_OK;
}

/* A generated heading's or caption's number, as read-only text before its body. This occurrence
 * in this story is its identity in the evaluated index; with none, it has no number. */
static litryn_result generated_number(builder *b, shape *out)
{
    const litryn_semantic_entry *entry =
        b->request->semantics ? litryn_semantic_find_generated(
                                    b->request->semantics, b->request->story, b->owner.occurrence)
                              : NULL;
    if (!entry || !entry->number[0])
    {
        return LITRYN_OK;
    }
    /* Its label's style (LANGUAGE §8): its kind's `for:` styles', and a caption's its figure's;
     * a caption's label is followed by its separator, its `for: \\caption` styles'. */
    if (entry->kind == LITRYN_SEMANTIC_CAPTION)
    {
        char separator[LITRYN_COUNTER_SEPARATOR_MAX + 1];
        TRY(litryn_typography_caption_separator(b, litryn_authored_handle_null(),
                                                litryn_authored_handle_null(),
                                                entry->style ? entry->style : "", separator));
        TRY(litryn_typography_generated_text(b, out, entry->number, separator));
        return litryn_typography_caption_label(b, b->request->semantics, entry, out);
    }
    TRY(litryn_typography_generated_text(b, out, entry->number, " "));
    const litryn_authored_handle none = litryn_authored_handle_null();
    const char *id = "";
    TRY(litryn_typography_counter_style_of(b, none, none, entry->style ? entry->style : "",
                                           (counted_kind){"heading", entry->level, ""}, true, &id));
    out->label_style = id;
    return LITRYN_OK;
}

/* Generated semantic vocabulary with the shape its authored form has, so both reach the same
 * defaults, declared styles and flow. None of it names a source span or grants an edit. */
/* doc.footnote and doc.endnote (LANGUAGE §8, §9), as litryn_typography_collect_note sets \\footnote
 * and
 * \\endnote: its mark where it stands, numbered by the entry the evaluated index holds for this
 * occurrence; its body where it is collected (note_collected), whose entry is its mark's
 * (note_mark). */
static litryn_result generated_note(builder *b, const litryn_content_value *value,
                                    litryn_content_handle node, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    const litryn_semantic_entry *entry =
        b->request->publishing && b->request->semantics
            ? litryn_semantic_find_generated(b->request->semantics, b->request->story,
                                             b->note_collected ? b->note_mark : b->owner.occurrence)
            : NULL;
    if (!entry || entry->kind != LITRYN_SEMANTIC_NOTE)
    {
        return structure_error(b, none);
    }
    const bool footnote = entry->level == 1;
    /* Its mark and its body pair by their mark's occurrence (litryn_typography_context.note). */
    b->note_key = 1 + (b->note_collected ? b->note_mark : b->owner.occurrence);
    const char *style = "";
    TRY(litryn_typography_setting_name(b, value, node, "style", &style));
    if (b->note_collected)
    {
        TRY(litryn_typography_marker_hold(b, out, entry->number, strlen(entry->number), false));
        out->style = out->paragraph = out->list_item = true;
        out->semantic =
            footnote ? LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE : LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
        TRY(litryn_typography_counter_style_of(
            b, none, none, style, litryn_typography_note_kind(footnote), true, &out->label_style));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        out->look = (litryn_typography_look){.size = {17, 20}};
        return litryn_typography_collect_for_id(b, footnote ? "footnote" : "endnote", 0, "", none,
                                                none, style, &out->paragraph_defaults,
                                                &out->paragraph_style, out->look_set);
    }
    const char *mark = "";
    litryn_content_setting written;
    if (litryn_content_setting_find(value, node, "mark-style", &written))
    {
        TRY(litryn_held_text_hold(&b->names, written.text, written.text_length, &mark));
    }
    else
    {
        TRY(litryn_typography_counter_style_of(
            b, none, none, style, litryn_typography_note_kind(footnote), false, &mark));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (mark[0])
    {
        TRY(litryn_typography_collect_named_id(b, mark, none, NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    out->leaf = true;
    out->position = LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT;
    if (!footnote)
    {
        return entry->number[0] ? litryn_typography_generated_text(b, out, entry->number, "")
                                : LITRYN_OK;
    }
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    return litryn_typography_generated_text(b, out,
                                            entry->number[0] ? entry->number : "\xe2\x81\xa0", "");
}

/* A generated figure's options (LANGUAGE §5, §8), as litryn_typography_collect_figure reads
 * \\figure's: its anchor, its align within its column and its span; refused at the call. */
/* A generated figure's `x` and `y` nudge (LANGUAGE §5), as \\figure's: absolute lengths of
 * either sign, unwritten 0. */
litryn_result litryn_typography_generated_nudge(builder *b, const litryn_content_value *value,
                                                litryn_content_handle node, shape *out)
{
    static const char *const keys[] = {"x", "y"};
    out->object_nudged = false;
    for (size_t k = 0; k < 2; ++k)
    {
        out->object_nudge[k] =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        litryn_content_setting s;
        if (!litryn_content_setting_find(value, node, keys[k], &s))
        {
            continue;
        }
        if (s.kind != LITRYN_CONTENT_SETTING_QUANTITY ||
            s.quantity.kind != LITRYN_QUANTITY_LENGTH || s.quantity.as.length.em.numerator)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                          litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->object_nudge[k] = s.quantity.as.length;
        out->object_nudged = true;
    }
    return LITRYN_OK;
}

static litryn_result native_semantic(builder *b, const litryn_content_value *value,
                                     litryn_content_handle node, litryn_content_node info,
                                     size_t parent, size_t edge, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    const litryn_typography_context *up =
        &((const litryn_typography_context *)b->result->store->contexts.data)[parent];
    litryn_content_setting s;
    switch (info.kind)
    {
        case LITRYN_CONTENT_HEADING:
        {
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_HEADING;
            TRY(litryn_typography_setting_name(b, value, node, "id", &out->semantic_label));
            if (up->list_item)
            {
                return structure_error(b, none);
            }
            /* Its own paragraph scope, as \heading's, where block text stands (a story's, a
             * block's); in another paragraph scope it takes that one rather than a second. */
            out->style = true;
            out->paragraph = !up->paragraph_scope || up->container;
            out->heading_level = info.heading_level;
            TRY(generated_number(b, out));
            return litryn_typography_heading_styles(b, none, out);
        }
        case LITRYN_CONTENT_LIST:
            if (up->list_depth >= LITRYN_SEMANTIC_MAX_LIST_DEPTH)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_LIST_DEPTH, none,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LIST;
            out->style = out->list = true;
            out->list_ordered = litryn_content_setting_find(value, node, "kind", &s) &&
                                s.text_length == 8 && !memcmp(s.text, "numbered", 8);
            out->list_start = 1;
            out->list_native = node.index + 1;
            if (litryn_content_setting_find(value, node, "start", &s))
            {
                out->list_start = (unsigned)s.quantity.as.scalar.numerator;
            }
            return LITRYN_OK;
        case LITRYN_CONTENT_ITEM:
        {
            /* Its list's `numbering:`, a style's name or a format of `{n}` (doc.list). */
            litryn_semantic_numbering numbering = {0};
            const litryn_content_handle list = {.owner = node.owner, .index = up->list_native - 1};
            if (up->list_native && litryn_content_setting_find(value, list, "numbering", &s) &&
                !litryn_semantic_numbering_read((const char *)s.text, s.text_length,
                                                s.kind == LITRYN_CONTENT_SETTING_STRING,
                                                &numbering))
            {
                numbering = (litryn_semantic_numbering){0};
            }
            if (b->request->semantics)
            {
                numbering = litryn_semantic_item_numbering(b->request->semantics, numbering,
                                                           up->list_depth);
            }
            /* `{p}` is the enclosing item's label, which its list's context inherited. */
            const size_t at = b->generated.length;
            TRY(litryn_semantic_item_marker(
                up->list_ordered, up->list_depth, up->list_start + edge, &numbering,
                (const char *)b->result->store->text.data + up->item_label.offset,
                up->item_label.length, &b->generated));
            out->marker_at = out->label_at = at;
            out->marker_length = out->label_length = b->generated.length - at;
            out->labelled = true;
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
            out->style = out->paragraph = out->list_item = true;
            if (up->list_ordered)
            {
                /* Its label's style, its kind's `for:` styles' (LANGUAGE §8). */
                const char *id = "";
                TRY(litryn_typography_counter_style_of(
                    b, none, none, "", (counted_kind){"list", up->list_depth, "numbered"}, true,
                    &id));
                out->label_style = id;
            }
            TRY(litryn_typography_collect_for(
                b, "list", up->list_depth, up->list_ordered ? "numbered" : "bulleted", none,
                litryn_authored_handle_null(), &out->paragraph_defaults, &out->paragraph_style,
                NULL));
            return LITRYN_OK;
        }
        case LITRYN_CONTENT_LINK:
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LINK;
            if (litryn_content_setting_find(value, node, "target", &s) &&
                s.kind == LITRYN_CONTENT_SETTING_STRING)
            {
                out->semantic_text = s.text; /* An address. */
                out->semantic_text_length = s.text_length;
            }
            else
            {
                TRY(litryn_typography_setting_name(b, value, node, "target", &out->semantic_label));
            }
            out->style = true;
            TRY(litryn_typography_collect_for(b, "link", 0, "", none, litryn_authored_handle_null(),
                                              NULL, NULL, NULL));
            return LITRYN_OK;
        case LITRYN_CONTENT_REF:
        {
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            const char *label;
            char show[WORD_BYTES] = {0};
            TRY(litryn_typography_setting_name(b, value, node, "target", &label));
            (void)setting_text(value, node, "show", show, sizeof(show));
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LINK;
            out->semantic_label = label;
            out->style = true;
            out->leaf = true;
            size_t row;
            if (!litryn_semantic_find_label(index_of(b), label) &&
                litryn_publishing_element_find(b->request->publishing, label, &row))
            {
                /* A page, frame, story or paginate shows its page, as in source (D12). */
                if (!strcmp(show, "title") || !strcmp(show, "number") ||
                    !strcmp(show, "label-title"))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
                return litryn_typography_page_read_at(b, b->generated_origin, label, out);
            }
            return litryn_typography_reference_text(b, label,
                                                    !strcmp(show, "title") ? SHOW_TITLE
                                                    : !strcmp(show, "label-title")
                                                        ? SHOW_LABEL_TITLE
                                                    : !strcmp(show, "number") ? SHOW_NUMBER
                                                                              : SHOW_LABEL,
                                                    out);
        }
        case LITRYN_CONTENT_FIGURE:
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            return litryn_typography_generated_figure(b, value, node, info, out);
        case LITRYN_CONTENT_VISUAL:
            out->leaf = true;
            if (up->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE)
            {
                /* A generated figure's picture, read by its figure, which places the object: where
                 * a caption written before it is followed by that object (content_realize). */
                out->figure_visual = true;
                return LITRYN_OK;
            }
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            return litryn_typography_generated_object(b, value, node, out);
        case LITRYN_CONTENT_TABLE:
            return litryn_typography_native_table(b, value, node, info, out);
        case LITRYN_CONTENT_ROW:
            return litryn_typography_native_row(b, value, node, out);
        case LITRYN_CONTENT_CELL:
            return litryn_typography_native_cell(b, value, node, out);
        case LITRYN_CONTENT_VERB:
        case LITRYN_CONTENT_VERBATIM:
        {
            /* doc.verb and doc.verbatim, as \\verb and \\verbatim, or a stand-in's bytes, which
             * are no code (litryn_typography_literal_scope). */
            litryn_content_setting standing;
            return litryn_typography_literal_scope(
                b, none, info.kind == LITRYN_CONTENT_VERBATIM,
                !litryn_content_setting_find(value, node, "stand-in", &standing), out);
        }
        case LITRYN_CONTENT_MATH:
        case LITRYN_CONTENT_EQUATION:
        {
            /* doc.math and doc.equation (LANGUAGE §12), as `\\( … \\)` and \\equation. Maths
             * may stand in a heading's or caption's title, whose index entry carries its notation
             * marked as source's does (native_title); an equation, a block, may not, nor stand in
             * a prose script (doc.math is set there at its size). */
            for (size_t at = parent; at != LITRYN_TYPOGRAPHY_NONE;)
            {
                TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
                const litryn_typography_context *c =
                    &((const litryn_typography_context *)b->result->store->contexts.data)[at];
                if (info.kind != LITRYN_CONTENT_MATH &&
                    (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_HEADING ||
                     c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION ||
                     c->values->position != LITRYN_TYPOGRAPHY_POSITION_NORMAL))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_MATH_SITE, none,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
                at = c->parent;
            }
            if (info.kind == LITRYN_CONTENT_MATH)
            {
                out->math = true;
                return LITRYN_OK;
            }
            const char *style = "";
            TRY(litryn_typography_setting_name(b, value, node, "style", &style));
            TRY(litryn_typography_equation_paragraph(b, none, style, out));
            const litryn_semantic_entry *entry =
                b->request->semantics
                    ? litryn_semantic_find_generated(b->request->semantics, b->request->story,
                                                     b->owner.occurrence)
                    : NULL;
            return entry && entry->number[0]
                       ? litryn_typography_generated_text(b, out, entry->number, "")
                       : LITRYN_OK;
        }
        case LITRYN_CONTENT_QUOTE:
        {
            /* doc.quote, as \\quote (litryn_typography_collect_quote): a block quotation's
             * paragraph scope. */
            const char *style = "";
            TRY(litryn_typography_setting_name(b, value, node, "style", &style));
            out->style = out->paragraph = out->list_item = true;
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE;
            return litryn_typography_collect_for_id(b, "quote", 0, "", none, none, style,
                                                    &out->paragraph_defaults, &out->paragraph_style,
                                                    NULL);
        }
        case LITRYN_CONTENT_PAGE_COUNT:
            return litryn_typography_generated_page_count(b, out);
        case LITRYN_CONTENT_TODAY:
        {
            /* doc.today, as \\today (litryn_typography_collect_today). */
            litryn_content_setting format;
            const bool formatted = litryn_content_setting_find(value, node, "format", &format);
            return litryn_typography_today(b, none, formatted ? format.text : NULL,
                                           formatted ? format.text_length : 0, out);
        }
        case LITRYN_CONTENT_PAGE_NUMBER:
            return litryn_typography_generated_page_number(b, out);
        case LITRYN_CONTENT_FOOTNOTE:
        case LITRYN_CONTENT_ENDNOTE:
            return generated_note(b, value, node, out);
        case LITRYN_CONTENT_ENDNOTES:
            /* doc.endnotes, as \\endnotes (litryn_typography_collect_endnotes): the list its
             * endnotes join. */
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            out->list = true;
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LIST;
            return LITRYN_OK;
        case LITRYN_CONTENT_CONTENTS:
        {
            /* doc.contents, as \\contents (litryn_typography_collect_contents). */
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            char of[WORD_BYTES] = {0};
            (void)setting_text(value, node, "of", of, sizeof(of));
            out->contents_of = !strcmp(of, "table")    ? LITRYN_TYPOGRAPHY_CONTENTS_TABLES
                               : !strcmp(of, "figure") ? LITRYN_TYPOGRAPHY_CONTENTS_FIGURES
                                                       : LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
            TRY(litryn_typography_setting_name(b, value, node, "kind", &out->contents_kind));
            if (!strcmp(out->contents_kind, "figure"))
            {
                out->contents_kind = "";
            }
            out->contents_depth = 6;
            if (litryn_content_setting_find(value, node, "depth", &s))
            {
                out->contents_depth = (unsigned)s.quantity.as.scalar.numerator;
            }
            out->contents_page_numbers =
                !litryn_content_setting_find(value, node, "page-numbers", &s) || s.boolean;
            TRY(litryn_typography_setting_name(b, value, node, "style", &out->contents_style));
            return litryn_typography_contents_paragraph(b, none, 0, out);
        }
        case LITRYN_CONTENT_NOBREAK:
            /* doc.nobreak, as \\nobreak{…} (litryn_typography_collect_nobreak): its text stays on
             * one line. */
            out->style = out->nobreak = true;
            return LITRYN_OK;
        case LITRYN_CONTENT_CAPTION:
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION;
            out->style = out->paragraph = true;
            /* Its one line sits as its table, whose scope it stands in, or its figure does. */
            if (up->table_kind == 1 && up->table_at)
            {
                out->lone_placement =
                    (unsigned char)(1u + ((const litryn_table *)
                                              b->result->store->tables.data)[up->table_at - 1]
                                             .align);
            }
            else if (b->figure_caption.owner == node.owner && b->figure_caption.index == node.index)
            {
                out->lone_placement = b->figure_caption_placement;
            }
            TRY(generated_number(b, out));
            TRY(litryn_typography_collect_for(
                b, "caption", 0, "", none, litryn_authored_handle_null(), &out->paragraph_defaults,
                &out->paragraph_style, NULL));
            /* Above its rows or picture as their first part. */
            litryn_typography_space_look(&out->paragraph_defaults, 12, edge ? 6 : 12);
            return LITRYN_OK;
        default:
            return LITRYN_OK;
    }
}

litryn_result litryn_typography_build_native(builder *b, const litryn_content_value *value,
                                             litryn_content_handle node, size_t parent, size_t edge,
                                             shape *out, size_t *context)
{
    litryn_content_node info;
    TRY(litryn_content_inspect(value, node, &info));
    litryn_vector_clear(&b->candidates);
    if (parent >= b->result->store->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->parent = parent;
    b->note_key = 0;
    const litryn_authored_handle none = litryn_authored_handle_null();
    out->own_style = none;                 /* Generated Content names no authored `style:`. */
    out->own_classes = out->own_count = 0; /* Nor any property option of an authored call. */
    out->list_style_set = false;
    if (info.kind == LITRYN_CONTENT_STRONG || info.kind == LITRYN_CONTENT_EMPHASIS ||
        info.kind == LITRYN_CONTENT_STRIKE)
    {
        const litryn_typography_property p =
            info.kind == LITRYN_CONTENT_EMPHASIS ? LITRYN_TYPOGRAPHY_FONT_STYLE
            : info.kind == LITRYN_CONTENT_STRIKE ? LITRYN_TYPOGRAPHY_TEXT_DECORATION
                                                 : LITRYN_TYPOGRAPHY_FONT_WEIGHT;
        const litryn_typography_contribution k =
            info.kind == LITRYN_CONTENT_EMPHASIS ? LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION
            : info.kind == LITRYN_CONTENT_STRIKE ? LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION
                                                 : LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION;
        if (info.kind != LITRYN_CONTENT_STRIKE)
        {
            TRY(litryn_typography_collect_for(
                b, info.kind == LITRYN_CONTENT_EMPHASIS ? "emph" : "strong", 0, "", none, none,
                NULL, NULL, NULL));
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && !sets(b, p))
        {
            TRY(litryn_typography_append_candidate(b, p, k, none, none));
            ((candidate *)b->candidates.data)[b->candidates.length - 1].native = true;
        }
    }
    b->shape = out;
    if (info.kind == LITRYN_CONTENT_STYLE && (info.style_name_length || info.paragraph_style))
    {
        TRY(native_style(b, value, node, info, out));
    }
    else
    {
        TRY(native_semantic(b, value, node, info, parent, edge, out));
    }
    TRY(litryn_typography_native_bare_cell(b, info, parent, out));
    b->shape = NULL;
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < info.property_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_property p;
        TRY(litryn_content_property_at(value, node, i, &p));
        const litryn_typography_property property = litryn_typography_typography_property(p.kind);
        if (property == LITRYN_TYPOGRAPHY_PROPERTY_COUNT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_typography_append_candidate(b, property, LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION,
                                               none, none));
        candidate *c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
        c->native = true;
        c->typed = p;
        c->property_index = i;
    }
    return finish_context(b, none, parent, out, context);
}
