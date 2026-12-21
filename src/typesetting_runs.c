#include "typesetting_shape.h"

static bool digit(litryn_u32 value)
{
    return value >= '0' && value <= '9';
}

static litryn_typesetting_scalar scalar(litryn_typesetting_reader *r, size_t i)
{
    return litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(r, i), i);
}

/* Context outside a run affects shaping only through joining. A nonempty
 * sequence of ASCII digits always presents a non-joining neighbour on either
 * side. Keep the two unchanged ends, including when a number gains a digit.
 * Read the previous result's scalars, never the previous itemization. */
litryn_shape_context litryn_shape_context_of(const litryn_typesetting_view *view, size_t previous,
                                             const litryn_typesetting_paragraph *now,
                                             const litryn_typesetting_scalar *scalars)
{
    if (!view || previous >= view->paragraph_count || !now->scalar_count)
    {
        return (litryn_shape_context){0};
    }
    const litryn_typesetting_paragraph was_shaped = litryn_typesetting_paragraph_at(view, previous);
    const litryn_typesetting_paragraph *was = &was_shaped;
    if (was->run_count < 2 || was->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE)
    {
        return (litryn_shape_context){0};
    }
    litryn_shape_context c = {.was = *was,
                              .next = was->first_run,
                              .start = now->logical_start,
                              .length = now->logical_length};
    litryn_typesetting_reader reader = litryn_typesetting_read(view, LITRYN_TYPESETTING_SCALARS);
    const size_t old_end = was->first_scalar + was->scalar_count;
    const size_t new_end = now->first_scalar + now->scalar_count;
    size_t i = was->first_scalar;
    size_t j = now->first_scalar;
    while (i < old_end && j < new_end)
    {
        const litryn_typesetting_scalar x = scalar(&reader, i);
        const litryn_typesetting_scalar y = scalars[j];
        if (x.kind != y.kind || x.kind == LITRYN_TEXT_ITEM_OBJECT)
        {
            return (litryn_shape_context){0};
        }
        if (digit(x.value) && digit(y.value))
        {
            const size_t first = j;
            bool differs = false;
            while (i < old_end && digit(scalar(&reader, i).value))
            {
                if (j < new_end && digit(scalars[j].value))
                {
                    differs |= scalar(&reader, i).value != scalars[j].value;
                    ++j;
                }
                else
                {
                    differs = true;
                }
                ++i;
            }
            while (j < new_end && digit(scalars[j].value))
            {
                differs = true;
                ++j;
            }
            if (differs)
            {
                if (!c.view)
                {
                    c.view = view;
                    c.changed = scalars[first].logical_start;
                }
                c.end = scalars[j - 1].logical_start + 1;
            }
        }
        else
        {
            if (x.value != y.value)
            {
                return (litryn_shape_context){0};
            }
            ++i;
            ++j;
        }
    }
    return i == old_end && j == new_end ? c : (litryn_shape_context){0};
}

/* Match by relative byte range in order. The caller also checks the key
 * against the same string pool and excludes transformed requests. */
litryn_typesetting_run_view litryn_shape_context_run(litryn_shape_context *c,
                                                     const litryn_typesetting_shape_request *q)
{
    if (!c->view ||
        (q->logical_start < c->end && q->logical_start + q->logical_length > c->changed))
    {
        return (litryn_typesetting_run_view){0};
    }
    /* Require the full paragraph as context on both sides. A hard
     * break or a transformed request needs its own context proof. */
    if (q->context_start != c->start || q->context_length != c->length)
    {
        return (litryn_typesetting_run_view){0};
    }
    const size_t offset = q->logical_start - c->start;
    const size_t start =
        q->logical_start < c->end ? offset : c->was.logical_length - (c->length - offset);
    const size_t stop = c->was.first_run + c->was.run_count;
    while (c->next < stop)
    {
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(c->view, c->next);
        const litryn_typesetting_run_view *r = &r_at;
        const size_t at = r->logical_start - c->was.logical_start;
        if (at > start)
        {
            break;
        }
        ++c->next;
        if (at == start && q->logical_length == r->record->logical_length &&
            r->context_start == c->was.logical_start &&
            r->record->context_length == c->was.logical_length &&
            q->face.value == r->record->face.value && q->level == r->record->level &&
            q->direction == r->record->direction && !r->record->drop_cap && !r->record->object &&
            !r->record->joins_next)
        {
            return *r;
        }
    }
    return (litryn_typesetting_run_view){0};
}

/* Restore the shaper's output in glyph order, including RTL, then publish
 * it through the ordinary cluster builder with the new run's coordinates. */
litryn_result litryn_shape_replay(const litryn_typesetting_view *view,
                                  const litryn_typesetting_run_view *run, litryn_shape_output *out)
{
    litryn_result status = litryn_vector_reserve(&out->wire, run->record->glyph_count);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_typesetting_reader glyphs = litryn_typesetting_read(view, LITRYN_TYPESETTING_GLYPHS);
    litryn_typesetting_reader clusters = litryn_typesetting_read(view, LITRYN_TYPESETTING_CLUSTERS);
    litryn_typesetting_shaper_glyph *wire = out->wire.data;
    for (size_t i = 0; i < run->record->glyph_count; ++i)
    {
        const size_t j = run->first_glyph + i;
        const litryn_typesetting_glyph g =
            litryn_typesetting_glyph_in(litryn_typesetting_reader_piece(&glyphs, j), j);
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_in(
            litryn_typesetting_reader_piece(&clusters, g.cluster), g.cluster);
        wire[i] =
            (litryn_typesetting_shaper_glyph){.glyph = g.glyph,
                                              .x_advance = g.x_advance,
                                              .y_advance = g.y_advance,
                                              .x_offset = g.x_offset,
                                              .y_offset = g.y_offset,
                                              .cluster_start = c.logical_start - run->logical_start,
                                              .flags = g.flags};
    }
    out->wire.length = run->record->glyph_count;
    out->units_per_em = run->record->units_per_em;
    out->capabilities = run->record->capabilities;
    return LITRYN_OK;
}
