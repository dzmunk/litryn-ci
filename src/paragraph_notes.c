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
 * holding them (lanes_band), and the lines a note's keeps hold together
 * (litryn_paragraph_keep_parts), which give way where a region has no room for them. The cursor
 * carries the area's height (the gap included once it holds a line), the next note line to place
 * and the end of the lines owed, so every decision is a function of the cursor and the line being
 * placed:
 * - a region is entered with its area empty, and the carried lines (pending to due) are placed
 *   first, each while it fits below nothing yet placed there;
 * - a line referencing notes waits (goes to the next region) while a carry is unfinished; else it
 *   fits when its height, what the area holds and its claim fit the region: the gap if the area
 *   is empty, every line of its notes but the last, and the last's first unit;
 * - after it, the last note's further units follow while they fit below it, the rest carried.
 * The same functions run in the search and in litryn_optimizer_notes_finish, which fills the
 * areas again from the placed lines and where each left the cursor (unit_foot), so the two agree. A
 * note line's place is not stored: it follows from its area and the heights before it there
 * (paragraph_plan_read.c). */

static const litryn_paragraph_flow *flow_of(const builder *b)
{
    return b->request->flow;
}

static bool active(const builder *b)
{
    const litryn_paragraph_flow *f = flow_of(b);
    return f && f->note_count;
}

/* Note k's first line among the bodies' lines; k == note_count is their end. */
static size_t note_first(const builder *b, size_t k)
{
    return ((const size_t *)b->notes->first.data)[k];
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

/* The end of the lines placed together from `line`: a hanging marker, of no height, goes with the
 * line whose position it shares, and a drop cap's lines and a split paragraph's lanes go together
 * (LANGUAGE §4: neither splits across a column); `kept`, the lines a note's keeps hold together
 * too. */
static size_t unit_end(const builder *b, size_t line, bool kept)
{
    const size_t total = note_lines(b);
    const litryn_note_join least = kept ? LITRYN_NOTE_KEPT : LITRYN_NOTE_ONE;
    while (line < total &&
           (litryn_note_height(b->notes, line) == 0 || litryn_note_joined(b->notes, line) >= least))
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
    if (f->note_marks[f->note_count - 1] >=
        litryn_linebreak_paragraph_at(&b->breaks, from).logical_start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A mark stands in the text, not in a body. */
    }
    b->notes_from = from;
    return LITRYN_OK;
}

/* How the lines of a paragraph of the bodies go into an area. */
typedef struct body_paragraph
{
    size_t lines, joined;       /* The first `joined` as one: a drop cap's. */
    litryn_layout_unit missing; /* Below its last line, where it is shorter than its cap. */
    unsigned lanes;             /* It is split into so many, filled in `band`; zero: not split. */
    litryn_layout_unit band;
    litryn_paragraph_keep keep;
} body_paragraph;

static litryn_result body_open(const builder *b, size_t pi, size_t first, size_t lines,
                               body_paragraph *out)
{
    const litryn_paragraph_flow *f = flow_of(b);
    *out = (body_paragraph){.lines = lines, .keep = litryn_paragraph_flow_keep(f, pi)};
    TRY(cap_lines(f, pi, lines, &out->joined, &out->missing));
    return lanes_band(b, pi, first, lines, &out->lanes, &out->band);
}

/* Line n, `own` high by itself: the height it takes there, and how it goes with the next. */
static litryn_result body_line(const body_paragraph *p, size_t n, litryn_layout_unit own,
                               litryn_layout_unit *height, litryn_note_join *join)
{
    const bool last = n + 1 == p->lines;
    if (last && p->missing > INT64_MAX - own)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *height = p->lanes ? (last ? p->band : 0) : own + (last ? p->missing : 0);
    *join = n + 1 < (p->lanes ? p->lines : p->joined)               ? LITRYN_NOTE_ONE
            : litryn_paragraph_keep_parts(p->keep, n + 1, p->lines) ? LITRYN_NOTE_PARTS
                                                                    : LITRYN_NOTE_KEPT;
    return LITRYN_OK;
}

/* Appends the measured lines of the body paragraph `p`: their heights, which go with the next, and
 * with some body split their lanes. */
static litryn_result body_lines(builder *b, const litryn_paragraph_optimizer_paragraph *p)
{
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    litryn_note_measurements *m = b->notes;
    body_paragraph body;
    TRY(body_open(b, p->input_paragraph, p->first_line, p->line_count, &body));
    litryn_note_lane at = {0};
    for (size_t n = 0; n < p->line_count; ++n)
    {
        const litryn_paragraph_flow_line *line = &ls[p->first_line + n].flow;
        const litryn_layout_unit own = line->above + line->below;
        litryn_layout_unit height;
        litryn_note_join join;
        TRY(body_line(&body, n, own, &height, &join));
        const litryn_layout_unit above =
            ((const litryn_layout_unit *)m->tops.data)[m->tops.length - 1];
        const unsigned char joins = (unsigned char)join;
        if (height > INT64_MAX - above)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_layout_unit top = above + height;
        if (flow_of(b)->split_count)
        {
            /* A split paragraph's lines fill its lanes from its unit's top. */
            const litryn_note_lane *before = m->lanes.data;
            const litryn_layout_unit stacked = before[m->lanes.length - 1].stacked;
            const litryn_layout_unit step = body.lanes ? own : height;
            if (step > INT64_MAX - stacked)
            {
                return LITRYN_ERROR_LIMIT;
            }
            if (body.lanes && at.used && own > body.band - at.used)
            {
                ++at.lane;
                at.used = 0;
            }
            litryn_note_lane *line_lane = &((litryn_note_lane *)m->lanes.data)[m->lanes.length - 1];
            line_lane->lane = at.lane;
            line_lane->used = at.used;
            at.used += body.lanes ? own : 0;
            const litryn_note_lane next = {.stacked = stacked + step};
            TRY(litryn_vector_append(&m->lanes, &next, 1));
        }
        TRY(litryn_vector_append(&m->tops, &top, 1));
        TRY(litryn_vector_append(&m->joins, &joins, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_body_measured(const builder *b, size_t pi, size_t first,
                                             size_t lines, size_t at,
                                             litryn_optimizer_line_height_fn own, void *user,
                                             bool *same)
{
    body_paragraph body;
    TRY(body_open(b, pi, first, lines, &body));
    *same = at <= note_lines(b) && lines <= note_lines(b) - at;
    for (size_t n = 0; *same && n < lines; ++n)
    {
        litryn_layout_unit height;
        litryn_note_join join;
        TRY(body_line(&body, n, own(user, n), &height, &join));
        *same = height == litryn_note_height(b->notes, at + n) &&
                join == litryn_note_joined(b->notes, at + n);
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_notes_heights(builder *b)
{
    const litryn_paragraph_flow *f = flow_of(b);
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    litryn_note_measurements *m = b->notes;
    const litryn_layout_unit top = 0;
    const litryn_note_lane lane = {0};
    litryn_vector_clear(&m->tops);
    litryn_vector_clear(&m->first);
    litryn_vector_clear(&m->joins);
    litryn_vector_clear(&m->lanes);
    TRY(litryn_vector_append(&m->tops, &top, 1));
    TRY(f->split_count ? litryn_vector_append(&m->lanes, &lane, 1) : LITRYN_OK);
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
            const size_t first = litryn_note_line_count(m);
            TRY(litryn_vector_append(&m->first, &first, 1));
        }
        TRY(body_lines(b, &ps[i]));
    }
    const size_t end = litryn_note_line_count(m);
    TRY(litryn_vector_append(&m->first, &end, 1));
    if (m->first.length != f->note_count + 1)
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

bool litryn_optimizer_note_claimed(const builder *b, const cursor *c, size_t start, size_t end,
                                   bool kept, litryn_note_claim *claim)
{
    *claim = (litryn_note_claim){.kept = kept};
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
    claim->first = lo;
    claim->last = past;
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
    /* The last note's first lines too. */
    claim->end = unit_end(b, note_first(b, past - 1), kept);
    claim->demand =
        (c->area ? 0 : f->note_gap) + litryn_note_extent(b->notes, note_first(b, lo), claim->end);
    return true;
}

litryn_result litryn_optimizer_note_fits(builder *b, const cursor *c, litryn_layout_unit top,
                                         litryn_layout_unit height, size_t start, size_t end,
                                         bool opens, litryn_note_claim *claim, bool *fits)
{
    *fits = false;
    if (top > 0 && c->area > INT64_MAX - top)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (bool kept = true;; kept = false)
    {
        if (!litryn_optimizer_note_claimed(b, c, start, end, kept, claim))
        {
            return LITRYN_OK;
        }
        if (claim->demand > INT64_MAX - height)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_layout_unit need = height + claim->demand;
        if (litryn_optimizer_fits(b, c->region, top + c->area, need))
        {
            *fits = true;
            return LITRYN_OK;
        }
        /* The region's own extent, not a balancing trial's (litryn_optimizer_region_holds). */
        if (!kept || claim->first == claim->last ||
            !(opens || need > litryn_paragraph_flow_region(flow_of(b), c->region).extent - need))
        {
            return LITRYN_OK;
        }
    }
}

/* The claim of the bytes [start, end), placed with their foot at the cursor: what
 * litryn_optimizer_note_fits took there. */
static bool placed_claim(builder *b, const cursor *c, size_t start, size_t end,
                         litryn_note_claim *claim)
{
    return litryn_optimizer_note_claimed(b, c, start, end, true, claim) &&
           (litryn_optimizer_fits(b, c->region, c->used + c->area, claim->demand) ||
            litryn_optimizer_note_claimed(b, c, start, end, false, claim));
}

/* The carried or owed lines that fit below what the region holds, from `pending`, as many as their
 * keeps let stand there, or, not `kept`, as many as fit. The keeps give way too where the region
 * holds nothing yet and has no room for what they ask: moving on gains nothing. */
static void follow(builder *b, cursor *c, bool kept)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (c->region >= f->region_count || span_band(b, c->region))
    {
        return;
    }
    while (c->pending < c->due)
    {
        const size_t end = unit_end(b, c->pending, kept);
        const litryn_layout_unit need =
            (c->area ? 0 : f->note_gap) + litryn_note_extent(b->notes, c->pending, end);
        /* Through litryn_optimizer_fits, so that a balancing trial learns its threshold. */
        if (end > c->due || !litryn_optimizer_fits(b, c->region, c->used + c->area, need))
        {
            if (!kept || c->used || c->area)
            {
                return;
            }
            kept = false;
            continue;
        }
        c->area += need;
        c->pending = end;
    }
}

void litryn_optimizer_note_place(builder *b, cursor *c, const litryn_note_claim *claim)
{
    const size_t last = claim->last;
    if (claim->first == last)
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
        c->area += claim->demand;
        c->pending = claim->end;
    }
    else
    {
        c->pending = note_first(b, last); /* Overset: nothing is placed. */
    }
    c->due = note_first(b, last);
    follow(b, c, claim->kept);
}

litryn_layout_unit litryn_optimizer_note_bound(const builder *b, const cursor *c, size_t end)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (!active(b) || !b->notes || b->notes->first.length != f->note_count + 1)
    {
        return 0;
    }
    /* The lines owed at c and those of every note marked before `end`, pending first. */
    const size_t past = litryn_optimizer_note_lower_bound(f, end);
    const size_t to = past && note_first(b, past) > c->due ? note_first(b, past) : c->due;
    const litryn_layout_unit owed =
        to > c->pending ? litryn_note_extent(b->notes, c->pending, to) : 0;
    return owed > INT64_MAX - f->note_gap ? INT64_MAX : f->note_gap + owed;
}

void litryn_optimizer_next_region(builder *b, cursor *c)
{
    if (b->limited && c->pending < c->due && c->region >= b->limit_first &&
        c->region + 1 < b->limit_end)
    {
        ++b->note_cuts;
    }
    ++c->region;
    litryn_optimizer_reached(b, c->region);
    c->used = 0;
    c->area = 0;
    c->row_next = 0;
    c->row_top = c->row_above = c->row_below = 0;
    if (active(b))
    {
        follow(b, c, true);
    }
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

/* Where the search left cursor `c` in its region with the text's lines up to `end`, placed as one,
 * the lowest of them ending at `lowest`: at a table row's own foot (litryn_optimizer_foot), else
 * there, or where it was after a later line of a row beside a wrap, which stands within its row. */
static litryn_layout_unit unit_foot(const builder *b, const cursor *c, size_t end,
                                    litryn_layout_unit lowest)
{
    const litryn_optimizer_foot *feet = b->feet.data;
    size_t lo = 0;
    size_t hi = b->feet.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (feet[mid].end < end)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_layout_unit foot =
        lo < b->feet.length && feet[lo].end == end ? feet[lo].used + feet[lo].repeated : lowest;
    return foot > c->used ? foot : c->used;
}

litryn_result litryn_optimizer_notes_left(builder *b, size_t pi, size_t first, size_t end,
                                          litryn_layout_unit *height, cursor *left)
{
    const litryn_paragraph_flow *f = flow_of(b);
    *left = b->band_enters;
    if (!active(b) || !b->notes || b->notes->first.length != f->note_count + 1 ||
        pi <= b->band_paragraph)
    {
        return LITRYN_OK;
    }
    if (pi > b->entries.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* From the last paragraph that starts before the first region, a table whole: its rows' notes
     * are placed as one. */
    const cursor *entries = b->entries.data;
    size_t from = pi - 1;
    while (from > b->band_paragraph &&
           (entries[from].region >= first ||
            (litryn_paragraph_flow_cell(f, from) &&
             !(litryn_paragraph_flow_cell(f, from) & LITRYN_FLOW_TABLE_OPENS))))
    {
        --from;
    }
    cursor c = entries[from];
    if (from == b->band_paragraph)
    {
        c = b->band_enters;
        litryn_optimizer_next_region(b, &c);
    }
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t lines =
        pi < b->result->paragraphs.length ? ps[pi].first_line : b->result->line_count;
    for (size_t i = ps[from].first_line; i < lines; ++i)
    {
        const litryn_paragraph_flow_line *line = &ls[i].flow;
        if (line->region >= f->region_count)
        {
            break;
        }
        while (c.region < line->region)
        {
            if (c.region >= first && c.region < end && c.used + c.area > *height)
            {
                *height = c.used + c.area;
            }
            litryn_optimizer_next_region(b, &c);
        }
        const size_t unit = litryn_optimizer_note_unit(b, i, lines);
        litryn_layout_unit lowest = 0;
        for (size_t k = i; k < unit; ++k)
        {
            const litryn_layout_unit e =
                ls[k].flow.block_start + ls[k].flow.above + ls[k].flow.below;
            lowest = e > lowest ? e : lowest;
        }
        c.used = unit_foot(b, &c, unit, lowest);
        litryn_note_claim claim;
        if (placed_claim(b, &c, ls[i].selected.logical_start,
                         ls[unit - 1].selected.consumed_boundary, &claim))
        {
            litryn_optimizer_note_place(b, &c, &claim);
        }
        i = unit - 1;
    }
    if (c.region >= first && c.region < end && c.used + c.area > *height)
    {
        *height = c.used + c.area;
    }
    *left = c;
    return LITRYN_OK;
}

/* The areas as the text's lines leave them: a fill for each region up to `region`, the next one's,
 * and that one's first note line. */
typedef struct area_filler
{
    builder *b;
    litryn_paragraph_line_reader lines;
    cursor at;
    litryn_vector fills; /* litryn_note_area_fill. */
    size_t region, from;
    bool overset; /* A text line stands in the virtual suffix: no note line is placed. */
} area_filler;

/* The region the cursor is in holds no more. */
static litryn_result close_area(area_filler *a)
{
    const size_t lines = a->at.pending - a->from;
    const litryn_note_area_fill fill = {
        .lines = lines,
        .height = lines ? litryn_note_extent(a->b->notes, a->from, a->at.pending) : 0};
    a->from = a->at.pending;
    ++a->region;
    return litryn_vector_append(&a->fills, &fill, 1);
}

static litryn_result next_area(area_filler *a)
{
    TRY(close_area(a));
    litryn_optimizer_next_region(a->b, &a->at);
    return LITRYN_OK;
}

/* Every region up to `end` that the text did not reach. */
static litryn_result close_areas(area_filler *a, size_t end)
{
    while (a->region < end)
    {
        TRY(close_area(a));
    }
    return LITRYN_OK;
}

/* The text's lines [i, end), of `lines`, placed again with their notes by the search's rules. */
static litryn_result fill_areas(area_filler *a, size_t i, size_t end, size_t lines)
{
    builder *b = a->b;
    const litryn_paragraph_flow *f = flow_of(b);
    for (; i < end; ++i)
    {
        const litryn_paragraph_line_position chosen = litryn_paragraph_position_read(&a->lines, i);
        const size_t region = chosen.flow.region;
        if (region >= f->region_count)
        {
            a->overset = true;
            return LITRYN_OK;
        }
        while (a->at.region < region)
        {
            TRY(next_area(a));
        }
        if (region != a->at.region)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The lines placed as one: a table's row (its cells side by side) or a split paragraph's
         * part in one region (its lanes); else the line. */
        const size_t unit =
            f->cell_count || f->split_count ? litryn_optimizer_note_unit(b, i, lines) : i + 1;
        size_t consumed = chosen.consumed_boundary;
        litryn_layout_unit lowest = 0;
        for (size_t k = i; k < unit; ++k)
        {
            const litryn_paragraph_line_position part =
                k == i ? chosen : litryn_paragraph_position_read(&a->lines, k);
            const litryn_layout_unit bottom =
                part.flow.block_start + part.flow.above + part.flow.below;
            if (part.flow.region != region)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            consumed = part.consumed_boundary;
            lowest = bottom > lowest ? bottom : lowest;
        }
        a->at.used = unit_foot(b, &a->at, unit, lowest);
        litryn_note_claim claim;
        if (!placed_claim(b, &a->at, chosen.logical_start, consumed, &claim))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* The search never placed a waiting line. */
        }
        litryn_optimizer_note_place(b, &a->at, &claim);
        i = unit - 1;
    }
    return LITRYN_OK;
}

/* Past the text's last line: its carries go on, a region at a time, into the regions after. */
static litryn_result carry_areas(area_filler *a)
{
    const size_t regions = flow_of(a->b)->region_count;
    while (!a->overset && a->at.pending < a->at.due && a->at.region < regions)
    {
        TRY(next_area(a));
    }
    return close_areas(a, regions);
}

/* Every region's area, from every line of the text. */
static litryn_result areas_whole(builder *b, litryn_allocator allocator, size_t text_lines,
                                 litryn_driver_sequence **out)
{
    area_filler a = {.b = b, .lines = {.result = b->result}};
    TRY(litryn_vector_init(&a.fills, b->result->allocator, sizeof(litryn_note_area_fill),
                           _Alignof(litryn_note_area_fill)));
    follow(b, &a.at, true);
    litryn_result s = fill_areas(&a, 0, text_lines, text_lines);
    s = s == LITRYN_OK ? carry_areas(&a) : s;
    s = s == LITRYN_OK ? litryn_note_areas_build(allocator, a.fills.data, a.fills.length, out) : s;
    litryn_vector_destroy(&a.fills);
    return s;
}

/* Where the text's paragraph pi starts, or where its last line left the cursor. */
static cursor text_start(litryn_paragraph_start_reader *starts, const builder *b, size_t pi)
{
    const litryn_paragraph_optimizer_result *r = b->result;
    return pi < b->notes_from ? *litryn_paragraph_start_read(starts, r->starts, r->plans, pi)
                              : b->text_end;
}

/* The text's paragraphs [pi, end) from the cursor on. A paragraph moves it to another region only
 * where a run of paragraphs that start in one region ends, so only those are placed again here. */
static litryn_result fill_paragraphs(area_filler *a, litryn_paragraph_start_reader *starts,
                                     size_t pi, size_t end, size_t text_lines)
{
    builder *b = a->b;
    const size_t regions = flow_of(b)->region_count;
    while (pi < end && !a->overset)
    {
        (void)text_start(starts, b, pi);
        const size_t last = starts->end - 1;
        if (last >= end)
        {
            return LITRYN_OK;
        }
        a->at = text_start(starts, b, last);
        if (a->region != a->at.region)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_paragraph_selection *q = litryn_paragraph_selection_read(&a->lines, last);
        TRY(fill_areas(a, q->first_line, q->first_line + q->line_count, text_lines));
        pi = last + 1;
        const size_t left = text_start(starts, b, pi).region;
        while (!a->overset && a->at.region < left && a->at.region < regions)
        {
            TRY(next_area(a));
        }
    }
    return LITRYN_OK;
}

/* The regions made again from the one the cursor is in, the first text in which an edit placed. */
static litryn_result part_opens(area_filler *a, const litryn_driver_sequence *was,
                                litryn_vector *parts)
{
    litryn_note_area_place place;
    if (!litryn_note_area_at(was, a->at.region, &place))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    a->region = a->at.region;
    a->from = place.first;
    const litryn_note_areas_part part = {.first = a->region, .from = a->fills.length};
    return litryn_vector_append(parts, &part, 1);
}

/* They end in the region the text after them stands in as it stood, which keeps the notes of the
 * lines below, or `past` the text with its carries. */
static litryn_result part_closes(area_filler *a, const litryn_driver_sequence *was, bool past,
                                 litryn_vector *parts)
{
    litryn_note_areas_part *part = (litryn_note_areas_part *)parts->data + parts->length - 1;
    part->end = litryn_driver_sequence_count(was);
    if (past)
    {
        TRY(carry_areas(a));
    }
    else if (a->region < flow_of(a->b)->region_count)
    {
        litryn_note_area_place place;
        if (!litryn_note_area_at(was, a->region, &place) ||
            place.first + place.fill.lines < a->from)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        a->at.pending = place.first + place.fill.lines;
        part->end = a->region + 1;
        TRY(close_area(a));
    }
    part->count = a->fills.length - part->from;
    return LITRYN_OK;
}

/* The parts of the last generation's areas that a local edit's walk placed text in. Around its
 * stretches the cursor and all that it leaves stand as they stood. */
static litryn_result walked_parts(area_filler *a, const litryn_driver_sequence *was,
                                  size_t text_lines, litryn_vector *parts)
{
    builder *b = a->b;
    const size_t regions = flow_of(b)->region_count;
    const litryn_edit_index *stretches = &b->result->stretches.paragraphs;
    litryn_paragraph_start_reader starts = {0};
    bool open = false;
    bool past = false;
    for (size_t k = 0; k < stretches->count && !past; ++k)
    {
        const size_t p = stretches->range[k].start + stretches->moved[k];
        const size_t met = p + stretches->range[k].length;
        const cursor at = text_start(&starts, b, p);
        if (p >= b->notes_from || at.region >= regions)
        {
            break; /* In the notes, or the text before it was overset already. */
        }
        if (open && at.region != a->region)
        {
            TRY(part_closes(a, was, false, parts));
            open = false;
        }
        a->at = at;
        TRY(open ? LITRYN_OK : part_opens(a, was, parts));
        open = true;
        past = met >= b->notes_from;
        TRY(fill_paragraphs(a, &starts, p, past ? b->notes_from : met, text_lines));
        if (!past)
        {
            const size_t left = text_start(&starts, b, met).region;
            TRY(close_areas(a, left < regions ? left : regions));
        }
    }
    return open ? part_closes(a, was, past, parts) : LITRYN_OK;
}

/* The last generation's areas but those parts. */
static litryn_result areas_walked(builder *b, const litryn_driver_sequence *was,
                                  litryn_allocator allocator, size_t text_lines,
                                  litryn_driver_sequence **out)
{
    area_filler a = {.b = b, .lines = {.result = b->result}};
    litryn_vector parts;
    TRY(litryn_vector_init(&parts, b->result->allocator, sizeof(litryn_note_areas_part),
                           _Alignof(litryn_note_areas_part)));
    litryn_result s =
        litryn_vector_init(&a.fills, b->result->allocator, sizeof(litryn_note_area_fill),
                           _Alignof(litryn_note_area_fill));
    s = s == LITRYN_OK ? walked_parts(&a, was, text_lines, &parts) : s;
    s = s == LITRYN_OK
            ? litryn_note_areas_splice(allocator, was, parts.data, parts.length, a.fills.data, out)
            : s;
    litryn_vector_destroy(&a.fills);
    litryn_vector_destroy(&parts);
    return s;
}

/* The height of line n of a paragraph of the result. */
typedef struct placed_lines
{
    litryn_paragraph_line_reader reader;
    size_t first;
} placed_lines;

static litryn_layout_unit placed_height(void *user, size_t n)
{
    placed_lines *p = user;
    const litryn_paragraph_flow_line line = litryn_paragraph_flow_read(&p->reader, p->first + n);
    return line.above + line.below;
}

/* The bodies composed in their places stand as their measurement says. */
static litryn_result check_heights(builder *b, size_t text_lines)
{
    placed_lines lines = {.reader = {.result = b->result, .paragraph = b->notes_from}};
    for (size_t i = b->notes_from; i < b->breaks.paragraph_count; ++i)
    {
        const litryn_paragraph_selection *p = litryn_paragraph_selection_read(&lines.reader, i);
        const size_t count = p->line_count;
        lines.first = p->first_line;
        bool same;
        TRY(litryn_optimizer_body_measured(b, p->input_paragraph, lines.first, count,
                                           lines.first - text_lines, placed_height, &lines, &same));
        if (!same)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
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
    litryn_paragraph_optimizer_result *r = b->result;
    /* Until its areas are filled a result reads its note lines where their paragraphs put them. */
    litryn_note_measurements_drop(r->notes);
    r->notes = NULL;
    if (litryn_optimizer_paragraph_count(r) != b->breaks.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_paragraph_line_reader reader = {.result = r, .paragraph = b->notes_from};
    const size_t text_lines = litryn_paragraph_selection_read(&reader, b->notes_from)->first_line;
    if (r->line_count - text_lines != note_lines(b))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* The bodies compose as their heights were given. */
    }
    litryn_allocator allocator;
    const litryn_driver_sequence *last = litryn_optimizer_reuse_areas(b, &allocator);
    const bool walked = b->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && last;
    litryn_driver_sequence *areas = NULL;
    if (!walked || b->request->reuse_verify)
    {
        TRY(check_heights(b, text_lines));
        TRY(areas_whole(b, allocator, text_lines, &areas));
    }
    if (walked)
    {
        litryn_driver_sequence *spliced = NULL;
        litryn_result s = areas_walked(b, last, allocator, text_lines, &spliced);
        if (s == LITRYN_OK && areas && !litryn_note_areas_equal(areas, spliced))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_driver_sequence_drop(areas);
        areas = spliced;
        if (s != LITRYN_OK)
        {
            litryn_driver_sequence_drop(areas);
            return s;
        }
    }
    litryn_driver_sequence_drop(r->areas);
    r->areas = areas;
    /* With the text overset no note line is placed, as each follows every text line; else the
     * lines a carry could not place, the last ones, are overset. The areas stay: the text was
     * placed above them. Unplaced lines follow in the virtual suffix, after the text's when it
     * reached it. */
    size_t count;
    litryn_note_areas_totals(areas, &count, &r->notes_placed);
    const bool overset =
        text_lines && litryn_paragraph_flow_read(&reader, text_lines - 1).region >= f->region_count;
    r->notes_placed = overset ? 0 : r->notes_placed;
    r->notes_virtual = b->text_end.region >= f->region_count ? b->text_end.used : 0;
    r->region_count = f->region_count;
    if (b->notes->references == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    ++b->notes->references;
    r->notes = b->notes;
    return LITRYN_OK;
}
