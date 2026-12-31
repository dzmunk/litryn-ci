#include "paragraph_optimizer_internal.h"

/* Paragraph `index`: a held one's plan, else its fresh record. */
static const struct litryn_optimizer_plan *
selected_plan(const litryn_paragraph_optimizer_result *r, size_t index,
              litryn_driver_reader *reader, const litryn_paragraph_optimizer_paragraph **fresh)
{
    size_t slot = index;
    const struct litryn_optimizer_plan *plan =
        r->held_paragraphs.held && litryn_plan_ranges_held(&r->held_paragraphs, index, &slot)
            ? litryn_driver_record_at(r->plans, reader, index)
            : NULL;
    if (!plan)
    {
        *fresh = (const litryn_paragraph_optimizer_paragraph *)r->paragraphs.data + slot;
    }
    return plan;
}

/* The lines of the paragraphs before `index` in the walk's generation. */
static size_t lines_before(const litryn_paragraph_optimizer_result *r, size_t index)
{
    size_t bases[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(r->plans, index, bases);
    return bases[LITRYN_PLAN_LINES];
}

/* Balanced columns' paragraphs start in them from the floors that gives them. */
static bool balanced_floor(const litryn_optimizer_bands *bands, size_t index, size_t *region,
                           litryn_paragraph_keep_reason *reason, size_t *cause)
{
    const litryn_optimizer_run *run = litryn_optimizer_run_at(bands, index, LITRYN_RUN_PARAGRAPH);
    if (!run->balanced || index < run->balanced_paragraph ||
        index - run->balanced_paragraph >= run->balanced->floors.length)
    {
        return false;
    }
    const litryn_balanced_floor *floor = (const litryn_balanced_floor *)run->balanced->floors.data +
                                         (index - run->balanced_paragraph);
    *region = floor->region;
    *reason = floor->reason;
    *cause = floor->reason ? run->balanced_paragraph + floor->cause : 0;
    return true;
}

struct litryn_paragraph_reasons
{
    litryn_allocator allocator;
    size_t references, count;
    const litryn_driver_sequence *starts;
    litryn_optimizer_bands *bands;
};

/* Without a saved generation all paragraphs are fresh. Only starts at which a
 * keep moved a group are needed, with no cursor geometry for an explanation. */
static litryn_result fresh_moves(const litryn_paragraph_optimizer_result *r,
                                 litryn_paragraph_reasons *out)
{
    if (r->paragraphs.length != out->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_paragraph_optimizer_paragraph *p = r->paragraphs.data;
    const litryn_optimizer_cursor none = {0};
    litryn_paragraph_start_runs runs = {0};
    litryn_result s = litryn_paragraph_start_runs_init(&runs, r->allocator);
    for (size_t i = 0; s == LITRYN_OK && i < out->count; ++i)
    {
        if (p[i].floor_reason && p[i].start_region_floor)
        {
            if (p[i].floor_cause < i || p[i].floor_cause >= out->count)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            const litryn_paragraph_move move = {.reason = (unsigned)p[i].floor_reason,
                                                .distance = p[i].floor_cause - i};
            if (i && !runs.runs.length)
            {
                s = litryn_paragraph_start_note(&runs, 0, &none, &none, (litryn_paragraph_move){0});
            }
            if (s == LITRYN_OK)
            {
                s = litryn_paragraph_start_note(&runs, i, &none, &none, move);
            }
        }
    }
    if (s == LITRYN_OK && runs.runs.length)
    {
        litryn_driver_sequence *starts = NULL;
        s = litryn_paragraph_starts_build(out->allocator, &runs, out->count, &starts);
        out->starts = starts;
    }
    litryn_vector_destroy(&runs.runs);
    return s;
}

litryn_result litryn_paragraph_reasons_create(const litryn_paragraph_optimizer_view *view,
                                              const litryn_paragraph_reuse *reuse,
                                              litryn_paragraph_reasons **out)
{
    const litryn_paragraph_optimizer_result *r = view->result;
    const litryn_allocator a = reuse ? litryn_paragraph_reuse_allocator(reuse) : r->allocator;
    litryn_paragraph_reasons *m;
    litryn_result s =
        litryn_allocate(a, sizeof(*m), _Alignof(litryn_paragraph_reasons), (void **)&m);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *m = (litryn_paragraph_reasons){.allocator = a,
                                    .references = 1,
                                    .count = view->paragraph_count,
                                    .bands = litryn_optimizer_bands_held(r->bands)};
    if (r->starts)
    {
        litryn_driver_sequence_hold(r->starts);
        m->starts = r->starts;
    }
    else
    {
        s = fresh_moves(r, m);
        if (s != LITRYN_OK)
        {
            litryn_paragraph_reasons_drop(m);
            return s;
        }
    }
    *out = m;
    return LITRYN_OK;
}

litryn_paragraph_reasons *litryn_paragraph_reasons_held(litryn_paragraph_reasons *m)
{
    if (m)
    {
        ++m->references;
    }
    return m;
}

void litryn_paragraph_reasons_drop(litryn_paragraph_reasons *m)
{
    if (m && !--m->references)
    {
        litryn_driver_sequence_drop(m->starts);
        litryn_optimizer_bands_drop(m->bands);
        litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_paragraph_reasons));
    }
}

size_t litryn_paragraph_reasons_count(const litryn_paragraph_reasons *m)
{
    return m ? m->count : 0;
}

litryn_paragraph_keep_reason litryn_paragraph_reason_at(const litryn_paragraph_reasons *m, size_t i,
                                                        size_t *cause)
{
    const litryn_paragraph_move move = litryn_paragraph_move_at(m->starts, i);
    litryn_paragraph_keep_reason reason = (litryn_paragraph_keep_reason)move.reason;
    *cause = move.reason ? i + move.distance : 0;
    size_t region;
    if (balanced_floor(m->bands, i, &region, &reason, cause) && !region)
    {
        *cause = 0;
        return LITRYN_PARAGRAPH_KEEP_NONE;
    }
    return reason;
}

/* A held plan gives the lines. Its generation's starts say which keep
 * moved them, even if this build skipped the group. */
static const litryn_paragraph_optimizer_paragraph *
held_selection(litryn_paragraph_selection *choice, const struct litryn_optimizer_plan *plan,
               size_t index, size_t first)
{
    choice->plan = plan;
    choice->first_line = first;
    choice->input_paragraph = index;
    choice->floor_reason = LITRYN_PARAGRAPH_KEEP_NONE;
    choice->floor_cause = 0;
    return litryn_optimizer_plan_summary(plan, &choice->identity);
}

litryn_paragraph_optimizer_paragraph
litryn_optimizer_plan_paragraph(const struct litryn_optimizer_plan *e, size_t index,
                                size_t first_line)
{
    litryn_paragraph_selection choice;
    litryn_paragraph_optimizer_paragraph p = *held_selection(&choice, e, index, first_line);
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
    const litryn_paragraph_optimizer_paragraph *fresh = NULL;
    const struct litryn_optimizer_plan *plan = selected_plan(r, index, &reader, &fresh);
    litryn_paragraph_optimizer_paragraph p =
        plan ? litryn_optimizer_plan_paragraph(plan, index, lines_before(r, index)) : *fresh;
    if (plan)
    {
        const litryn_paragraph_move move = litryn_paragraph_move_at(r->starts, index);
        p.floor_reason = (litryn_paragraph_keep_reason)move.reason;
        p.floor_cause = move.reason ? index + move.distance : 0;
    }
    (void)balanced_floor(r->bands, index, &p.start_region_floor, &p.floor_reason, &p.floor_cause);
    return p;
}

size_t litryn_paragraph_gave_next(const litryn_paragraph_optimizer_result *r, size_t from)
{
    if (r->plans)
    {
        return litryn_driver_sequence_find_flagged(r->plans, from, LITRYN_PLAN_GAVE);
    }
    const litryn_paragraph_optimizer_paragraph *fresh = r->paragraphs.data;
    while (from < r->paragraphs.length && !fresh[from].gave)
    {
        ++from;
    }
    return from;
}

const litryn_paragraph_selection *
litryn_paragraph_selection_read(litryn_paragraph_line_reader *reader, size_t paragraph)
{
    if (!reader->current || reader->paragraph != paragraph)
    {
        const litryn_paragraph_optimizer_result *r = reader->result;
        const bool next = reader->current && reader->paragraph + 1 == paragraph;
        litryn_paragraph_selection *choice = &reader->selection;
        const size_t after = choice->first_line + choice->line_count;
        const litryn_paragraph_optimizer_paragraph *p = NULL;
        choice->plan = selected_plan(r, paragraph, &reader->plans, &p);
        if (choice->plan)
        {
            /* Reading in order has counted the lines before it. */
            p = held_selection(choice, choice->plan, paragraph,
                               next ? after : lines_before(r, paragraph));
            choice->start =
                litryn_paragraph_start_read(&reader->starts, r->starts, r->plans, paragraph);
            choice->floor_reason = (litryn_paragraph_keep_reason)reader->starts.move.reason;
            choice->floor_cause =
                choice->floor_reason ? paragraph + reader->starts.move.distance : 0;
        }
        else
        {
            choice->start = NULL;
            choice->identity = p->identity;
            choice->first_line = p->first_line;
            choice->input_paragraph = p->input_paragraph;
            choice->floor_reason = p->floor_reason;
            choice->floor_cause = p->floor_cause;
        }
        choice->line_count = p->line_count;
        choice->start_region_floor = p->start_region_floor;
        (void)balanced_floor(r->bands, paragraph, &choice->start_region_floor,
                             &choice->floor_reason, &choice->floor_cause);
        reader->paragraph = paragraph;
        reader->current = true;
    }
    return &reader->selection;
}

/* The plan holding held line `line`, its paragraph and the line's place in it. */
static const struct litryn_optimizer_plan *line_plan(const litryn_paragraph_optimizer_result *r,
                                                     size_t line, size_t *paragraph, size_t *within)
{
    litryn_driver_chunk chunk;
    *paragraph = litryn_driver_sequence_find(r->plans, LITRYN_PLAN_LINES, line);
    (void)litryn_driver_sequence_chunk(r->plans, *paragraph, &chunk);
    *within = line - chunk.base[LITRYN_PLAN_LINES];
    return chunk.record;
}

static bool line_held(const litryn_paragraph_optimizer_result *r, size_t line, size_t *slot)
{
    *slot = line;
    return r->held_lines.held && litryn_plan_ranges_held(&r->held_lines, line, slot);
}

static const litryn_optimizer_plan_line *held_score(const litryn_paragraph_optimizer_result *r,
                                                    size_t line, size_t *slot)
{
    if (!line_held(r, line, slot))
    {
        return NULL;
    }
    size_t at;
    size_t within;
    const struct litryn_optimizer_plan *e = line_plan(r, line, &at, &within);
    return litryn_optimizer_plan_record(e, within);
}

size_t litryn_optimizer_taken_by(litryn_paragraph_line_reader *reader, size_t region)
{
    const litryn_paragraph_optimizer_result *r = reader->result;
    if (region >= r->taken_from)
    {
        const size_t at = region - r->taken_from;
        return at < r->taken.length ? ((const size_t *)r->taken.data)[at] : r->notes_taken;
    }
    const litryn_optimizer_run *run = litryn_optimizer_run_at(r->bands, region, LITRYN_RUN_REGION);
    if (region >= run->leaves)
    {
        const size_t at = region - run->leaves;
        const size_t *owed = (const size_t *)r->bands->owed.data + run->owed_at;
        return (run->closed ? run->due : r->notes_taken) - (at < run->owed_count ? owed[at] : 0);
    }
    /* The paragraph that went on from it, or, where that is a table's row, its first one. */
    size_t steps = 0;
    for (size_t pi = litryn_paragraph_start_reaching(r->starts, region + 1, &steps);; ++pi)
    {
        const litryn_optimizer_cursor *start =
            litryn_paragraph_start_read(&reader->leaving, r->starts, r->plans, pi);
        const struct litryn_optimizer_plan *plan =
            litryn_driver_record_at(r->plans, &reader->plans, pi);
        if (region < start->region + litryn_optimizer_plan_step(plan)->region ||
            pi + 1 == litryn_optimizer_paragraph_count(r))
        {
            return start->pending + litryn_optimizer_plan_exit(plan, region - start->region);
        }
    }
}

/* The area of the first region from `region` on that holds more of the notes' lines than those
 * before their line `at`, which one of them does. */
static void area_from(litryn_paragraph_line_reader *reader, size_t region, size_t at)
{
    /* Areas follow each other closely: the further on, the longer the steps. */
    const size_t last = reader->result->region_count - 1;
    size_t high = region;
    for (size_t step = 1; high < last && litryn_optimizer_taken_by(reader, high) <= at; step *= 2)
    {
        region = high + 1;
        high = last - high > step ? high + step : last;
    }
    while (region < high)
    {
        const size_t middle = region + (high - region) / 2;
        if (litryn_optimizer_taken_by(reader, middle) <= at)
        {
            region = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    const size_t first = region ? litryn_optimizer_taken_by(reader, region - 1) : 0;
    const size_t past = litryn_optimizer_taken_by(reader, region);
    reader->area =
        (litryn_note_area){.region = region,
                           .first = first,
                           .lines = past - first,
                           .height = litryn_note_extent(reader->result->notes, first, past)};
}

bool litryn_paragraph_area_next(litryn_paragraph_line_reader *reader, litryn_note_area *area)
{
    const size_t next = area->first + area->lines;
    if (next >= reader->result->notes_held)
    {
        return false;
    }
    area_from(reader, area->lines ? area->region + 1 : 0, next);
    *area = reader->area;
    return true;
}

/* Where a line of the result stands, `own` the place its paragraph gives it: balanced columns'
 * lines stand as those say, and a note line's place is its area's, once the text is placed. */
static litryn_paragraph_flow_line placed(litryn_paragraph_line_reader *reader, size_t line,
                                         litryn_paragraph_flow_line own)
{
    const litryn_paragraph_optimizer_result *r = reader->result;
    const litryn_optimizer_run *run = litryn_optimizer_run_at(r->bands, line, LITRYN_RUN_LINE);
    if (run->balanced && line >= run->balanced_line &&
        line - run->balanced_line < run->balanced->places.length)
    {
        const litryn_paragraph_flow_line *places = run->balanced->places.data;
        return places[line - run->balanced_line];
    }
    const litryn_note_measurements *m = r->notes;
    const size_t first = m ? r->line_count - litryn_note_line_count(m) : SIZE_MAX;
    if (!m || line < first)
    {
        return own;
    }
    const size_t at = line - first;
    const litryn_note_lane *lanes = m->lanes.length ? m->lanes.data : NULL;
    own.area = false;
    own.lane = 0;
    if (at >= r->notes_placed)
    {
        own.region = r->region_count;
        own.block_start =
            r->notes_virtual + (lanes ? lanes[at].stacked - lanes[r->notes_placed].stacked
                                      : litryn_note_extent(m, r->notes_placed, at));
        return own;
    }
    const litryn_note_area *area = &reader->area;
    if (at < area->first || at - area->first >= area->lines)
    {
        area_from(reader, at < area->first ? 0 : area->region + (area->lines != 0), at);
    }
    own.region = area->region;
    own.area = true;
    own.block_start = litryn_note_extent(m, area->first, at) + (lanes ? lanes[at].used : 0);
    own.lane = lanes ? (size_t)lanes[at].lane : 0;
    return own;
}

/* The last paragraph that starts at line `line` or before, with lines or none. */
static size_t line_paragraph(const litryn_paragraph_optimizer_result *r, size_t line)
{
    if (r->plans)
    {
        return litryn_driver_sequence_find(r->plans, LITRYN_PLAN_LINES, line);
    }
    const litryn_paragraph_optimizer_paragraph *all = r->paragraphs.data;
    size_t low = 0;
    size_t high = r->paragraphs.length;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (all[middle].first_line <= line)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* Line `line`, the reader left at its paragraph, and that paragraph's plan if it is held. */
static const litryn_paragraph_optimizer_line *read_line(litryn_paragraph_line_reader *reader,
                                                        size_t line,
                                                        const struct litryn_optimizer_plan **plan)
{
    const litryn_paragraph_optimizer_result *r = reader->result;
    const litryn_paragraph_selection *p =
        litryn_paragraph_selection_read(reader, reader->paragraph);
    if (line < p->first_line || line - p->first_line > p->line_count)
    {
        /* Another place, in either direction. */
        p = litryn_paragraph_selection_read(reader, line_paragraph(r, line));
    }
    for (size_t next = reader->paragraph + 1; line - p->first_line >= p->line_count; ++next)
    {
        p = litryn_paragraph_selection_read(reader, next);
    }
    *plan = p->plan;
    if (p->plan)
    {
        return &litryn_optimizer_plan_record(p->plan, line - p->first_line)->value;
    }
    size_t index;
    (void)line_held(r, line, &index);
    return (const litryn_paragraph_optimizer_line *)r->lines.data + index;
}

/* Where the line `l` of the reader's paragraph stands. */
static litryn_paragraph_flow_line flow_of(litryn_paragraph_line_reader *reader, size_t line,
                                          const litryn_paragraph_optimizer_line *l)
{
    const litryn_paragraph_selection *p = &reader->selection;
    return placed(reader, line,
                  p->start ? litryn_optimizer_plan_position(p->plan, line - p->first_line, p->start)
                           : l->flow);
}

/* That of a row placed in this build; its region SIZE_MAX for a paragraph that closes none. */
static litryn_paragraph_row_foot fresh_foot(const litryn_paragraph_optimizer_result *r,
                                            size_t paragraph)
{
    const litryn_optimizer_foot *feet = r->feet.data;
    size_t low = 0;
    size_t high = r->feet.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (feet[middle].paragraph < paragraph)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low < r->feet.length && feet[low].paragraph == paragraph
               ? (litryn_paragraph_row_foot){.region = feet[low].region,
                                             .used = feet[low].used,
                                             .reserved = feet[low].reserved}
               : (litryn_paragraph_row_foot){.region = SIZE_MAX};
}

/* That of a held row: its plan's. */
static litryn_paragraph_row_foot held_foot(litryn_paragraph_line_reader *reader, size_t paragraph)
{
    const litryn_paragraph_optimizer_result *r = reader->result;
    const litryn_optimizer_row *row =
        litryn_optimizer_plan_row(litryn_driver_record_at(r->plans, &reader->plans, paragraph));
    if (!row || !row->closes)
    {
        return (litryn_paragraph_row_foot){.region = SIZE_MAX};
    }
    const litryn_optimizer_cursor *at =
        litryn_paragraph_start_read(&reader->rows, r->starts, r->plans, paragraph);
    return (litryn_paragraph_row_foot){.region = at->region + row->next.region,
                                       .used = row->foot + (row->next.region ? 0 : at->used),
                                       .reserved = row->reserved};
}

litryn_paragraph_row_foot litryn_paragraph_row_read(litryn_paragraph_line_reader *reader,
                                                    const litryn_paragraph_flow *f,
                                                    size_t paragraph)
{
    const litryn_plan_ranges *held = &reader->result->held_paragraphs;
    size_t slot;
    litryn_paragraph_row_foot foot = held->held && litryn_plan_ranges_held(held, paragraph, &slot)
                                         ? held_foot(reader, paragraph)
                                         : fresh_foot(reader->result, paragraph);
    size_t next = paragraph + 1;
    /* What holds back room for the footer rows keeps nothing with it that parts from it. */
    if (foot.reserved && next < f->cell_count &&
        litryn_optimizer_row_parts(f, next, litryn_paragraph_flow_keep(f, paragraph).with_next))
    {
        while (next + 1 < f->cell_count &&
               !(litryn_paragraph_flow_cell(f, next) & LITRYN_FLOW_ROW_CLOSES))
        {
            ++next;
        }
        const size_t region = held->held && litryn_plan_ranges_held(held, next, &slot)
                                  ? held_foot(reader, next).region
                                  : fresh_foot(reader->result, next).region;
        foot.repeated = region != foot.region && region < f->region_count ? foot.reserved : 0;
    }
    return foot;
}

size_t litryn_paragraph_area_text(litryn_paragraph_line_reader *reader,
                                  const litryn_note_area *area)
{
    const litryn_paragraph_optimizer_result *r = reader->result;
    if (!r->notes)
    {
        return SIZE_MAX;
    }
    const size_t first = r->line_count - litryn_note_line_count(r->notes) + area->first;
    for (size_t line = first; line < first + area->lines; ++line)
    {
        const litryn_paragraph_flow_line own = litryn_paragraph_flow_read(reader, line);
        if (own.above + own.below > 0)
        {
            return line;
        }
    }
    return SIZE_MAX;
}

litryn_paragraph_flow_line litryn_paragraph_flow_read(litryn_paragraph_line_reader *reader,
                                                      size_t line)
{
    const struct litryn_optimizer_plan *plan;
    const litryn_paragraph_optimizer_line *l = read_line(reader, line, &plan);
    return flow_of(reader, line, l);
}

litryn_paragraph_line_position litryn_paragraph_position_read(litryn_paragraph_line_reader *reader,
                                                              size_t line)
{
    const struct litryn_optimizer_plan *plan;
    const litryn_paragraph_optimizer_line *l = read_line(reader, line, &plan);
    size_t start = 0;
    if (plan)
    {
        litryn_typesetting_view text;
        (void)litryn_typesetting_get(reader->result->typesetting, &text);
        start = litryn_typesetting_paragraph_at(&text, reader->paragraph).logical_start;
    }
    return (litryn_paragraph_line_position){.flow = flow_of(reader, line, l),
                                            .logical_start = start + l->selected.logical_start,
                                            .consumed_boundary =
                                                start + l->selected.consumed_boundary};
}

litryn_paragraph_note_lines litryn_paragraph_note_read(const litryn_paragraph_optimizer_result *r,
                                                       size_t note, size_t mark)
{
    const litryn_note_measurements *m = r->notes;
    litryn_paragraph_note_lines out = {.mark = SIZE_MAX,
                                       .first_line = r->line_count - litryn_note_line_count(m) +
                                                     ((const size_t *)m->first.data)[note]};
    /* The last paragraph that starts at the mark or before. */
    litryn_typesetting_view text;
    (void)litryn_typesetting_get(r->typesetting, &text);
    size_t low = 0;
    size_t high = litryn_optimizer_paragraph_count(r);
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (litryn_typesetting_paragraph_at(&text, middle).logical_start <= mark)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    litryn_paragraph_line_reader reader = {.result = r, .paragraph = low};
    const litryn_paragraph_selection *p = litryn_paragraph_selection_read(&reader, low);
    const size_t end = p->first_line + p->line_count;
    for (size_t line = p->first_line; line < end && out.mark == SIZE_MAX; ++line)
    {
        const litryn_paragraph_line_position l = litryn_paragraph_position_read(&reader, line);
        out.mark = l.logical_start <= mark && mark < l.consumed_boundary ? line : SIZE_MAX;
    }
    return out;
}

/* A held line in this result's story: its plan names every position from its paragraph's. */
static litryn_paragraph_optimizer_line project_line(const litryn_paragraph_optimizer_result *r,
                                                    size_t line)
{
    size_t pi;
    size_t k;
    const struct litryn_optimizer_plan *e = line_plan(r, line, &pi, &k);
    litryn_typesetting_view text;
    (void)litryn_typesetting_get(r->typesetting, &text);
    const size_t start = litryn_typesetting_paragraph_at(&text, pi).logical_start;
    litryn_paragraph_start_reader reader = {0};
    litryn_paragraph_optimizer_line l = litryn_optimizer_plan_record(e, k)->value;
    litryn_line_plan_line *a = &l.selected;
    l.fast_selection = false;
    l.flow = litryn_optimizer_plan_position(
        e, k, litryn_paragraph_start_read(&reader, r->starts, r->plans, pi));
    a->paragraph = pi;
    a->logical_start += start;
    a->visible_end += start;
    a->consumed_boundary += start;
    l.origin = litryn_optimizer_plan_origin(e, k);
    return l;
}

const litryn_paragraph_optimizer_line *
litryn_optimizer_read_line(const litryn_paragraph_optimizer_result *r, size_t line,
                           litryn_paragraph_optimizer_line *scratch)
{
    size_t index;
    const bool held = line_held(r, line, &index);
    const litryn_paragraph_optimizer_line *lines = r->lines.data;
    if (!held && (!r->notes || line < r->line_count - litryn_note_line_count(r->notes)))
    {
        return &lines[index];
    }
    *scratch = held ? project_line(r, line) : lines[index];
    litryn_paragraph_line_reader reader = {.result = r};
    scratch->flow = placed(&reader, line, scratch->flow);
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
