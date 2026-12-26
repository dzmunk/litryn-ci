#include "paragraph_optimizer_internal.h"

/* Publish selected and kept lines. The store owns identity, lookup and origins.
 * Here every position belongs to the current story and result. */
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Only overflowing plans require a wide sum with carries. Take the other
 * counts from the sums and visit at most the reported diagnostics. */
void litryn_optimizer_plan_totals(litryn_paragraph_totals *t, const litryn_driver_sequence *plans)
{
    size_t sums[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(plans, sums);
    t->automatic_hyphens = sums[LITRYN_PLAN_HYPHENS];
    t->beyond_tolerance = sums[LITRYN_PLAN_BEYOND];
    t->overflow = 0;
    t->overflow_carries = 0;
    const size_t end = litryn_driver_sequence_count(plans);
    size_t written = 0;
    litryn_driver_reader reader = {0};
    for (size_t at = 0; at < end; ++at)
    {
        at = litryn_driver_sequence_find_flagged(
            plans, at,
            LITRYN_PLAN_HAS_OVERFLOW |
                (written < LITRYN_COMPOSITION_DIAGNOSTIC_LINES ? LITRYN_PLAN_HAS_BEYOND : 0));
        if (at >= end)
        {
            break;
        }
        const struct litryn_optimizer_plan *e = litryn_driver_record_at(plans, &reader, at);
        const litryn_paragraph_optimizer_paragraph *p = litryn_optimizer_plan_summary(e, NULL);
        t->overflow_carries += p->overflow > UINT64_MAX - t->overflow;
        t->overflow += p->overflow;
        if (p->beyond_tolerance && written < LITRYN_COMPOSITION_DIAGNOSTIC_LINES)
        {
            t->first_beyond[written++] = at;
        }
    }
}

/* Both a restored plan and a new placement publish one paragraph. Preserve
 * carries until final placement: a retried keep group may undo an overflow. */
litryn_result litryn_optimizer_output_paragraph(litryn_paragraph_optimizer_result *out,
                                                const litryn_paragraph_optimizer_paragraph *p)
{
    const size_t index = litryn_optimizer_paragraph_count(out);
    TRY(litryn_vector_append(&out->paragraphs, p, 1));
    litryn_paragraph_totals *t = &out->totals;
    t->out_of_order += p->input_paragraph != index;
    t->overflow_carries += p->overflow > UINT64_MAX - t->overflow;
    t->overflow += p->overflow;
    t->automatic_hyphens += p->automatic_hyphens;
    if (p->beyond_tolerance)
    {
        if (t->beyond_tolerance < LITRYN_COMPOSITION_DIAGNOSTIC_LINES)
        {
            t->first_beyond[t->beyond_tolerance] = index;
        }
        ++t->beyond_tolerance;
    }
    return LITRYN_OK;
}

void litryn_optimizer_rewind_paragraphs(litryn_paragraph_optimizer_result *out, size_t keep)
{
    litryn_paragraph_totals *t = &out->totals;
    size_t count = litryn_optimizer_paragraph_count(out);
    const litryn_paragraph_optimizer_paragraph *fresh = out->paragraphs.data;
    while (count > keep)
    {
        size_t slot = 0;
        if (litryn_plan_ranges_held(&out->held_paragraphs, --count, &slot))
        {
            continue; /* Its generation's totals count it, never these. */
        }
        const litryn_paragraph_optimizer_paragraph *p = &fresh[slot];
        t->out_of_order -= p->input_paragraph != count;
        t->overflow_carries -= t->overflow < p->overflow;
        t->overflow -= p->overflow;
        t->automatic_hyphens -= p->automatic_hyphens;
        t->beyond_tolerance -= p->beyond_tolerance != 0;
    }
    litryn_plan_ranges_rewind(&out->held_paragraphs, count);
    out->paragraphs.length = count - out->held_paragraphs.held;
}

/* The three output lengths form a single checkpoint. A trial or keep
 * rollback can trim a held range as well as remove fresh lines. */
void litryn_optimizer_rewind_lines(litryn_paragraph_optimizer_result *r, size_t lines)
{
    litryn_plan_ranges_rewind(&r->held_lines, lines);
    r->line_count = lines;
    const size_t fresh = lines - r->held_lines.held;
    r->lines.length = fresh;
    if (r->expansion_lines.element_size)
    {
        r->expansion_lines.length = fresh;
    }
    if (r->tracking_lines.element_size)
    {
        r->tracking_lines.length = fresh;
    }
}

void litryn_optimizer_result_clear(litryn_paragraph_optimizer_result *r)
{
    litryn_plan_ranges_rewind(&r->held_paragraphs, 0);
    r->paragraphs.length = 0;
    r->totals = (litryn_paragraph_totals){0};
    litryn_stretch_list_clear(&r->stretch_list);
    r->stretches = (litryn_paragraph_stretches){0};
    litryn_optimizer_rewind_lines(r, 0);
}

/* Room in the result for `lines` more lines and `paragraphs` more paragraphs. */
static litryn_result reserve_result(litryn_optimizer_builder *b, size_t lines, size_t paragraphs)
{
    litryn_paragraph_optimizer_result *out = b->result;
    if (lines > SIZE_MAX - out->line_count)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(&out->lines, out->lines.length + lines));
    return paragraphs > SIZE_MAX - out->paragraphs.length
               ? LITRYN_ERROR_OVERFLOW
               : litryn_vector_reserve(&out->paragraphs, out->paragraphs.length + paragraphs);
}

litryn_result litryn_optimizer_set_state(litryn_optimizer_builder *b,
                                         const litryn_optimizer_state *s)
{
    if (b->forced_capture)
    {
        TRY(litryn_vector_append(&b->forced, &s->candidate, 1));
    }
    for (size_t k = 0; k < s->record_count; ++k)
    {
        if (b->request->expansion_policy)
        {
            litryn_paragraph_expansion_line x = s->expansion_records[k];
            x.line = b->result->line_count;
            TRY(litryn_vector_append(&b->result->expansion_lines, &x, 1));
        }
        TRY(litryn_vector_append(&b->result->lines, &s->records[k], 1));
        litryn_paragraph_optimizer_line *lines = b->result->lines.data;
        ++b->result->line_count;
        lines[b->result->lines.length - 1].fast_selection = s->fast_records;
        if (b->request->tracking_policy)
        {
            litryn_paragraph_tracking_line t = s->tracking_records[k];
            t.line = b->result->line_count - 1;
            TRY(litryn_vector_append(&b->result->tracking_lines, &t, 1));
        }
        TRY(litryn_optimizer_fast_select(b, s));
    }
    return LITRYN_OK;
}

litryn_paragraph_flow_line litryn_optimizer_line_position(litryn_paragraph_flow_line l,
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
    if (paragraph != b->break_range.input_paragraph)
    {
        return false;
    }
    const size_t base = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                            ? b->hyphen_base
                            : b->break_range.first_opportunity;
    const size_t count = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                             ? b->hyphen_count
                             : b->break_range.opportunity_count;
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
    const size_t start = b->break_range.logical_start;
    if (l->logical_start > l->consumed_boundary || l->consumed_boundary > SIZE_MAX - start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
    const size_t first = out->line_count;
    TRY(reserve_result(b, count, placed ? 0 : 1));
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
    for (size_t i = 0; i < count; ++i)
    {
        litryn_paragraph_optimizer_line *l = &values[out->lines.length + i];
        *l = ls[i].value;
        l->fast_selection = false;
        TRY(in_story(b, paragraph, &l->selected));
        if (placed)
        {
            const litryn_paragraph_flow_line *was = &ls[i].value.flow;
            const litryn_paragraph_vertical v = {.above = was->above,
                                                 .below = was->below,
                                                 .ascent = was->ascent,
                                                 .leading = was->leading};
            bool fits = false;
            TRY(litryn_optimizer_place_kept_line(b, paragraph, i, i + 1 == count, v, &l->selected,
                                                 &cursor, &l->flow, &fits));
            if (!fits)
            {
                *placed = false;
                return LITRYN_OK;
            }
        }
        else
        {
            l->flow = litryn_optimizer_line_position(l->flow, at);
        }
    }
    if (b->request->expansion_policy)
    {
        TRY(litryn_vector_reserve(&out->expansion_lines, out->expansion_lines.length + count));
        litryn_paragraph_expansion_line *x =
            (litryn_paragraph_expansion_line *)out->expansion_lines.data +
            out->expansion_lines.length;
        for (size_t i = 0; i < count; ++i)
        {
            x[i] = ls[i].expansion;
            x[i].line = first + i;
        }
        out->expansion_lines.length += count;
    }
    if (b->request->tracking_policy)
    {
        TRY(litryn_vector_reserve(&out->tracking_lines, out->tracking_lines.length + count));
        litryn_paragraph_tracking_line *t =
            (litryn_paragraph_tracking_line *)out->tracking_lines.data + out->tracking_lines.length;
        for (size_t i = 0; i < count; ++i)
        {
            t[i] = ls[i].tracking;
            t[i].line = first + i;
        }
        out->tracking_lines.length += count;
    }
    out->line_count += count;
    out->lines.length += count;
    if (placed)
    {
        *at = cursor;
        *placed = true;
    }
    return LITRYN_OK;
}
