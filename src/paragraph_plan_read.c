#include "paragraph_optimizer_internal.h"

/* The range supplies the change in numbering. A sequential reader has
 * already counted preceding lines, including zero-line paragraphs. */
static bool selected_plan(const litryn_paragraph_optimizer_result *r, size_t index,
                          litryn_driver_reader *reader, size_t *first_line,
                          const litryn_paragraph_optimizer_paragraph **fresh,
                          const struct litryn_optimizer_plan **plan)
{
    size_t slot = index;
    const litryn_plan_ranges *ranges = &r->held_paragraphs;
    const litryn_plan_bases *lines =
        ranges->held ? litryn_plan_ranges_read(ranges, index, &slot) : NULL;
    if (!lines)
    {
        const litryn_paragraph_optimizer_paragraph *ps = r->paragraphs.data;
        *fresh = &ps[slot];
        *plan = NULL;
        return false;
    }
    if (*first_line == SIZE_MAX)
    {
        size_t bases[LITRYN_DRIVER_SPACES];
        (void)litryn_driver_sequence_bases(ranges->source, slot, bases);
        *first_line = lines->first + (bases[LITRYN_PLAN_LINES] - lines->from);
    }
    *plan = litryn_driver_record_at(ranges->source, reader, slot);
    return true;
}

/* The placement comes from the plan. A held range skips entire groups,
 * so no retry raised their floor in this build. */
static const litryn_paragraph_optimizer_paragraph *
held_selection(litryn_paragraph_selection *choice, const struct litryn_optimizer_plan *plan,
               size_t index, size_t first, bool keep_floors)
{
    choice->plan = plan;
    choice->first_line = first;
    choice->input_paragraph = index;
    choice->floor_reason = LITRYN_PARAGRAPH_KEEP_NONE;
    choice->floor_cause = keep_floors ? index : 0;
    return litryn_optimizer_plan_summary(plan, &choice->identity);
}

litryn_paragraph_optimizer_paragraph
litryn_optimizer_plan_paragraph(const struct litryn_optimizer_plan *e, size_t index,
                                size_t first_line, bool keep_floors)
{
    litryn_paragraph_selection choice;
    litryn_paragraph_optimizer_paragraph p =
        *held_selection(&choice, e, index, first_line, keep_floors);
    p.mode = LITRYN_PARAGRAPH_REUSED_PLAN;
    p.identity = choice.identity;
    p.states = p.edges = p.refusals = p.peak_active_states = 0;
    p.input_paragraph = index;
    p.first_line = first_line;
    p.floor_reason = choice.floor_reason;
    p.floor_cause = choice.floor_cause;
    p.plan = e;
    return p;
}

litryn_paragraph_optimizer_paragraph
litryn_paragraph_optimizer_paragraph_at(const litryn_paragraph_optimizer_result *r, size_t index)
{
    litryn_driver_reader reader = {0};
    size_t first = SIZE_MAX;
    const litryn_paragraph_optimizer_paragraph *fresh = NULL;
    const struct litryn_optimizer_plan *plan;
    return selected_plan(r, index, &reader, &first, &fresh, &plan)
               ? litryn_optimizer_plan_paragraph(plan, index, first, r->keep_floors)
               : *fresh;
}

const litryn_paragraph_selection *
litryn_paragraph_selection_read(litryn_paragraph_line_reader *reader, size_t paragraph)
{
    if (!reader->current || reader->paragraph != paragraph)
    {
        const bool next = reader->current && reader->paragraph + 1 == paragraph;
        size_t first =
            next ? reader->selection.first_line + reader->selection.line_count : SIZE_MAX;
        litryn_paragraph_selection *choice = &reader->selection;
        const litryn_paragraph_optimizer_paragraph *p = NULL;
        if (selected_plan(reader->result, paragraph, &reader->plans, &first, &p, &choice->plan))
        {
            p = held_selection(choice, choice->plan, paragraph, first, reader->result->keep_floors);
        }
        else
        {
            choice->identity = p->identity;
            choice->first_line = p->first_line;
            choice->input_paragraph = p->input_paragraph;
            choice->floor_reason = p->floor_reason;
            choice->floor_cause = p->floor_cause;
        }
        choice->line_count = p->line_count;
        choice->start_region_floor = p->start_region_floor;
        reader->paragraph = paragraph;
        reader->current = true;
    }
    return &reader->selection;
}

static const struct litryn_optimizer_plan *line_plan(const litryn_plan_ranges *lines, size_t old,
                                                     size_t *at, size_t *within)
{
    *at = litryn_driver_sequence_find(lines->source, LITRYN_PLAN_LINES, old);
    litryn_driver_chunk chunk;
    (void)litryn_driver_sequence_chunk(lines->source, *at, &chunk);
    *within = old - chunk.base[LITRYN_PLAN_LINES];
    return chunk.record;
}

static const litryn_optimizer_plan_line *held_score(const litryn_paragraph_optimizer_result *r,
                                                    size_t line, size_t *slot)
{
    *slot = line;
    if (!r->selections.held || !litryn_plan_ranges_index(&r->selections, line, slot))
    {
        return NULL;
    }
    size_t at;
    size_t within;
    const struct litryn_optimizer_plan *e = line_plan(&r->selections, *slot, &at, &within);
    return litryn_optimizer_plan_record(e, within, NULL);
}

static const litryn_paragraph_flow_line *note_position(const litryn_paragraph_optimizer_result *r,
                                                       size_t line)
{
    const size_t first = r->line_count - r->note_positions.length;
    const litryn_paragraph_flow_line *positions = r->note_positions.data;
    return line >= first ? &positions[line - first] : NULL;
}

litryn_paragraph_line_position litryn_paragraph_position_read(litryn_paragraph_line_reader *reader,
                                                              size_t line)
{
    const litryn_paragraph_optimizer_result *r = reader->result;
    const litryn_paragraph_selection *p =
        litryn_paragraph_selection_read(reader, reader->paragraph);
    if (line < p->first_line)
    {
        p = litryn_paragraph_selection_read(reader, 0);
    }
    while (line - p->first_line >= p->line_count)
    {
        p = litryn_paragraph_selection_read(reader, reader->paragraph + 1);
    }
    const struct litryn_optimizer_plan *e = p->plan;
    const litryn_paragraph_optimizer_line *l;
    const litryn_optimizer_cursor *cursor = NULL;
    if (e)
    {
        l = &litryn_optimizer_plan_record(e, line - p->first_line, &cursor)->value;
    }
    else
    {
        size_t index = line;
        if (r->selections.held)
        {
            (void)litryn_plan_ranges_index(&r->selections, line, &index);
        }
        const litryn_paragraph_optimizer_line *ls = r->lines.data;
        l = &ls[index];
    }
    const litryn_paragraph_flow_line *placed = note_position(r, line);
    const litryn_paragraph_flow_line flow = placed ? *placed
                                            : cursor
                                                ? litryn_optimizer_line_position(l->flow, cursor)
                                                : l->flow;
    size_t start = 0;
    if (e)
    {
        litryn_linebreak_view breaks;
        (void)litryn_linebreak_get(r->linebreak, &breaks);
        start = litryn_linebreak_read(&breaks, &reader->breaks, reader->paragraph).logical_start;
    }
    return (litryn_paragraph_line_position){.flow = flow,
                                            .logical_start = start + l->selected.logical_start,
                                            .consumed_boundary =
                                                start + l->selected.consumed_boundary};
}

/* Use the held line's paragraph in its source sequence, then rebase
 * through this result's analysis. No position from the old analysis survives. */
static litryn_paragraph_optimizer_line project_line(const litryn_paragraph_optimizer_result *r,
                                                    size_t old, const litryn_plan_bases *base)
{
    size_t at;
    size_t k;
    const struct litryn_optimizer_plan *e = line_plan(&r->selections, old, &at, &k);
    const size_t pi = base->first + (at - base->from);
    litryn_linebreak_view breaks;
    (void)litryn_linebreak_get(r->linebreak, &breaks);
    const litryn_linebreak_paragraph current = litryn_linebreak_paragraph_at(&breaks, pi);
    const litryn_optimizer_cursor *start;
    litryn_paragraph_optimizer_line l = litryn_optimizer_plan_record(e, k, &start)->value;
    litryn_line_plan_line *a = &l.selected;
    l.fast_selection = false;
    l.flow = litryn_optimizer_line_position(l.flow, start);
    a->paragraph = pi;
    a->logical_start += current.logical_start;
    a->visible_end += current.logical_start;
    a->consumed_boundary += current.logical_start;
    if (a->word_length)
    {
        a->word_start += current.logical_start;
    }
    if (a->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
    {
        litryn_hyphenation_view h;
        (void)litryn_hyphenation_get(r->hyphenation, &h);
        a->source_index += litryn_hyphenation_first_candidate(&h, pi);
    }
    else
    {
        a->source_index += current.first_opportunity;
    }
    l.origin = litryn_optimizer_plan_origin(e, k);
    return l;
}

const litryn_paragraph_optimizer_line *
litryn_optimizer_read_line(const litryn_paragraph_optimizer_result *r, size_t line,
                           litryn_paragraph_optimizer_line *scratch)
{
    size_t index = line;
    const litryn_plan_bases *held =
        r->selections.held ? litryn_plan_ranges_read(&r->selections, line, &index) : NULL;
    const litryn_paragraph_flow_line *placed = note_position(r, line);
    const litryn_paragraph_optimizer_line *lines = r->lines.data;
    if (!held && !placed)
    {
        return &lines[index];
    }
    *scratch = held ? project_line(r, index, held) : lines[index];
    if (placed)
    {
        scratch->flow = *placed;
    }
    return scratch;
}

litryn_paragraph_optimizer_line
litryn_paragraph_optimizer_line_at(const litryn_paragraph_optimizer_result *r, size_t line)
{
    litryn_paragraph_optimizer_line scratch;
    return *litryn_optimizer_read_line(r, line, &scratch);
}

litryn_paragraph_expansion_line
litryn_paragraph_optimizer_expansion_at(const litryn_paragraph_optimizer_result *r, size_t line)
{
    size_t slot;
    const litryn_optimizer_plan_line *held = held_score(r, line, &slot);
    const litryn_paragraph_expansion_line *fresh = r->expansion_lines.data;
    litryn_paragraph_expansion_line x = held ? held->expansion : fresh[slot];
    x.line = line;
    return x;
}

litryn_paragraph_tracking_line
litryn_paragraph_optimizer_tracking_at(const litryn_paragraph_optimizer_result *r, size_t line)
{
    size_t slot;
    const litryn_optimizer_plan_line *held = held_score(r, line, &slot);
    const litryn_paragraph_tracking_line *fresh = r->tracking_lines.data;
    litryn_paragraph_tracking_line x = held ? held->tracking : fresh[slot];
    x.line = line;
    return x;
}
