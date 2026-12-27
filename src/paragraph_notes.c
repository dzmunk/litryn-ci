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
 * - a line that opens a region, where that has no room for all that, nor any after it up to the
 *   next frame's or page's first, stands there with as many of its claim's units as fit, the rest
 *   carried: moving on would leave the region empty for nothing. So do the lines that must share a
 *   region with the first (held_as_one): where their keep breaks and no such region holds them with
 *   what their notes ask, the group is placed again with its notes giving way there
 *   (litryn_optimizer_notes_yield), none placed before the last of those lines stands;
 * - after it, the last note's further units follow while they fit below it, the rest carried; but
 *   where the text's own keeps do not let the column end there (may_end), they are held back for
 *   the lines that must share it, until one after which it may end, or its last.
 * The same functions run in the search and in litryn_optimizer_notes_finish, which fills the
 * areas again from the placed lines and where each left the cursor (place_again), so the two agree:
 * what is held back follows from the last line's foot, whatever spacing was tried below it. A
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

/* Whether the text's notes are its own to place: a cell's are its row's. */
static bool asks(const builder *b, const litryn_note_text *t)
{
    return active(b) && (t->row || !litryn_paragraph_flow_cell(flow_of(b), t->paragraph));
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
    const litryn_paragraph_band *band = litryn_optimizer_band_at(b->result->bands, region);
    return band && band->columns > 1;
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

litryn_result litryn_optimizer_cap_rest(const litryn_paragraph_flow *f, size_t pi, size_t lines,
                                        litryn_layout_unit *rest)
{
    const litryn_paragraph_flow_cap cap = litryn_paragraph_flow_cap_at(f, pi);
    *rest = 0;
    if (cap.lines > lines)
    {
        const litryn_layout_unit lacking = (litryn_layout_unit)(cap.lines - lines);
        if (cap.pitch > INT64_MAX / lacking)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *rest = lacking * cap.pitch;
    }
    return LITRYN_OK;
}

/* A split paragraph's lanes in the bodies (`split`, LANGUAGE §4): its `count` lines fill its lanes
 * one after another in the least band holding them, placed as one unit of that height, which is its
 * last line's (note_heights); zero lanes for a paragraph not split. */
static litryn_result lanes_band(const builder *b, size_t pi, litryn_optimizer_line_height_fn own,
                                void *user, size_t count, unsigned *lanes, litryn_layout_unit *band)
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
    return litryn_optimizer_least_band(own, user, count, *lanes, band);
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
    size_t lines, joined;    /* The first `joined` as one: a drop cap's (LANGUAGE §4). */
    litryn_layout_unit rest; /* Below its last line, where it is shorter than its cap. */
    unsigned lanes;          /* It is split into so many, filled in `band`; zero: not split. */
    litryn_layout_unit band;
    litryn_paragraph_keep keep;
} body_paragraph;

static litryn_result body_open(const builder *b, size_t pi, litryn_optimizer_line_height_fn own,
                               void *user, size_t lines, body_paragraph *out)
{
    const litryn_paragraph_flow *f = flow_of(b);
    *out = (body_paragraph){.lines = lines, .keep = litryn_paragraph_flow_keep(f, pi)};
    const size_t cap = litryn_paragraph_flow_cap_at(f, pi).lines;
    out->joined = cap < lines ? cap : lines;
    TRY(litryn_optimizer_cap_rest(f, pi, lines, &out->rest));
    return lanes_band(b, pi, own, user, lines, &out->lanes, &out->band);
}

/* Line n, `own` high by itself: the height it takes there, and how it goes with the next. */
static litryn_result body_line(const body_paragraph *p, size_t n, litryn_layout_unit own,
                               litryn_layout_unit *height, litryn_note_join *join)
{
    const bool last = n + 1 == p->lines;
    if (last && p->rest > INT64_MAX - own)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *height = p->lanes ? (last ? p->band : 0) : own + (last ? p->rest : 0);
    *join = n + 1 < (p->lanes ? p->lines : p->joined)               ? LITRYN_NOTE_ONE
            : litryn_paragraph_keep_parts(p->keep, n + 1, p->lines) ? LITRYN_NOTE_PARTS
                                                                    : LITRYN_NOTE_KEPT;
    return LITRYN_OK;
}

/* Appends the measured lines of the body paragraph `p`: their heights, which go with the next, and
 * with some body split their lanes. */
static litryn_result body_lines(builder *b, const litryn_paragraph_optimizer_paragraph *p)
{
    litryn_paragraph_optimizer_line *ls =
        (litryn_paragraph_optimizer_line *)b->result->lines.data + p->first_line;
    litryn_note_measurements *m = b->notes;
    body_paragraph body;
    TRY(body_open(b, p->input_paragraph, litryn_optimizer_fresh_height, ls, p->line_count, &body));
    litryn_note_lane at = {0};
    for (size_t n = 0; n < p->line_count; ++n)
    {
        const litryn_layout_unit own = litryn_optimizer_fresh_height(ls, n);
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

litryn_result litryn_optimizer_body_measured(const builder *b, size_t pi, size_t lines, size_t at,
                                             litryn_optimizer_line_height_fn own, void *user,
                                             bool *same)
{
    body_paragraph body;
    TRY(body_open(b, pi, own, user, lines, &body));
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

/* Whether the text's own keeps let the column end below line `lines` (from one) of paragraph pi,
 * its last or not, `run` of whose lines stand there: its keep group is whole, or it may part there
 * itself. */
static bool may_end(const builder *b, size_t pi, size_t lines, size_t run, bool last)
{
    return last ? !litryn_optimizer_kept_on(b, pi)
                : !litryn_paragraph_flow_keep(flow_of(b), pi).together &&
                      litryn_optimizer_may_part(b, pi, lines, run);
}

/* Whether the text, placed at the cursor, must share the column with what stands above it there or
 * with what comes below it. */
static bool bound(const builder *b, const cursor *c, const litryn_note_text *t)
{
    const bool parts =
        c->run ? may_end(b, t->paragraph, t->before, c->run, false)
               : t->before || !t->paragraph || !litryn_optimizer_kept_on(b, t->paragraph - 1);
    return !parts || !may_end(b, t->paragraph, t->lines, c->run + 1, t->last);
}

void litryn_optimizer_note_claimed(const builder *b, const cursor *c, const litryn_note_text *t,
                                   bool kept, litryn_note_claim *claim)
{
    *claim = (litryn_note_claim){0};
    if (!asks(b, t) || t->start >= t->end)
    {
        return;
    }
    const litryn_paragraph_flow *f = flow_of(b);
    const size_t lo = litryn_optimizer_note_lower_bound(f, t->start);
    size_t past = lo;
    while (past < f->note_count && f->note_marks[past] < t->end)
    {
        ++past;
    }
    claim->first = lo;
    claim->last = past;
    if (lo == past || (c->region < f->region_count && span_band(b, c->region)))
    {
        return; /* None; or under the band: no area here. */
    }
    if (c->region == b->notes_give && bound(b, c, t))
    {
        claim->end = c->pending; /* Held back, all of them (litryn_optimizer_note_place). */
        return;
    }
    /* The last note's first lines too, all below the lines owed before them. Those a carry could
     * not place here fit no better with more: a line waits for an unfinished carry. */
    claim->end = unit_end(b, note_first(b, past - 1), kept);
    claim->demand =
        (c->area ? 0 : f->note_gap) + litryn_note_extent(b->notes, c->pending, claim->end);
    claim->owed = litryn_note_extent(b->notes, c->pending, note_first(b, lo));
}

/* The carried or owed lines that fit below `foot`, where the region's text ends, from `pending`,
 * as many as their keeps let stand there, or, not `kept`, as many as fit. The keeps give way too
 * where the region holds nothing yet and has no room for what they ask: moving on gains nothing.
 * Lines that must stand together there, but that no region from this one on holds, fill it and run
 * past its end. */
static void follow(builder *b, cursor *c, litryn_layout_unit foot, bool kept)
{
    const litryn_paragraph_flow *f = flow_of(b);
    c->held = false;
    c->foot = 0;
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
        if (end > c->due || !litryn_optimizer_fits(b, c->region, foot + c->area, need))
        {
            if (foot || c->area ||
                (!kept && (end > c->due || litryn_optimizer_later_holds(b, c->region, need))))
            {
                return;
            }
            if (!kept)
            {
                c->area = litryn_paragraph_flow_region(f, c->region).extent;
                c->pending = end;
                return;
            }
            kept = false;
            continue;
        }
        c->area += need;
        c->pending = end;
    }
}

/* The claim cut to as many of its units as fit in the cursor's region below `foot`. */
static void claim_cut(builder *b, const cursor *c, litryn_layout_unit foot,
                      litryn_note_claim *claim)
{
    cursor at = *c;
    at.due = claim->end;
    follow(b, &at, foot, false);
    claim->end = at.pending;
    claim->demand = at.area - c->area;
    claim->cut = true;
}

/* What text `height` high takes of a region with the note lines [first, end) below it. */
static litryn_layout_unit noted(const builder *b, litryn_layout_unit height, size_t first,
                                size_t end)
{
    const litryn_layout_unit notes =
        flow_of(b)->note_gap + litryn_note_extent(b->notes, first, end);
    return notes > INT64_MAX - height ? INT64_MAX : height + notes;
}

/* Whether a region after `region`, up to the next frame's or page's first, or one added past them
 * all, as high as it, is `need` high. */
static bool later_holds(builder *b, size_t region, litryn_layout_unit need)
{
    const litryn_paragraph_flow *f = flow_of(b);
    for (size_t r = region + 1;; ++r)
    {
        litryn_optimizer_reached(b, r);
        const bool past = r >= f->region_count;
        if (litryn_paragraph_flow_region(f, past ? region : r).extent >= need)
        {
            return true;
        }
        if (past || !f->region_starts || (litryn_paragraph_flow_region_start(f, r) & 1u))
        {
            return false;
        }
    }
}

/* Text that stands past its region's end: its notes go on, none of them below it. */
static void claim_over(const cursor *c, litryn_note_claim *claim)
{
    claim->end = c->pending;
    claim->demand = 0;
    claim->cut = claim->over = true;
}

litryn_result litryn_optimizer_note_fits(builder *b, const cursor *c, const litryn_note_text *t,
                                         litryn_layout_unit top, litryn_layout_unit height,
                                         litryn_layout_unit alone, litryn_note_claim *claim,
                                         bool *fits)
{
    const bool opens = alone >= 0;
    *fits = false;
    if (top > 0 && c->area > INT64_MAX - top)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (t->row && c->region == b->over)
    {
        litryn_optimizer_note_claimed(b, c, t, false, claim);
        claim_over(c, claim);
        *fits = true;
        return LITRYN_OK;
    }
    for (bool again = true, kept = true; again; kept = false)
    {
        litryn_optimizer_note_claimed(b, c, t, kept, claim);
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
        /* What it asks for itself, against the region's own extent, not a balancing trial's
         * (litryn_optimizer_region_holds). */
        const litryn_layout_unit own = need - claim->owed;
        const litryn_layout_unit extent =
            litryn_paragraph_flow_region(flow_of(b), c->region).extent;
        again = kept && claim->first != claim->last && (opens || own > extent - own);
    }
    if (opens && claim->first != claim->last && !claim->owed &&
        litryn_optimizer_fits(b, c->region, top + c->area, height) &&
        !later_holds(b, c->region, noted(b, top + height, note_first(b, claim->first), claim->end)))
    {
        claim_cut(b, c, top + height, claim);
        *fits = claim->demand || !c->area;
    }
    if (!*fits && opens && !c->area &&
        alone > litryn_paragraph_flow_region(flow_of(b), c->region).extent &&
        !litryn_optimizer_later_holds(b, c->region, alone))
    {
        claim_over(c, claim);
        *fits = true;
    }
    return LITRYN_OK;
}

/* The claim of the bytes [start, end), placed with their foot at the cursor: what
 * litryn_optimizer_note_fits took there. False for a line that would wait. */
static bool placed_claim(builder *b, const cursor *c, const litryn_note_text *t,
                         litryn_note_claim *claim)
{
    for (unsigned kept = 2; kept--;)
    {
        litryn_optimizer_note_claimed(b, c, t, kept, claim);
        if (claim->first == claim->last ||
            litryn_optimizer_fits(b, c->region, c->used + c->area, claim->demand))
        {
            return true;
        }
    }
    claim_cut(b, c, c->used, claim);
    return !claim->owed;
}

/* The region takes no more text: what is held back follows there, line by line where its keeps
 * gave way already. */
static void column_ends(builder *b, cursor *c)
{
    if (c->held)
    {
        const bool gave =
            c->region == b->notes_give ||
            (c->pending && litryn_note_joined(b->notes, c->pending - 1) == LITRYN_NOTE_KEPT);
        follow(b, c, c->foot, !gave);
    }
}

void litryn_optimizer_note_place(builder *b, cursor *c, const litryn_note_text *t,
                                 const litryn_note_claim *claim)
{
    if (claim->over)
    {
        /* Full, however high a balancing trial makes it. */
        c->used = (b->limited ? litryn_optimizer_region_extent(b, c->region)
                              : litryn_paragraph_flow_region(flow_of(b), c->region).extent) -
                  c->area;
        b->limit_cut = true;
    }
    if (!asks(b, t))
    {
        return;
    }
    const size_t run = c->run + 1;
    c->run = t->last ? 0 : run;
    if (claim->first != claim->last)
    {
        c->due = note_first(b, claim->last);
        if (c->region >= flow_of(b)->region_count)
        {
            c->pending = c->due; /* Overset: nothing is placed. */
        }
        else if (!span_band(b, c->region)) /* Else all is carried under the band. */
        {
            c->area += claim->demand;
            c->pending = claim->end;
            c->held = c->pending < c->due;
        }
    }
    c->foot = c->held ? c->used : 0;
    if (c->held && !claim->over && may_end(b, t->paragraph, t->lines, run, t->last))
    {
        column_ends(b, c);
    }
}

/* The lines of a keep group, placed up to paragraph `last`, that no column may end between: how
 * high they stand one below another from their region's top, where their text ends, and whether a
 * column may end there (*whole), so that what follows `last` adds none to them. Those that went on
 * to another region count from their first there, with the space its top dropped. */
static litryn_layout_unit held_as_one(const builder *b, const litryn_optimizer_group *g,
                                      size_t last, size_t *end, bool *whole)
{
    const litryn_paragraph_flow *f = flow_of(b);
    const litryn_plan_ranges *held = &b->result->held_paragraphs;
    size_t region = litryn_optimizer_line_region(b->result, g->line);
    litryn_layout_unit height = 0; /* In the regions before this line's. */
    litryn_layout_unit top = 0;
    litryn_layout_unit foot = 0;
    bool ends = false;
    for (size_t pi = g->paragraph; pi <= last && !ends; ++pi)
    {
        const litryn_paragraph_optimizer_paragraph *p =
            (const litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data + pi -
            held->held;
        for (size_t n = 1; n <= p->line_count && !ends; ++n)
        {
            const litryn_paragraph_optimizer_line *l =
                (const litryn_paragraph_optimizer_line *)b->result->lines.data +
                litryn_optimizer_active_index(b->result, p->first_line + n - 1);
            const bool ends_it = n == p->line_count;
            litryn_layout_unit rest = 0;
            if (ends_it && litryn_optimizer_cap_rest(f, pi, n, &rest) != LITRYN_OK)
            {
                return INT64_MAX;
            }
            if (l->flow.region != region)
            {
                height += foot - top;
                if (n == 1)
                {
                    height += litryn_paragraph_flow_spacing(f, pi - 1).after +
                              litryn_paragraph_flow_spacing(f, pi).before;
                }
                region = l->flow.region;
                top = foot = l->flow.block_start;
            }
            const litryn_layout_unit bottom =
                l->flow.block_start + l->flow.above + l->flow.below + rest;
            foot = bottom > foot ? bottom : foot;
            *end = l->selected.consumed_boundary;
            /* A table's cell never parts. */
            ends = (ends_it || !litryn_paragraph_flow_cell(f, pi)) && may_end(b, pi, n, n, ends_it);
        }
    }
    *whole = ends;
    return height + foot - top;
}

/* What the footnotes of a keep group that cannot stand where it was placed do for it there. */
typedef enum notes_answer
{
    NOTES_STAY,  /* Nothing. */
    NOTES_WAIT,  /* A later region holds what is placed of it and what its notes ask; */
                 /* what follows may ask more than that. */
    NOTES_YIELD, /* They give way (litryn_optimizer_notes_yield). */
} notes_answer;

static notes_answer notes_ask(builder *b, const litryn_optimizer_group *g, size_t last)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (!active(b) || g->line >= b->result->line_count)
    {
        return NOTES_STAY;
    }
    const size_t region = litryn_optimizer_line_region(b->result, g->line);
    if (region >= f->region_count || litryn_optimizer_cut_of(b, last).notes == region ||
        (g->line && litryn_optimizer_line_region(b->result, g->line - 1) == region))
    {
        return NOTES_STAY;
    }
    size_t end = 0;
    bool whole = false;
    const litryn_layout_unit height = held_as_one(b, g, last, &end, &whole);
    const size_t from = litryn_optimizer_note_lower_bound(
        f, litryn_typesetting_paragraph_at(&b->text, g->paragraph).logical_start);
    const size_t past = litryn_optimizer_note_lower_bound(f, end);
    if (from == past)
    {
        return NOTES_STAY; /* It has none. */
    }
    cursor at = g->cursor;
    while (at.region < region)
    {
        litryn_optimizer_next_region(b, &at);
    }
    /* It needs more than this region had for it, whatever that comes from. */
    const size_t first = note_first(b, from);
    const litryn_layout_unit room = litryn_paragraph_flow_region(f, region).extent - at.area;
    const litryn_layout_unit asked =
        noted(b, height, first, unit_end(b, note_first(b, past - 1), false));
    if (at.pending < at.due)
    {
        return NOTES_STAY;
    }
    if (later_holds(b, region, asked > room ? asked : room + 1))
    {
        return whole ? NOTES_STAY : NOTES_WAIT;
    }
    /* Below what is carried there, only with a line of its own notes. */
    const litryn_layout_unit own = litryn_note_extent(b->notes, first, unit_end(b, first, false));
    return at.area && (own > room || height > room - own) ? NOTES_STAY : NOTES_YIELD;
}

bool litryn_optimizer_notes_wait(builder *b, const litryn_optimizer_group *g, size_t last)
{
    return notes_ask(b, g, last) == NOTES_WAIT;
}

bool litryn_optimizer_notes_yield(builder *b, const litryn_optimizer_group *g, size_t last)
{
    if (notes_ask(b, g, last) != NOTES_YIELD)
    {
        return false;
    }
    const size_t region = litryn_optimizer_line_region(b->result, g->line);
    for (size_t i = g->paragraph; i <= last; ++i)
    {
        litryn_optimizer_cut *cut = litryn_optimizer_cut_made(b, i);
        cut->line = SIZE_MAX;
        cut->region = 0;
        cut->notes = region;
    }
    return true;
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
    column_ends(b, c);
    if (b->limited && c->pending < c->due && c->region >= b->limit_first &&
        c->region + 1 < b->limit_end)
    {
        ++b->note_cuts;
    }
    ++c->region;
    litryn_optimizer_reached(b, c->region);
    c->used = 0;
    c->area = 0;
    c->run = 0;
    c->row_next = 0;
    c->row_top = c->row_above = c->row_below = 0;
    if (active(b))
    {
        follow(b, c, 0, true);
    }
}

/* The last paragraph of those whose lines are placed as one with paragraph `pi`'s for their notes:
 * a table row's, the one closing it; with cells spanning rows (litryn_paragraph_flow.row_spans),
 * that of the last row they span, or of the last before the table parts there. */
static size_t unit_closes(const builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = flow_of(b);
    size_t rows = 1;
    for (; litryn_paragraph_flow_cell(f, pi) && pi + 1 < f->cell_count; ++pi)
    {
        const size_t span = litryn_paragraph_flow_row_span(f, pi);
        rows = span > rows ? span : rows;
        if ((litryn_paragraph_flow_cell(f, pi) & LITRYN_FLOW_ROW_CLOSES) &&
            (--rows == 0 || !litryn_optimizer_kept_on(b, pi)))
        {
            break;
        }
    }
    return pi;
}

/* The first paragraph of those. */
static size_t unit_opens(const builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = flow_of(b);
    /* No cell spans rows into a keep group's first. */
    size_t first = pi;
    while (litryn_paragraph_flow_cell(f, first) &&
           !(litryn_paragraph_flow_cell(f, first) & LITRYN_FLOW_TABLE_OPENS) &&
           (!(litryn_paragraph_flow_cell(f, first) & LITRYN_FLOW_ROW_OPENS) ||
            litryn_optimizer_kept_on(b, first - 1)))
    {
        --first;
    }
    for (size_t closes = unit_closes(b, first); closes < pi; closes = unit_closes(b, first))
    {
        first = closes + 1;
    }
    return first;
}

/* The text's lines placed as one from line i, of `lines`, in the cursor's region: placed again with
 * their notes by the search's rules. *next is the line after them. The search left the cursor where
 * they end, or where it was after a later line of a row beside a wrap, which stands within its row;
 * a table's row at its own foot, its notes below what is held back there for its footer rows. */
static litryn_result place_again(builder *b, cursor *c, litryn_paragraph_line_reader *reader,
                                 size_t i, size_t lines, size_t *next)
{
    const litryn_paragraph_flow *f = flow_of(b);
    litryn_paragraph_line_position part = litryn_paragraph_position_read(reader, i);
    if (part.flow.region != c->region)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t start = part.logical_start;
    size_t end = start;
    litryn_layout_unit foot = 0;
    /* A table's row (its cells side by side) or a split paragraph's part in one region (its
     * lanes); else the line. */
    size_t paragraph = reader->paragraph;
    const bool cells = litryn_paragraph_flow_cell(f, paragraph) != 0;
    const bool joined = cells || litryn_paragraph_flow_lanes(f, paragraph);
    const size_t closes = joined ? unit_closes(b, paragraph) : paragraph;
    for (*next = i; part.flow.region == c->region && reader->paragraph <= closes;)
    {
        const litryn_layout_unit bottom = part.flow.block_start + part.flow.above + part.flow.below;
        paragraph = reader->paragraph;
        end = part.consumed_boundary;
        foot = bottom > foot ? bottom : foot;
        ++*next;
        if (!joined || *next == lines)
        {
            break;
        }
        part = litryn_paragraph_position_read(reader, *next);
    }
    const litryn_paragraph_selection *p = litryn_paragraph_selection_read(reader, paragraph);
    const size_t line = *next - p->first_line; /* The last one's, in its paragraph, from one. */
    const bool last = line == p->line_count;
    litryn_layout_unit rest = 0;
    TRY(last ? litryn_optimizer_cap_rest(f, p->input_paragraph, line, &rest) : LITRYN_OK);
    const litryn_paragraph_row_foot row = cells ? litryn_paragraph_row_read(reader, f, closes)
                                                : (litryn_paragraph_row_foot){.used = foot + rest};
    foot = row.used > c->used ? row.used : c->used; /* Which stood there: no overflow. */
    c->used = foot + row.reserved;
    const litryn_note_text text = {.start = start,
                                   .end = end,
                                   .paragraph = p->input_paragraph,
                                   .before = cells ? 0 : i - p->first_line,
                                   .lines = cells ? 1 : line,
                                   .last = last,
                                   .row = cells};
    litryn_note_claim claim;
    b->notes_give = litryn_optimizer_cut_of(b, p->input_paragraph).notes;
    if (!placed_claim(b, c, &text, &claim))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* The search never placed a waiting line. */
    }
    litryn_optimizer_note_place(b, c, &text, &claim);
    /* Text past its region's end fills it. */
    const litryn_layout_unit room =
        c->region < f->region_count ? litryn_paragraph_flow_region(f, c->region).extent - c->area
                                    : INT64_MAX;
    c->used = foot + row.repeated < room ? foot + row.repeated : room;
    return LITRYN_OK;
}

cursor litryn_optimizer_notes_before(const builder *b, const cursor *at)
{
    cursor before = {.region = at->region - 1, .pending = at->pending, .due = at->due};
    if (at->area)
    {
        /* Lines of no height above them go with them (litryn_note_measurements.tops). */
        const litryn_layout_unit *tops = b->notes->tops.data;
        const litryn_layout_unit top = tops[at->pending] - (at->area - flow_of(b)->note_gap);
        while (before.pending && tops[before.pending - 1] >= top)
        {
            --before.pending;
        }
    }
    return before;
}

litryn_result litryn_optimizer_notes_left(builder *b, size_t first, size_t end,
                                          litryn_layout_unit *height, cursor *left)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (!active(b) || !b->notes || b->notes->first.length != f->note_count + 1)
    {
        return LITRYN_OK;
    }
    /* From the last paragraph that starts before the first region: the first of a table's row,
     * whose notes are placed as one, as its other cells start where the row stands. */
    const size_t opens = litryn_optimizer_last_run(b->result->bands)->paragraph;
    size_t from = litryn_optimizer_paragraph_count(b->result) - 1;
    while (from > opens && litryn_optimizer_entered(b, from)->region >= first)
    {
        --from;
    }
    cursor c = *litryn_optimizer_entered(b, from);
    litryn_paragraph_line_reader reader = {.result = b->result, .paragraph = from};
    const size_t lines = b->result->line_count;
    for (size_t i = litryn_optimizer_active_paragraph(b->result, from)->first_line; i < lines;)
    {
        const size_t region = litryn_optimizer_line_region(b->result, i);
        if (region >= f->region_count)
        {
            break;
        }
        while (c.region < region)
        {
            column_ends(b, &c);
            if (c.region >= first && c.region < end && c.used + c.area > *height)
            {
                *height = c.used + c.area;
            }
            litryn_optimizer_next_region(b, &c);
        }
        TRY(place_again(b, &c, &reader, i, lines, &i));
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
    const litryn_layout_unit height =
        lines ? litryn_note_extent(a->b->notes, a->from, a->at.pending) : 0;
    const litryn_note_area_fill fill = {
        .lines = lines,
        .height = height,
        .past = lines && height > litryn_paragraph_flow_region(flow_of(a->b), a->region).extent};
    a->from = a->at.pending;
    ++a->region;
    return litryn_vector_append(&a->fills, &fill, 1);
}

static litryn_result next_area(area_filler *a)
{
    column_ends(a->b, &a->at);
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

/* On to the region the text goes on in, `region`. Past them all it is overset: those it does not
 * stand in hold what was carried into them, below which it found no room. */
static litryn_result next_areas(area_filler *a, size_t region)
{
    while (!a->overset && a->at.region < region)
    {
        if (a->at.region + 1 < flow_of(a->b)->region_count)
        {
            TRY(next_area(a));
        }
        else
        {
            column_ends(a->b, &a->at);
            a->overset = true;
        }
    }
    return LITRYN_OK;
}

/* The text's lines [i, end), of `lines`, placed again with their notes by the search's rules. */
static litryn_result fill_areas(area_filler *a, size_t i, size_t end, size_t lines)
{
    while (i < end && !a->overset)
    {
        TRY(next_areas(a, litryn_paragraph_flow_read(&a->lines, i).region));
        if (!a->overset)
        {
            TRY(place_again(a->b, &a->at, &a->lines, i, lines, &i));
        }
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

/* Where the text before its paragraph pi left it, before the first region of a run that pi opens: a
 * table's row may start further on. */
static cursor text_left(litryn_paragraph_start_reader *starts, const builder *b, size_t pi)
{
    const litryn_optimizer_bands *s = b->result->bands;
    const litryn_optimizer_run *run = litryn_optimizer_run_at(s, pi, false);
    if (run->paragraph == pi)
    {
        return run->at.region ? litryn_optimizer_run_enters(s, run) : (cursor){0};
    }
    litryn_driver_reader plans = {0};
    const cursor at = text_start(starts, b, pi - 1);
    const struct litryn_optimizer_plan *plan =
        litryn_driver_record_at(b->result->plans, &plans, pi - 1);
    return plan ? litryn_optimizer_cursor_after(&at, litryn_optimizer_plan_step(plan)) : at;
}

/* The text's paragraphs [pi, end) from the cursor on. A paragraph moves it to another region only
 * where a run of paragraphs that start in one region ends, so only those are placed again here, a
 * table's row whole. */
static litryn_result fill_paragraphs(area_filler *a, litryn_paragraph_start_reader *starts,
                                     size_t pi, size_t end, size_t text_lines)
{
    builder *b = a->b;
    while (pi < end)
    {
        TRY(next_areas(a, text_start(starts, b, pi).region));
        const size_t last = starts->end - 1;
        if (a->overset || last >= end)
        {
            return LITRYN_OK;
        }
        const size_t first = unit_opens(b, last);
        a->at = text_start(starts, b, first);
        if (a->region != a->at.region)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t line = litryn_paragraph_selection_read(&a->lines, first)->first_line;
        const litryn_paragraph_selection *q = litryn_paragraph_selection_read(&a->lines, last);
        TRY(fill_areas(a, line, q->first_line + q->line_count, text_lines));
        pi = last + 1;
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

/* The paragraphs whose columns a run ends in balanced: each of their lines placed again, those
 * columns ending at their extent. The first starts before them, or opens the run. */
static litryn_result fill_balanced(area_filler *a, litryn_paragraph_start_reader *starts,
                                   const litryn_optimizer_run *run, size_t text_lines)
{
    const size_t first = run->balanced_paragraph;
    if (first != run->paragraph)
    {
        a->at = text_start(starts, a->b, first);
        if (a->region != a->at.region || a->region >= run->balanced->balance.first_region)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return fill_areas(a, litryn_paragraph_selection_read(&a->lines, first)->first_line,
                      run->balanced_line + run->balanced->places.length, text_lines);
}

/* The text's paragraphs [pi, end) from the cursor on, run by run. */
static litryn_result fill_runs(area_filler *a, litryn_paragraph_start_reader *starts, size_t pi,
                               size_t end, size_t text_lines)
{
    const litryn_optimizer_bands *s = a->b->result->bands;
    const litryn_optimizer_run *run = litryn_optimizer_run_at(s, pi, false);
    for (; pi < end && !a->overset; ++run)
    {
        const size_t next = run == litryn_optimizer_last_run(s) ? end : run[1].paragraph;
        const size_t past = next < end ? next : end;
        const bool balanced =
            run->balanced && run->balanced->balance.extent && run->balanced_paragraph < past;
        const size_t from = balanced ? run->balanced_paragraph : past;
        TRY(pi < from ? fill_paragraphs(a, starts, pi, from, text_lines) : LITRYN_OK);
        TRY(balanced ? fill_balanced(a, starts, run, text_lines) : LITRYN_OK);
        pi = past;
    }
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
        const cursor at = text_left(&starts, b, p);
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
        TRY(fill_runs(a, &starts, p, past ? b->notes_from : met, text_lines));
        if (!past)
        {
            /* On to where the text after them starts, through the columns that hold none of it. */
            const size_t left = text_start(&starts, b, met).region;
            TRY(next_areas(a, left));
            TRY(left < regions ? LITRYN_OK : close_areas(a, regions));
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
        TRY(litryn_optimizer_body_measured(b, p->input_paragraph, count, lines.first - text_lines,
                                           placed_height, &lines, &same));
        if (!same)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

static litryn_result notes_finish(builder *b)
{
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
    const litryn_allocator allocator = litryn_optimizer_reuse_allocator(b);
    const litryn_driver_sequence *last = litryn_optimizer_reuse_areas(b);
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

litryn_result litryn_optimizer_notes_finish(builder *b)
{
    if (!active(b))
    {
        return LITRYN_OK;
    }
    const litryn_balanced_frame *x = litryn_optimizer_last_run(b->result->bands)->balanced;
    b->limited = x && x->balance.extent;
    if (b->limited)
    {
        b->limit_first = x->balance.first_region;
        b->limit_end = b->limit_first + x->balance.region_count;
        b->limit_extent = x->balance.extent;
    }
    const litryn_result s = notes_finish(b);
    b->limited = false;
    return s;
}
