#include "snapshot_units.h"
#include <string.h>

/* An edit target as written: its start less the target before's end (a sign and a magnitude),
 * its length and its authority (TARGET_STORY, _HEADER, _FOOTER; a forwarded input's unit is never
 * kept). No padding. */
typedef struct target_value
{
    litryn_u64 start, negative, length, kind;
} target_value;

enum
{
    TARGET_STORY = 1,
    TARGET_HEADER,
    TARGET_FOOTER,
    TARGET_FORWARD
};

static void written_units_drop(litryn_vector *units)
{
    litryn_section_unit *const *u = units->data;
    for (size_t i = 0; i < units->length; ++i)
    {
        litryn_section_unit_drop(u[i]);
    }
    litryn_vector_destroy(units);
}

void litryn_snapshot_written_hold(litryn_snapshot_written *s)
{
    ++s->references;
}

void litryn_snapshot_written_drop(litryn_snapshot_written *s)
{
    if (s && !--s->references)
    {
        written_units_drop(&s->bindings);
        written_units_drop(&s->targets);
        litryn_vector_destroy(&s->target_firsts);
        litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_snapshot_written));
    }
}

litryn_result litryn_snapshot_written_create(litryn_allocator a, litryn_snapshot_written **out)
{
    litryn_snapshot_written *s = NULL;
    litryn_result r =
        litryn_allocate(a, sizeof(*s), _Alignof(litryn_snapshot_written), (void **)&s);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *s = (litryn_snapshot_written){.allocator = a, .references = 1};
    r = litryn_vector_init(&s->bindings, a, sizeof(litryn_section_unit *),
                           _Alignof(litryn_section_unit *));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&s->targets, a, sizeof(litryn_section_unit *),
                               _Alignof(litryn_section_unit *));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&s->target_firsts, a, sizeof(size_t), _Alignof(size_t));
    }
    if (r != LITRYN_OK)
    {
        litryn_snapshot_written_drop(s);
        return r;
    }
    *out = s;
    return LITRYN_OK;
}

/* Compare at the same distance from either end. Every byte of the key
 * must match. A retained unit owns its key for all subsequent writes. */
litryn_section_unit *litryn_snapshot_written_find(const litryn_vector *units, size_t k,
                                                  size_t count, const void *values, size_t size)
{
    litryn_section_unit *const *u = units->data;
    const size_t m = units->length;
    const size_t candidates[2] = {k < m ? k : SIZE_MAX,
                                  count - k <= m ? m - (count - k) : SIZE_MAX};
    for (size_t c = 0; c < 2; ++c)
    {
        const size_t j = candidates[c];
        if (j != SIZE_MAX && (!c || j != k) && u[j] && u[j]->key_length == size &&
            (!size || !memcmp(u[j]->key, values, size)))
        {
            return u[j];
        }
    }
    return NULL;
}

static target_value target_key(const litryn_visual_authority *authorities,
                               litryn_forward_interval target, size_t was)
{
    const litryn_visual_authority a = authorities[target.authority];
    const size_t start = target.logical_start;
    return (target_value){
        start >= was ? start - was : was - start, start < was, target.logical_length,
        a.kind == LITRYN_VISUAL_DIRECT_STORY  ? TARGET_STORY
        : a.kind == LITRYN_VISUAL_MARGIN_TEXT ? (a.footer ? TARGET_FOOTER : TARGET_HEADER)
                                              : TARGET_FORWARD};
}

/* The forward capture held these targets with one displacement and
 * one authority in each capture. Only the first delta can cross that
 * range's boundary. Check it and the exact serialized kind together. */
static litryn_section_unit *target_held(const story_write *s, litryn_snapshot_target_cursor *cursor,
                                        size_t first, size_t next,
                                        const litryn_forward_targets *edits, size_t base,
                                        size_t *hint)
{
    if (!s->last || !s->target_runs || !s->target_runs->length)
    {
        return NULL;
    }
    const size_t k = litryn_snapshot_target_position(cursor, s->target_runs,
                                                     &s->last->target_firsts, first, next);
    if (k >= s->last->targets.length)
    {
        return NULL;
    }
    litryn_section_unit *u = ((litryn_section_unit *const *)s->last->targets.data)[k];
    if (!u || u->key_length / sizeof(target_value) != next - first)
    {
        return NULL;
    }
    const target_value key =
        target_key(edits->authorities.data, litryn_forward_interval_at(edits, hint, first), base);
    return key.kind != TARGET_FORWARD && !memcmp(&key, u->key, sizeof(key)) ? u : NULL;
}

litryn_result litryn_snapshot_values_init(litryn_allocator a, story_write *s)
{
    return litryn_vector_init(&s->values, a, sizeof(target_value), _Alignof(target_value));
}

litryn_section_unit *litryn_snapshot_match_targets(story_write *s,
                                                   litryn_snapshot_target_cursor *cursor,
                                                   const litryn_forward_targets *edits, size_t i,
                                                   size_t next, size_t *base, bool *can_keep,
                                                   litryn_stage_count *work)
{
    size_t *hint = &cursor->hint;
    const litryn_visual_authority *authorities = edits->authorities.data;
    s->values.length = 0;
    bool keepable = true;
    size_t was = *base;
    litryn_section_unit *same = target_held(s, cursor, i, next, edits, was, hint);
    const bool held = same != NULL;
    if (held)
    {
        const litryn_forward_interval last = litryn_forward_interval_at(edits, hint, next - 1);
        was = last.logical_start + last.logical_length;
    }
    else
    {
        for (size_t j = i; keepable && j < next; ++j)
        {
            const litryn_forward_interval target = litryn_forward_interval_at(edits, hint, j);
            const target_value value = target_key(authorities, target, was);
            keepable = value.kind != TARGET_FORWARD &&
                       litryn_vector_append(&s->values, &value, 1) == LITRYN_OK;
            was = target.logical_start + target.logical_length;
        }
        if (keepable && s->last)
        {
            same = litryn_snapshot_written_find(&s->last->targets, cursor->index, cursor->count,
                                                s->values.data,
                                                s->values.length * sizeof(target_value));
        }
    }
    if (work)
    {
        const size_t compared = held ? 1 : next - i;
        work->compared = litryn_stage_sum(work->compared, keepable && s->last ? compared : 0);
    }
    *can_keep = keepable;
    if (same)
    {
        *base = was;
    }
    return same;
}
