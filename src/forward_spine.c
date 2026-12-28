#include "forward_spine.h"

#define TRY(expression) \
    do \
    { \
        const litryn_result tried = (expression); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

void litryn_forward_chunk_hold(litryn_forward_chunk *c)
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

void litryn_forward_spine_drop(litryn_forward_spine *s)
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
litryn_result litryn_forward_spine_create(litryn_allocator a, size_t count,
                                          litryn_forward_spine **out)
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

/* The chunk holding the first held target or mapping past `at` in space `mapping` (else
 * target): the last whose first is at or before it, from `hint` when it or the next is. */
static size_t held_find(const litryn_forward_spine *s, size_t hint, size_t at, bool mapping)
{
#define FIRST(k) (mapping ? s->held[k].mapping : s->held[k].target)
    /* Readers walk in order: the hint's chunk or a few after it (empty chunks between). */
    size_t low = 0;
    size_t high = s->count;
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

litryn_forward_reference litryn_forward_target_find(const litryn_forward_targets *t, size_t *hint,
                                                    size_t id)
{
    const size_t k = held_find(t->spine, hint ? *hint : 0, id, false);
    if (hint)
    {
        *hint = k;
    }
    const litryn_forward_held *h = &t->spine->held[k];
    return (litryn_forward_reference){&h->targets[id - h->target], h->occurrence, h->logical,
                                      h->source};
}

size_t litryn_forward_chunk_count(const litryn_forward_targets *t)
{
    return t->spine ? t->spine->count : 0;
}

size_t litryn_forward_target_chunk(const litryn_forward_targets *t, size_t id)
{
    return held_find(t->spine, 0, id, false);
}

/* The group of what `authority` gives in note `note` of the text. */
static size_t group_of(const litryn_forward_targets *t, size_t authority, size_t note)
{
    const litryn_visual_authority *a = t->authorities.data;
    return note == a[authority].note ? authority : t->authorities.length - 1 + note;
}

/* The chunk of target `id`, *of its record, NULL for one that stands in none. */
static const litryn_forward_held *held_round(const litryn_forward_targets *t, size_t *hint,
                                             size_t id, const litryn_forward_target **of)
{
    size_t near = hint ? *hint : 0;
    const litryn_forward_target *const x = litryn_forward_reference_at(t, &near, id).record;
    const size_t chunk = id < t->held_targets ? near : x->paragraph;
    if (hint)
    {
        *hint = near;
    }
    *of = x;
    return t->spine && chunk < t->spine->count ? &t->spine->held[chunk] : NULL;
}

size_t litryn_forward_target_note(const litryn_forward_targets *t, size_t *hint, size_t id)
{
    const litryn_forward_target *x;
    const litryn_forward_held *const h = held_round(t, hint, id, &x);
    return h ? h->note : 0;
}

size_t litryn_forward_target_group(const litryn_forward_targets *t, size_t *hint, size_t id)
{
    const litryn_forward_target *x;
    const litryn_forward_held *const h = held_round(t, hint, id, &x);
    return x->authority == SIZE_MAX || !h ? x->authority : group_of(t, x->authority, h->note);
}

size_t litryn_forward_group_count(const litryn_forward_targets *t)
{
    return t->authorities.length ? t->authorities.length + t->notes : 0;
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
    const litryn_i64 relative =
        h->chunk ? h->chunk->mappings[mapping - h->mapping] : LITRYN_FORWARD_NO_TARGET;
    return relative == LITRYN_FORWARD_NO_TARGET ? SIZE_MAX
                                                : h->target + (size_t)relative; /* Modular. */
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
                                   .group = k->authored ? group_of(t, 0, a->note) : SIZE_MAX,
                                   .was_group = k->authored ? group_of(was, 0, b->note) : SIZE_MAX,
                                   .objects = k->objects,
                                   .source = (size_t)a->source,
                                   .was_source = (size_t)b->source};
    return !k->authored || x[0].kind == y[0].kind;
}
