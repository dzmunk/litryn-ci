#include "paragraph_optimizer_internal.h"

/* One directory selects fresh records or the plans held by the result.
 * Note placement is the last operation and supplies the body's final positions. */
static size_t paragraph_at(const litryn_paragraph_optimizer_result *r, size_t line)
{
    const litryn_paragraph_optimizer_paragraph *ps = r->paragraphs.data;
    size_t lo = 0;
    size_t hi = r->paragraphs.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (ps[mid].first_line <= line)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo - 1;
}

static const litryn_optimizer_plan_line *held_score(const litryn_paragraph_optimizer_result *r,
                                                    size_t line, size_t *slot)
{
    if (!r->selections.held)
    {
        *slot = line;
        return NULL;
    }
    if (!litryn_plan_ranges_index(&r->selections, line, slot))
    {
        return NULL;
    }
    const litryn_paragraph_optimizer_paragraph *ps = r->paragraphs.data;
    const litryn_paragraph_optimizer_paragraph *p = &ps[paragraph_at(r, line)];
    return litryn_optimizer_plan_record(p->plan, line - p->first_line, NULL);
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
    const litryn_paragraph_optimizer_paragraph *ps = r->paragraphs.data;
    size_t pi = reader->paragraph;
    if (line < ps[pi].first_line)
    {
        pi = 0;
    }
    while (line - ps[pi].first_line >= ps[pi].line_count)
    {
        ++pi;
    }
    reader->paragraph = pi;
    const litryn_paragraph_optimizer_paragraph *p = &ps[pi];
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
    const size_t start = e ? p->logical_start : 0;
    return (litryn_paragraph_line_position){.flow = flow,
                                            .logical_start = start + l->selected.logical_start,
                                            .consumed_boundary =
                                                start + l->selected.consumed_boundary};
}

/* A held plan owns relative breaks and positions. Its paragraph supplies
 * current coordinates independent of later publications of the store. */
static litryn_paragraph_optimizer_line project_line(const litryn_paragraph_optimizer_result *r,
                                                    size_t line)
{
    const litryn_paragraph_optimizer_paragraph *ps = r->paragraphs.data;
    const size_t pi = paragraph_at(r, line);
    const litryn_optimizer_cursor *start;
    const litryn_paragraph_optimizer_paragraph *b = &ps[pi];
    const struct litryn_optimizer_plan *e = b->plan;
    const size_t k = line - b->first_line;
    litryn_paragraph_optimizer_line l = litryn_optimizer_plan_record(e, k, &start)->value;
    litryn_line_plan_line *a = &l.selected;
    l.fast_selection = false;
    l.flow = litryn_optimizer_line_position(l.flow, start);
    a->paragraph = pi;
    a->logical_start += b->logical_start;
    a->visible_end += b->logical_start;
    a->consumed_boundary += b->logical_start;
    if (a->word_length)
    {
        a->word_start += b->logical_start;
    }
    a->source_index += a->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION ? b->first_candidate
                                                                           : b->first_opportunity;
    l.origin = litryn_optimizer_plan_origin(e, k);
    return l;
}

const litryn_paragraph_optimizer_line *
litryn_optimizer_read_line(const litryn_paragraph_optimizer_result *r, size_t line,
                           litryn_paragraph_optimizer_line *scratch)
{
    size_t index = line;
    const bool held = r->selections.held && litryn_plan_ranges_index(&r->selections, line, &index);
    const litryn_paragraph_flow_line *placed = note_position(r, line);
    const litryn_paragraph_optimizer_line *lines = r->lines.data;
    if (!held && !placed)
    {
        return &lines[index];
    }
    *scratch = held ? project_line(r, line) : lines[index];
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
