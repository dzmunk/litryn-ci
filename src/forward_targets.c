#include "forward_targets.h"
#include "authored_profile.h"
#include "hash_slot.h"
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result tried = (expression); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* A chunk's targets and mappings (litryn_forward_chunk), in one allocation after it. */
struct litryn_forward_chunk
{
    litryn_allocator allocator;
    size_t references, target_count, mapping_count, bytes;
    /* The highest handle any of its targets names, plus one: no node at a handle below the
     * least node count since it was made has moved. */
    size_t top;
    bool leans;   /* A mapping holds a target before the chunk's. */
    bool objects; /* An object's target, its origin relative to the chunk's source. */
    /* A note body's Text (scoped): another item's node, which an update may lower again while
     * this chunk's item is kept, giving it another token. */
    bool scoped;
    bool authored; /* A target names an authority. */
    litryn_forward_target *targets;
    litryn_i64 *mappings; /* Relative to the chunk's first target; INT64_MIN for none. */
};

#define NO_TARGET INT64_MIN

/* A held chunk with its targets in view of litryn_forward_target_at's quick read. */
static litryn_forward_held held_view(litryn_forward_held h)
{
    h.targets = h.chunk ? h.chunk->targets : NULL;
    h.count = h.chunk ? h.chunk->target_count : 0;
    return h;
}

static void chunk_hold(litryn_forward_chunk *c)
{
    if (c)
    {
        ++c->references;
    }
}

static void chunk_drop(litryn_forward_chunk *c)
{
    if (c && !--c->references)
    {
        litryn_deallocate(c->allocator, c, c->bytes, _Alignof(max_align_t));
    }
}

static litryn_result chunk_allocate(litryn_allocator a, size_t targets, size_t mappings,
                                    litryn_forward_chunk **out)
{
    *out = NULL;
    size_t bytes = sizeof(litryn_forward_chunk);
    const size_t at_targets = (bytes + _Alignof(litryn_forward_target) - 1) /
                              _Alignof(litryn_forward_target) * _Alignof(litryn_forward_target);
    if (targets > (SIZE_MAX - at_targets) / sizeof(litryn_forward_target))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    bytes = at_targets + targets * sizeof(litryn_forward_target);
    const size_t at_mappings =
        (bytes + _Alignof(litryn_i64) - 1) / _Alignof(litryn_i64) * _Alignof(litryn_i64);
    if (mappings > (SIZE_MAX - at_mappings) / sizeof(litryn_i64))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    bytes = at_mappings + mappings * sizeof(litryn_i64);
    unsigned char *memory = NULL;
    TRY(litryn_allocate(a, bytes, _Alignof(max_align_t), (void **)&memory));
    litryn_forward_chunk *c = (litryn_forward_chunk *)(void *)memory;
    *c = (litryn_forward_chunk){.allocator = a,
                                .references = 1,
                                .target_count = targets,
                                .mapping_count = mappings,
                                .bytes = bytes,
                                .targets = (litryn_forward_target *)(void *)(memory + at_targets),
                                .mappings = (litryn_i64 *)(void *)(memory + at_mappings)};
    *out = c;
    return LITRYN_OK;
}

static void spine_drop(litryn_forward_spine *s)
{
    if (s && !--s->references)
    {
        for (size_t i = 0; i < s->count; ++i)
        {
            chunk_drop(s->held[i].chunk);
        }
        litryn_deallocate(s->allocator, s,
                          sizeof(litryn_forward_spine) + s->count * sizeof(litryn_forward_held),
                          _Alignof(litryn_forward_spine));
    }
}

/* A spine of `count` chunks holding none. */
static litryn_result spine_allocate(litryn_allocator a, size_t count, litryn_forward_spine **out)
{
    *out = NULL;
    if (count > (SIZE_MAX - sizeof(litryn_forward_spine)) / sizeof(litryn_forward_held))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_forward_spine *s = NULL;
    TRY(litryn_allocate(a, sizeof(litryn_forward_spine) + count * sizeof(litryn_forward_held),
                        _Alignof(litryn_forward_spine), (void **)&s));
    s->allocator = a;
    s->references = 1;
    s->count = count;
    for (size_t i = 0; i < count; ++i)
    {
        s->held[i] = (litryn_forward_held){0};
    }
    *out = s;
    return LITRYN_OK;
}

void litryn_forward_targets_destroy(litryn_forward_targets *t)
{
    if (t)
    {
        spine_drop(t->spine);
        litryn_vector_destroy(&t->extras);
        litryn_vector_destroy(&t->authorities);
        *t = (litryn_forward_targets){0};
    }
}

/* A held target made absolute. */
static litryn_forward_target absolute(const litryn_forward_held *h, litryn_forward_target x)
{
    return litryn_forward_target_absolute(h, x);
}

/* The chunk holding the first held target or mapping past `at` in space `mapping` (else
 * target): the last whose first is at or before it, from `hint` when it or the next is. */
static size_t held_find(const litryn_forward_spine *s, size_t hint, size_t at, bool mapping)
{
#define FIRST(k) (mapping ? s->held[k].mapping : s->held[k].target)
    /* Readers walk in order: the hint's chunk or a few after it (empty chunks between). */
    size_t low = 0, high = s->count;
    if (hint < s->count && FIRST(hint) <= at)
    {
        for (size_t k = hint; k < s->count && k < hint + 8; ++k)
        {
            if (k + 1 == s->count || FIRST(k + 1) > at)
            {
                return k;
            }
        }
        low = hint;
    }
    else if (hint < s->count)
    {
        high = hint;
    }
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (FIRST(middle) <= at)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return low;
#undef FIRST
}

size_t litryn_forward_target_count(const litryn_forward_targets *t)
{
    return t->held_targets + t->extras.length;
}

litryn_forward_target litryn_forward_target_find(const litryn_forward_targets *t, size_t *hint,
                                                 size_t id)
{
    if (id >= t->held_targets)
    {
        return ((const litryn_forward_target *)t->extras.data)[id - t->held_targets];
    }
    const size_t k = held_find(t->spine, hint ? *hint : 0, id, false);
    if (hint)
    {
        *hint = k;
    }
    const litryn_forward_held *h = &t->spine->held[k];
    return absolute(h, h->chunk->targets[id - h->target]);
}

size_t litryn_forward_mapping_target(const litryn_forward_targets *t, size_t *hint, size_t mapping)
{
    if (!t->spine || mapping >= t->mapping_count)
    {
        return SIZE_MAX;
    }
    const size_t k = held_find(t->spine, hint ? *hint : 0, mapping, true);
    if (hint)
    {
        *hint = k;
    }
    const litryn_forward_held *h = &t->spine->held[k];
    const litryn_i64 relative = h->chunk ? h->chunk->mappings[mapping - h->mapping] : NO_TARGET;
    return relative == NO_TARGET ? SIZE_MAX : h->target + (size_t)relative; /* Modular. */
}

/* A target a paragraph makes (litryn_forward_paragraph_target). */
static bool paragraph_kind(const litryn_forward_target *x)
{
    return x->kind == LITRYN_FORWARD_TARGET_BLANKLINE ||
           x->kind == LITRYN_FORWARD_TARGET_EMPTY_STORY;
}

size_t litryn_forward_paragraph_target(const litryn_forward_targets *t, size_t paragraph)
{
    /* The paragraphs' targets lead the extras, in paragraph order. */
    const litryn_forward_target *x = t->extras.data;
    size_t low = 0, high = t->extras.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (paragraph_kind(&x[middle]) && x[middle].paragraph < paragraph)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low < t->extras.length && paragraph_kind(&x[low]) && x[low].paragraph == paragraph
               ? t->held_targets + low
               : SIZE_MAX;
}

size_t litryn_forward_chunk_first(const litryn_forward_targets *t, size_t chunk)
{
    return t->spine && chunk < t->spine->count ? t->spine->held[chunk].target : t->held_targets;
}

bool litryn_forward_chunk_shared(const litryn_forward_targets *t, size_t i,
                                 const litryn_forward_targets *was, size_t j,
                                 litryn_forward_shared *out)
{
    if (!t->chunked || !was->chunked || i >= t->spine->count || j >= was->spine->count ||
        t->authorities.length != 1 || was->authorities.length != 1)
    {
        return false;
    }
    const litryn_forward_held *a = &t->spine->held[i];
    const litryn_forward_held *b = &was->spine->held[j];
    const litryn_forward_chunk *k = a->chunk;
    if (!k || k != b->chunk || k->leans)
    {
        return false;
    }
    const litryn_visual_authority *x = t->authorities.data;
    const litryn_visual_authority *y = was->authorities.data;
    *out = (litryn_forward_shared){.targets = k->target_count != 0,
                                   .target = a->target,
                                   .was_target = b->target,
                                   .authority = k->authored ? 0 : SIZE_MAX,
                                   .objects = k->objects,
                                   .source = (size_t)a->source,
                                   .was_source = (size_t)b->source};
    return !k->authored || x[0].kind == y[0].kind;
}

static bool is_object(const litryn_forward_target *target, litryn_authored_handle construct)
{
    return target->kind == LITRYN_FORWARD_TARGET_OBJECT &&
           litryn_authored_handle_equal(target->owner, construct);
}

static bool realized_near(const void *context, litryn_authored_handle construct)
{
    const litryn_forward_nearby *near = context;
    const litryn_forward_targets *t = near->targets;
    const size_t count = litryn_forward_target_count(t);
    size_t below = 0, above = 0;
    for (size_t d = 0; near->at < count && (d <= near->at || d < count - near->at); ++d)
    {
        if (d <= near->at)
        {
            const litryn_forward_target x = litryn_forward_target_at(t, &below, near->at - d);
            if (is_object(&x, construct))
            {
                return true;
            }
        }
        if (d && d < count - near->at)
        {
            const litryn_forward_target x = litryn_forward_target_at(t, &above, near->at + d);
            if (is_object(&x, construct))
            {
                return true;
            }
        }
    }
    return false;
}

litryn_authored_realized litryn_forward_realized(const litryn_forward_nearby *near)
{
    return (litryn_authored_realized){realized_near, near};
}

/* An object target's own construct. */
static bool realized_self(const void *object, litryn_authored_handle construct)
{
    return is_object(object, construct);
}

void litryn_visual_answers_destroy(litryn_visual_answers *a)
{
    if (a && a->slots)
    {
        litryn_deallocate(a->allocator, a->tokens, a->slots * sizeof(*a->tokens),
                          _Alignof(litryn_u64));
        litryn_deallocate(a->allocator, a->capable, a->slots, 1);
    }
    if (a)
    {
        spine_drop(a->spine);
        *a = (litryn_visual_answers){0};
    }
}

static size_t answer_slot(const litryn_visual_answers *a, litryn_u64 token)
{
    size_t k = litryn_hash_slot(token, a->slots - 1);
    while (a->tokens[k] && a->tokens[k] != token)
    {
        k = (k + 1) & (a->slots - 1);
    }
    return k;
}

/* The answer kept for a token: 1 capable, 0 not, -1 none. */
static int answer_of(const litryn_visual_answers *a, litryn_u64 token)
{
    if (!a || !a->slots)
    {
        return -1;
    }
    const size_t k = answer_slot(a, token);
    return a->tokens[k] ? (int)a->capable[k] : -1;
}

/* An empty table with room for n tokens. */
static litryn_result answers_sized(litryn_allocator allocator, litryn_u64 lineage,
                                   const void *domain, size_t n, litryn_visual_answers *out)
{
    litryn_visual_answers a = {.allocator = allocator, .lineage = lineage, .domain = domain};
    size_t slots = 4;
    while (slots < 2 * n)
    {
        if (slots > SIZE_MAX / 4 || slots > SIZE_MAX / sizeof(*a.tokens) / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        slots *= 2;
    }
    litryn_result s = litryn_allocate(allocator, slots * sizeof(*a.tokens), _Alignof(litryn_u64),
                                      (void **)&a.tokens);
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = litryn_allocate(allocator, slots, 1, (void **)&a.capable);
    if (s != LITRYN_OK)
    {
        litryn_deallocate(allocator, a.tokens, slots * sizeof(*a.tokens), _Alignof(litryn_u64));
        return s;
    }
    a.slots = slots;
    for (size_t i = 0; i < slots; ++i)
    {
        a.tokens[i] = 0;
        a.capable[i] = 0;
    }
    *out = a;
    return LITRYN_OK;
}

/* Adds a capable answer for each token of `count` targets to a table with room. */
static void answers_add(litryn_visual_answers *a, const litryn_forward_target *targets,
                        size_t count)
{
    for (size_t k = 0; k < count; ++k)
    {
        if (targets[k].token)
        {
            const size_t slot = answer_slot(a, targets[k].token);
            a->count += !a->tokens[slot];
            a->tokens[slot] = targets[k].token;
            a->capable[slot] = 1;
        }
    }
}

/* Held answers (litryn_visual_answers.spine) as the table they stand for. */
static litryn_result answers_table(litryn_allocator allocator, const litryn_visual_answers *held,
                                   litryn_visual_answers *out)
{
    size_t count = 0;
    for (size_t i = 0; i < held->spine->count; ++i)
    {
        count += held->spine->held[i].chunk ? held->spine->held[i].chunk->target_count : 0;
    }
    TRY(answers_sized(allocator, held->lineage, held->domain, count, out));
    for (size_t i = 0; i < held->spine->count; ++i)
    {
        const litryn_forward_chunk *c = held->spine->held[i].chunk;
        answers_add(out, c ? c->targets : NULL, c ? c->target_count : 0);
    }
    out->exact = true;
    return LITRYN_OK;
}

/* The answers given, as a table of their own (each pair a token and its answer). */
static litryn_result answers_build(litryn_allocator allocator, litryn_u64 lineage,
                                   const void *domain, const litryn_vector *given,
                                   litryn_visual_answers *out)
{
    const litryn_u64 *pairs = given->data;
    const size_t n = given->length / 2;
    litryn_visual_answers a;
    TRY(answers_sized(allocator, lineage, domain, n, &a));
    for (size_t i = 0; i < n; ++i)
    {
        const size_t k = answer_slot(&a, pairs[2 * i]);
        a.count += !a.tokens[k];
        a.tokens[k] = pairs[2 * i];
        a.capable[k] = (unsigned char)pairs[2 * i + 1];
    }
    *out = a;
    return LITRYN_OK;
}

static litryn_result charge(size_t *value, size_t n, size_t cap)
{
    if (*value > cap || n > cap - *value)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *value += n;
    return LITRYN_OK;
}

static litryn_result reserve(litryn_vector *v, size_t n)
{
    if (!n)
    {
        return LITRYN_OK;
    }
    litryn_result s = litryn_allocate(v->allocator, n * v->element_size, v->alignment, &v->data);
    if (s == LITRYN_OK)
    {
        v->capacity = n;
    }
    return s;
}

/* Completed-flow coverage, then sibling boundary propagation. One record per
 * occurrence; O(occurrences + mappings + Paragraphs), never one scan per lens.
 * Zero-length suppressed mappings are real final-position evidence. */
typedef struct placement
{
    size_t first, end, previous, next, scan_previous, scan_next, position;
} placement;

static void include(placement *p, size_t first, size_t end)
{
    if (p->first == SIZE_MAX || first < p->first)
    {
        p->first = first;
    }
    if (end > p->end)
    {
        p->end = end;
    }
}

static litryn_result logical_positions(const litryn_evaluated_snapshot *v, placement *p,
                                       size_t *visits, size_t cap)
{
    litryn_result s = charge(visits, v->mapping_count, cap);
    if (s == LITRYN_OK)
    {
        s = charge(visits, v->paragraph_count, cap);
    }
    for (size_t pass = 0; s == LITRYN_OK && pass < 5; ++pass)
    {
        s = charge(visits, v->occurrence_count, cap);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < v->occurrence_count; ++i)
    {
        p[i] = (placement){SIZE_MAX, 0, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    }
    size_t at = 0;
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(&v->records, &at, i);
        const litryn_text_mapping *m = &mapping;
        if (m->owner.occurrence >= v->occurrence_count ||
            m->logical_start > SIZE_MAX - m->logical_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        include(&p[m->owner.occurrence], m->logical_start, m->logical_start + m->logical_length);
    }
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_text_paragraph *paragraph = &v->paragraphs[i];
        if (paragraph->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || paragraph->transient)
        {
            if (paragraph->identity.occurrence >= v->occurrence_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t caret = paragraph->logical_start + paragraph->logical_length;
            include(&p[paragraph->identity.occurrence], caret, caret);
        }
    }
    for (size_t i = v->occurrence_count; i-- > 0;)
    {
        size_t parent = v->occurrences[i].source.parent;
        if (parent != SIZE_MAX)
        {
            if (parent >= i)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (p[i].first != SIZE_MAX)
            {
                include(&p[parent], p[i].first, p[i].end);
            }
        }
    }
    for (size_t i = 0; i < v->occurrence_count; ++i)
    {
        size_t parent = v->occurrences[i].source.parent;
        if (parent != SIZE_MAX)
        {
            p[i].previous = p[parent].scan_previous;
            if (p[i].first != SIZE_MAX)
            {
                p[parent].scan_previous = p[i].end;
            }
        }
    }
    for (size_t i = v->occurrence_count; i-- > 0;)
    {
        size_t parent = v->occurrences[i].source.parent;
        if (parent != SIZE_MAX)
        {
            p[i].next = p[parent].scan_next;
            if (p[i].first != SIZE_MAX)
            {
                p[parent].scan_next = p[i].first;
            }
        }
    }
    for (size_t i = 0; i < v->occurrence_count; ++i)
    {
        size_t parent = v->occurrences[i].source.parent;
        if (parent == SIZE_MAX || v->occurrences[i].component != v->occurrences[parent].component)
        {
            continue;
        }
        if (p[i].first != SIZE_MAX)
        {
            /* A suppressed mapping is explicit zero-output position evidence,
             * not a nonempty interval and not absence of evidence. */
            if (p[i].first == p[i].end)
            {
                p[i].position = p[i].first;
            }
            continue;
        }
        if (p[i].previous != SIZE_MAX && p[i].next != SIZE_MAX)
        {
            if (p[i].previous == p[i].next)
            {
                p[i].position = p[i].previous;
            }
        }
        else if (p[i].previous != SIZE_MAX || p[i].next != SIZE_MAX)
        {
            p[i].position = p[i].previous != SIZE_MAX ? p[i].previous : p[i].next;
        }
        else
        {
            p[i].position = p[parent].position;
        }
    }
    return LITRYN_OK;
}

static litryn_result association(const litryn_evaluated_snapshot *v, const litryn_source *source,
                                 const litryn_authored_result *authored)
{
    if (!source || !authored)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((v->story_source && v->story_source != source) ||
        (v->story_authored && v->story_authored != authored) ||
        litryn_source_revision(source) != v->identity.revision ||
        litryn_source_length(source) != v->identity.source_length)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_authored_source_entry entry;
    litryn_result s = litryn_authored_result_source(authored, 0, &entry);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (entry.id.value != v->identity.source_id.value || entry.revision != v->identity.revision ||
        entry.length != v->identity.source_length)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    return LITRYN_OK;
}

/* The whole origin of an authored node, or zero length without one. */
static litryn_result node_whole(const litryn_authored_result *a, litryn_authored_handle h,
                                litryn_authored_origin *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(a, h, &n));
    *out = (litryn_authored_origin){0};
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(a, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = o;
            break;
        }
    }
    return LITRYN_OK;
}

static bool holds(litryn_authored_origin outer, litryn_authored_origin inner)
{
    return outer.length && inner.start >= outer.start &&
           inner.start - outer.start + inner.length <= outer.length;
}

/* A scope whose body holds paragraphs of its text owner's flow: a \block, a \quote, a \title, an
 * \author, an \item, a \cell or a \row of bare cells; and a \list or a \table, whose body holds
 * those alone (*holder false). An inline body holds no blank line (LANGUAGE §12). */
static bool flow_scope_name(const char *name, size_t length, bool *holder)
{
    static const char *const names[] = {"list",  "table",  "row",  "block", "quote",
                                        "title", "author", "item", "cell"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
    {
        if (strlen(names[i]) == length && !memcmp(name, names[i], length))
        {
            *holder = i > 1;
            return true;
        }
    }
    return false;
}

/* The body of `call`, a flow scope, when it holds `marker`: *found, and whether it is a `holder` of
 * paragraphs. */
static litryn_result scope_body(const litryn_source *source, const litryn_authored_result *a,
                                litryn_authored_handle call, litryn_authored_origin marker,
                                litryn_authored_handle *body, bool *holder, bool *found)
{
    *found = false;
    litryn_authored_node_info cn;
    litryn_authored_origin whole;
    TRY(litryn_authored_result_node(a, call, &cn));
    if (cn.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    TRY(node_whole(a, call, &whole));
    if (!holds(whole, marker))
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info info;
    size_t segments = 0;
    litryn_authored_origin name;
    char spelled[6];
    TRY(litryn_authored_result_construct(a, call, &info));
    if (!info.has_name ||
        litryn_authored_result_name_segment_count(a, info.name, &segments) != LITRYN_OK ||
        segments != 1 || litryn_authored_result_name_segment(a, info.name, 0, &name) != LITRYN_OK ||
        name.length < 3 || name.length > 6 || name.source_entry != 0 ||
        litryn_source_copy(source, litryn_source_revision(source), name.start, name.length,
                           spelled) != LITRYN_OK ||
        !flow_scope_name(spelled, name.length, holder))
    {
        return LITRYN_OK;
    }
    for (size_t e = 0; !*found && e < cn.entry_count; ++e)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(a, call, e, &entry));
        litryn_authored_node_info en;
        TRY(litryn_authored_result_node(a, entry.target, &en));
        TRY(node_whole(a, entry.target, &whole));
        if (en.kind == LITRYN_AUTHORED_CONTENT && holds(whole, marker))
        {
            *body = entry.target;
            *found = true;
        }
    }
    return LITRYN_OK;
}

/* The Content that owns `marker` among `content` and the bodies of the flow scopes
 * standing in its paragraphs (LANGUAGE §6: a text owner's text may be wrapped in blocks);
 * `content` itself when the marker is not inside one. */
static litryn_result block_content(const litryn_source *source, const litryn_authored_result *a,
                                   litryn_authored_handle content, litryn_authored_origin marker,
                                   litryn_authored_handle *out)
{
    *out = content;
    litryn_authored_handle at = content;
    for (unsigned depth = 0; depth < 32; ++depth)
    {
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(a, at, &n));
        bool deeper = false, holder = false;
        litryn_authored_handle body = litryn_authored_handle_null();
        for (size_t i = 0; !deeper && i < n.child_count; ++i)
        {
            litryn_authored_handle child;
            litryn_authored_origin whole;
            TRY(litryn_authored_result_child(a, at, i, &child));
            TRY(node_whole(a, child, &whole));
            if (!holds(whole, marker))
            {
                continue;
            }
            litryn_authored_node_info cn;
            TRY(litryn_authored_result_node(a, child, &cn));
            if (cn.kind != LITRYN_AUTHORED_PARAGRAPH)
            {
                TRY(scope_body(source, a, child, marker, &body, &holder, &deeper));
                continue;
            }
            for (size_t j = 0; !deeper && j < cn.child_count; ++j)
            {
                litryn_authored_handle call;
                TRY(litryn_authored_result_child(a, child, j, &call));
                TRY(scope_body(source, a, call, marker, &body, &holder, &deeper));
            }
        }
        if (!deeper)
        {
            return LITRYN_OK;
        }
        at = body;
        *out = holder ? body : *out;
    }
    return LITRYN_OK;
}

/* The body Content of the collected note whose text an occurrence is in, else null. A mark has
 * no descendants, so a note among the ancestors is a collected one. */
static litryn_result note_scope(const litryn_evaluated_snapshot *v,
                                const litryn_authored_result *authored, size_t occurrence,
                                size_t *visits, size_t cap, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    for (size_t at = occurrence; at < v->occurrence_count; at = v->occurrences[at].source.parent)
    {
        TRY(charge(visits, 1, cap));
        const litryn_content_occurrence *o = &v->occurrences[at].source;
        if (o->parent != SIZE_MAX && o->parent >= at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Parents precede their children. */
        }
        if (o->owner.domain != LITRYN_FLOW_AUTHORED ||
            !litryn_authored_handle_is_valid(o->authored))
        {
            continue;
        }
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(authored, o->authored, &info));
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            continue;
        }
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(authored, o->authored, &construct));
        if (construct.core_form != LITRYN_AUTHORED_CORE_NOTE)
        {
            continue;
        }
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(authored, o->authored, i, &entry));
            if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                *out = entry.target;
                return LITRYN_OK;
            }
        }
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

/* A note's mark, a \\ref, a \\page-number or a \\page-count written in this text: its generated
 * label (a mapping of its occurrence) is one inline object of its paragraph for editing
 * (LANGUAGE §5), owned by its construct, whose two ends are its stops; nothing inside the label
 * is one, and its bytes are never the label's. A note's label where the note is collected (the
 * marker its body hangs from, `marker`) stays read-only. *construct is null otherwise. */
static litryn_result field_object(const litryn_evaluated_snapshot *v,
                                  const litryn_authored_result *authored,
                                  const litryn_text_mapping *m, bool marker,
                                  litryn_authored_handle *construct, litryn_authored_origin *whole)
{
    *construct = litryn_authored_handle_null();
    if (m->owner.domain != LITRYN_FLOW_GENERATED || !m->logical_length ||
        m->owner.occurrence >= v->occurrence_count)
    {
        return LITRYN_OK;
    }
    const litryn_content_occurrence *o = &v->occurrences[m->owner.occurrence].source;
    if (o->owner.domain != LITRYN_FLOW_AUTHORED || o->invocation ||
        !litryn_authored_handle_is_valid(o->authored))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, o->authored, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info call;
    TRY(litryn_authored_result_construct(authored, o->authored, &call));
    const litryn_authored_core_form core = call.core_form;
    if (!call.complete ||
        (core != LITRYN_AUTHORED_CORE_NOTE && core != LITRYN_AUTHORED_CORE_REF &&
         core != LITRYN_AUTHORED_CORE_PAGE_NUMBER && core != LITRYN_AUTHORED_CORE_PAGE_COUNT &&
         core != LITRYN_AUTHORED_CORE_TODAY) ||
        (core == LITRYN_AUTHORED_CORE_NOTE && marker))
    {
        return LITRYN_OK;
    }
    TRY(node_whole(authored, o->authored, whole));
    if (whole->length && !whole->source_entry) /* Another file of a book: not this Source. */
    {
        *construct = o->authored;
    }
    return LITRYN_OK;
}

static litryn_authored_text_edit_request request(const litryn_evaluated_snapshot *v,
                                                 const litryn_source *source,
                                                 const litryn_syntax_tree *syntax,
                                                 const litryn_authored_result *authored,
                                                 litryn_authored_handle text)
{
    return (litryn_authored_text_edit_request){.source = source,
                                               .syntax = syntax,
                                               .result = authored,
                                               .source_id = v->identity.source_id,
                                               .expected_revision = v->identity.revision,
                                               .expected_length = v->identity.source_length,
                                               .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                               .target = text};
}

/* What answering a Text's admission reads and charges: one per capture, shared by its Texts. */
typedef struct text_answering
{
    litryn_allocator a;
    const litryn_evaluated_snapshot *v;
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *authored;
    litryn_forward_limits limits;
    const litryn_visual_admission *admission;
    size_t planner_bytes;
    const void **answers_domain;
    litryn_vector *given; /* Token and answer pairs, for the next capture. */
} text_answering;

/* Whether the Text a mapping holds is an editing target (*capable), with the note body it is
 * planned in when it stands in one (*noted) and its locator token when its answer is kept under
 * one (*token, zero for none). A direct Text's answer is taken from the story's last answers when
 * they are of this domain and lineage (verify queries and compares), and given to the next. */
static litryn_result text_answer(const text_answering *c, litryn_forward_targets *t,
                                 const litryn_evaluated_mapping *m, size_t occurrence, bool root,
                                 litryn_authored_handle scope, bool *capable,
                                 litryn_authored_handle *noted, litryn_u64 *token)
{
    const litryn_visual_admission *admission = c->admission;
    litryn_authored_text_edit_request r =
        request(c->v, c->source, c->syntax, c->authored, m->source.text);
    *noted = litryn_authored_handle_null();
    *token = 0;
    *capable = false;
    if (root)
    {
        TRY(note_scope(c->v, c->authored, occurrence, &t->visits, c->limits.visits, noted));
    }
    const litryn_authored_handle planned = litryn_authored_handle_is_valid(*noted) ? *noted : scope;
    litryn_authored_edit_capability cap;
    litryn_authored_edit_measurement work;
    /* Reserve both independently bounded planner traversal counters before querying, then charge
     * their actual visits. No query can overrun the remaining aggregate projection allowance. */
    size_t records = (c->limits.visits - t->visits) / 2;
    if (records > c->limits.planner_records)
    {
        records = c->limits.planner_records;
    }
    if (!records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result s = LITRYN_OK;
    /* A literal payload is its own bytes: a target with no structure to prove. The planner for it
     * (literal_edit in the session) needs none of the prose planner's evidence. */
    litryn_authored_text_fragment first;
    if (litryn_authored_result_text_fragment(c->authored, m->source.text, 0, &first) == LITRYN_OK &&
        first.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
    {
        cap = LITRYN_AUTHORED_EDIT_CAPABLE;
        work = (litryn_authored_edit_measurement){0};
    }
    else
    {
        struct
        {
            const void *domain;
            litryn_u64 token;
        } locator = {0};

        const bool keyed = admission->answers && root && admission->lineage && admission->locate &&
                           admission->locate(admission->locate_user, m->source.text,
                                             &locator.domain, &locator.token) &&
                           locator.token &&
                           (!*c->answers_domain || *c->answers_domain == locator.domain);
        const int kept = keyed && admission->previous &&
                                 admission->previous->lineage == admission->lineage &&
                                 admission->previous->domain == locator.domain
                             ? answer_of(admission->previous, locator.token)
                             : -1;
        if (kept >= 0 && !admission->verify_answers)
        {
            cap = kept ? LITRYN_AUTHORED_EDIT_CAPABLE : LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            work = (litryn_authored_edit_measurement){0};
            ++t->answers_kept;
        }
        else
        {
            litryn_authored_edit_selection selection;
            s = litryn_authored_content_text_query(
                c->a, &r,
                (litryn_authored_content_scope){
                    .content = planned, .records = records, .bytes = c->planner_bytes},
                &selection, &cap, &work);
            if (s == LITRYN_OK && kept >= 0 && (kept == 1) != (cap == LITRYN_AUTHORED_EDIT_CAPABLE))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT; /* A kept answer the query refutes. */
            }
        }
        if (s == LITRYN_OK && keyed)
        {
            *c->answers_domain = locator.domain;
            *token = locator.token;
            const litryn_u64 pair[2] = {locator.token,
                                        cap == LITRYN_AUTHORED_EDIT_CAPABLE ? 1u : 0u};
            s = litryn_vector_append(c->given, pair, 2);
        }
    }
    s = s == LITRYN_OK ? charge(&t->visits, work.authored_records_inspected, c->limits.visits) : s;
    s = s == LITRYN_OK ? charge(&t->visits, work.syntax_records_inspected, c->limits.visits) : s;
    s = s == LITRYN_OK ? charge(&t->planner_records, work.authored_records_inspected, SIZE_MAX) : s;
    s = s == LITRYN_OK ? charge(&t->planner_records, work.syntax_records_inspected, SIZE_MAX) : s;
    s = s == LITRYN_OK ? charge(&t->planner_bytes, work.context_bytes_inspected, SIZE_MAX) : s;
    *capable = s == LITRYN_OK && cap == LITRYN_AUTHORED_EDIT_CAPABLE;
    return s;
}

static bool target_equal(const litryn_forward_target *a, const litryn_forward_target *b)
{
    return a->authority == b->authority && a->occurrence == b->occurrence &&
           a->logical_start == b->logical_start && a->logical_length == b->logical_length &&
           litryn_authored_handle_equal(a->owner, b->owner) && a->kind == b->kind &&
           a->paragraph == b->paragraph && a->gap_position == b->gap_position &&
           a->marker_origin.source_entry == b->marker_origin.source_entry &&
           a->marker_origin.start == b->marker_origin.start &&
           a->marker_origin.length == b->marker_origin.length &&
           a->marker_origin.role == b->marker_origin.role &&
           a->marker_origin.occurrence == b->marker_origin.occurrence &&
           litryn_authored_handle_equal(a->scope, b->scope) && a->scoped == b->scoped &&
           a->token == b->token;
}

/* Whether two captures' targets are equal, field by field, read as their readers read them. */
static bool targets_equal(const litryn_forward_targets *x, const litryn_forward_targets *y)
{
    const size_t count = litryn_forward_target_count(x);
    if (count != litryn_forward_target_count(y) || x->held_targets != y->held_targets ||
        x->mapping_count != y->mapping_count || x->chunked != y->chunked ||
        x->authorities.length != y->authorities.length ||
        (x->spine ? x->spine->count : 0) != (y->spine ? y->spine->count : 0))
    {
        return false;
    }
    size_t hx = 0, hy = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_forward_target a = litryn_forward_target_at(x, &hx, i);
        const litryn_forward_target b = litryn_forward_target_at(y, &hy, i);
        if (!target_equal(&a, &b))
        {
            return false;
        }
    }
    hx = hy = 0;
    for (size_t i = 0; i < x->mapping_count; ++i)
    {
        if (litryn_forward_mapping_target(x, &hx, i) != litryn_forward_mapping_target(y, &hy, i))
        {
            return false;
        }
    }
    for (size_t i = 0; x->chunked && i <= x->spine->count; ++i)
    {
        if (litryn_forward_chunk_first(x, i) != litryn_forward_chunk_first(y, i))
        {
            return false;
        }
    }
    const litryn_visual_authority *p = x->authorities.data;
    const litryn_visual_authority *q = y->authorities.data;
    for (size_t i = 0; i < x->authorities.length; ++i)
    {
        if (p[i].kind != q[i].kind ||
            (p[i].kind == LITRYN_VISUAL_FORWARD_INPUT
                 ? p[i].scope.forward != q[i].scope.forward
                 : !litryn_authored_handle_equal(p[i].scope.content, q[i].scope.content)))
        {
            return false;
        }
    }
    return true;
}

/* The numbers chunk i of view `v` holds its targets relative to: its first target `target`. */
static litryn_forward_held held_at(const litryn_evaluated_snapshot *v, bool chunked, size_t i,
                                   size_t target)
{
    if (!chunked)
    {
        return (litryn_forward_held){.target = target};
    }
    return (litryn_forward_held){
        .target = target,
        .mapping = v->records.chunks[i].mapping,
        .occurrence = v->bases ? v->bases[i].occurrence : 0,
        .logical = v->records.chunks[i].logical,
        .source = v->bases ? v->bases[i].source : 0,
    };
}

/* `count` targets (absolute, the first numbered h->target) and the targets of `mapping_count`
 * mappings (absolute, SIZE_MAX none) as a chunk relative to `h`: none when it has neither. */
static litryn_result chunk_pack(litryn_allocator a, const litryn_forward_held *h,
                                const litryn_forward_target *targets, size_t count,
                                const size_t *mapped, size_t mapping_count,
                                litryn_forward_chunk **out)
{
    *out = NULL;
    if (!count && !mapping_count)
    {
        return LITRYN_OK;
    }
    litryn_forward_chunk *c;
    TRY(chunk_allocate(a, count, mapping_count, &c));
    for (size_t k = 0; k < count; ++k)
    {
        litryn_forward_target x = targets[k];
        x.occurrence -= h->occurrence; /* Modular: exact either way. */
        x.logical_start -= h->logical;
        if (x.kind == LITRYN_FORWARD_TARGET_OBJECT && !x.marker_origin.source_entry)
        {
            x.marker_origin.start -= (size_t)h->source;
            c->objects = true;
        }
        c->scoped |= x.scoped;
        c->authored |= x.authority != SIZE_MAX;
        const size_t owner = litryn_authored_handle_is_valid(x.owner) ? x.owner.index + 1u : 0;
        const size_t scope = litryn_authored_handle_is_valid(x.scope) ? x.scope.index + 1u : 0;
        c->top = owner > c->top ? owner : c->top;
        c->top = scope > c->top ? scope : c->top;
        c->targets[k] = x;
    }
    for (size_t k = 0; k < mapping_count; ++k)
    {
        const size_t m = mapped[k];
        c->mappings[k] = m == SIZE_MAX    ? NO_TARGET
                         : m >= h->target ? (litryn_i64)(m - h->target)
                                          : -(litryn_i64)(h->target - m);
        c->leans |= m != SIZE_MAX && m < h->target;
    }
    *out = c;
    return LITRYN_OK;
}

/* The Text an occurrence realizes in a view, when the target `x` held it in the view `was`: a kept
 * paragraph's Text is the node the same occurrence realizes now (its handle is this result's). */
static bool translated(const litryn_evaluated_snapshot *now, const litryn_evaluated_snapshot *was,
                       const litryn_forward_target *x, size_t shift, const litryn_edit_map *map,
                       const litryn_visual_admission *admission, const void *domain,
                       litryn_forward_target *out)
{
    /* Its occurrence now: moved by `shift` (modular), as its parent is. */
    const size_t o = x->occurrence + shift;
    if (x->occurrence >= was->occurrence_count || o >= now->occurrence_count)
    {
        return false;
    }
    if (x->kind == LITRYN_FORWARD_TARGET_OBJECT)
    {
        /* An object (a footnote's mark, a field, an inline object): its construct the same
         * node, its origin through the edit's map wherever it stands in the flow (NULL: not
         * known). */
        const litryn_content_occurrence *a = &was->occurrences[x->occurrence].source;
        const litryn_content_occurrence *b = &now->occurrences[o].source;
        size_t start = 0;
        const litryn_edit_side side =
            litryn_edit_map_side(map, LITRYN_EDIT_SOURCE, x->marker_origin.start, &start);
        if (x->scoped || x->token || x->marker_origin.source_entry ||
            (side != LITRYN_EDIT_BEFORE && side != LITRYN_EDIT_AFTER) ||
            !litryn_authored_handle_equal(x->owner, a->authored) ||
            a->owner.domain != b->owner.domain || a->parent == SIZE_MAX ||
            a->parent + shift != b->parent || a->call != b->call ||
            !litryn_authored_handle_equal(a->authored, b->authored))
        {
            return false;
        }
        *out = *x;
        out->occurrence = o;
        out->marker_origin.start = start;
        return true;
    }
    if (x->kind != LITRYN_FORWARD_TARGET_TEXT ||
        !litryn_authored_handle_equal(was->occurrences[x->occurrence].source.authored, x->owner))
    {
        return false;
    }
    const litryn_content_occurrence *a = &was->occurrences[x->occurrence].source;
    const litryn_content_occurrence *b = &now->occurrences[o].source;
    if (a->owner.domain != b->owner.domain || a->parent == SIZE_MAX ||
        a->parent + shift != b->parent || a->call != b->call)
    {
        return false; /* Not the same place in the realized tree. */
    }
    *out = *x;
    out->occurrence = o;
    out->owner = now->occurrences[o].source.authored;
    if (!litryn_authored_handle_is_valid(out->owner))
    {
        return false;
    }
    /* A kept answer's token is its Text's now: a Text lowered again holds a new one. */
    const void *at = NULL;
    litryn_u64 token = 0;
    const bool keyed = admission->answers && admission->locate &&
                       admission->locate(admission->locate_user, out->owner, &at, &token) &&
                       token && at == domain;
    out->token = keyed ? token : 0;
    return keyed == !!x->token;
}

/* The walk over a view's mappings that makes its targets (litryn_visual_targets_create), as one
 * mapping reads what those before it made: each occurrence's target (SIZE_MAX none yet, SIZE_MAX
 * - 1 a Text checked and not a target), the paragraph holding the mapping and the Content of the
 * authority last read. */
typedef struct mapping_walk
{
    const text_answering *c;
    bool read_only, direct_source;
    size_t capacity;
    /* The targets being made (`out`, the first numbered `target_base`), and the target of each
     * mapping from `mapping_base` (`mapped`). */
    litryn_vector *out;
    size_t *mapped;
    size_t target_base, mapping_base;
    /* Each occurrence's target in `out` (SIZE_MAX none yet, SIZE_MAX - 1 a Text checked and not
     * a target): by occurrence in `index`, else (NULL) as pairs of occurrence and target in
     * `pairs`, the few one chunk holds. */
    size_t *index;
    litryn_vector *pairs;
    size_t at, paragraph_at, content_of;
    litryn_authored_handle scope;
} mapping_walk;

/* Mapping i's target, made or lengthened, in t's mappings: SIZE_MAX when it is none. */
static litryn_result mapping_target(mapping_walk *w, litryn_forward_targets *t, size_t i)
{
    const litryn_evaluated_snapshot *v = w->c->v;
    const litryn_authored_result *authored = w->c->authored;
    size_t *mapped = &w->mapped[i - w->mapping_base];
    *mapped = SIZE_MAX;
    litryn_vector *out = w->out;
    const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(v, &w->at, i);
    const litryn_evaluated_mapping *m = &mapping;
    TRY(charge(&t->visits, 1, w->c->limits.visits));
    /* The paragraph holding this mapping, if any: a field's label in a list marker's is a
     * collected note's. */
    while (w->paragraph_at < v->paragraph_count &&
           v->paragraphs[w->paragraph_at].first_mapping +
                   v->paragraphs[w->paragraph_at].mapping_count <=
               i)
    {
        ++w->paragraph_at;
    }
    litryn_authored_handle field = litryn_authored_handle_null();
    litryn_authored_origin field_whole = {0};
    if (!w->read_only)
    {
        TRY(field_object(v, authored, &m->source,
                         w->paragraph_at < v->paragraph_count &&
                             v->paragraphs[w->paragraph_at].first_mapping <= i &&
                             v->paragraphs[w->paragraph_at].list_marker,
                         &field, &field_whole));
    }
    const bool is_field = litryn_authored_handle_is_valid(field);
    if (w->read_only ||
        (!is_field && (m->source.owner.domain != LITRYN_FLOW_AUTHORED ||
                       !litryn_authored_handle_is_valid(m->source.text) ||
                       m->source.origin.source_entry != 0))) /* Another file of a book. */
    {
        return LITRYN_OK;
    }
    const bool root = w->direct_source && m->forward == SIZE_MAX && m->component == SIZE_MAX;
    if (!root && (m->forward == SIZE_MAX ||
                  v->forwards[m->forward].state != LITRYN_EVALUATED_FORWARD_UNIQUE))
    {
        return LITRYN_OK;
    }
    const size_t authority = root ? v->forward_count : m->forward;
    /* An authority's content depends on the authority alone: found once for a run of mappings
     * under it (almost every mapping of a story is under one). */
    if (authority != w->content_of)
    {
        TRY(litryn_visual_authority_content(t, v, authored, authority, &w->scope));
        w->content_of = authority;
    }
    const size_t occurrence = m->source.owner.occurrence;
    if (occurrence >= v->occurrence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (is_field)
    {
        /* A label of several mappings (several scalars, or two sharing one displayed unit, as
         * spaces a copied title collapses) is one object. */
        litryn_forward_target *last =
            out->length ? &((litryn_forward_target *)out->data)[out->length - 1] : NULL;
        const size_t last_end = last ? last->logical_start + last->logical_length : 0;
        if (last && last->kind == LITRYN_FORWARD_TARGET_OBJECT && last->occurrence == occurrence &&
            litryn_authored_handle_equal(last->owner, field) &&
            m->source.logical_start >= last->logical_start && m->source.logical_start <= last_end)
        {
            const size_t end = m->source.logical_start + m->source.logical_length;
            last->logical_length = (end > last_end ? end : last_end) - last->logical_start;
            *mapped = w->target_base + out->length - 1;
            return LITRYN_OK;
        }
        if (w->target_base + out->length == w->capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_forward_target target = {.authority = authority,
                                              .occurrence = occurrence,
                                              .logical_start = m->source.logical_start,
                                              .logical_length = m->source.logical_length,
                                              .owner = field,
                                              .kind = LITRYN_FORWARD_TARGET_OBJECT,
                                              .marker_origin = field_whole};
        *mapped = w->target_base + out->length;
        return litryn_vector_append(out, &target, 1);
    }
    if (m->source.role == LITRYN_TEXT_ITEM_OBJECT)
    {
        /* An inline object (LANGUAGE §5): a target of its own, owned by its construct; its two
         * ends are its stops, and its planner proves what an edit there may do. */
        if (w->target_base + out->length == w->capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_forward_target target = {.authority = authority,
                                              .occurrence = occurrence,
                                              .logical_start = m->source.logical_start,
                                              .logical_length = m->source.logical_length,
                                              .owner = m->source.text,
                                              .kind = LITRYN_FORWARD_TARGET_OBJECT,
                                              .marker_origin = m->source.origin};
        *mapped = w->target_base + out->length;
        return litryn_vector_append(out, &target, 1);
    }
    size_t *index = w->index ? &w->index[occurrence] : NULL;
    for (size_t k = 0; !index && k < w->pairs->length; k += 2)
    {
        size_t *pair = (size_t *)w->pairs->data + k;
        index = pair[0] == occurrence ? &pair[1] : NULL;
    }
    if (!index)
    {
        const size_t pair[2] = {occurrence, SIZE_MAX};
        TRY(litryn_vector_append(w->pairs, pair, 2));
        index = (size_t *)w->pairs->data + w->pairs->length - 1;
    }
    if (*index == SIZE_MAX)
    {
        *index = SIZE_MAX - 1;
        bool capable = false;
        litryn_authored_handle noted = litryn_authored_handle_null();
        litryn_u64 token = 0;
        TRY(text_answer(w->c, t, m, occurrence, root, w->scope, &capable, &noted, &token));
        if (!capable)
        {
            return LITRYN_OK;
        }
        if (w->target_base + out->length == w->capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *index = out->length;
        const litryn_forward_target target = {.authority = authority,
                                              .occurrence = occurrence,
                                              .logical_start = m->source.logical_start,
                                              .owner = m->source.text,
                                              .scope = noted,
                                              .scoped = litryn_authored_handle_is_valid(noted),
                                              .token = token};
        TRY(litryn_vector_append(out, &target, 1));
    }
    if (*index == SIZE_MAX - 1)
    {
        return LITRYN_OK;
    }
    litryn_forward_target *target = &((litryn_forward_target *)out->data)[*index];
    if (target->authority != authority ||
        !litryn_authored_handle_equal(target->owner, m->source.text))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t end = m->source.logical_start + m->source.logical_length;
    if (end > target->logical_start + target->logical_length)
    {
        target->logical_length = end - target->logical_start;
    }
    *mapped = w->target_base + *index;
    return LITRYN_OK;
}

/* The chunk the targets of the story's last capture were made from that this capture's chunk i
 * replaces (litryn_visual_local): *j that chunk and *moved how far its occurrences moved, or false
 * when chunk i is made again. */
static bool chunk_kept(const litryn_visual_local *local, size_t i, size_t *j, size_t *moved)
{
    *moved = 0;
    /* Made again alone: a search of the ascending list. */
    size_t lo = 0;
    size_t hi = local->made_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (local->made[mid] < i)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo < local->made_count && local->made[lo] == i)
    {
        return false;
    }
    /* The runs beginning at or before it: [0, lo). */
    const litryn_evaluated_run *r = local->runs;
    lo = 0;
    hi = local->run_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (r[mid].first <= i)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo && i < r[lo - 1].first + r[lo - 1].count)
    {
        return false;
    }
    *j = i;
    if (lo)
    {
        *j = r[lo - 1].was_first + r[lo - 1].was_count + (i - r[lo - 1].first - r[lo - 1].count);
        *moved = r[lo - 1].occurrences;
    }
    return true;
}

/* Kept chunk `k` of the last view `x`, held at `h` of this view `v`: as it is when every Text it
 * holds is the node its occurrence realizes now and each object's origin moved as its chunk's
 * (*out k itself, held once more), else made again from the last targets moved (translated), or
 * NULL in *out when they cannot be. */
static litryn_result chunk_kept_held(const text_answering *c, litryn_forward_targets *t,
                                     const litryn_evaluated_snapshot *v,
                                     const litryn_evaluated_snapshot *x,
                                     const litryn_forward_held *was, const litryn_forward_held *h,
                                     const void *domain_of, litryn_forward_chunk **out)
{
    *out = NULL;
    litryn_forward_chunk *k = was->chunk;
    const litryn_visual_local *local = c->admission->local;
    bool same = !k || !k->scoped;
    /* A note body's Texts are another item's nodes, its scope read again (note_scope). */
    for (size_t q = 0; k && same && q < k->target_count; ++q)
    {
        const litryn_forward_target *r = &k->targets[q];
        const size_t o = h->occurrence + r->occurrence;
        const size_t then = was->occurrence + r->occurrence;
        /* Its Text the node its occurrence realizes now, at the same place in the tree. */
        same =
            r->kind == LITRYN_FORWARD_TARGET_TEXT
                ? o < v->occurrence_count && then < x->occurrence_count &&
                      litryn_authored_handle_equal(v->occurrences[o].source.authored, r->owner) &&
                      litryn_authored_handle_equal(x->occurrences[then].source.authored,
                                                   r->owner) &&
                      x->occurrences[then].source.parent != SIZE_MAX &&
                      x->occurrences[then].source.parent + (o - then) ==
                          v->occurrences[o].source.parent &&
                      x->occurrences[then].source.call == v->occurrences[o].source.call &&
                      x->occurrences[then].source.owner.domain ==
                          v->occurrences[o].source.owner.domain
                : r->kind != LITRYN_FORWARD_TARGET_OBJECT || !local->map ||
                      r->marker_origin.source_entry;
        /* A Text's token is its node's storage: an item lowered again whose chunks the view
         * kept (a list's other items, a note's body) gave its Texts other ones. */
        if (same && r->kind == LITRYN_FORWARD_TARGET_TEXT && r->token)
        {
            const void *at = NULL;
            litryn_u64 token = 0;
            same = c->admission->locate &&
                   c->admission->locate(c->admission->locate_user, r->owner, &at, &token) &&
                   token == r->token && at == domain_of;
        }
        if (same && r->kind == LITRYN_FORWARD_TARGET_OBJECT && !r->marker_origin.source_entry)
        {
            size_t start = 0;
            const litryn_edit_side side =
                litryn_edit_map_side(local->map, LITRYN_EDIT_SOURCE,
                                     (size_t)was->source + r->marker_origin.start, &start);
            same = (side == LITRYN_EDIT_BEFORE || side == LITRYN_EDIT_AFTER) &&
                   start == (size_t)h->source + r->marker_origin.start;
        }
    }
    if (same)
    {
        chunk_hold(k);
        *out = k;
        return LITRYN_OK;
    }
    /* Its nodes renamed or its objects moved apart: each target moved as a full capture would
     * find it. */
    litryn_vector moved;
    TRY(litryn_vector_init(&moved, c->a, sizeof(litryn_forward_target),
                           _Alignof(litryn_forward_target)));
    litryn_vector mapped;
    litryn_result s = litryn_vector_init(&mapped, c->a, sizeof(size_t), _Alignof(size_t));
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&moved, k->target_count) : s;
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&mapped, k->mapping_count) : s;
    bool fits = s == LITRYN_OK;
    const size_t shift = h->occurrence - was->occurrence; /* Modular. */
    for (size_t q = 0; fits && q < k->target_count; ++q)
    {
        litryn_forward_target now;
        const litryn_forward_target then = absolute(was, k->targets[q]);
        fits = translated(v, x, &then, shift, local->map, c->admission, domain_of, &now);
        now.logical_start += h->logical - was->logical;
        if (fits && now.scoped)
        {
            s = note_scope(v, c->authored, now.occurrence, &t->visits, c->limits.visits,
                           &now.scope);
            fits = s == LITRYN_OK && litryn_authored_handle_is_valid(now.scope);
        }
        (void)litryn_vector_append(&moved, &now, 1); /* Reserved. */
    }
    for (size_t q = 0; fits && q < k->mapping_count; ++q)
    {
        const size_t m =
            k->mappings[q] == NO_TARGET ? SIZE_MAX : h->target + (size_t)k->mappings[q];
        (void)litryn_vector_append(&mapped, &m, 1); /* Reserved. */
    }
    if (fits)
    {
        s = chunk_pack(c->admission->records, h, moved.data, moved.length, mapped.data,
                       mapped.length, out);
    }
    litryn_vector_destroy(&mapped);
    litryn_vector_destroy(&moved);
    return s;
}

/* Whether the local edit's runs lie in both views, ascending and apart, and make the last view's
 * paragraphs this one's. */
static bool runs_fit(const litryn_visual_local *local, const litryn_evaluated_snapshot *v,
                     const litryn_evaluated_snapshot *x)
{
    size_t grown = x->paragraph_count; /* Modular: exact. */
    size_t moved = 0;                  /* Modular. */
    for (size_t k = 0; k < local->run_count; ++k)
    {
        const litryn_evaluated_run *r = &local->runs[k];
        if (r->first > v->paragraph_count || r->count > v->paragraph_count - r->first ||
            r->was_first > x->paragraph_count || r->was_count > x->paragraph_count - r->was_first ||
            r->first != r->was_first + moved ||
            (k && r->first < local->runs[k - 1].first + local->runs[k - 1].count))
        {
            return false;
        }
        moved += r->count - r->was_count;
        grown += r->count - r->was_count;
    }
    return grown == v->paragraph_count;
}

/* An edit's targets (litryn_visual_local): the story's last chunks of targets held for every
 * chunk the edit kept, and each chunk it made again made as a full capture makes it
 * (mapping_target). Every last target must be one of a chunk's mappings, a chunk holding a Text
 * begun in the one before it kept only after that one kept, and every Text made answered as
 * capable. *taken is false, and *t, the given answers and every counter as they were, when the
 * last ones cannot be taken. */
static litryn_result chunks_taken(const text_answering *c, litryn_forward_targets *t,
                                  mapping_walk *w, bool *taken)
{
    *taken = false;
    const litryn_visual_admission *admission = c->admission;
    const litryn_visual_local *local = admission->local;
    const litryn_forward_targets *prev = local->previous;
    const litryn_evaluated_snapshot *v = c->v;
    const litryn_evaluated_snapshot *x = local->view;
    const size_t chunks = v->paragraph_count + 1;
    const size_t was_chunks = x ? x->paragraph_count + 1 : 0;
    if (!prev || !x || !prev->spine || !prev->chunked || prev->spine->count != was_chunks ||
        prev->extras.length || v->records.chunk_count != chunks ||
        x->records.chunk_count != was_chunks || v->forward_count || x->forward_count ||
        prev->mapping_count != x->mapping_count || prev->authorities.length != 1 ||
        t->authorities.length != 1 || !runs_fit(local, v, x))
    {
        return LITRYN_OK;
    }
    /* Answers are taken whole: those the last capture gave, of this lineage, each a capable one
     * for a token of its targets and none else. */
    const litryn_visual_answers *was_answers = admission->previous;
    if (admission->answers &&
        (!was_answers || !admission->lineage || was_answers->lineage != admission->lineage ||
         (!was_answers->spine && !was_answers->exact)))
    {
        return LITRYN_OK;
    }
    /* The last chunks are held only where both captures keep them in one lasting allocator. */
    const litryn_allocator held_by = admission->records;
    if (!held_by.allocate || prev->spine->allocator.allocate != held_by.allocate ||
        prev->spine->allocator.user != held_by.user)
    {
        return LITRYN_OK;
    }
    const void *domain_of = was_answers ? was_answers->domain : NULL;
    const size_t visits = t->visits, kept = t->answers_kept, records = t->planner_records,
                 bytes = t->planner_bytes, given = c->given->length;
    const void *domain = *c->answers_domain;
    litryn_forward_spine *spine = NULL;
    litryn_vector out = {0}, mapped = {0}, index = {0};
    litryn_result s = spine_allocate(held_by, chunks, &spine);
    s = s == LITRYN_OK ? litryn_vector_init(&out, c->a, sizeof(litryn_forward_target),
                                            _Alignof(litryn_forward_target))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&mapped, c->a, sizeof(size_t), _Alignof(size_t)) : s;
    s = s == LITRYN_OK ? litryn_vector_init(&index, c->a, sizeof(size_t), _Alignof(size_t)) : s;
    bool fits = true;
    size_t total = 0, moved_targets = 0;
    size_t kept_from = SIZE_MAX;       /* The last chunk chunk i - 1 was kept from. */
    size_t last_occurrence = SIZE_MAX; /* The last target's so far. */
    for (size_t i = 0; fits && s == LITRYN_OK && i < chunks; ++i)
    {
        litryn_forward_held h = held_at(v, true, i, total);
        const size_t m1 = i + 1 < chunks ? v->records.chunks[i + 1].mapping : v->mapping_count;
        size_t j = 0;
        size_t moved = 0;
        if (chunk_kept(local, i, &j, &moved))
        {
            const litryn_forward_held *was = &prev->spine->held[j];
            /* Its occurrences moved as the edit moved them, its text as its chunk's. */
            h.occurrence = was->occurrence + moved;
            const litryn_forward_chunk *k = was->chunk;
            fits = (k ? k->mapping_count : 0) == m1 - h.mapping &&
                   (!k || !k->target_count || i < v->paragraph_count) &&
                   (!k || !k->leans || (i && kept_from + 1 == j)) &&
                   (!k || !k->objects || local->map);
            s = fits ? chunk_kept_held(c, t, v, x, was, &h, domain_of, &h.chunk) : s;
            fits = fits && (!k || h.chunk);
            total += h.chunk ? h.chunk->target_count : 0;
            moved_targets += h.chunk ? h.chunk->target_count : 0;
            spine->held[i] = held_view(h);
            ++t->work.copied;
            kept_from = j;
            if (h.chunk && h.chunk->target_count)
            {
                last_occurrence =
                    h.occurrence + h.chunk->targets[h.chunk->target_count - 1].occurrence;
            }
            continue;
        }
        kept_from = SIZE_MAX;
        /* Made as a full capture makes it, its Texts its own: none the target before it holds
         * (a Text begun in the chunk before) or the next kept chunk's first. */
        out.length = 0;
        index.length = 0;
        s = litryn_vector_reserve_exact(&mapped, m1 - h.mapping);
        if (s != LITRYN_OK)
        {
            break;
        }
        mapped.length = m1 - h.mapping;
        *w = (mapping_walk){.c = w->c,
                            .read_only = w->read_only,
                            .direct_source = w->direct_source,
                            .capacity = w->capacity,
                            .out = &out,
                            .mapped = mapped.data,
                            .target_base = total,
                            .mapping_base = h.mapping,
                            .pairs = &index,
                            .at = i,
                            .paragraph_at = i < v->paragraph_count ? i : v->paragraph_count,
                            .content_of = SIZE_MAX};
        for (size_t k = h.mapping; s == LITRYN_OK && k < m1; ++k)
        {
            s = mapping_target(w, t, k);
        }
        fits = s == LITRYN_OK;
        const litryn_forward_target *made = out.data;
        size_t next_kept = 0;
        size_t next_moved = 0;
        size_t next_occurrence = SIZE_MAX;
        if (fits && i + 1 < chunks && chunk_kept(local, i + 1, &next_kept, &next_moved))
        {
            const litryn_forward_held *n = &prev->spine->held[next_kept];
            if (n->chunk && n->chunk->target_count)
            {
                next_occurrence = n->chunk->targets[0].occurrence + n->occurrence + next_moved;
            }
        }
        for (size_t k = 0; fits && k < out.length; ++k)
        {
            fits = made[k].kind != LITRYN_FORWARD_TARGET_TEXT ||
                   (made[k].occurrence != last_occurrence && made[k].occurrence != next_occurrence);
        }
        size_t *to = mapped.data;
        for (size_t k = 0; fits && k < mapped.length; ++k)
        {
            fits = to[k] == SIZE_MAX || to[k] >= total;
            if (fits && to[k] != SIZE_MAX && !made[to[k] - total].logical_length)
            {
                to[k] = SIZE_MAX; /* Empty or suppressed: no target. */
            }
        }
        s = fits ? chunk_pack(held_by, &h, made, out.length, to, mapped.length, &h.chunk) : s;
        last_occurrence = out.length ? made[out.length - 1].occurrence : last_occurrence;
        total += out.length;
        t->work.made += out.length;
        spine->held[i] = held_view(h);
    }
    litryn_vector_destroy(&index);
    litryn_vector_destroy(&mapped);
    litryn_vector_destroy(&out);
    /* The Texts made, each answered as capable: the held answers are every answer the full
     * capture's table would hold. */
    const litryn_u64 *pairs = c->given->data;
    for (size_t k = given; fits && k < c->given->length; k += 2)
    {
        fits = pairs[k + 1] == 1;
    }
    fits = fits && (!admission->answers || c->given->length == given || !domain_of ||
                    domain_of == *c->answers_domain);
    if (s == LITRYN_OK && fits)
    {
        /* What the full capture charges for its passes, with every other Text's answer kept. */
        const size_t passes[] = {1, v->mapping_count, v->paragraph_count, v->mapping_count};
        for (size_t k = 0; s == LITRYN_OK && k < sizeof(passes) / sizeof(*passes); ++k)
        {
            s = charge(&t->visits, passes[k], c->limits.visits);
        }
    }
    if (s == LITRYN_OK && fits)
    {
        if (admission->answers)
        {
            spine->references += 1;
            *admission->answers =
                (litryn_visual_answers){.allocator = c->a,
                                        .lineage = admission->lineage,
                                        .domain = domain_of ? domain_of : *c->answers_domain,
                                        .exact = true,
                                        .spine = spine};
        }
        t->spine = spine;
        t->held_targets = total;
        t->mapping_count = v->mapping_count;
        t->chunked = true;
        t->answers_kept += moved_targets;
        t->taken = moved_targets;
        *taken = true;
        return LITRYN_OK;
    }
    spine_drop(spine);
    /* Not taken: as it was. */
    t->work = (litryn_stage_count){0};
    t->visits = visits;
    t->answers_kept = kept;
    t->planner_records = records;
    t->planner_bytes = bytes;
    c->given->length = given;
    *c->answers_domain = domain;
    return s;
}

litryn_result
litryn_visual_targets_create(litryn_allocator a, const litryn_evaluated_view *view,
                             const litryn_source *source, const litryn_syntax_tree *syntax,
                             const litryn_authored_result *authored, litryn_forward_limits limits,
                             litryn_visual_admission admission, litryn_forward_targets *out)
{
    if (!out || !syntax || !limits.targets || !limits.mappings || !limits.visits ||
        !limits.blank_targets || !limits.gap_targets || !limits.storage_bytes ||
        !limits.planner_records || !limits.planner_bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v;
    litryn_vector given = {0}; /* Token and answer pairs, for the next capture. */
    const void *answers_domain = NULL;
    litryn_result s = litryn_evaluated_get(view, &v);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&given, a, sizeof(litryn_u64), _Alignof(litryn_u64));
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = association(&v, source, authored);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (admission.kind < LITRYN_VISUAL_ADMIT_FORWARDED ||
        admission.kind > LITRYN_VISUAL_ADMIT_READ_ONLY ||
        (admission.kind != LITRYN_VISUAL_ADMIT_STORY && (admission.publishing || admission.story)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle admitted_content = litryn_authored_handle_null();
    bool margin_text = false, footer = false;
    if (admission.kind == LITRYN_VISUAL_ADMIT_STORY)
    {
        litryn_publishing_view model;
        s = litryn_publishing_get(admission.publishing, &model);
        /* Repeated text is admitted only as the header or footer its page shows written there. */
        if (s != LITRYN_OK || admission.story >= model.story_count ||
            (model.stories[admission.story].instance &&
             !litryn_publishing_margin_text_written(&model, admission.story)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        margin_text = model.stories[admission.story].instance != 0;
        footer = model.stories[admission.story].margin_text == LITRYN_PUBLISHING_FOOTER_TEXT;
        s = litryn_publishing_bind(admission.publishing, source, v.identity.source_id, authored,
                                   admission.story, &admitted_content);
        litryn_authored_origin story_whole = {0};
        if (s == LITRYN_OK)
        {
            s = litryn_edit_node_whole(authored, admitted_content, &story_whole);
        }
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (story_whole.source_entry != 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: shown read-only. */
        }
    }
    if ((admission.kind == LITRYN_VISUAL_ADMIT_STORY &&
         (v.story_source != source || v.story_authored != authored ||
          !litryn_authored_handle_equal(v.story_content, admitted_content))))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const bool read_only = admission.kind == LITRYN_VISUAL_ADMIT_READ_ONLY;
    const bool direct_source = !read_only && admission.kind != LITRYN_VISUAL_ADMIT_FORWARDED;
    if (v.mapping_count > limits.mappings || v.occurrence_count > limits.visits ||
        v.mapping_count > limits.visits - v.occurrence_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t capacity = v.occurrence_count < limits.targets ? v.occurrence_count : limits.targets;
    if (capacity > limits.storage_bytes / sizeof(litryn_forward_target))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t remaining = limits.storage_bytes - capacity * sizeof(litryn_forward_target);
    if (v.forward_count == SIZE_MAX || v.forward_count + (direct_source ? 1u : 0u) > limits.targets)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t authority_count = read_only ? 0 : v.forward_count + (direct_source ? 1u : 0u);
    if (authority_count > remaining / sizeof(litryn_visual_authority))
    {
        return LITRYN_ERROR_LIMIT;
    }
    remaining -= authority_count * sizeof(litryn_visual_authority);
    if (v.mapping_count > remaining / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    remaining -= v.mapping_count * sizeof(size_t);
    if (v.paragraph_count > remaining / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    remaining -= v.paragraph_count * sizeof(size_t);
    if (v.occurrence_count > remaining / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    remaining -= v.occurrence_count * sizeof(size_t);
    if (v.forward_count && v.occurrence_count > remaining / sizeof(placement))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t placement_bytes = v.forward_count ? v.occurrence_count * sizeof(placement) : 0;
    remaining -= placement_bytes;
    /* Scoped acquisition owns at most one fragment array and one source copy,
     * each separately bounded by planner_bytes; they overlap the retained index. */
    /* An allowance beyond what remains is only what remains (DEVELOPMENT "No artificial limits").
     */
    const size_t planner_bytes =
        limits.planner_bytes < remaining / 2 ? limits.planner_bytes : remaining / 2;
    if (!planner_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_forward_targets t = {.identity = v.identity,
                                .view = view,
                                .visits = v.occurrence_count,
                                .mapping_count = v.mapping_count,
                                .story_source = v.story_source,
                                .story_authored = v.story_authored,
                                .story_content = v.story_content};
    const bool chunked = v.paragraph_count && v.records.chunk_count == v.paragraph_count + 1;
    t.chunked = chunked;
    litryn_vector flat = {0};        /* The targets made at mappings, before they are chunked. */
    litryn_vector mapped_flat = {0}; /* Each mapping's target in `flat`. */
    litryn_vector firsts = {0};      /* Each chunk's first target in `flat`, then their count. */
    litryn_vector occurrences = {0};
    placement *positions = NULL;
    litryn_visual_answers previous_table = {0}; /* The last held answers as a full capture asks. */
    s = litryn_vector_init(&t.extras, a, sizeof(litryn_forward_target),
                           _Alignof(litryn_forward_target));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&t.authorities, a, sizeof(litryn_visual_authority),
                               _Alignof(litryn_visual_authority));
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&t.authorities, authority_count);
    }
    for (size_t i = 0; s == LITRYN_OK && i < authority_count; ++i)
    {
        s = charge(&t.visits, 1, limits.visits);
        litryn_visual_authority authority = {.kind = LITRYN_VISUAL_FORWARD_INPUT,
                                             .scope.forward = i};
        if (s == LITRYN_OK && i == v.forward_count)
        {
            authority.kind = margin_text ? LITRYN_VISUAL_MARGIN_TEXT : LITRYN_VISUAL_DIRECT_STORY;
            authority.footer = footer;
            authority.scope.content = admitted_content;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&t.authorities, &authority, 1);
        }
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&flat, a, sizeof(litryn_forward_target),
                               _Alignof(litryn_forward_target));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&mapped_flat, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&firsts, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&occurrences, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s != LITRYN_OK)
    {
        goto done;
    }
    const text_answering answering = {.a = a,
                                      .v = &v,
                                      .source = source,
                                      .syntax = syntax,
                                      .authored = authored,
                                      .limits = limits,
                                      .admission = &admission,
                                      .planner_bytes = planner_bytes,
                                      .answers_domain = &answers_domain,
                                      .given = &given};
    mapping_walk walk = {.c = &answering,
                         .read_only = read_only,
                         .direct_source = direct_source,
                         .capacity = capacity,
                         .content_of = SIZE_MAX};
    if (admission.local && !read_only && direct_source && chunked)
    {
        bool taken = false;
        s = chunks_taken(&answering, &t, &walk, &taken);
        if (s == LITRYN_OK && taken && admission.verify_answers)
        {
            /* The independent check: the same capture made in full. */
            litryn_visual_answers answers = {0};
            litryn_forward_targets full = {0};
            litryn_visual_admission whole = admission;
            whole.local = NULL;
            whole.answers = admission.answers ? &answers : NULL;
            s = litryn_visual_targets_create(a, view, source, syntax, authored, limits, whole,
                                             &full);
            if (s == LITRYN_OK && !targets_equal(&t, &full))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_forward_targets_destroy(&full);
            litryn_visual_answers_destroy(&answers);
        }
        if (s != LITRYN_OK || taken)
        {
            goto done;
        }
    }
    if (admission.previous && admission.previous->spine)
    {
        s = answers_table(a, admission.previous, &previous_table);
        admission.previous = &previous_table;
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&flat, capacity);
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&mapped_flat, v.mapping_count);
    }
    if (s == LITRYN_OK && chunked)
    {
        s = reserve(&firsts, v.records.chunk_count + 1);
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&occurrences, v.occurrence_count);
    }
    if (s == LITRYN_OK && placement_bytes)
    {
        s = litryn_allocate(a, placement_bytes, _Alignof(placement), (void **)&positions);
    }
    if (s == LITRYN_OK && positions)
    {
        s = logical_positions(&v, positions, &t.placement_visits, limits.visits - t.visits);
        if (s == LITRYN_OK)
        {
            s = charge(&t.visits, t.placement_visits, limits.visits);
        }
        t.placement_bytes = placement_bytes;
    }
    if (s != LITRYN_OK)
    {
        goto done;
    }
    occurrences.length = v.occurrence_count;
    mapped_flat.length = v.mapping_count;
    walk = (mapping_walk){.c = &answering,
                          .read_only = read_only,
                          .direct_source = direct_source,
                          .capacity = capacity,
                          .out = &flat,
                          .mapped = mapped_flat.data,
                          .index = occurrences.data,
                          .content_of = SIZE_MAX};
    size_t *index = occurrences.data;
    for (size_t i = 0; i < v.occurrence_count; ++i)
    {
        index[i] = SIZE_MAX;
    }
    size_t chunk = 0; /* The next chunk whose first target is to be recorded. */
    size_t *chunk_targets = firsts.data;
    for (size_t i = 0; i < v.mapping_count; ++i)
    {
        while (chunked && chunk < v.records.chunk_count && v.records.chunks[chunk].mapping <= i)
        {
            chunk_targets[chunk++] = flat.length;
        }
        s = mapping_target(&walk, &t, i);
        if (s != LITRYN_OK)
        {
            goto done;
        }
    }
    while (chunked && chunk <= v.records.chunk_count)
    {
        chunk_targets[chunk++] = flat.length;
    }
    firsts.length = chunked ? v.records.chunk_count + 1 : 0;
    for (size_t i = 0; i < v.paragraph_count; ++i)
    {
        s = charge(&t.visits, 1, limits.visits);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        const litryn_text_paragraph *p = &v.paragraphs[i];
        /* A figure's object paragraph shares the record but is never a caret target. */
        if (read_only || p->object ||
            (p->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && !p->transient))
        {
            continue;
        }
        if (p->identity.occurrence >= v.occurrence_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        const size_t forward = v.occurrences[p->identity.occurrence].forward;
        const bool root = direct_source && forward == SIZE_MAX &&
                          v.occurrences[p->identity.occurrence].component == SIZE_MAX;
        if (!root &&
            (forward == SIZE_MAX || v.forwards[forward].state != LITRYN_EVALUATED_FORWARD_UNIQUE))
        {
            continue;
        }
        const size_t authority = root ? v.forward_count : forward;
        if (p->transient && !p->marker_origin.length)
        {
            /* The empty body itself is the target: a gap, not a source marker. */
            if (flat.length + t.extras.length == capacity ||
                t.blank_targets == limits.blank_targets)
            {
                s = LITRYN_ERROR_LIMIT;
                goto done;
            }
            const litryn_authored_handle story = p->owner;
            litryn_authored_text_edit_request r = request(&v, source, syntax, authored, story);
            r.target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
            litryn_authored_paragraph_gap gap;
            litryn_authored_edit_capability cap;
            litryn_authored_edit_measurement work;
            s = litryn_authored_content_gap_query(
                &r,
                (litryn_authored_content_scope){.content = story,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                0, &gap, &cap, &work);
            if (s != LITRYN_OK)
            {
                goto done;
            }
            /* Comments or other trivia the gap planner cannot own keep source editing only. */
            if (cap != LITRYN_AUTHORED_EDIT_CAPABLE || gap.slot_count != 1 || gap.slot)
            {
                continue;
            }
            const litryn_forward_target target = {
                .authority = authority,
                .occurrence = p->identity.occurrence,
                .logical_start = p->logical_start + p->logical_length,
                .owner = story,
                .kind = LITRYN_FORWARD_TARGET_EMPTY_STORY,
                .paragraph = i,
                .gap_position = gap.position,
                .marker_origin = {.start = gap.position, .role = LITRYN_AUTHORED_ORIGIN_WHOLE}};
            s = litryn_vector_append(&t.extras, &target, 1);
            if (s != LITRYN_OK)
            {
                goto done;
            }
            ++t.blank_targets;
            continue;
        }
        litryn_authored_handle content;
        s = litryn_visual_authority_content(&t, &v, authored, authority, &content);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        /* A blank line in a note's text is its note's, planned on its own, and one inside the
         * \\block wrapping a story's text is its block's. */
        litryn_authored_handle noted;
        s = note_scope(&v, authored, p->identity.occurrence, &t.visits, limits.visits, &noted);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        const bool scoped = litryn_authored_handle_is_valid(noted);
        content = scoped ? noted : content;
        s = block_content(source, authored, content, p->marker_origin, &content);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        litryn_authored_text_edit_request r = request(&v, source, syntax, authored, p->owner);
        r.target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE;
        litryn_authored_origin origin;
        litryn_authored_edit_capability cap;
        litryn_authored_edit_measurement work;
        size_t records = (limits.visits - t.visits) / 2;
        if (records > limits.planner_records)
        {
            records = limits.planner_records;
        }
        if (!records)
        {
            s = LITRYN_ERROR_LIMIT;
            goto done;
        }
        s = litryn_authored_content_blankline_query(
            a, &r,
            (litryn_authored_content_scope){
                .content = content, .records = records, .bytes = limits.planner_bytes},
            &origin, &cap, &work);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        s = charge(&t.visits, work.authored_records_inspected, limits.visits);
        if (s == LITRYN_OK)
        {
            s = charge(&t.visits, work.syntax_records_inspected, limits.visits);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_records, work.authored_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_records, work.syntax_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_bytes, work.context_bytes_inspected, SIZE_MAX);
        }
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (cap != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            continue;
        }
        if (origin.start != p->marker_origin.start || origin.length != p->marker_origin.length ||
            origin.source_entry != p->marker_origin.source_entry)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        if (flat.length + t.extras.length == capacity || t.blank_targets == limits.blank_targets)
        {
            s = LITRYN_ERROR_LIMIT;
            goto done;
        }
        const litryn_forward_target target = {.authority = authority,
                                              .occurrence = p->identity.occurrence,
                                              .logical_start = p->logical_start + p->logical_length,
                                              .owner = p->owner,
                                              .kind = LITRYN_FORWARD_TARGET_BLANKLINE,
                                              .scope = noted,
                                              .scoped = scoped,
                                              .paragraph = i,
                                              .marker_origin = origin};
        s = litryn_vector_append(&t.extras, &target, 1);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        ++t.blank_targets;
    }
    for (size_t i = 0; !read_only && i < v.forward_count; ++i)
    {
        const litryn_evaluated_forward *f = &v.forwards[i];
        if (!positions || f->occurrence >= v.occurrence_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        s = charge(&t.visits, 1, limits.visits);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (f->state != LITRYN_EVALUATED_FORWARD_UNIQUE ||
            positions[f->occurrence].position == SIZE_MAX)
        {
            continue;
        }
        litryn_authored_node_info info;
        s = litryn_authored_result_node(authored, f->reference.content, &info);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (info.kind != LITRYN_AUTHORED_CONTENT || info.child_count || info.flags ||
            info.issue_count)
        {
            continue;
        }
        litryn_authored_text_edit_request r =
            request(&v, source, syntax, authored, f->reference.content);
        r.target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
        litryn_authored_paragraph_gap gap;
        litryn_authored_edit_capability cap;
        litryn_authored_edit_measurement work;
        size_t records = (limits.visits - t.visits) / 2;
        if (records > limits.planner_records)
        {
            records = limits.planner_records;
        }
        if (!records)
        {
            s = LITRYN_ERROR_LIMIT;
            goto done;
        }
        s = litryn_authored_content_gap_query(
            &r,
            (litryn_authored_content_scope){
                .content = f->reference.content, .records = records, .bytes = limits.planner_bytes},
            0, &gap, &cap, &work);
        if (s == LITRYN_OK)
        {
            s = charge(&t.visits, work.authored_records_inspected, limits.visits);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.visits, work.syntax_records_inspected, limits.visits);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_records, work.authored_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_records, work.syntax_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_bytes, work.context_bytes_inspected, SIZE_MAX);
        }
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (cap != LITRYN_AUTHORED_EDIT_CAPABLE || gap.slot_count != 1 || gap.slot)
        {
            continue;
        }
        if (flat.length + t.extras.length == capacity || t.gap_targets == limits.gap_targets)
        {
            s = LITRYN_ERROR_LIMIT;
            goto done;
        }
        const litryn_forward_target target = {.authority = i,
                                              .occurrence = f->occurrence,
                                              .owner = f->reference.content,
                                              .logical_start = positions[f->occurrence].position,
                                              .kind = LITRYN_FORWARD_TARGET_GAP,
                                              .paragraph = SIZE_MAX,
                                              .gap_position = gap.position};
        s = litryn_vector_append(&t.extras, &target, 1);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        ++t.gap_targets;
    }
    /* Empty/suppressed-only Text leaves cannot become visual targets. */
    size_t *mapped = mapped_flat.data;
    const litryn_forward_target *made = flat.data;
    for (size_t i = 0; i < v.mapping_count; ++i)
    {
        s = charge(&t.visits, 1, limits.visits);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (mapped[i] != SIZE_MAX && !made[mapped[i]].logical_length)
        {
            mapped[i] = SIZE_MAX;
        }
    }
    /* The targets made at mappings, by chunk. */
    const size_t chunks = chunked ? v.records.chunk_count : 1;
    const litryn_allocator held_by = admission.records.allocate ? admission.records : a;
    s = spine_allocate(held_by, chunks, &t.spine);
    for (size_t i = 0; s == LITRYN_OK && i < chunks; ++i)
    {
        const size_t first = chunked ? chunk_targets[i] : 0;
        const size_t end = chunked ? chunk_targets[i + 1] : flat.length;
        litryn_forward_held h = held_at(&v, chunked, i, first);
        const size_t m1 =
            chunked && i + 1 < chunks ? v.records.chunks[i + 1].mapping : v.mapping_count;
        s = chunk_pack(held_by, &h, made + first, end - first, mapped + h.mapping, m1 - h.mapping,
                       &h.chunk);
        t.spine->held[i] = held_view(h);
    }
    t.held_targets = flat.length;
    if (s == LITRYN_OK && admission.answers)
    {
        s = answers_build(a, admission.lineage, answers_domain, &given, admission.answers);
    }
    /* Exact when every answer is capable and each a target's token. */
    litryn_visual_answers tokens = {0};
    if (s == LITRYN_OK && admission.answers)
    {
        s = answers_sized(a, admission.lineage, answers_domain, flat.length, &tokens);
    }
    if (s == LITRYN_OK && admission.answers)
    {
        answers_add(&tokens, made, flat.length);
        const litryn_u64 *pairs = given.data;
        bool exact = tokens.count == admission.answers->count;
        for (size_t k = 0; exact && k < given.length; k += 2)
        {
            exact = pairs[k + 1] == 1 && answer_of(&tokens, pairs[k]) == 1;
        }
        admission.answers->exact = exact;
    }
    litryn_visual_answers_destroy(&tokens);
done:
    litryn_vector_destroy(&given);
    litryn_deallocate(a, positions, placement_bytes, _Alignof(placement));
    litryn_vector_destroy(&occurrences);
    litryn_vector_destroy(&firsts);
    litryn_vector_destroy(&mapped_flat);
    litryn_vector_destroy(&flat);
    litryn_visual_answers_destroy(&previous_table);
    if (s != LITRYN_OK)
    {
        litryn_forward_targets_destroy(&t);
    }
    else
    {
        /* Made in full: every target. */
        t.work.made = t.work.made || t.work.copied ? t.work.made : litryn_forward_target_count(&t);
        *out = t;
    }
    return s;
}

litryn_result litryn_visual_authority_content(const litryn_forward_targets *targets,
                                              const litryn_evaluated_snapshot *view,
                                              const litryn_authored_result *authored, size_t index,
                                              litryn_authored_handle *out)
{
    if (!targets || !view || !authored || !out || index >= targets->authorities.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_visual_authority *authority =
        &((const litryn_visual_authority *)targets->authorities.data)[index];
    if (targets->story_authored)
    {
        if (targets->story_source != view->story_source || targets->story_authored != authored ||
            !litryn_authored_handle_equal(view->story_content, targets->story_content) ||
            view->story_authored != authored ||
            targets->identity.publication != view->identity.publication ||
            targets->identity.evaluation != view->identity.evaluation ||
            targets->identity.revision != view->identity.revision ||
            targets->identity.source_id.value != view->identity.source_id.value ||
            targets->identity.source_length != view->identity.source_length)
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
    }
    if (authority->kind == LITRYN_VISUAL_FORWARD_INPUT)
    {
        if (authority->scope.forward >= view->forward_count ||
            view->forwards[authority->scope.forward].state != LITRYN_EVALUATED_FORWARD_UNIQUE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = view->forwards[authority->scope.forward].reference.content;
        return LITRYN_OK;
    }
    if (authority->kind != LITRYN_VISUAL_DIRECT_STORY &&
        authority->kind != LITRYN_VISUAL_MARGIN_TEXT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!targets->story_authored ||
        !litryn_authored_handle_equal(authority->scope.content, targets->story_content))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_authored_node_info node;
    litryn_result s = litryn_authored_result_node(authored, targets->story_content, &node);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (node.kind != LITRYN_AUTHORED_CONTENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = targets->story_content;
    return LITRYN_OK;
}

/* The target beside source byte `at` of an authority: an inline object's (LANGUAGE §5) ending
 * there (`before`) or starting there, or a displayed Text's. SIZE_MAX for none. */
static size_t target_beside(const litryn_forward_targets *t, const litryn_authored_result *authored,
                            size_t authority, size_t at, bool before,
                            litryn_forward_target_kind kind)
{
    const size_t count = litryn_forward_target_count(t);
    size_t hint = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_forward_target target = litryn_forward_target_at(t, &hint, i);
        /* A Text showing nothing (an edge space layout suppresses) is no neighbour to type in. */
        if (target.kind != kind || target.authority != authority || target.scoped ||
            (kind == LITRYN_FORWARD_TARGET_TEXT && !target.logical_length))
        {
            continue;
        }
        litryn_authored_origin whole = target.marker_origin;
        if (kind == LITRYN_FORWARD_TARGET_TEXT &&
            litryn_edit_node_whole(authored, target.owner, &whole) != LITRYN_OK)
        {
            continue;
        }
        if (!whole.source_entry && (before ? whole.start + whole.length : whole.start) == at)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* An inline object's deletion (LANGUAGE §5): the anchored planner over its whole construct. */
static litryn_result
object_delete(litryn_allocator a, litryn_authored_text_edit_request r,
              litryn_authored_handle content, const litryn_forward_target *object,
              litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
              litryn_authored_edit_disposition *disposition,
              litryn_authored_edit_capability *capability, litryn_authored_edit_measurement *work)
{
    r.target = object->owner;
    /* Its realized item is one object of its line. */
    r.realized = (litryn_authored_realized){realized_self, object};
    r.replacement = NULL;
    r.replacement_length = 0;
    r.selection = (litryn_authored_edit_selection){.start = object->marker_origin.start,
                                                   .length = object->marker_origin.length};
    bool applies = false;
    litryn_authored_edit_measurement measured = {0};
    litryn_result s = litryn_authored_anchored_delete_plan(
        a, &r,
        (litryn_authored_content_scope){
            .content = content, .records = limits.planner_records, .bytes = limits.planner_bytes},
        &applies, plan, disposition, capability, &measured);
    if (s == LITRYN_OK && !applies)
    {
        *plan = NULL;
        *disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    }
    if (s == LITRYN_OK && work)
    {
        *work = measured;
    }
    return s;
}

static litryn_result target_plan(
    litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *authored, size_t id, litryn_authored_edit_selection selection,
    unsigned action, litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work, bool block_scope);

litryn_result litryn_forward_comments_kept(const litryn_source *source,
                                           const litryn_syntax_tree *syntax,
                                           litryn_authored_text_edit_plan **plan,
                                           litryn_authored_edit_disposition *disposition,
                                           litryn_authored_edit_capability *capability)
{
    if (!*plan || *disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
    {
        return LITRYN_OK;
    }
    bool kept = true;
    const litryn_result s = litryn_authored_plan_keeps_comments(*plan, source, syntax, &kept);
    if (s == LITRYN_OK && !kept)
    {
        litryn_authored_text_edit_plan_destroy(*plan);
        *plan = NULL;
        *disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
    }
    return s;
}

litryn_result litryn_forward_target_plan(
    litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *authored, size_t id, litryn_authored_edit_selection selection,
    unsigned action, litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work)
{
    litryn_result s =
        target_plan(a, t, view, source, syntax, authored, id, selection, action, ending, bytes,
                    length, limits, plan, disposition, capability, work, false);
    /* Backspace or Delete on an empty paragraph's marker in a \\block's body that the story's
     * Content refuses (its neighbour another marker, or none): planned in the block's body, as
     * typing there is. */
    if (s == LITRYN_OK && *disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
        (action == 2 || action == 3) && id < litryn_forward_target_count(t) &&
        litryn_forward_target_at(t, NULL, id).kind == LITRYN_FORWARD_TARGET_BLANKLINE)
    {
        litryn_authored_text_edit_plan_destroy(*plan);
        *plan = NULL;
        s = target_plan(a, t, view, source, syntax, authored, id, selection, action, ending, bytes,
                        length, limits, plan, disposition, capability, work, true);
    }
    return s == LITRYN_OK
               ? litryn_forward_comments_kept(source, syntax, plan, disposition, capability)
               : s;
}

static litryn_result target_plan(
    litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *authored, size_t id, litryn_authored_edit_selection selection,
    unsigned action, litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work, bool block_scope)
{
    if (!t || t->view != view || !plan || !disposition || !capability ||
        id >= litryn_forward_target_count(t) || action > 3 ||
        (action && (length || (action != 1 && selection.length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v;
    litryn_result s = litryn_evaluated_get(view, &v);
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = association(&v, source, authored);
    if (s != LITRYN_OK)
    {
        return s;
    }
    const litryn_forward_target target = litryn_forward_target_at(t, NULL, id);
    if (target.kind == LITRYN_FORWARD_TARGET_TEXT && !target.logical_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle content;
    s = litryn_visual_authority_content(t, &v, authored, target.authority, &content);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (target.scoped)
    {
        content = target.scope; /* A collected note's body, planned on its own. */
    }
    if (target.kind == LITRYN_FORWARD_TARGET_BLANKLINE && (action <= 1 || block_scope))
    {
        /* Typing is planned in the Content its target was proved in: the \block's body that holds
         * it. Backspace and Delete stay in the story's Content, whose join planner reaches into
         * the \block itself (paragraph_join_in_block). */
        s = block_content(source, authored, content, target.marker_origin, &content);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    litryn_authored_text_edit_request r = request(&v, source, syntax, authored, target.owner);
    r.replacement = bytes;
    r.replacement_length = length;
    r.selection = selection;
    r.line_ending = ending;
    if (target.kind == LITRYN_FORWARD_TARGET_TEXT && selection.length && action <= 1 &&
        (action || length))
    {
        /* Typing or Enter over only the space a comment line's line endings read as
         * (EDITING "Comment lines in text"): typed text joins the words as typed between
         * them, the comment lines moved aside as its deletion moves them; Enter is Enter at the
         * space's start, the space read as nothing at its paragraph's end. */
        litryn_edit_comment_cover cover;
        litryn_authored_edit_measurement measured = {0};
        s = litryn_edit_comment_cover_of(source, v.identity.revision, syntax, selection.start,
                                         selection.start + selection.length, true, &cover,
                                         &measured);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (cover == LITRYN_EDIT_COMMENTS_SPACE && action)
        {
            selection.length = 0;
            selection.start_affinity = selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
            return target_plan(a, t, view, source, syntax, authored, id, selection, action, ending,
                               bytes, length, limits, plan, disposition, capability, work,
                               block_scope);
        }
        if (cover == LITRYN_EDIT_COMMENTS_SPACE)
        {
            s = litryn_authored_comment_space_plan(
                a, &r,
                &(litryn_authored_content_scope){.content = content,
                                                 .records = limits.planner_records,
                                                 .bytes = limits.planner_bytes},
                plan, disposition, capability, work);
            if (s == LITRYN_OK && work)
            {
                s = litryn_edit_include_edit_measurement(work, measured);
            }
            return s;
        }
    }
    if (target.kind == LITRYN_FORWARD_TARGET_OBJECT)
    {
        /* An inline object's stops (LANGUAGE §5) are its construct's ends. Backspace after it
         * or Delete before it removes it; any other edit there is its neighbouring Text's, at
         * the same byte. With no displayed Text beside that end (an object last or first in its
         * paragraph, or beside another object or a scope), typed text is written there, a Text of
         * its own, Enter where that end is its paragraph's writes a paragraph after or before it,
         * and Backspace before an object starting its paragraph or Delete after one ending it (a
         * join from an object's edge) joins that paragraph to its neighbour. */
        const size_t start = target.marker_origin.start;
        const size_t end = start + target.marker_origin.length;
        if (selection.length || (selection.start != start && selection.start != end))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool after = selection.start == end;
        if ((action == 2 && after) || (action == 3 && !after))
        {
            return object_delete(a, r, content, &target, limits, plan, disposition, capability,
                                 work);
        }
        const size_t text = target_beside(t, authored, target.authority, selection.start, !after,
                                          LITRYN_FORWARD_TARGET_TEXT);
        if (text == SIZE_MAX && !action && length)
        {
            return litryn_authored_anchored_type_plan(
                a, &r,
                (litryn_authored_content_scope){.content = content,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                plan, disposition, capability, work);
        }
        if (text == SIZE_MAX && action == 1)
        {
            /* Enter where the object ends or starts its paragraph: a paragraph after or before. */
            bool applies = false;
            litryn_authored_text_edit_request edge = r;
            edge.realized = (litryn_authored_realized){realized_self, &target};
            const litryn_result entered = litryn_authored_anchored_enter_plan(
                a, &edge,
                (litryn_authored_content_scope){.content = content,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                &applies, plan, disposition, capability, work);
            if (entered != LITRYN_OK || applies)
            {
                return entered;
            }
        }
        if (text == SIZE_MAX && action >= 2)
        {
            /* Backspace before the object starting its paragraph, or Delete after one ending
             * it: the paragraph joins its neighbour there. */
            bool applies = false;
            const litryn_forward_nearby near = {t, id};
            litryn_authored_text_edit_request edge = r;
            edge.realized = litryn_forward_realized(&near);
            const litryn_authored_content_scope edge_scope = {.content = content,
                                                              .records = limits.planner_records,
                                                              .bytes = limits.planner_bytes,
                                                              .realized = edge.realized};
            litryn_result joined = litryn_authored_anchored_join_plan(
                a, &edge, edge_scope, &applies, plan, disposition, capability, work);
            if (joined != LITRYN_OK || applies)
            {
                return joined;
            }
            /* In a \block's body: the flow's join, the object at its seam. */
            joined = litryn_authored_flow_join_plan(a, &edge, edge_scope, action == 2, &applies,
                                                    plan, disposition, capability, work);
            if (joined != LITRYN_OK || applies)
            {
                return joined;
            }
        }
        if (text == SIZE_MAX)
        {
            *plan = NULL;
            *disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            if (work)
            {
                *work = (litryn_authored_edit_measurement){0};
            }
            return LITRYN_OK;
        }
        selection.start_affinity = selection.end_affinity =
            after ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        return litryn_forward_target_plan(a, t, view, source, syntax, authored, text, selection,
                                          action, ending, bytes, length, limits, plan, disposition,
                                          capability, work);
    }
    if (target.kind == LITRYN_FORWARD_TARGET_TEXT && (action == 2 || action == 3) &&
        !selection.length)
    {
        /* Backspace at a Text's start after an inline object, or Delete at its end before one. */
        const size_t object = target_beside(t, authored, target.authority, selection.start,
                                            action == 2, LITRYN_FORWARD_TARGET_OBJECT);
        if (object != SIZE_MAX)
        {
            const litryn_forward_target beside = litryn_forward_target_at(t, NULL, object);
            return object_delete(a, r, content, &beside, limits, plan, disposition, capability,
                                 work);
        }
    }
    if (target.kind != LITRYN_FORWARD_TARGET_TEXT)
    {
        r.target_kind = target.kind == LITRYN_FORWARD_TARGET_GAP ||
                                target.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY
                            ? LITRYN_AUTHORED_EDIT_PARAGRAPH_START
                            : LITRYN_AUTHORED_EDIT_BLANKLINE;
        if (selection.length || (!action && !length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (action || target.kind != LITRYN_FORWARD_TARGET_TEXT)
    {
        litryn_authored_text_edit_plan *prepared = NULL;
        litryn_authored_edit_disposition outcome;
        litryn_authored_edit_capability admitted;
        litryn_authored_edit_measurement measured;
        /* An empty Content's caret line plans in that Content: the story's own, the empty body of
         * its \block wrapper, or of a table's written \cell (LANGUAGE §8), whose gap the target
         * was proved with. */
        const litryn_authored_handle scope =
            target.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY ? target.owner : content;
        /* The objects its publication realized near the caret (an artwork's use among them). */
        const litryn_forward_nearby near = {t, id};
        r.realized = litryn_forward_realized(&near);
        if (action == 1 && !target.scoped)
        {
            /* Enter in a heading's or an item's own text, or on an empty item's caret line. */
            bool applies = false;
            s = litryn_authored_container_break_plan(
                a, &r,
                (litryn_authored_content_scope){.content = scope,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                ending, &applies, &prepared, &outcome, &admitted, &measured);
            if (s != LITRYN_OK || applies)
            {
                if (s != LITRYN_OK)
                {
                    litryn_authored_text_edit_plan_destroy(prepared);
                    return s;
                }
                *plan = prepared;
                *disposition = outcome;
                *capability = admitted;
                if (work)
                {
                    *work = measured;
                }
                return LITRYN_OK;
            }
        }
        if ((action == 2 || action == 3) && !target.scoped)
        {
            /* Backspace or Delete where Enter split a heading or an item, or on an empty item's
             * caret line. */
            bool applies = false;
            s = litryn_authored_container_join_plan(
                a, &r,
                (litryn_authored_content_scope){.content = scope,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                ending, action == 3, &applies, &prepared, &outcome, &admitted, &measured);
            if (s != LITRYN_OK || applies)
            {
                if (s != LITRYN_OK)
                {
                    litryn_authored_text_edit_plan_destroy(prepared);
                    return s;
                }
                *plan = prepared;
                *disposition = outcome;
                *capability = admitted;
                if (work)
                {
                    *work = measured;
                }
                return LITRYN_OK;
            }
        }
        s = litryn_authored_content_structure_plan_create(
            a, &r,
            (litryn_authored_content_scope){.content = scope,
                                            .records = limits.planner_records,
                                            .bytes = limits.planner_bytes,
                                            .realized = r.realized},
            action ? (litryn_authored_content_action)(action - 1) : LITRYN_AUTHORED_CONTENT_REPLACE,
            &prepared, &outcome, &admitted, &measured);
        if (s != LITRYN_OK)
        {
            litryn_authored_text_edit_plan_destroy(prepared);
            return s;
        }
        if (outcome == LITRYN_AUTHORED_EDIT_UNSUPPORTED && (action == 2 || action == 3) &&
            target.kind == LITRYN_FORWARD_TARGET_TEXT && !target.scoped)
        {
            /* Backspace or Delete across a \\block's or \\quote's edge. */
            bool applies = false;
            litryn_authored_text_edit_plan *joined = NULL;
            litryn_authored_edit_disposition joined_outcome;
            litryn_authored_edit_capability joined_admitted;
            litryn_authored_edit_measurement joined_measured;
            s = litryn_authored_block_join_plan(
                a, &r,
                (litryn_authored_content_scope){.content = scope,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                ending, action == 3, &applies, &joined, &joined_outcome, &joined_admitted,
                &joined_measured);
            if (s != LITRYN_OK)
            {
                litryn_authored_text_edit_plan_destroy(prepared);
                return s;
            }
            if (applies)
            {
                litryn_authored_text_edit_plan_destroy(prepared);
                prepared = joined;
                outcome = joined_outcome;
                admitted = joined_admitted;
                measured = joined_measured;
            }
        }
        *plan = prepared;
        *disposition = outcome;
        *capability = admitted;
        if (work)
        {
            *work = measured;
        }
        return LITRYN_OK;
    }
    return litryn_authored_content_text_plan_create(
        a, &r,
        (litryn_authored_content_scope){
            .content = content, .records = limits.planner_records, .bytes = limits.planner_bytes},
        plan, disposition, capability, work);
}

litryn_result litryn_forward_range_authority_get(const litryn_forward_targets *targets,
                                                 const litryn_evaluated_view *view,
                                                 const litryn_source *source,
                                                 const litryn_authored_result *authored,
                                                 size_t first, size_t last,
                                                 litryn_forward_range_authority *out)
{
    if (!targets || targets->view != view || !out ||
        first >= litryn_forward_target_count(targets) ||
        last >= litryn_forward_target_count(targets))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot snapshot;
    litryn_result status = litryn_evaluated_get(view, &snapshot);
    if (status == LITRYN_OK)
    {
        status = association(&snapshot, source, authored);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_forward_target ends[2] = {litryn_forward_target_at(targets, NULL, first),
                                           litryn_forward_target_at(targets, NULL, last)};
    const litryn_forward_target *t = ends;
    first = 0;
    last = 1;
    /* An inline object's ends (LANGUAGE §5) are a range's too: the anchored planner's. */
    const bool first_kind = t[first].kind == LITRYN_FORWARD_TARGET_TEXT ||
                            t[first].kind == LITRYN_FORWARD_TARGET_OBJECT;
    const bool last_kind =
        t[last].kind == LITRYN_FORWARD_TARGET_TEXT || t[last].kind == LITRYN_FORWARD_TARGET_OBJECT;
    if (!first_kind || !last_kind || !t[first].logical_length || !t[last].logical_length ||
        t[first].authority != t[last].authority || t[first].scoped != t[last].scoped ||
        (t[first].scoped && !litryn_authored_handle_equal(t[first].scope, t[last].scope)))
    {
        /* Ends in two endnotes, or one in a note and one in the text, are no one range: the note
         * bodies are set where \\endnotes stands, apart from the paragraphs between in source. */
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle content;
    status =
        litryn_visual_authority_content(targets, &snapshot, authored, t[first].authority, &content);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (t[first].scoped)
    {
        content = t[first].scope;
    }
    *out = (litryn_forward_range_authority){
        t[first].authority, content, {t[first].owner, t[last].owner}};
    return LITRYN_OK;
}

litryn_result litryn_forward_text_piece(const litryn_evaluated_snapshot *s,
                                        const litryn_forward_targets *t, size_t at, size_t end,
                                        size_t *visits, size_t limit, size_t *target,
                                        size_t *piece_end)
{
    *target = SIZE_MAX;
    *piece_end = at;
    if (!s || !t || at >= end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t hint = 0;
    size_t item_at = 0;
    size_t probes = 0;
    size_t mapped = 0;
    size_t covered = at;
    size_t held = SIZE_MAX;
    const size_t first = litryn_text_item_search(&s->records, &item_at, LITRYN_TEXT_ITEM_ENDS_PAST,
                                                 at, SIZE_MAX, &probes);
    if (probes > limit - *visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *visits += probes;
    bool done = false;
    for (size_t i = first; !done && i < s->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(s, &item_at, i);
        if (item.logical_start >= end)
        {
            break;
        }
        for (size_t j = item.first_mapping; j < item.first_mapping + item.mapping_count; ++j)
        {
            if (*visits == limit)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++*visits;
            const litryn_text_mapping m = litryn_text_mapping_at(&s->records, &mapped, j);
            if (!m.logical_length || m.logical_start >= end ||
                m.logical_start + m.logical_length <= covered)
            {
                continue;
            }
            const size_t owner = litryn_forward_mapping_target(t, &hint, j);
            if (m.logical_start > covered || owner == SIZE_MAX ||
                owner >= litryn_forward_target_count(t) ||
                litryn_forward_target_at(t, &hint, owner).kind != LITRYN_FORWARD_TARGET_TEXT ||
                (held != SIZE_MAX && owner != held))
            {
                done = true;
                break;
            }
            held = owner;
            covered =
                m.logical_start + m.logical_length < end ? m.logical_start + m.logical_length : end;
            if (covered == end)
            {
                done = true;
                break;
            }
        }
    }
    if (held != SIZE_MAX && covered > at)
    {
        *target = held;
        *piece_end = covered;
    }
    return LITRYN_OK;
}

litryn_result litryn_forward_text_pieces(const litryn_evaluated_snapshot *s,
                                         const litryn_forward_targets *t, size_t start, size_t end,
                                         size_t *visits, size_t limit, size_t *count)
{
    *count = 0;
    size_t n = 0;
    size_t last = SIZE_MAX;
    for (size_t at = start; at < end;)
    {
        size_t target, piece_end;
        const litryn_result r =
            litryn_forward_text_piece(s, t, at, end, visits, limit, &target, &piece_end);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (target == SIZE_MAX || (last != SIZE_MAX && target <= last))
        {
            return LITRYN_OK;
        }
        last = target;
        at = piece_end;
        ++n;
    }
    *count = n >= 2 ? n : 0;
    return LITRYN_OK;
}
