#include "paragraph_optimizer_internal.h"
#include "paragraph_score.h"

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
    for (size_t k = 0; k < s->record_count; ++k)
    {
        if (b->selecting)
        {
            TRY(litryn_vector_append(&b->path, &s->records[k].selected, 1));
            continue;
        }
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

/* A stored plan's line, its places counted from byte `start` of the text: modulo SIZE_MAX + 1,
 * since the second half of a split paragraph keeps lines that stood further from its start. */
static litryn_result in_story(size_t paragraph, size_t start, litryn_line_plan_line *l)
{
    l->paragraph = paragraph;
    l->logical_start += start;
    l->visible_end += start;
    l->consumed_boundary += start;
    l->word_start += l->word_length ? start : 0;
    return l->logical_start > l->consumed_boundary ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}

litryn_result litryn_optimizer_path_of(litryn_optimizer_builder *b, size_t paragraph,
                                       const litryn_optimizer_plan_line *ls, size_t count)
{
    litryn_vector_clear(&b->path);
    TRY(litryn_vector_reserve(&b->path, count));
    const size_t start = litryn_typesetting_paragraph_at(&b->text, paragraph).logical_start;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_line_plan_line l = ls[i].value.selected;
        TRY(in_story(paragraph, start, &l));
        TRY(litryn_vector_append(&b->path, &l, 1));
    }
    return LITRYN_OK;
}

/* Room for `count` more lines with their expansion and tracking, and for `paragraphs` more. */
static litryn_result reserve_lines(litryn_optimizer_builder *b, size_t count, size_t paragraphs)
{
    litryn_paragraph_optimizer_result *out = b->result;
    TRY(reserve_result(b, count, paragraphs));
    TRY(b->request->expansion_policy
            ? litryn_vector_reserve(&out->expansion_lines, out->expansion_lines.length + count)
            : LITRYN_OK);
    return b->request->tracking_policy
               ? litryn_vector_reserve(&out->tracking_lines, out->tracking_lines.length + count)
               : LITRYN_OK;
}

/* One more line of the result, `l`, with the expansion and tracking of plan line `of`, in the room
 * reserve_lines made. */
static void output_line(litryn_optimizer_builder *b, const litryn_paragraph_optimizer_line *l,
                        const litryn_optimizer_plan_line *of)
{
    litryn_paragraph_optimizer_result *out = b->result;
    if (b->request->expansion_policy)
    {
        litryn_paragraph_expansion_line *x =
            (litryn_paragraph_expansion_line *)out->expansion_lines.data +
            out->expansion_lines.length++;
        *x = of->expansion;
        x->line = out->line_count;
    }
    if (b->request->tracking_policy)
    {
        litryn_paragraph_tracking_line *t =
            (litryn_paragraph_tracking_line *)out->tracking_lines.data +
            out->tracking_lines.length++;
        *t = of->tracking;
        t->line = out->line_count;
    }
    ((litryn_paragraph_optimizer_line *)out->lines.data)[out->lines.length++] = *l;
    ++out->line_count;
}

litryn_result litryn_optimizer_output_lines(litryn_optimizer_builder *b, size_t paragraph,
                                            const litryn_optimizer_plan_line *ls, size_t count,
                                            const litryn_optimizer_cursor *at)
{
    TRY(reserve_lines(b, count, 1));
    const size_t start = litryn_typesetting_paragraph_at(&b->text, paragraph).logical_start;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_paragraph_optimizer_line l = ls[i].value;
        l.fast_selection = false;
        TRY(in_story(paragraph, start, &l.selected));
        l.flow = litryn_optimizer_line_position(l.flow, at);
        output_line(b, &l, &ls[i]);
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_output_kept(litryn_optimizer_builder *b, size_t paragraph,
                                           const litryn_optimizer_plan_line *ls, size_t count,
                                           size_t start, bool ends, litryn_optimizer_state *at,
                                           size_t *done)
{
    *done = 0;
    TRY(reserve_lines(b, count, 0));
    for (size_t i = 0; i < count; ++i, ++*done)
    {
        litryn_paragraph_optimizer_line l = ls[i].value;
        l.fast_selection = false;
        TRY(in_story(paragraph, start, &l.selected));
        const litryn_paragraph_vertical v = {.above = l.flow.above,
                                             .below = l.flow.below,
                                             .ascent = l.flow.ascent,
                                             .leading = l.flow.leading};
        bool placed;
        TRY(litryn_optimizer_place_kept_line(b, paragraph, at->lines, ends && i + 1 == count, v,
                                             &l.selected, &at->cursor, &l.flow, &placed));
        if (!placed)
        {
            break;
        }
        TRY(litryn_optimizer_line_after(b, &l, at));
        output_line(b, &l, &ls[i]);
    }
    b->report.counted.copied += *done;
    return LITRYN_OK;
}
