#include "paragraph_optimizer_internal.h"
#include "paragraph_score.h"
typedef litryn_optimizer_candidate candidate;
typedef litryn_optimizer_state state;
typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_evaluated evaluated;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The measure of the paragraph's line `ordinal` in a region: less its indent, its first line less
 * its first indent too, and its second to its cap's last line less its drop cap's width
 * (LANGUAGE §4); a split paragraph's lane measures in every region, its first line's less its
 * first indent. */
static litryn_layout_unit sample_measure(const builder *b, size_t slot, size_t ordinal)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (b->split_lanes)
    {
        return ordinal ? b->body_measure : b->first_measure;
    }
    if (!f->region_count)
    {
        return b->request->max_inline_advance;
    }
    /* A spanning paragraph has its span's measure wherever it stands (span_measures), and one set
     * free the one it is set at. */
    const litryn_layout_unit measure = b->span_measure   ? b->span_measure
                                       : b->free_measure ? b->free_measure
                                                         : f->regions[slot].measure;
    litryn_layout_unit indent = b->paragraph_indent;
    if (ordinal && ordinal < b->cap_lines && b->cap_width < INT64_MAX - indent)
    {
        indent += b->cap_width;
    }
    if (!ordinal)
    {
        indent += b->first_indent; /* Never below zero: no line starts before the region. */
    }
    /* An indent as wide as the measure leaves one unit: lines stay visibly overfull. */
    return measure > indent ? measure - indent : 1;
}

static litryn_layout_unit region_measure(const builder *b, size_t region, size_t ordinal)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t at = !f->region_count || region < f->region_count ? region : f->region_count - 1;
    return sample_measure(b, litryn_paragraph_region_slot(f->region_map, at), ordinal);
}

/* An edge from the paragraph's start to a candidate other than its first line's end
 * (litryn_paragraph_flow.first_line_ends). */
static bool litryn_optimizer_first_barred(const builder *b, const candidate *c, bool from_start)
{
    return from_start && b->first_end != SIZE_MAX && c->line.consumed_boundary != b->first_end;
}

bool litryn_optimizer_hyphen_barred(const builder *b, const candidate *c, const state *previous)
{
    const litryn_u32 limit = b->request->scoring.hyphenate_limit;
    if (c->mandatory || c->line.source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
    {
        return false;
    }
    for (size_t i = 0; i < b->across_count; ++i)
    {
        if (b->across_barred[i] == c->line.consumed_boundary)
        {
            return true;
        }
    }
    return b->hyphen_free || (limit && previous->hyphens >= limit);
}

size_t litryn_optimizer_zone_start(const builder *b, size_t ci, size_t line_start)
{
    const candidate *cs = b->candidates.data;
    const candidate *c = &cs[ci];
    if (b->request->scoring.hyphenate_zone <= 0 || c->mandatory ||
        c->line.source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION ||
        c->line.word_start <= line_start)
    {
        return SIZE_MAX;
    }
    for (size_t k = ci; k-- > 0 && cs[k].line.consumed_boundary >= c->line.word_start;)
    {
        if (cs[k].line.consumed_boundary == c->line.word_start && !cs[k].mandatory &&
            cs[k].line.source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION &&
            cs[k].line.end == LITRYN_LINEFLOW_SOFT_WRAP)
        {
            return k;
        }
    }
    return SIZE_MAX;
}

bool litryn_optimizer_zone_bars(const builder *b, const evaluated *before)
{
    return before->usable && before->count == 1 &&
           before->lines[0].max_inline_advance - before->facts[0].effective_natural_advance <=
               b->request->scoring.hyphenate_zone;
}

/* A candidate a quarter-turned cell's paragraph bars: any but a mandatory one (unbroken). */
static bool litryn_optimizer_turn_barred(const builder *b, const candidate *c)
{
    return b->unbroken && !c->mandatory;
}

/* A candidate a drop cap bars (LANGUAGE §4): a break inside the cap, or a discretionary one in
 * its word, which would reshape the cap with the word. */
bool litryn_optimizer_cap_barred(builder *b, const candidate *c, size_t first, size_t last)
{
    if (!b->cap_lines || c->mandatory)
    {
        return false;
    }
    if (b->cap_bar == SIZE_MAX)
    {
        /* The first plain break after the cap ends its word. */
        const candidate *cs = b->candidates.data;
        b->cap_bar = cs[last].line.consumed_boundary;
        for (size_t i = first; i <= last; ++i)
        {
            if (cs[i].line.consumed_boundary >= b->cap_end && !cs[i].authored &&
                cs[i].line.source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
            {
                b->cap_bar = cs[i].line.consumed_boundary;
                break;
            }
        }
    }
    return c->line.consumed_boundary < b->cap_end ||
           ((c->authored || c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION) &&
            c->line.consumed_boundary < b->cap_bar);
}

static litryn_result vertical(const litryn_paragraph_flow *f, const evaluated *e, size_t line,
                              litryn_paragraph_vertical *out)
{
    TRY(f->vertical(f->vertical_user, &e->composed.view, line, out));
    /* Both zero is a hanging list marker: it shares the next line's position. */
    if (out->above < 0 || out->below < 0 || out->ascent < 0 || out->ascent > out->above ||
        out->leading < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (out->above > INT64_MAX - out->below)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return LITRYN_OK;
}

static litryn_result advance_line(litryn_optimizer_cursor *cursor, litryn_paragraph_vertical v,
                                  litryn_paragraph_flow_line *line)
{
    const litryn_layout_unit height = v.above + v.below; /* Already checked. */
    if (cursor->used > 0 && height > INT64_MAX - cursor->used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *line = (litryn_paragraph_flow_line){.region = cursor->region,
                                         .block_start = cursor->used,
                                         .above = v.above,
                                         .below = v.below,
                                         .ascent = v.ascent,
                                         .leading = v.leading};
    cursor->used += height;
    return LITRYN_OK;
}

/* One edge at one region measure. Certified vertical metrics let the index answer
 * without composing the line; selected lines still meet the ordinary callback in
 * final replay. Without them, or for a two-line terminal, compose the line. */
static litryn_result flow_measure(builder *b, candidate *c, size_t start, size_t segment_start,
                                  bool indexed, const state *previous, litryn_layout_unit measure,
                                  evaluated *e)
{
    *e = (evaluated){0};
    /* A drop cap's or a first line's paragraph is searched through the index in a uniform story
     * too; a forced first line itself is composed (its styled text ends inside its run's word at
     * a discretionary break, which the index's prepared boundaries do not join). */
    const bool forced_first =
        b->first_end != SIZE_MAX &&
        start == litryn_typesetting_paragraph_at(&b->text, c->line.paragraph).logical_start;
    /* A replayed path already selected its breaks. Placement has no search
     * index for that paragraph, including under line-oriented composition. */
    if (indexed && b->fast && !forced_first && (!b->forced.length || b->forced_capture) &&
        (!b->free_measure || b->cap_lines || b->first_end != SIZE_MAX ||
         litryn_optimizer_line_oriented(b, c->line.paragraph)))
    {
        b->search_measure = b->following_measure = measure;
        TRY(litryn_optimizer_fast_edge(b, c, start, segment_start, previous->prefix, e));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (e->fast)
        {
            bool certified = false;
            if (e->usable && e->count == 1)
            {
                TRY(litryn_optimizer_certified_vertical(b, c, start, previous->prefix, e,
                                                        &certified));
            }
            if (certified || !e->usable || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                b->report.interactive.vertical_certified_edges += certified;
                return LITRYN_OK;
            }
            litryn_compose_prefix_destroy(e->composed.prefix);
            *e = (evaluated){0};
        }
        ++b->report.interactive.vertical_exact_edges;
    }
    return litryn_optimizer_evaluate_measure(b, c, start, previous->prefix, measure, measure,
                                             previous->lines, e);
}

/* Text wrap (litryn_paragraph_flow.wraps) and shaped regions: the stretches a band
 * [top, top + height) of `region` leaves. Its room (the region's measure, or
 * a shaped region's stretches) less every block meeting the band, in the stretches at least a
 * quarter of the region's measure wide, left to right: at most four. WRAP_NONE: no block meets it
 * and the region is not shaped; WRAP_NEXT: a `jump-column` block meets it; WRAP_ROOM: `count`
 * stretches; WRAP_DOWN: none, the line going down to `below` (the lowest bottom of the blocks
 * meeting it, or in a shaped region the next step below `top`, counted from the region's top). */
enum
{
    WRAP_NONE,
    WRAP_ROOM,
    WRAP_DOWN,
    WRAP_NEXT
};

typedef struct wrap_band
{
    int kind;
    size_t count;
    litryn_layout_unit stretches[2 * LITRYN_PARAGRAPH_STRETCHES];
    litryn_layout_unit below;
} wrap_band;

/* The blocks of `region`, one run of the list, which ascends by region: from *first up to the
 * value. */
static size_t region_wraps(const litryn_paragraph_flow *f, size_t region, size_t *first)
{
    size_t low = 0;
    size_t high = f->wrap_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (f->wraps[middle].region < region)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    *first = low;
    while (low < f->wrap_count && f->wraps[low].region == region)
    {
        ++low;
    }
    return low;
}

static litryn_result band_room(const builder *b, size_t region, litryn_layout_unit top,
                               litryn_layout_unit height, wrap_band *out)
{
    const litryn_paragraph_flow *f = b->request->flow;
    *out = (wrap_band){.kind = WRAP_NONE, .below = top};
    const bool shaped = f && f->shaped && region < f->region_count && f->shaped[region];
    if (!f || (!f->wrap_count && !shaped) || region >= f->region_count)
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit full = litryn_paragraph_flow_region(f, region).measure;
    const litryn_layout_unit band = height > 0 ? height : 1;
    /* The blocks meeting the band. */
    size_t first;
    const size_t end = region_wraps(f, region, &first);
    bool met = false, column = false;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_paragraph_wrap *w = &f->wraps[i];
        if (top >= w->bottom || band <= w->top - top)
        {
            continue;
        }
        met = true;
        column |= w->column;
        out->below = w->bottom > out->below ? w->bottom : out->below;
    }
    if (column)
    {
        out->kind = WRAP_NEXT;
        return LITRYN_OK;
    }
    litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES] = {0, full};
    size_t rooms = 1;
    if (shaped)
    {
        /* Its shape's stretches there (litryn_paragraph_flow.room), which the blocks cut. Without
         * room it goes down one step, counted from the region's top, one that begins above it
         * (litryn_optimizer_grid_top) as one that begins there. */
        TRY(f->room(f->room_user, region, top, height, room, &rooms));
        if (rooms > LITRYN_PARAGRAPH_STRETCHES)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        met = true;
        const litryn_layout_unit from = top > 0 ? top : 0;
        out->below = from - from % LITRYN_PARAGRAPH_ROOM_STEP + LITRYN_PARAGRAPH_ROOM_STEP;
    }
    if (!met)
    {
        return LITRYN_OK;
    }
    /* Each room less the blocks: from its left, past every block covering the place, to the next
     * block's left or the room's end. width * 4 < full is no room, exactly. */
    const litryn_layout_unit least = full / 4 + (full % 4 != 0);
    for (size_t k = 0; k < rooms; ++k)
    {
        litryn_layout_unit x = room[2 * k];
        const litryn_layout_unit to = room[2 * k + 1];
        while (x < to)
        {
            for (bool moved = true; moved;)
            {
                moved = false;
                for (size_t i = first; i < end; ++i)
                {
                    const litryn_paragraph_wrap *w = &f->wraps[i];
                    if (top < w->bottom && band > w->top - top && w->left <= x && w->right > x)
                    {
                        x = w->right;
                        moved = true;
                    }
                }
            }
            if (x >= to)
            {
                break;
            }
            litryn_layout_unit y = to;
            for (size_t i = first; i < end; ++i)
            {
                const litryn_paragraph_wrap *w = &f->wraps[i];
                if (top < w->bottom && band > w->top - top && w->left > x && w->left < y)
                {
                    y = w->left;
                }
            }
            if (y - x >= least && out->count < LITRYN_PARAGRAPH_STRETCHES)
            {
                out->stretches[2 * out->count] = x;
                out->stretches[2 * out->count + 1] = y;
                ++out->count;
            }
            x = y;
        }
    }
    out->kind = out->count ? WRAP_ROOM : WRAP_DOWN;
    return LITRYN_OK;
}

/* The band's stretches as the paragraph being set asks them: set free, it meets nothing. */
static litryn_result wrap_room(const builder *b, size_t region, litryn_layout_unit top,
                               litryn_layout_unit height, wrap_band *out)
{
    if (b->free_measure)
    {
        *out = (wrap_band){.kind = WRAP_NONE, .below = top};
        return LITRYN_OK;
    }
    return band_room(b, region, top, height, out);
}

bool litryn_optimizer_meets_wrap(const builder *b, size_t region, litryn_layout_unit top,
                                 litryn_layout_unit height)
{
    wrap_band band;
    /* A room's error is a meeting too: the caller refuses the move. */
    return band_room(b, region, top, height, &band) != LITRYN_OK || band.kind != WRAP_NONE;
}

litryn_layout_unit litryn_optimizer_free_to(const builder *b, size_t region,
                                            litryn_layout_unit from)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (region >= f->region_count)
    {
        return INT64_MAX;
    }
    if (f->shaped && f->shaped[region])
    {
        return INT64_MIN;
    }
    litryn_layout_unit top = INT64_MAX;
    size_t i;
    const size_t end = region_wraps(f, region, &i);
    for (; i < end; ++i)
    {
        const litryn_paragraph_wrap *w = &f->wraps[i];
        top = w->bottom > from && w->top < top ? w->top : top;
    }
    return top;
}

bool litryn_optimizer_line_free(const builder *b, size_t region, litryn_layout_unit top,
                                litryn_layout_unit height)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (b->uniform_flow)
    {
        return true;
    }
    const size_t at = region < f->region_count ? region : f->region_count - 1;
    const litryn_layout_unit measure = litryn_paragraph_flow_region(f, at).measure;
    if (measure < b->free_measure || (measure > b->free_measure && !b->in_cell))
    {
        return false;
    }
    wrap_band band;
    /* A line of no extent meets nothing (where_line); a room's error is the search's to report. */
    return !height ||
           (band_room(b, region, top, height, &band) == LITRYN_OK &&
            (band.kind == WRAP_NONE || (band.kind == WRAP_ROOM && band.count == 1 &&
                                        !band.stretches[0] && band.stretches[1] == measure)));
}

/* Where a line of vertical `v`, composed at `measure`, its paragraph's line `ordinal`, stands
 * from `cursor`: at `top` (its grid place) in its band's first stretch,
 * opening a row when the band has more; or, a row being open, in the row's next stretch at its
 * baseline when the line's extents are within the row's (the row's band, so its stretches, being
 * the opening line's). WHERE_PLACE: at *top in stretch *seat of *count, [*left, *right) (a row's
 * first line seat zero; *measure its width less the line's indents; both zero for the whole
 * region's); WHERE_ASK: compose it at *measure first;
 * WHERE_NEXT, WHERE_DOWN (to *below): as wrap_room; WHERE_CLOSE: the row has no place for it,
 * which then goes on below the row. */
enum
{
    WHERE_PLACE,
    WHERE_ASK,
    WHERE_NEXT,
    WHERE_DOWN,
    WHERE_CLOSE
};

typedef struct wrap_where
{
    int action;
    litryn_layout_unit top, measure, below, left, right;
    size_t seat, count;
} wrap_where;

static litryn_result where_line(const builder *b, const litryn_optimizer_cursor *cursor,
                                size_t ordinal, litryn_layout_unit top, litryn_paragraph_vertical v,
                                litryn_layout_unit measure, wrap_where *out)
{
    *out = (wrap_where){.action = WHERE_PLACE, .top = top, .measure = measure};
    const litryn_layout_unit full =
        cursor->region < b->request->flow->region_count
            ? litryn_paragraph_flow_region(b->request->flow, cursor->region).measure
            : 0;
    const litryn_layout_unit indents = full - region_measure(b, cursor->region, ordinal);
    wrap_band band;
    if (!v.above && !v.below && !cursor->row_next)
    {
        /* A line of no extent (a margin note's or an object's with a wrap, hanging with nothing
         * set in it) meets no wrap: it shares the next line's place. */
        return LITRYN_OK;
    }
    if (cursor->row_next)
    {
        out->action = WHERE_CLOSE;
        if (v.above > cursor->row_above || v.below > cursor->row_below)
        {
            return LITRYN_OK;
        }
        TRY(wrap_room(b, cursor->region, cursor->row_top, cursor->row_above + cursor->row_below,
                      &band));
        if (band.kind != WRAP_ROOM || cursor->row_next >= band.count)
        {
            return LITRYN_OK;
        }
        out->left = band.stretches[2 * cursor->row_next];
        out->right = band.stretches[2 * cursor->row_next + 1];
        const litryn_layout_unit width = out->right - out->left;
        if (width - indents < 1)
        {
            return LITRYN_OK;
        }
        out->top = cursor->row_top + cursor->row_above - v.above;
        out->seat = cursor->row_next;
        out->count = band.count;
        out->measure = width - indents;
        out->action = out->measure != measure ? WHERE_ASK : WHERE_PLACE;
        return LITRYN_OK;
    }
    TRY(wrap_room(b, cursor->region, top, v.above + v.below, &band));
    out->below = band.below;
    if (band.kind == WRAP_NONE)
    {
        return LITRYN_OK;
    }
    if (band.kind == WRAP_NEXT || band.kind == WRAP_DOWN)
    {
        out->action = band.kind == WRAP_NEXT ? WHERE_NEXT : WHERE_DOWN;
        return LITRYN_OK;
    }
    const litryn_layout_unit width = band.stretches[1] - band.stretches[0];
    if (width - indents < 1)
    {
        out->action = WHERE_DOWN;
        return LITRYN_OK;
    }
    if (width != full)
    {
        out->left = band.stretches[0];
        out->right = band.stretches[1];
    }
    out->count = band.count;
    out->measure = width - indents;
    out->action = out->measure != measure ? WHERE_ASK : WHERE_PLACE;
    return LITRYN_OK;
}

/* A line placed where where_line put it: a row's first line advances the cursor (opening the row
 * when its band has another stretch), a later one stands at the row's baseline. */
static litryn_result place_line(builder *b, litryn_optimizer_cursor *cursor,
                                const wrap_where *where, litryn_paragraph_vertical v,
                                litryn_paragraph_flow_line *line)
{
    if (where->seat)
    {
        *line = (litryn_paragraph_flow_line){.region = cursor->region,
                                             .block_start = where->top,
                                             .above = v.above,
                                             .below = v.below,
                                             .ascent = v.ascent,
                                             .leading = v.leading,
                                             .left = where->left,
                                             .right = where->right};
        cursor->row_next = where->seat + 1 < where->count ? where->seat + 1 : 0;
        if (!cursor->row_next)
        {
            cursor->row_top = cursor->row_above = cursor->row_below = 0;
        }
        return LITRYN_OK;
    }
    cursor->used = where->top;
    TRY(advance_line(cursor, v, line));
    line->left = where->left;
    line->right = where->right;
    const bool open = where->count > 1;
    cursor->row_next = open ? 1 : 0;
    cursor->row_top = open ? where->top : 0;
    cursor->row_above = open ? v.above : 0;
    cursor->row_below = open ? v.below : 0;
    litryn_optimizer_along_full(b, cursor);
    return LITRYN_OK;
}

/* A region's wrap moves the cursor down past the blocks meeting the line, never past the region's
 * end (the next skip_full passes a full region). */
static void wrap_down(builder *b, litryn_optimizer_cursor *cursor, litryn_layout_unit below)
{
    const litryn_layout_unit end = litryn_optimizer_region_extent(b, cursor->region) - cursor->area;
    cursor->used = below < end ? below : end;
}

/* One predecessor/destination pair's single-line inline results at each measure it was asked at:
 * such a line depends on its measure and prefix, not on where it stands, so another state of the
 * pair with an equal prefix reuses the one at its measure (PARAGRAPH_OPTIMIZATION, "Equal-measure
 * inline reuse during finite flow"); beside a wrap a few measures alternate among a pair's states.
 * Each entry holds a reference to its prefix. */
#define INLINE_KEPT 4

typedef struct inline_kept
{
    evaluated entries[INLINE_KEPT];
    size_t count, next;
} inline_kept;

static void inline_kept_clear(inline_kept *k)
{
    for (size_t i = 0; i < k->count; ++i)
    {
        litryn_compose_prefix_destroy(k->entries[i].composed.prefix);
    }
    k->count = k->next = 0;
}

static const evaluated *inline_kept_find(const inline_kept *k, litryn_layout_unit measure)
{
    for (size_t i = 0; k && i < k->count; ++i)
    {
        if (k->entries[i].lines[0].max_inline_advance == measure)
        {
            return &k->entries[i];
        }
    }
    return NULL;
}

/* A kept entry outlives its composition's borrowed view, so an exact line's vertical metrics are
 * taken from the ordinary callback now and kept with it. */
static litryn_result inline_kept_add(const litryn_paragraph_flow *f, inline_kept *k,
                                     const evaluated *e)
{
    if (!k || !e->usable || e->count != 1)
    {
        return LITRYN_OK;
    }
    evaluated kept = *e;
    if (!kept.fast && !kept.vertical_kept)
    {
        TRY(vertical(f, e, 0, &kept.certified_vertical));
        kept.vertical_kept = true;
    }
    kept.composed.view = (litryn_line_compose_view){0};
    TRY(litryn_compose_prefix_retain(e->composed.prefix));
    size_t at = k->count;
    if (k->count < INLINE_KEPT)
    {
        ++k->count;
    }
    else
    {
        at = k->next;
        k->next = (k->next + 1) % INLINE_KEPT;
        litryn_compose_prefix_destroy(k->entries[at].composed.prefix);
    }
    k->entries[at] = kept;
    return LITRYN_OK;
}

/* A line being tried: its number in its paragraph, whether it is its last, and its bytes. `opens`:
 * no line of the text stands above it in its region. */
typedef struct line_try
{
    size_t paragraph, ordinal, start, end;
    bool last, opens;
} line_try;

/* A line's consumed interval owns the marks whose notes compete for the space
 * below it. A carry may keep them waiting. A cell leaves its notes to the row. The last line of a
 * paragraph shorter than its drop cap takes the cap's last lines too.
 * Check and advance the same cursor for a fresh edge and a held line. */
static litryn_result try_line(builder *b, litryn_optimizer_cursor *cursor, const wrap_where *where,
                              litryn_paragraph_vertical v, const line_try *t,
                              litryn_paragraph_flow_line *line, bool *placed)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const bool row_cell = litryn_paragraph_flow_cell(f, t->paragraph) != 0;
    litryn_note_claim claim;
    litryn_layout_unit rest = 0;
    TRY(t->last ? litryn_optimizer_cap_rest(f, t->paragraph, t->ordinal + 1, &rest) : LITRYN_OK);
    /* Checked with the metrics. A row's later line stands within the row, and its notes below the
     * row's foot, where the cursor is. */
    const litryn_layout_unit height = where->seat ? cursor->used - where->top : v.above + v.below;
    if (rest > INT64_MAX - height)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_note_text text = {.start = t->start,
                                   .end = row_cell ? t->start : t->end,
                                   .paragraph = t->paragraph,
                                   .before = t->ordinal,
                                   .lines = t->ordinal + 1,
                                   .last = t->last};
    TRY(litryn_optimizer_note_fits(b, cursor, &text, where->top, height + rest, t->opens, &claim,
                                   placed));
    if (!*placed)
    {
        return LITRYN_OK;
    }
    TRY(place_line(b, cursor, where, v, line));
    if (rest > INT64_MAX - cursor->used)
    {
        return LITRYN_ERROR_LIMIT; /* In the virtual overset suffix, which has no end. */
    }
    cursor->used += rest;
    if (!row_cell)
    {
        litryn_optimizer_note_place(b, cursor, &text, &claim);
    }
    return LITRYN_OK;
}

/* A line of a plan composed before, placed from *cursor as flow_evaluate places a one-line edge
 * from there: `v` its vertical metrics, `plan` its break in the current story. *placed false,
 * and the cursor as it was, where that placement would compose it again (a region of another
 * measure) or decides what this one does not (a row or a wrap's band). */
litryn_result litryn_optimizer_place_kept_line(builder *b, size_t paragraph, size_t ordinal,
                                               bool last, litryn_paragraph_vertical v,
                                               const litryn_line_plan_line *plan,
                                               litryn_optimizer_cursor *cursor,
                                               litryn_paragraph_flow_line *line, bool *placed)
{
    *placed = false;
    const litryn_paragraph_flow *f = b->request->flow;
    if (!f || !b->free_measure || b->limited || cursor->row_next || v.above > INT64_MAX - v.below)
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit measure = plan->measure;
    litryn_optimizer_cursor at = *cursor;
    litryn_optimizer_cut_cursor(b, paragraph, ordinal, &at);
    wrap_where where = {0};
    for (;;)
    {
        litryn_optimizer_skip_full(b, &at);
        if (region_measure(b, at.region, ordinal) != measure)
        {
            return LITRYN_OK;
        }
        const bool opens = !at.used;
        litryn_layout_unit top = at.used;
        TRY(litryn_optimizer_grid_top(b, paragraph, ordinal, at.region, at.used, v, &top));
        TRY(where_line(b, &at, ordinal, top, v, measure, &where));
        if (where.action != WHERE_PLACE || where.seat || where.count > 1)
        {
            return LITRYN_OK;
        }
        const line_try t = {.paragraph = paragraph,
                            .ordinal = ordinal,
                            .start = plan->logical_start,
                            .end = plan->consumed_boundary,
                            .last = last,
                            .opens = opens};
        TRY(try_line(b, &at, &where, v, &t, line, placed));
        if (*placed)
        {
            break;
        }
        litryn_optimizer_next_region(b, &at);
    }
    *cursor = at;
    return LITRYN_OK;
}

static litryn_result flow_evaluate(builder *b, candidate *c, size_t start, size_t segment_start,
                                   bool indexed, const state *previous, bool reuse_inline,
                                   inline_kept *kept, evaluated *out)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_optimizer_cursor cursor = previous->cursor;
    evaluated e = *out;
    litryn_result status = LITRYN_OK;
    litryn_paragraph_vertical base = {0};
    litryn_paragraph_flow_line first = {0};
    const bool ends = c == (const candidate *)b->candidates.data + b->candidates.length - 1;
    /* Beside a wrap, the measure its stretch gives (zero: the region's), and how often it was
     * asked again at one place: a line's height is the same at every measure, so twice at most. */
    litryn_layout_unit wrapped = 0;
    unsigned asked = 0;
    wrap_where where = {0};
    /* The region it would be the first line of, below its wraps or not. */
    size_t opened = SIZE_MAX;
    litryn_optimizer_cut_cursor(b, c->line.paragraph, previous->lines, &cursor);
    for (;;)
    {
        /* A row's next stretch is tried before a full region is passed: the row is in it. */
        if (!cursor.row_next)
        {
            litryn_optimizer_skip_full(b, &cursor);
        }
        opened = cursor.used ? opened : cursor.region;
        const litryn_layout_unit measure =
            wrapped ? wrapped : region_measure(b, cursor.region, previous->lines);
        /* A single line's inline result depends on its measure and prefix, not
         * its physical cursor or predecessor line count. Re-run vertical policy
         * at each cursor; a move to another measure still requires real inline
         * evaluation. Display-only continuation pairs retain the exact route. */
        if (!reuse_inline || !e.usable || e.count != 1 || e.lines[0].max_inline_advance != measure)
        {
            litryn_compose_prefix_destroy(e.composed.prefix);
            const evaluated *found = reuse_inline ? inline_kept_find(kept, measure) : NULL;
            if (found)
            {
                e = *found;
                status = litryn_compose_prefix_retain(e.composed.prefix);
                if (status != LITRYN_OK)
                {
                    e = (evaluated){0};
                }
            }
            else
            {
                status = flow_measure(b, c, start, segment_start, indexed, previous, measure, &e);
                if (status == LITRYN_OK)
                {
                    status = inline_kept_add(f, kept, &e);
                }
            }
        }
        if (status != LITRYN_OK || !e.usable)
        {
            break;
        }
        if (e.fast || e.vertical_kept)
        {
            base = e.certified_vertical;
        }
        else
        {
            status = vertical(f, &e, 0, &base);
        }
        /* On the baseline grid, the line starts where its baseline meets a grid line. */
        litryn_layout_unit top = cursor.used;
        if (status == LITRYN_OK && !cursor.row_next)
        {
            status = litryn_optimizer_grid_top(b, c->line.paragraph, previous->lines, cursor.region,
                                               cursor.used, base, &top);
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        /* Beside a wrap (litryn_paragraph_flow.wraps): its stretch at this place and height. */
        status = where_line(b, &cursor, previous->lines, top, base, measure, &where);
        if (status != LITRYN_OK)
        {
            break;
        }
        if (where.action == WHERE_CLOSE)
        {
            cursor.row_next = 0;
            cursor.row_top = cursor.row_above = cursor.row_below = 0;
            wrapped = 0;
            asked = 0;
            continue;
        }
        if (where.action == WHERE_NEXT || where.action == WHERE_DOWN)
        {
            if (where.action == WHERE_NEXT)
            {
                litryn_optimizer_next_region(b, &cursor);
            }
            else
            {
                wrap_down(b, &cursor, where.below);
            }
            wrapped = 0;
            asked = 0;
            continue;
        }
        if (where.action == WHERE_ASK)
        {
            if (++asked > 3)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT; /* Its height followed its measure. */
                break;
            }
            wrapped = where.measure;
            continue;
        }
        bool placed;
        const line_try t = {.paragraph = c->line.paragraph,
                            .ordinal = previous->lines,
                            .start = e.lines[0].logical_start,
                            .end = e.lines[0].consumed_boundary,
                            .last = ends && e.count == 1,
                            .opens = opened == cursor.region};
        status = try_line(b, &cursor, &where, base, &t, &first, &placed);
        if (status != LITRYN_OK || placed)
        {
            break;
        }
        if (cursor.row_next)
        {
            cursor.row_next = 0; /* Its row has no place for it: on below the row. */
            cursor.row_top = cursor.row_above = cursor.row_below = 0;
        }
        else
        {
            litryn_optimizer_next_region(b, &cursor);
        }
        wrapped = 0;
        asked = 0;
    }
    if (status == LITRYN_OK && e.usable)
    {
        if (e.count == 2)
        {
            const litryn_layout_unit measure = e.lines[0].max_inline_advance;
            litryn_layout_unit wrapped_following = 0;
            unsigned asked_following = 0;
            opened = SIZE_MAX;
            for (;;)
            {
                if (!cursor.row_next)
                {
                    litryn_optimizer_skip_full(b, &cursor);
                }
                opened = cursor.used ? opened : cursor.region;
                const litryn_layout_unit following =
                    wrapped_following ? wrapped_following
                                      : region_measure(b, cursor.region, previous->lines + 1);
                if (following != e.lines[1].max_inline_advance)
                {
                    litryn_compose_prefix_destroy(e.composed.prefix);
                    e = (evaluated){0};
                    status = litryn_optimizer_evaluate_measure(
                        b, c, start, previous->prefix, measure, following, previous->lines, &e);
                    if (status != LITRYN_OK)
                    {
                        break;
                    }
                    if (!e.usable || e.count != 2)
                    {
                        status = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                    litryn_paragraph_vertical check = {0};
                    status = vertical(f, &e, 0, &check);
                    if (status != LITRYN_OK)
                    {
                        break;
                    }
                    if (check.above != base.above || check.below != base.below)
                    {
                        status = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                }
                litryn_paragraph_vertical extra = {0};
                status = vertical(f, &e, 1, &extra);
                litryn_optimizer_cut_cursor(b, c->line.paragraph, previous->lines + 1, &cursor);
                litryn_layout_unit top = cursor.used;
                if (status == LITRYN_OK && !cursor.row_next)
                {
                    status = litryn_optimizer_grid_top(b, c->line.paragraph, previous->lines + 1,
                                                       cursor.region, cursor.used, extra, &top);
                }
                if (status != LITRYN_OK)
                {
                    break;
                }
                wrap_where second = {0};
                status =
                    where_line(b, &cursor, previous->lines + 1, top, extra, following, &second);
                if (status != LITRYN_OK)
                {
                    break;
                }
                if (second.action == WHERE_CLOSE)
                {
                    cursor.row_next = 0;
                    cursor.row_top = cursor.row_above = cursor.row_below = 0;
                    wrapped_following = 0;
                    asked_following = 0;
                    continue;
                }
                if (second.action == WHERE_NEXT || second.action == WHERE_DOWN)
                {
                    if (second.action == WHERE_NEXT)
                    {
                        litryn_optimizer_next_region(b, &cursor);
                    }
                    else
                    {
                        wrap_down(b, &cursor, second.below);
                    }
                    wrapped_following = 0;
                    asked_following = 0;
                    continue;
                }
                if (second.action == WHERE_ASK)
                {
                    if (++asked_following > 3)
                    {
                        status = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                    wrapped_following = second.measure;
                    continue;
                }
                bool placed;
                const line_try t = {.paragraph = c->line.paragraph,
                                    .ordinal = previous->lines + 1,
                                    .start = e.lines[1].logical_start,
                                    .end = e.lines[1].consumed_boundary,
                                    .last = ends,
                                    .opens = opened == cursor.region};
                status = try_line(b, &cursor, &second, extra, &t, &e.flow[1], &placed);
                if (status != LITRYN_OK || placed)
                {
                    break;
                }
                if (cursor.row_next)
                {
                    cursor.row_next = 0;
                    cursor.row_top = cursor.row_above = cursor.row_below = 0;
                }
                else
                {
                    litryn_optimizer_next_region(b, &cursor);
                }
                wrapped_following = 0;
                asked_following = 0;
            }
        }
        if (status == LITRYN_OK)
        {
            e.flow[0] = first;
            e.cursor = cursor;
        }
    }
    if (status != LITRYN_OK)
    {
        litryn_compose_prefix_destroy(e.composed.prefix);
        return status;
    }
    *out = e;
    return LITRYN_OK;
}

/* litryn_optimizer_zone_start's line from `previous` at byte, evaluated as this route evaluates
 * any line, deciding whether candidate ci's hyphen is barred. */
static litryn_result zone_barred(builder *b, size_t ci, size_t byte, size_t segment_start,
                                 const state *previous, bool *barred)
{
    *barred = false;
    const size_t s = litryn_optimizer_zone_start(b, ci, byte);
    if (s == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    candidate *before = &((candidate *)b->candidates.data)[s];
    if (previous->prefix && litryn_compose_prefix_end(previous->prefix) > before->line.visible_end)
    {
        return LITRYN_OK; /* The line before reaches no break at the word: none to measure. */
    }
    evaluated e = {0};
    const litryn_result status =
        b->request->flow
            ? flow_evaluate(b, before, byte, segment_start, true, previous, false, NULL, &e)
            : litryn_optimizer_evaluate(b, before, byte, previous->prefix, previous->lines, &e);
    *barred = status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY &&
              litryn_optimizer_zone_bars(b, &e);
    litryn_compose_prefix_destroy(e.composed.prefix);
    return status;
}

/* A uniform mandatory segment or complete variable-measure paragraph. Every
 * destination is finalized before use as a predecessor, so replacing a dominated
 * state never invalidates child paths. Required boundaries still forbid crossing. */
/* Fit-first ranks summed overflow before everything else, so while some path has none, no path
 * through an overfull line is selected. Lengthening a line past a shape-safe space only widens it
 * when nothing can shrink it further and its height cannot move it to another measure, so a state
 * whose line overflows there overflows on every later break too and can stop being extended. If no
 * path survives, overflow is unavoidable here and the complete traversal runs. Measures need not
 * be equal, which is what makes this useful where width retirement's exchange does not hold. */
static bool flow_retirement_applies(const builder *b)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    if (!q->flow || b->options.complete_traversal || b->forced.length || q->expansion_policy ||
        q->tracking_policy || q->fitting || q->line_oriented || !litryn_optimizer_fast_widening(b))
    {
        return false;
    }
    /* Beside a text wrap and in a shaped frame too: every line of one height has one band from its
     * start, so one interval, which a longer line only overflows further. Lines of other heights
     * (inline objects, a footnote's mark) may fall elsewhere, in a wrap's stretch or a shape's room
     * at most as wide as the widest region (flow_widest). Without this bound every start stays open
     * to the paragraph's end and each pair of its breaks is composed. */
    return true;
}

/* The widest measure a line `ordinal` of the paragraph has in any region of the flow, beside a
 * wrap, in a shape or in neither: a line of another height than one that overflowed may fall
 * anywhere past it. */
static litryn_layout_unit flow_widest(const builder *b, size_t ordinal)
{
    return sample_measure(b, b->widest, ordinal);
}

/* Glyph scaling or letter spacing with lines of unequal measures (per-line measures, or a flow's
 * regions, wraps or shaped frames, for a paragraph set beside them), which no retirement bounds:
 * searched in the window of lines. Decided from the request and how the paragraph is set alone, so
 * the reference build, the interactive search and the complete traversal keep the same states
 * (PARAGRAPH_OPTIMIZATION "Window of lines"). */
static bool scaled_unequal(const builder *b)
{
    return (b->request->expansion_policy || b->request->tracking_policy) && b->unequal_lines &&
           !b->free_measure;
}

static bool flow_retirement_point(const builder *b, const candidate *c)
{
    return !c->mandatory && !c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
           c->line.end == LITRYN_LINEFLOW_SOFT_WRAP &&
           litryn_optimizer_opportunity(b, c).safety == LITRYN_LINEBREAK_SHAPE_SAFE;
}

/* The first region from `from` on from which every one up to `last` is alike (builder.seen): of one
 * measure, no wrap's block in it and not shaped, so that a line is the same wherever it stands
 * there. `last` + 1 for none. */
static size_t alike_from(const litryn_paragraph_flow *f, size_t from, size_t last)
{
    const litryn_layout_unit measure = litryn_paragraph_flow_region(f, last).measure;
    size_t alike = last + 1;
    for (; alike > from; --alike)
    {
        size_t first;
        if (litryn_paragraph_flow_region(f, alike - 1).measure != measure ||
            (f->shaped && f->shaped[alike - 1]) || region_wraps(f, alike - 1, &first) != first)
        {
            break;
        }
    }
    return alike;
}

/* The last region one of the paragraph's lines has been tried in; the virtual suffix is as the last
 * of all. */
static size_t looked_to(const builder *b, size_t from)
{
    const size_t end = b->request->flow->region_count - 1;
    const size_t reached = b->reached > from ? b->reached : from;
    return reached < end ? reached : end;
}

/* The search begins, or begins again, from what has been tried so far (builder.seen). */
static void look(builder *b, const litryn_optimizer_cursor *at)
{
    b->seen = looked_to(b, at->region);
    b->stable_region = alike_from(b->request->flow, at->region, b->seen);
}

/* Whether a line has been tried past the regions seen in one that is not alike those merged paths
 * stand in. */
static bool looks_short(const builder *b)
{
    if (b->seen == SIZE_MAX || b->relaxed || b->reached <= b->seen)
    {
        return false;
    }
    return alike_from(b->request->flow, b->stable_region, looked_to(b, 0)) > b->stable_region;
}

/* Where the furthest path merged into `next`'s start could stand after the lines of `edge`
 * (state.furthest): each placed on from there as the flow places a line that nothing parts, in the
 * next region where it does not fit, footnotes taking all they can of each (builder.owed) and, of
 * the region the paragraph comes in at, what they took before it too. A path that stood no further
 * stands no further after the same lines. */
static litryn_result merged_on(builder *b, size_t paragraph, size_t ordinal,
                               const litryn_optimizer_cursor *from, const evaluated *edge,
                               state *next)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_paragraph_depth *at = &next->furthest;
    /* A widow cut some path may not have passed yet. */
    const litryn_optimizer_cut cut = litryn_optimizer_cut_of(b, paragraph);
    *at = cut.line != SIZE_MAX && cut.region > at->region
              ? (litryn_paragraph_depth){.region = cut.region}
              : *at;
    for (size_t k = 0; k < edge->count && k < 2; ++k)
    {
        const litryn_paragraph_flow_line *l = &edge->flow[k];
        const litryn_paragraph_vertical v = {
            .above = l->above, .below = l->below, .ascent = l->ascent};
        const litryn_layout_unit height = v.above + v.below; /* Checked where it was placed. */
        for (; at->region < f->region_count; *at = (litryn_paragraph_depth){at->region + 1, 0})
        {
            litryn_layout_unit room = litryn_optimizer_region_extent(b, at->region) -
                                      (at->region == from->region ? from->area : 0);
            room = room > b->owed ? room - b->owed : 0;
            litryn_layout_unit top;
            TRY(litryn_optimizer_grid_top(b, paragraph, ordinal + k, at->region, at->end, v, &top));
            if (at->end < room && height <= room - top)
            {
                litryn_optimizer_cursor set = {.region = at->region, .used = top + height};
                litryn_optimizer_along_full(b, &set);
                at->end = set.used;
                break;
            }
            if (!at->end && b->owed)
            {
                b->lost = true; /* Only the footnotes themselves would tell. */
                return LITRYN_OK;
            }
        }
    }
    litryn_optimizer_reached(b, at->region);
    return LITRYN_OK;
}

/* The best complete state of a search, as litryn_optimizer_finish_segment chooses it; NULL for
 * none. */
static const state *best_terminal(const builder *b, size_t last)
{
    const candidate *terminal = &((const candidate *)b->candidates.data)[last];
    if (!terminal->state_count)
    {
        return NULL;
    }
    const state *states = b->states.data;
    const state *best = &states[terminal->first_state];
    for (size_t i = terminal->first_state + 1; i < terminal->first_state + terminal->state_count;
         ++i)
    {
        best = litryn_optimizer_better(b, &states[i], best) ? &states[i] : best;
    }
    return best;
}

static litryn_result exact_search(builder *b, size_t first, size_t last, size_t start,
                                  state *summary, litryn_paragraph_optimizer_paragraph *paragraph,
                                  bool retire, bool line_window, bool *unreached, bool *escaped)
{
    litryn_optimizer_clear_states(b);
    state root = {.predecessor = SIZE_MAX,
                  .candidate = SIZE_MAX,
                  .score = summary->score,
                  .parts = summary->parts,
                  .overflow = summary->overflow,
                  .automatic = summary->automatic,
                  .discretionaries = summary->discretionaries,
                  .lines = summary->lines,
                  .cursor = summary->cursor,
                  .fitness = LITRYN_PARAGRAPH_DECENT};
    TRY(litryn_vector_append(&b->states, &root, 1));
    ++b->report.work.states;
    candidate *candidates = b->candidates.data;
    /* Lines of one height fall at one place, whatever they hold but footnotes, whose claims move
     * them on. */
    const litryn_paragraph_flow *flow = b->request->flow;
    const bool one_height =
        retire && litryn_optimizer_fast_uniform_vertical(b, candidates[first].line.paragraph) &&
        litryn_optimizer_note_lower_bound(flow, start) ==
            litryn_optimizer_note_lower_bound(flow, candidates[last].line.consumed_boundary);
    /* The lines beside a drop cap: one of them that is the paragraph's last takes the rest of the
     * cap's too. */
    const size_t beside_cap =
        flow ? litryn_paragraph_flow_cap_at(flow, candidates[first].line.paragraph).lines : 0;
    size_t segment_first = first;
    size_t segment_last = first;
    size_t forced_at = 0;
    inline_kept kept = {0};
    /* The complete search, the reference, composes each pair at each measure afresh. */
    inline_kept *keep = b->options.complete_traversal ? NULL : &kept;
    while (segment_last < last && !candidates[segment_last].mandatory)
    {
        ++segment_last;
    }
    /* Only open starts are searched (builder.starts). With `line_window`, a start closes once the
     * latest reached break's best state is more than the window of lines past its own
     * (PARAGRAPH_OPTIMIZATION "Window of lines"). A forced path takes its one edge wherever it
     * starts. Where states keep their placements apart, a break keeps those near its best
     * state's line count. */
    const bool placements =
        !b->forced.length && !b->relaxed &&
        (b->request->line_measure_count || (b->request->flow && !b->forced_capture));
    size_t reached = root.lines;
    litryn_vector_clear(&b->starts);
    for (size_t ci = first; ci <= last; ++ci)
    {
        if (ci > segment_last)
        {
            segment_first = ci;
            segment_last = ci;
            while (segment_last < last && !candidates[segment_last].mandatory)
            {
                ++segment_last;
            }
            litryn_vector_clear(&b->starts); /* No line crosses a mandatory break. */
        }
        const size_t segment_start =
            segment_first == first ? start : candidates[segment_first - 1].line.consumed_boundary;
        const size_t segment_end = candidates[segment_last].line.visible_end;
        candidate *c = &candidates[ci];
        c->first_state = b->states.length;
        c->state_count = 0;
        /* A forced path admits only the edge from its preceding selected break. */
        size_t forced_from = SIZE_MAX;
        if (b->forced.length)
        {
            const size_t *forced = b->forced.data;
            if (forced_at == b->forced.length || forced[forced_at] != ci)
            {
                continue;
            }
            forced_from = forced_at ? forced[forced_at - 1] + 1 : first;
            ++forced_at;
        }
        else if (ci == first || candidates[ci - 1].state_count)
        {
            /* The previous candidate's states start lines from here on. */
            const size_t from = ci;
            const litryn_result opened = litryn_vector_append(&b->starts, &from, 1);
            if (opened != LITRYN_OK)
            {
                inline_kept_clear(&kept);
                return opened;
            }
        }
        size_t *open = b->starts.data;
        const size_t open_count = b->forced.length ? 1 : b->starts.length;
        size_t still_open = 0;
        for (size_t o = 0; o < open_count; ++o)
        {
            const size_t from = b->forced.length ? forced_from : open[o];
            if (line_window && !b->forced.length &&
                !litryn_optimizer_line_window_open(from == first ? root.lines
                                                                 : candidates[from - 1].best_lines,
                                                   reached, LITRYN_OPTIMIZER_LINE_WINDOW))
            {
                ++b->report.interactive.line_window_closed_starts;
                continue;
            }
            size_t begin = from == first ? 0 : candidates[from - 1].first_state;
            size_t count = from == first ? 1 : candidates[from - 1].state_count;
            size_t byte = from == first ? start : candidates[from - 1].line.consumed_boundary;
            evaluated edge = {0};
            inline_kept_clear(&kept);
            const litryn_compose_prefix *cached = NULL;
            size_t cached_line = SIZE_MAX;
            litryn_optimizer_cursor cached_cursor = {0};
            bool have = false;
            for (size_t j = begin; j < begin + count; ++j)
            {
                if (retire && ((const state *)b->states.data)[j].retired)
                {
                    continue;
                }
                state previous = ((state *)b->states.data)[j];
                if (from == segment_first && segment_first != first)
                {
                    /* A forced boundary resets adjacency/prefix state, but
                     * distinct line counts still select different future widths. */
                    previous.fitness = LITRYN_PARAGRAPH_DECENT;
                    previous.discretionary = false;
                    previous.hyphens = 0;
                    previous.prefix = NULL;
                }
                ++b->report.work.edges;
                b->report.line_start = byte;
                b->report.boundary = c->line.consumed_boundary;
                bool automatic = c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
                if (litryn_optimizer_cap_barred(b, c, first, last) ||
                    litryn_optimizer_first_barred(b, c, first == 0 && from == first) ||
                    litryn_optimizer_turn_barred(b, c) ||
                    litryn_optimizer_hyphen_barred(b, c, &previous) ||
                    (previous.prefix &&
                     litryn_compose_prefix_end(previous.prefix) > c->line.visible_end) ||
                    (automatic &&
                     (c->line.word_start < segment_start || c->line.word_start > segment_end ||
                      c->line.word_length > segment_end - c->line.word_start)))
                {
                    ++b->report.work.refused_edges;
                    continue;
                }
                if (litryn_optimizer_zone_start(b, ci, byte) != SIZE_MAX)
                {
                    bool zoned = false;
                    const litryn_result zone =
                        zone_barred(b, ci, byte, segment_start, &previous, &zoned);
                    if (zone != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        inline_kept_clear(&kept);
                        return zone;
                    }
                    /* Its composition replaces the one the kept edge's view reads, which
                     * flow_evaluate reads again at another cursor: evaluate the edge afresh. */
                    have = false;
                    if (zoned)
                    {
                        ++b->report.work.refused_edges;
                        continue;
                    }
                }
                if (!have ||
                    !litryn_optimizer_same_evaluation_prefix(cached, previous.prefix,
                                                             edge.compact_prefix) ||
                    ((b->request->line_measure_count || b->request->flow) &&
                     cached_line != previous.lines) ||
                    (b->request->flow &&
                     !litryn_optimizer_same_cursor(&cached_cursor, &previous.cursor)))
                {
                    const bool reuse_inline = b->interactive && have &&
                                              litryn_optimizer_same_evaluation_prefix(
                                                  cached, previous.prefix, edge.compact_prefix);
                    if (!reuse_inline)
                    {
                        inline_kept_clear(&kept);
                    }
                    litryn_result status;
                    if (b->request->flow)
                    {
                        status = flow_evaluate(b, c, byte, segment_start, true, &previous,
                                               reuse_inline, keep, &edge);
                    }
                    else
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        edge = (evaluated){0};
                        status = litryn_optimizer_evaluate(b, c, byte, previous.prefix,
                                                           previous.lines, &edge);
                    }
                    if (status != LITRYN_OK)
                    {
                        inline_kept_clear(&kept);
                        return status;
                    }
                    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        inline_kept_clear(&kept);
                        return LITRYN_OK;
                    }
                    have = true;
                    cached = previous.prefix;
                    cached_line = previous.lines;
                    cached_cursor = previous.cursor;
                }
                if (!edge.usable)
                {
                    ++b->report.work.refused_edges;
                    continue;
                }
                state next = {.predecessor = j,
                              .candidate = ci,
                              .score = previous.score,
                              .parts = previous.parts,
                              .overflow = previous.overflow,
                              .automatic = previous.automatic,
                              .discretionaries = previous.discretionaries,
                              .lines = previous.lines,
                              .fitness = previous.fitness,
                              .discretionary = previous.discretionary,
                              .hyphens = previous.hyphens,
                              .prefix = edge.composed.prefix,
                              .record_count = edge.count,
                              .cursor = b->request->flow ? edge.cursor : previous.cursor,
                              .merged = previous.merged,
                              .furthest = previous.furthest,
                              .fast_records = edge.fast,
                              .expansion_range = edge.expansion_range,
                              .prepared = edge.prepared,
                              .prepared_use = edge.prepared_use};
                litryn_result status = LITRYN_OK;
                if (previous.merged)
                {
                    status =
                        merged_on(b, c->line.paragraph, previous.lines, &root.cursor, &edge, &next);
                }
                if (status == LITRYN_OK && (b->lost || looks_short(b)))
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    inline_kept_clear(&kept);
                    *escaped = true;
                    return LITRYN_OK;
                }
                for (size_t k = 0; k < edge.count && k < 2 && status == LITRYN_OK; ++k)
                {
                    status = litryn_optimizer_score_line(b, c, &edge.facts[k], &edge.lines[k],
                                                         &edge.expansion[k], &edge.tracking[k],
                                                         &next, k);
                    if (status == LITRYN_OK && b->request->flow)
                    {
                        next.records[k].flow = edge.flow[k];
                    }
                }
                const bool overfull = retire && edge.count == 1 && next.records[0].overflow != 0;
                if (overfull)
                {
                    /* It cannot be on a path with no overflow, and neither can a longer line: of
                     * one height, where it fell; otherwise where it overflows even the widest
                     * measure it could fall at. */
                    const litryn_layout_unit set = next.records[0].fitting_target;
                    const litryn_layout_unit widest = one_height && previous.lines + 1 >= beside_cap
                                                          ? set
                                                          : flow_widest(b, previous.lines);
                    ((state *)b->states.data)[j].retired =
                        flow_retirement_point(b, c) &&
                        (widest <= set ||
                         next.records[0].overflow > (litryn_u64)widest - (litryn_u64)set);
                    continue;
                }
                if (status == LITRYN_OK && !litryn_optimizer_tolerated(b, &next))
                {
                    continue;
                }
                if (status == LITRYN_OK && b->bounded &&
                    (next.overflow > b->bound_overflow ||
                     (next.overflow == b->bound_overflow &&
                      (next.score > b->bound_score ||
                       (next.score == b->bound_score && next.parts > b->bound_parts)))))
                {
                    /* Worse than a whole path already found, and only worse after it. */
                    ++b->report.interactive.bounded_states;
                    continue;
                }
                if (status == LITRYN_OK)
                {
                    status = litryn_optimizer_admit(b, c, &next);
                }
                if (status != LITRYN_OK)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    inline_kept_clear(&kept);
                    return status;
                }
            }
            litryn_compose_prefix_destroy(edge.composed.prefix);
            inline_kept_clear(&kept);
            /* A start whose every state has retired takes no later line. */
            bool live = !retire;
            for (size_t j = begin; !live && j < begin + count; ++j)
            {
                live = !((const state *)b->states.data)[j].retired;
            }
            if (live && !b->forced.length)
            {
                open[still_open++] = from;
            }
        }
        if (!b->forced.length)
        {
            b->starts.length = still_open;
        }
        if (placements)
        {
            litryn_optimizer_line_window_cap(b, c);
        }
        litryn_optimizer_order_states(b, c);
        litryn_optimizer_line_window_mark(b, c);
        reached = c->state_count ? c->best_lines : reached;
        if (b->states.length > paragraph->peak_active_states)
        {
            paragraph->peak_active_states = b->states.length;
        }
    }
    if (looks_short(b))
    {
        *escaped = true; /* A line refused where it was tried last. */
        return LITRYN_OK;
    }
    if (b->relaxed)
    {
        const state *best = best_terminal(b, last);
        if (best)
        {
            b->bounded = true;
            b->bound_overflow = best->overflow;
            b->bound_score = best->score;
            b->bound_parts = best->parts;
            ++b->report.interactive.bounded_paragraphs;
        }
        *escaped = true;
        return LITRYN_OK;
    }
    if (b->bounded && !candidates[last].state_count)
    {
        /* Dropped placements can leave no path as good as the bound's: searched again without
         * it. */
        b->bounded = false;
        *escaped = true;
        return LITRYN_OK;
    }
    if (retire && !candidates[last].state_count)
    {
        *unreached = true;
        return LITRYN_OK;
    }
    return litryn_optimizer_finish_segment(b, last, summary);
}

litryn_result litryn_optimizer_exact_segment(builder *b, size_t first, size_t last, size_t start,
                                             state *summary,
                                             litryn_paragraph_optimizer_paragraph *paragraph)
{
    /* Set beside what its lines meet, a paragraph is searched as far as its lines are tried
     * (builder.seen). A relaxed search first finds one real path, whose overflow and score bound
     * the full one: a state worse than both is on no path better than it. Without that bound lines
     * of many heights (inline objects) keep a state for each place they reach, however many short
     * lines got it there. Where every path overflows it is one of those that do. */
    const litryn_paragraph_flow *f = b->request->flow;
    const bool beside = f && f->region_count && b->fast && b->indexed_flow && !b->free_measure &&
                        !b->forced.length && !b->forced_capture;
    const bool bounds = beside && !b->limited;
    b->relaxed = bounds;
    b->bounded = b->apart = false;
    b->owed = beside ? litryn_optimizer_note_bound(
                           b, &summary->cursor,
                           ((const candidate *)b->candidates.data)[last].line.consumed_boundary)
                     : 0;
    b->widest = 0;
    for (size_t i = 1; f && !b->free_measure && i < litryn_paragraph_region_samples(f); ++i)
    {
        b->widest = f->regions[i].measure > f->regions[b->widest].measure ? i : b->widest;
    }
    const bool retire = flow_retirement_applies(b);
    bool retiring = retire; /* Until retirement finds overflow unavoidable. */
    for (;;)
    {
        bool unreached = false, escaped = false;
        litryn_result status = LITRYN_OK;
        b->lost = false;
        if (beside)
        {
            look(b, &summary->cursor);
        }
        if (retiring)
        {
            status = exact_search(b, first, last, start, summary, paragraph, true, false,
                                  &unreached, &escaped);
        }
        if (status == LITRYN_OK && unreached && b->pass < LITRYN_OPTIMIZER_PASS_ANY)
        {
            /* Retirement stops only lines that overflow, which these passes refuse. */
            status = litryn_optimizer_finish_segment(b, last, summary);
        }
        else if (status == LITRYN_OK && !escaped && (!retiring || unreached))
        {
            b->relaxed |= bounds && unreached;
            retiring = false;
            /* Protrusion in a flow, which flow retirement does not cover, glyph scaling or
             * letter spacing across unequal measures and a paragraph whose overflow retirement
             * found unavoidable are searched in the window of lines. Without a flow this is the
             * reference build, which searches a protruded paragraph in full: it defines what the
             * uniform route's width retirement must select. */
            status = exact_search(b, first, last, start, summary, paragraph, false,
                                  retire || (b->request->fitting && b->request->flow) ||
                                      scaled_unequal(b),
                                  &unreached, &escaped);
        }
        if (status != LITRYN_OK || !escaped)
        {
            b->relaxed = b->bounded = b->apart = false;
            b->seen = SIZE_MAX;
            return status;
        }
        b->report.interactive.looked_again += looks_short(b);
        b->report.interactive.kept_apart += b->lost;
        b->apart |= b->lost;
        b->relaxed = false;
    }
}

/* One fixed prefix and all legal next candidates. Every refinement runs on the
 * real candidate; only the chosen prefix survives. No future suffix is searched. */
litryn_result litryn_optimizer_line_segment(builder *b, size_t first, size_t last, size_t start,
                                            state *summary,
                                            litryn_paragraph_optimizer_paragraph *paragraph)
{
    litryn_optimizer_clear_states(b);
    state root = {.predecessor = SIZE_MAX,
                  .candidate = SIZE_MAX,
                  .score = summary->score,
                  .parts = summary->parts,
                  .overflow = summary->overflow,
                  .automatic = summary->automatic,
                  .discretionaries = summary->discretionaries,
                  .lines = summary->lines,
                  .cursor = summary->cursor,
                  .fitness = LITRYN_PARAGRAPH_DECENT};
    TRY(litryn_vector_append(&b->states, &root, 1));
    ++b->report.work.states;
    candidate *candidates = b->candidates.data;
    size_t next_candidate = first;
    size_t segment_start = start;
    while (next_candidate <= last)
    {
        size_t end = next_candidate;
        while (end < last && !candidates[end].mandatory)
        {
            ++end;
        }
        state previous = ((state *)b->states.data)[b->states.length - 1];
        if (previous.candidate != SIZE_MAX && candidates[previous.candidate].mandatory)
        {
            previous.fitness = LITRYN_PARAGRAPH_DECENT;
            previous.discretionary = false;
            previous.hyphens = 0;
            previous.prefix = NULL;
            segment_start = start;
        }
        state best = {0};
        bool found = false;
        litryn_result status = LITRYN_OK;
        for (size_t ci = next_candidate; ci <= end && status == LITRYN_OK; ++ci)
        {
            candidate *c = &candidates[ci];
            ++b->report.work.edges;
            b->report.line_start = start;
            b->report.boundary = c->line.consumed_boundary;
            const size_t segment_end = candidates[end].line.visible_end;
            if (litryn_optimizer_cap_barred(b, c, first, last) ||
                litryn_optimizer_first_barred(b, c, first == 0 && next_candidate == 0) ||
                litryn_optimizer_turn_barred(b, c) ||
                litryn_optimizer_hyphen_barred(b, c, &previous) ||
                (previous.prefix &&
                 litryn_compose_prefix_end(previous.prefix) > c->line.visible_end) ||
                (c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION &&
                 (c->line.word_start < segment_start || c->line.word_start > segment_end ||
                  c->line.word_length > segment_end - c->line.word_start)))
            {
                ++b->report.work.refused_edges;
                continue;
            }
            if (b->request->scoring.hyphenate_zone > 0)
            {
                bool zoned = false;
                status = zone_barred(b, ci, start, segment_start, &previous, &zoned);
                if (status != LITRYN_OK)
                {
                    break;
                }
                if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    litryn_compose_prefix_destroy(best.prefix);
                    return LITRYN_OK;
                }
                if (zoned)
                {
                    ++b->report.work.refused_edges;
                    continue;
                }
            }
            /* In a flow a line is measured through the index (flow_measure) where it can be,
             * as the paragraph search measures it: the same facts the exact line would give,
             * placed by certified vertical metrics. */
            evaluated e = {0};
            status =
                b->request->flow
                    ? flow_evaluate(b, c, start, segment_start, true, &previous, false, NULL, &e)
                    : litryn_optimizer_evaluate(b, c, start, previous.prefix, previous.lines, &e);
            if (status == LITRYN_OK && !e.usable)
            {
                ++b->report.work.refused_edges;
            }
            if (status == LITRYN_OK && e.usable)
            {
                state chosen = {.predecessor = b->states.length - 1,
                                .candidate = ci,
                                .score = previous.score,
                                .parts = previous.parts,
                                .overflow = previous.overflow,
                                .automatic = previous.automatic,
                                .discretionaries = previous.discretionaries,
                                .lines = previous.lines,
                                .fitness = previous.fitness,
                                .discretionary = previous.discretionary,
                                .hyphens = previous.hyphens,
                                .prefix = e.composed.prefix,
                                .record_count = e.count,
                                .cursor = b->request->flow ? e.cursor : previous.cursor,
                                .fast_records = e.fast,
                                .expansion_range = e.expansion_range,
                                .prepared = e.prepared,
                                .prepared_use = e.prepared_use};
                for (size_t k = 0; k < e.count && k < 2 && status == LITRYN_OK; ++k)
                {
                    status =
                        litryn_optimizer_score_line(b, c, &e.facts[k], &e.lines[k], &e.expansion[k],
                                                    &e.tracking[k], &chosen, k);
                    if (status == LITRYN_OK && b->request->flow)
                    {
                        chosen.records[k].flow = e.flow[k];
                    }
                }
                if (status == LITRYN_OK && (!found || litryn_optimizer_better(b, &chosen, &best)))
                {
                    litryn_compose_prefix_destroy(best.prefix);
                    best = chosen;
                    e.composed.prefix = NULL; /* Transfer precisely the winning prefix. */
                    found = true;
                }
            }
            litryn_compose_prefix_destroy(e.composed.prefix);
        }
        if (status == LITRYN_OK && found)
        {
            status = litryn_vector_append(&b->states, &best, 1);
        }
        if (status != LITRYN_OK)
        {
            litryn_compose_prefix_destroy(best.prefix);
            return status;
        }
        if (!found)
        {
            b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE;
            return LITRYN_OK;
        }
        ++b->report.work.states;
        if (b->states.length > b->report.work.peak_active_states)
        {
            b->report.work.peak_active_states = b->states.length;
        }
        if (b->states.length > paragraph->peak_active_states)
        {
            paragraph->peak_active_states = b->states.length;
        }
        candidates[best.candidate].first_state = b->states.length - 1;
        candidates[best.candidate].state_count = 1;
        next_candidate = best.candidate + 1;
        start = candidates[best.candidate].line.consumed_boundary;
    }
    return litryn_optimizer_finish_segment(b, last, summary);
}

litryn_result litryn_paragraph_optimizer_build(litryn_allocator allocator,
                                               const litryn_paragraph_optimizer_request *request,
                                               litryn_paragraph_optimizer_report *out)
{
    return litryn_optimizer_build_common(allocator, request, NULL, false,
                                         litryn_optimizer_exact_segment, out, NULL, 0, NULL);
}
