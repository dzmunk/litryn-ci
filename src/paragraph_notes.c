#include "paragraph_optimizer_internal.h"
typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_cursor cursor;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Footnotes (LANGUAGE §8; litryn_paragraph_flow.note_bodies). Each region's footnote area sits
 * at its foot: the gap, then note lines in order, placed in units (unit_end): a hanging marker
 * with its line, a drop cap's lines together, a split paragraph's lanes together in the least band
 * holding them (lanes_band). The cursor carries the area's height (the gap
 * included once it holds a line), the next note line to place and the end of the lines owed, so
 * every decision is a function of the cursor and the line being placed:
 * - a region is entered with its area empty, and the carried lines (pending to due) are placed
 *   first, each while it fits below nothing yet placed there;
 * - a line referencing notes waits (goes to the next region) while a carry is unfinished; else it
 *   fits when its height, what the area holds and its demand fit the region: the gap if the area
 *   is empty, every line of its notes but the last, and the last's first unit;
 * - after it, the last note's further units follow while they fit below it, the rest carried.
 * The same functions run in the search and in litryn_optimizer_notes_finish, which recomputes
 * the note lines' places from the placed lines, so the two agree by construction. */

static const litryn_paragraph_flow *flow_of(const builder *b)
{
    return b->request->flow;
}

static bool active(const builder *b)
{
    const litryn_paragraph_flow *f = flow_of(b);
    return f && f->note_count;
}

static litryn_layout_unit note_height(const builder *b, size_t line)
{
    return ((const litryn_layout_unit *)b->note_heights.data)[line];
}

/* Note k's first line among the bodies' lines; k == note_count is their end. */
static size_t note_first(const builder *b, size_t k)
{
    return ((const size_t *)b->note_first.data)[k];
}

static size_t note_lines(const builder *b)
{
    return note_first(b, flow_of(b)->note_count);
}

/* A span band (`span`): its notes stand under it, in the first column after it, carried there. */
static bool span_band(const builder *b, size_t region)
{
    return b->band_flow && region < b->result->bands.length &&
           ((const litryn_paragraph_band *)b->result->bands.data)[region].columns > 1;
}

static bool note_joined(const builder *b, size_t line)
{
    return ((const unsigned char *)b->note_joins.data)[line] != 0;
}

/* The end of the lines placed together from `line`: a hanging marker, of no height, goes with the
 * line whose position it shares, and a drop cap's lines and a split paragraph's lanes go together
 * (LANGUAGE §4: neither splits across a column). */
static size_t unit_end(const builder *b, size_t line)
{
    const size_t total = note_lines(b);
    while (line < total && (note_height(b, line) == 0 || note_joined(b, line)))
    {
        ++line;
    }
    return line < total ? line + 1 : total;
}

/* A drop cap's lines in the bodies' paragraph `pi` placed as one (LANGUAGE §4), and the extent
 * its missing lines add below its last line when it is shorter than its cap. */
static litryn_result cap_lines(const litryn_paragraph_flow *f, size_t pi, size_t line_count,
                               size_t *joined, litryn_layout_unit *missing)
{
    const litryn_paragraph_flow_cap cap = litryn_paragraph_flow_cap_at(f, pi);
    *joined = cap.lines < line_count ? cap.lines : line_count;
    *missing = 0;
    if (cap.lines > line_count)
    {
        const litryn_layout_unit lacking = (litryn_layout_unit)(cap.lines - line_count);
        if (cap.pitch > INT64_MAX / lacking)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *missing = lacking * cap.pitch;
    }
    return LITRYN_OK;
}

/* A split paragraph's lanes in the bodies (`split`, LANGUAGE §4): its lines [first, first + count)
 * fill its lanes one after another in the least band holding them, placed as one unit of that
 * height, which is its last line's (note_heights); zero lanes for a paragraph not split. */
static litryn_result lanes_band(const builder *b, size_t pi, size_t first, size_t count,
                                unsigned *lanes, litryn_layout_unit *band)
{
    const litryn_paragraph_flow *f = flow_of(b);
    *lanes = litryn_paragraph_flow_lanes(f, pi);
    *band = 0;
    if (!*lanes || !count)
    {
        *lanes = 0;
        return LITRYN_OK;
    }
    if (litryn_paragraph_flow_cap_at(f, pi).lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A split paragraph has no drop cap. */
    }
    return litryn_optimizer_least_band(b->result->lines.data, first, first + count, *lanes, band);
}

litryn_result litryn_optimizer_notes_begin(builder *b)
{
    const litryn_paragraph_flow *f = flow_of(b);
    b->notes_from = b->breaks.paragraph_count;
    if (!f || !f->note_count)
    {
        if (f && (f->note_body_count || f->note_marks))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return LITRYN_OK;
    }
    if (f->note_body_count != b->breaks.paragraph_count || !f->note_bodies || !f->note_marks ||
        f->note_gap < 0 || f->note_measure < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 1; k < f->note_count; ++k)
    {
        if (f->note_marks[k] <= f->note_marks[k - 1]) /* Marks ascend. */
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* The bodies' paragraphs are the last, notes in order, each note's first one its own. */
    size_t from = f->note_body_count;
    while (from > 0 && f->note_bodies[from - 1])
    {
        --from;
    }
    unsigned expected = 1;
    for (size_t i = 0; i < f->note_body_count; ++i)
    {
        const unsigned k = f->note_bodies[i];
        if ((i < from && k) || (i >= from && (k < expected || k > expected + 1u)) ||
            (i == from && k != 1))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        expected = i >= from ? k : expected;
    }
    if (from == f->note_body_count || expected != f->note_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = from; i < f->note_body_count; ++i)
    {
        /* A body has no table and breaks to nothing: it is set in its areas. */
        if (litryn_paragraph_flow_break(f, i) || litryn_paragraph_flow_cell(f, i) ||
            litryn_paragraph_flow_span(f, i) > 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    b->notes_from = from;
    TRY(litryn_vector_init(&b->note_heights, b->result->allocator, sizeof(litryn_layout_unit),
                           _Alignof(litryn_layout_unit)));
    TRY(litryn_vector_init(&b->note_first, b->result->allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b->note_joins, b->result->allocator, 1, 1));
    TRY(litryn_vector_init(&b->result->note_positions, b->result->allocator,
                           sizeof(litryn_paragraph_flow_line),
                           _Alignof(litryn_paragraph_flow_line)));
    return litryn_vector_init(&b->result->areas, b->result->allocator,
                              sizeof(litryn_paragraph_note_area),
                              _Alignof(litryn_paragraph_note_area));
}

litryn_result litryn_optimizer_notes_heights(builder *b)
{
    const litryn_paragraph_flow *f = flow_of(b);
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    litryn_vector_clear(&b->note_heights);
    litryn_vector_clear(&b->note_first);
    litryn_vector_clear(&b->note_joins);
    unsigned note = 0;
    for (size_t i = 0; i < b->result->paragraphs.length; ++i)
    {
        const size_t pi = ps[i].input_paragraph;
        if (pi >= f->note_body_count || !f->note_bodies[pi])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (f->note_bodies[pi] != note)
        {
            note = f->note_bodies[pi];
            const size_t first = b->note_heights.length;
            TRY(litryn_vector_append(&b->note_first, &first, 1));
        }
        size_t joined;
        litryn_layout_unit missing;
        TRY(cap_lines(f, pi, ps[i].line_count, &joined, &missing));
        unsigned lanes;
        litryn_layout_unit band;
        TRY(lanes_band(b, pi, ps[i].first_line, ps[i].line_count, &lanes, &band));
        for (size_t n = 0; n < ps[i].line_count; ++n)
        {
            const litryn_paragraph_flow_line *line = &ls[ps[i].first_line + n].flow;
            litryn_layout_unit height = line->above + line->below;
            if (lanes)
            {
                height = n + 1 == ps[i].line_count ? band : 0;
            }
            else if (n + 1 == ps[i].line_count)
            {
                if (missing > INT64_MAX - height)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                height += missing;
            }
            const unsigned char joins = n + 1 < (lanes ? ps[i].line_count : joined);
            TRY(litryn_vector_append(&b->note_heights, &height, 1));
            TRY(litryn_vector_append(&b->note_joins, &joins, 1));
        }
    }
    const size_t end = b->note_heights.length;
    TRY(litryn_vector_append(&b->note_first, &end, 1));
    if (b->note_first.length != f->note_count + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; k < f->note_count; ++k)
    {
        if (note_first(b, k + 1) <= note_first(b, k))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Each note has a line: its marker's. */
        }
    }
    return LITRYN_OK;
}

size_t litryn_optimizer_note_lower_bound(const litryn_paragraph_flow *f, size_t start)
{
    if (!f->note_count || f->note_marks[f->note_count - 1] < start)
    {
        return f->note_count;
    }
    size_t lo = 0;
    size_t hi = f->note_count - 1;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (f->note_marks[mid] < start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

bool litryn_optimizer_note_demand(const builder *b, const cursor *c, size_t start, size_t end,
                                  size_t *first, size_t *last, litryn_layout_unit *demand)
{
    *first = *last = 0;
    *demand = 0;
    if (!active(b) || start >= end)
    {
        return true;
    }
    const litryn_paragraph_flow *f = flow_of(b);
    const size_t lo = litryn_optimizer_note_lower_bound(f, start);
    size_t past = lo;
    while (past < f->note_count && f->note_marks[past] < end)
    {
        ++past;
    }
    *first = lo;
    *last = past;
    if (lo == past)
    {
        return true;
    }
    if (c->region < f->region_count && span_band(b, c->region))
    {
        return true; /* Under the band: no area here, nothing to wait for. */
    }
    if (c->pending < c->due && c->region < f->region_count)
    {
        return false; /* Its notes would follow an unfinished carry: it waits. */
    }
    litryn_layout_unit need = c->area ? 0 : f->note_gap;
    const size_t to = unit_end(b, note_first(b, past - 1)); /* The last note's first line too. */
    for (size_t line = note_first(b, lo); line < to; ++line)
    {
        need += note_height(b, line);
    }
    *demand = need;
    return true;
}

/* The carried or owed lines that fit below what the region holds, from `pending`. */
static void follow(builder *b, cursor *c)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (c->region >= f->region_count || span_band(b, c->region))
    {
        return;
    }
    while (c->pending < c->due)
    {
        const size_t end = unit_end(b, c->pending);
        litryn_layout_unit need = c->area ? 0 : f->note_gap;
        for (size_t line = c->pending; line < end; ++line)
        {
            need += note_height(b, line);
        }
        /* Through litryn_optimizer_fits, so that a balancing trial learns its threshold. */
        if (end > c->due || !litryn_optimizer_fits(b, c->region, c->used + c->area, need))
        {
            return;
        }
        c->area += need;
        c->pending = end;
    }
}

void litryn_optimizer_note_place(builder *b, cursor *c, size_t first, size_t last,
                                 litryn_layout_unit demand)
{
    if (first == last)
    {
        return;
    }
    const litryn_paragraph_flow *f = flow_of(b);
    if (c->region < f->region_count && span_band(b, c->region))
    {
        c->due = note_first(b, last); /* Carried under the band. */
        return;
    }
    if (c->region < f->region_count)
    {
        c->area += demand;
        c->pending = unit_end(b, note_first(b, last - 1));
    }
    else
    {
        c->pending = note_first(b, last); /* Overset: nothing is placed. */
    }
    c->due = note_first(b, last);
    follow(b, c);
}

litryn_layout_unit litryn_optimizer_note_bound(const builder *b, const cursor *c, size_t end)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (!active(b) || b->note_first.length != f->note_count + 1)
    {
        return 0;
    }
    /* The lines owed at c and those of every note marked before `end`, pending first. */
    const size_t past = litryn_optimizer_note_lower_bound(f, end);
    const size_t to = past && note_first(b, past) > c->due ? note_first(b, past) : c->due;
    litryn_layout_unit bound = f->note_gap;
    for (size_t line = c->pending; line < to; ++line)
    {
        if (note_height(b, line) > INT64_MAX - bound)
        {
            return INT64_MAX;
        }
        bound += note_height(b, line);
    }
    return bound;
}

void litryn_optimizer_next_region(builder *b, cursor *c)
{
    ++c->region;
    c->used = 0;
    c->area = 0;
    c->row_next = 0;
    if (active(b))
    {
        follow(b, c);
    }
}

/* Stage positions in the result itself. The reader sees them only once
 * every area, lane and overset position has been checked. */
/* Records the lines a cursor placed in its region since `from`, and the area when it closes. */
static litryn_result record(builder *b, const cursor *c, size_t from,
                            litryn_paragraph_flow_line *places, litryn_layout_unit *filled)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (from == c->pending || c->region >= f->region_count)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_note_area *areas = b->result->areas.data;
    const size_t count = b->result->areas.length;
    if (!count || areas[count - 1].region != c->region)
    {
        const litryn_paragraph_note_area area = {.region = c->region};
        TRY(litryn_vector_append(&b->result->areas, &area, 1));
        *filled = 0;
    }
    for (size_t line = from; line < c->pending; ++line)
    {
        places[line].area = b->result->areas.length;
        places[line].block_start = *filled;
        *filled += note_height(b, line);
    }
    ((litryn_paragraph_note_area *)b->result->areas.data)[b->result->areas.length - 1].height =
        *filled;
    return LITRYN_OK;
}

/* The end of the text lines placed as one from `line` (of `lines`) for their notes: a table row's
 * cells, or a split paragraph's part in one region; else line + 1. */
static size_t litryn_optimizer_note_unit(const builder *b, size_t line, size_t lines)
{
    const litryn_paragraph_flow *f = flow_of(b);
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t paragraph = ls[line].selected.paragraph;
    size_t end = line + 1;
    if (litryn_paragraph_flow_cell(f, paragraph))
    {
        /* The row's last paragraph, the one closing it; with cells spanning rows
         * (litryn_paragraph_flow.row_spans), that of the last row they span. */
        size_t closes = paragraph;
        size_t rows = 1;
        for (;;)
        {
            if (litryn_paragraph_flow_row_span(f, closes) > rows)
            {
                rows = litryn_paragraph_flow_row_span(f, closes);
            }
            if (closes + 1 >= f->cell_count ||
                ((litryn_paragraph_flow_cell(f, closes) & LITRYN_FLOW_ROW_CLOSES) && --rows == 0))
            {
                break;
            }
            ++closes;
        }
        while (end < lines && ls[end].selected.paragraph <= closes &&
               ls[end].flow.region == ls[line].flow.region)
        {
            ++end;
        }
    }
    else if (litryn_paragraph_flow_lanes(f, paragraph))
    {
        while (end < lines && ls[end].selected.paragraph == paragraph &&
               ls[end].flow.region == ls[line].flow.region)
        {
            ++end;
        }
    }
    return end;
}

litryn_result litryn_optimizer_notes_band_height(builder *b, size_t first, size_t end,
                                                 litryn_layout_unit *height)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (!active(b) || b->note_first.length != f->note_count + 1)
    {
        return LITRYN_OK;
    }
    /* The rule over the text placed so far, as litryn_optimizer_notes_finish runs it. */
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t lines = b->result->line_count;
    cursor c = {.region = 0};
    follow(b, &c);
    litryn_layout_unit bottom = 0; /* The text's in c.region. */
    for (size_t i = 0; i < lines; ++i)
    {
        const litryn_paragraph_flow_line *line = &ls[i].flow;
        if (line->region >= f->region_count)
        {
            break;
        }
        while (c.region < line->region)
        {
            if (c.region >= first && c.region < end && bottom + c.area > *height)
            {
                *height = bottom + c.area;
            }
            litryn_optimizer_next_region(b, &c);
            bottom = 0;
        }
        const size_t unit = litryn_optimizer_note_unit(b, i, lines);
        c.used = 0;
        for (size_t k = i; k < unit; ++k)
        {
            const litryn_layout_unit e =
                ls[k].flow.block_start + ls[k].flow.above + ls[k].flow.below;
            c.used = e > c.used ? e : c.used;
        }
        bottom = c.used > bottom ? c.used : bottom;
        size_t notes_first;
        size_t notes_last;
        litryn_layout_unit demand;
        if (litryn_optimizer_note_demand(b, &c, ls[i].selected.logical_start,
                                         ls[unit - 1].selected.consumed_boundary, &notes_first,
                                         &notes_last, &demand))
        {
            litryn_optimizer_note_place(b, &c, notes_first, notes_last, demand);
        }
        i = unit - 1;
    }
    if (c.region >= first && c.region < end && bottom + c.area > *height)
    {
        *height = bottom + c.area;
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_notes_finish(builder *b)
{
    if (!active(b))
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_flow *f = flow_of(b);
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    litryn_vector *positions = &b->result->note_positions;
    positions->length = 0;
    litryn_paragraph_line_reader reader = {.result = b->result, .paragraph = b->notes_from};
    if (b->result->paragraphs.length != b->breaks.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t text_lines = ps[b->notes_from].first_line;
    const size_t total = note_lines(b);
    if (b->result->line_count - text_lines != total)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* The bodies compose as their heights were given. */
    }
    TRY(litryn_vector_reserve(positions, total));
    litryn_paragraph_flow_line *places = positions->data;
    for (size_t i = b->notes_from, j = 0; i < b->result->paragraphs.length; ++i)
    {
        size_t joined;
        litryn_layout_unit missing;
        TRY(cap_lines(f, ps[i].input_paragraph, ps[i].line_count, &joined, &missing));
        unsigned lanes;
        litryn_layout_unit band;
        TRY(lanes_band(b, ps[i].input_paragraph, ps[i].first_line, ps[i].line_count, &lanes,
                       &band));
        for (size_t n = 0; n < ps[i].line_count; ++n, ++j)
        {
            litryn_paragraph_flow_line *line = &places[j];
            *line = litryn_paragraph_position_read(&reader, text_lines + j).flow;
            line->area = 0;
            const bool last = n + 1 == ps[i].line_count;
            const litryn_layout_unit height = lanes  ? (last ? band : 0)
                                              : last ? line->above + line->below + missing
                                                     : line->above + line->below;
            if (height != note_height(b, j))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_result status = LITRYN_OK;
    b->result->areas.length = 0;
    cursor c = {.region = 0};
    litryn_layout_unit filled = 0;
    bool overset = false;
    follow(b, &c);
    for (size_t i = 0; status == LITRYN_OK && i < text_lines && !overset; ++i)
    {
        const litryn_paragraph_line_position chosen = litryn_paragraph_position_read(&reader, i);
        const litryn_paragraph_flow_line *line = &chosen.flow;
        if (line->region >= f->region_count)
        {
            overset = true; /* Main text overset: no note line is placed. */
            break;
        }
        while (status == LITRYN_OK && c.region < line->region)
        {
            const size_t from = c.pending;
            litryn_optimizer_next_region(b, &c);
            status = record(b, &c, from, places, &filled);
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        if (line->region != c.region)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        /* The lines placed as one: a table's row (its cells side by side) or a split paragraph's
         * part in one region (its lanes); else the line. */
        const size_t end =
            f->cell_count || f->split_count ? litryn_optimizer_note_unit(b, i, text_lines) : i + 1;
        c.used = 0;
        for (size_t k = i; k < end; ++k)
        {
            const litryn_paragraph_flow_line value =
                k == i ? chosen.flow : litryn_paragraph_position_read(&reader, k).flow;
            const litryn_paragraph_flow_line *unit = &value;
            const litryn_layout_unit bottom = unit->block_start + unit->above + unit->below;
            if (unit->region != c.region)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            c.used = bottom > c.used ? bottom : c.used;
        }
        size_t first;
        size_t last;
        litryn_layout_unit demand;
        if (status == LITRYN_OK &&
            !litryn_optimizer_note_demand(
                b, &c, chosen.logical_start,
                end == i + 1 ? chosen.consumed_boundary
                             : litryn_paragraph_position_read(&reader, end - 1).consumed_boundary,
                &first, &last, &demand))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT; /* The search never placed a waiting line. */
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        const size_t from = c.pending;
        litryn_optimizer_note_place(b, &c, first, last, demand);
        status = record(b, &c, from, places, &filled);
        i = end - 1;
    }
    /* Carries go on past the text's last line, a region at a time, into the regions after. */
    while (status == LITRYN_OK && !overset && c.pending < c.due && c.region < f->region_count)
    {
        const size_t from = c.pending;
        litryn_optimizer_next_region(b, &c);
        status = record(b, &c, from, places, &filled);
    }
    if (status == LITRYN_OK)
    {
        /* With the text overset no note line is placed, as each follows every text line; else
         * the lines a carry could not place, the last ones, are overset. The areas stay: the
         * text was placed above them. */
        /* Unplaced lines follow in the virtual suffix, after the text's when it reached it. */
        litryn_layout_unit virtual_used =
            b->text_end.region >= f->region_count ? b->text_end.used : 0;
        /* A split paragraph's lines fill its lanes from its unit's top, where each was recorded;
         * in the virtual suffix they stack in one lane. */
        unsigned lanes = 0;
        unsigned lane = 0;
        litryn_layout_unit band = 0;
        litryn_layout_unit lane_used = 0;
        size_t paragraph = b->notes_from;
        size_t paragraph_end = text_lines;
        for (size_t j = 0; status == LITRYN_OK && j < total; ++j)
        {
            litryn_paragraph_flow_line *line = &places[j];
            while (status == LITRYN_OK && text_lines + j == paragraph_end &&
                   paragraph < b->result->paragraphs.length)
            {
                status = lanes_band(b, ps[paragraph].input_paragraph, ps[paragraph].first_line,
                                    ps[paragraph].line_count, &lanes, &band);
                paragraph_end = ps[paragraph].first_line + ps[paragraph].line_count;
                ++paragraph;
                lane = 0;
                lane_used = 0;
            }
            if (status != LITRYN_OK)
            {
                break;
            }
            const litryn_layout_unit height = line->above + line->below;
            if (lanes && lane_used && height > band - lane_used)
            {
                ++lane;
                lane_used = 0;
            }
            if (!overset && line->area)
            {
                line->region =
                    ((const litryn_paragraph_note_area *)b->result->areas.data)[line->area - 1]
                        .region;
                line->block_start += lanes ? lane_used : 0;
                line->lane = lanes ? lane : 0;
            }
            else
            {
                line->region = f->region_count;
                line->block_start = virtual_used;
                line->lane = 0;
                line->area = 0;
                const litryn_layout_unit step = lanes ? height : note_height(b, j);
                if (step > INT64_MAX - virtual_used)
                {
                    status = LITRYN_ERROR_LIMIT;
                    break;
                }
                virtual_used += step;
            }
            lane_used += height;
        }
    }
    if (status == LITRYN_OK)
    {
        positions->length = total;
    }
    return status;
}
