#include "paragraph_optimizer_internal.h"
#include <string.h>

/* Publish the lines of a kept plan. The store owns identity, lookup and origins.
 * Here every position belongs to the current story and result. */
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Room in the result for `lines` more lines and `paragraphs` more paragraphs. */
litryn_result litryn_optimizer_result_reserve(litryn_optimizer_builder *b, size_t lines,
                                              size_t paragraphs)
{
    litryn_paragraph_optimizer_result *out = b->result;
    const bool expands = b->request->expansion_policy != NULL;
    const bool tracks = b->request->tracking_policy != NULL;
    litryn_vector *const per_line[] = {&out->lines,
                                       &out->plan,
                                       &out->fast_lines,
                                       expands ? &out->expansion_lines : NULL,
                                       expands ? &out->expansion_ranges : NULL,
                                       tracks ? &out->tracking_lines : NULL};
    for (size_t i = 0; i < sizeof per_line / sizeof *per_line; ++i)
    {
        if (per_line[i] && lines > SIZE_MAX - per_line[i]->length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(per_line[i] ? litryn_vector_reserve(per_line[i], per_line[i]->length + lines)
                        : LITRYN_OK);
    }
    return paragraphs > SIZE_MAX - out->paragraphs.length
               ? LITRYN_ERROR_OVERFLOW
               : litryn_vector_reserve(&out->paragraphs, out->paragraphs.length + paragraphs);
}

static litryn_paragraph_flow_line line_at(litryn_paragraph_flow_line l,
                                          const litryn_optimizer_cursor *start)
{
    if (!l.region && !l.area)
    {
        l.block_start += start->used;
    }
    l.region += start->region;
    return l;
}

static bool story_source(const litryn_optimizer_builder *b, size_t paragraph,
                         litryn_line_plan_break_source s, size_t own, size_t *out)
{
    const size_t base = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                            ? b->hyphen_base
                            : b->breaks.paragraphs[paragraph].first_opportunity;
    const size_t count = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                             ? b->hyphen_count
                             : b->breaks.paragraphs[paragraph].opportunity_count;
    *out = base + own;
    return own < count;
}

static litryn_result in_story(const litryn_optimizer_builder *b, size_t paragraph,
                              litryn_line_plan_line *l)
{
    if (!story_source(b, paragraph, l->source, l->source_index, &l->source_index))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t start = b->text.paragraphs[paragraph].logical_start;
    l->paragraph = paragraph;
    l->logical_start += start;
    l->visible_end += start;
    l->consumed_boundary += start;
    if (l->word_length)
    {
        l->word_start += start;
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_force_plan(litryn_optimizer_builder *b, size_t paragraph,
                                          const litryn_optimizer_plan_line *ls, size_t count)
{
    litryn_vector_clear(&b->forced);
    litryn_vector_clear(&b->forced_plan);
    TRY(litryn_vector_reserve(&b->forced_plan, count));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_line_plan_line l = ls[i].value.selected;
        TRY(in_story(b, paragraph, &l));
        TRY(litryn_vector_append(&b->forced_plan, &l, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_output_lines(litryn_optimizer_builder *b, size_t paragraph,
                                            const litryn_optimizer_plan_line *ls, size_t count,
                                            litryn_optimizer_cursor *at, bool *placed)
{
    litryn_paragraph_optimizer_result *out = b->result;
    const size_t first = out->lines.length;
    TRY(litryn_optimizer_result_reserve(b, count, placed ? 0 : 1));
    if (!count)
    {
        if (placed)
        {
            *placed = false;
        }
        return LITRYN_OK;
    }
    /* The unused tails are staging space. A failed trial must leave every length
     * and the incoming cursor intact for the exact search. */
    litryn_optimizer_cursor cursor = *at;
    litryn_paragraph_optimizer_line *values = out->lines.data;
    litryn_line_plan_line *plan = (litryn_line_plan_line *)out->plan.data + out->plan.length;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_paragraph_optimizer_line *l = &values[first + i];
        *l = ls[i].value;
        if (placed)
        {
            const litryn_paragraph_flow_line *was = &ls[i].value.flow;
            const litryn_paragraph_vertical v = {
                .above = was->above, .below = was->below, .ascent = was->ascent};
            bool fits = false;
            TRY(litryn_optimizer_place_kept_line(b, paragraph, i, v, &ls[i].value.selected, &cursor,
                                                 &l->flow, &fits));
            if (!fits)
            {
                *placed = false;
                return LITRYN_OK;
            }
        }
        else
        {
            l->flow = line_at(l->flow, at);
        }
        TRY(in_story(b, paragraph, &l->selected));
        plan[i] = l->selected;
    }
    memset((bool *)out->fast_lines.data + out->fast_lines.length, 0, count * sizeof(bool));
    if (b->request->expansion_policy)
    {
        litryn_paragraph_expansion_line *x =
            (litryn_paragraph_expansion_line *)out->expansion_lines.data +
            out->expansion_lines.length;
        for (size_t i = 0; i < count; ++i)
        {
            x[i] = ls[i].expansion;
            x[i].line = first + i;
        }
        memset((litryn_optimizer_range *)out->expansion_ranges.data + out->expansion_ranges.length,
               0, count * sizeof(litryn_optimizer_range));
        out->expansion_lines.length += count;
        out->expansion_ranges.length += count;
    }
    if (b->request->tracking_policy)
    {
        litryn_paragraph_tracking_line *t =
            (litryn_paragraph_tracking_line *)out->tracking_lines.data + out->tracking_lines.length;
        for (size_t i = 0; i < count; ++i)
        {
            t[i] = ls[i].tracking;
            t[i].line = first + i;
        }
        out->tracking_lines.length += count;
    }
    out->lines.length += count;
    out->plan.length += count;
    out->fast_lines.length += count;
    if (placed)
    {
        *at = cursor;
        *placed = true;
    }
    return LITRYN_OK;
}
