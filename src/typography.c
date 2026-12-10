#include "affine.h"
#include "authored_value.h"
#include "document_config.h"
#include "library.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "resource_digest.h"
#include "source_cursor.h"
#include "typography_build.h"
#include "utf8.h"

#include "space_kind.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef litryn_typography_builder builder;
typedef litryn_typography_shape shape;

/* Every semantic refusal stops the same operation-local build. No partial table
 * is exposed, and ordinary query/allocator errors keep their litryn_result. */
#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED) \
        { \
            return status_; \
        } \
    } while (0)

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

/* Room for one of a closed set of option words (`numbered`, `title`, `first`): a Symbol longer
 * is none of them. */
#define WORD_BYTES 32u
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
        status = litryn_held_names_copy(&store->names, held.drop_cap_style, &held.drop_cap_style);
    }
    if (status == LITRYN_OK && held.first_line_style)
    {
        status =
            litryn_held_names_copy(&store->names, held.first_line_style, &held.first_line_style);
    }
    plain_paragraph(&held);
    return status == LITRYN_OK ? pool_intern(&store->paragraphs, &held, out) : status;
}

static const litryn_semantic_index *index_of(const builder *b)
{
    return b->request->semantics ? b->request->semantics
                                 : litryn_publishing_semantics(b->request->publishing);
}

/* An expression in Content or a style. The graph supplies shared values; none exists without it. */
static litryn_result evaluate_named(builder *b, litryn_authored_handle value,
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

static litryn_result refuse(builder *b, litryn_typography_outcome outcome,
                            litryn_authored_handle node, litryn_typography_property property)
{
    b->resolution.outcome = outcome;
    b->resolution.subject = node;
    b->resolution.property = property;
    return LITRYN_OK;
}

static litryn_result structure_error(builder *b, litryn_authored_handle node)
{
    return refuse(b, LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE, node,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

static bool own_issue(litryn_authored_node_info info)
{
    /* A body or paragraph whose closer is missing closes at its recovery point and is read as
     * written; the missing closer is its problem, listed with the syntax's (LANGUAGE "Problems and
     * their stand-ins"). */
    if ((info.kind == LITRYN_AUTHORED_CONTENT || info.kind == LITRYN_AUTHORED_PARAGRAPH) &&
        (info.flags & LITRYN_AUTHORED_NODE_INCOMPLETE) != 0)
    {
        return false;
    }
    const litryn_u32 inherited = LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES |
                                 ((info.flags & LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) != 0
                                      ? LITRYN_AUTHORED_NODE_INCOMPLETE
                                      : 0u);
    return info.issue_count != 0 || (info.flags & ~inherited) != 0;
}

static litryn_result whole(builder *b, litryn_authored_handle node, litryn_authored_origin *out)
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

static litryn_result copy_origin(builder *b, litryn_authored_origin origin, void *out)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, origin.length));
    TRY(litryn_authored_result_copy_origin(b->request->authored, &origin, b->request->source_id,
                                           b->request->source, out));
    b->resolution.work.source_bytes += origin.length;
    return LITRYN_OK;
}

static litryn_result name(builder *b, litryn_authored_handle node, char *bytes, size_t capacity,
                          bool *fits)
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
            TRY(copy_origin(b, origin, bytes));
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
    TRY(copy_origin(b, first, at));
    if (count == 2)
    {
        at[first.length] = '.';
        TRY(copy_origin(b, last, at + first.length + 1));
    }
    *out = at;
    return LITRYN_OK;
}

/* A one-segment name held whole in the builder's names: not fitting for any other count. */
static litryn_result held_one(builder *b, litryn_authored_handle node, const char **out, bool *fits)
{
    TRY(held_name(b, node, out, fits));
    *fits = *fits && !strchr(*out, '.');
    return LITRYN_OK;
}

static litryn_result library_qualified(builder *b, litryn_authored_origin at, const char **out);

/* A declared name (a style, a value, an artwork) as the document names it, held whole in the
 * builder's names: in a library's artwork a one-segment name is the library's, `lead-in` there
 * `house.lead-in` (LANGUAGE §7). "" and not fitting for a name of no or three segments or more. */
static litryn_result declared_name(builder *b, litryn_authored_handle node, const char **out,
                                   bool *fits)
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
    return library_qualified(b, at, out);
}

/* A one-segment name written at `at` in a library's artwork, `name`, as `house.name`, held in the
 * builder's names; elsewhere as it is. */
static litryn_result library_qualified(builder *b, litryn_authored_origin at, const char **out)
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

static litryn_result append_candidate(builder *b, litryn_typography_property property,
                                      litryn_typography_contribution kind,
                                      litryn_authored_handle supplier, litryn_authored_handle value)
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
static void first_stop(const litryn_stop_table *stops, const litryn_gradient *g, litryn_u32 *rgb,
                       litryn_ink *ink)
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
 * the store's lists (hold_stops). */
static litryn_result copy_stops(builder *b, const litryn_stop_table *from, const litryn_gradient *g,
                                litryn_vector *out)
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

/* `stops` (copy_stops) held in the store's lists as `g`'s, `status` the changes' outcome; `stops`
 * destroyed either way. */
static litryn_result hold_stops(builder *b, litryn_vector *stops, litryn_gradient *g,
                                litryn_result status)
{
    status = status == LITRYN_OK
                 ? litryn_stop_table_intern_gradient(&b->result->store->stop_lists, stops->data,
                                                     stops->length, &g->stops)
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
                             &b->result->store->stop_lists, &line, &e));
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
        TRY(litryn_gradient_evaluate(b->result->allocator, b->request->source,
                                     b->request->source_id, b->request->authored, paint,
                                     names ? &scope.gradients : NULL, names ? &scope.colors : NULL,
                                     names, b->budget, &b->result->store->stop_lists, &read, &col));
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
static litryn_typography_property typography_property(litryn_presentation_property id)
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

static litryn_result collect_property(builder *b, litryn_authored_entry entry,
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
    TRY(name(b, entry.target, spelling, sizeof(spelling), &fits));
    litryn_typography_property property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    if (fits)
    {
        property = typography_property(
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
    TRY(append_candidate(b, property, kind, entry.target, value.target));
    return LITRYN_OK;
}

/* The paragraph box (LANGUAGE §6), read as a frame's paint is (fill, stroke, corner) and its
 * inset and box-width. A value that is wrong is located at it; a refusal leaves the box unread. */
enum
{
    BOX_LINE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_DASH | LITRYN_LINE_CAP |
        LITRYN_LINE_JOIN | LITRYN_LINE_ALIGN
};

static bool box_refused(const builder *b)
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
                             &b->result->store->stop_lists, &line, &e));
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
static litryn_result box_paint(builder *b, litryn_authored_handle h, bool *painted, unsigned rgb[3],
                               litryn_ink *ink, litryn_gradient *gradient)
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
                                 &b->result->store->stop_lists, &read, &col));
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
static litryn_result box_length(builder *b, litryn_authored_handle h, bool positive,
                                litryn_quantity_length *out)
{
    litryn_quantity_evaluation e;
    TRY(evaluate_named(b, h, &e));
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

static const litryn_publishing_value *graph_value(const litryn_publishing_view *view,
                                                  const char *name, size_t length);

/* A box's record (`corner:`, `inset:`, `stroke:` by edge) written as the name of a `\\let` record
 * (LANGUAGE §3, any record may be named): that record's expression, read exactly as if written
 * in place, so what it holds is located where the `\\let` writes it. Anything else, a library's
 * record among it (its reader's own bytes are in the library), is `h` as written. */
static litryn_result named_box_record(builder *b, litryn_authored_handle h,
                                      litryn_authored_handle *out)
{
    *out = h;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    const char *spelled = "";
    bool fits = false;
    if (n.kind != LITRYN_AUTHORED_SYMBOL || !b->request->publishing)
    {
        return LITRYN_OK;
    }
    TRY(held_one(b, h, &spelled, &fits));
    litryn_publishing_view view;
    if (!fits || litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    const litryn_publishing_value *v = graph_value(&view, spelled, strlen(spelled));
    if (v && v->kind == LITRYN_PUBLISHING_VALUE_RECORD &&
        litryn_authored_handle_is_valid(v->expression))
    {
        *out = v->expression;
    }
    return LITRYN_OK;
}

/* A record of named parts, each a length, merging by part with zero: `inset` (top, right, bottom,
 * left) and `corner` (top-left, top-right, bottom-right, bottom-left); one length is every part. An
 * unknown or repeated part is located at its binding. */
static litryn_result box_parts(builder *b, litryn_authored_handle h, const char *const parts[4],
                               litryn_quantity_length out[4])
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    TRY(named_box_record(b, h, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD)
    {
        TRY(box_length(b, h, false, &out[0]));
        out[1] = out[2] = out[3] = out[0];
        return LITRYN_OK;
    }
    out[0] = out[1] = out[2] = out[3] = zero;
    unsigned written = 0;
    for (size_t i = 0; i < n.entry_count && !box_refused(b); ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, h, i, &e));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &binding));
        char key[16] = {0};
        bool fits = false;
        if (binding.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name(b, e.target, key, sizeof(key), &fits));
        }
        size_t k = 0;
        while (k < 4 && (!fits || strcmp(parts[k], key)))
        {
            ++k;
        }
        if (k == 4 || (written & (1u << k)) || binding.entry_count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        written |= 1u << k;
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
        TRY(box_length(b, value.target, false, &out[k]));
    }
    return LITRYN_OK;
}

/* One line of the box: a paint, a line's name or a line record of a box's parts, merging by part
 * with the default line (1pt, solid, butt, mitred, centred) into `g`'s stroke, its line and
 * gradient in `parts`. */
static litryn_result box_line(builder *b, litryn_authored_handle h, litryn_publishing_graphic *g,
                              litryn_publishing_parts *parts)
{
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_line_evaluation e;
    TRY(litryn_line_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                             b->request->authored, h, BOX_LINE, names ? &scope.lines : NULL, names,
                             b->budget, &b->result->store->stop_lists, &parts->line.line, &e));
    if (e.outcome != LITRYN_LINE_EVALUATED && e.outcome != LITRYN_LINE_NOT_LINE)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.at,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (e.named && (parts->line.line.written & ~(unsigned)BOX_LINE))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_authored_handle paint = e.outcome == LITRYN_LINE_NOT_LINE ? h : e.values[0];
    bool stroked = false;
    if (e.outcome == LITRYN_LINE_EVALUATED && e.named &&
        (parts->line.line.written & LITRYN_LINE_PAINT))
    {
        stroked = parts->line.line.painted;
        for (size_t i = 0; i < 3; ++i)
        {
            g->stroke_rgb[i] = (parts->line.line.rgb >> (16 - 8 * i)) & 0xffu;
        }
        g->stroke_ink = parts->line.line.ink;
        parts->gradients.stroke = parts->line.line.gradient;
    }
    if (parts->line.line.written & LITRYN_LINE_WIDTH)
    {
        g->lengths[4] = parts->line.line.width;
    }
    if (litryn_authored_handle_is_valid(paint))
    {
        TRY(box_paint(b, paint, &stroked, g->stroke_rgb, &g->stroke_ink, &parts->gradients.stroke));
    }
    g->paints |= stroked ? LITRYN_PUBLISHING_STROKED : 0u;
    return LITRYN_OK;
}

/* `stroke:` as a record of the box's edges (top, right, bottom, left), each a line: a record whose
 * first part names an edge. Mixing edges with anything else, or an edge written twice, is located
 * at the first entry that departs. *edged false: no edge record. */
static litryn_result box_edges(builder *b, litryn_authored_handle h, litryn_paragraph_box *box,
                               bool *edged)
{
    static const char *const edges[4] = {"top", "right", "bottom", "left"};
    *edged = false;
    TRY(named_box_record(b, h, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD || !n.entry_count)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count && !box_refused(b); ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, h, i, &e));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &binding));
        char key[16] = {0};
        bool fits = false;
        if (binding.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name(b, e.target, key, sizeof(key), &fits));
        }
        size_t k = 0;
        while (k < 4 && (!fits || strcmp(edges[k], key)))
        {
            ++k;
        }
        if (i == 0 && k == 4)
        {
            return LITRYN_OK; /* A line record, or no stroke at all: its reader decides. */
        }
        if (k == 4 || (box->edges.written & (1u << k)) || binding.entry_count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
        litryn_publishing_graphic one = {
            .id = "",
            .page_id = "",
            .shape = SIZE_MAX,
            .kind = LITRYN_PUBLISHING_RECTANGLE,
            .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}};
        litryn_publishing_parts parts = {0};
        TRY(box_line(b, value.target, &one, &parts));
        litryn_publishing_stroke_edge *edge = &box->edges.edge[k];
        edge->line = parts.line.line;
        edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
        edge->line.rgb =
            (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
        edge->line.ink = one.stroke_ink;
        edge->line.gradient = parts.gradients.stroke;
        edge->line.width = one.lengths[4];
        box->edges.written |= (unsigned char)(1u << k);
        box->paint.paints |= edge->line.painted ? LITRYN_PUBLISHING_STROKED : 0u;
    }
    *edged = !box_refused(b);
    return LITRYN_OK;
}

typedef struct native_option native_option;

/* The graph's value or record field named `name` (`length` bytes), or NULL (LANGUAGE §12). */
static const litryn_publishing_value *graph_value(const litryn_publishing_view *view,
                                                  const char *name, size_t length)
{
    for (size_t i = 0; i < view->value_count + view->field_count; ++i)
    {
        const litryn_publishing_value *v =
            i < view->value_count ? &view->values[i] : &view->fields[i - view->value_count];
        if (strlen(v->id) == length && !memcmp(v->id, name, length))
        {
            return v;
        }
    }
    return NULL;
}

static litryn_result native_paint(builder *b, const native_option *o, const char *key,
                                  bool *painted, unsigned rgb[3], litryn_ink *ink,
                                  litryn_gradient *gradient);
static litryn_result native_line(builder *b, const native_option *o, const char *key,
                                 litryn_publishing_graphic *g, litryn_publishing_parts *parts);
static litryn_result native_edges(builder *b, const native_option *o, const char *key,
                                  litryn_paragraph_box *box, bool *edged);
static litryn_result native_parts(builder *b, const native_option *o, const char *key,
                                  const char *const parts[4], litryn_quantity_length out[4]);

/* The box a block scope's found properties make (shape->box, shape->box_set), into `out`; with
 * `own`, each property bit `own->set` holds is a generated element's own option instead, named
 * by `own->keys` (LANGUAGE §9). */
typedef struct native_box
{
    const native_option *option;
    unsigned set;
    const char *keys[LITRYN_PUBLISHING_BOX_PROPERTIES];
} native_box;

/* Property k of a box as its owner reads it: a library's style's value in the library's own view
 * (its source, authored result and graph, so its own names), the request swapped while it is read
 * (box_enter) and restored after (box_leave), which locates a refusal at the document's node
 * naming the style, since the value's bytes are the library's. */
typedef struct box_scope
{
    const litryn_typography_request *saved;
    litryn_typography_request swapped;
    const litryn_publishing *library; /* Null for the document's own value. */
    litryn_authored_handle at;
} box_scope;

static void box_enter(builder *b, const shape *s, unsigned k, box_scope *scope)
{
    scope->saved = b->request;
    scope->library = NULL;
    if (!(s->box_library & (1u << k)))
    {
        return;
    }
    const litryn_library_view view = litryn_library_module_view(s->box_module[k]);
    scope->swapped = *b->request;
    scope->swapped.source = view.source;
    scope->swapped.source_id = view.source_id;
    scope->swapped.authored = view.authored;
    scope->swapped.publishing = view.graph;
    scope->library = view.graph;
    scope->at = s->box_at[k];
    b->request = &scope->swapped;
}

/* A spot ink read in the library's graph is the document's ink of the same name, which its \use
 * brought in. */
static litryn_result box_spot(builder *b, const box_scope *scope, litryn_ink *ink)
{
    litryn_publishing_view library;
    litryn_publishing_view document;
    if (ink->space != LITRYN_INK_SPOT)
    {
        return LITRYN_OK;
    }
    if (litryn_publishing_get(scope->library, &library) != LITRYN_OK ||
        litryn_publishing_get(b->request->publishing, &document) != LITRYN_OK ||
        ink->spot >= library.spot_count)
    {
        return structure_error(b, scope->at);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, document.spot_count));
    for (size_t i = 0; i < document.spot_count; ++i)
    {
        if (!strcmp(document.spots[i].name, library.spots[ink->spot].name))
        {
            ink->spot = (litryn_u32)i;
            return LITRYN_OK;
        }
    }
    return structure_error(b, scope->at);
}

/* A gradient read in the library's names, held in the store's lists, each spot stop's ink the
 * document's (box_spot). */
static litryn_result box_gradient_spots(builder *b, const box_scope *scope, litryn_gradient *g)
{
    if (!g->count)
    {
        return LITRYN_OK;
    }
    litryn_vector stops;
    TRY(copy_stops(b, &b->result->store->stop_lists, g, &stops));
    litryn_gradient_stop *stop = stops.data;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < stops.length && !box_refused(b); ++i)
    {
        status = box_spot(b, scope, &stop[i].ink);
    }
    return hold_stops(b, &stops, g, status);
}

/* Restores the document's request after property `k`'s `read`; a library's paint (`fill` its fill,
 * `stroke` its stroke, edges and lines) printing as the document's inks. */
static litryn_result box_leave(builder *b, box_scope *scope, unsigned k, litryn_paragraph_box *out,
                               litryn_result read)
{
    b->request = scope->saved;
    if (read != LITRYN_OK || !scope->library)
    {
        return read;
    }
    if (box_refused(b))
    {
        b->resolution.subject = scope->at;
        return LITRYN_OK;
    }
    litryn_publishing_graphic *g = &out->paint;
    litryn_publishing_parts *parts = &out->parts;
    if (k == LITRYN_PUBLISHING_BOX_FILL)
    {
        TRY(box_spot(b, scope, &g->ink));
        TRY(box_gradient_spots(b, scope, &parts->gradients.fill));
    }
    else if (k == LITRYN_PUBLISHING_BOX_STROKE)
    {
        TRY(box_spot(b, scope, &g->stroke_ink));
        TRY(box_gradient_spots(b, scope, &parts->gradients.stroke));
        TRY(box_spot(b, scope, &parts->line.line.ink));
        TRY(box_gradient_spots(b, scope, &parts->line.line.gradient));
        for (size_t e = 0; out->edged && e < 4; ++e)
        {
            TRY(box_spot(b, scope, &out->edges.edge[e].line.ink));
            TRY(box_gradient_spots(b, scope, &out->edges.edge[e].line.gradient));
        }
    }
    return LITRYN_OK;
}

static litryn_result box_width(builder *b, litryn_authored_handle h, litryn_paragraph_box *out);

static litryn_result box_read_with(builder *b, const shape *s, const native_box *own,
                                   litryn_paragraph_box *out)
{
    static const char *const corners[4] = {"top-left", "top-right", "bottom-right", "bottom-left"};
    static const char *const sides[4] = {"top", "right", "bottom", "left"};
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    *out = (litryn_paragraph_box){
        .paint = {.id = "",
                  .page_id = "",
                  .page = SIZE_MAX,
                  .sequence = SIZE_MAX,
                  .shape = SIZE_MAX,
                  .kind = LITRYN_PUBLISHING_RECTANGLE,
                  .lengths = {zero,
                              zero,
                              zero,
                              zero,
                              {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}},
        .parts = {.corner = {.corner = {.radius = {zero, zero, zero, zero}}}},
        .inset = {zero, zero, zero, zero},
        .width = zero};
    const litryn_authored_handle *v = s->box;
    const unsigned mine = own ? own->set : 0;
    const unsigned set = s->box_set | mine;
    if (set & (1u << LITRYN_PUBLISHING_BOX_FILL))
    {
        bool painted;
        if (mine & (1u << LITRYN_PUBLISHING_BOX_FILL))
        {
            TRY(native_paint(b, own->option, own->keys[LITRYN_PUBLISHING_BOX_FILL], &painted,
                             out->paint.rgb, &out->paint.ink, &out->parts.gradients.fill));
        }
        else
        {
            box_scope scope;
            box_enter(b, s, LITRYN_PUBLISHING_BOX_FILL, &scope);
            const litryn_result read =
                box_paint(b, v[LITRYN_PUBLISHING_BOX_FILL], &painted, out->paint.rgb,
                          &out->paint.ink, &out->parts.gradients.fill);
            TRY(box_leave(b, &scope, LITRYN_PUBLISHING_BOX_FILL, out, read));
        }
        out->paint.paints |= painted ? LITRYN_PUBLISHING_FILLED : 0u;
    }
    if (!box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_STROKE)))
    {
        if (mine & (1u << LITRYN_PUBLISHING_BOX_STROKE))
        {
            const char *key = own->keys[LITRYN_PUBLISHING_BOX_STROKE];
            TRY(native_edges(b, own->option, key, out, &out->edged));
            if (!out->edged && !box_refused(b))
            {
                TRY(native_line(b, own->option, key, &out->paint, &out->parts));
            }
        }
        else
        {
            box_scope scope;
            box_enter(b, s, LITRYN_PUBLISHING_BOX_STROKE, &scope);
            litryn_result read = box_edges(b, v[LITRYN_PUBLISHING_BOX_STROKE], out, &out->edged);
            if (read == LITRYN_OK && !out->edged && !box_refused(b))
            {
                read = box_line(b, v[LITRYN_PUBLISHING_BOX_STROKE], &out->paint, &out->parts);
            }
            TRY(box_leave(b, &scope, LITRYN_PUBLISHING_BOX_STROKE, out, read));
        }
    }
    if (!box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_CORNER)))
    {
        out->parts.corner.corner.form = 1;
        if (mine & (1u << LITRYN_PUBLISHING_BOX_CORNER))
        {
            TRY(native_parts(b, own->option, own->keys[LITRYN_PUBLISHING_BOX_CORNER], corners,
                             out->parts.corner.corner.radius));
        }
        else
        {
            box_scope scope;
            box_enter(b, s, LITRYN_PUBLISHING_BOX_CORNER, &scope);
            const litryn_result read = box_parts(b, v[LITRYN_PUBLISHING_BOX_CORNER], corners,
                                                 out->parts.corner.corner.radius);
            TRY(box_leave(b, &scope, LITRYN_PUBLISHING_BOX_CORNER, out, read));
        }
    }
    if (!box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_INSET)))
    {
        if (mine & (1u << LITRYN_PUBLISHING_BOX_INSET))
        {
            TRY(native_parts(b, own->option, own->keys[LITRYN_PUBLISHING_BOX_INSET], sides,
                             out->inset));
        }
        else
        {
            box_scope scope;
            box_enter(b, s, LITRYN_PUBLISHING_BOX_INSET, &scope);
            const litryn_result read =
                box_parts(b, v[LITRYN_PUBLISHING_BOX_INSET], sides, out->inset);
            TRY(box_leave(b, &scope, LITRYN_PUBLISHING_BOX_INSET, out, read));
        }
    }
    if (!box_refused(b) && (s->box_set & (1u << LITRYN_PUBLISHING_BOX_WIDTH)))
    {
        box_scope scope;
        box_enter(b, s, LITRYN_PUBLISHING_BOX_WIDTH, &scope);
        const litryn_result read = box_width(b, v[LITRYN_PUBLISHING_BOX_WIDTH], out);
        TRY(box_leave(b, &scope, LITRYN_PUBLISHING_BOX_WIDTH, out, read));
    }
    return LITRYN_OK;
}

/* `box-width`: `column`, `text` or a length, or a shared value's name holding one. */
static litryn_result box_width(builder *b, litryn_authored_handle h, litryn_paragraph_box *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    char word[8] = {0};
    bool fits = false;
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(name(b, h, word, sizeof(word), &fits));
    }
    if (fits && (!strcmp(word, "text") || !strcmp(word, "column")))
    {
        out->width_kind = !strcmp(word, "text") ? 1 : 0;
    }
    else
    {
        /* A length, or a shared value's name holding one; any other word is out of range. */
        litryn_quantity_evaluation e;
        TRY(evaluate_named(b, h, &e));
        if (n.kind == LITRYN_AUTHORED_SYMBOL && e.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->width_kind = 2;
        TRY(box_length(b, h, true, &out->width));
    }
    return LITRYN_OK;
}

static litryn_result box_read(builder *b, const shape *s, litryn_paragraph_box *out)
{
    return box_read_with(b, s, NULL, out);
}

/* A footnote area's box (LANGUAGE "Notes"): the rule its text owner's `footnote-rule:` draws
 * along its top, `length` long from the area's start (the column's measure with `column`), `gap`
 * above the first note; none with `footnote-rule: none`. */
static void note_rule(const litryn_publishing_note_area *area, litryn_paragraph_box *box)
{
    if (area->unruled)
    {
        return;
    }
    litryn_publishing_stroke_edge *top = &box->edges.edge[0];
    top->line.written = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH;
    top->line.painted = true;
    top->line.rgb = area->rgb;
    top->line.ink = area->ink;
    top->line.width = area->width;
    box->edged = true;
    box->edges.written = 1u;
    box->paint.paints |= LITRYN_PUBLISHING_STROKED;
    box->width_kind = area->column ? 0 : 2;
    box->width = area->column ? box->width : area->length;
    box->inset[0] = area->gap;
}

/* A generated table's, row's or cell's option (LANGUAGE §9): its node's settings at `key`, a
 * record's parts and a list's entries at dotted keys below it (`stroke.top.width`). Its values have
 * the source's meaning and admission; a refusal names no source, only the call that built it. */
struct native_option
{
    const litryn_content_value *value;
    litryn_content_handle node;
};

static bool native_find(const native_option *o, const char *key, litryn_content_setting *out)
{
    return litryn_content_setting_find(o->value, o->node, key, out);
}

/* How many settings sit below `key` (`key.…`), and whether `key` itself is one. */
static litryn_result native_below(builder *b, const native_option *o, const char *key,
                                  size_t *below, bool *whole)
{
    litryn_content_node info;
    TRY(litryn_content_inspect(o->value, o->node, &info));
    const size_t length = strlen(key);
    *below = 0;
    *whole = false;
    for (size_t i = 0; i < info.setting_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_setting s;
        TRY(litryn_content_setting_at(o->value, o->node, i, &s));
        if (!strncmp(s.key, key, length))
        {
            *whole |= s.key[length] == 0;
            *below += s.key[length] == '.';
        }
    }
    return LITRYN_OK;
}

static litryn_result native_refuse(builder *b, litryn_typography_outcome outcome)
{
    return refuse(b, outcome, litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

static bool native_word(const litryn_content_setting *s, const char *word)
{
    return s->kind == LITRYN_CONTENT_SETTING_SYMBOL && s->text_length == strlen(word) &&
           !memcmp(s->text, word, s->text_length);
}

/* The word a setting names among `words` (NULL-terminated): its index; another word, or no
 * word, is out of range. */
static litryn_result native_choice(builder *b, const litryn_content_setting *s,
                                   const char *const *words, unsigned char *out)
{
    for (unsigned char k = 0; words[k]; ++k)
    {
        if (native_word(s, words[k]))
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    return native_refuse(b, s->kind == LITRYN_CONTENT_SETTING_SYMBOL
                                ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                                : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
}

/* A length as box_length reads one: absolute, zero or more (positive when `positive`). */
static litryn_result native_length(builder *b, const litryn_content_setting *s, bool positive,
                                   litryn_quantity_length *out)
{
    if (s->kind != LITRYN_CONTENT_SETTING_QUANTITY || s->quantity.kind != LITRYN_QUANTITY_LENGTH)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    const litryn_quantity_length l = s->quantity.as.length;
    if (l.absolute.negative || l.em.numerator || (positive && !l.absolute.numerator))
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *out = l;
    return LITRYN_OK;
}

/* A whole number from 0 to `limit`, as table_integer reads one. */
static litryn_result native_integer(builder *b, const litryn_content_setting *s, unsigned limit,
                                    unsigned *out)
{
    const litryn_quantity_rational r = s->quantity.as.scalar;
    if (s->kind != LITRYN_CONTENT_SETTING_QUANTITY || s->quantity.kind != LITRYN_QUANTITY_SCALAR ||
        r.negative || r.denominator != 1 || r.numerator > limit)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *out = (unsigned)r.numerator;
    return LITRYN_OK;
}

/* A paint, as box_paint reads one: an `(r:, g:, b:)` colour, or by name `none` (*painted false), a
 * built-in colour, or the document's `\\let` colour or gradient of that name. */
static litryn_result native_paint(builder *b, const native_option *o, const char *key,
                                  bool *painted, unsigned rgb[3], litryn_ink *ink,
                                  litryn_gradient *gradient)
{
    litryn_content_setting s;
    if (native_find(o, key, &s) && s.kind == LITRYN_CONTENT_SETTING_COLOR)
    {
        /* As a source record reads: its channels the preview, printed as RGB. */
        *painted = true;
        for (size_t i = 0; i < 3; ++i)
        {
            rgb[i] = (s.color >> (16 - 8 * i)) & 0xffu;
        }
        *ink = (litryn_ink){0};
        return LITRYN_OK;
    }
    if (!native_find(o, key, &s) || s.kind != LITRYN_CONTENT_SETTING_SYMBOL)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    *painted = !native_word(&s, "none");
    if (!*painted)
    {
        return LITRYN_OK;
    }
    const char *name = "";
    TRY(litryn_held_text_hold(&b->names, s.text, s.text_length, &name));
    litryn_u32 color = 0;
    litryn_ink printed = {0};
    litryn_publishing_view paper_view;
    if (!strcmp(name, "paper") && b->request->publishing &&
        litryn_publishing_get(b->request->publishing, &paper_view) == LITRYN_OK &&
        paper_view.paper_set)
    {
        /* The document's paper colour (LANGUAGE §5), printed as no ink. */
        (void)litryn_color_builtin(name, &color, &printed);
        color = paper_view.paper_rgb;
    }
    else if (!litryn_color_builtin(name, &color, &printed))
    {
        litryn_publishing_view view;
        if (!b->request->publishing ||
            litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                               view.value_count + view.field_count));
        const litryn_publishing_value *v = graph_value(&view, name, strlen(name));
        if (!v)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        if (v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT)
        {
            /* The graph's gradient, held in the store's lists. */
            *gradient = v->gradient;
            TRY(litryn_stop_table_translate_gradient(&b->result->store->stop_lists, view.stops,
                                                     gradient->stops, &gradient->stops));
            first_stop(view.stops, &v->gradient, &color, &printed);
        }
        else if (v->kind == LITRYN_PUBLISHING_VALUE_COLOR)
        {
            color = v->rgb;
            printed = v->ink;
        }
        else
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
    }
    for (size_t i = 0; i < 3; ++i)
    {
        rgb[i] = (color >> (16 - 8 * i)) & 0xffu;
    }
    *ink = printed;
    return LITRYN_OK;
}

/* A line's dash at `key.dash.1`, `key.dash.2`… up to the first missing, at most `below` of them,
 * each counted in *read, held in the store's lists. */
static litryn_result native_dash(builder *b, const native_option *o, const char *key, size_t below,
                                 size_t *read, litryn_line_value *line)
{
    litryn_vector dash;
    TRY(litryn_vector_init(&dash, b->result->allocator, sizeof(litryn_quantity_length),
                           _Alignof(litryn_quantity_length)));
    litryn_result status = LITRYN_OK;
    char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 32];
    litryn_content_setting s;
    for (size_t k = 0; status == LITRYN_OK && k < below; ++k)
    {
        (void)snprintf(path, sizeof(path), "%s.dash.%zu", key, k + 1);
        if (!native_find(o, path, &s))
        {
            break;
        }
        litryn_quantity_length length;
        status = native_length(b, &s, true, &length);
        status = status == LITRYN_OK ? litryn_vector_append(&dash, &length, 1) : status;
    }
    if (status == LITRYN_OK && dash.length)
    {
        status = litryn_stop_table_intern_dash(&b->result->store->stop_lists, dash.data,
                                               dash.length, &line->dash);
    }
    if (status == LITRYN_OK && dash.length)
    {
        *read += dash.length;
        line->dash_count = dash.length;
        line->written |= LITRYN_LINE_DASH;
    }
    litryn_vector_destroy(&dash);
    return status;
}

/* One line, as box_line reads one: `none`, a paint's name, a `\\let` line's name standing for the
 * whole line, or a line record's parts at `key.paint`, `key.width`, `key.dash.1`…, `key.cap`,
 * `key.join` and `key.align`, merging by part with the default line in `g` and `parts`. */
static litryn_result native_line(builder *b, const native_option *o, const char *key,
                                 litryn_publishing_graphic *g, litryn_publishing_parts *parts)
{
    size_t below = 0;
    bool whole = false;
    TRY(native_below(b, o, key, &below, &whole));
    if (whole == (below != 0))
    {
        /* A line is its name or its parts, never both. */
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    parts->line.line = (litryn_line_value){0};
    char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
    bool paint = false, stroked = false;
    litryn_content_setting s;
    if (whole)
    {
        TRY(native_find(o, key, &s) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_publishing_view view;
        const litryn_publishing_value *v = NULL;
        if (s.kind == LITRYN_CONTENT_SETTING_SYMBOL && b->request->publishing &&
            litryn_publishing_get(b->request->publishing, &view) == LITRYN_OK)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                                   view.value_count + view.field_count));
            v = graph_value(&view, (const char *)s.text, s.text_length);
            v = v && v->kind == LITRYN_PUBLISHING_VALUE_LINE ? v : NULL;
        }
        if (v)
        {
            parts->line.line = v->line;
            if (parts->line.line.written & ~(unsigned)BOX_LINE)
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            if (parts->line.line.written & LITRYN_LINE_PAINT)
            {
                stroked = parts->line.line.painted;
                for (size_t i = 0; i < 3; ++i)
                {
                    g->stroke_rgb[i] = (parts->line.line.rgb >> (16 - 8 * i)) & 0xffu;
                }
                g->stroke_ink = parts->line.line.ink;
                parts->gradients.stroke = parts->line.line.gradient;
            }
        }
        else
        {
            paint = true;
            (void)snprintf(path, sizeof(path), "%s", key);
        }
    }
    else
    {
        static const char *const caps[] = {"butt", "round", "square", NULL};
        static const char *const joins[] = {"miter", "round", "bevel", NULL};
        static const char *const aligns[] = {"center", "inside", "outside", NULL};
        static const char *const words[] = {"cap", "join", "position"};
        unsigned char *into[] = {&parts->line.line.cap, &parts->line.line.join,
                                 &parts->line.line.align};
        const char *const *choices[] = {caps, joins, aligns};
        static const unsigned bits[] = {LITRYN_LINE_CAP, LITRYN_LINE_JOIN, LITRYN_LINE_ALIGN};
        size_t read = 0;
        (void)snprintf(path, sizeof(path), "%s.paint", key);
        paint = native_find(o, path, &s);
        read += paint;
        (void)snprintf(path, sizeof(path), "%s.width", key);
        if (native_find(o, path, &s))
        {
            ++read;
            TRY(native_length(b, &s, true, &parts->line.line.width));
            parts->line.line.written |= LITRYN_LINE_WIDTH;
        }
        for (size_t k = 0; k < 3; ++k)
        {
            (void)snprintf(path, sizeof(path), "%s.%s", key, words[k]);
            if (native_find(o, path, &s))
            {
                ++read;
                TRY(native_choice(b, &s, choices[k], into[k]));
                parts->line.line.written |= bits[k];
            }
        }
        TRY(native_dash(b, o, key, below, &read, &parts->line.line));
        if (read != below)
        {
            /* A part no line has, or a dash past a gap. */
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        if (paint)
        {
            parts->line.line.written |= LITRYN_LINE_PAINT;
            (void)snprintf(path, sizeof(path), "%s.paint", key);
        }
    }
    if (parts->line.line.written & LITRYN_LINE_WIDTH)
    {
        g->lengths[4] = parts->line.line.width;
    }
    if (paint)
    {
        TRY(native_paint(b, o, path, &stroked, g->stroke_rgb, &g->stroke_ink,
                         &parts->gradients.stroke));
    }
    g->paints |= stroked ? LITRYN_PUBLISHING_STROKED : 0u;
    return LITRYN_OK;
}

/* `stroke` as a record of the box's edges, each a line at `key.top`… (box_edges). *edged false:
 * no edge is written; edges mixed with a line's parts are refused. */
static litryn_result native_edges(builder *b, const native_option *o, const char *key,
                                  litryn_paragraph_box *box, bool *edged)
{
    static const char *const edges[4] = {"top", "right", "bottom", "left"};
    *edged = false;
    size_t below = 0, counted = 0;
    bool whole = false;
    TRY(native_below(b, o, key, &below, &whole));
    for (size_t k = 0; k < 4; ++k)
    {
        char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
        (void)snprintf(path, sizeof(path), "%s.%s", key, edges[k]);
        size_t inner = 0;
        bool edge_whole = false;
        TRY(native_below(b, o, path, &inner, &edge_whole));
        if (!inner && !edge_whole)
        {
            continue;
        }
        counted += inner + edge_whole;
        litryn_publishing_graphic one = {
            .id = "",
            .page_id = "",
            .shape = SIZE_MAX,
            .kind = LITRYN_PUBLISHING_RECTANGLE,
            .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}};
        litryn_publishing_parts parts = {0};
        TRY(native_line(b, o, path, &one, &parts));
        litryn_publishing_stroke_edge *edge = &box->edges.edge[k];
        edge->line = parts.line.line;
        edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
        edge->line.rgb =
            (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
        edge->line.ink = one.stroke_ink;
        edge->line.gradient = parts.gradients.stroke;
        edge->line.width = one.lengths[4];
        box->edges.written |= (unsigned char)(1u << k);
        box->paint.paints |= edge->line.painted ? LITRYN_PUBLISHING_STROKED : 0u;
    }
    if (counted && (whole || counted != below))
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *edged = counted != 0 && !box_refused(b);
    return LITRYN_OK;
}

/* Named parts each a length, merging with zero, or one length for every part (box_parts). */
static litryn_result native_parts(builder *b, const native_option *o, const char *key,
                                  const char *const parts[4], litryn_quantity_length out[4])
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_content_setting s;
    if (native_find(o, key, &s))
    {
        TRY(native_length(b, &s, false, &out[0]));
        out[1] = out[2] = out[3] = out[0];
        return LITRYN_OK;
    }
    out[0] = out[1] = out[2] = out[3] = zero;
    for (size_t k = 0; k < 4 && !box_refused(b); ++k)
    {
        char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
        (void)snprintf(path, sizeof(path), "%s.%s", key, parts[k]);
        if (native_find(o, path, &s))
        {
            TRY(native_length(b, &s, false, &out[k]));
        }
    }
    return LITRYN_OK;
}

static bool same_length(litryn_quantity_length a, litryn_quantity_length b)
{
    return a.absolute.numerator == b.absolute.numerator &&
           a.absolute.denominator == b.absolute.denominator &&
           a.absolute.negative == b.absolute.negative && a.em.numerator == b.em.numerator &&
           a.em.denominator == b.em.denominator && a.em.negative == b.em.negative;
}

/* Two lines that paint alike: paint, width, dash, cap, join and alignment. */
static bool same_line(const litryn_line_value *a, unsigned rgb_a, const litryn_line_value *b,
                      unsigned rgb_b, litryn_quantity_length width_a,
                      litryn_quantity_length width_b)
{
    if (rgb_a != rgb_b || !same_length(width_a, width_b) || a->cap != b->cap ||
        a->join != b->join || a->align != b->align || a->dash_count != b->dash_count ||
        a->dash != b->dash)
    {
        return false;
    }
    return true;
}

litryn_result litryn_paragraph_box_translate(litryn_paragraph_box *box, litryn_stop_table *into,
                                             const litryn_stop_table *from)
{
    litryn_line_value *lines[5] = {&box->parts.line.line};
    for (size_t k = 0; k < 4; ++k)
    {
        lines[k + 1] = &box->edges.edge[k].line;
    }
    litryn_gradient *gradients[7] = {&box->parts.gradients.fill, &box->parts.gradients.stroke};
    for (size_t k = 0; k < 5; ++k)
    {
        gradients[k + 2] = &lines[k]->gradient;
    }
    /* Every list read before any handle changes, so a failure leaves the box as it was. */
    size_t dash[5], stops[7];
    litryn_result status = LITRYN_OK;
    for (size_t k = 0; status == LITRYN_OK && k < 5; ++k)
    {
        status = litryn_stop_table_translate_dash(into, from, lines[k]->dash, &dash[k]);
    }
    for (size_t k = 0; status == LITRYN_OK && k < 7; ++k)
    {
        status = litryn_stop_table_translate_gradient(into, from, gradients[k]->stops, &stops[k]);
    }
    for (size_t k = 0; status == LITRYN_OK && k < 5; ++k)
    {
        lines[k]->dash = dash[k];
    }
    for (size_t k = 0; status == LITRYN_OK && k < 7; ++k)
    {
        gradients[k]->stops = stops[k];
    }
    return status;
}

bool litryn_paragraph_box_equal(const litryn_paragraph_box *a, const litryn_paragraph_box *b)
{
    const litryn_publishing_graphic *p = &a->paint, *q = &b->paint;
    if (p->paints != q->paints || a->edged != b->edged || a->width_kind != b->width_kind ||
        (a->width_kind == 2 && !same_length(a->width, b->width)))
    {
        return false;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        if (!same_length(a->inset[k], b->inset[k]) ||
            !same_length(a->parts.corner.corner.radius[k], b->parts.corner.corner.radius[k]))
        {
            return false;
        }
    }
    if (p->paints & LITRYN_PUBLISHING_FILLED)
    {
        if (memcmp(p->rgb, q->rgb, sizeof(p->rgb)) ||
            !litryn_gradient_equal(&a->parts.gradients.fill, &b->parts.gradients.fill))
        {
            return false;
        }
    }
    if (a->edged)
    {
        for (size_t k = 0; k < 4; ++k)
        {
            const litryn_line_value *l = &a->edges.edge[k].line, *m = &b->edges.edge[k].line;
            const bool on = (a->edges.written >> k & 1u) && l->painted;
            if (on != ((b->edges.written >> k & 1u) && m->painted) ||
                (on && (!same_line(l, l->rgb, m, m->rgb, l->width, m->width) ||
                        !litryn_gradient_equal(&l->gradient, &m->gradient))))
            {
                return false;
            }
        }
        return true;
    }
    if (!(p->paints & LITRYN_PUBLISHING_STROKED))
    {
        return true;
    }
    const unsigned rgb_p = p->stroke_rgb[0] << 16 | p->stroke_rgb[1] << 8 | p->stroke_rgb[2];
    const unsigned rgb_q = q->stroke_rgb[0] << 16 | q->stroke_rgb[1] << 8 | q->stroke_rgb[2];
    return litryn_gradient_equal(&a->parts.gradients.stroke, &b->parts.gradients.stroke) &&
           same_line(&a->parts.line.line, rgb_p, &b->parts.line.line, rgb_q, p->lengths[4],
                     q->lengths[4]);
}

const litryn_gradient *litryn_typography_gradient_at(const litryn_typography_result *result,
                                                     litryn_u32 gradient)
{
    if (!result || !gradient || gradient > result->gradients.length)
    {
        return NULL;
    }
    return &((const litryn_gradient *)result->gradients.data)[gradient - 1];
}

size_t litryn_typography_gradient_count(const litryn_typography_result *result)
{
    return result ? result->gradients.length : 0;
}

const litryn_table *litryn_typography_table_at(const litryn_typography_result *result, size_t table)
{
    if (!result || table >= result->tables.length)
    {
        return NULL;
    }
    return &((const litryn_table *)result->tables.data)[table];
}

const litryn_table_part *litryn_typography_table_part_at(const litryn_typography_result *result,
                                                         size_t part)
{
    if (!result || !part || part > result->table_parts.length)
    {
        return NULL;
    }
    return &((const litryn_table_part *)result->table_parts.data)[part - 1];
}

const litryn_table_width *litryn_typography_table_widths(const litryn_typography_result *result,
                                                         const litryn_table *table)
{
    return table->widths_written
               ? (const litryn_table_width *)result->table_widths.data + table->first_width
               : NULL;
}

const litryn_table_cell *litryn_typography_row_cells(const litryn_typography_result *result,
                                                     const litryn_table_part *row)
{
    return (const litryn_table_cell *)result->table_cells.data + row->first_cell;
}

litryn_typography_table_place
litryn_typography_context_table(const litryn_typography_result *result,
                                const litryn_typography_context *c)
{
    litryn_typography_table_place place = {0};
    const litryn_table_part *part =
        c && c->table_kind > 1 ? litryn_typography_table_part_at(result, c->table_at) : NULL;
    if (c && c->table_kind == 1)
    {
        place.table = c->table_at;
    }
    else if (part)
    {
        place.table = part->table + 1;
        place.row = c->table_kind == 2 ? c->table_at : part->row + 1;
        place.cell = c->table_kind == 3 ? c->table_at : 0;
        place.ordinal = c->table_ordinal;
    }
    return place;
}

const litryn_paragraph_box *litryn_typography_box_at(const litryn_typography_result *result,
                                                     size_t box)
{
    if (!result || !box || box > result->boxes.length)
    {
        return NULL;
    }
    return &((const litryn_paragraph_box *)result->boxes.data)[box - 1];
}

/* The shape's box property k is what the last style chain set (collect_named_id_as). */
static void chain_box_take(builder *b, unsigned k)
{
    shape *s = b->shape;
    s->box[k] = b->chain_box[k];
    s->box_set |= 1u << k;
    s->box_library = (s->box_library & ~(1u << k)) | (b->chain_box_library & (1u << k));
    s->box_module[k] = b->chain_box_module[k];
    s->box_at[k] = b->chain_box_at[k];
}

static litryn_result collect_named_id_as(builder *b, const char *id, litryn_authored_handle subject,
                                         litryn_publishing_paragraph *paragraph,
                                         litryn_typography_contribution contribution)
{
    b->chain_box_set = 0;
    b->chain_box_library = 0;
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, subject);
    }
    /* Lookup compares bounded copied IDs; charge its worst-case scan before
     * resolving. Property records and original source reads charge below. */
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 2 * view.style_count));
    size_t declared = 0;
    while (declared < view.style_count && strcmp(view.styles[declared].id, id))
    {
        ++declared;
    }
    if (declared == view.style_count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    size_t at = SIZE_MAX;
    if (litryn_publishing_named_style(b->request->publishing, b->request->source,
                                      b->request->source_id, b->request->authored, id, &at,
                                      paragraph) != LITRYN_OK)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_authored_node_info n;
    bool selected[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
    /* Nearest first, to the chain's root: acyclic, of any length. */
    while (at != SIZE_MAX)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_library_style *library = view.styles[at].library;
        const litryn_authored_handle record = view.styles[at].properties;
        at = view.styles[at].base;
        if (library)
        {
            /* Text values read once from the library's bytes; its box's handles are read only in
             * the library's own view (box_enter). */
            for (size_t k = 0; k < library->typed_count; ++k)
            {
                const litryn_typography_property property =
                    typography_property(library->typed[k].kind);
                if (selected[property])
                {
                    continue;
                }
                selected[property] = true;
                TRY(append_candidate(b, property, contribution, litryn_authored_handle_null(),
                                     litryn_authored_handle_null()));
                candidate *c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
                c->native = true;
                c->typed = library->typed[k];
                c->library = library;
                c->property_index = k;
            }
            /* Its paragraph box, for a block scope: read in the library's own names (box_enter). */
            for (unsigned k = 0; paragraph && k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
            {
                if ((library->box_set & (1u << k)) && !(b->chain_box_set & (1u << k)))
                {
                    b->chain_box[k] = library->box[k];
                    b->chain_box_module[k] = library->module;
                    b->chain_box_at[k] = subject;
                    b->chain_box_library |= 1u << k;
                    b->chain_box_set |= 1u << k;
                }
            }
            continue;
        }
        if (!litryn_authored_handle_is_valid(record))
        {
            continue; /* This style sets no text properties; a base still may. */
        }
        /* The style's own flat options: only its text-class bindings are this owner's. */
        TRY(litryn_authored_result_node(b->request->authored, record, &n));
        for (size_t j = 0; j < n.entry_count; ++j)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, record, j, &entry));
            if (litryn_publishing_omits(b->request->publishing, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            litryn_authored_node_info binding;
            TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
            char key[24] = {0};
            bool fits = false;
            if (binding.kind == LITRYN_AUTHORED_BINDING)
            {
                TRY(name(b, entry.target, key, sizeof(key), &fits));
            }
            const litryn_property_class kind =
                fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                     : LITRYN_PROPERTY_UNKNOWN;
            if (kind == LITRYN_PROPERTY_BOX && paragraph)
            {
                /* The paragraph box, for a block scope: the nearest style in the chain sets each
                 * of its properties. */
                size_t k = 0;
                while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, k), key))
                {
                    ++k;
                }
                if (!(b->chain_box_set & (1u << k)))
                {
                    litryn_authored_entry value;
                    TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0,
                                                     &value));
                    b->chain_box[k] = value.target;
                    b->chain_box_set |= 1u << k;
                }
                continue;
            }
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            TRY(collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT, contribution));
            candidate *items = b->candidates.data;
            const size_t property = items[b->candidates.length - 1].property;
            if (selected[property])
            {
                --b->candidates.length;
            }
            else
            {
                selected[property] = true;
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result collect_named_id(builder *b, const char *id, litryn_authored_handle subject,
                                      litryn_publishing_paragraph *paragraph)
{
    return collect_named_id_as(b, id, subject, paragraph, LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION);
}

/* One paragraph field from `from` into `into`. */
static void paragraph_field(litryn_publishing_paragraph *into,
                            const litryn_publishing_paragraph *from, unsigned field)
{
    if (field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS)
    {
        into->lengths[field] = from->lengths[field];
    }
    switch (field)
    {
        case LITRYN_PUBLISHING_BREAK_BEFORE:
            into->break_before = from->break_before;
            break;
        case LITRYN_PUBLISHING_KEEP_WITH_NEXT:
            into->keep_with_next = from->keep_with_next;
            break;
        case LITRYN_PUBLISHING_ORPHANS:
            into->orphans = from->orphans;
            break;
        case LITRYN_PUBLISHING_WIDOWS:
            into->widows = from->widows;
            break;
        case LITRYN_PUBLISHING_START_INDENT:
            into->start_indent = from->start_indent;
            break;
        case LITRYN_PUBLISHING_FIRST_INDENT:
            into->first_indent = from->first_indent;
            break;
        case LITRYN_PUBLISHING_END_INDENT:
            into->end_indent = from->end_indent;
            break;
        case LITRYN_PUBLISHING_TAB_SIZE:
            into->tab_size = from->tab_size;
            break;
        case LITRYN_PUBLISHING_TAB_STOPS:
            into->tab_stops = from->tab_stops;
            break;
        case LITRYN_PUBLISHING_DROP_CAP:
            into->drop_cap = from->drop_cap;
            break;
        case LITRYN_PUBLISHING_DROP_CAP_LETTERS:
            into->drop_cap_letters = from->drop_cap_letters;
            break;
        case LITRYN_PUBLISHING_DROP_CAP_STYLE:
            into->drop_cap_style = from->drop_cap_style;
            break;
        case LITRYN_PUBLISHING_SPLIT:
            into->split = from->split;
            break;
        case LITRYN_PUBLISHING_SPLIT_GUTTER:
            into->split_gutter = from->split_gutter;
            break;
        case LITRYN_PUBLISHING_SPAN:
            into->span = from->span;
            break;
        case LITRYN_PUBLISHING_FIRST_LINE_STYLE:
            into->first_line_style = from->first_line_style;
            break;
        case LITRYN_PUBLISHING_BASELINE_GRID_ALIGN:
            into->baseline_grid_align = from->baseline_grid_align;
            break;
        case LITRYN_PUBLISHING_MARKER:
            memcpy(into->marker, from->marker, sizeof(into->marker));
            break;
        case LITRYN_PUBLISHING_MARKER_GAP:
            into->marker_gap = from->marker_gap;
            break;
        case LITRYN_PUBLISHING_HYPHENATE_MIN_WORD:
        case LITRYN_PUBLISHING_HYPHENATE_BEFORE:
        case LITRYN_PUBLISHING_HYPHENATE_AFTER:
        case LITRYN_PUBLISHING_HYPHENATE_LIMIT:
        case LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED:
        case LITRYN_PUBLISHING_HYPHENATE_ZONE:
        case LITRYN_PUBLISHING_HYPHENATE_ACROSS:
            litryn_publishing_paragraph_hyphenation(into, from, 1u << field);
            break;
        case LITRYN_PUBLISHING_KEEP_TOGETHER:
            into->keep_together = from->keep_together;
            break;
        case LITRYN_PUBLISHING_INDENT_AFTER:
            into->indent_after = from->indent_after;
            break;
        case LITRYN_PUBLISHING_BALANCE_LINES:
            into->balance_lines = from->balance_lines;
            break;
        default:
            break;
    }
    into->specified |= 1u << field;
}

/* The style a `style:` value names, `name` or `library.name`, into `id`. */
static litryn_result style_reference(builder *b, litryn_authored_handle value, const char **id)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, value, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL || own_issue(n))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    bool fits = false;
    TRY(declared_name(b, value, id, &fits));
    return fits ? LITRYN_OK : structure_error(b, value);
}

/* Where a style was declared: "" for the document, else its library's qualifier. */
static size_t style_origin(const litryn_publishing_style *style)
{
    if (!style->library)
    {
        return 0;
    }
    const char *dot = strchr(style->id, '.');
    return dot ? (size_t)(dot - style->id) : 0;
}

static bool same_origin(const litryn_publishing_style *a, const litryn_publishing_style *b)
{
    const size_t length = style_origin(a);
    return !a->library == !b->library && length == style_origin(b) && !memcmp(a->id, b->id, length);
}

/* Whether `style` is `ancestor` or builds on it through `base:`. */
static bool derives_from(const litryn_publishing_view *view, size_t style, size_t ancestor)
{
    for (size_t depth = 0; style != SIZE_MAX && depth <= view->style_count; ++depth) /* Acyclic. */
    {
        if (style == ancestor)
        {
            return true;
        }
        style = view->styles[style].base;
    }
    return false;
}

/* An element's styles (LANGUAGE §6): its own `style:` (step 2, `own`, may be null) first, then
 * its `for:` styles (step 3), most specific first: a property a
 * more specific style sets hides a less specific one's. At equal specificity the document's
 * styles hide a library's and a later library's an earlier one's; within one origin, a style
 * built on another matching style refines it, and two otherwise unrelated styles setting one
 * property on this element refuse here. Text goes to the candidates, paragraph fields to
 * `paragraph` (may be NULL); `style_id` gets the most specific style, whose chain supplies the
 * paragraph's composition, and `text_set` the text properties the styles set. */
/* The registry classes a text element takes among its own options (LANGUAGE §6 step 1). */
#define OWN_TEXT (1u << LITRYN_PROPERTY_TEXT)
#define OWN_ALL \
    (OWN_TEXT | (1u << LITRYN_PROPERTY_PARAGRAPH) | (1u << LITRYN_PROPERTY_COMPOSITION) | \
     (1u << LITRYN_PROPERTY_BOX))

/* Whether `key` is a property `out` takes as its own option; the element's call is then the first
 * of its own option sets. */
static bool own_property(shape *out, litryn_authored_handle node, const char *key)
{
    const litryn_property_class kind =
        litryn_property_class_of((const unsigned char *)key, strlen(key));
    if (kind == LITRYN_PROPERTY_PARAGRAPH && !strcmp(key, "indent-after") &&
        (!out->takes_indent_after || !(out->own_classes & (1u << kind))))
    {
        return out->takes_indent_after; /* Read by indent_after_of where taken. */
    }
    if (kind == LITRYN_PROPERTY_UNKNOWN || !(out->own_classes & (1u << kind)))
    {
        return false;
    }
    out->own_nodes[0] = node;
    out->own_count = out->own_count ? out->own_count : 1;
    return true;
}

/* Which owner set a text property, paragraph field or box property: an element's own options. */
#define OWN_OPTIONS (SIZE_MAX - 1)

/* The registry class of an option binding's name, LITRYN_PROPERTY_UNKNOWN for anything else. */
static litryn_result binding_class(builder *b, litryn_authored_entry entry,
                                   litryn_property_class *out, size_t *property)
{
    *out = LITRYN_PROPERTY_UNKNOWN;
    litryn_authored_node_info binding;
    TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
    if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING)
    {
        return LITRYN_OK;
    }
    char key[32] = {0};
    bool fits = false;
    TRY(name(b, entry.target, key, sizeof(key), &fits));
    *out = fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                : LITRYN_PROPERTY_UNKNOWN;
    *property = 0;
    if (*out == LITRYN_PROPERTY_BOX)
    {
        while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, *property), key))
        {
            ++*property;
        }
    }
    return LITRYN_OK;
}

/* The text properties written on the element, then on an item's list (LANGUAGE §6 step 1):
 * each the first among the element's candidates, hiding every style's; one written twice on one
 * element is ambiguous there. */
static litryn_result own_text(builder *b, size_t *text_owner, size_t *text_candidate,
                              bool *text_set)
{
    const litryn_typography_shape *s = b->shape;
    unsigned from[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {0};
    for (unsigned k = 0; s && k < s->own_count; ++k)
    {
        litryn_authored_node_info call;
        TRY(litryn_authored_result_node(b->request->authored, s->own_nodes[k], &call));
        for (size_t i = 0; i < call.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, s->own_nodes[k], i, &entry));
            if (litryn_publishing_omits(b->request->publishing, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            litryn_property_class kind;
            size_t unused;
            TRY(binding_class(b, entry, &kind, &unused));
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            const size_t before = b->candidates.length;
            TRY(collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                 LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            const size_t property =
                (size_t)((const candidate *)b->candidates.data)[before].property;
            if (from[property] == k + 1)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, entry.target,
                              (litryn_typography_property)property);
            }
            if (from[property])
            {
                b->candidates.length = before; /* The item's own hides its list's. */
                continue;
            }
            from[property] = k + 1;
            text_owner[property] = OWN_OPTIONS;
            text_candidate[property] = before;
            if (text_set)
            {
                text_set[property] = true;
            }
        }
    }
    return LITRYN_OK;
}

/* A paragraph scope's composition (LANGUAGE §6): its style's chain (`style`, NULL for none)
 * with its own options (`local`) over it, each field neither sets taken from the enclosing
 * paragraph scope's composition, else from the story's and the document's. A table's rows and
 * cells take the table's, which takes the enclosing scope's like any paragraph scope. */
static litryn_result scope_composition(builder *b, const char *style, litryn_authored_handle local,
                                       litryn_composition_resolution *out)
{
    const litryn_typography_context *parent =
        &((const litryn_typography_context *)b->result->store->contexts.data)[b->parent];
    if (parent->paragraph_scope && parent->paragraph_composition.present)
    {
        TRY(litryn_composition_resolve_over(
            b->result->allocator, b->request->source, b->request->source_id, b->request->authored,
            b->budget, b->request->publishing, &parent->paragraph_composition, style, local, out));
    }
    else
    {
        TRY(litryn_composition_resolve_scope(
            b->result->allocator, b->request->source, b->request->source_id, b->request->authored,
            b->budget, b->request->publishing, b->request->story, style, local, out));
    }
    /* Its `protrusion-amounts` table, held by digest where it is written (an inherited one is). */
    return out->outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED
               ? litryn_composition_amounts_intern(b->result->allocator, out, b->budget,
                                                   &b->result->store->protrusion)
               : LITRYN_OK;
}

/* The paragraph, box and composition properties written on the element, over everything its
 * styles set: an item's list's first, then the item's own (LANGUAGE §6 step 1). The graph read
 * the paragraph properties (litryn_publishing_element_paragraph); an element with no paragraph of
 * its own admits text properties only. */
static litryn_result own_paragraph(builder *b, litryn_authored_handle node,
                                   litryn_publishing_paragraph *paragraph)
{
    litryn_typography_shape *s = b->shape;
    bool composition = false;
    for (unsigned k = s ? s->own_count : 0; k-- > 0;)
    {
        litryn_authored_node_info call;
        TRY(litryn_authored_result_node(b->request->authored, s->own_nodes[k], &call));
        unsigned boxes = 0;
        for (size_t i = 0; i < call.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, s->own_nodes[k], i, &entry));
            if (litryn_publishing_omits(b->request->publishing, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            litryn_property_class kind;
            size_t at = 0;
            TRY(binding_class(b, entry, &kind, &at));
            if (kind == LITRYN_PROPERTY_UNKNOWN || kind == LITRYN_PROPERTY_TEXT ||
                kind == LITRYN_PROPERTY_COUNTER)
            {
                continue;
            }
            if (!paragraph || !b->request->publishing)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (kind == LITRYN_PROPERTY_COMPOSITION)
            {
                s->local_composition = s->own_nodes[k];
                composition = true;
            }
            else if (kind == LITRYN_PROPERTY_BOX)
            {
                litryn_authored_entry value;
                TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
                if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || (boxes & (1u << at)))
                {
                    return structure_error(b, entry.target);
                }
                boxes |= 1u << at;
                s->box[at] = value.target;
                s->box_set |= 1u << at;
                s->box_library &= ~(1u << at);
            }
        }
        litryn_publishing_paragraph written;
        if (paragraph &&
            litryn_publishing_element_paragraph(b->request->publishing, s->own_nodes[k], &written))
        {
            for (unsigned field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
            {
                if (written.specified & (1u << field))
                {
                    paragraph_field(paragraph, &written, field);
                }
            }
        }
    }
    if (!s || !paragraph || !b->request->publishing)
    {
        return LITRYN_OK;
    }
    if (!composition && s->paragraph_style && s->paragraph_style[0])
    {
        /* Its styles' composition (LANGUAGE §6): a heading's, item's, caption's or quote's
         * from the most specific style's chain, as a \\block's from its subject's. */
        TRY(litryn_composition_style_writes(b->request->source, b->request->source_id,
                                            b->request->authored, b->budget, b->request->publishing,
                                            s->paragraph_style, &composition));
        if (composition)
        {
            s->local_composition = litryn_authored_handle_null();
        }
    }
    if (!composition)
    {
        return LITRYN_OK; /* The enclosing scope's (finish_context). */
    }
    /* Its composition: its style's chain with its own composition options over it, as a
     * \\block's, over the enclosing scope's field by field (scope_composition). */
    litryn_composition_resolution resolved;
    TRY(scope_composition(b,
                          s->paragraph_style && s->paragraph_style[0] ? s->paragraph_style : NULL,
                          s->local_composition, &resolved));
    if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    s->paragraph_composition = resolved.spec;
    s->paragraph_composition.present = s->paragraph_composition.optimized = true;
    (void)node;
    return LITRYN_OK;
}

/* The `for:` styles matching (command, level, kind), most specific first, from
 * (*matched)[first], `*count` of them, sized by those that match rather than by every style:
 * `small` (room `room`) when they fit, else the builder's scratch, grown once to the most any
 * element matches and kept, so lowering allocates per element at most until it has grown.
 * `*read` false when the graph refuses the query. */
static litryn_result matching_styles(builder *b, const char *command, unsigned level,
                                     const char *kind, size_t first, size_t *small, size_t room,
                                     size_t **matched, size_t *count, bool *read)
{
    *matched = small;
    *count = 0;
    *read = litryn_publishing_for_styles(b->request->publishing, command, level, kind,
                                         small + first, room - first, count) == LITRYN_OK;
    if (!*read || *count <= room - first)
    {
        return LITRYN_OK;
    }
    const size_t want = *count;
    if (want > SIZE_MAX - first)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(&b->matching, first + want));
    size_t *held = b->matching.data;
    *read = litryn_publishing_for_styles(b->request->publishing, command, level, kind, held + first,
                                         want, count) == LITRYN_OK &&
            *count == want;
    *matched = held;
    return LITRYN_OK;
}

/* With `own_id` (a generated element's own `style`, NULL or empty for none) in place of `own`;
 * `small` holds `room` rows, the element's matches when they fit (matching_styles). */
static litryn_result collect_matched(builder *b, const char *command, unsigned level,
                                     const char *kind, litryn_authored_handle node,
                                     litryn_authored_handle own, const char *own_id,
                                     litryn_publishing_paragraph *paragraph, const char **style_id,
                                     bool *text_set, size_t *small, size_t room)
{
    const bool list_named = b->shape && b->shape->list_style_set;
    const bool named = litryn_authored_handle_is_valid(own) || (own_id && own_id[0]);
    /* Which matched style took each text property and paragraph field; SIZE_MAX if none, and
     * OWN_OPTIONS for the element's own options. */
    size_t text_owner[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    size_t text_candidate[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    for (size_t i = 0; i < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++i)
    {
        text_owner[i] = SIZE_MAX;
    }
    if (b->shape && b->shape->own_count && litryn_authored_handle_is_valid(node))
    {
        TRY(own_text(b, text_owner, text_candidate, text_set));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (!b->request->publishing)
    {
        if (named || list_named)
        {
            return structure_error(b, own); /* A named style needs the declarations. */
        }
        return own_paragraph(b, node, paragraph);
    }
    /* matched[0] is the element's own `style:` when it has one (step 2), and an item's list's
     * follows it: each hides every `for:` style per property and never ties with one. */
    const size_t first = (size_t)named + (size_t)list_named;
    size_t count = 0, *matched = small;
    bool read = false;
    TRY(matching_styles(b, command, level, kind, first, small, room, &matched, &count, &read));
    if (!read)
    {
        return structure_error(b, node);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, count));
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, node);
    }
    for (size_t n = 0; n < first; ++n)
    {
        /* The element's own `style:`, then an item's list's. */
        const bool list = n == 1 || !named;
        const litryn_authored_handle written = list ? b->shape->list_style : own;
        const char *id = "";
        if (litryn_authored_handle_is_valid(written))
        {
            TRY(style_reference(b, written, &id));
        }
        else if (own_id)
        {
            id = own_id;
        }
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.style_count));
        size_t at = 0;
        while (at < view.style_count && strcmp(view.styles[at].id, id))
        {
            ++at;
        }
        if (at == view.style_count)
        {
            /* Not a declared style: located at the name, as for \format(name). */
            return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, written,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        matched[n] = at;
        count += 1;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, count * (count + 1)));
    size_t field_owner[LITRYN_PUBLISHING_PARAGRAPH_FIELDS];
    size_t box_owner[LITRYN_PUBLISHING_BOX_PROPERTIES];
    for (size_t i = 0; i < LITRYN_PUBLISHING_BOX_PROPERTIES; ++i)
    {
        box_owner[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++i)
    {
        field_owner[i] = SIZE_MAX;
    }
    for (size_t m = 0; m < count; ++m)
    {
        const litryn_publishing_style *style = &view.styles[matched[m]];
        if (m == 0 && style_id)
        {
            *style_id = style->id;
        }
        const size_t before = b->candidates.length;
        litryn_publishing_paragraph declared = {0};
        TRY(collect_named_id(b, style->id, node, paragraph ? &declared : NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        candidate *items = b->candidates.data;
        size_t kept = before;
        for (size_t c = before; c < b->candidates.length; ++c)
        {
            const size_t property = items[c].property;
            const size_t owner = text_owner[property];
            if (owner == OWN_OPTIONS)
            {
                continue; /* Written on the element itself. */
            }
            if (owner != SIZE_MAX)
            {
                const litryn_publishing_style *earlier = &view.styles[matched[owner]];
                if (owner < first || earlier->specificity != style->specificity ||
                    !same_origin(earlier, style) || derives_from(&view, matched[owner], matched[m]))
                {
                    continue; /* Its own, a more specific, nearer or refining style set it. */
                }
                if (!derives_from(&view, matched[m], matched[owner]))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, node,
                                  (litryn_typography_property)property);
                }
                /* This style refines the earlier one: its value replaces the earlier's. */
                items[text_candidate[property]] = items[c];
                text_owner[property] = m;
                continue;
            }
            text_owner[property] = m;
            text_candidate[property] = kept;
            if (text_set)
            {
                text_set[property] = true;
            }
            items[kept++] = items[c];
        }
        b->candidates.length = kept;
        const unsigned chain_box = paragraph && b->shape ? b->chain_box_set : 0;
        for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if (!(chain_box & (1u << k)))
            {
                continue;
            }
            const size_t owner = box_owner[k];
            if (owner != SIZE_MAX)
            {
                const litryn_publishing_style *earlier = &view.styles[matched[owner]];
                if (owner < first || earlier->specificity != style->specificity ||
                    !same_origin(earlier, style) || derives_from(&view, matched[owner], matched[m]))
                {
                    continue;
                }
                if (!derives_from(&view, matched[m], matched[owner]))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
            }
            box_owner[k] = m;
            chain_box_take(b, k);
        }
        for (unsigned field = 0; paragraph && field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
        {
            if (!(declared.specified & (1u << field)))
            {
                continue;
            }
            const size_t owner = field_owner[field];
            if (owner != SIZE_MAX)
            {
                const litryn_publishing_style *earlier = &view.styles[matched[owner]];
                if (owner < first || earlier->specificity != style->specificity ||
                    !same_origin(earlier, style) || derives_from(&view, matched[owner], matched[m]))
                {
                    continue;
                }
                if (!derives_from(&view, matched[m], matched[owner]))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
            }
            field_owner[field] = m;
            paragraph_field(paragraph, &declared, field);
        }
    }
    return own_paragraph(b, node, paragraph);
}

/* The styles an element matches, as many as there are (matching_styles). */
static litryn_result collect_for_id(builder *b, const char *command, unsigned level,
                                    const char *kind, litryn_authored_handle node,
                                    litryn_authored_handle own, const char *own_id,
                                    litryn_publishing_paragraph *paragraph, const char **style_id,
                                    bool *text_set)
{
    size_t small[16];
    return collect_matched(b, command, level, kind, node, own, own_id, paragraph, style_id,
                           text_set, small, sizeof(small) / sizeof(*small));
}

static litryn_result collect_for(builder *b, const char *command, unsigned level, const char *kind,
                                 litryn_authored_handle node, litryn_authored_handle own,
                                 litryn_publishing_paragraph *paragraph, const char **style_id,
                                 bool *text_set)
{
    return collect_for_id(b, command, level, kind, node, own, NULL, paragraph, style_id, text_set);
}

static litryn_result written_binding(builder *b, litryn_authored_handle node, const char *key,
                                     litryn_authored_handle *out);

/* An `indent-after` written on `node` is a Boolean, which the graph reads (element_paragraphs);
 * text in braces is none. */
static litryn_result indent_after_value(builder *b, litryn_authored_handle node)
{
    litryn_authored_handle binding = litryn_authored_handle_null();
    if (litryn_authored_handle_is_valid(node))
    {
        TRY(written_binding(b, node, "indent-after", &binding));
    }
    if (litryn_authored_handle_is_valid(binding))
    {
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, binding, 0, &value));
        litryn_authored_node_info written;
        TRY(litryn_authored_result_node(b->request->authored, value.target, &written));
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE ||
            written.kind == LITRYN_AUTHORED_CONTENT_VALUE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
}

/* An element's `indent-after` (LANGUAGE §4), into out->indent_after where set: written on it,
 * else in the chain of its own style (`own`, or the style `own_id` names), else in its most
 * specific `for: \\command` style setting it. It never inherits. */
static litryn_result indent_after_of(builder *b, litryn_authored_handle node, const char *command,
                                     unsigned level, const char *kind, litryn_authored_handle own,
                                     const char *own_id, shape *out)
{
    const unsigned bit = 1u << LITRYN_PUBLISHING_INDENT_AFTER;
    out->takes_indent_after = true;
    out->indent_after_set = false;
    if (!b->request->publishing || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    TRY(indent_after_value(b, node));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_paragraph written;
    if (litryn_authored_handle_is_valid(node) &&
        litryn_publishing_element_paragraph(b->request->publishing, node, &written) &&
        (written.specified & bit))
    {
        out->indent_after_set = true;
        out->indent_after = written.indent_after;
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    const char *id = own_id ? own_id : "";
    if (litryn_authored_handle_is_valid(own))
    {
        TRY(style_reference(b, own, &id));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (id[0])
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.style_count));
        for (size_t at = 0; at < view.style_count; ++at)
        {
            if (!strcmp(view.styles[at].id, id))
            {
                if (view.styles[at].paragraph.specified & bit)
                {
                    out->indent_after_set = true;
                    out->indent_after = view.styles[at].paragraph.indent_after;
                    return LITRYN_OK;
                }
                break;
            }
        }
    }
    size_t small[16], *matched = small, count = 0;
    bool read = false;
    TRY(matching_styles(b, command, level, kind, 0, small, sizeof(small) / sizeof(*small), &matched,
                        &count, &read));
    if (!read)
    {
        return structure_error(b, node);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, count));
    for (size_t m = 0; m < count; ++m)
    {
        const litryn_publishing_paragraph *declared = &view.styles[matched[m]].paragraph;
        if (declared->specified & bit)
        {
            out->indent_after_set = true;
            out->indent_after = declared->indent_after;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* A heading's styles (LANGUAGE §6): its `for: \\heading` styles, most specific first; the
 * native heading look (bold, a size factor, keep-with-next, no first indent, balanced lines)
 * fills, per property, only what they leave unset, as a built-in style below every declared one.
 */
static litryn_result heading_styles(builder *b, litryn_authored_handle node, shape *out)
{
    litryn_publishing_paragraph declared = {0};
    TRY(collect_for(b, "heading", out->heading_level, "", node, out->own_style, &declared,
                    &out->paragraph_style, out->heading_set));
    const unsigned keep = 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT;
    if (!(declared.specified & keep))
    {
        declared.keep_with_next = 1;
        declared.specified |= keep;
    }
    const unsigned first = 1u << LITRYN_PUBLISHING_FIRST_INDENT;
    if (!(declared.specified & first))
    {
        declared.first_indent =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        declared.specified |= first;
    }
    const unsigned balance = 1u << LITRYN_PUBLISHING_BALANCE_LINES;
    if (!(declared.specified & balance))
    {
        declared.balance_lines = true;
        declared.specified |= balance;
    }
    out->paragraph_defaults = declared;
    out->heading_default = true;
    return indent_after_of(b, node, "heading", out->heading_level, "", out->own_style, NULL, out);
}

static litryn_result collect_named_value(builder *b, litryn_authored_handle value_node,
                                         litryn_publishing_paragraph *paragraph,
                                         litryn_composition_spec *composition,
                                         const char **style_id);

static litryn_result collect_named(builder *b, litryn_authored_handle binding,
                                   litryn_publishing_paragraph *paragraph,
                                   litryn_composition_spec *composition, const char **style_id)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, binding, &n));
    /* The style is the scope's subject: a positional argument holding one value. */
    if ((n.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT && n.kind != LITRYN_AUTHORED_BINDING) ||
        own_issue(n) || n.entry_count != 1 || n.child_count || n.reference_count ||
        !b->request->publishing)
    {
        return structure_error(b, binding);
    }
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(b->request->authored, binding, 0, &value));
    TRY(litryn_authored_result_node(b->request->authored, value.target, &n));
    if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || own_issue(n))
    {
        return structure_error(b, binding);
    }
    return collect_named_value(b, value.target, paragraph, composition, style_id);
}

/* The style a scope's subject or a text owner's `text-style:` names, `value` its symbol: its
 * text properties, and where asked its paragraph fields, box and composition. */
static litryn_result collect_named_value(builder *b, litryn_authored_handle value_node,
                                         litryn_publishing_paragraph *paragraph,
                                         litryn_composition_spec *composition,
                                         const char **style_id)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, value_node, &n));
    if (own_issue(n))
    {
        return structure_error(b, value_node);
    }
    if (n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        /* The subject names a style. */
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value_node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const char *id = "";
    bool fits = false;
    TRY(declared_name(b, value_node, &id, &fits));
    if (!fits)
    {
        return structure_error(b, value_node);
    }
    if (style_id)
    {
        *style_id = id;
    }
    TRY(collect_named_id(b, id, value_node, paragraph));
    if (paragraph && b->shape && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* The scope's style sets its box where its own options do not. */
        for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if (b->chain_box_set & (1u << k))
            {
                chain_box_take(b, k);
            }
        }
    }
    if (composition)
    {
        litryn_composition_resolution resolved;
        TRY(scope_composition(b, id, litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        *composition = resolved.spec;
        composition->present = composition->optimized = true;
    }
    return LITRYN_OK;
}

/* The document's style, the root of text inheritance: the `\\document` call's own text properties,
 * then the chain its `style:` names, are the document defaults, a library's included. */
static bool root_style(builder *b, litryn_authored_handle child);

/* The document's style from this source's own chain, leaf first, of any length: its text-class
 * options only. */
static litryn_result local_defaults(builder *b, litryn_authored_handle subject,
                                    const litryn_authored_handle *chain, size_t count)
{
    if (!count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* A nearer style's property hides a base's; one style repeating a name stays ambiguous. */
    bool selected[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
    for (size_t k = 0; k < count; ++k)
    {
        bool own[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(b->request->authored, chain[k], &n));
        for (size_t j = 0; j < n.entry_count; ++j)
        {
            litryn_authored_entry entry;
            litryn_authored_node_info binding;
            TRY(litryn_authored_result_entry(b->request->authored, chain[k], j, &entry));
            if (litryn_publishing_omits(b->request->publishing, entry.target))
            {
                continue; /* Left out by the graph: as if not written. */
            }
            TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
            char key[24] = {0};
            bool fits = false;
            if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                binding.kind == LITRYN_AUTHORED_BINDING)
            {
                TRY(name(b, entry.target, key, sizeof(key), &fits));
            }
            if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                binding.kind != LITRYN_AUTHORED_BINDING)
            {
                continue; /* The style's subject. */
            }
            const litryn_property_class kind =
                fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                     : LITRYN_PROPERTY_UNKNOWN;
            if (kind == LITRYN_PROPERTY_UNKNOWN &&
                (!fits || (strcmp(key, "base") && strcmp(key, "for") &&
                           !(k == 0 && litryn_publishing_document_option(key)))))
            {
                /* No property at all, nor the `\\document` call's own option (chain[0]): refused
                 * here as the graph refuses it. */
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            TRY(collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                 LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION));
            candidate *items = b->candidates.data;
            const size_t property = items[b->candidates.length - 1].property;
            if (selected[property])
            {
                --b->candidates.length;
            }
            own[property] = true;
        }
        for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
        {
            selected[p] = selected[p] || own[p];
        }
    }
    return LITRYN_OK;
}

static litryn_result collect_defaults(builder *b)
{
    if (litryn_authored_handle_equal(b->configuration, litryn_authored_handle_null()))
    {
        return LITRYN_OK;
    }
    const litryn_authored_handle subject =
        litryn_authored_handle_equal(b->style_value, litryn_authored_handle_null())
            ? b->configuration
            : b->style_value;
    litryn_publishing_view view;
    if (b->request->publishing)
    {
        if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
            view.document_style == SIZE_MAX)
        {
            return structure_error(b, subject);
        }
        return collect_named_id_as(b, view.styles[view.document_style].id, subject, NULL,
                                   LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION);
    }
    /* Without a graph: this source's own chain, leaf first, its text-class options only. */
    const litryn_document_config config = {.declaration = b->configuration,
                                           .style_value = b->style_value};
    litryn_vector chain;
    TRY(litryn_vector_init(&chain, b->result->allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_result r =
        litryn_document_style_local_chain(b->request->source, b->request->source_id,
                                          b->request->authored, &config, b->budget, &chain);
    r = r == LITRYN_OK ? local_defaults(b, subject, chain.data, chain.length) : r;
    litryn_vector_destroy(&chain);
    return r;
}

/* The native heading look for levels 1-6, shared by authored \\heading and generated heading
 * Content: bold and an exact size factor of the inherited size, each where the heading's styles
 * leave it unset, and keep-with-next. */
static const litryn_u64 heading_numerators[] = {2, 3, 5, 9, 1, 1};
static const litryn_u64 heading_denominators[] = {1, 2, 4, 8, 1, 1};

static litryn_result heading_defaults(builder *b, unsigned level, size_t parent,
                                      litryn_authored_handle supplier, const bool *set)
{
    if (level < 1 || level > 6 || parent >= b->result->store->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typography_context *p = b->result->store->contexts.data;
    const litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH,
                                  .as.length = p[parent].values->font_size};
    litryn_quantity factor;
    litryn_quantity scaled;
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_scalar(heading_numerators[level - 1], heading_denominators[level - 1],
                               false, &outcome, &factor));
    TRY(litryn_quantity_binary(size, factor, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &scaled));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, supplier, LITRYN_TYPOGRAPHY_FONT_SIZE);
    }
    candidate *c;
    if (!set[LITRYN_TYPOGRAPHY_FONT_WEIGHT])
    {
        TRY(append_candidate(b, LITRYN_TYPOGRAPHY_FONT_WEIGHT, LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION,
                             supplier, supplier));
        c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
        c->native = true;
        c->typed = (litryn_content_property){.kind = LITRYN_PRESENTATION_STRONG,
                                             .as.choice = LITRYN_TYPOGRAPHY_BOLD};
    }
    if (!set[LITRYN_TYPOGRAPHY_FONT_SIZE])
    {
        TRY(append_candidate(b, LITRYN_TYPOGRAPHY_FONT_SIZE, LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION,
                             supplier, supplier));
        c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
        c->native = true;
        c->typed = (litryn_content_property){.kind = LITRYN_PRESENTATION_SIZE, .as.size = scaled};
    }
    return LITRYN_OK;
}

/* A shape's generated text: `length` bytes, then the bytes of `after` up to its NUL, held in the
 * builder's arena. */
static litryn_result generated_bytes(builder *b, shape *out, const void *bytes, size_t length,
                                     const char *after)
{
    const size_t tail = strlen(after);
    if (length > SIZE_MAX - tail || b->generated.length > SIZE_MAX - (length + tail))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(&b->generated, b->generated.length + length + tail));
    out->generated_at = b->generated.length;
    if (length)
    {
        TRY(litryn_vector_append(&b->generated, bytes, length));
    }
    if (tail)
    {
        TRY(litryn_vector_append(&b->generated, after, tail));
    }
    out->generated_length = length + tail;
    return LITRYN_OK;
}

static litryn_result generated_text(builder *b, shape *out, const char *first, const char *after)
{
    return generated_bytes(b, out, first, strlen(first), after);
}

/* An item's marker and, `label` true, its label: `length` bytes held in the generated bytes. */
static litryn_result marker_hold(builder *b, shape *out, const char *bytes, size_t length,
                                 bool label)
{
    out->marker_at = b->generated.length;
    out->marker_length = length;
    TRY(length ? litryn_vector_append(&b->generated, bytes, length) : LITRYN_OK);
    if (label)
    {
        out->label_at = out->marker_at;
        out->label_length = length;
        out->labelled = true;
    }
    return LITRYN_OK;
}

/* The kind a numbered element's `for:` styles select (LANGUAGE §8), as collect_for reads it:
 * `\\heading(level:)`, `\\figure(kind:)`, `\\list(kind: numbered, level:)`, … */
typedef struct counted_kind
{
    const char *command;
    unsigned level;
    const char *variant;
} counted_kind;

/* A numbered element's label style (counter_style). */
static litryn_result label_style(builder *b, litryn_authored_handle node,
                                 litryn_authored_handle own, litryn_authored_handle written,
                                 counted_kind kind, shape *out);

/* `numbering:` (LANGUAGE §8): a style's name, `none`, or a format string; `start:` a whole
 * number from 1. Anything else is refused at the value. */
static litryn_result counter_value(builder *b, litryn_authored_handle value, bool start)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    bool valid = false;
    if (start && v.kind == LITRYN_AUTHORED_NUMBER_LITERAL)
    {
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, value, &q));
        valid = q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_SCALAR &&
                !q.value.as.scalar.negative && q.value.as.scalar.denominator == 1 &&
                q.value.as.scalar.numerator >= 1 && q.value.as.scalar.numerator <= UINT_MAX;
    }
    else if (!start && v.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(b->request->authored, value, &sentinel));
        valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
    }
    else if (!start &&
             (v.kind == LITRYN_AUTHORED_SYMBOL || v.kind == LITRYN_AUTHORED_STRING_LITERAL))
    {
        litryn_semantic_numbering n;
        if (v.kind == LITRYN_AUTHORED_SYMBOL)
        {
            /* A style's name: `upper-alpha`, the longest, fits; a longer name is none. */
            char text[16] = {0};
            bool fits = false;
            TRY(name(b, value, text, sizeof(text), &fits));
            valid = fits && litryn_semantic_numbering_read(text, strlen(text), false, &n);
        }
        else
        {
            /* A format, read whole however long. One holding a placeholder its element does not
             * take is the semantic index's problem, at that placeholder. */
            litryn_vector bytes = {0};
            TRY(litryn_vector_init(&bytes, b->result->allocator, 1, 1));
            size_t read = 0;
            litryn_result r = litryn_authored_decode_string(
                b->request->source, b->request->source_id, b->request->authored, value, b->budget,
                &bytes, &read, &valid);
            litryn_vector_destroy(&bytes);
            TRY(r);
        }
    }
    return valid ? LITRYN_OK
                 : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* \\heading(id, level: 1..6, numbering:, start:){inline}, the id its subject. Level, id and
 * numbering are semantics; appearance is the heading-N paragraph style or the
 * native role defaults, never a local property. */
static litryn_result collect_heading(builder *b, litryn_authored_handle node, shape *out)
{
    const litryn_authored_node_info info = out->info;
    char spelling[16] = {0};
    bool fits = false;
    TRY(name(b, node, spelling, sizeof(spelling), &fits));
    if (!fits || strcmp(spelling, "heading") != 0)
    {
        return structure_error(b, node);
    }
    out->style = out->paragraph = true;
    out->own_classes = OWN_ALL;
    out->takes_indent_after = true;
    bool seen[7] = {false};
    size_t arguments = 0;
    litryn_authored_handle label = litryn_authored_handle_null();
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
        /* The id is the subject: `\\heading(method, level: 2){…}`. */
        const bool positional = entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                                argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT &&
                                arguments == 0;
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
        bool key_fits = false;
        if (!positional)
        {
            TRY(name(b, entry.target, key, sizeof(key), &key_fits));
        }
        const size_t field = positional                    ? 1
                             : !key_fits                   ? 7
                             : !strcmp(key, "level")       ? 0
                             : !strcmp(key, "numbering")   ? 2
                             : !strcmp(key, "style")       ? 3
                             : !strcmp(key, "contents")    ? 4
                             : !strcmp(key, "start")       ? 5
                             : !strcmp(key, "label-style") ? 6
                                                           : 7;
        if (field == 7 && key_fits && own_property(out, node, key))
        {
            continue; /* A property written on the heading (collect_for_id reads it). */
        }
        if (field == 7)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (seen[field])
        {
            return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        seen[field] = true;
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, value.target, &v));
        if (field == 2 || field == 5)
        {
            if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || own_issue(v))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(counter_value(b, value.target, field == 5));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            continue;
        }
        const litryn_authored_kind expected = field == 0   ? LITRYN_AUTHORED_NUMBER_LITERAL
                                              : field == 4 ? LITRYN_AUTHORED_BOOLEAN_LITERAL
                                                           : LITRYN_AUTHORED_SYMBOL;
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || v.kind != expected || own_issue(v))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (field == 0)
        {
            litryn_quantity_evaluation q;
            TRY(evaluate_named(b, value.target, &q));
            if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
                q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
                q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            out->heading_level = (unsigned)q.value.as.scalar.numerator;
        }
        if (field == 3)
        {
            out->own_style = value.target;
        }
        if (field == 6)
        {
            label = value.target;
        }
    }
    if (!out->heading_level)
    {
        out->heading_level = 1; /* LANGUAGE §3: the level defaults to 1. */
    }
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body) || body.child_count == 0)
    {
        return structure_error(b, out->body);
    }
    /* One inline paragraph: a blank-line separator splits it and refuses. */
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &child));
        if (litryn_publishing_omits(b->request->publishing, child))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
            (child_info.kind == LITRYN_AUTHORED_PARAGRAPH && body.child_count != 1))
        {
            return structure_error(b, child);
        }
    }
    if (b->request->publishing)
    {
        const litryn_semantic_entry *entry = litryn_semantic_find_node(index_of(b), node);
        if (entry && entry->number[0])
        {
            TRY(generated_text(b, out, entry->number, " "));
            TRY(label_style(b, node, out->own_style, label,
                            (counted_kind){"heading", out->heading_level, ""}, out));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        else if (litryn_authored_handle_is_valid(label))
        {
            const char *unused;
            TRY(style_reference(b, label, &unused)); /* A style's name, numbered or not. */
        }
    }
    return heading_styles(b, node, out);
}

/* The single binding value of `key`, or null. Unknown keys refuse: the closed
 * option names are given by the caller as a NULL-terminated list. */
/* Whether artwork owner `artwork` of the graph declares an input named `key`. */
static litryn_result artwork_input(builder *b, size_t artwork, const char *key, bool *out)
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

static litryn_result native_options(builder *b, litryn_authored_handle node, shape *out,
                                    const char *const *keys, litryn_authored_handle *values,
                                    bool body)
{
    const litryn_authored_node_info info = out->info;
    size_t count = 0;
    /* `id`, `to`, `of` and `file` are subjects (LANGUAGE §2): the first argument gives one
     * without its name, as in `\\figure(wall, …)`, `\\link(method)`, `\\contents(\\heading)`
     * and `\\image("wall.png", …)`, and its name is no option. */
    size_t subject = SIZE_MAX;
    while (keys[count])
    {
        if (!strcmp(keys[count], "id") || !strcmp(keys[count], "to") ||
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
            TRY(name(b, entry.target, key, sizeof(key), &fits));
            field = 0;
            /* A key spelled "=name" is that option by name only, never a subject. */
            while (field < count && (!fits || field == subject ||
                                     strcmp(key, keys[field] + (keys[field][0] == '='))))
            {
                ++field;
            }
        }
        if (field == count && fits && own_property(out, node, key))
        {
            continue; /* A property written on the element (collect_for_id reads it). */
        }
        if (field == count && fits && b->inputs_of)
        {
            /* An input of the artwork this use places, which the graph reads (text_uses). */
            bool input = false;
            TRY(artwork_input(b, b->inputs_of - 1, key, &input));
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

static litryn_result value_kind(builder *b, litryn_authored_handle value,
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
static litryn_result value_symbol(builder *b, litryn_authored_handle value, const char **id)
{
    *id = "";
    TRY(value_kind(b, value, LITRYN_AUTHORED_SYMBOL));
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

/* \\color(value){…}: the short form of \\format(color: value) (LANGUAGE §2), one property and no
 * other options. */
static litryn_result collect_color(builder *b, litryn_authored_handle node, shape *out)
{
    const litryn_authored_node_info info = out->info;
    out->style = true;
    litryn_authored_handle subject = litryn_authored_handle_null();
    litryn_authored_handle argument = litryn_authored_handle_null();
    bool parts = false;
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
        litryn_authored_node_info a;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &a));
        /* Its colour, or that colour's parts written as its options (LANGUAGE §8). */
        static const char *const colour_parts[] = {"r", "g", "b", "c",    "m",    "y",
                                                   "k", "l", "a", "gray", "spot", "fallback"};
        bool part = false;
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && a.kind == LITRYN_AUTHORED_BINDING &&
            a.entry_count == 1 && !own_issue(a))
        {
            char key[16] = {0};
            bool fits = false;
            TRY(name(b, entry.target, key, sizeof(key), &fits));
            for (size_t k = 0; fits && !part && k < sizeof(colour_parts) / sizeof(*colour_parts);
                 ++k)
            {
                part = !strcmp(key, colour_parts[k]);
            }
        }
        if (part && !litryn_authored_handle_is_valid(subject))
        {
            parts = true;
            argument = litryn_authored_handle_is_valid(argument) ? argument : entry.target;
            continue;
        }
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            a.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT || parts ||
            litryn_authored_handle_is_valid(subject) || a.entry_count != 1 || own_issue(a))
        {
            /* Another option, or a second value: it takes only its one property. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        subject = value.target;
        argument = entry.target;
    }
    if (parts)
    {
        subject = node; /* The call is the colour its parts write (color_value.c). */
    }
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE || !litryn_authored_handle_is_valid(subject))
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
    /* Resolved as a written `color:` value is, with this call as its supplier. */
    return append_candidate(b, LITRYN_TYPOGRAPHY_TEXT_COLOR, LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION,
                            argument, subject);
}

/* \\nobreak{…} (LANGUAGE §8): its text stays on one line, and `\\nobreak{10 mm}` is how a
 * non-breaking space is written. It takes no options; its spaces still stretch. */
static litryn_result collect_nobreak(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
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
    out->style = true;
    out->nobreak = true;
    return LITRYN_OK;
}

/* \\break(kind) (LANGUAGE "\\break"): bodiless, its one subject the place the next paragraph
 * starts, written alone or as `kind:`; page when left out. */
static litryn_result collect_break(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const kinds[] = {"column", "frame", "page", "left", "right"};
    const litryn_authored_node_info info = out->info;
    litryn_authored_handle subject = litryn_authored_handle_null();
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (litryn_publishing_omits(b->request->publishing, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info a;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &a));
        bool named = false;
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && a.kind == LITRYN_AUTHORED_BINDING &&
            a.entry_count == 1 && !own_issue(a))
        {
            char key[8] = {0};
            bool fits = false;
            TRY(name(b, entry.target, key, sizeof(key), &fits));
            named = fits && !strcmp(key, "kind");
        }
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            (a.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT && !named) ||
            litryn_authored_handle_is_valid(subject) || a.entry_count != 1 || own_issue(a))
        {
            /* A body, another option or a second kind: it takes its one kind alone. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        subject = value.target;
    }
    if (!litryn_authored_handle_is_valid(subject))
    {
        out->break_kind = 3; /* `\\break` alone: a page break. */
        out->leaf = true;
        return LITRYN_OK;
    }
    const char *kind = "";
    TRY(value_symbol(b, subject, &kind));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < sizeof(kinds) / sizeof(*kinds); ++k)
    {
        if (!strcmp(kind, kinds[k]))
        {
            out->break_kind = (unsigned char)(k + 1);
            out->leaf = true;
            return LITRYN_OK;
        }
    }
    return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* \\quote{…} (LANGUAGE §4): a block quotation, a paragraph scope whose paragraphs take its
 * `for: \\quote` styles and own `style:`. Like a list item it nests block scopes and indents by
 * a step, 0.25in unless a style sets `start-indent`; in PDF it is a BlockQuote. */
static litryn_result collect_quote(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_ALL;
    out->takes_indent_after = true;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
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
    out->style = out->paragraph = out->list_item = true;
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE;
    TRY(collect_for(b, "quote", 0, "", node, out->own_style, &out->paragraph_defaults,
                    &out->paragraph_style, NULL));
    return indent_after_of(b, node, "quote", 0, "", out->own_style, NULL, out);
}

/* One of a closed set of words, `numbered` or `title`: never qualified by a library, since it
 * names no declaration. */
static litryn_result value_word(builder *b, litryn_authored_handle value, char word[WORD_BYTES])
{
    TRY(value_kind(b, value, LITRYN_AUTHORED_SYMBOL));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool fits = false;
    TRY(name(b, value, word, WORD_BYTES, &fits));
    return fits ? LITRYN_OK
                : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                         LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* What `\\ref(show:)` asks of its target (LANGUAGE §8). */
typedef enum reference_show
{
    SHOW_LABEL,  /* The formatted label, "Figure 2.1"; the default. */
    SHOW_NUMBER, /* Only its number, "2.1". */
    SHOW_TITLE,
    SHOW_LABEL_TITLE, /* The label, a space and the title, "1.3 The ford". */
    SHOW_PAGE         /* The label of the page its target was set on (LANGUAGE §12). */
} reference_show;

/* What a reference reads of its target: its label, its number, its title, or its label and title.
 * A label, number or title asked of a target with none stands as `?`, a problem of its own
 * (LANGUAGE §8 "\ref"). */
/* A label as a reference reads it (LANGUAGE §8): a `{tab}` at either end left out and one
 * between its parts a space, then `after`. */
static litryn_result read_label(builder *b, shape *out, const char *label, const char *after)
{
    size_t start = 0, end = strlen(label);
    for (; start < end && label[start] == '\t'; ++start)
    {
    }
    for (; end > start && label[end - 1] == '\t'; --end)
    {
    }
    TRY(generated_bytes(b, out, label + start, end - start, after));
    char *const held = (char *)b->generated.data + out->generated_at;
    for (size_t k = 0; k < end - start; ++k)
    {
        held[k] = held[k] == '\t' ? ' ' : held[k];
    }
    return LITRYN_OK;
}

static litryn_result entry_text(builder *b, const litryn_semantic_entry *target,
                                reference_show show, shape *out)
{
    if (show == SHOW_LABEL_TITLE)
    {
        const char *const label = target->number[0] ? target->number : "?";
        const char *const title = target->title[0] ? target->title : "?";
        const size_t title_length = strlen(title);
        TRY(read_label(b, out, label, " "));
        const size_t label_length = out->generated_length;
        TRY(litryn_vector_append(&b->generated, title, title_length));
        out->generated_length += title_length;
        out->generated_title = true;
        out->generated_title_start = label_length;
        return LITRYN_OK;
    }
    if (show != SHOW_TITLE && !target->number[0])
    {
        return generated_text(b, out, "", "?");
    }
    if (show != SHOW_TITLE)
    {
        if (show == SHOW_LABEL)
        {
            return read_label(b, out, target->number, ""); /* "1.2", "Figure 3". */
        }
        const size_t start = target->number_start;
        const size_t end = target->number_end;
        if (start > end || end > strlen(target->number))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return generated_bytes(b, out, target->number + start, end - start, "");
    }
    if (!target->title[0])
    {
        return generated_text(b, out, "", "?");
    }
    out->generated_title = true;
    out->generated_title_start = 0;
    return generated_text(b, out, "", target->title);
}

/* What a reference to label reads. A missing target stands as `?` (LANGUAGE "Problems and their
 * stand-ins"), the problem listed by the semantic index (2001). */
static litryn_result reference_text(builder *b, const char *label, reference_show show, shape *out)
{
    const litryn_semantic_entry *target = litryn_semantic_find_label(index_of(b), label);
    if (!target)
    {
        return generated_text(b, out, "", "?");
    }
    return entry_text(b, target, show, out);
}

/* The heading kind a running head reads: `\\heading`, any level, or `\\heading(level: k)`. Zero
 * in *level for any; a refusal at the value otherwise. */
static litryn_result heading_kind(builder *b, litryn_authored_handle value, unsigned *level)
{
    *level = 0;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, value, &info));
    char command[16] = {0};
    bool fits = false;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !own_issue(info))
    {
        TRY(name(b, value, command, sizeof(command), &fits));
    }
    if (!fits || strcmp(command, "heading"))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, value, i, &entry));
        if (litryn_publishing_omits(b->request->publishing, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        char key[8] = {0};
        bool key_fits = false;
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
            argument.kind == LITRYN_AUTHORED_BINDING && argument.entry_count == 1 &&
            !own_issue(argument))
        {
            TRY(name(b, entry.target, key, sizeof(key), &key_fits));
        }
        if (!key_fits || strcmp(key, "level") || *level)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry level_value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &level_value));
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, level_value.target, &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
            q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, level_value.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        *level = (unsigned)q.value.as.scalar.numerator;
    }
    return LITRYN_OK;
}

/* \\ref(\\heading(level: k), show:, which:, from:) (LANGUAGE §8): a running head, the heading
 * of that kind current on the page of the repeated text that holds it. `which: first | last` is
 * the first or last such heading on the page; without it, or with none on the page, the last one
 * on an earlier page. `from:` names the text owner whose headings are read (a paginate or story);
 * by default the paginate whose page it is (a page written in a paginate's text is that
 * paginate's), and on any other designed page every text owner, in reading order. No heading
 * qualifying shows nothing. Admitted in repeated text only, which is composed after the text
 * owners and cannot change their layout; in a text owner it would make pagination depend on its
 * own result, so it is refused there, at the heading kind, until page references settle. */
static litryn_result running_head(builder *b, const litryn_authored_handle *values,
                                  reference_show show, shape *out)
{
    unsigned level = 0;
    TRY(heading_kind(b, values[0], &level));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    unsigned which = 0; /* 1 first, 2 last. */
    if (litryn_authored_handle_is_valid(values[2]))
    {
        char word[WORD_BYTES];
        TRY(value_word(b, values[2], word));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        which = !strcmp(word, "first") ? 1u : !strcmp(word, "last") ? 2u : 0u;
        if (!which)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[2],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    if (b->request->story >= view.story_count || !view.stories[b->request->story].instance ||
        !b->request->placements)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[0],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const size_t instance = view.stories[b->request->story].instance - 1;
    const size_t page = instance < view.instance_count ? view.instances[instance].page : SIZE_MAX;
    if (page >= view.page_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t owner = SIZE_MAX; /* Every text owner. */
    if (litryn_authored_handle_is_valid(values[3]))
    {
        const char *id;
        TRY(value_symbol(b, values[3], &id));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        for (size_t i = 0; i < view.source_story_count && owner == SIZE_MAX; ++i)
        {
            owner = !view.stories[i].own && !strcmp(view.stories[i].id, id) ? i : SIZE_MAX;
        }
        for (size_t i = 0; i < view.sequence_count && owner == SIZE_MAX; ++i)
        {
            owner = !strcmp(view.sequences[i].id, id) ? view.sequences[i].story : SIZE_MAX;
        }
        if (owner == SIZE_MAX)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[3],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    else
    {
        const litryn_publishing_page *p = &view.pages[page];
        const size_t sequence = p->sequence != SIZE_MAX ? p->sequence
                                : p->inserted           ? p->inserted - 1
                                                        : SIZE_MAX;
        owner = sequence < view.sequence_count ? view.sequences[sequence].story : SIZE_MAX;
    }
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entries = index->entries.data;
    const litryn_semantic_placement *placed = b->request->placements->items;
    size_t first = SIZE_MAX, last = SIZE_MAX, before = SIZE_MAX;
    for (size_t k = 0; k < b->request->placements->count; ++k)
    {
        if (placed[k].entry >= index->entries.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_semantic_entry *e = &entries[placed[k].entry];
        if (e->kind != LITRYN_SEMANTIC_HEADING || (level && e->level != level) ||
            (owner != SIZE_MAX && e->story != owner))
        {
            continue;
        }
        if (placed[k].page == page)
        {
            first = first == SIZE_MAX ? k : first;
            last = k;
        }
        else if (placed[k].page < page)
        {
            before = k;
        }
    }
    size_t chosen = which == 1 ? first : which == 2 ? last : SIZE_MAX;
    chosen = chosen == SIZE_MAX ? before : chosen;
    out->leaf = true;
    out->generated_length = 0;
    return chosen == SIZE_MAX ? LITRYN_OK
                              : entry_text(b, &entries[placed[chosen].entry], show, out);
}

static litryn_result page_read(builder *b, litryn_authored_handle node, const char *label,
                               shape *out);

/* A page field's key (litryn_semantic_page): its place, `place` (`n` bytes), then its text
 * owner's id, whole, held in the builder's names. */
static litryn_result page_key(builder *b, const char *place, int n, const char *id,
                              const char **out)
{
    const size_t length = strlen(id);
    if (n < 0 || length > SIZE_MAX - (size_t)n)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *key = NULL;
    TRY(litryn_held_text_make(&b->names, (size_t)n + length, &key));
    memcpy(key, place, (size_t)n);
    memcpy(key + (size_t)n, id, length);
    *out = key;
    return LITRYN_OK;
}

/* \\ref(id, show: page) (LANGUAGE §12): the label of the page its target was set on, as the
 * last settle pass placed it (the fixed assumption on the first), recorded with the reference's
 * origin so composition can repeat until every value read is where its target was set. A target
 * set on no page (overset, or in no frame) shows `?`. */
static litryn_result page_reference(builder *b, litryn_authored_handle node, const char *label,
                                    shape *out)
{
    if (!litryn_semantic_find_label(index_of(b), label))
    {
        return reference_text(b, label, SHOW_PAGE, out); /* `?`, reads no page. */
    }
    return page_read(b, node, label, out);
}

/* The page value under key, recorded with the reading node's origin (LANGUAGE §12). A key
 * set on no page shows `?`. */
static litryn_result page_read_at(builder *b, litryn_authored_origin origin, const char *label,
                                  shape *out);

static litryn_result page_read(builder *b, litryn_authored_handle node, const char *label,
                               shape *out)
{
    litryn_authored_origin origin;
    TRY(litryn_authored_result_origin(b->request->authored, node, 0, &origin));
    return page_read_at(b, origin, label, out);
}

/* As page_read, the reading origin given: a generated field's is its call's. */
static litryn_result page_read_at(builder *b, litryn_authored_origin origin, const char *label,
                                  shape *out)
{
    const char *page;
    TRY(litryn_semantic_page_read(b->request->pages, label, origin, &page));
    return generated_text(b, out, "", page[0] ? page : "?");
}

/* \\ref(id, show: label|number|title|label-title|page), the target its subject: resolved before
 * layout from the semantic index. A missing target stays visible as generated text, reported by
 * preflight. With a heading kind as its subject it is a running head (running_head). */
static litryn_result reference_shape(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"to", "show", "which", "from", NULL};
    litryn_authored_handle values[4];
    TRY(native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]) || !b->request->publishing)
    {
        return structure_error(b, node);
    }
    reference_show show = SHOW_LABEL;
    if (litryn_authored_handle_is_valid(values[1]))
    {
        char word[WORD_BYTES];
        TRY(value_word(b, values[1], word));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        if (!strcmp(word, "title"))
        {
            show = SHOW_TITLE;
        }
        else if (!strcmp(word, "label-title"))
        {
            show = SHOW_LABEL_TITLE;
        }
        else if (!strcmp(word, "number"))
        {
            show = SHOW_NUMBER;
        }
        else if (!strcmp(word, "page"))
        {
            show = SHOW_PAGE;
        }
        else if (strcmp(word, "label"))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_authored_node_info target;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &target));
    if (target.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        if (show == SHOW_PAGE)
        {
            /* A heading kind is read on a page; it has no page of its own to show. */
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        return running_head(b, values, show, out);
    }
    for (size_t i = 2; i < 4; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            /* `which:` and `from:` choose among headings of a kind, never an id's one target. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[i],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    const char *label;
    TRY(value_symbol(b, values[0], &label));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->leaf = true;
    size_t row;
    if (!litryn_semantic_find_label(index_of(b), label) &&
        litryn_publishing_element_find(b->request->publishing, label, &row))
    {
        /* A page, frame, story or paginate has no label, number or title of its own: a
         * reference to one shows its page, "continued on page 34" (LANGUAGE §8, §12), the
         * page a page is, a frame's page or where a story's first line was set. */
        if (show == SHOW_NUMBER || show == SHOW_TITLE || show == SHOW_LABEL_TITLE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        return page_read(b, node, label, out);
    }
    if (show == SHOW_PAGE)
    {
        return page_reference(b, node, label, out);
    }
    return reference_text(b, label, show, out);
}

/* \\contents(\\heading, depth: N): generated read-only paragraphs, one per reading-order heading
 * of level 1..N that is not `contents: false`, resolved before layout from the semantic index.
 * The subject says what is listed and defaults to headings; `\\table` and `\\figure` list the
 * reading-order tables or figures instead (depth is a heading's), each not `contents: false`.
 * Page numbers settle as page references do. */
static litryn_result contents_paragraph(builder *b, litryn_authored_handle node, const char *own_id,
                                        shape *out);

static litryn_result collect_contents(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"of", "depth", "style", "page-numbers", NULL};
    litryn_authored_handle values[4];
    out->takes_indent_after = true;
    TRY(native_options(b, node, out, keys, values, false));
    out->own_style = values[2];
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return structure_error(b, node);
    }
    if (litryn_authored_handle_is_valid(values[0]))
    {
        /* A selector call with no options: `\\heading`. */
        litryn_authored_node_info of;
        TRY(litryn_authored_result_node(b->request->authored, values[0], &of));
        char command[16] = {0};
        bool fits = false;
        if (of.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !own_issue(of))
        {
            TRY(name(b, values[0], command, sizeof(command), &fits));
        }
        if (of.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || own_issue(of))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        const bool figures = fits && !strcmp(command, "figure");
        if (!fits || (strcmp(command, "heading") && strcmp(command, "table") && !figures) ||
            of.entry_count > (figures ? 1u : 0u))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (!strcmp(command, "table"))
        {
            out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_TABLES;
        }
        if (figures)
        {
            /* `\\contents(\\figure(kind: plate))`: one kind's figures (LANGUAGE §8). */
            out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
            static const char *const kind_key[] = {"kind", NULL};
            litryn_authored_handle kind[1];
            shape selector = {.info = of,
                              .body_entry = LITRYN_TYPOGRAPHY_NONE,
                              .label_value = litryn_authored_handle_null()};
            TRY(native_options(b, values[0], &selector, kind_key, kind, false));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            if (litryn_authored_handle_is_valid(kind[0]))
            {
                TRY(value_symbol(b, kind[0], &out->contents_kind));
                if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
                {
                    return LITRYN_OK;
                }
                if (!strcmp(out->contents_kind, "figure"))
                {
                    out->contents_kind = "";
                }
            }
        }
    }
    if (!out->contents_of)
    {
        out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
    }
    out->contents_depth = 6;
    if (litryn_authored_handle_is_valid(values[1]) &&
        out->contents_of != LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS)
    {
        /* Tables and figures have no levels. */
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[1],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (litryn_authored_handle_is_valid(values[1]))
    {
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, values[1], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
            q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->contents_depth = (unsigned)q.value.as.scalar.numerator;
    }
    if (litryn_authored_handle_is_valid(values[3]))
    {
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, values[3], &v));
        if (v.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL || own_issue(v))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[3],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_u32 truth = 0;
        TRY(litryn_authored_result_scalar(b->request->authored, values[3], &truth));
        out->contents_page_numbers = truth != 0;
    }
    return contents_paragraph(b, node, NULL, out);
}

/* A \contents' paragraph (LANGUAGE §8): its `for: \contents` styles and own style, an authored
 * `style:` (shape.own_style) or a generated one's (own_id), and a tab stop at the line's end for
 * page numbers unless a style places them. */
static litryn_result contents_paragraph(builder *b, litryn_authored_handle node, const char *own_id,
                                        shape *out)
{
    out->leaf = out->paragraph = true;
    TRY(collect_for_id(b, "contents", 0, "", node, out->own_style, own_id, &out->paragraph_defaults,
                       &out->paragraph_style, NULL));
    TRY(indent_after_of(b, node, "contents", 0, "", out->own_style, own_id, out));
    const unsigned stops = 1u << LITRYN_PUBLISHING_TAB_STOPS;
    if (out->contents_page_numbers && !(out->paragraph_defaults.specified & stops))
    {
        /* Each entry's page number ends at the line's end, unless a style places it. */
        out->paragraph_defaults.tab_stops = LITRYN_TAB_LIST_LINE_END;
        out->paragraph_defaults.specified |= stops;
    }
    return LITRYN_OK;
}

/* A numbered element's `mark-style:` (a note's mark in the text) or `label-style:` (its label,
 * `label`; LANGUAGE §8): written on it, else the nearest in its `style:` chain, else the most
 * specific `for:` style of its kind setting one; "" when none does. */
/* Which counter property counter_style_of reads (LANGUAGE §8): a note's `mark-style:`, a
 * label's `label-style:`, or a caption's `label-separator:`. */
enum
{
    COUNTER_MARK_STYLE,
    COUNTER_LABEL_STYLE,
    COUNTER_SEPARATOR
};

static litryn_result counter_style_of(builder *b, litryn_authored_handle node,
                                      litryn_authored_handle own, const char *named,
                                      counted_kind kind, unsigned which, const char **id);

static litryn_result counter_style(builder *b, litryn_authored_handle node,
                                   litryn_authored_handle own, litryn_authored_handle written,
                                   counted_kind kind, bool label, const char **id)
{
    *id = "";
    if (litryn_authored_handle_is_valid(written))
    {
        return style_reference(b, written, id);
    }
    const char *named = "";
    if (litryn_authored_handle_is_valid(own))
    {
        TRY(style_reference(b, own, &named));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    return counter_style_of(b, node, own, named, kind, label, id);
}

/* The counter property `which` a style sets, NULL when it sets none. */
static const char *counter_style_set(const litryn_publishing_style *style, unsigned which)
{
    const char *set = which == COUNTER_SEPARATOR     ? style->label_separator
                      : which == COUNTER_LABEL_STYLE ? style->label_style
                                                     : style->mark_style;
    return set && (which == COUNTER_SEPARATOR || set[0]) ? set : NULL;
}

/* The style (or for COUNTER_SEPARATOR the separator) an element's `style:` chain (`named`, ""
 * for none) or its kind's `for:` styles set, "" (a separator NULL) when none does; `own`
 * locates an unknown style, null for a generated element's. */
static litryn_result counter_style_of(builder *b, litryn_authored_handle node,
                                      litryn_authored_handle own, const char *named,
                                      counted_kind kind, unsigned which, const char **id)
{
    *id = which == COUNTER_SEPARATOR ? NULL : "";
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, node);
    }
    if (named[0])
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 2 * view.style_count));
        size_t at = 0;
        while (at < view.style_count && strcmp(view.styles[at].id, named))
        {
            ++at;
        }
        if (at == view.style_count)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, own,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        while (at != SIZE_MAX) /* An acyclic chain of any length. */
        {
            if (counter_style_set(&view.styles[at], which))
            {
                *id = counter_style_set(&view.styles[at], which);
                return LITRYN_OK;
            }
            at = view.styles[at].base;
        }
    }
    /* Every style matching it, most specific first (matching_styles). */
    size_t small[16], *matched = small, count = 0;
    bool read = false;
    TRY(matching_styles(b, kind.command, kind.level, kind.variant, 0, small,
                        sizeof(small) / sizeof(*small), &matched, &count, &read));
    if (!read)
    {
        return structure_error(b, node);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, count));
    for (size_t m = 0; m < count; ++m)
    {
        if (counter_style_set(&view.styles[matched[m]], which))
        {
            *id = counter_style_set(&view.styles[matched[m]], which);
            break;
        }
    }
    return LITRYN_OK;
}

/* A numbered element's label style (counter_style), held for the context its label is set in
 * (shape.label_style). */
static litryn_result label_style(builder *b, litryn_authored_handle node,
                                 litryn_authored_handle own, litryn_authored_handle written,
                                 counted_kind kind, shape *out)
{
    const char *id = "";
    TRY(counter_style(b, node, own, written, kind, true, &id));
    out->label_style = id;
    out->label_value = written;
    return LITRYN_OK;
}

static counted_kind note_kind(bool footnote)
{
    return (counted_kind){footnote ? "footnote" : "endnote", 0, ""};
}

/* \\footnote{…} and \\endnote{…} (LANGUAGE §8). Where written: its mark, the note's label as
 * generated read-only text in the surrounding text's style with `mark-style:` over it, raised as a
 * superscript is; its body is set elsewhere. Where \\endnotes collects an endnote (note_collected):
 * an item, a paragraph scope of `for: \\endnote` styles and its own `style:`, its label the hanging
 * marker. */
static litryn_result collect_note(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", "numbering",   "start", "mark-style",
                                       "id",    "label-style", NULL};
    litryn_authored_handle values[6];
    TRY(native_options(b, node, out, keys, values, true));
    for (size_t i = 1; i < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            TRY(counter_value(b, values[i], i == 2));
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    const litryn_semantic_index *index = b->request->publishing ? index_of(b) : NULL;
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    if (!entry || entry->kind != LITRYN_SEMANTIC_NOTE)
    {
        return structure_error(b, node);
    }
    const bool footnote = entry->level == 1;
    if (b->note_collected)
    {
        /* An endnote's body where \\endnotes stands, an item of its list; a footnote's at the
         * end of its text, which layout sets at the foot of its reference's column. */
        TRY(marker_hold(b, out, entry->number, strlen(entry->number), false));
        out->style = out->paragraph = out->list_item = true;
        out->semantic =
            footnote ? LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE : LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
        TRY(label_style(b, node, out->own_style, values[5], note_kind(footnote), out));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        return collect_for(b, footnote ? "footnote" : "endnote", 0, "", node, out->own_style,
                           &out->paragraph_defaults, &out->paragraph_style, NULL);
    }
    if (litryn_authored_handle_is_valid(values[5]))
    {
        const char *unused;
        TRY(style_reference(b, values[5], &unused)); /* Its label's, where it is collected. */
    }
    const char *mark = "";
    TRY(counter_style(b, node, values[0], values[3], note_kind(footnote), false, &mark));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (mark[0])
    {
        TRY(collect_named_id(b, mark, litryn_authored_handle_is_valid(values[3]) ? values[3] : node,
                             NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    out->leaf = true;
    out->position = LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT;
    if (!footnote)
    {
        return entry->number[0] ? generated_text(b, out, entry->number, "") : LITRYN_OK;
    }
    /* A footnote's reference has a place even with no label (one its numbering cannot write): a
     * word joiner, which shows nothing, stands there for layout to find. */
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    return generated_text(b, out, entry->number[0] ? entry->number : "\xe2\x81\xa0", "");
}

/* \\endnotes (LANGUAGE §8): where the endnotes of its text written since the last one are set,
 * in order, each an item whose label hangs before its body; the assembly enters them under it. */
static litryn_result collect_endnotes(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return structure_error(b, node);
    }
    out->list = true;
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LIST;
    return LITRYN_OK;
}

/* \\page-number and \\page-count: the label of the field's page, or of the last page. In repeated
 * text, the page it is painted on; in a text owner's own text, settled (page_read). */
/* A \\let string or number written as a command is shown as text (LANGUAGE §12, "Names in
 * use"): `\\edition`, a generated read-only leaf with no options and no body but an empty {}. A
 * value of any other kind written so is refused where it stands. */
static litryn_result collect_shared_text(builder *b, litryn_authored_handle node,
                                         const litryn_authored_construct_info *construct,
                                         shape *out, bool *shown)
{
    *shown = false;
    size_t segments = 0;
    litryn_authored_origin spelled;
    const char *name = "";
    litryn_publishing_view view;
    if (!construct->has_name)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment_count(b->request->authored, construct->name,
                                                  &segments));
    /* `\\edition`, a library's `\\house.edition` and a record's field `\\card.title`, whole. */
    size_t length = 0;
    for (size_t k = 0; k < segments; ++k)
    {
        TRY(litryn_authored_result_name_segment(b->request->authored, construct->name, k,
                                                &spelled));
        if (spelled.length > SIZE_MAX - 1 - length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        length += (k != 0) + spelled.length;
    }
    if (!segments || !length)
    {
        return LITRYN_OK;
    }
    char *held = NULL;
    TRY(litryn_held_text_make(&b->names, length, &held));
    size_t used = 0;
    for (size_t k = 0; k < segments; ++k)
    {
        TRY(litryn_authored_result_name_segment(b->request->authored, construct->name, k,
                                                &spelled));
        if (k)
        {
            held[used++] = '.';
        }
        TRY(copy_origin(b, spelled, (unsigned char *)held + used));
        used += spelled.length;
    }
    name = held;
    /* In a library's artwork, `\\edition` is the library's (LANGUAGE §7). */
    if (segments == 1)
    {
        TRY(library_qualified(b, spelled, &name));
    }
    TRY(litryn_publishing_get(b->request->publishing, &view));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    const litryn_publishing_value *v = NULL;
    for (size_t i = 0; !v && i < view.value_count + view.field_count; ++i)
    {
        const litryn_publishing_value *at =
            i < view.value_count ? &view.values[i] : &view.fields[i - view.value_count];
        v = strcmp(at->id, name) ? NULL : at;
    }
    if (!v)
    {
        return LITRYN_OK;
    }
    *shown = true;
    for (size_t i = 0; i < out->info.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info body = {0};
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &e));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            TRY(litryn_authored_result_node(b->request->authored, e.target, &body));
        }
        if (e.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT || body.child_count != 0)
        {
            return structure_error(b, node);
        }
    }
    if (v->kind == LITRYN_PUBLISHING_VALUE_STRING)
    {
        out->leaf = true;
        return generated_text(b, out, view.strings + v->string, "");
    }
    char text[256]; /* A number's exact spelling. */
    const int n =
        v->kind == LITRYN_PUBLISHING_VALUE_QUANTITY && v->value.kind == LITRYN_QUANTITY_SCALAR
            ? litryn_publishing_value_spell(&v->value, text, sizeof(text))
            : -1;
    if (n < 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if ((size_t)n >= sizeof(text))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->leaf = true;
    return generated_bytes(b, out, text, (size_t)n, "");
}

/* A page's label as generated text: its number in its numbering, prefix included. */
static litryn_result page_label_text(builder *b, const litryn_publishing_view *view, size_t page,
                                     shape *out)
{
    return generated_text(b, out, page < view->page_count ? view->pages[page].label : "", "");
}

static litryn_result collect_page_number(builder *b, litryn_authored_handle node, bool count,
                                         shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
        b->request->story >= view.story_count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_publishing_story *story = &view.stories[b->request->story];
    if (!story->instance)
    {
        /* In a text owner's own text the value can move the text it stands in, so it settles
         * like a page reference (LANGUAGE §12): the last page's label, or the page of this
         * field's line, named by its place in its owner's declaration. Without a page table
         * (no publication composes it) there is nothing to settle against. */
        if (!b->request->pages)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, node,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->leaf = true;
        if (count)
        {
            return page_read(b, node, LITRYN_SEMANTIC_PAGE_COUNT, out);
        }
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(b->request->authored, node, 0, &at));
        if (at.start < story->declaration.start)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        char place[sizeof("@:") + 20];
        const int n = snprintf(place, sizeof(place), "@%zu:", at.start - story->declaration.start);
        const char *key = "";
        TRY(page_key(b, place, n, story->id, &key));
        return page_read(b, node, key, out);
    }
    out->leaf = true;
    /* The page's label (LANGUAGE §7): its number in its numbering, prefix included; with
     * \\page-count, the last page's. */
    const size_t page = count ? view.page_count - 1
                              : view.instances[view.stories[b->request->story].instance - 1].page;
    return page_label_text(b, &view, page, out);
}

/* doc.page_count() (LANGUAGE §9), as \\page-count is set (collect_page_number), its reading
 * origin the call's. */
static litryn_result generated_page_count(builder *b, shape *out)
{
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
        b->request->story >= view.story_count ||
        (!view.stories[b->request->story].instance && !b->request->pages))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE,
                      litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->leaf = true;
    if (!view.stories[b->request->story].instance)
    {
        return page_read_at(b, b->generated_origin, LITRYN_SEMANTIC_PAGE_COUNT, out);
    }
    return page_label_text(b, &view, view.page_count - 1, out);
}

/* doc.page_number() in a text owner's own text (LANGUAGE §9), as \\page-number is set
 * there (collect_page_number): the page of its line, read under a key named by its call's place
 * in its owner's declaration, and its call recorded, by which that line is found. */
static litryn_result generated_page_number(builder *b, shape *out)
{
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
        b->request->story >= view.story_count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE,
                      litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_publishing_story *story = &view.stories[b->request->story];
    out->leaf = true;
    if (story->instance)
    {
        return page_label_text(b, &view, view.instances[story->instance - 1].page, out);
    }
    if (!b->request->pages)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE,
                      litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* One call may return several fields, each its own page: the key names the call's place and
     * the field's ordinal among its call's, `@offset+ordinal:story`. */
    const litryn_authored_origin at = b->generated_origin;
    field_call *calls = b->field_calls.data;
    size_t ordinal = 0, k = 0;
    while (k < b->field_calls.length &&
           (calls[k].start != at.start || calls[k].length != at.length ||
            calls[k].entry != at.source_entry))
    {
        ++k;
    }
    if (k == b->field_calls.length)
    {
        const field_call first = {at.source_entry, at.start, at.length, 1};
        TRY(litryn_vector_append(&b->field_calls, &first, 1));
    }
    else
    {
        ordinal = calls[k].count++;
    }
    if (at.start < story->declaration.start)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char place[sizeof("@+:") + 40];
    const int n =
        snprintf(place, sizeof(place), "@%zu+%zu:", at.start - story->declaration.start, ordinal);
    const char *key = "";
    TRY(page_key(b, place, n, story->id, &key));
    out->field_call_set = true;
    out->field_call = at;
    out->field_ordinal = ordinal;
    return page_read_at(b, at, key, out);
}

/* \\link("scheme:...") or \\link(id), the target its subject, around inline prose; appearance is
 * the declared `link` text style. Targets stay semantic data, not presentation. */
static litryn_result collect_link(builder *b, litryn_authored_handle node, shape *out)
{
    /* The target is the subject: an id, \\link(intro), or an address, \\link("https://…"). */
    static const char *const keys[] = {"to", "style", NULL};
    litryn_authored_handle values[2];
    out->own_classes = OWN_TEXT;
    TRY(native_options(b, node, out, keys, values, true));
    out->own_style = values[1];
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_authored_node_info target;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &target));
    if (target.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        /* An address names its scheme (`https:`, `mailto:`), so a string never reads as an id
         * and Lua's rule, a colon means an address, holds in source too. */
        bool valid = false;
        size_t read = 0;
        litryn_vector address = {0};
        TRY(litryn_vector_init(&address, b->result->allocator, 1, 1));
        litryn_result decoded = litryn_authored_decode_string(
            b->request->source, b->request->source_id, b->request->authored, values[0], b->budget,
            &address, &read, &valid);
        const char *bytes = address.data;
        size_t colon = 0;
        while (decoded == LITRYN_OK && valid && colon < address.length && bytes[colon] != ':')
        {
            ++colon;
        }
        const bool scheme = valid && colon != 0 && colon < address.length;
        litryn_vector_destroy(&address);
        TRY(decoded);
        if (!scheme)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    else
    {
        const char *label;
        TRY(value_symbol(b, values[0], &label));
    }
    out->style = true;
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        TRY(collect_for(b, "link", 0, "", node, out->own_style, NULL, NULL, NULL));
    }
    return LITRYN_OK;
}

/* Whether a Text node holds only layout whitespace. */
/* Whether a Text node is layout whitespace only (below). Between a list's items and a figure's
 * parts, as between a table's rows, a space and a line break are alike (LANGUAGE §12,
 * "Paragraphs": where a source line breaks never matters). */
static litryn_result table_blank(builder *b, litryn_authored_handle node, bool *blank);

/* A list body holds only \\item children and layout whitespace. */
static litryn_result only_children(builder *b, litryn_authored_handle body,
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
            TRY(only_children(b, child, core));
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_TEXT)
        {
            /* Only layout whitespace may separate the children. */
            bool blank;
            TRY(table_blank(b, child, &blank));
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
static litryn_result written_binding(builder *b, litryn_authored_handle node, const char *key,
                                     litryn_authored_handle *out)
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
        TRY(name(b, entry.target, spelled, sizeof(spelled), &fits));
        *out = fits && !strcmp(spelled, key) ? entry.target : *out;
    }
    return LITRYN_OK;
}

/* The value of the option `key` written on `node`, or null. */
static litryn_result written_value(builder *b, litryn_authored_handle node, const char *key,
                                   litryn_authored_handle *out)
{
    TRY(written_binding(b, node, key, out));
    if (!litryn_authored_handle_is_valid(*out))
    {
        return LITRYN_OK;
    }
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(b->request->authored, *out, 0, &value));
    *out = value.kind == LITRYN_AUTHORED_ENTRY_VALUE ? value.target : *out;
    return LITRYN_OK;
}

/* \\list(kind:, start:, numbering:, style:){\\item{...} ...}. Numbering lives in the index; its
 * style and its own property options are its items' (collect_item). */
static litryn_result collect_list(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"kind", "start", "numbering", "style", "label-style", NULL};
    litryn_authored_handle values[5];
    out->own_classes = OWN_ALL;
    out->takes_indent_after = true;
    TRY(native_options(b, node, out, keys, values, true));
    out->own_count = 0; /* Read by each item. */
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[2]))
    {
        TRY(counter_value(b, values[2], false)); /* Its items' labels (LANGUAGE §8). */
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool numbered = false;
    if (litryn_authored_handle_is_valid(values[0]))
    {
        /* `kind:` is `bulleted` (the default) or `numbered`. */
        char kind[WORD_BYTES];
        TRY(value_word(b, values[0], kind));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && strcmp(kind, "bulleted") != 0 &&
            strcmp(kind, "numbered") != 0)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        numbered = b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && !strcmp(kind, "numbered");
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    /* A list's kind says whether it is numbered; `numbering:` says how its numbers look
     * (LANGUAGE "Lists"). A bulleted list has no counter, so its own `numbering:` and `start:`
     * are problems, as `marker:` on a numbered one is; a style setting what its kind does not use
     * is ignored, as styles are. */
    for (size_t k = 1; !numbered && k < 5; ++k)
    {
        if (k != 3 && litryn_authored_handle_is_valid(values[k]))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_LIST_COUNTER, values[k],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_authored_handle marker = litryn_authored_handle_null();
    TRY(written_binding(b, node, "marker", &marker));
    if (numbered && litryn_authored_handle_is_valid(marker))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_LIST_MARKER, marker, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[1]))
    {
        TRY(counter_value(b, values[1], true)); /* Every counter's start (LANGUAGE §8). */
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    /* Its level as `for: \\list(level: n)` selects it: one deeper than the list it stands in. */
    const litryn_typography_context *up =
        &((const litryn_typography_context *)b->result->store->contexts.data)[b->parent];
    TRY(indent_after_of(b, node, "list", up->list_depth + 1, numbered ? "numbered" : "bulleted",
                        values[3], NULL, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->style = out->list = true;
    return only_children(b, out->body, LITRYN_AUTHORED_CORE_ITEM);
}

/* The list an item stands in: the nearest enclosing context owned by a \\list, else null. */
static litryn_result enclosing_list(builder *b, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    const litryn_typography_context *contexts = b->result->store->contexts.data;
    size_t at = b->parent;
    for (unsigned steps = 0; steps < 8 && at < b->result->store->contexts.length; ++steps)
    {
        const litryn_authored_handle owner = contexts[at].owner;
        litryn_authored_node_info info;
        if (contexts[at].identity.domain == LITRYN_FLOW_AUTHORED &&
            litryn_authored_handle_is_valid(owner) &&
            litryn_authored_result_node(b->request->authored, owner, &info) == LITRYN_OK &&
            info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            TRY(litryn_authored_result_construct(b->request->authored, owner, &construct));
            if (construct.core_form == LITRYN_AUTHORED_CORE_LIST)
            {
                *out = owner;
                return LITRYN_OK;
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_ITEM)
            {
                return LITRYN_OK;
            }
        }
        if (contexts[at].parent == at)
        {
            break;
        }
        at = contexts[at].parent;
    }
    return LITRYN_OK;
}

/* An item's list's `style:` and own property options, after the item's own (LANGUAGE §6). */
static litryn_result list_options(builder *b, litryn_authored_handle list, shape *out)
{
    litryn_authored_node_info call;
    TRY(litryn_authored_result_node(b->request->authored, list, &call));
    bool properties = false;
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, list, i, &entry));
        if (litryn_publishing_omits(b->request->publishing, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        char key[32] = {0};
        bool fits = false;
        TRY(name(b, entry.target, key, sizeof(key), &fits));
        if (fits && !strcmp(key, "style") && binding.entry_count == 1)
        {
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
            out->list_style = value.target;
            out->list_style_set = true;
        }
        properties = properties ||
                     (fits && litryn_property_class_of((const unsigned char *)key, strlen(key)) !=
                                  LITRYN_PROPERTY_UNKNOWN);
    }
    if (properties)
    {
        out->own_nodes[out->own_count] = list;
        out->own_count += 1;
    }
    return LITRYN_OK;
}

/* \\item(id, style:){blocks}: one paragraph scope whose generated marker hangs in its indent;
 * its id makes it a reference's target (the semantic index's). */
static litryn_result collect_item(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", "id", NULL};
    litryn_authored_handle values[2];
    out->own_classes = OWN_ALL;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    litryn_authored_handle list;
    TRY(enclosing_list(b, &list));
    if (litryn_authored_handle_is_valid(list))
    {
        TRY(list_options(b, list, out));
    }
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    const litryn_typography_context *up =
        b->parent < b->result->store->contexts.length
            ? (const litryn_typography_context *)b->result->store->contexts.data + b->parent
            : NULL;
    if (!entry && up && up->list_depth > LITRYN_SEMANTIC_MAX_LIST_DEPTH)
    {
        /* Its list nests too deep to be numbered (2002): the list stands as its bytes. */
        return refuse(b, LITRYN_TYPOGRAPHY_LIST_DEPTH,
                      litryn_authored_handle_is_valid(list) ? list : node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (!entry)
    {
        return structure_error(b, node);
    }
    TRY(marker_hold(b, out, entry->number, strlen(entry->number), true));
    if (entry->numbered && litryn_authored_handle_is_valid(list))
    {
        /* Its label's style is its list's (LANGUAGE §8). */
        litryn_authored_handle written = litryn_authored_handle_null(),
                               own = litryn_authored_handle_null();
        TRY(written_value(b, list, "label-style", &written));
        TRY(written_value(b, list, "style", &own));
        TRY(label_style(b, list, own, written, (counted_kind){"list", entry->level, "numbered"},
                        out));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    out->style = out->paragraph = out->list_item = true;
    /* An item takes its list's styles: `for: \\list(kind:, level:)`, level its nesting depth. */
    TRY(collect_for(b, "list", entry->level, entry->numbered ? "numbered" : "bulleted", node,
                    out->own_style, &out->paragraph_defaults, &out->paragraph_style, NULL));
    if (!entry->numbered && (out->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_MARKER)))
    {
        /* Its `marker:` (LANGUAGE §6) replaces the bullet; a numbered item keeps its label. */
        const char *marker = out->paragraph_defaults.marker;
        TRY(marker_hold(b, out, marker, strlen(marker), false)); /* NUL-terminated. */
    }
    return LITRYN_OK;
}

static litryn_result positive_length(builder *b, litryn_authored_handle value,
                                     litryn_quantity_length *out)
{
    litryn_quantity_evaluation q;
    TRY(evaluate_named(b, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH ||
        q.value.as.length.absolute.negative || !q.value.as.length.absolute.numerator ||
        q.value.as.length.em.numerator)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = q.value.as.length;
    return LITRYN_OK;
}

/* An anchored object's `x` or `y` nudge: an absolute length of either sign. */
static litryn_result nudge_length(builder *b, litryn_authored_handle value,
                                  litryn_quantity_length *out)
{
    litryn_quantity_evaluation q;
    TRY(evaluate_named(b, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH ||
        q.value.as.length.em.numerator)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = q.value.as.length;
    return LITRYN_OK;
}

/* A figure's picture names a declared artwork, or a file one of the document's \\image
 * pictures names, which the graph has located. */
/* Whether `id` names a declared artwork. */
static litryn_result artwork_known(builder *b, const char *id, bool *known)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    *known = false;
    for (size_t i = 0; i < view.owner_count && !*known; ++i)
    {
        *known = litryn_publishing_artwork_is(&view.owners[i], id);
    }
    return LITRYN_OK;
}

/* Whether a figure's picture names a known artwork or a located file: the shape keeps an
 * artwork's name, held in the builder's names, or a file's SHA-256 of its path. */
static litryn_result figure_target_known(builder *b, const char *id, bool artwork, bool *known,
                                         shape *out)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    *known = false;
    for (size_t i = 0; i < view.resource_count && !*known && !artwork; ++i)
    {
        *known = !strcmp(view.resources[i].path, id);
    }
    for (size_t i = 0; i < view.owner_count && !*known && artwork; ++i)
    {
        *known = litryn_publishing_artwork_is(&view.owners[i], id);
    }
    out->object_resource = "";
    memset(out->object_digest, 0, sizeof(out->object_digest));
    if (!*known)
    {
        return LITRYN_OK;
    }
    if (artwork)
    {
        return litryn_held_text_copy(&b->names, id, &out->object_resource);
    }
    return litryn_resource_digest((const unsigned char *)id, strlen(id), out->object_digest);
}

static litryn_result drawn_key(builder *b, litryn_authored_handle node, const char **out);

/* Whether a construct with no core form is a visual command's call the graph draws as an unnamed
 * artwork holding its visual (LANGUAGE §9), found by its spelling's key; placed as a use. */
static litryn_result called_visual(builder *b, litryn_authored_handle node, bool *out)
{
    *out = false;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    bool any = false;
    for (size_t i = 0; i < view.owner_count && !any; ++i)
    {
        any = view.owners[i].called;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    const char *key = "";
    TRY(drawn_key(b, node, &key));
    for (size_t i = 0; key[0] && i < view.owner_count && !*out; ++i)
    {
        *out = view.owners[i].called && litryn_publishing_artwork_is(&view.owners[i], key);
    }
    return LITRYN_OK;
}

/* Whether a construct with no core form is a use of a declared artwork written in text giving it
 * inputs, which the graph draws as an unnamed artwork holding it (LANGUAGE §3, §5), found by
 * its spelling's key: *out is that artwork's owner row + 1, else zero. */
static litryn_result used_artwork(builder *b, litryn_authored_handle node, size_t *out)
{
    *out = 0;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    bool any = false;
    for (size_t i = 0; i < view.owner_count && !any; ++i)
    {
        any = view.owners[i].used;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    const char *key = "";
    TRY(drawn_key(b, node, &key));
    bool found = false;
    for (size_t i = 0; key[0] && i < view.owner_count && !found; ++i)
    {
        found = view.owners[i].used && litryn_publishing_artwork_is(&view.owners[i], key);
    }
    const char *named = "";
    bool fits = false;
    if (found)
    {
        TRY(declared_name(b, node, &named, &fits));
    }
    for (size_t i = 0; fits && i < view.owner_count && !*out; ++i)
    {
        *out = view.owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                       !strcmp(view.owners[i].id, named)
                   ? i + 1
                   : 0;
    }
    return LITRYN_OK;
}

/* Whether a construct with no core form is a use of an \\artwork the graph declares,
 * `\\name` or a library's `\\house.name`, or a visual command's call drawn as one. */
static litryn_result artwork_use(builder *b, litryn_authored_handle node, bool *out)
{
    *out = false;
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(b->request->authored, node, &construct));
    if (construct.core_form != LITRYN_AUTHORED_CORE_NONE || !construct.has_name ||
        !b->request->publishing)
    {
        return LITRYN_OK;
    }
    const char *named = "";
    bool fits = false;
    TRY(declared_name(b, node, &named, &fits));
    if (fits)
    {
        TRY(artwork_known(b, named, out));
    }
    if (!*out)
    {
        TRY(called_visual(b, node, out));
    }
    return LITRYN_OK;
}

/* Whether `node` is a drawn shape (LANGUAGE §3): `\\rectangle`, `\\ellipse`, `\\line`, `\\path`,
 * `\\union`, `\\intersect` or `\\subtract`. Written in text or as a figure's picture, the graph
 * draws it as an unnamed artwork keyed by its spelling (litryn_publishing_drawn_key). */
static litryn_result drawn_shape(builder *b, litryn_authored_handle node, bool *out)
{
    static const char *const shapes[] = {"rectangle", "ellipse",   "line",    "path",
                                         "union",     "intersect", "subtract"};
    *out = false;
    char spelling[16] = {0};
    bool fits = false;
    TRY(name(b, node, spelling, sizeof(spelling), &fits));
    for (size_t k = 0; fits && k < sizeof(shapes) / sizeof(shapes[0]); ++k)
    {
        *out = *out || !strcmp(spelling, shapes[k]);
    }
    return LITRYN_OK;
}

/* A drawn shape's `area` and `layer`, and with `xy` (a figure's picture) its `x` and `y`, refused
 * at the first written (ANCHOR_SIZE): a page's box and layer are a page object's, and a figure
 * places its picture; in text `x` and `y` nudge it. Its other
 * options are the graph's, which read it as the same shape in an artwork. */
static litryn_result drawn_positions(builder *b, litryn_authored_handle node, bool xy)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, node, &info));
    for (size_t i = 0; i < info.entry_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (litryn_publishing_omits(b->request->publishing, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            argument.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        char key[8] = {0};
        bool fits = false;
        TRY(name(b, entry.target, key, sizeof(key), &fits));
        if (fits && (!strcmp(key, "area") || !strcmp(key, "layer") ||
                     (xy && (!strcmp(key, "x") || !strcmp(key, "y")))))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_SIZE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
}

/* An object written in text or as a figure's picture takes the options it takes on a page, with
 * its anchor (LANGUAGE §5 "Anchored objects"). Refused at the first written: a group's or an
 * image's `area` and `layer`, and an artwork use's `layer`, which place a page's objects
 * (ANCHOR_SIZE, as a drawn shape's). `*composed` when a group or an image writes an option that
 * composes it (litryn_publishing_composing_option): the graph draws it whole, as a shape. */
static litryn_result page_object_options(builder *b, litryn_authored_handle node, bool group,
                                         bool image, bool *composed)
{
    *composed = false;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, node, &info));
    for (size_t i = 0; i < info.entry_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (litryn_publishing_omits(b->request->publishing, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            argument.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        char key[16] = {0};
        bool fits = false;
        TRY(name(b, entry.target, key, sizeof(key), &fits));
        if (!fits)
        {
            continue;
        }
        if (!strcmp(key, "layer") || ((group || image) && !strcmp(key, "area")))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_SIZE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        *composed =
            *composed || ((group || image) && litryn_publishing_composing_option(key, group));
    }
    return LITRYN_OK;
}

/* A drawn picture's key, its spelling's (litryn_publishing_drawn_key), held in the builder's
 * names; "" when it is refused. */
static litryn_result drawn_key(builder *b, litryn_authored_handle node, const char **out)
{
    litryn_authored_origin origin;
    *out = "";
    TRY(whole(b, node, &origin));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, origin.length));
    litryn_spelling key;
    litryn_spelling_init(&key, b->result->allocator);
    litryn_result status =
        litryn_publishing_drawn_key(b->result->allocator, b->request->authored, &origin,
                                    b->request->source_id, b->request->source, &key);
    if (status == LITRYN_OK)
    {
        status = litryn_held_text_hold(&b->names, key.bytes, key.length, out);
    }
    litryn_spelling_destroy(&key);
    return status;
}

typedef struct figure_parts
{
    litryn_authored_handle visual, caption;
    bool caption_first;
} figure_parts;

/* A figure's body: one picture and at most one \\caption, in either order, between layout
 * whitespace. Anything else is refused where it stands. */
static litryn_result figure_body(builder *b, litryn_authored_handle body, figure_parts *parts)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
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
            TRY(figure_body(b, child, parts));
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_TEXT)
        {
            bool blank;
            TRY(table_blank(b, child, &blank));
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
        /* The picture: a \\group or an \\image, or a use of an artwork written directly. */
        bool use = false;
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(artwork_use(b, child, &use));
        }
        litryn_authored_handle *slot =
            child_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION            ? NULL
            : construct.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL || use ? &parts->visual
            : construct.core_form == LITRYN_AUTHORED_CORE_CAPTION              ? &parts->caption
                                                                               : NULL;
        if (!slot || litryn_authored_handle_is_valid(*slot))
        {
            return structure_error(b, child);
        }
        *slot = child;
        parts->caption_first =
            parts->caption_first || !litryn_authored_handle_is_valid(parts->visual);
    }
    return LITRYN_OK;
}

/* An image's file, its subject String, decoded into `out`; false when it cannot be a path. */
static litryn_result figure_file(builder *b, litryn_authored_handle file, const char **out,
                                 bool *fits)
{
    litryn_vector decoded;
    TRY(litryn_vector_init(&decoded, b->result->allocator, 1, 1));
    bool valid = false;
    size_t read = 0;
    const litryn_result r = litryn_authored_decode_string(b->request->source, b->request->source_id,
                                                          b->request->authored, file, b->budget,
                                                          &decoded, &read, &valid);
    *fits =
        r == LITRYN_OK && valid && (!decoded.length || !memchr(decoded.data, 0, decoded.length));
    /* Held in the builder's names, whole however long; "" decodes to no storage. */
    const litryn_result held =
        *fits ? litryn_held_text_hold(&b->names, decoded.data, decoded.length, out) : r;
    litryn_vector_destroy(&decoded);
    return held;
}

/* The one picture a figure's \\group holds: a declared artwork's name, `\\name`, with no options
 * and no body, or `\\image("file", sha256: "...")`, an image at its natural size that the group
 * fits. */
static litryn_result figure_group_picture(builder *b, litryn_authored_handle body,
                                          litryn_authored_handle *use,
                                          litryn_authored_handle *image)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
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
            TRY(figure_group_picture(b, child, use, image));
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_TEXT)
        {
            bool blank;
            TRY(table_blank(b, child, &blank));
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
        char spelling[8] = {0};
        bool fits = false;
        bool drawn = false;
        bool called = false; /* A visual command's call: its arguments are its Lua's. */
        size_t used = 0;     /* A use giving inputs, and those only (text_uses). */
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(name(b, child, spelling, sizeof(spelling), &fits));
            TRY(drawn_shape(b, child, &drawn));
            if (!drawn && construct.core_form == LITRYN_AUTHORED_CORE_NONE)
            {
                TRY(called_visual(b, child, &called));
            }
            if (!drawn && !called && construct.core_form == LITRYN_AUTHORED_CORE_NONE &&
                child_info.entry_count)
            {
                TRY(used_artwork(b, child, &used));
                for (size_t k = 0; used && k < child_info.entry_count; ++k)
                {
                    litryn_authored_entry entry;
                    TRY(litryn_authored_result_entry(b->request->authored, child, k, &entry));
                    char key[32] = {0};
                    bool named = false;
                    bool input = false;
                    if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT)
                    {
                        TRY(name(b, entry.target, key, sizeof(key), &named));
                    }
                    if (named)
                    {
                        TRY(artwork_input(b, used - 1, key, &input));
                    }
                    used = input ? used : 0;
                }
            }
        }
        const bool picture = fits && !strcmp(spelling, "image");
        if (child_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
            construct.core_form != LITRYN_AUTHORED_CORE_NONE || !construct.complete ||
            (!picture && !drawn && !called && !used && child_info.entry_count) ||
            (!called && (child_info.child_count || child_info.reference_count)) ||
            own_issue(child_info) || litryn_authored_handle_is_valid(*use) ||
            litryn_authored_handle_is_valid(*image))
        {
            return structure_error(b, child);
        }
        if (drawn)
        {
            /* A shape drawn from the group's box's top left, as an artwork's use is; its own x and
             * y place it there. */
            TRY(drawn_positions(b, child, false));
        }
        *(picture ? image : use) = child;
    }
    return LITRYN_OK;
}

static litryn_result table_word(builder *b, litryn_authored_handle value, const char *const *words,
                                unsigned char *out);

enum
{
    ANCHOR_ABOVE = 0,
    ANCHOR_INLINE,
    ANCHOR_TOP,
    ANCHOR_BOTTOM,
    ANCHOR_OUTSIDE,
    ANCHOR_INSIDE,
    ANCHOR_FREE
};

static litryn_result anchor_word(builder *b, litryn_authored_handle value, unsigned admits,
                                 unsigned char *anchor);
static litryn_result edge_site(builder *b, litryn_authored_handle node, unsigned char anchor,
                               shape *out);
static litryn_result object_span(builder *b, litryn_authored_handle value, shape *out);

/* `wrap-gap:` (LANGUAGE "Text wrap"): one length, every edge, or a record of `top`, `right`,
 * `bottom`, `left`, and with a binding `inside` and `outside`, each absolute and zero or more; an
 * unknown or repeated part, or a side of the spine without a binding, at its binding. */
static litryn_result wrap_gap(builder *b, litryn_authored_handle h, bool sided,
                              litryn_publishing_edges *out)
{
    static const char *const parts[6] = {"top", "right", "bottom", "left", "inside", "outside"};
    TRY(named_box_record(b, h, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD)
    {
        TRY(box_length(b, h, false, &out->v[0]));
        out->v[1] = out->v[2] = out->v[3] = out->v[0];
        out->set = 15u;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, h, i, &e));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &binding));
        char key[16] = {0};
        bool fits = false;
        if (binding.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name(b, e.target, key, sizeof(key), &fits));
        }
        size_t k = 0;
        while (k < 6 && (!fits || strcmp(parts[k], key)))
        {
            ++k;
        }
        if (k == 6 || (out->set & (1u << k)) || binding.entry_count != 1 || (k >= 4 && !sided))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_WRAP_FORM, e.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->set |= 1u << k;
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
        TRY(box_length(b, value.target, false, &out->v[k]));
    }
    return LITRYN_OK;
}

/* A wrap on an object written in text (LANGUAGE "Text wrap"): `values` its `wrap`, `wrap-gap`
 * and `wrap-side`, read into out->object_wrap. One anchored off its line (`above`, `top`,
 * `bottom`, `outside`, `inside`) takes `wrap: none | bounds | jump | jump-column` with its gap
 * and side, as a page object does; one in its line takes none (refused at its first wrap option),
 * nor does a figure's or table's (`figure`), and `outline` is refused at its value. */
static litryn_result anchored_wrap(builder *b, const litryn_authored_handle values[3], bool in_line,
                                   bool figure, shape *out)
{
    out->object_wrap = (litryn_publishing_wrap){0};
    for (size_t k = 0; k < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]) && (in_line || figure))
        {
            return refuse(b, figure ? LITRYN_TYPOGRAPHY_FIGURE_WRAP : LITRYN_TYPOGRAPHY_ANCHOR_WRAP,
                          values[k], LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]))
    {
        /* A gap or a side goes with a wrap. */
        for (size_t k = 1; k < 3; ++k)
        {
            if (litryn_authored_handle_is_valid(values[k]))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_WRAP_FORM, values[k],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
        return LITRYN_OK;
    }
    /* Inside and outside are the spine's: they need pages with sides (a binding). */
    bool sided = false;
    litryn_publishing_view view;
    if (b->request->publishing && litryn_publishing_get(b->request->publishing, &view) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.page_count && !sided; ++i)
        {
            sided = view.pages[i].side != LITRYN_PUBLISHING_SIDE_NONE;
        }
    }
    litryn_publishing_wrap *w = &out->object_wrap;
    TRY(whole(b, values[0], &w->value));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &n));
    char word[WORD_BYTES] = {0};
    bool fits = false;
    if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(b->request->authored, values[0], &sentinel));
        fits = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
        memcpy(word, "none", 5);
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(name(b, values[0], word, sizeof(word), &fits));
    }
    static const char *const kinds[] = {"none", "bounds", "jump", "jump-column", "outline"};
    size_t kind = 0;
    while (fits && kind < 5 && strcmp(word, kinds[kind]))
    {
        ++kind;
    }
    if (!fits || kind == 5)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_WRAP_FORM, values[0], LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (kind == 4)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_WRAP_OUTLINE, values[0],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    w->kind = (unsigned char)kind;
    if (litryn_authored_handle_is_valid(values[1]))
    {
        TRY(whole(b, values[1], &w->gap_value));
        TRY(wrap_gap(b, values[1], sided, &w->gap));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE ||
            b->resolution.outcome == LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR)
        {
            b->resolution.outcome = LITRYN_TYPOGRAPHY_WRAP_FORM;
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[2]))
    {
        TRY(whole(b, values[2], &w->side_value));
        static const char *const sides[] = {"largest", "left",    "right",
                                            "inside",  "outside", "both"};
        litryn_authored_node_info sn;
        TRY(litryn_authored_result_node(b->request->authored, values[2], &sn));
        fits = false;
        if (sn.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(name(b, values[2], word, sizeof(word), &fits));
        }
        size_t side = 0;
        while (fits && side < 6 && strcmp(word, sides[side]))
        {
            ++side;
        }
        if (!fits || side == 6 || ((side == 3 || side == 4) && !sided))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_WRAP_FORM, values[2],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        w->side = (unsigned char)side;
    }
    return LITRYN_OK;
}

/* A picture's natural size (LANGUAGE §5): an image's from its file, the row the graph located
 * for its path (a PDF's first page and crop box, as a figure paints it); an artwork's from its
 * bounds (litryn_publishing_owner.natural). `*sized` is false when it has none. */
static litryn_result picture_natural(builder *b, const char *picture, bool artwork,
                                     litryn_quantity_length out[2], bool *sized)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    *sized = false;
    for (size_t i = 0; i < view.resource_count && !*sized && !artwork; ++i)
    {
        const litryn_publishing_resource *row = &view.resources[i];
        if (row->pdf_page <= 1 && !row->pdf_box && !strcmp(row->path, picture))
        {
            out[0] = row->natural[0];
            out[1] = row->natural[1];
            *sized = true;
        }
    }
    for (size_t i = 0; i < view.owner_count && !*sized && artwork; ++i)
    {
        const litryn_publishing_owner *row = &view.owners[i];
        if (litryn_publishing_artwork_is(row, picture))
        {
            out[0] = row->natural[0];
            out[1] = row->natural[1];
            *sized = row->sized;
            if (!row->sized && row->called && row->first < row->end &&
                !view.nodes[row->first].leaves)
            {
                /* A call with no visual yet (untrusted, or its Lua unanswered): its group draws
                 * nothing, in a box of a length's stand-in, an inch square (SCRIPTING "Lua-valued
                 * options"), with warning 4010 at the call. */
                static const litryn_quantity_length inch = {.absolute = {1, 1, false},
                                                            .em = {0, 1, false}};
                out[0] = out[1] = inch;
                *sized = true;
            }
            if (!*sized)
            {
                break;
            }
        }
    }
    return LITRYN_OK;
}

/* An object's `style:` written in text (an image, an artwork's use, a figure) names its object
 * style, whose one object property there, the wrap, wraps nothing: the name is checked where it is
 * written (UNKNOWN_STYLE at it when no style has it) and the wrap ignored, as a property an element
 * lacks is (LANGUAGE §5, §6). A figure's style also gives its counter options, which the
 * semantic index reads. */
static litryn_result object_style_named(builder *b, litryn_authored_handle value)
{
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED ||
        !litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    const char *id = "";
    TRY(style_reference(b, value, &id));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, value);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.style_count));
    size_t at = 0;
    while (at < view.style_count && strcmp(view.styles[at].id, id))
    {
        ++at;
    }
    return at == view.style_count
               ? refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, value, LITRYN_TYPOGRAPHY_PROPERTY_COUNT)
               : LITRYN_OK;
}

/* Of two values written in one option list, the one written second. */
static litryn_result written_later(builder *b, litryn_authored_handle x, litryn_authored_handle y,
                                   litryn_authored_handle *out)
{
    const litryn_authored_handle h[2] = {x, y};
    size_t start[2] = {0, 0};
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(b->request->authored, h[k], &info));
        for (size_t i = 0; i < info.origin_count; ++i)
        {
            litryn_authored_origin origin;
            TRY(litryn_authored_result_origin(b->request->authored, h[k], i, &origin));
            start[k] = origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE ? origin.start : start[k];
        }
    }
    *out = start[1] > start[0] ? y : x;
    return LITRYN_OK;
}

/* A figure's picture is a group, whose box is the figure's (LANGUAGE §5):
 * `\\group(width: len, height: len, alt: "...", fit:, content-align:, clip:
 * bounds){\\image("file")}` or `\\group(width: len, height: len, alt: "..."){\\artwork-name}`. The
 * image takes its file and `sha256:` only, and the group fits it as a group fits its children; an
 * artwork is drawn from the box's top left. A group written with neither `width` nor `height`
 * takes its picture's natural size: the image's from its file, the artwork's from its bounds
 * (picture_natural), and then neither fits nor clips. A figure's picture or an anchored visual
 * may also be a bare `\\image("file", width: or height:)`, at its natural size or scaled in
 * proportion, and a figure's a use of an artwork written directly, `\\name(alt:)`, at its
 * natural size. */
static litryn_result collect_figure_visual(builder *b, litryn_authored_handle visual, shape *out,
                                           bool anchored)
{
    /* A file's path, or an artwork's name or drawn key, held in the builder's names. */
    const char *picture = "";
    shape own = {.body_entry = LITRYN_TYPOGRAPHY_NONE,
                 .body = litryn_authored_handle_null(),
                 .local_composition = litryn_authored_handle_null(),
                 .own_style = litryn_authored_handle_null(),
                 .label_value = litryn_authored_handle_null()};
    TRY(litryn_authored_result_node(b->request->authored, visual, &own.info));
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(b->request->authored, visual, &construct));
    char spelling[16] = {0};
    bool fits = false;
    /* A figure's picture may be a use of an artwork written directly, `\\name(alt:)`, at its
     * natural size (its figure found it declared). */
    const bool direct = construct.core_form == LITRYN_AUTHORED_CORE_NONE;
    bool drawn = false;
    /* A visual command's call (LANGUAGE §9): its arguments, a body among them, are its Lua's;
     * it takes no option of its own and stands in its line, or is its figure's picture. */
    bool called = false;
    if (!direct)
    {
        TRY(name(b, visual, spelling, sizeof(spelling), &fits));
        TRY(drawn_shape(b, visual, &drawn));
    }
    else
    {
        TRY(called_visual(b, visual, &called));
    }
    /* A bare image (LANGUAGE §5), in text or a figure: its file is its subject, and no body. */
    const bool bare = fits && !strcmp(spelling, "image");
    if (!construct.complete || (!called && (own.info.child_count || own.info.reference_count)) ||
        own_issue(own.info) ||
        (!direct && (!fits || (strcmp(spelling, "group") && !bare && !drawn))))
    {
        return structure_error(b, visual);
    }
    /* An anchored group takes its own `anchor` and `align` too (LANGUAGE §5). A bare image's
     * file and pin stand where a group's fit, content-align and clip do; it has none of those
     * (the empty key matches no option). */
    static const char *const group_keys[] = {"width", "height", "alt",    "fit",   "content-align",
                                             "clip",  NULL,     "anchor", "align", NULL};
    /* In text each takes `x` and `y` too (13 and 14), its nudge (LANGUAGE §5). */
    static const char *const anchored_keys[] = {
        "width",  "height", "alt",  "fit",  "content-align", "clip",
        "anchor", "align",  "span", "wrap", "wrap-gap",      "wrap-side",
        "",       "x",      "y",    NULL};
    /* In text, an image's and a use's `style:` names their object style, whose one object
     * property, the wrap, wraps nothing here: the name is checked and the wrap ignored, as a
     * property an element lacks is (LANGUAGE §5, §6). */
    static const char *const image_keys[] = {
        "width", "height", "alt",      "file",      "sha256", "",  "anchor", "align",
        "span",  "wrap",   "wrap-gap", "wrap-side", "style",  "x", "y",      NULL};
    /* In a figure, which owns its anchor, align, span and wrap: a bare image's file, pin and
     * one length, and a use's one length and alternative text. */
    static const char *const figure_image_keys[] = {"width", "height", "alt",
                                                    "file",  "sha256", NULL};
    /* A use's one length scales its artwork in proportion, as an image's does (LANGUAGE §5
     * "Placed pictures size alike"); the graph draws it so (text_uses), and its natural size is
     * the scaled one. */
    static const char *const use_keys[] = {"width", "height", "alt", NULL};
    /* In text: its size, its alternative text and where it stands. */
    static const char *const anchored_use_keys[] = {
        "width", "height", "alt",      "",          "",      "",  "anchor", "align",
        "span",  "wrap",   "wrap-gap", "wrap-side", "style", "x", "y",      NULL};
    /* A drawn shape (LANGUAGE §5), drawn by the graph as an unnamed artwork holding it alone,
     * at its natural size: in text where it stands, and its own drawing options, which the graph
     * reads (its `x` and `y` its nudge, its area and layer refused by drawn_positions); in a
     * figure, its drawing only. */
    static const char *const anchored_drawn_keys[] = {
        "",       "",          "",      "",         "",          "",     "anchor",
        "align",  "span",      "wrap",  "wrap-gap", "wrap-side", "",     "x",
        "y",      "area",      "layer", "width",    "height",    "fill", "stroke",
        "corner", "overprint", "style", "=to",      NULL};
    static const char *const drawn_keys[] = {
        "",       "",     "",       "",       "",          "",      "",     "",      "",
        "",       "",     "",       "",       "x",         "y",     "area", "layer", "width",
        "height", "fill", "stroke", "corner", "overprint", "style", "=to",  NULL};
    /* A composed group or image (page_object_options) reads what composes it (15 on) with its
     * box, text and place: the graph draws it whole, its fit and clip with it. */
    static const char *const composed_keys[] = {
        "width", "height",  "alt",     "fit",      "content-align", "clip",     "anchor",
        "align", "span",    "wrap",    "wrap-gap", "wrap-side",     "",         "x",
        "y",     "arrange", "columns", "rows",     "gap",           "rotation", "scale",
        "skew",  "origin",  "matrix",  "mask",     "opacity",       "blend",    "shadow",
        "glow",  "feather", NULL};
    static const char *const figure_composed_keys[] = {
        "width",   "height",  "alt",    "fit",    "content-align",
        "clip",    "",        "",       "",       "",
        "",        "",        "",       "",       "",
        "arrange", "columns", "rows",   "gap",    "rotation",
        "scale",   "skew",    "origin", "matrix", "mask",
        "opacity", "blend",   "shadow", "glow",   "feather",
        NULL};
    static const char *const composed_image_keys[] = {
        "width", "height",   "alt",       "file",  "sha256", "",  "anchor",   "align",   "span",
        "wrap",  "wrap-gap", "wrap-side", "style", "x",      "y", "pdf-page", "pdf-box", NULL};
    static const char *const figure_composed_image_keys[] = {
        "width", "height", "alt", "file", "sha256", "", "",         "",        "",
        "",      "",       "",    "",     "",       "", "pdf-page", "pdf-box", NULL};
    litryn_authored_handle values[32];
    for (size_t k = 0; k < 32; ++k)
    {
        values[k] = litryn_authored_handle_null();
    }
    /* A use may end in an empty body, `\\name{}`, as the editor ends one that text follows; text
     * for its `\\body` is not shown yet. */
    bool ended = false;
    for (size_t i = 0; direct && !called && i < own.info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, visual, i, &entry));
        ended |= entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT;
    }
    /* A path's and a boolean's segments or shapes are its body. */
    const bool drawn_body =
        drawn && (!strcmp(spelling, "path") || !strcmp(spelling, "union") ||
                  !strcmp(spelling, "intersect") || !strcmp(spelling, "subtract"));
    /* A use giving its artwork inputs: the graph reads them (text_uses). */
    size_t used = 0;
    if (direct && !called)
    {
        TRY(used_artwork(b, visual, &used));
    }

    bool composed = false;
    if (!called && !drawn)
    {
        TRY(page_object_options(b, visual, !direct && !bare, bare, &composed));
    }
    if (!called && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        b->inputs_of = used;
        const litryn_result read = native_options(
            b, visual, &own,
            direct             ? anchored ? anchored_use_keys : use_keys
            : composed && bare ? anchored ? composed_image_keys : figure_composed_image_keys
            : composed         ? anchored ? composed_keys : figure_composed_keys
            : bare             ? anchored ? image_keys : figure_image_keys
            : drawn            ? anchored ? anchored_drawn_keys : drawn_keys
            : anchored         ? anchored_keys
                               : group_keys,
            values, drawn ? drawn_body : (!bare && !direct) || ended);
        b->inputs_of = 0;
        TRY(read);
    }
    if (drawn && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* In text its `x` and `y` nudge it, as any anchored object's; in a figure they are
         * refused, the figure placing its picture. */
        TRY(drawn_positions(b, visual, !anchored));
    }
    if (ended && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        litryn_authored_node_info content;
        TRY(litryn_authored_result_node(b->request->authored, own.body, &content));
        if (content.child_count)
        {
            return structure_error(b, own.body);
        }
    }
    TRY(object_style_named(b, values[12]));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (anchored)
    {
        /* Unwritten, a visual is `inline` (LANGUAGE §5): set in its line. */
        unsigned char anchor = ANCHOR_INLINE;
        if (litryn_authored_handle_is_valid(values[6]))
        {
            TRY(anchor_word(b, values[6],
                            1u << ANCHOR_ABOVE | 1u << ANCHOR_INLINE | 1u << ANCHOR_TOP |
                                1u << ANCHOR_BOTTOM | 1u << ANCHOR_OUTSIDE | 1u << ANCHOR_INSIDE |
                                1u << ANCHOR_FREE,
                            &anchor));
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(edge_site(b, values[6], anchor, out));
        }
        out->inline_object =
            b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && anchor == ANCHOR_INLINE;
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(anchored_wrap(b, values + 9, out->inline_object, false, out));
        }
        if ((out->inline_object || (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE)) &&
            litryn_authored_handle_is_valid(values[7]))
        {
            /* `align` places an object on its own lines within its column; one in a line stands
             * where its text puts it, a margin note one gutter from the text and a free object at
             * its column's left edge. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[7],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(values[7]))
        {
            static const char *const aligns[] = {"start", "center", "end", NULL};
            unsigned char align = 0;
            TRY(table_word(b, values[7], aligns, &align));
            out->object_place |= align; /* Beside its edge, if any. */
        }
        else if (!out->inline_object && !(out->object_place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE))
        {
            /* Across its column (`above`, `top`, `bottom`), centred unless `align:` says
             * otherwise, as a figure, table and equation are (LANGUAGE "Anchored objects"). */
            out->object_place |= 1u;
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(values[8]))
        {
            /* Across columns (LANGUAGE §5): an object on its own lines, not one in its line, a
             * margin note or a free object. */
            if (out->inline_object || (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[8],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(object_span(b, values[8], out));
        }
        /* Its nudge (LANGUAGE §5): painted from where its anchor places it, unwritten 0. */
        out->object_nudged = false;
        for (size_t k = 0; k < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
        {
            out->object_nudge[k] =
                (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            if (litryn_authored_handle_is_valid(values[13 + k]))
            {
                TRY(nudge_length(b, values[13 + k], &out->object_nudge[k]));
                out->object_nudged = true;
            }
        }
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    /* Its own options size it (LANGUAGE §5): a rectangle, ellipse or line's box or end, a bare
     * image's or a use's one length, a group's box; a path's points size it, and a call takes no
     * option. */
    const bool own_size = drawn ? !strcmp(spelling, "rectangle") || !strcmp(spelling, "ellipse") ||
                                      !strcmp(spelling, "line")
                                : !called;
    litryn_authored_handle use = direct || drawn ? visual : litryn_authored_handle_null();
    litryn_authored_handle image = bare ? visual : litryn_authored_handle_null();
    if (!bare && !direct && !drawn)
    {
        TRY(figure_group_picture(b, own.body, &use, &image));
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const bool artwork = litryn_authored_handle_is_valid(use);
    const bool boxed = litryn_authored_handle_is_valid(values[0]);
    if (!artwork && !litryn_authored_handle_is_valid(image))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, visual,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (!bare && !direct && boxed != litryn_authored_handle_is_valid(values[1]))
    {
        /* A group's box is both lengths or neither (its picture's natural size). */
        return refuse(b, LITRYN_TYPOGRAPHY_OBJECT_HALF_BOX, values[boxed ? 0 : 1],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if ((bare || direct) && boxed && litryn_authored_handle_is_valid(values[1]))
    {
        /* One length scales a placed picture; the other follows its proportions. Refused at
         * the one written second. */
        litryn_authored_handle second = values[1];
        TRY(written_later(b, values[0], values[1], &second));
        return refuse(b, LITRYN_TYPOGRAPHY_PICTURE_SCALE, second, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* A group fits and clips what it holds into its box, so they need one. Its image it fits
     * itself; anything else it holds (an artwork's use, a shape, a call) the graph draws with the
     * group whole, fitted as a page's group fits its children (LANGUAGE "Figures";
     * composed_picture). */
    for (size_t k = 3; !bare && k < 6; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]) && !boxed)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_OBJECT_BOX, values[k],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        composed |= artwork && !direct && litryn_authored_handle_is_valid(values[k]);
    }
    litryn_authored_handle named = use;
    if (!artwork)
    {
        litryn_authored_handle file[2] = {values[3], values[4]};
        if (!bare)
        {
            static const char *const file_keys[] = {"file", "sha256", NULL};
            shape inner = {.body_entry = LITRYN_TYPOGRAPHY_NONE,
                           .body = litryn_authored_handle_null(),
                           .local_composition = litryn_authored_handle_null(),
                           .own_style = litryn_authored_handle_null(),
                           .label_value = litryn_authored_handle_null()};
            TRY(litryn_authored_result_node(b->request->authored, image, &inner.info));
            TRY(native_options(b, image, &inner, file_keys, file, false));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        if (!litryn_authored_handle_is_valid(file[0]))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, image,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        named = file[0];
        TRY(value_kind(b, named, LITRYN_AUTHORED_STRING_LITERAL));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(file[1]))
        {
            TRY(value_kind(b, file[1], LITRYN_AUTHORED_STRING_LITERAL));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        fits = false;
        bool shape_drawn = false;
        if (artwork)
        {
            TRY(drawn_shape(b, named, &shape_drawn));
        }
        if (artwork && !shape_drawn && !called)
        {
            /* A visual command's call a group holds is drawn as one written alone, and a use
             * giving inputs there as one in text. */
            bool held = false;
            litryn_authored_construct_info inner;
            TRY(litryn_authored_result_construct(b->request->authored, named, &inner));
            if (inner.core_form == LITRYN_AUTHORED_CORE_NONE)
            {
                TRY(called_visual(b, named, &held));
            }
            if (inner.core_form == LITRYN_AUTHORED_CORE_NONE && !held && !used)
            {
                TRY(used_artwork(b, named, &used));
            }
            called = held;
        }
        if (shape_drawn || called || used)
        {
            TRY(drawn_key(b, named, &picture));
            fits = true;
            drawn = true;
        }
        else if (artwork)
        {
            TRY(declared_name(b, named, &picture, &fits));
        }
        else
        {
            TRY(figure_file(b, named, &picture, &fits));
        }
        if (!fits)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, named,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->object_artwork = artwork;
        out->object_sized = own_size;
        if (composed && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            /* Drawn whole by the graph (figure_site_collect) and found by its own spelling. */
            TRY(drawn_key(b, visual, &picture));
            out->object_artwork = true;
        }
    }
    for (size_t k = 0; k < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(positive_length(b, values[k], k ? &out->object_height : &out->object_width));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[2]))
    {
        TRY(value_kind(b, values[2], LITRYN_AUTHORED_STRING_LITERAL));
    }
    /* Fit, content-align (which needs it) and clip: bounds, as a group's. */
    static const char *const fits_named[] = {"contain", "cover", "stretch"};
    static const char *const positions[9] = {"top-left",    "top",    "top-right",
                                             "left",        "center", "right",
                                             "bottom-left", "bottom", "bottom-right"};
    out->object_fit = LITRYN_PUBLISHING_FIT_NONE;
    out->object_align = 4;
    out->object_clip = false;
    const char *const *choices[3] = {fits_named, positions, NULL};
    const size_t choice_count[3] = {3, 9, 0};
    for (size_t k = 3; !bare && k < 6 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (!litryn_authored_handle_is_valid(values[k]))
        {
            continue;
        }
        const char *chosen;
        TRY(value_symbol(b, values[k], &chosen));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            break;
        }
        size_t at = SIZE_MAX;
        for (size_t c = 0; k < 5 && c < choice_count[k - 3]; ++c)
        {
            at = !strcmp(chosen, choices[k - 3][c]) ? c : at;
        }
        const bool known =
            k == 5 ? !strcmp(chosen, "bounds")
                   : at != SIZE_MAX && (k == 3 || litryn_authored_handle_is_valid(values[3]));
        if (!known)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[k],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (k == 3)
        {
            out->object_fit = (unsigned char)(at + 1);
        }
        else if (k == 4)
        {
            out->object_align = (unsigned char)at;
        }
        else
        {
            out->object_clip = true;
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (composed)
    {
        /* Its fit and clip are drawn with it, inside its box. */
        out->object_fit = LITRYN_PUBLISHING_FIT_NONE;
        out->object_align = 4;
        out->object_clip = false;
    }
    const bool artwork_drawn = artwork || composed;
    bool known = false;
    TRY(figure_target_known(b, picture, artwork_drawn, &known, out));
    if (!known)
    {
        /* What Lua made is drawn by every graph after it ran; a declared artwork's use is not. */
        return refuse(b,
                      b->generated_picture && (drawn || composed || !artwork)
                          ? LITRYN_TYPOGRAPHY_GENERATED_UNDRAWN
                          : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                      named, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (boxed && !bare && !direct)
    {
        return LITRYN_OK;
    }
    /* Its picture's natural size, or a bare image's scaled by the one length it writes; a sized
     * use's is its scaled artwork's, as the graph draws it. */
    litryn_quantity_length natural[2];
    bool sized = false;
    TRY(picture_natural(b, picture, artwork_drawn, natural, &sized));
    if (!sized)
    {
        return refuse(
            b, drawn || composed ? LITRYN_TYPOGRAPHY_DRAWN_EXTENT : LITRYN_TYPOGRAPHY_OBJECT_EXTENT,
            visual, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_quantity_length written[2] = {out->object_width, out->object_height};
    out->object_width = natural[0];
    out->object_height = natural[1];
    if (bare && !composed)
    {
        const bool high = litryn_authored_handle_is_valid(values[1]);
        if (boxed || high)
        {
            litryn_publishing_image scaled = {.id = "",
                                              .page_id = "",
                                              .specified =
                                                  boxed ? LITRYN_PUBLISHING_IMAGE_WIDTH_SET
                                                        : LITRYN_PUBLISHING_IMAGE_HEIGHT_SET};
            scaled.lengths[2] = written[0];
            scaled.lengths[3] = written[1];
            litryn_publishing_resource file = {0};
            file.natural[0] = natural[0];
            file.natural[1] = natural[1];
            litryn_quantity_length size[2];
            const litryn_result r = litryn_publishing_image_size(&scaled, &file, size);
            if (r == LITRYN_ERROR_LIMIT || r == LITRYN_ERROR_OVERFLOW)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, values[boxed ? 0 : 1],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(r);
            out->object_width = size[0];
            out->object_height = size[1];
        }
        /* Its box has its file's proportions exactly: the picture fills it. */
        out->object_fit = LITRYN_PUBLISHING_FIT_STRETCH;
    }
    return LITRYN_OK;
}

/* `contents:` on an element \\contents lists (LANGUAGE §8 "Numbered elements"): a Boolean, which
 * the semantic index reads; anything else is refused at the value. */
static litryn_result listed_value(builder *b, litryn_authored_handle value)
{
    litryn_authored_node_info v;
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    if (v.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL || own_issue(v))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

static litryn_result table_integer(builder *b, litryn_authored_handle h, unsigned max,
                                   unsigned *out);

/* A `span` value (LANGUAGE §4): `all` (LITRYN_PUBLISHING_SPAN_ALL), or 2 to 16 columns. */
static litryn_result span_value(builder *b, litryn_authored_handle value, unsigned *out)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    char word[WORD_BYTES] = {0};
    bool fits = false;
    if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(name(b, value, word, sizeof(word), &fits));
    }
    if (fits && !strcmp(word, "all"))
    {
        *out = LITRYN_PUBLISHING_SPAN_ALL;
        return LITRYN_OK;
    }
    unsigned n = 0;
    TRY(table_integer(b, value, LITRYN_PUBLISHING_COLUMNS_MAX, &n));
    if (n < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = n;
    return LITRYN_OK;
}

/* \\figure(id, numbering:, start:, anchor:, align:, style:){picture and \\caption}: a story-owned
 * object anchored where it is written (`above`, LANGUAGE §5), with its caption above or below
 * as written; its `style:` names its object style (object_style_named). */
static litryn_result collect_figure(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {
        "id",        "numbering", "start", "anchor", "align", "span",     "wrap",        "wrap-gap",
        "wrap-side", "kind",      "style", "x",      "y",     "contents", "label-style", NULL};
    litryn_authored_handle values[15];
    out->takes_indent_after = true;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[14]))
    {
        const char *unused;
        TRY(style_reference(b, values[14], &unused)); /* Its caption's label reads it. */
    }
    TRY(listed_value(b, values[13]));
    TRY(object_style_named(b, values[10]));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[9]))
    {
        /* Its kind (LANGUAGE §8), a name: each counts apart, and `for:` selects by it. */
        const char *kind;
        TRY(value_symbol(b, values[9], &kind));
    }
    TRY(anchored_wrap(b, values + 6, false, true, out));
    for (size_t k = 1; k < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(counter_value(b, values[k], k == 2));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[3]))
    {
        unsigned char anchor;
        TRY(anchor_word(b, values[3],
                        1u << ANCHOR_ABOVE | 1u << ANCHOR_TOP | 1u << ANCHOR_BOTTOM |
                            1u << ANCHOR_OUTSIDE | 1u << ANCHOR_INSIDE,
                        &anchor));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(edge_site(b, values[3], anchor, out));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[4]))
    {
        /* Within its column (LANGUAGE §5): start, center (the default) or end. */
        static const char *const aligns[] = {"start", "center", "end", NULL};
        if (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN)
        {
            /* A margin note stands one gutter from the text, not within a column. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[4],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        unsigned char align = 0;
        TRY(table_word(b, values[4], aligns, &align));
        out->object_place |= align; /* Beside its edge, if any. */
    }
    else if (!(out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN))
    {
        out->object_place |= 1u; /* Centred, as a table and an equation are. */
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[5]))
    {
        /* Across columns (LANGUAGE §5), with its caption; a margin note spans nothing. */
        if (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[5],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        TRY(object_span(b, values[5], out));
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[0]))
    {
        const char *label;
        TRY(value_symbol(b, values[0], &label));
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    figure_parts parts = {.visual = litryn_authored_handle_null(),
                          .caption = litryn_authored_handle_null()};
    TRY(figure_body(b, out->body, &parts));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(parts.visual))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    TRY(collect_figure_visual(b, parts.visual, out, false));
    /* Its nudge (LANGUAGE §5), as an anchored visual's: its picture painted from where its
     * anchor places it, unwritten 0. */
    out->object_nudged = false;
    for (size_t k = 0; k < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        out->object_nudge[k] =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        if (litryn_authored_handle_is_valid(values[11 + k]))
        {
            TRY(nudge_length(b, values[11 + k], &out->object_nudge[k]));
            out->object_nudged = true;
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const bool caption = litryn_authored_handle_is_valid(parts.caption);
    if (caption && (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN))
    {
        /* A caption is text set in a column: one beside a margin note is not set yet. */
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_MARGIN_CAPTION, parts.caption,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const char *kind = "";
    if (litryn_authored_handle_is_valid(values[9]))
    {
        TRY(value_symbol(b, values[9], &kind));
    }
    TRY(indent_after_of(b, node, "figure", 0, kind, values[10], NULL, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->style = out->figure = true;
    out->figure_late = caption && parts.caption_first;
    out->figure_keep = caption && !parts.caption_first;
    return LITRYN_OK;
}

/* A caption's label style (LANGUAGE §8): its figure's or table's, the entry before the caption's
 * in its story (`index` holds `entry`), read from that element's own `label-style:` and `style:`
 * where they are written in source. */
static litryn_result caption_label(builder *b, const litryn_semantic_index *index,
                                   const litryn_semantic_entry *entry, shape *out)
{
    const litryn_semantic_entry *entries = index->entries.data;
    const litryn_semantic_entry *owner = NULL;
    for (size_t at = (size_t)(entry - entries); at-- > 0 && !owner;)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        if (entries[at].story != entry->story)
        {
            break;
        }
        if (entries[at].kind == LITRYN_SEMANTIC_FIGURE || entries[at].kind == LITRYN_SEMANTIC_TABLE)
        {
            owner = entries + at;
        }
    }
    if (!owner)
    {
        return LITRYN_OK;
    }
    const counted_kind kind =
        owner->kind == LITRYN_SEMANTIC_TABLE
            ? (counted_kind){"table", 0, ""}
            : (counted_kind){"figure", 0, owner->figure_kind ? owner->figure_kind : ""};
    const litryn_authored_handle none = litryn_authored_handle_null();
    if (!litryn_authored_handle_is_valid(owner->node))
    {
        const char *id = "";
        TRY(counter_style_of(b, none, none, owner->style ? owner->style : "", kind, true, &id));
        out->label_style = id;
        return LITRYN_OK;
    }
    litryn_authored_handle written = none, own = none;
    TRY(written_value(b, owner->node, "label-style", &written));
    TRY(written_value(b, owner->node, "style", &own));
    return label_style(b, owner->node, own, written, kind, out);
}

/* A caption's `label-separator:` (LANGUAGE §8), the text between its label and its text,
 * NUL-terminated into `separator`: its own (`written`), its `style:` chain's (`named`, "" for
 * none), or its `for: \\caption` styles', ". " without one. An own value
 * litryn_counter_separator_valid refuses is the semantic index's problem, and the default stands
 * in. */
static litryn_result caption_separator(builder *b, litryn_authored_handle node,
                                       litryn_authored_handle written, const char *named,
                                       char separator[LITRYN_COUNTER_SEPARATOR_MAX + 1])
{
    memcpy(separator, LITRYN_COUNTER_SEPARATOR_DEFAULT, sizeof(LITRYN_COUNTER_SEPARATOR_DEFAULT));
    if (litryn_authored_handle_is_valid(written))
    {
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, written, &v));
        litryn_vector bytes = {0};
        TRY(litryn_vector_init(&bytes, b->result->allocator, 1, 1));
        size_t read = 0;
        bool decoded = false;
        litryn_result r = v.kind == LITRYN_AUTHORED_STRING_LITERAL
                              ? litryn_authored_decode_string(
                                    b->request->source, b->request->source_id, b->request->authored,
                                    written, b->budget, &bytes, &read, &decoded)
                              : LITRYN_OK;
        if (r == LITRYN_OK && decoded && litryn_counter_separator_valid(bytes.data, bytes.length))
        {
            if (bytes.length) /* An empty string holds no bytes to copy. */
            {
                memcpy(separator, bytes.data, bytes.length);
            }
            separator[bytes.length] = 0;
        }
        litryn_vector_destroy(&bytes);
        return r;
    }
    const char *set = NULL;
    TRY(counter_style_of(b, node, litryn_authored_handle_null(), named,
                         (counted_kind){"caption", 0, ""}, COUNTER_SEPARATOR, &set));
    const size_t length = set ? strlen(set) : 0;
    if (set && !litryn_counter_separator_valid(set, length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* The graph holds none it refused. */
    }
    if (set)
    {
        memcpy(separator, set, length + 1);
    }
    return LITRYN_OK;
}

/* \\caption{inline}: the figure's paragraph, styled by the declared `caption` style, its label
 * and separator before its text. */
static litryn_result collect_caption(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", "label-separator", NULL};
    litryn_authored_handle values[2];
    out->own_classes = OWN_ALL;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    out->style = out->paragraph = true;
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    if (entry)
    {
        const char *named = "";
        if (litryn_authored_handle_is_valid(values[0]))
        {
            TRY(style_reference(b, values[0], &named));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        char separator[LITRYN_COUNTER_SEPARATOR_MAX + 1];
        TRY(caption_separator(b, node, values[1], named, separator));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(generated_text(b, out, entry->number, entry->number[0] ? separator : ""));
        TRY(entry->number[0] ? caption_label(b, index, entry, out) : LITRYN_OK);
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    TRY(collect_for(b, "caption", 0, "", node, out->own_style, &out->paragraph_defaults,
                    &out->paragraph_style, NULL));
    return LITRYN_OK;
}

/* Tables (LANGUAGE §8). A table's body holds its rows and at most one \\caption before or
 * after them; a row's body its cells, separated by `|`, each its text or exactly one \\cell. The
 * table reads every row's cells first, so that every row has its spans and the column count is
 * known before any of them is built. */

static litryn_result table_integer(builder *b, litryn_authored_handle value, unsigned limit,
                                   unsigned *out)
{
    litryn_quantity_evaluation q;
    TRY(evaluate_named(b, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
        q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
        q.value.as.scalar.numerator > limit)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = (unsigned)q.value.as.scalar.numerator;
    return LITRYN_OK;
}

/* A word among `words` (NULL-terminated): its index. */
static litryn_result table_word(builder *b, litryn_authored_handle value, const char *const *words,
                                unsigned char *out)
{
    char word[WORD_BYTES];
    TRY(value_word(b, value, word));
    for (unsigned char k = 0; words[k]; ++k)
    {
        if (!strcmp(word, words[k]))
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* An anchored object's `anchor:` (LANGUAGE §5), one of the words below in that order: those
 * `admits` holds (bit k for word k) are set; the others, among them `inline` and `free` on a
 * figure or table and `top`, `bottom`, `outside` and `inside` on a table, are refused where
 * written, an anchor that places nothing; any other word is no anchor. */
static litryn_result anchor_word(builder *b, litryn_authored_handle value, unsigned admits,
                                 unsigned char *anchor)
{
    static const char *const anchors[] = {"above",   "inline", "top",  "bottom",
                                          "outside", "inside", "free", NULL};
    *anchor = 0;
    TRY(table_word(b, value, anchors, anchor));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && !(admits & (1u << *anchor)))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

/* An object at the top or bottom of its column, or in a page margin beside its anchor line
 * (LANGUAGE §5, "Where blocks stand"), is placed from any text it is written in: a list item, a
 * note, a heading, a caption or a paragraph box alike. Refused at its `anchor` (3305): at a
 * column's top or bottom from a footnote, whose text stands in its area at that column's foot,
 * and from a table's cell; evaluation then stands it at its anchor line (LANGUAGE "Problems and
 * their stand-ins": `stand_in` names the value). Its paragraph records its edge or margin
 * (shape.object_place). */
static litryn_result edge_site(builder *b, litryn_authored_handle value, unsigned char anchor,
                               shape *out)
{
    if (anchor < ANCHOR_TOP ||
        (anchor <= ANCHOR_BOTTOM && b->request->stand_in &&
         value.index < b->request->stand_in_count &&
         (b->request->stand_in[value.index] & LITRYN_TYPOGRAPHY_STAND_IN_EDGE)))
    {
        return LITRYN_OK;
    }
    for (size_t at = b->parent; anchor <= ANCHOR_BOTTOM && at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c =
            &((const litryn_typography_context *)b->result->store->contexts.data)[at];
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE || c->table_kind)
        {
            return refuse(b,
                          c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE
                              ? LITRYN_TYPOGRAPHY_ANCHOR_EDGE_SITE
                              : LITRYN_TYPOGRAPHY_ANCHOR_CELL_SITE,
                          value, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        at = c->parent;
    }
    static const unsigned char places[] = {[ANCHOR_TOP] = LITRYN_TYPOGRAPHY_OBJECT_TOP,
                                           [ANCHOR_BOTTOM] = LITRYN_TYPOGRAPHY_OBJECT_BOTTOM,
                                           [ANCHOR_OUTSIDE] = LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE,
                                           [ANCHOR_INSIDE] = LITRYN_TYPOGRAPHY_OBJECT_INSIDE,
                                           [ANCHOR_FREE] = LITRYN_TYPOGRAPHY_OBJECT_FREE};
    out->object_place |= places[anchor];
    return LITRYN_OK;
}

/* An anchored object's `span` (LANGUAGE §5): `all` of its frame's columns or 2 to 16 of them,
 * as a table's (collect_table); its paragraphs, a figure's caption with them, span as the
 * paragraph `span` does. */
static litryn_result object_span(builder *b, litryn_authored_handle value, shape *out)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    char word[WORD_BYTES] = {0};
    bool fits = false;
    if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(name(b, value, word, sizeof(word), &fits));
    }
    if (fits && !strcmp(word, "all"))
    {
        out->object_span = LITRYN_PUBLISHING_SPAN_ALL;
        return LITRYN_OK;
    }
    unsigned n = 0;
    TRY(table_integer(b, value, LITRYN_PUBLISHING_COLUMNS_MAX, &n));
    if (n < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->object_span = n;
    return LITRYN_OK;
}

/* `2fr` at `value` of `authored` (the document's, or a library's list): *fr false when it is no
 * `fr` literal, *invalid when it is one with no positive count. */
static litryn_result fr_literal(builder *b, const litryn_authored_result *authored,
                                const litryn_source *source, litryn_source_id id,
                                litryn_authored_handle value, bool *fr, bool *invalid,
                                litryn_quantity_rational *out)
{
    *fr = *invalid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, value, &n));
    if (n.kind != LITRYN_AUTHORED_NUMBER_LITERAL || own_issue(n))
    {
        return LITRYN_OK;
    }
    litryn_authored_number_info number;
    TRY(litryn_authored_result_number(authored, value, &number));
    litryn_authored_origin whole = {0};
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(authored, value, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            whole = o;
        }
    }
    unsigned char spelled[40];
    if (!number.has_unit || whole.length < 3 || whole.length > sizeof(spelled))
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, whole.length));
    TRY(litryn_authored_result_copy_origin(authored, &whole, id, source, spelled));
    b->resolution.work.source_bytes += whole.length;
    if (memcmp(spelled + whole.length - 2, "fr", 2) != 0)
    {
        return LITRYN_OK;
    }
    litryn_quantity_outcome outcome;
    litryn_quantity q;
    TRY(litryn_quantity_decimal(spelled, whole.length - 2, NULL, 0, &outcome, &q));
    *fr = true;
    *invalid = outcome != LITRYN_QUANTITY_EVALUATED || q.kind != LITRYN_QUANTITY_SCALAR ||
               q.as.scalar.negative || !q.as.scalar.numerator;
    *out = q.as.scalar;
    return LITRYN_OK;
}

/* `2fr`: parts of what the other columns leave. Read from its own spelling, so `fr` is a unit
 * nowhere else (LANGUAGE §1). *fr false: not an `fr` literal. */
static litryn_result table_fr(builder *b, litryn_authored_handle value, bool *fr,
                              litryn_quantity_rational *out)
{
    bool invalid = false;
    TRY(fr_literal(b, b->request->authored, b->request->source, b->request->source_id, value, fr,
                   &invalid, out));
    if (invalid)
    {
        *fr = false;
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

/* One width: a nonnegative length, a percentage (of the table's width for a column, of the
 * column's measure for the table), or for a column `fr` parts. */
static litryn_result table_width(builder *b, litryn_authored_handle value, bool column,
                                 litryn_table_width *out)
{
    bool fr = false;
    TRY(table_fr(b, value, &fr, &out->share));
    if (fr)
    {
        if (!column)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->kind = 2;
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(evaluate_named(b, value, &q));
    if (q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_RATIO &&
        !q.value.as.ratio.negative && q.value.as.ratio.numerator &&
        q.value.as.ratio.numerator <= q.value.as.ratio.denominator)
    {
        out->kind = 1;
        out->share = q.value.as.ratio;
        return LITRYN_OK;
    }
    out->kind = 0;
    return box_length(b, value, true, &out->length);
}

/* A rule: one line of a box's parts, merging with the default line, as an edge of a box. */
static litryn_result table_rule(builder *b, litryn_authored_handle value,
                                litryn_publishing_stroke_edge *edge, bool *painted)
{
    litryn_publishing_graphic one = {
        .id = "",
        .page_id = "",
        .shape = SIZE_MAX,
        .kind = LITRYN_PUBLISHING_RECTANGLE,
        .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                           .em = {0, 1, false}}}};
    litryn_publishing_parts parts = {0};
    TRY(box_line(b, value, &one, &parts));
    *edge = (litryn_publishing_stroke_edge){.line = parts.line.line};
    edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
    edge->line.rgb =
        (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
    edge->line.ink = one.stroke_ink;
    edge->line.gradient = parts.gradients.stroke;
    edge->line.width = one.lengths[4];
    *painted = edge->line.painted;
    return LITRYN_OK;
}

/* Whether a Text node is layout whitespace only: whitespace fragments, or literal spaces and tabs
 * (text beside a written \\cell in its row's paragraph). */
static litryn_result table_blank(builder *b, litryn_authored_handle node, bool *blank)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, node, &n));
    *blank = n.kind == LITRYN_AUTHORED_TEXT;
    size_t count = 0;
    if (*blank)
    {
        TRY(litryn_authored_result_text_fragment_count(b->request->authored, node, &count));
    }
    for (size_t f = 0; f < count && *blank; ++f)
    {
        litryn_authored_text_fragment fragment;
        TRY(litryn_authored_result_text_fragment(b->request->authored, node, f, &fragment));
        if (fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
            fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE)
        {
            continue;
        }
        *blank = fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES;
        for (size_t at = 0; *blank && at < fragment.origin.length; at += 32)
        {
            unsigned char bytes[32];
            litryn_authored_origin piece = fragment.origin;
            piece.start += at;
            piece.length = fragment.origin.length - at < 32 ? fragment.origin.length - at : 32;
            TRY(copy_origin(b, piece, bytes));
            for (size_t k = 0; k < piece.length && *blank; ++k)
            {
                *blank = bytes[k] == ' ' || bytes[k] == '\t';
            }
        }
    }
    return LITRYN_OK;
}

/* The body of `node` (a construct with one Content body), or null. */
static litryn_result table_body(builder *b, litryn_authored_handle node,
                                litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, node, &n));
    *out = litryn_authored_handle_null();
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &e));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out = e.target;
        }
    }
    return LITRYN_OK;
}

/* A written cell's `span:` and `row-span:`, each any unsigned count from 1, read where its row is
 * counted: the table's columns and rows bound them once all its rows are read. */
static litryn_result table_cell_span(builder *b, litryn_authored_handle cell, unsigned *span,
                                     unsigned *row_span)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, cell, &n));
    *span = *row_span = 1;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, cell, i, &e));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &argument));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || argument.kind != LITRYN_AUTHORED_BINDING ||
            argument.entry_count != 1)
        {
            continue; /* The cell's own reading locates it. */
        }
        char key[16] = {0};
        bool fits = false;
        TRY(name(b, e.target, key, sizeof(key), &fits));
        if (fits && (!strcmp(key, "span") || !strcmp(key, "row-span")))
        {
            unsigned *into = key[0] == 'r' ? row_span : span;
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
            TRY(table_integer(b, value.target, UINT_MAX, into));
            if (!*into)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
    }
    return LITRYN_OK;
}

/* A row's next cell, its `span` columns and `row_span` rows, held in the result's cells (each
 * row's in order from its first_cell); refused past the row's unsigned count. */
static litryn_result row_cell(builder *b, litryn_table_part *row, unsigned span, unsigned row_span,
                              bool empty, litryn_authored_handle subject)
{
    if (row->cells == UINT_MAX)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_table_cell cell = {.span = span, .row_span = row_span, .empty = empty};
    TRY(litryn_vector_append(&b->result->table_cells, &cell, 1));
    ++row->cells;
    return LITRYN_OK;
}

/* A row's cells in order: one per `|`-separated part, a written \\cell alone in its part with
 * only layout whitespace around it, its span; any other part is a cell of span 1. */
static litryn_result table_row_cells(builder *b, litryn_authored_handle row, litryn_table_part *out)
{
    litryn_authored_handle body;
    TRY(table_body(b, row, &body));
    if (!litryn_authored_handle_is_valid(body))
    {
        return structure_error(b, row);
    }
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, body, &n));
    unsigned span = 1, row_span = 1;
    bool written = false, text = false;
    out->cells = 0;
    out->first_cell = b->result->table_cells.length;
    for (size_t i = 0; i <= n.child_count; ++i)
    {
        litryn_authored_handle child = litryn_authored_handle_null();
        litryn_authored_node_info c = {.kind = LITRYN_AUTHORED_PARAGRAPH_SEPARATOR};
        if (i < n.child_count)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
            TRY(litryn_authored_result_node(b->request->authored, child, &c));
        }
        if (c.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            TRY(row_cell(b, out, span, row_span, !written && !text, row));
            span = row_span = 1;
            written = text = false;
            continue;
        }
        /* A written cell alone on its lines stands directly in the body. */
        const bool direct = c.kind != LITRYN_AUTHORED_PARAGRAPH;
        for (size_t k = 0; k < (direct ? 1 : c.child_count); ++k)
        {
            litryn_authored_handle part = child;
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            if (!direct)
            {
                TRY(litryn_authored_result_child(b->request->authored, child, k, &part));
            }
            litryn_authored_node_info p;
            TRY(litryn_authored_result_node(b->request->authored, part, &p));
            litryn_authored_construct_info construct = {0};
            if (p.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                TRY(litryn_authored_result_construct(b->request->authored, part, &construct));
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_CELL)
            {
                /* A written cell is its part's whole content. */
                if (written || text)
                {
                    return structure_error(b, part);
                }
                written = true;
                TRY(table_cell_span(b, part, &span, &row_span));
                if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
                {
                    return LITRYN_OK;
                }
                continue;
            }
            bool blank = false;
            TRY(table_blank(b, part, &blank));
            if (!blank && written)
            {
                return structure_error(b, part);
            }
            text |= !blank;
        }
    }
    return LITRYN_OK;
}

/* A row whose cells are read (spans, row spans, which bare cells are empty) takes its columns:
 * its cells stand in those no cell of an earlier row spans into, in order, and every row has the
 * same count, spans counted, or the row is refused at `subject` (LANGUAGE §8). The first row's
 * cells make the table's columns, any unsigned count; what is held of them is its cells and those
 * spanning rows, never a record a column. */
static litryn_result table_place_row(builder *b, litryn_table *table, litryn_table_part *row,
                                     litryn_authored_handle subject)
{
    const unsigned at = table->rows; /* This row's ordinal. */
    if (!at)
    {
        b->spanned_at = 0;
        litryn_vector_clear(&b->spanned[0]);
    }
    const litryn_table_spanned *down = b->spanned[b->spanned_at].data;
    const size_t count = b->spanned[b->spanned_at].length;
    litryn_table_cell *cells = (litryn_table_cell *)b->result->table_cells.data + row->first_cell;
    unsigned column = 0;
    size_t n = 0;
    bool fits = true;
    for (unsigned k = 0; fits; ++k)
    {
        /* Past the columns cells of earlier rows span into, and those whose rows have ended. */
        for (; n < count && (down[n].end <= at || down[n].column == column); ++n)
        {
            if (down[n].end > at)
            {
                column += down[n].span;
                row->covered += down[n].span;
            }
        }
        if (k == row->cells)
        {
            break;
        }
        const unsigned span = cells[k].span;
        cells[k].column = column;
        fits = span <= UINT_MAX - column && (n < count ? column + span <= down[n].column
                                                       : !at || column + span <= table->columns);
        column += fits ? span : 0;
    }
    if (!fits || (at && column != table->columns))
    {
        /* Rows with different column counts, spans counted, a row's cells beside the cells
         * spanning into it (LANGUAGE §8), or more columns than an unsigned count holds. */
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* The next row's: those still spanning past this row and this row's own, in column order. */
    litryn_vector *next = &b->spanned[!b->spanned_at];
    litryn_vector_clear(next);
    for (size_t i = 0, k = 0;;)
    {
        while (i < count && down[i].end - 1 <= at)
        {
            ++i;
        }
        while (k < row->cells && cells[k].row_span <= 1)
        {
            ++k;
        }
        if (i == count && k == row->cells)
        {
            break;
        }
        litryn_table_spanned one;
        if (k == row->cells || (i < count && down[i].column < cells[k].column))
        {
            one = down[i++];
        }
        else
        {
            one = (litryn_table_spanned){
                .column = cells[k].column,
                .span = cells[k].span,
                .end = cells[k].row_span > UINT_MAX - at ? UINT_MAX : at + cells[k].row_span};
            ++k;
        }
        TRY(litryn_vector_append(next, &one, 1));
    }
    b->spanned_at = !b->spanned_at;
    table->columns = column;
    ++table->rows;
    if (b->result->table_parts.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT; /* A context holds 1 + a part's index in 32 bits. */
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&b->result->table_parts, row, 1);
}

/* The table's written column widths, one a column, held in the result's: `widths` to read them
 * into, each `1fr` until read. Called once the list written is known to hold one a column. */
static litryn_result table_widths(builder *b, litryn_table *table, litryn_table_width **widths)
{
    table->first_width = b->result->table_widths.length;
    table->widths_written = true;
    const litryn_table_width fr = {.kind = 2, .share = {1, 1, false}};
    TRY(litryn_vector_reserve(&b->result->table_widths,
                              b->result->table_widths.length + table->columns));
    for (unsigned k = 0; k < table->columns; ++k)
    {
        TRY(litryn_vector_append(&b->result->table_widths, &fr, 1));
    }
    *widths = (litryn_table_width *)b->result->table_widths.data + table->first_width;
    return LITRYN_OK;
}

/* A table whose rows are read is recorded, its header and footer rows marked, and becomes the
 * table its rows and cells are built in. */
static litryn_result table_finish(builder *b, litryn_table *table, size_t first_row, shape *out)
{
    table->first_row = first_row;
    litryn_table_part *rows = (litryn_table_part *)b->result->table_parts.data + first_row;
    for (unsigned k = 0; k < table->rows; ++k)
    {
        rows[k].header = k < table->header_rows;
        rows[k].footer = k >= table->rows - table->footer_rows;
    }
    b->table = b->result->tables.length;
    b->rows_seen = 0;
    b->row = 0;
    if (b->result->tables.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT; /* A context holds 1 + a table's index in 32 bits. */
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->tables, table, 1));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 1;
    return LITRYN_OK;
}

/* A list an option names (LANGUAGE §12 "Names"): `column-widths: widths`, a `\\let` list, or
 * a record's field holding one, `column-widths: page.widths`, as written in this document; `h`
 * itself when it names none (a library's list has no bytes here). */
static litryn_result named_list(builder *b, litryn_authored_handle h, litryn_authored_handle *out)
{
    *out = h;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL || n.issue_count || !b->request->publishing)
    {
        return LITRYN_OK;
    }
    const char *name = "";
    bool fits = false;
    TRY(declared_name(b, h, &name, &fits));
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    for (size_t i = 0; fits && i < view.value_count + view.field_count; ++i)
    {
        const litryn_publishing_value *at =
            i < view.value_count ? &view.values[i] : &view.fields[i - view.value_count];
        if (!strcmp(at->id, name) && litryn_authored_handle_is_valid(at->expression))
        {
            litryn_authored_node_info written;
            TRY(litryn_authored_result_node(b->request->authored, at->expression, &written));
            *out = written.kind == LITRYN_AUTHORED_SEQUENCE ? at->expression : h;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* A library's list `column-widths` names, `column-widths: house.widths` (LANGUAGE §12 "Names"):
 * its widths read in the library's own bytes and names, each as a column's width is; a wrong one
 * is refused at the name, where this document writes it. *library false when `h` names no
 * library's list. */
static litryn_result library_widths(builder *b, litryn_authored_handle h, litryn_table *table,
                                    bool *library)
{
    *library = false;
    if (!b->request->publishing)
    {
        return LITRYN_OK;
    }
    litryn_publishing_names scope;
    litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                 b->request->source_id, b->request->authored);
    litryn_publishing_argument got;
    TRY(litryn_publishing_names_argument(&scope, h, LITRYN_PUBLISHING_ARGUMENT_LIST, &got));
    if (!got.admitted || !got.list_authored)
    {
        return LITRYN_OK;
    }
    *library = true;
    litryn_authored_node_info l;
    TRY(litryn_authored_result_node(got.list_authored, got.list, &l));
    if (l.kind != LITRYN_AUTHORED_SEQUENCE || own_issue(l))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (l.entry_count != table->columns)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_table_width *widths = NULL;
    TRY(table_widths(b, table, &widths));
    litryn_publishing_names own;
    const litryn_quantity_names *names = litryn_publishing_names_init(
        &own, got.list_graph, got.list_source, got.list_id, got.list_authored);
    for (size_t k = 0; k < l.entry_count; ++k)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(got.list_authored, got.list, k, &e));
        litryn_table_width *w = &widths[k];
        bool fr = false, invalid = false;
        TRY(fr_literal(b, got.list_authored, got.list_source, got.list_id, e.target, &fr, &invalid,
                       &w->share));
        if (invalid)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (fr)
        {
            w->kind = 2;
            continue;
        }
        litryn_quantity_evaluation q;
        TRY(litryn_quantity_evaluate_named(b->result->allocator, got.list_source, got.list_id,
                                           got.list_authored, e.target, names, b->budget, &q));
        if (q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_RATIO &&
            !q.value.as.ratio.negative && q.value.as.ratio.numerator &&
            q.value.as.ratio.numerator <= q.value.as.ratio.denominator)
        {
            w->kind = 1;
            w->share = q.value.as.ratio;
            continue;
        }
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, h,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (q.value.as.length.absolute.negative || q.value.as.length.em.numerator ||
            !q.value.as.length.absolute.numerator)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        w->kind = 0;
        w->length = q.value.as.length;
    }
    return LITRYN_OK;
}

/* \\table(id, column-widths, width, header-rows, footer-rows, cell-inset, fill, stroke, corner,
 * row-rule, column-rule, header-style, align, style, numbering, start){rows and a caption}. */
static litryn_result collect_table(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"id",
                                       "column-widths",
                                       "width",
                                       "header-rows",
                                       "footer-rows",
                                       "cell-inset",
                                       "fill",
                                       "stroke",
                                       "corner",
                                       "row-rule",
                                       "column-rule",
                                       "header-style",
                                       "align",
                                       "style",
                                       "numbering",
                                       "start",
                                       "alternate-fill",
                                       "span",
                                       "anchor",
                                       "wrap",
                                       "wrap-gap",
                                       "wrap-side",
                                       "x",
                                       "y",
                                       "contents",
                                       "label-style",
                                       NULL};

    enum
    {
        ID,
        COLUMN_WIDTHS,
        WIDTH,
        HEADER_ROWS,
        FOOTER_ROWS,
        CELL_INSET,
        FILL,
        STROKE,
        CORNER,
        ROW_RULE,
        COLUMN_RULE,
        HEADER_STYLE,
        ALIGN,
        STYLE,
        NUMBERING,
        START,
        ALTERNATE_FILL,
        SPAN,
        ANCHOR,
        WRAP,
        WRAP_GAP,
        WRAP_SIDE,
        X,
        Y,
        CONTENTS,
        LABEL_STYLE,
        KEYS
    };

    litryn_authored_handle values[KEYS];
    out->takes_indent_after = true;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[LABEL_STYLE]))
    {
        const char *unused;
        TRY(style_reference(b, values[LABEL_STYLE], &unused)); /* Its caption's label reads it. */
    }
    TRY(listed_value(b, values[CONTENTS]));
    TRY(anchored_wrap(b, values + WRAP, false, true, out));
    if (litryn_authored_handle_is_valid(values[ANCHOR]))
    {
        /* `above`, a table's own place (LANGUAGE §5); the others are refused where written. */
        unsigned char anchor;
        TRY(anchor_word(b, values[ANCHOR], 1u << ANCHOR_ABOVE, &anchor));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (!b->request->publishing)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (litryn_authored_handle_is_valid(values[ID]))
    {
        const char *label;
        TRY(value_symbol(b, values[ID], &label));
    }
    for (size_t k = NUMBERING; k <= START; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(counter_value(b, values[k], k == START));
        }
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_table table = {.width_share = {1, 1, false},
                          .width = zero,
                          .cell_inset = {zero, zero, zero, zero},
                          .align = 1}; /* Centred in its column, as a figure and an equation. */
    /* The default cell inset: 2pt above and below, 4pt at the sides. */
    table.cell_inset[0] = table.cell_inset[2] =
        (litryn_quantity_length){.absolute = {1, 36, false}, .em = {0, 1, false}};
    table.cell_inset[1] = table.cell_inset[3] =
        (litryn_quantity_length){.absolute = {1, 18, false}, .em = {0, 1, false}};
    /* Its nudge (LANGUAGE §5), as an anchored object's: an absolute length of either sign. */
    for (size_t k = 0; k < 2; ++k)
    {
        table.nudge[k] = zero;
        if (litryn_authored_handle_is_valid(values[X + k]))
        {
            TRY(nudge_length(b, values[X + k], &table.nudge[k]));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            table.nudged = true;
        }
    }
    if (litryn_authored_handle_is_valid(values[WIDTH]))
    {
        litryn_table_width w = {0};
        TRY(table_width(b, values[WIDTH], false, &w));
        table.width_kind = w.kind == 1 ? 2 : 1;
        table.width = w.length;
        table.width_share = w.share;
    }
    if (litryn_authored_handle_is_valid(values[CELL_INSET]))
    {
        static const char *const sides[4] = {"top", "right", "bottom", "left"};
        TRY(box_parts(b, values[CELL_INSET], sides, table.cell_inset));
    }
    if (litryn_authored_handle_is_valid(values[ALIGN]))
    {
        static const char *const aligns[] = {"start", "center", "end", NULL};
        TRY(table_word(b, values[ALIGN], aligns, &table.align));
    }
    if (litryn_authored_handle_is_valid(values[SPAN]))
    {
        /* Its frame's columns it spans, as a paragraph's `span` (LANGUAGE §4). */
        unsigned span = 0;
        TRY(span_value(b, values[SPAN], &span));
        table.span = span;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_authored_handle rule = values[k ? COLUMN_RULE : ROW_RULE];
        if (litryn_authored_handle_is_valid(rule))
        {
            bool painted = false;
            TRY(table_rule(b, rule, &table.rules[k], &painted));
            *(k ? &table.column_rule : &table.row_rule) = painted;
        }
    }
    if (litryn_authored_handle_is_valid(values[HEADER_STYLE]))
    {
        const char *id = "";
        TRY(style_reference(b, values[HEADER_STYLE], &id));
    }
    /* Its rows, each one's cells, and the caption only before or after them. */
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    const size_t first_row = b->result->table_parts.length;
    bool caption = false, caption_closed = false;
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle paragraph;
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &paragraph));
        if (litryn_publishing_omits(b->request->publishing, paragraph))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info p;
        TRY(litryn_authored_result_node(b->request->authored, paragraph, &p));
        if (p.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        /* A row alone on its lines stands directly in the body; others in a paragraph. */
        const bool direct = p.kind != LITRYN_AUTHORED_PARAGRAPH;
        for (size_t k = 0; k < (direct ? 1 : p.child_count); ++k)
        {
            litryn_authored_handle child = paragraph;
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            if (!direct)
            {
                TRY(litryn_authored_result_child(b->request->authored, paragraph, k, &child));
            }
            bool blank = false;
            TRY(table_blank(b, child, &blank));
            if (blank)
            {
                continue;
            }
            litryn_authored_node_info c;
            TRY(litryn_authored_result_node(b->request->authored, child, &c));
            litryn_authored_construct_info construct = {0};
            if (c.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_CAPTION)
            {
                if (caption)
                {
                    return structure_error(b, child);
                }
                caption = true;
                caption_closed = table.rows != 0;
                continue;
            }
            if (construct.core_form != LITRYN_AUTHORED_CORE_ROW || caption_closed)
            {
                return structure_error(b, child);
            }
            litryn_table_part row = {.table = b->result->tables.length,
                                     .row = SIZE_MAX,
                                     .ordinal = table.rows,
                                     .min_height = zero};
            TRY(table_row_cells(b, child, &row));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            TRY(table_place_row(b, &table, &row, child));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
    }
    if (!table.rows)
    {
        return structure_error(b, node);
    }
    for (unsigned k = 0; k < 2; ++k)
    {
        const litryn_authored_handle h = values[k ? FOOTER_ROWS : HEADER_ROWS];
        if (litryn_authored_handle_is_valid(h))
        {
            TRY(table_integer(b, h, table.rows, k ? &table.footer_rows : &table.header_rows));
            if (table.header_rows + table.footer_rows > table.rows)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
    }
    if (litryn_authored_handle_is_valid(values[COLUMN_WIDTHS]))
    {
        litryn_authored_handle list;
        TRY(named_list(b, values[COLUMN_WIDTHS], &list));
        litryn_authored_node_info l;
        TRY(litryn_authored_result_node(b->request->authored, list, &l));
        bool library = false;
        if (l.kind == LITRYN_AUTHORED_SYMBOL && !own_issue(l))
        {
            TRY(library_widths(b, list, &table, &library));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        /* A library's list is read in its own bytes; the document's here, one width written
         * without brackets the list of it alone. */
        litryn_authored_list listed;
        TRY(litryn_authored_list_read(b->request->authored, list, &listed));
        if (!library && !listed.bare && own_issue(l))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, list,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (!library && listed.count != table.columns)
        {
            /* One width a column. */
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, list,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_table_width *widths = NULL;
        if (!library)
        {
            TRY(table_widths(b, &table, &widths));
        }
        for (size_t k = 0; !library && k < listed.count; ++k)
        {
            litryn_authored_handle item = litryn_authored_handle_null();
            TRY(litryn_authored_list_item(b->request->authored, &listed, k, &item));
            TRY(table_width(b, item, true, &widths[k]));
        }
    }
    /* Its own box: fill, the outer stroke and corner, its options over its style's. */
    if (litryn_authored_handle_is_valid(values[STYLE]))
    {
        out->own_style = values[STYLE];
    }
    out->table_kind = 1; /* Before its style's composition (scope_composition). */
    TRY(collect_for(b, "table", 0, "", node, out->own_style, &out->paragraph_defaults,
                    &out->paragraph_style, NULL));
    TRY(indent_after_of(b, node, "table", 0, "", out->own_style, NULL, out));
    const litryn_authored_handle own[3] = {values[FILL], values[STROKE], values[CORNER]};
    for (size_t k = 0; k < 3; ++k)
    {
        if (litryn_authored_handle_is_valid(own[k]))
        {
            out->box[k] = own[k];
            out->box_set |= 1u << k;
            out->box_library &= ~(1u << k);
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER);
    TRY(box_read(b, out, &table.box));
    out->box_set = 0;
    if (litryn_authored_handle_is_valid(values[ALTERNATE_FILL]))
    {
        /* Every other body row's fill: a fill as `fill` is read. */
        const litryn_authored_handle kept = out->box[LITRYN_PUBLISHING_BOX_FILL];
        const unsigned library = out->box_library;
        out->box[LITRYN_PUBLISHING_BOX_FILL] = values[ALTERNATE_FILL];
        out->box_set = 1u << LITRYN_PUBLISHING_BOX_FILL;
        out->box_library = 0;
        const litryn_result read = box_read(b, out, &table.alternate);
        out->box[LITRYN_PUBLISHING_BOX_FILL] = kept;
        out->box_library = library;
        out->box_set = 0;
        TRY(read);
        table.alternating = true;
    }
    b->header_style = values[HEADER_STYLE];
    b->header_style_id = "";
    return table_finish(b, &table, first_row, out);
}

/* Whether `for: \\cell` styles apply here: then a row's bare cells, written between `|` with no
 * \\cell, take them as a written cell does (LANGUAGE §8). */
static litryn_result cell_styled(builder *b, bool *out)
{
    *out = false;
    if (!b->request->publishing)
    {
        return LITRYN_OK;
    }
    size_t count = 0; /* Counted only. */
    TRY(litryn_publishing_for_styles(b->request->publishing, "cell", 0, "", NULL, 0, &count));
    *out = count != 0;
    return LITRYN_OK;
}

/* Row part `at`'s bare cells' box and inset: one record its bare cells share, read from the
 * `for: \\cell` styles alone (their text and paragraph properties are each bare paragraph's:
 * bare_cell). The row's own shape `out` and its candidates are left as they were. */
static litryn_result bare_cells(builder *b, size_t at, shape *out)
{
    TRY(cell_styled(b, &b->bare_styled));
    if (!b->bare_styled)
    {
        return LITRYN_OK;
    }
    const shape kept = *out;
    const size_t candidates = b->candidates.length;
    out->box_set = 0;
    out->box_library = 0;
    litryn_publishing_paragraph unused = {0};
    litryn_result r = collect_for_id(b, "cell", 0, "", litryn_authored_handle_null(),
                                     litryn_authored_handle_null(), NULL, &unused, NULL, NULL);
    const litryn_table_part *row = (const litryn_table_part *)b->result->table_parts.data + at;
    litryn_table_part cell = {.table = row->table, .row = at, .cell = true, .row_span = 1};
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    cell.inset = (out->box_set & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    if (r == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        r = box_read(b, out, &cell.box);
    }
    *out = kept;
    b->candidates.length = candidates;
    TRY(r);
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (b->result->table_parts.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT; /* A context holds 1 + a part's index in 32 bits. */
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->table_parts, &cell, 1));
    ((litryn_table_part *)b->result->table_parts.data)[at].bare = b->result->table_parts.length;
    return LITRYN_OK;
}

/* A paragraph standing directly in a row's body outside any \\cell, a bare cell's (LANGUAGE §8):
 * with `for: \\cell` styles, their text and paragraph properties over its row's, as a written
 * cell takes them; its box is its row's bare record (bare_cells). */
static litryn_result bare_cell(builder *b, litryn_authored_handle node, shape *out)
{
    if (!b->row || !b->bare_styled || b->parent >= b->result->store->contexts.length)
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *parent =
        (const litryn_typography_context *)b->result->store->contexts.data + b->parent;
    if (parent->identity.domain != LITRYN_FLOW_AUTHORED ||
        !litryn_authored_handle_equal(parent->owner, b->row_body))
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < out->info.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(b->request->authored, node, i, &child));
        litryn_authored_node_info c;
        TRY(litryn_authored_result_node(b->request->authored, child, &c));
        litryn_authored_construct_info construct = {0};
        if (c.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_CELL)
        {
            return LITRYN_OK; /* A written cell's paragraph: the cell takes them. */
        }
    }
    TRY(collect_for(b, "cell", 0, "", node, litryn_authored_handle_null(), &out->paragraph_defaults,
                    &out->paragraph_style, NULL));
    out->box_set = 0; /* Its row's bare record draws its box. */
    out->paragraph = out->container = true;
    return LITRYN_OK;
}

/* \\row(fill, stroke, min-height, style){cells}: its style, else for a header row the table's
 * `header-style`, gives its cells text and paragraph properties and the row its box. */
static litryn_result collect_row(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"fill", "stroke", "min-height", "style", NULL};
    litryn_authored_handle values[4];
    TRY(native_options(b, node, out, keys, values, true));
    if (b->table >= b->result->tables.length)
    {
        return structure_error(b, node);
    }
    const litryn_table *table = (const litryn_table *)b->result->tables.data + b->table;
    if (b->rows_seen >= table->rows)
    {
        return structure_error(b, node);
    }
    const size_t at = table->first_row + b->rows_seen++;
    litryn_table_part *row = (litryn_table_part *)b->result->table_parts.data + at;
    if (litryn_authored_handle_is_valid(values[2]))
    {
        TRY(box_length(b, values[2], false, &row->min_height));
    }
    out->own_style = litryn_authored_handle_is_valid(values[3]) ? values[3]
                     : row->header                              ? b->header_style
                                                                : litryn_authored_handle_null();
    TRY(collect_for(b, "row", 0, "", node, out->own_style, &out->paragraph_defaults,
                    &out->paragraph_style, NULL));
    for (size_t k = 0; k < 2; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            out->box[k] = values[k];
            out->box_set |= 1u << k;
            out->box_library &= ~(1u << k);
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE);
    litryn_paragraph_box box;
    TRY(box_read(b, out, &box));
    out->box_set = 0;
    row = (litryn_table_part *)b->result->table_parts.data + at;
    row->box = box;
    TRY(bare_cells(b, at, out));
    /* Its `|` separators, which count its cells as typography reaches them. */
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    litryn_vector_clear(&b->separators);
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &child));
        if (litryn_publishing_omits(b->request->publishing, child))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info c;
        TRY(litryn_authored_result_node(b->request->authored, child, &c));
        if (c.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            TRY(litryn_vector_append(&b->separators, &child, 1));
        }
    }
    b->row = at + 1;
    b->row_body = out->body;
    b->cell_ordinal = 0;
    out->style = out->paragraph = out->container = true;
    out->table_kind = 2;
    out->table_part = (uint32_t)(at + 1); /* Below UINT32_MAX: collect_table. */
    return LITRYN_OK;
}

/* \\cell(span, fill, stroke, corner, inset, vertical-align, style, row-span, rotation, and its
 * paragraphs' properties){blocks}. */
static litryn_result collect_cell(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"span",           "fill",  "stroke",   "corner",   "inset",
                                       "vertical-align", "style", "row-span", "rotation", NULL};
    litryn_authored_handle values[9];
    /* Its paragraphs' text, paragraph and composition properties among its own options, as an
     * item's (LANGUAGE §6 step 1); its box options are the cell's own box, never a paragraph
     * box (the box read below takes them and clears the shape's). */
    out->own_classes =
        OWN_TEXT | (1u << LITRYN_PROPERTY_PARAGRAPH) | (1u << LITRYN_PROPERTY_COMPOSITION);
    TRY(native_options(b, node, out, keys, values, true));
    unsigned char turn = 0;
    if (litryn_authored_handle_is_valid(values[8]))
    {
        /* `rotation: 0deg | 90deg | 180deg | 270deg` (LANGUAGE §8), counter-clockwise; any
         * other angle is refused where written. */
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, values[8], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_ANGLE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[8],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        const litryn_quantity_rational angle = q.value.as.angle;
        if (angle.denominator != 1 || (angle.negative && angle.numerator) || angle.numerator % 90 ||
            angle.numerator > 270)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[8],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        turn = (unsigned char)(angle.numerator / 90);
    }
    if (!b->row || b->row > b->result->table_parts.length)
    {
        return structure_error(b, node);
    }
    const litryn_table_part *row =
        (const litryn_table_part *)b->result->table_parts.data + b->row - 1;
    litryn_table_part cell = {.table = row->table,
                              .row = b->row - 1,
                              .ordinal = b->cell_ordinal,
                              .cell = true,
                              .row_span = 1,
                              .turn = turn};
    if (litryn_authored_handle_is_valid(values[7]))
    {
        /* Its rows from its own: within the table, and within its header, body or footer rows
         * (LANGUAGE §8: rows never split, so a group of rows spanned moves as one). */
        const litryn_table *table = (const litryn_table *)b->result->tables.data + row->table;
        unsigned rows = 1;
        TRY(table_integer(b, values[7], UINT_MAX, &rows));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        const unsigned at = row->ordinal, end = rows <= table->rows - at ? at + rows : 0;
        const unsigned body = table->header_rows, foot = table->rows - table->footer_rows;
        if (!rows || !end || (at < body && end > body) || (at < foot && end > foot))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[7],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        cell.row_span = rows;
    }
    if (litryn_authored_handle_is_valid(values[5]))
    {
        static const char *const aligns[] = {"top", "center", "bottom", NULL};
        TRY(table_word(b, values[5], aligns, &cell.vertical_align));
    }
    out->own_style = values[6];
    TRY(collect_for(b, "cell", 0, "", node, out->own_style, &out->paragraph_defaults,
                    &out->paragraph_style, NULL));
    for (size_t k = 0; k < 4; ++k)
    {
        if (litryn_authored_handle_is_valid(values[1 + k]))
        {
            out->box[k] = values[1 + k];
            out->box_set |= 1u << k;
            out->box_library &= ~(1u << k);
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    cell.inset = (out->box_set & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    TRY(box_read(b, out, &cell.box));
    out->box_set = 0;
    if (b->result->table_parts.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT; /* A context holds 1 + a part's index in 32 bits. */
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->table_parts, &cell, 1));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 3;
    out->table_part = (uint32_t)b->result->table_parts.length;
    return LITRYN_OK;
}

/* Generated tables (LANGUAGE §8, §9): doc.table, doc.row and doc.cell, read from their
 * Content's settings into the records an authored table's readers make, with the same defaults
 * and admission, so that both lay out, paint and tag alike. */

/* Whether generated Content holds no text: only spaces, tabs and line breaks, through sequences,
 * presentation and links, or an empty forwarded input. */
static litryn_result native_blank(builder *b, const litryn_content_value *value,
                                  litryn_content_handle node, bool *blank)
{
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, b->result->allocator, sizeof(node),
                           _Alignof(litryn_content_handle)));
    litryn_result status = litryn_vector_append(&stack, &node, 1);
    *blank = true;
    while (status == LITRYN_OK && *blank && stack.length)
    {
        const litryn_content_handle at =
            ((const litryn_content_handle *)stack.data)[--stack.length];
        litryn_content_node info;
        status = litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1);
        if (status == LITRYN_OK)
        {
            status = litryn_content_inspect(value, at, &info);
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        if (info.kind == LITRYN_CONTENT_TEXT)
        {
            const unsigned char *bytes;
            size_t length;
            status = litryn_content_bytes(value, at, &bytes, &length);
            for (size_t i = 0; status == LITRYN_OK && i < length && *blank; ++i)
            {
                *blank =
                    bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\n' || bytes[i] == '\r';
            }
        }
        else if (info.kind == LITRYN_CONTENT_AUTHORED)
        {
            litryn_authored_node_info content;
            status = b->request->authored
                         ? litryn_authored_result_node(b->request->authored, info.reference.content,
                                                       &content)
                         : LITRYN_ERROR_INVALID_ARGUMENT;
            *blank = status == LITRYN_OK && content.child_count == 0;
        }
        else if (info.kind == LITRYN_CONTENT_SEQUENCE || info.kind == LITRYN_CONTENT_STRONG ||
                 info.kind == LITRYN_CONTENT_EMPHASIS || info.kind == LITRYN_CONTENT_STRIKE ||
                 info.kind == LITRYN_CONTENT_STYLE || info.kind == LITRYN_CONTENT_LINK ||
                 info.kind == LITRYN_CONTENT_FORWARD || info.kind == LITRYN_CONTENT_CELL ||
                 info.kind == LITRYN_CONTENT_NOBREAK)
        {
            for (size_t i = 0; status == LITRYN_OK && i < info.child_count; ++i)
            {
                litryn_content_handle child;
                status = litryn_content_child(value, at, i, &child);
                if (status == LITRYN_OK)
                {
                    status = litryn_vector_append(&stack, &child, 1);
                }
            }
        }
        else
        {
            *blank = false;
        }
    }
    litryn_vector_destroy(&stack);
    return status;
}

litryn_result litryn_typography_build_cell(builder *b, const litryn_content_value *value,
                                           litryn_content_handle node, size_t edge, bool *blank)
{
    b->cell_ordinal = edge < UINT_MAX ? (unsigned)edge : UINT_MAX;
    litryn_vector_clear(&b->separators);
    TRY(native_blank(b, value, node, blank));
    b->cell_blank = *blank;
    return LITRYN_OK;
}

/* A table's `width` or a column's: a positive length, a percentage, or a column's `fr` share. */
static litryn_result native_width(builder *b, const litryn_content_setting *s, bool column,
                                  litryn_table_width *out)
{
    if (s->kind == LITRYN_CONTENT_SETTING_FR)
    {
        if (!column)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        out->kind = 2;
        out->share = s->quantity.as.scalar;
        return LITRYN_OK;
    }
    if (s->kind == LITRYN_CONTENT_SETTING_QUANTITY && s->quantity.kind == LITRYN_QUANTITY_RATIO)
    {
        const litryn_quantity_rational r = s->quantity.as.ratio;
        if (r.negative || !r.numerator || r.numerator > r.denominator)
        {
            /* Past 100% or not above zero: a length's reading refuses it, as in source. */
            return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
        out->kind = 1;
        out->share = r;
        return LITRYN_OK;
    }
    out->kind = 0;
    return native_length(b, s, true, &out->length);
}

/* A row's cells: each value of its body one cell, a doc.cell with its spans, any other a bare cell
 * of span 1, empty when it holds no text. */
static litryn_result native_row_cells(builder *b, const litryn_content_value *value,
                                      litryn_content_handle row, litryn_table_part *out)
{
    litryn_content_node info;
    TRY(litryn_content_inspect(value, row, &info));
    out->cells = 0;
    out->first_cell = b->result->table_cells.length;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_handle cell;
        litryn_content_node c;
        TRY(litryn_content_child(value, row, i, &cell));
        TRY(litryn_content_inspect(value, cell, &c));
        unsigned span = 1, row_span = 1;
        if (c.kind == LITRYN_CONTENT_CELL)
        {
            const native_option o = {value, cell};
            litryn_content_setting s;
            if (native_find(&o, "span", &s))
            {
                TRY(native_integer(b, &s, UINT_MAX, &span));
            }
            if (native_find(&o, "row-span", &s))
            {
                TRY(native_integer(b, &s, UINT_MAX, &row_span));
            }
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            if (!span || !row_span)
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
        }
        bool blank = false;
        if (c.kind != LITRYN_CONTENT_CELL)
        {
            TRY(native_blank(b, value, cell, &blank));
        }
        TRY(row_cell(b, out, span, row_span, blank, litryn_authored_handle_null()));
    }
    return LITRYN_OK;
}

/* A setting's name, held whole in the builder's names, or a refusal when it is not a name. */
static litryn_result native_name(builder *b, const litryn_content_setting *s, const char **out)
{
    if (s->kind != LITRYN_CONTENT_SETTING_SYMBOL)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    return litryn_held_text_hold(&b->names, s->text, s->text_length, out);
}

/* Which of a box's own options (by `keys`) a generated element writes. */
static litryn_result native_box_set(builder *b, const native_option *o, native_box *box)
{
    box->option = o;
    box->set = 0;
    for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
    {
        size_t below = 0;
        bool whole = false;
        if (box->keys[k])
        {
            TRY(native_below(b, o, box->keys[k], &below, &whole));
        }
        box->set |= below || whole ? 1u << k : 0u;
    }
    return LITRYN_OK;
}

static litryn_result generated_nudge(builder *b, const litryn_content_value *value,
                                     litryn_content_handle node, shape *out);

/* doc.table (collect_table). */
static litryn_result native_table(builder *b, const litryn_content_value *value,
                                  litryn_content_handle node, litryn_content_node info, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    if (native_find(&o, "anchor", &s))
    {
        /* `above`, a table's own place (LANGUAGE §5); the others are refused, unplaced. */
        static const char *const anchors[] = {"above",   "inline", "top",  "bottom",
                                              "outside", "inside", "free", NULL};
        unsigned char anchor = 0;
        TRY(native_choice(b, &s, anchors, &anchor));
        if (anchor)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED);
        }
    }
    if (!b->request->publishing)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_table table = {.width_share = {1, 1, false},
                          .width = zero,
                          .cell_inset = {zero, zero, zero, zero},
                          .align = 1}; /* Centred in its column, as a figure and an equation. */
    table.cell_inset[0] = table.cell_inset[2] =
        (litryn_quantity_length){.absolute = {1, 36, false}, .em = {0, 1, false}};
    table.cell_inset[1] = table.cell_inset[3] =
        (litryn_quantity_length){.absolute = {1, 18, false}, .em = {0, 1, false}};
    /* Its nudge, as \\table's. */
    TRY(generated_nudge(b, value, node, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    table.nudged = out->object_nudged;
    table.nudge[0] = out->object_nudge[0];
    table.nudge[1] = out->object_nudge[1];
    out->object_nudged = false;
    if (native_find(&o, "width", &s))
    {
        litryn_table_width w = {0};
        TRY(native_width(b, &s, false, &w));
        table.width_kind = w.kind == 1 ? 2 : 1;
        table.width = w.length;
        table.width_share = w.share;
    }
    size_t below = 0;
    bool whole = false;
    TRY(native_below(b, &o, "cell-inset", &below, &whole));
    if (below || whole)
    {
        static const char *const sides[4] = {"top", "right", "bottom", "left"};
        TRY(native_parts(b, &o, "cell-inset", sides, table.cell_inset));
    }
    if (native_find(&o, "align", &s))
    {
        static const char *const aligns[] = {"start", "center", "end", NULL};
        TRY(native_choice(b, &s, aligns, &table.align));
    }
    if (native_find(&o, "span", &s))
    {
        if (native_word(&s, "all"))
        {
            table.span = LITRYN_PUBLISHING_SPAN_ALL;
        }
        else
        {
            unsigned n = 0;
            TRY(native_integer(b, &s, LITRYN_PUBLISHING_COLUMNS_MAX, &n));
            if (n < 2)
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            table.span = n;
        }
    }
    static const char *const rules[2] = {"row-rule", "column-rule"};
    for (size_t k = 0; k < 2; ++k)
    {
        TRY(native_below(b, &o, rules[k], &below, &whole));
        if (below || whole)
        {
            litryn_publishing_graphic one = {
                .id = "",
                .page_id = "",
                .shape = SIZE_MAX,
                .kind = LITRYN_PUBLISHING_RECTANGLE,
                .lengths = {
                    [4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                           .em = {0, 1, false}}}};
            litryn_publishing_parts parts = {0};
            TRY(native_line(b, &o, rules[k], &one, &parts));
            litryn_publishing_stroke_edge *edge = &table.rules[k];
            *edge = (litryn_publishing_stroke_edge){.line = parts.line.line};
            edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
            edge->line.rgb =
                (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
            edge->line.ink = one.stroke_ink;
            edge->line.gradient = parts.gradients.stroke;
            edge->line.width = one.lengths[4];
            *(k ? &table.column_rule : &table.row_rule) = edge->line.painted;
        }
    }
    const char *header_style = "";
    if (native_find(&o, "header-style", &s))
    {
        TRY(native_name(b, &s, &header_style));
    }
    /* Its rows, each one's cells; admission put a caption only first or last. */
    const size_t first_row = b->result->table_parts.length;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_handle child;
        litryn_content_node c;
        TRY(litryn_content_child(value, node, i, &child));
        TRY(litryn_content_inspect(value, child, &c));
        if (c.kind != LITRYN_CONTENT_ROW)
        {
            continue;
        }
        litryn_table_part row = {.table = b->result->tables.length,
                                 .row = SIZE_MAX,
                                 .ordinal = table.rows,
                                 .min_height = zero};
        TRY(native_row_cells(b, value, child, &row));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(table_place_row(b, &table, &row, litryn_authored_handle_null()));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (!table.rows)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    static const char *const counts[2] = {"header-rows", "footer-rows"};
    for (unsigned k = 0; k < 2; ++k)
    {
        if (native_find(&o, counts[k], &s))
        {
            TRY(native_integer(b, &s, table.rows, k ? &table.footer_rows : &table.header_rows));
            if (table.header_rows + table.footer_rows > table.rows)
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
        }
    }
    TRY(native_below(b, &o, "column-widths", &below, &whole));
    if (below)
    {
        if (below != table.columns)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE); /* One a column. */
        }
        litryn_table_width *widths = NULL;
        TRY(table_widths(b, &table, &widths));
        for (unsigned k = 0; k < table.columns; ++k)
        {
            char key[LITRYN_CONTENT_SETTING_KEY_BYTES];
            (void)snprintf(key, sizeof(key), "column-widths.%u", k + 1);
            if (!native_find(&o, key, &s))
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            TRY(native_width(b, &s, true, &widths[k]));
        }
    }
    const char *style = "";
    if (native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, &style));
    }
    out->table_kind = 1; /* Before its style's composition (scope_composition). */
    TRY(collect_for_id(b, "table", 0, "", litryn_authored_handle_null(),
                       litryn_authored_handle_null(), style, &out->paragraph_defaults,
                       &out->paragraph_style, NULL));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER);
    native_box own = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill",
                               [LITRYN_PUBLISHING_BOX_STROKE] = "stroke",
                               [LITRYN_PUBLISHING_BOX_CORNER] = "corner"}};
    TRY(native_box_set(b, &o, &own));
    TRY(box_read_with(b, out, &own, &table.box));
    out->box_set = 0;
    if (native_find(&o, "alternate-fill", &s))
    {
        /* Every other body row's fill, read as `fill` is. */
        native_box alternate = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "alternate-fill"}};
        TRY(native_box_set(b, &o, &alternate));
        TRY(box_read_with(b, out, &alternate, &table.alternate));
        table.alternating = true;
    }
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_TABLE;
    if (native_find(&o, "id", &s))
    {
        TRY(litryn_held_text_hold(&b->names, s.text, s.text_length, &out->semantic_label));
    }
    b->header_style = litryn_authored_handle_null();
    b->header_style_id = header_style;
    return table_finish(b, &table, first_row, out);
}

/* doc.row (collect_row): its style, else for a header row the table's `header-style`. */
static litryn_result native_row(builder *b, const litryn_content_value *value,
                                litryn_content_handle node, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    if (b->table >= b->result->tables.length)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    const litryn_table *table = (const litryn_table *)b->result->tables.data + b->table;
    if (b->rows_seen >= table->rows)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    const size_t at = table->first_row + b->rows_seen++;
    litryn_table_part *row = (litryn_table_part *)b->result->table_parts.data + at;
    if (native_find(&o, "min-height", &s))
    {
        TRY(native_length(b, &s, false, &row->min_height));
    }
    const char *style = "";
    if (native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, &style));
    }
    else if (row->header)
    {
        style = b->header_style_id ? b->header_style_id : "";
    }
    TRY(collect_for_id(b, "row", 0, "", litryn_authored_handle_null(),
                       litryn_authored_handle_null(), style, &out->paragraph_defaults,
                       &out->paragraph_style, NULL));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE);
    native_box own = {
        .keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill", [LITRYN_PUBLISHING_BOX_STROKE] = "stroke"}};
    TRY(native_box_set(b, &o, &own));
    litryn_paragraph_box box;
    TRY(box_read_with(b, out, &own, &box));
    out->box_set = 0;
    row = (litryn_table_part *)b->result->table_parts.data + at;
    row->box = box;
    /* Its bare cells, those a script gives no doc.cell, share one record as a source row's. */
    TRY(bare_cells(b, at, out));
    litryn_vector_clear(&b->separators);
    b->row = at + 1;
    b->row_body = litryn_authored_handle_null();
    b->cell_ordinal = 0;
    out->style = out->paragraph = out->container = true;
    out->table_kind = 2;
    out->table_part = (uint32_t)(at + 1);
    return LITRYN_OK;
}

/* doc.cell (collect_cell): `rotation` is a Lua number of degrees, as Lua has no angle unit. */
static litryn_result native_cell(builder *b, const litryn_content_value *value,
                                 litryn_content_handle node, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    unsigned char turn = 0;
    if (native_find(&o, "rotation", &s))
    {
        /* Lua has no angle unit: a generated cell's plain number is its turn in degrees. */
        if (s.quantity.kind != LITRYN_QUANTITY_ANGLE && s.quantity.kind != LITRYN_QUANTITY_SCALAR)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
        const litryn_quantity_rational angle =
            s.quantity.kind == LITRYN_QUANTITY_ANGLE ? s.quantity.as.angle : s.quantity.as.scalar;
        if (angle.denominator != 1 || (angle.negative && angle.numerator) || angle.numerator % 90 ||
            angle.numerator > 270)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        turn = (unsigned char)(angle.numerator / 90);
    }
    if (!b->row || b->row > b->result->table_parts.length)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    const litryn_table_part *row =
        (const litryn_table_part *)b->result->table_parts.data + b->row - 1;
    litryn_table_part cell = {.table = row->table,
                              .row = b->row - 1,
                              .ordinal = b->cell_ordinal,
                              .cell = true,
                              .row_span = 1,
                              .turn = turn};
    if (native_find(&o, "row-span", &s))
    {
        const litryn_table *table = (const litryn_table *)b->result->tables.data + row->table;
        unsigned rows = 1;
        TRY(native_integer(b, &s, UINT_MAX, &rows));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        const unsigned at = row->ordinal, end = rows <= table->rows - at ? at + rows : 0;
        const unsigned body = table->header_rows, foot = table->rows - table->footer_rows;
        if (!rows || !end || (at < body && end > body) || (at < foot && end > foot))
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        cell.row_span = rows;
    }
    if (native_find(&o, "vertical-align", &s))
    {
        static const char *const aligns[] = {"top", "center", "bottom", NULL};
        TRY(native_choice(b, &s, aligns, &cell.vertical_align));
    }
    const char *style = "";
    if (native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, &style));
    }
    TRY(collect_for_id(b, "cell", 0, "", litryn_authored_handle_null(),
                       litryn_authored_handle_null(), style, &out->paragraph_defaults,
                       &out->paragraph_style, NULL));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    native_box own = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill",
                               [LITRYN_PUBLISHING_BOX_STROKE] = "stroke",
                               [LITRYN_PUBLISHING_BOX_CORNER] = "corner",
                               [LITRYN_PUBLISHING_BOX_INSET] = "inset"}};
    TRY(native_box_set(b, &o, &own));
    cell.inset = ((out->box_set | own.set) & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    TRY(box_read_with(b, out, &own, &cell.box));
    out->box_set = 0;
    if (b->result->table_parts.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->table_parts, &cell, 1));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 3;
    out->table_part = (uint32_t)b->result->table_parts.length;
    return LITRYN_OK;
}

/* Whether body is the Content of one literal group: no child (empty group) or
 * one Text whose fragments are all verbatim payload. */
static litryn_result literal_body(builder *b, litryn_authored_handle body, bool *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    *out = false;
    if (info.kind != LITRYN_AUTHORED_CONTENT || info.entry_count != 0 ||
        info.reference_count != 0 || own_issue(info) || info.child_count > 1)
    {
        return LITRYN_OK;
    }
    if (info.child_count == 0)
    {
        *out = true;
        return LITRYN_OK;
    }
    litryn_authored_handle text;
    litryn_authored_node_info text_info;
    TRY(litryn_authored_result_child(b->request->authored, body, 0, &text));
    TRY(litryn_authored_result_node(b->request->authored, text, &text_info));
    if (text_info.kind != LITRYN_AUTHORED_TEXT || own_issue(text_info))
    {
        return LITRYN_OK;
    }
    size_t count;
    TRY(litryn_authored_result_text_fragment_count(b->request->authored, text, &count));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_text_fragment fragment;
        TRY(litryn_authored_result_text_fragment(b->request->authored, text, i, &fragment));
        if (fragment.kind != LITRYN_AUTHORED_TEXT_VERBATIM)
        {
            return LITRYN_OK;
        }
    }
    *out = true;
    return LITRYN_OK;
}

/* \verb[[...]] and \verbatim[[...]]: their own style and text properties, and exactly one
 * literal-group input. Verb takes the declared `verb` text style; verbatim is a paragraph
 * scope taking the declared `verbatim` paragraph style, and is never justified,
 * hyphenated, expanded, tracked or protruded. */
static litryn_result literal_scope(builder *b, litryn_authored_handle node, bool listing,
                                   shape *out);

static litryn_result collect_literal_command(builder *b, litryn_authored_handle node, shape *out,
                                             bool listing)
{
    char spelling[16] = {0};
    bool fits = false;
    TRY(name(b, node, spelling, sizeof(spelling), &fits));
    if (!fits || strcmp(spelling, listing ? "verbatim" : "verb") != 0)
    {
        return structure_error(b, node);
    }
    /* Its options are its own style and text properties; the body is one literal group. */
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_TEXT;
    out->takes_indent_after = listing;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    bool literal = false;
    if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
    {
        TRY(literal_body(b, out->body, &literal));
    }
    if (!literal)
    {
        return structure_error(b, out->body_entry == LITRYN_TYPOGRAPHY_NONE ? node : out->body);
    }
    return literal_scope(b, node, listing, out);
}

/* Verb's or verbatim's shape, for its source form (`node`) or doc.verb and doc.verbatim (a null
 * `node`, no own style): the `verb` text style, or the `verbatim` paragraph scope. */
static litryn_result literal_scope(builder *b, litryn_authored_handle node, bool listing,
                                   shape *out)
{
    out->style = true;
    out->literal = listing ? LITRYN_TYPOGRAPHY_LITERAL_LISTING : LITRYN_TYPOGRAPHY_LITERAL_CODE;
    if (!listing)
    {
        return collect_for(b, "verb", 0, "", node, out->own_style, NULL, NULL, NULL);
    }
    out->paragraph = true;
    TRY(collect_for(b, "verbatim", 0, "", node, out->own_style, &out->paragraph_defaults,
                    &out->paragraph_style, NULL));
    TRY(indent_after_of(b, node, "verbatim", 0, "", out->own_style, NULL, out));
    const bool declared = out->paragraph_style && out->paragraph_style[0];
    const char *id = out->paragraph_style;
    if (b->request->publishing)
    {
        litryn_composition_resolution resolved;
        TRY(scope_composition(b, declared ? id : NULL, litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->paragraph_composition = resolved.spec;
        out->paragraph_composition.present = out->paragraph_composition.optimized = true;
        out->paragraph_composition.justify = out->paragraph_composition.hyphenation = false;
        out->paragraph_composition.placement = LITRYN_COMPOSITION_PLACE_START;
        out->paragraph_composition.protrusion = false;
        litryn_composition_settle(&out->paragraph_composition);
    }
    return LITRYN_OK;
}

static litryn_result equation_paragraph(builder *b, litryn_authored_handle node, const char *own_id,
                                        shape *out);

/* An \\equation (LANGUAGE §3, §12): its id, style, numbering and start (the semantic index's),
 * and one literal body, its notation. A paragraph scope of its own, set as TeX displays: its maths
 * centred on a stop at half the measure, its number, if numbered, ending at the measure, neither
 * justified nor hyphenated, with no first-line indent. */
static litryn_result collect_equation(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"id",    "style", "numbering",   "start", "anchor",
                                       "align", "span",  "label-style", NULL};
    litryn_authored_handle values[8];
    out->takes_indent_after = true;
    TRY(native_options(b, node, out, keys, values, true));
    for (size_t k = 2; k < 4 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(counter_value(b, values[k], k == 3));
        }
    }
    unsigned char anchor = 0;
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[4]))
    {
        /* `above`, where it is written, as a table's (LANGUAGE §8 "Numbered elements"). */
        TRY(anchor_word(b, values[4], 1u << ANCHOR_ABOVE, &anchor));
    }
    unsigned char align = 1; /* Centred, as TeX displays it. */
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[5]))
    {
        static const char *const aligns[] = {"start", "center", "end", NULL};
        TRY(table_word(b, values[5], aligns, &align));
    }
    unsigned span = 0;
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[6]))
    {
        TRY(span_value(b, values[6], &span));
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[1];
    bool literal = false;
    if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
    {
        TRY(literal_body(b, out->body, &literal));
    }
    if (!literal)
    {
        return structure_error(b, out->body_entry == LITRYN_TYPOGRAPHY_NONE ? node : out->body);
    }
    /* A heading's, a caption's or a prose script's text does not hold an equation yet (its title
     * or script is inline text): refused where it is written. A note's, a list item's and a
     * quote's take it as a block of their own. */
    for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c =
            &((const litryn_typography_context *)b->result->store->contexts.data)[at];
        litryn_authored_construct_info scope = {0};
        litryn_authored_node_info scope_node = {0};
        if (litryn_authored_handle_is_valid(c->owner))
        {
            TRY(litryn_authored_result_node(b->request->authored, c->owner, &scope_node));
        }
        if (scope_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, c->owner, &scope));
        }
        if (c->values->position != LITRYN_TYPOGRAPHY_POSITION_NORMAL ||
            scope.core_form == LITRYN_AUTHORED_CORE_HEADING ||
            scope.core_form == LITRYN_AUTHORED_CORE_CAPTION)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_MATH_SITE, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        at = c->parent;
    }
    TRY(equation_paragraph(b, node, NULL, out));
    bool numbered = false;
    if (b->request->publishing)
    {
        const litryn_semantic_entry *entry = litryn_semantic_find_node(index_of(b), node);
        if (entry && entry->number[0])
        {
            numbered = true;
            TRY(generated_text(b, out, entry->number, ""));
            TRY(label_style(b, node, values[1], values[7], (counted_kind){"equation", 0, ""}, out));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
    }
    litryn_publishing_paragraph *p = &out->paragraph_defaults;
    if (align != 1)
    {
        /* Its maths at the measure's start or end; the end holds a number, so a numbered
         * equation stands at the start or centred (3345). */
        if (align == 2 && numbered)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_EQUATION_END, values[5],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (align == 0)
        {
            /* No tab before the maths: the one stop is its number's, at the end. */
            out->equation_start = true;
            p->tab_stops = LITRYN_TAB_LIST_LINE_END;
        }
        else
        {
            p->tab_stops = LITRYN_TAB_LIST_EQUATION_END;
        }
    }
    if (span)
    {
        p->span = span;
        p->specified |= 1u << LITRYN_PUBLISHING_SPAN;
    }
    return LITRYN_OK;
}

/* An equation's paragraph scope, authored (`node`, its own `style:` in out->own_style) or
 * generated (`own_id`, its `style` setting's name): its `for: \\equation` styles, and the TeX
 * display's centred stop, end stop, no indent, justification or hyphenation. */
static litryn_result equation_paragraph(builder *b, litryn_authored_handle node, const char *own_id,
                                        shape *out)
{
    out->style = out->paragraph = out->equation = out->leaf = true;
    TRY(collect_for_id(b, "equation", 0, "", node, out->own_style, own_id, &out->paragraph_defaults,
                       &out->paragraph_style, NULL));
    TRY(indent_after_of(b, node, "equation", 0, "", out->own_style, own_id, out));
    litryn_publishing_paragraph *p = &out->paragraph_defaults;
    p->specified |= 1u << LITRYN_PUBLISHING_TAB_STOPS | 1u << LITRYN_PUBLISHING_FIRST_INDENT;
    p->first_indent = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    /* An end stop's length is a share of the measure: half of it for the maths (tab_stop.h). */
    p->tab_stops = LITRYN_TAB_LIST_EQUATION;
    if (b->request->publishing)
    {
        litryn_composition_resolution resolved;
        TRY(scope_composition(
            b, out->paragraph_style && out->paragraph_style[0] ? out->paragraph_style : NULL,
            litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->paragraph_composition = resolved.spec;
        out->paragraph_composition.present = out->paragraph_composition.optimized = true;
        out->paragraph_composition.justify = out->paragraph_composition.hyphenation = false;
        out->paragraph_composition.placement = LITRYN_COMPOSITION_PLACE_START;
        out->paragraph_composition.protrusion = false;
        litryn_composition_settle(&out->paragraph_composition);
    }
    return LITRYN_OK;
}

/* An anchored object (LANGUAGE §5): a \\group placed as a figure's picture is, a bare \\image or
 * an artwork's use, at its written or natural size, by its anchor: on its own lines (`above`), at
 * its column's top or bottom, in a margin, or in its line (no anchor, or `inline`); a drawn shape
 * or a visual command's call likewise, at its natural size. */
static litryn_result anchored_object(builder *b, litryn_authored_handle node, bool placed_use,
                                     shape *out)
{
    char spelling[8] = {0};
    bool fits = placed_use;
    bool drawn = false;
    if (!placed_use)
    {
        TRY(name(b, node, spelling, sizeof(spelling), &fits));
        TRY(drawn_shape(b, node, &drawn));
    }
    if (!drawn &&
        (!fits || (!placed_use && strcmp(spelling, "group") && strcmp(spelling, "image"))))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_SIZE, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    TRY(collect_figure_visual(b, node, out, true));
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
    TRY(collect_for(b, command, 0, "", node, litryn_authored_handle_null(), NULL, NULL, NULL));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED || sets(b, p))
    {
        return LITRYN_OK;
    }
    return append_candidate(b, p, k, node, node);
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
            return collect_heading(b, node, out);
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
                return generated_text(b, out, given, "");
            }
            bool shown = false;
            TRY(collect_shared_text(b, node, &construct, out, &shown));
            if (shown)
            {
                return LITRYN_OK;
            }
            /* A use of an artwork written directly in a figure's body is its picture, which the
             * figure reads; anywhere else in text it is an object in its line (below). */
            TRY(artwork_use(b, node, &placed_use));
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
            return anchored_object(b, node, placed_use, out);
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
                       ? collect_note(b, node, out)
                       : collect_endnotes(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_CONTENTS)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return collect_contents(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_BREAK)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return collect_break(b, node, out);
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
            return construct.core_form == LITRYN_AUTHORED_CORE_TABLE ? collect_table(b, node, out)
                   : construct.core_form == LITRYN_AUTHORED_CORE_ROW ? collect_row(b, node, out)
                                                                     : collect_cell(b, node, out);
        }
        if ((construct.core_form >= LITRYN_AUTHORED_CORE_LINK &&
             construct.core_form <= LITRYN_AUTHORED_CORE_CAPTION) ||
            construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            switch (construct.core_form)
            {
                case LITRYN_AUTHORED_CORE_LINK:
                    return collect_link(b, node, out);
                case LITRYN_AUTHORED_CORE_REF:
                    return reference_shape(b, node, out);
                case LITRYN_AUTHORED_CORE_PAGE_NUMBER:
                    return collect_page_number(b, node, false, out);
                case LITRYN_AUTHORED_CORE_PAGE_COUNT:
                    return collect_page_number(b, node, true, out);
                case LITRYN_AUTHORED_CORE_LIST:
                    return collect_list(b, node, out);
                case LITRYN_AUTHORED_CORE_ITEM:
                    return collect_item(b, node, out);
                case LITRYN_AUTHORED_CORE_FIGURE:
                    return collect_figure(b, node, out);
                default:
                    return collect_caption(b, node, out);
            }
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_EQUATION && construct.complete &&
            info.child_count == 0 && info.reference_count == 0 && !own_issue(info))
        {
            return collect_equation(b, node, out);
        }
        if ((construct.core_form == LITRYN_AUTHORED_CORE_CODE ||
             construct.core_form == LITRYN_AUTHORED_CORE_LISTING) &&
            construct.complete && info.child_count == 0 && info.reference_count == 0 &&
            !own_issue(info))
        {
            return collect_literal_command(b, node, out,
                                           construct.core_form == LITRYN_AUTHORED_CORE_LISTING);
        }
        const bool block = construct.core_form == LITRYN_AUTHORED_CORE_BLOCK;
        if ((construct.core_form != LITRYN_AUTHORED_CORE_STYLE && !block) || !construct.complete ||
            info.child_count != 0 || info.reference_count != 0)
        {
            return structure_error(b, node);
        }
        char spelling[16] = {0};
        bool fits = false;
        TRY(name(b, node, spelling, sizeof(spelling), &fits));
        if (fits && !block && !strcmp(spelling, "color"))
        {
            return collect_color(b, node, out);
        }
        if (fits && !block && !strcmp(spelling, "nobreak"))
        {
            return collect_nobreak(b, node, out);
        }
        if (fits && block && !strcmp(spelling, "quote"))
        {
            return collect_quote(b, node, out);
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
                TRY(collect_named(b, entry.target, out->paragraph ? &out->paragraph_defaults : NULL,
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
            TRY(name(b, entry.target, key, sizeof(key), &key_fits));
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
                out->box[k] = value.target;
                out->box_set |= 1u << k;
                out->box_library &= ~(1u << k);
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
                TRY(collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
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
                paragraph_field(&out->paragraph_defaults, &written, field);
            }
        }
        if (litryn_authored_handle_is_valid(out->local_composition))
        {
            if (!b->request->publishing)
            {
                return structure_error(b, node);
            }
            litryn_composition_resolution resolved;
            TRY(scope_composition(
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
            TRY(indent_after_value(b, node));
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
            return bare_cell(b, node, out);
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
            return append_candidate(b, LITRYN_TYPOGRAPHY_TEXT_DECORATION,
                                    LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION, node, node);
        case LITRYN_AUTHORED_UNDERLINE:
            return append_candidate(b, LITRYN_TYPOGRAPHY_UNDERLINE_LINE,
                                    LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION, node, node);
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
            TRY(evaluate_named(b, set, &q));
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
        TRY(name(b, item.value, word, sizeof(word), &fits));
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
    values->features =
        pool->length > start
            ? (litryn_typography_text){.offset = start, .length = pool->length - start}
            : (litryn_typography_text){0};
    return LITRYN_OK;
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
    *out = (litryn_typography_text){.offset = start, .length = length};
    return LITRYN_OK;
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
    TRY(copy_origin(b, origin, (unsigned char *)b->result->store->text.data + start));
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
    TRY(evaluate_named(b, item.value, &evaluated));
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
    TRY(evaluate_named(b, item.value, &q));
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
    TRY(evaluate_named(b, item.value, &q));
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
                                 &b->result->store->stop_lists, &read, &col));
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
    const litryn_gradient *kept = b->result->gradients.data;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, b->result->gradients.length + 1));
    while (at < b->result->gradients.length && !litryn_gradient_equal(&kept[at], read))
    {
        ++at;
    }
    if (at == b->result->gradients.length)
    {
        if (at >= UINT32_MAX - 1)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
        TRY(litryn_vector_append(&b->result->gradients, read, 1));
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
    first_stop(&b->result->store->stop_lists, read, &rgb, &context->values.ink);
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
    TRY(copy_stops(b, view.stops, g, &stops));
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
    return hold_stops(b, &stops, g, status);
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
        const litryn_publishing_value *v = graph_value(&view, name, strlen(name));
        if (v && v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT)
        {
            /* `color = 'tide'`, a gradient, held in the store's lists. */
            litryn_gradient held = v->gradient;
            TRY(litryn_stop_table_translate_gradient(&b->result->store->stop_lists, view.stops,
                                                     held.stops, &held.stops));
            return keep_gradient(b, &held, context);
        }
        if (!v || v->kind != LITRYN_PUBLISHING_VALUE_COLOR)
        {
            return refuse(b,
                          v ? LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR
                            : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                          item.value, item.property);
        }
        rgb = v->rgb;
        ink = v->ink;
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
    const litryn_publishing_value *v = graph_value(&view, name, strlen(name));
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
        TRY(whole(b, item.value, &origin));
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
            context->values.features =
                length ? (litryn_typography_text){.offset = start, .length = length}
                       : (litryn_typography_text){0};
            return LITRYN_OK;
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
                        &b->result->store->stop_lists, litryn_publishing_stop_lists(library.graph),
                        line.dash, &line.dash));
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
                TRY(name(b, item.value, word, sizeof(word), &fits));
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
            TRY(evaluate_named(b, item.value, &q));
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
                TRY(name(b, item.value, word, sizeof(word), &fits));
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
    PLAIN_GAP(p, out, hyphenate_capitals_whole, hyphenate_zone);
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
    if (!store->properties.distinct && b->last_properties &&
        !memcmp(b->last_properties, context->properties, store->properties.size))
    {
        properties = b->last_properties;
        pool_hold(properties);
    }
    else
    {
        TRY(pool_intern(&store->properties, context->properties, &properties));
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
    if (!store->values.distinct && parent && parent->values &&
        !memcmp(parent->values, &plain, store->values.size))
    {
        values = parent->values;
        pool_hold(values);
    }
    else
    {
        TRY(pool_intern(&store->values, &plain, &values));
    }
    context->head.values = values;
    if (store->paragraphs.distinct && context->head.paragraph_defaults)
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
    TRY(pool_intern(&store->values, &plain, &made));
    litryn_typography_context *c = &((litryn_typography_context *)store->contexts.data)[at];
    pool_release(&store->values, c->values);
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
    pool_release(&store->paragraphs, c->paragraph_defaults);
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
        paragraph_field(into, from, field);
        into->specified |= bit;
    }
}

/* A table's start and end indents (LANGUAGE §6 step 4), its own or inherited, each `em` of the
 * table's font size: the table stands in the measure they leave, and its rows and cells take none
 * of them (finish_context). */
static litryn_result table_indents(builder *b, litryn_authored_handle node, size_t at)
{
    const litryn_typography_context *context =
        &((const litryn_typography_context *)b->result->store->contexts.data)[at];
    const litryn_publishing_paragraph *d = context->paragraph_defaults;
    litryn_table *table = (litryn_table *)b->result->tables.data + b->table;
    const unsigned fields[2] = {LITRYN_PUBLISHING_START_INDENT, LITRYN_PUBLISHING_END_INDENT};
    const litryn_quantity_length values[2] = {d->start_indent, d->end_indent};
    for (size_t k = 0; k < 2; ++k)
    {
        table->indent[k] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        if (!(d->specified & (1u << fields[k])))
        {
            continue;
        }
        litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
        TRY(litryn_quantity_resolve_em(values[k], context->values->font_size, &outcome,
                                       &table->indent[k]));
        if (outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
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
        if (parent_context.list_item)
        {
            /* The enclosing item's indent, its em of the item's own font size (LANGUAGE §6). */
            litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
            litryn_quantity_length enclosing = {0};
            TRY(litryn_quantity_resolve_em(parent_context.paragraph_defaults->start_indent,
                                           parent_context.values->font_size, &outcome, &enclosing));
            if (outcome != LITRYN_QUANTITY_EVALUATED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, node,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            const litryn_quantity x = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = own};
            const litryn_quantity y = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = enclosing};
            litryn_quantity sum;
            TRY(litryn_quantity_binary(x, y, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum));
            if (outcome != LITRYN_QUANTITY_EVALUATED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, node,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            own = sum.as.length;
        }
        out_shape->paragraph_defaults.start_indent = own;
        if (own.absolute.numerator || own.em.numerator)
        {
            out_shape->paragraph_defaults.specified |= bit;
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
                    paragraph_field(&out_shape->paragraph_defaults,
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
        /* A footnote's notes stand in its column's footnote area, which takes no box of its
         * own: its rule is its text owner's (note_rule). */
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
            TRY(box_read(b, out_shape, &box));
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
                note_rule(&view.stories[b->request->story].notes, &box);
            }
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
            TRY(litryn_vector_append(&b->result->boxes, &box, 1));
            out_shape->paragraph_defaults.box = b->result->boxes.length;
        }
    }
    if (out_shape->heading_default && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        TRY(heading_defaults(b, out_shape->heading_level, parent, node, out_shape->heading_set));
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
        /* Held again in the store, which outlives the graph and the build that named it. */
        context->paragraph_style = "";
        if (out_shape->paragraph_style && out_shape->paragraph_style[0])
        {
            TRY(litryn_held_names_copy(&b->result->store->names, out_shape->paragraph_style,
                                       &context->paragraph_style));
        }
        context->local_composition = out_shape->local_composition;
        context->list_item = out_shape->list_item;
        context->container = out_shape->container;
        context->first_indent_own = first_indent_own;
        TRY(set_paragraph(b, *out_context, &out_shape->paragraph_defaults));
    }
    /* The paragraph after it takes no inherited first indent where its `indent-after` is false,
     * a heading's unless set (LANGUAGE §4); an element only, never one its children copy. */
    ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].unindent_next =
        out_shape->takes_indent_after &&
        (out_shape->indent_after_set ? !out_shape->indent_after : out_shape->heading_level != 0);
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
            TRY(table_indents(b, node, *out_context));
        }
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        (out_shape->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE)))
    {
        /* Its first line's style (LANGUAGE §4): the scope's twin, its text with that style's
         * text properties over it; the scope's inline contexts make theirs from it. */
        litryn_vector_clear(&b->candidates);
        TRY(collect_named_id(b, out_shape->paragraph_defaults.first_line_style, node, NULL));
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
        TRY(collect_named_id(b, out_shape->paragraph_defaults.drop_cap_style, node, NULL));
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
        TRY(collect_named_id(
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
        const size_t at = b->result->store->text.length;
        if (out_shape->semantic_text_length)
        {
            TRY(litryn_vector_append(&b->result->store->text, out_shape->semantic_text,
                                     out_shape->semantic_text_length));
        }
        const char *label = out_shape->semantic_label ? out_shape->semantic_label : "";
        const litryn_typography_text held = {b->result->store->text.length, strlen(label)};
        TRY(litryn_vector_append(&b->result->store->text, label, held.length));
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->store->contexts.data)[*out_context];
        context->semantic = out_shape->semantic;
        context->semantic_label = held;
        context->semantic_text = at;
        context->semantic_text_length = out_shape->semantic_text_length;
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
        ((litryn_typography_context *)b->result->store->contexts.data)[*out_context].item_label =
            (litryn_typography_text){.offset = start, .length = out_shape->label_length};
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
    return LITRYN_OK;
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
    TRY(collect_named_value(b, style, &scope.paragraph_defaults, &scope.paragraph_composition,
                            &scope.paragraph_style));
    b->shape = NULL;
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    return finish_context(b, style, parent, &scope, out_context);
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
    TRY(collect(b, node, out_shape));
    b->shape = NULL;
    if (litryn_authored_handle_equal(node, b->root_content))
    {
        TRY(collect_defaults(b));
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
        if (litryn_authored_handle_is_valid(style))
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
           name(b, child, spelled, sizeof(spelled), &fits) == LITRYN_OK && fits &&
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
    pool_init(&store->properties, allocator,
              LITRYN_TYPOGRAPHY_PROPERTY_COUNT * sizeof(litryn_typography_provenance));
    pool_init(&store->paragraphs, allocator, sizeof(litryn_publishing_paragraph));
    pool_init(&store->values, allocator, sizeof(litryn_typography_values));
    litryn_held_names_init(&store->names, allocator);
    store->properties.distinct = store->paragraphs.distinct = store->values.distinct = distinct;
    litryn_result made = litryn_tab_table_init(&store->tab_lists, allocator);
    if (made == LITRYN_OK)
    {
        made = litryn_stop_table_init(&store->stop_lists, allocator);
    }
    if (made == LITRYN_OK)
    {
        made = litryn_protrusion_tables_init(&store->protrusion, allocator);
    }
    if (made == LITRYN_OK && graph)
    {
        made = litryn_tab_table_copy(&store->tab_lists, litryn_publishing_tab_lists(graph));
    }
    if (made == LITRYN_OK && graph)
    {
        made = litryn_stop_table_copy(&store->stop_lists, litryn_publishing_stop_lists(graph));
    }
    if (made != LITRYN_OK)
    {
        return made;
    }
    const litryn_result contexts =
        litryn_vector_init(&store->contexts, allocator, sizeof(litryn_typography_context),
                           _Alignof(litryn_typography_context));
    return contexts != LITRYN_OK ? contexts : litryn_vector_init(&store->text, allocator, 1, 1);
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

size_t litryn_typography_store_bytes(const litryn_typography_store *s)
{
    return s ? sizeof(*s) + s->contexts.capacity * s->contexts.element_size + s->text.capacity +
                   pool_bytes(&s->properties) + pool_bytes(&s->paragraphs) +
                   pool_bytes(&s->values) + litryn_held_names_bytes(&s->names) +
                   litryn_tab_table_bytes(&s->tab_lists) + litryn_stop_table_bytes(&s->stop_lists) +
                   litryn_protrusion_tables_bytes(&s->protrusion)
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
        pool_release(&result->store->paragraphs, block);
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

void litryn_typography_store_drop(const litryn_typography_store *store)
{
    litryn_typography_store *s = (litryn_typography_store *)(void *)store;
    if (s == NULL || --s->references != 0)
    {
        return;
    }
    litryn_vector_destroy(&s->contexts);
    litryn_vector_destroy(&s->text);
    pool_destroy(&s->properties);
    pool_destroy(&s->paragraphs);
    pool_destroy(&s->values);
    litryn_held_names_destroy(&s->names);
    litryn_tab_table_destroy(&s->tab_lists);
    litryn_stop_table_destroy(&s->stop_lists);
    litryn_protrusion_tables_destroy(&s->protrusion);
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
    return result && result->store ? &result->store->tab_lists : NULL;
}

const litryn_protrusion_tables *
litryn_typography_protrusion_tables(const litryn_typography_result *result)
{
    return result && result->store ? &result->store->protrusion : NULL;
}

const litryn_stop_table *litryn_typography_stop_lists(const litryn_typography_result *result)
{
    return result && result->store ? &result->store->stop_lists : NULL;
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
        status = litryn_vector_init(&result->boxes, allocator, sizeof(litryn_paragraph_box),
                                    _Alignof(litryn_paragraph_box));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->tables, allocator, sizeof(litryn_table),
                                    _Alignof(litryn_table));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->table_parts, allocator, sizeof(litryn_table_part),
                                    _Alignof(litryn_table_part));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->table_widths, allocator, sizeof(litryn_table_width),
                                    _Alignof(litryn_table_width));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->table_cells, allocator, sizeof(litryn_table_cell),
                                    _Alignof(litryn_table_cell));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->gradients, allocator, sizeof(litryn_gradient),
                                    _Alignof(litryn_gradient));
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
    litryn_vector_destroy(&result->boxes);
    litryn_vector_destroy(&result->tables);
    litryn_vector_destroy(&result->table_parts);
    litryn_vector_destroy(&result->table_widths);
    litryn_vector_destroy(&result->table_cells);
    litryn_vector_destroy(&result->gradients);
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
    litryn_typography_result *r = NULL;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_typography_result), (void **)&r));
    *r = (litryn_typography_result){.allocator = allocator,
                                    .authored = b->request->authored,
                                    .has_source = b->request->authored != NULL};
    b->result = r;
    b->last_properties = NULL;
    TRY(store_create(contexts, b->request->distinct_records, b->request->publishing, &r->store));
    TRY(litryn_vector_init(&r->fragments, allocator, sizeof(litryn_typography_fragment),
                           _Alignof(litryn_typography_fragment)));
    TRY(litryn_vector_init(&r->boxes, allocator, sizeof(litryn_paragraph_box),
                           _Alignof(litryn_paragraph_box)));
    TRY(litryn_vector_init(&r->tables, allocator, sizeof(litryn_table), _Alignof(litryn_table)));
    TRY(litryn_vector_init(&r->table_parts, allocator, sizeof(litryn_table_part),
                           _Alignof(litryn_table_part)));
    TRY(litryn_vector_init(&r->table_widths, allocator, sizeof(litryn_table_width),
                           _Alignof(litryn_table_width)));
    TRY(litryn_vector_init(&r->table_cells, allocator, sizeof(litryn_table_cell),
                           _Alignof(litryn_table_cell)));
    TRY(litryn_vector_init(&r->gradients, allocator, sizeof(litryn_gradient),
                           _Alignof(litryn_gradient)));
    TRY(litryn_vector_init(&b->candidates, allocator, sizeof(candidate), _Alignof(candidate)));
    TRY(litryn_vector_init(&b->matching, allocator, sizeof(size_t), _Alignof(size_t)));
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
static litryn_result setting_name(builder *b, const litryn_content_value *value,
                                  litryn_content_handle node, const char *key, const char **out)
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
        return collect_named_id(b, id, none, NULL);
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
        TRY(collect_named_id(b, id, none, &out->paragraph_defaults));
    }
    litryn_composition_resolution composition = {0};
    TRY(scope_composition(b, id[0] ? id : NULL, none, &composition));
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
        TRY(caption_separator(b, litryn_authored_handle_null(), litryn_authored_handle_null(),
                              entry->style ? entry->style : "", separator));
        TRY(generated_text(b, out, entry->number, separator));
        return caption_label(b, b->request->semantics, entry, out);
    }
    TRY(generated_text(b, out, entry->number, " "));
    const litryn_authored_handle none = litryn_authored_handle_null();
    const char *id = "";
    TRY(counter_style_of(b, none, none, entry->style ? entry->style : "",
                         (counted_kind){"heading", entry->level, ""}, true, &id));
    out->label_style = id;
    return LITRYN_OK;
}

/* Generated semantic vocabulary with the shape its authored form has, so both reach the same
 * defaults, declared styles and flow. None of it names a source span or grants an edit. */
/* doc.footnote and doc.endnote (LANGUAGE §8, §9), as collect_note sets \\footnote and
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
    TRY(setting_name(b, value, node, "style", &style));
    if (b->note_collected)
    {
        TRY(marker_hold(b, out, entry->number, strlen(entry->number), false));
        out->style = out->paragraph = out->list_item = true;
        out->semantic =
            footnote ? LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE : LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
        TRY(counter_style_of(b, none, none, style, note_kind(footnote), true, &out->label_style));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        return collect_for_id(b, footnote ? "footnote" : "endnote", 0, "", none, none, style,
                              &out->paragraph_defaults, &out->paragraph_style, NULL);
    }
    const char *mark = "";
    litryn_content_setting written;
    if (litryn_content_setting_find(value, node, "mark-style", &written))
    {
        TRY(litryn_held_text_hold(&b->names, written.text, written.text_length, &mark));
    }
    else
    {
        TRY(counter_style_of(b, none, none, style, note_kind(footnote), false, &mark));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (mark[0])
    {
        TRY(collect_named_id(b, mark, none, NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    out->leaf = true;
    out->position = LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT;
    if (!footnote)
    {
        return entry->number[0] ? generated_text(b, out, entry->number, "") : LITRYN_OK;
    }
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    return generated_text(b, out, entry->number[0] ? entry->number : "\xe2\x81\xa0", "");
}

/* A generated figure's options (LANGUAGE §5, §8), as collect_figure reads \\figure's: its
 * anchor, its align within its column and its span; refused at the call. */
/* A generated figure's `x` and `y` nudge (LANGUAGE §5), as \\figure's: absolute lengths of
 * either sign, unwritten 0. */
static litryn_result generated_nudge(builder *b, const litryn_content_value *value,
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

static litryn_result generated_figure_place(builder *b, const litryn_content_value *value,
                                            litryn_content_handle node, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    litryn_content_setting s;
    if (litryn_content_setting_find(value, node, "anchor", &s))
    {
        static const char *const anchors[] = {"above",   "inline", "top", "bottom",
                                              "outside", "inside", "free"};
        unsigned char anchor = 0;
        while (anchor < 7 && (s.text_length != strlen(anchors[anchor]) ||
                              memcmp(s.text, anchors[anchor], s.text_length)))
        {
            ++anchor;
        }
        if (anchor == 7)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (anchor == ANCHOR_INLINE || anchor == ANCHOR_FREE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        TRY(edge_site(b, none, anchor, out));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    const bool margin = (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN) != 0;
    if (litryn_content_setting_find(value, node, "align", &s))
    {
        static const char *const aligns[] = {"start", "center", "end"};
        unsigned char align = 0;
        while (align < 3 && (s.text_length != strlen(aligns[align]) ||
                             memcmp(s.text, aligns[align], s.text_length)))
        {
            ++align;
        }
        if (margin || align == 3)
        {
            return refuse(b,
                          margin ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                                 : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                          none, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->object_place |= align;
    }
    else if (!margin)
    {
        out->object_place |= 1u; /* Centred, as \\figure's. */
    }
    if (litryn_content_setting_find(value, node, "span", &s))
    {
        /* `all` or 2 to 16 columns; a margin note spans nothing. */
        const litryn_quantity_rational *n =
            s.kind == LITRYN_CONTENT_SETTING_QUANTITY && s.quantity.kind == LITRYN_QUANTITY_SCALAR
                ? &s.quantity.as.scalar
                : NULL;
        const bool all = s.kind == LITRYN_CONTENT_SETTING_SYMBOL && s.text_length == 3 &&
                         !memcmp(s.text, "all", 3);
        if (margin)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (!all && (!n || n->negative || n->denominator != 1 || n->numerator < 2 ||
                     n->numerator > LITRYN_PUBLISHING_COLUMNS_MAX))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->object_span = all ? LITRYN_PUBLISHING_SPAN_ALL : (unsigned)n->numerator;
    }
    if (litryn_content_setting_find(value, node, "style", &s))
    {
        /* Its object style, named as source names one (object_style_named). */
        litryn_publishing_view view;
        TRY(litryn_publishing_get(b->request->publishing, &view));
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.style_count));
        size_t at = 0;
        while (at < view.style_count && (strlen(view.styles[at].id) != s.text_length ||
                                         memcmp(view.styles[at].id, s.text, s.text_length)))
        {
            ++at;
        }
        if (at == view.style_count)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
}

/* doc.figure (LANGUAGE §9): its picture is the spelling a doc constructor built, read as
 * `\\figure{picture}` written in source is, by figure_body and collect_figure_visual under the
 * spelling's own Source, so a generated figure and its source twin are one object by
 * construction; a refusal there stands at the call. Its caption is its Content child, above the
 * picture when written first. */
static litryn_result generated_figure(builder *b, const litryn_content_value *value,
                                      litryn_content_handle node, litryn_content_node info,
                                      shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    const unsigned char *picture = NULL;
    size_t picture_length = 0;
    bool caption = false, caption_first = false;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_content_handle child;
        litryn_content_node part;
        TRY(litryn_content_child(value, node, i, &child));
        TRY(litryn_content_inspect(value, child, &part));
        if (part.kind == LITRYN_CONTENT_VISUAL)
        {
            litryn_content_handle text;
            TRY(litryn_content_child(value, child, 0, &text));
            TRY(litryn_content_bytes(value, text, &picture, &picture_length));
        }
        else
        {
            caption = true;
            caption_first = picture == NULL;
        }
    }
    TRY(generated_figure_place(b, value, node, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (caption && (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_MARGIN_CAPTION, none,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    static const char head[] = "\\figure{", tail[] = "}";
    if (picture_length > SIZE_MAX - sizeof(head) - sizeof(tail))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_vector spelled;
    TRY(litryn_vector_init(&spelled, b->result->allocator, 1, 1));
    litryn_result status = litryn_vector_append(&spelled, head, sizeof(head) - 1);
    if (status == LITRYN_OK && picture_length)
    {
        status = litryn_vector_append(&spelled, picture, picture_length);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&spelled, tail, sizeof(tail) - 1);
    }
    litryn_library_fragment fragment = {0};
    const litryn_source_id id = {0x66696775u};
    if (status == LITRYN_OK)
    {
        status = litryn_library_fragment_parse(b->result->allocator, spelled.data, spelled.length,
                                               id, &fragment);
    }
    litryn_vector_destroy(&spelled);
    TRY(status);
    /* The `\\figure` the spelling holds, and its body. */
    litryn_authored_handle at = litryn_authored_handle_null(), body = litryn_authored_handle_null();
    if (fragment.valid)
    {
        status = litryn_authored_result_root_content(fragment.authored, &at);
    }
    litryn_authored_node_info figure = {0};
    for (size_t depth = 0; fragment.valid && status == LITRYN_OK && depth < 3; ++depth)
    {
        status = litryn_authored_result_node(fragment.authored, at, &figure);
        if (status == LITRYN_OK && figure.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            break;
        }
        if (status == LITRYN_OK && figure.child_count)
        {
            status = litryn_authored_result_child(fragment.authored, at, 0, &at);
        }
        figure = (litryn_authored_node_info){0};
    }
    for (size_t i = 0; fragment.valid && status == LITRYN_OK && i < figure.entry_count; ++i)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(fragment.authored, at, i, &entry);
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            body = entry.target;
        }
    }
    litryn_typography_request swapped = *b->request;
    const litryn_typography_request *saved = b->request;
    swapped.source = fragment.source;
    swapped.source_id = id;
    swapped.authored = fragment.authored;
    figure_parts parts = {.visual = none, .caption = none};
    if (status == LITRYN_OK && !litryn_authored_handle_is_valid(body))
    {
        status = structure_error(b, none);
    }
    else if (status == LITRYN_OK)
    {
        b->request = &swapped;
        b->generated_picture = true;
        status = figure_body(b, body, &parts);
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            !litryn_authored_handle_is_valid(parts.visual))
        {
            status = structure_error(b, none);
        }
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            status = collect_figure_visual(b, parts.visual, out, false);
        }
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            status = generated_nudge(b, value, node, out);
        }
        /* Its alternative text, which tags read from the figure's context. */
        litryn_authored_handle alt = none;
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            status = litryn_semantic_option_value(fragment.source, id, fragment.authored,
                                                  parts.visual, "alt", &alt);
        }
        litryn_vector_clear(&b->figure_alt);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(alt))
        {
            size_t read = 0;
            bool valid = false;
            status = litryn_authored_decode_string(fragment.source, id, fragment.authored, alt,
                                                   b->budget, &b->figure_alt, &read, &valid);
            out->semantic_text = (const unsigned char *)b->figure_alt.data;
            out->semantic_text_length = b->figure_alt.length;
            if (!out->semantic_text)
            {
                static const unsigned char empty[1] = {0};
                out->semantic_text = empty; /* Stated, and empty. */
            }
        }
        b->request = saved;
        b->generated_picture = false;
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            b->resolution.subject = none; /* At the call, not in the spelling. */
        }
    }
    litryn_library_fragment_destroy(&fragment);
    TRY(status);
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE;
    TRY(setting_name(b, value, node, "id", &out->semantic_label));
    out->style = out->figure = true;
    out->figure_late = caption && caption_first;
    out->figure_keep = caption && !caption_first;
    return LITRYN_OK;
}

/* A visual Lua set in text (LANGUAGE §5, §9): the spelling a doc constructor built, read as
 * the same visual written in a paragraph is, under its own Source, by anchored_object, so a
 * generated object and its source twin are one object by construction; a refusal there stands at
 * the call. Its picture is drawn by the graph read after Lua in text ran. */
static litryn_result generated_object(builder *b, const litryn_content_value *value,
                                      litryn_content_handle node, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    litryn_content_handle text;
    const unsigned char *picture = NULL;
    size_t picture_length = 0;
    TRY(litryn_content_child(value, node, 0, &text));
    TRY(litryn_content_bytes(value, text, &picture, &picture_length));
    static const char head[] = "\\paginate{", tail[] = "}";
    if (picture_length > SIZE_MAX - sizeof(head) - sizeof(tail))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_vector spelled;
    TRY(litryn_vector_init(&spelled, b->result->allocator, 1, 1));
    litryn_result status = litryn_vector_append(&spelled, head, sizeof(head) - 1);
    if (status == LITRYN_OK && picture_length)
    {
        status = litryn_vector_append(&spelled, picture, picture_length);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&spelled, tail, sizeof(tail) - 1);
    }
    litryn_library_fragment fragment = {0};
    const litryn_source_id id = {0x6f626a74u};
    if (status == LITRYN_OK)
    {
        status = litryn_library_fragment_parse(b->result->allocator, spelled.data, spelled.length,
                                               id, &fragment);
    }
    litryn_vector_destroy(&spelled);
    TRY(status);
    /* The paginate the spelling stands in, its body, and the visual in its one paragraph. */
    litryn_authored_handle at = none;
    litryn_authored_node_info info = {0};
    bool body = false;
    if (fragment.valid)
    {
        status = litryn_authored_result_root_content(fragment.authored, &at);
    }
    for (size_t depth = 0; fragment.valid && status == LITRYN_OK && depth < 6; ++depth)
    {
        status = litryn_authored_result_node(fragment.authored, at, &info);
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && body)
        {
            break;
        }
        litryn_authored_handle next = none;
        for (size_t i = 0;
             status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
             i < info.entry_count;
             ++i)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(fragment.authored, at, i, &entry);
            if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                next = entry.target;
                body = true;
            }
        }
        if (status == LITRYN_OK && !litryn_authored_handle_is_valid(next) && info.child_count)
        {
            status = litryn_authored_result_child(fragment.authored, at, 0, &next);
        }
        at = next;
        info = (litryn_authored_node_info){0};
        if (!litryn_authored_handle_is_valid(at))
        {
            break;
        }
    }
    if (status == LITRYN_OK && info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        status = structure_error(b, none);
    }
    litryn_typography_request swapped = *b->request;
    const litryn_typography_request *saved = b->request;
    swapped.source = fragment.source;
    swapped.source_id = id;
    swapped.authored = fragment.authored;
    if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        b->request = &swapped;
        b->generated_picture = true;
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(fragment.authored, at, &construct);
        bool placed_use = false;
        if (status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_NONE)
        {
            status = artwork_use(b, at, &placed_use);
        }
        if (status == LITRYN_OK)
        {
            status = construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED || placed_use
                         ? anchored_object(b, at, placed_use, out)
                         : structure_error(b, at);
        }
        /* Its alternative text, which tags read from its context: a Figure when it says what
         * the picture shows, else decoration, as written in text (LANGUAGE §5). */
        litryn_authored_handle alt = none;
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT;
            status = litryn_semantic_option_value(fragment.source, id, fragment.authored, at, "alt",
                                                  &alt);
        }
        litryn_vector_clear(&b->figure_alt);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(alt))
        {
            size_t read = 0;
            bool valid = false;
            status = litryn_authored_decode_string(fragment.source, id, fragment.authored, alt,
                                                   b->budget, &b->figure_alt, &read, &valid);
            out->semantic_text = (const unsigned char *)b->figure_alt.data;
            out->semantic_text_length = b->figure_alt.length;
            if (!out->semantic_text)
            {
                static const unsigned char empty[1] = {0};
                out->semantic_text = empty; /* Stated, and empty. */
            }
        }
        b->request = saved;
        b->generated_picture = false;
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            b->resolution.subject = none; /* At the call, not in the spelling. */
        }
    }
    litryn_library_fragment_destroy(&fragment);
    return status;
}

/* A generated row's bare cell, its child that is no doc.cell (LANGUAGE §8): with `for: \\cell`
 * styles, their text and paragraph properties over its row's, as a source row's bare cell takes
 * them (bare_cell); its box is its row's bare record. */
static litryn_result native_bare_cell(builder *b, litryn_content_node info, size_t parent,
                                      shape *out)
{
    const litryn_typography_context *up =
        &((const litryn_typography_context *)b->result->store->contexts.data)[parent];
    if (!b->bare_styled || b->cell_blank || info.kind == LITRYN_CONTENT_CELL || out->paragraph ||
        up->table_kind != 2 || up->identity.domain == LITRYN_FLOW_AUTHORED ||
        b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const litryn_authored_handle none = litryn_authored_handle_null();
    TRY(collect_for(b, "cell", 0, "", none, none, &out->paragraph_defaults, &out->paragraph_style,
                    NULL));
    out->box_set = 0; /* Its row's bare record draws its box. */
    out->paragraph = out->container = true;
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
            TRY(setting_name(b, value, node, "id", &out->semantic_label));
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
            return heading_styles(b, none, out);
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
            TRY(litryn_semantic_item_marker(up->list_ordered, up->list_start + edge, &numbering,
                                            (const char *)b->result->store->text.data +
                                                up->item_label.offset,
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
                TRY(counter_style_of(b, none, none, "",
                                     (counted_kind){"list", up->list_depth, "numbered"}, true,
                                     &id));
                out->label_style = id;
            }
            TRY(collect_for(b, "list", up->list_depth, up->list_ordered ? "numbered" : "bulleted",
                            none, litryn_authored_handle_null(), &out->paragraph_defaults,
                            &out->paragraph_style, NULL));
            return LITRYN_OK;
        }
        case LITRYN_CONTENT_LINK:
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LINK;
            if (litryn_content_setting_find(value, node, "to", &s) &&
                s.kind == LITRYN_CONTENT_SETTING_STRING)
            {
                out->semantic_text = s.text; /* An address. */
                out->semantic_text_length = s.text_length;
            }
            else
            {
                TRY(setting_name(b, value, node, "to", &out->semantic_label));
            }
            out->style = true;
            TRY(collect_for(b, "link", 0, "", none, litryn_authored_handle_null(), NULL, NULL,
                            NULL));
            return LITRYN_OK;
        case LITRYN_CONTENT_REF:
        {
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            const char *label;
            char show[WORD_BYTES] = {0};
            TRY(setting_name(b, value, node, "to", &label));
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
                return page_read_at(b, b->generated_origin, label, out);
            }
            return reference_text(b, label,
                                  !strcmp(show, "title")         ? SHOW_TITLE
                                  : !strcmp(show, "label-title") ? SHOW_LABEL_TITLE
                                  : !strcmp(show, "number")      ? SHOW_NUMBER
                                                                 : SHOW_LABEL,
                                  out);
        }
        case LITRYN_CONTENT_FIGURE:
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            return generated_figure(b, value, node, info, out);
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
            return generated_object(b, value, node, out);
        case LITRYN_CONTENT_TABLE:
            return native_table(b, value, node, info, out);
        case LITRYN_CONTENT_ROW:
            return native_row(b, value, node, out);
        case LITRYN_CONTENT_CELL:
            return native_cell(b, value, node, out);
        case LITRYN_CONTENT_VERB:
        case LITRYN_CONTENT_VERBATIM:
            /* doc.verb and doc.verbatim, as \\verb and \\verbatim (literal_scope). */
            return literal_scope(b, none, info.kind == LITRYN_CONTENT_VERBATIM, out);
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
            TRY(setting_name(b, value, node, "style", &style));
            TRY(equation_paragraph(b, none, style, out));
            const litryn_semantic_entry *entry =
                b->request->semantics
                    ? litryn_semantic_find_generated(b->request->semantics, b->request->story,
                                                     b->owner.occurrence)
                    : NULL;
            return entry && entry->number[0] ? generated_text(b, out, entry->number, "")
                                             : LITRYN_OK;
        }
        case LITRYN_CONTENT_QUOTE:
        {
            /* doc.quote, as \\quote (collect_quote): a block quotation's paragraph scope. */
            const char *style = "";
            TRY(setting_name(b, value, node, "style", &style));
            out->style = out->paragraph = out->list_item = true;
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE;
            return collect_for_id(b, "quote", 0, "", none, none, style, &out->paragraph_defaults,
                                  &out->paragraph_style, NULL);
        }
        case LITRYN_CONTENT_PAGE_COUNT:
            return generated_page_count(b, out);
        case LITRYN_CONTENT_PAGE_NUMBER:
            return generated_page_number(b, out);
        case LITRYN_CONTENT_FOOTNOTE:
        case LITRYN_CONTENT_ENDNOTE:
            return generated_note(b, value, node, out);
        case LITRYN_CONTENT_ENDNOTES:
            /* doc.endnotes, as \\endnotes (collect_endnotes): the list its endnotes join. */
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            out->list = true;
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LIST;
            return LITRYN_OK;
        case LITRYN_CONTENT_CONTENTS:
        {
            /* doc.contents, as \\contents (collect_contents). */
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            char of[WORD_BYTES] = {0};
            (void)setting_text(value, node, "of", of, sizeof(of));
            out->contents_of = !strcmp(of, "table")    ? LITRYN_TYPOGRAPHY_CONTENTS_TABLES
                               : !strcmp(of, "figure") ? LITRYN_TYPOGRAPHY_CONTENTS_FIGURES
                                                       : LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
            TRY(setting_name(b, value, node, "kind", &out->contents_kind));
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
                litryn_content_setting_find(value, node, "page-numbers", &s) && s.boolean;
            const char *style = "";
            TRY(setting_name(b, value, node, "style", &style));
            return contents_paragraph(b, none, style, out);
        }
        case LITRYN_CONTENT_NOBREAK:
            /* doc.nobreak, as \\nobreak{…} (collect_nobreak): its text stays on one line. */
            out->style = out->nobreak = true;
            return LITRYN_OK;
        case LITRYN_CONTENT_CAPTION:
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION;
            out->style = out->paragraph = true;
            TRY(generated_number(b, out));
            TRY(collect_for(b, "caption", 0, "", none, litryn_authored_handle_null(),
                            &out->paragraph_defaults, &out->paragraph_style, NULL));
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
            TRY(collect_for(b, info.kind == LITRYN_CONTENT_EMPHASIS ? "emph" : "strong", 0, "",
                            none, none, NULL, NULL, NULL));
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && !sets(b, p))
        {
            TRY(append_candidate(b, p, k, none, none));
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
    TRY(native_bare_cell(b, info, parent, out));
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
        const litryn_typography_property property = typography_property(p.kind);
        if (property == LITRYN_TYPOGRAPHY_PROPERTY_COUNT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(append_candidate(b, property, LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION, none, none));
        candidate *c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
        c->native = true;
        c->typed = p;
        c->property_index = i;
    }
    return finish_context(b, none, parent, out, context);
}
