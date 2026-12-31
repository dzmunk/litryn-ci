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

/* Footnotes (LANGUAGE §8; litryn_paragraph_flow.notes). Each region's footnote area sits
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
 * What a region's area holds is what the cursor placed there: how many note lines stood as it left
 * each region (litryn_optimizer_exit) goes with it, and stays with the plans of the paragraphs that
 * left them and with the runs that ended or balanced there. So no area is stored, nor is a note
 * line's place: it follows from its area and the heights before it there (paragraph_plan_read.c).
 */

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
    return litryn_paragraph_cap_rest(litryn_paragraph_flow_cap_at(f, pi), lines, rest);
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
    const size_t paragraphs = b->text.paragraph_count;
    b->notes_from = paragraphs;
    if (!f || !f->note_count)
    {
        return f && f->notes ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    /* Each note has its body, after every mark: the bodies' paragraphs are the last. */
    if (!f->notes || litryn_text_notes_count(f->notes) != f->note_count ||
        !litryn_text_notes_paired(f->notes) || f->note_gap < 0 || f->note_measure < 0 ||
        litryn_text_notes_body(f->notes, f->note_count - 1).paragraph >= paragraphs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t from = litryn_text_notes_body(f->notes, 0).paragraph;
    /* A body has no table and breaks to nothing: it is set in its areas. A flow's setup records are
     * checked where they are made. */
    for (size_t i = from; !f->setup_at && i < paragraphs; ++i)
    {
        if (litryn_paragraph_flow_break(f, i) || litryn_paragraph_flow_cell(f, i) ||
            litryn_paragraph_flow_span(f, i) > 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (litryn_text_notes_mark(f->notes, f->note_count - 1).byte >=
        litryn_typesetting_paragraph_at(&b->text, from).logical_start)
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

/* A paragraph of the bodies as its lines are measured, in order: each one's height by itself, and
 * how far its lanes are filled. */
typedef struct body_lines
{
    body_paragraph body;
    litryn_optimizer_line_height_fn own;
    void *user;
    litryn_note_lane at;
} body_lines;

/* Line n as it goes into an area. A split paragraph's lines fill its lanes from its unit's top. */
static litryn_result body_line(void *user, size_t n, litryn_note_line *out)
{
    body_lines *l = user;
    const body_paragraph *p = &l->body;
    const litryn_layout_unit own = l->own(l->user, n);
    const bool last = n + 1 == p->lines;
    if (last && p->rest > INT64_MAX - own)
    {
        return LITRYN_ERROR_LIMIT;
    }
    out->height = p->lanes ? (last ? p->band : 0) : own + (last ? p->rest : 0);
    out->join = n + 1 < (p->lanes ? p->lines : p->joined)               ? LITRYN_NOTE_ONE
                : litryn_paragraph_keep_parts(p->keep, n + 1, p->lines) ? LITRYN_NOTE_PARTS
                                                                        : LITRYN_NOTE_KEPT;
    out->stacked = p->lanes ? own : out->height;
    if (p->lanes && l->at.used && own > p->band - l->at.used)
    {
        ++l->at.lane;
        l->at.used = 0;
    }
    out->lane = l->at.lane;
    out->used = l->at.used;
    l->at.used += p->lanes ? own : 0;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_bodies_measure(builder *b)
{
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    for (size_t i = 0; i < b->result->paragraphs.length; ++i)
    {
        const litryn_paragraph_optimizer_paragraph *p = &ps[i];
        body_lines lines = {.own = litryn_optimizer_fresh_height,
                            .user = (litryn_paragraph_optimizer_line *)b->result->lines.data +
                                    p->first_line};
        TRY(body_open(b, p->input_paragraph, lines.own, lines.user, p->line_count, &lines.body));
        TRY(litryn_note_measurements_add(b, p->input_paragraph, p->line_count, body_line, &lines));
    }
    return LITRYN_OK;
}

cursor litryn_optimizer_body_top(const builder *b)
{
    const size_t lines = litryn_note_line_count(b->notes);
    return (cursor){.region = flow_of(b)->region_count, .pending = lines, .due = lines};
}

size_t litryn_optimizer_note_lower_bound(builder *b, size_t start)
{
    return active(b) ? litryn_text_notes_before(flow_of(b)->notes, start, &b->mark_near) : 0;
}

bool litryn_optimizer_body_begins(builder *b, size_t pi)
{
    return pi >= b->notes_from && pi < b->text.paragraph_count &&
           litryn_text_notes_begins(flow_of(b)->notes, pi, &b->body_near);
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

void litryn_optimizer_note_claimed(builder *b, const cursor *c, const litryn_note_text *t,
                                   bool kept, litryn_note_claim *claim)
{
    *claim = (litryn_note_claim){0};
    if (!asks(b, t) || t->start >= t->end)
    {
        return;
    }
    const litryn_paragraph_flow *f = flow_of(b);
    const size_t lo = litryn_optimizer_note_lower_bound(b, t->start);
    const size_t past = litryn_optimizer_note_lower_bound(b, t->end);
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
 * all, is `need` high. */
static bool later_holds(builder *b, size_t region, litryn_layout_unit need)
{
    const litryn_paragraph_flow *f = flow_of(b);
    for (size_t r = region + 1;; ++r)
    {
        litryn_optimizer_reached(b, r);
        const bool past = r >= f->region_count;
        if (need <= (past ? litryn_optimizer_added_extent(b, region)
                          : litryn_paragraph_flow_region(f, r).extent))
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
        b, litryn_typesetting_paragraph_at(&b->text, g->paragraph).logical_start);
    const size_t past = litryn_optimizer_note_lower_bound(b, end);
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

litryn_result litryn_optimizer_notes_yield(builder *b, const litryn_optimizer_group *g, size_t last,
                                           bool *yields)
{
    *yields = notes_ask(b, g, last) == NOTES_YIELD;
    for (size_t i = g->paragraph; *yields && i <= last; ++i)
    {
        litryn_optimizer_moved *moved;
        TRY(litryn_optimizer_moved_make(b, i, &moved));
        moved->cut.line = SIZE_MAX;
        moved->cut.region = 0;
        moved->cut.notes = litryn_optimizer_line_region(b->result, g->line);
    }
    return LITRYN_OK;
}

litryn_layout_unit litryn_optimizer_note_bound(builder *b, const cursor *c, size_t end)
{
    const litryn_paragraph_flow *f = flow_of(b);
    if (!active(b) || !b->notes || b->notes->first.length != f->note_count + 1)
    {
        return 0;
    }
    /* The lines owed at c and those of every note marked before `end`, pending first. */
    const size_t past = litryn_optimizer_note_lower_bound(b, end);
    const size_t to = past && note_first(b, past) > c->due ? note_first(b, past) : c->due;
    const litryn_layout_unit owed =
        to > c->pending ? litryn_note_extent(b->notes, c->pending, to) : 0;
    return owed > INT64_MAX - f->note_gap ? INT64_MAX : f->note_gap + owed;
}

static const litryn_optimizer_exit *exit_of(const builder *b, size_t exit)
{
    return (const litryn_optimizer_exit *)b->exits.data + exit - 1;
}

/* The cursor leaves a region, `placed` note lines standing in it and in those before it. */
static void leave(builder *b, cursor *c, size_t placed)
{
    const litryn_optimizer_exit x = {.placed = placed, .before = c->exit};
    /* Another path from its last exit may have left it so: that exit is after the last one. */
    size_t exit = c->exit + 1;
    while (exit <= b->exits.length &&
           (exit_of(b, exit)->placed != x.placed || exit_of(b, exit)->before != x.before))
    {
        ++exit;
    }
    c->exit = exit;
    if (exit > b->exits.length)
    {
        const litryn_result s = litryn_vector_append(&b->exits, &x, 1);
        b->exit_status = s == LITRYN_OK ? b->exit_status : s;
        c->exit = s == LITRYN_OK ? exit : 0;
    }
}

/* The cursor's exit as it entered `region`, its own or one before it. */
static size_t exit_at(const builder *b, const cursor *c, size_t region)
{
    size_t exit = c->exit;
    for (size_t r = c->region; r > region && exit; --r)
    {
        exit = exit_of(b, exit)->before;
    }
    return exit;
}

litryn_result litryn_optimizer_exits(const builder *b, const cursor *c, size_t first, size_t end,
                                     size_t *placed)
{
    TRY(b->exit_status);
    size_t exit = first < end ? exit_at(b, c, end) : 0;
    for (size_t r = end; r-- > first; exit = exit_of(b, exit)->before)
    {
        if (!exit)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        placed[r - first] = exit_of(b, exit)->placed;
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_exits_count(const builder *b, const cursor *c, size_t first,
                                           size_t base, size_t *count)
{
    *count = 0;
    size_t exit = c->exit;
    for (size_t r = c->region; active(b) && r > first; --r, exit = exit_of(b, exit)->before)
    {
        if (!exit)
        {
            return b->exit_status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : b->exit_status;
        }
        *count = exit_of(b, exit)->placed != base ? c->region - (r - 1) : *count;
    }
    return LITRYN_OK;
}

void litryn_optimizer_exits_as(builder *b, const cursor *from, const size_t *placed, size_t count,
                               cursor *to)
{
    to->exit = from->exit;
    for (size_t left = to->region - from->region; active(b) && left > 0; --left)
    {
        leave(b, to, from->pending + (left <= count ? placed[count - left] : 0));
    }
}

litryn_result litryn_optimizer_area_height(const builder *b, size_t region, litryn_layout_unit *out)
{
    *out = active(b) && region == b->cursor.region ? b->cursor.area : 0;
    if (!active(b) || region >= b->cursor.region)
    {
        return LITRYN_OK;
    }
    size_t placed[2];
    const litryn_optimizer_bands *s = b->result->bands;
    const litryn_optimizer_run *run = litryn_optimizer_last_run(s);
    const bool opens = region == run->at.region;
    placed[0] = opens ? litryn_optimizer_run_enters(s, run).pending : 0;
    TRY(litryn_optimizer_exits(b, &b->cursor, region - !opens, region + 1, placed + opens));
    *out = placed[1] > placed[0]
               ? flow_of(b)->note_gap + litryn_note_extent(b->notes, placed[0], placed[1])
               : 0;
    return LITRYN_OK;
}

void litryn_optimizer_next_region(builder *b, cursor *c)
{
    column_ends(b, c);
    if (b->limited && c->pending < c->due && c->region >= b->limit_first &&
        c->region + 1 < b->limit_end)
    {
        ++b->note_cuts;
    }
    if (active(b))
    {
        leave(b, c, c->pending);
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

cursor litryn_optimizer_notes_before(const builder *b, const cursor *at)
{
    cursor before = {.region = at->region - 1,
                     .pending = at->pending,
                     .due = at->due,
                     .exit = exit_at(b, at, at->region - 1)};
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
    for (size_t i = b->notes_from; i < b->text.paragraph_count; ++i)
    {
        const litryn_paragraph_selection *p = litryn_paragraph_selection_read(&lines.reader, i);
        const size_t count = p->line_count;
        lines.first = p->first_line;
        const size_t at = lines.first - text_lines;
        body_lines body = {.own = placed_height, .user = &lines};
        TRY(body_open(b, i, body.own, body.user, count, &body.body));
        for (size_t n = 0; n < count; ++n)
        {
            litryn_note_line line = {0};
            TRY(body_line(&body, n, &line));
            if (line.height != litryn_note_height(b->notes, at + n) ||
                line.join != litryn_note_joined(b->notes, at + n))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result notes_finish(builder *b)
{
    const litryn_paragraph_flow *f = flow_of(b);
    litryn_paragraph_optimizer_result *r = b->result;
    if (litryn_optimizer_paragraph_count(r) != b->text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_paragraph_line_reader reader = {.result = r, .paragraph = b->notes_from};
    const size_t text_lines = litryn_paragraph_selection_read(&reader, b->notes_from)->first_line;
    if (r->line_count - text_lines != note_lines(b))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* The bodies compose as their heights were given. */
    }
    const bool walked = b->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
    TRY(walked && !b->request->reuse_verify ? LITRYN_OK : check_heights(b, text_lines));
    /* Past the text its carries go on, a region at a time. */
    cursor c = b->text_end;
    while (c.pending < c.due && c.region < f->region_count)
    {
        litryn_optimizer_next_region(b, &c);
    }
    const size_t end = c.region < f->region_count ? c.region : f->region_count;
    r->taken_from = !walked ? 0 : b->text_end.region < end ? b->text_end.region : end;
    TRY(litryn_vector_reserve_exact(&r->taken, end - r->taken_from));
    TRY(litryn_optimizer_exits(b, &c, r->taken_from, end, r->taken.data));
    r->taken.length = end - r->taken_from;
    r->notes_taken = c.pending;
    /* With the text overset no note line is placed, as each follows every text line; else the
     * lines a carry could not place, the last ones, are overset. The areas stay: the text was
     * placed above them. Unplaced lines follow in the virtual suffix, after the text's when it
     * reached it. */
    r->region_count = f->region_count;
    const bool overset =
        text_lines && litryn_paragraph_flow_read(&reader, text_lines - 1).region >= f->region_count;
    r->notes_held = f->region_count ? litryn_optimizer_taken_by(&reader, f->region_count - 1) : 0;
    r->notes_placed = overset ? 0 : r->notes_held;
    r->notes_virtual = b->text_end.region >= f->region_count ? b->text_end.used : 0;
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
    return active(b) ? notes_finish(b) : LITRYN_OK;
}
