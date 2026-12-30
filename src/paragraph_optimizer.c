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

/* The measure of the paragraph's line `ordinal` in a region `measure` wide: a split paragraph's
 * lines have their lane's, a spanning one's its span's (span_measures) and one's set free that it
 * is set at, wherever they stand. */
static litryn_layout_unit line_measure(const builder *b, litryn_layout_unit measure, size_t ordinal)
{
    return b->split_lanes || b->span_measure || b->free_measure
               ? litryn_optimizer_line_measure(b, ordinal)
           : !b->request->flow->region_count
               ? b->request->max_inline_advance
               : litryn_optimizer_place_within(b, measure,
                                               litryn_optimizer_line_place_of(b, ordinal));
}

static litryn_layout_unit region_measure(const builder *b, size_t region, size_t ordinal)
{
    return line_measure(b, litryn_optimizer_measure_at(b, region), ordinal);
}

/* An automatic hyphen the paragraph's hyphenate zone bars (LANGUAGE §6): the line that ends at the
 * soft break before its word leaves the zone or less of its measure empty. Where the word begins
 * the line, or no such break or no usable line comes before it, the zone bars nothing. */
litryn_result litryn_optimizer_zone_barred(builder *b, size_t ci, size_t from,
                                           const state *previous, litryn_optimizer_line_fn *line,
                                           litryn_optimizer_bar *out)
{
    const size_t word = litryn_optimizer_candidate_at(b, ci)->line.word_start;
    for (size_t k = word > from ? ci : 0; k-- > 0;)
    {
        candidate *before = litryn_optimizer_candidate_at(b, k);
        if (before->line.consumed_boundary < word)
        {
            break;
        }
        if (before->line.consumed_boundary != word || before->mandatory ||
            before->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION ||
            before->line.end != LITRYN_LINEFLOW_SOFT_WRAP)
        {
            continue;
        }
        if (previous->prefix &&
            litryn_compose_prefix_end(previous->prefix) > before->line.visible_end)
        {
            return LITRYN_OK;
        }
        evaluated e = {0};
        out->measured = true;
        const litryn_result status = line(b, before, from, previous, &e);
        out->barred = status == LITRYN_OK &&
                      b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY && e.usable &&
                      e.count == 1 &&
                      e.lines[0].max_inline_advance - e.facts[0].effective_natural_advance <=
                          b->request->scoring.hyphenate_zone;
        litryn_compose_prefix_destroy(e.composed.prefix);
        return status;
    }
    return LITRYN_OK;
}

/* A candidate a drop cap bars (LANGUAGE §4): a break inside the cap, or a discretionary one in
 * its word, which would reshape the cap with the word. */
bool litryn_optimizer_cap_barred(builder *b, const candidate *c)
{
    if (b->cap_bar == SIZE_MAX)
    {
        /* The first plain break after the cap ends its word. */
        const candidate *at;
        size_t i = 0;
        do
        {
            at = litryn_optimizer_candidate_at(b, i++);
        } while (i < b->candidates->count &&
                 (at->line.consumed_boundary < b->cap_end || at->authored ||
                  at->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION));
        b->cap_bar = at->line.consumed_boundary;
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
static litryn_result flow_measure(builder *b, candidate *c, size_t start, bool indexed,
                                  const state *previous, litryn_layout_unit measure, evaluated *e)
{
    *e = (evaluated){0};
    /* A path's breaks are selected already, and its paragraph may have no search index. */
    if (indexed && b->fast && !litryn_optimizer_first_given(b, previous->lines) && !b->placing &&
        !b->free_measure)
    {
        b->search_measure = b->following_measure = measure;
        TRY(litryn_optimizer_fast_edge(b, c, start, previous->prefix, previous->lines, e));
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
        TRY(litryn_optimizer_evaluate_measure(b, c, start, previous->prefix, measure, measure,
                                              previous->lines, e));
        return litryn_optimizer_own_rest(b, c, e);
    }
    return litryn_optimizer_evaluate_measure(b, c, start, previous->prefix, measure, measure,
                                             previous->lines, e);
}

/* Text wrap (litryn_paragraph_flow.wraps) and shaped regions: the stretches a band
 * [top, top + height) of `region` leaves. Its room (the region's measure, or
 * a shaped region's stretches) less every block meeting the band, in the stretches at least a
 * quarter of the region's measure wide, left to right: at most four. WRAP_NONE: no block meets it
 * and the region is not shaped; WRAP_NEXT: a `jump-column` block meets it; WRAP_ROOM: `count`
 * stretches; WRAP_DOWN: none. A line with none, or none that holds it, goes down to `below`: where
 * the first of the blocks meeting it ends, or in a shaped region the next step below `top`, counted
 * from the region's top. */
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

/* The blocks of a region occupy one range in the list, sorted by region. */
static litryn_optimizer_range region_wraps(const litryn_paragraph_flow *f, size_t region)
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
    const size_t first = low;
    while (low < f->wrap_count && f->wraps[low].region == region)
    {
        ++low;
    }
    return (litryn_optimizer_range){.start = first, .end = low};
}

static bool obstructed(const litryn_paragraph_flow *f, size_t region)
{
    if (f->shaped && f->shaped[region])
    {
        return true;
    }
    const litryn_optimizer_range wraps = region_wraps(f, region);
    return wraps.start != wraps.end;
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
    /* The blocks meeting the band; a `column` one reaches to its region's end. */
    const litryn_optimizer_range wraps = region_wraps(f, region);
    bool met = false, column = false;
    for (size_t i = wraps.start; i < wraps.end; ++i)
    {
        const litryn_paragraph_wrap *w = &f->wraps[i];
        if ((top >= w->bottom && !w->column) || band <= w->top - top)
        {
            continue;
        }
        out->below = !met || w->bottom < out->below ? w->bottom : out->below;
        met = true;
        column |= w->column;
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
                for (size_t i = wraps.start; i < wraps.end; ++i)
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
            for (size_t i = wraps.start; i < wraps.end; ++i)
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

/* Whether two regions of one height leave their lines the same: they have one measure, outline and
 * blocks. */
static bool rooms_alike(const litryn_paragraph_flow *f, size_t x, size_t y)
{
    const litryn_optimizer_range a = region_wraps(f, x);
    const litryn_optimizer_range z = region_wraps(f, y);
    bool same =
        a.end - a.start == z.end - z.start &&
        litryn_paragraph_flow_region(f, x).measure == litryn_paragraph_flow_region(f, y).measure &&
        (!f->shaped || f->shaped[x] == f->shaped[y]);
    for (size_t i = 0; same && i < a.end - a.start; ++i)
    {
        const litryn_paragraph_wrap *v = &f->wraps[a.start + i];
        const litryn_paragraph_wrap *w = &f->wraps[z.start + i];
        same = v->top == w->top && v->bottom == w->bottom && v->left == w->left &&
               v->right == w->right && v->column == w->column;
    }
    return same;
}

bool litryn_optimizer_later_roomier(builder *b, size_t region)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (litryn_optimizer_later_holds(b, region, litryn_paragraph_flow_region(f, region).extent + 1))
    {
        return true;
    }
    if (!obstructed(f, region))
    {
        return false; /* It leaves its lines all there is. */
    }
    litryn_optimizer_rooms *alike = &b->alike;
    if (region < alike->from || region >= alike->to)
    {
        size_t to = region + 1;
        while (to < f->region_count && rooms_alike(f, region, to))
        {
            ++to;
        }
        *alike = (litryn_optimizer_rooms){.from = region, .to = to};
    }
    litryn_optimizer_reached(b, alike->to);
    return alike->to < f->region_count;
}

/* Whether a line `height` high finds a stretch anywhere in `region`; one higher than the region, at
 * its top. */
static litryn_result region_open(const builder *b, size_t region, litryn_layout_unit height,
                                 bool *open)
{
    const litryn_layout_unit extent = litryn_paragraph_flow_region(b->request->flow, region).extent;
    wrap_band band = {0};
    do
    {
        TRY(band_room(b, region, band.below, height, &band));
        *open = band.kind == WRAP_NONE || band.kind == WRAP_ROOM;
    } while (band.kind == WRAP_DOWN && height <= extent - band.below);
    return LITRYN_OK;
}

/* Whether no region from `region` on leaves a line `height` high a stretch anywhere, as where an
 * object that text goes around covers every page's column: the line is set as if nothing stood
 * there. A lower line finds one where a higher one does. */
static litryn_result covered(builder *b, size_t region, litryn_layout_unit height, bool *out)
{
    const size_t count = b->request->flow->region_count;
    litryn_optimizer_rooms *shut = &b->shut;
    if (region < shut->from || region > shut->to ||
        (shut->to == count ? height < shut->height : height > shut->height))
    {
        size_t to = region;
        for (bool open = false; to < count && !open; to += !open)
        {
            TRY(region_open(b, to, height, &open));
        }
        *shut = (litryn_optimizer_rooms){.from = region, .to = to, .height = height};
    }
    litryn_optimizer_reached(b, shut->to);
    *out = shut->to == count;
    return LITRYN_OK;
}

/* The band's stretches as the paragraph being set asks them: set free, it meets nothing. */
static litryn_result wrap_room(builder *b, size_t region, litryn_layout_unit top,
                               litryn_layout_unit height, wrap_band *out)
{
    *out = (wrap_band){.kind = WRAP_NONE, .below = top};
    if (b->free_measure)
    {
        return LITRYN_OK;
    }
    TRY(band_room(b, region, top, height, out));
    bool over = false;
    if (out->kind == WRAP_DOWN || out->kind == WRAP_NEXT)
    {
        TRY(covered(b, region, height > 0 ? height : 1, &over));
    }
    *out = over ? (wrap_band){.kind = WRAP_NONE, .below = top} : *out;
    return LITRYN_OK;
}

bool litryn_optimizer_line_over(const builder *b, const litryn_paragraph_flow_line *line)
{
    const litryn_layout_unit height = line->above + line->below;
    wrap_band band;
    return height && !line->left && !line->right &&
           band_room(b, line->region, line->block_start, height, &band) == LITRYN_OK &&
           (band.kind == WRAP_DOWN || band.kind == WRAP_NEXT);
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
    const litryn_optimizer_range wraps = region_wraps(f, region);
    for (size_t i = wraps.start; i < wraps.end; ++i)
    {
        const litryn_paragraph_wrap *w = &f->wraps[i];
        top = (w->bottom > from || w->column) && w->top < top ? w->top : top;
    }
    return top;
}

bool litryn_optimizer_line_free(const builder *b, size_t region, litryn_layout_unit top,
                                litryn_layout_unit height)
{
    /* One across columns has its span's measure past the last region too, and no object is beside
     * it. */
    if (b->uniform_flow || (b->span_measure && !b->unbroken))
    {
        return true;
    }
    const litryn_layout_unit measure = litryn_optimizer_measure_at(b, region);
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

/* Where a line of vertical `v`, composed at `measure`, its paragraph's line `ordinal`, stands from
 * `cursor`: at `top` (its grid place) in the first stretch of its band that holds it, opening a row
 * when the band has another after it; or, a row being open, in the first of the row's next
 * stretches that does, at its baseline, when the line's extents are within the row's (the row's
 * band, so its stretches, being the opening line's). One holds it that is at least `least` wide
 * less the line's indents; INT64_MIN: whichever is first. WHERE_PLACE: at *top in stretch *seat of
 * *count, [*left, *right) (*measure its width less the indents, at least one unit; both zero for
 * the whole region's), `row` in the open row; WHERE_ASK: compose it at *measure first; WHERE_NEXT:
 * as band_room; WHERE_DOWN: on to *below; WHERE_CLOSE: the row has no place for it, which then
 * goes on below the row. `narrow`: a stretch did not hold it. */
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
    bool row, narrow;
} wrap_where;

static litryn_result where_line(builder *b, const litryn_optimizer_cursor *cursor, size_t ordinal,
                                litryn_layout_unit top, litryn_paragraph_vertical v,
                                litryn_layout_unit measure, litryn_layout_unit least,
                                wrap_where *out)
{
    const bool row = cursor->row_next != 0;
    *out = (wrap_where){
        .action = row ? WHERE_CLOSE : WHERE_PLACE, .top = top, .measure = measure, .row = row};
    if (row ? v.above > cursor->row_above || v.below > cursor->row_below : !v.above && !v.below)
    {
        /* A line of no extent (a margin note's or an object's with a wrap, hanging with nothing
         * set in it) meets no wrap: it shares the next line's place. */
        return LITRYN_OK;
    }
    wrap_band band;
    TRY(row ? wrap_room(b, cursor->region, cursor->row_top, cursor->row_above + cursor->row_below,
                        &band)
            : wrap_room(b, cursor->region, top, v.above + v.below, &band));
    out->below = band.below;
    if (band.kind != WRAP_ROOM)
    {
        out->action = row || band.kind == WRAP_NONE ? out->action
                      : band.kind == WRAP_NEXT      ? WHERE_NEXT
                                                    : WHERE_DOWN;
        return LITRYN_OK;
    }
    const litryn_layout_unit full =
        litryn_paragraph_flow_region(b->request->flow, cursor->region).measure;
    const litryn_layout_unit indents = full - region_measure(b, cursor->region, ordinal);
    litryn_layout_unit width = 0;
    size_t seat = cursor->row_next;
    for (; seat < band.count; ++seat)
    {
        width = band.stretches[2 * seat + 1] - band.stretches[2 * seat];
        if (width - indents >= least)
        {
            break;
        }
    }
    out->narrow = seat != cursor->row_next;
    if (seat == band.count)
    {
        out->action = row ? WHERE_CLOSE : WHERE_DOWN;
        return LITRYN_OK;
    }
    if (width != full)
    {
        out->left = band.stretches[2 * seat];
        out->right = band.stretches[2 * seat + 1];
    }
    out->top = row ? cursor->row_top + cursor->row_above - v.above : top;
    out->seat = seat;
    out->count = band.count;
    out->measure = width > indents ? width - indents : 1;
    out->action = out->measure != measure ? WHERE_ASK : WHERE_PLACE;
    return LITRYN_OK;
}

/* Below a row, or in its region's next one. */
static void close_row(litryn_optimizer_cursor *cursor)
{
    cursor->row_next = 0;
    cursor->row_top = cursor->row_above = cursor->row_below = 0;
}

/* A line placed where where_line put it: a row's first line advances the cursor (opening the row
 * when its band has another stretch after it), a later one stands at the row's baseline. */
static litryn_result place_line(builder *b, litryn_optimizer_cursor *cursor,
                                const wrap_where *where, litryn_paragraph_vertical v,
                                litryn_paragraph_flow_line *line)
{
    const size_t next = where->seat + 1 < where->count ? where->seat + 1 : 0;
    if (where->row)
    {
        *line = (litryn_paragraph_flow_line){.region = cursor->region,
                                             .block_start = where->top,
                                             .above = v.above,
                                             .below = v.below,
                                             .ascent = v.ascent,
                                             .leading = v.leading,
                                             .left = where->left,
                                             .right = where->right};
        cursor->row_next = next;
        if (!next)
        {
            close_row(cursor);
        }
        return LITRYN_OK;
    }
    cursor->used = where->top;
    TRY(advance_line(cursor, v, line));
    line->left = where->left;
    line->right = where->right;
    cursor->row_next = next;
    cursor->row_top = next ? where->top : 0;
    cursor->row_above = next ? v.above : 0;
    cursor->row_below = next ? v.below : 0;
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

/* The paragraph's path (builder.path) while its lines are placed: where its next line starts, and
 * the byte past the last mandatory break before it; and, where the runs of kept lines
 * (builder.found) tell of every line of it (`told`), the run the next one is in and that run's
 * first line. The lines before line `asked` stand as their plans have them where they are before
 * line `held`. */
typedef struct path_walk
{
    const litryn_typesetting_paragraph *text;
    size_t paragraph, start, segment;
    size_t run, first, asked, held;
    bool told;
} path_walk;

/* Whether a line that ends at candidate `c` leaves the next nothing of a word: neither side of its
 * break is shaped otherwise for it. */
static bool breaks_whole(const candidate *c)
{
    return c->mandatory ||
           (!c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY && !c->unsafe);
}

/* What line k of run `run` is known to leave of the word it breaks. */
static litryn_compose_prefix *rest_of(const litryn_optimizer_found *run, size_t k)
{
    return run->rested && k + 1 == run->count ? run->rest : NULL;
}

/* The path's line `line` is the next to be placed. The lines of kept runs that follow one another
 * all stand, unless what the last of them leaves of a word it breaks is not known: then those up
 * to the last that leaves nothing, and the ones after it are composed from there. */
static litryn_result path_at(const builder *b, path_walk *w, size_t line)
{
    const litryn_optimizer_found *runs = b->found.data;
    while (w->told && line - w->first >= runs[w->run].count)
    {
        w->first += runs[w->run++].count;
    }
    if (!w->told || line < w->asked)
    {
        return LITRYN_OK;
    }
    const litryn_line_plan_line *lines = b->path.data;
    size_t run = w->run;
    w->asked = w->first + runs[run].count;
    while (w->asked < b->path.length && runs[run].kept && runs[run + 1].kept)
    {
        w->asked += runs[++run].count;
    }
    w->held = runs[run].kept ? w->asked : line;
    while (w->held > line && !(w->held == w->asked && runs[run].rested))
    {
        candidate c;
        TRY(litryn_optimizer_path_end(b, w->text, &lines[w->held - 1], w->segment, &c));
        if (breaks_whole(&c))
        {
            break;
        }
        --w->held;
    }
    return LITRYN_OK;
}

/* The path's line `line`, which ends at `c` and is held, as an edge kept past its composition:
 * every value its plan's line was set with. */
static litryn_result kept_edge(const builder *b, const path_walk *w, size_t line,
                               const candidate *c, evaluated *out)
{
    const litryn_optimizer_found *run = (const litryn_optimizer_found *)b->found.data + w->run;
    const litryn_optimizer_plan_line *held = &run->kept[line - w->first];
    const litryn_paragraph_optimizer_line *l = &held->value;
    *out = (evaluated){.count = 1,
                       .usable = true,
                       .hang = -1,
                       .vertical_kept = true,
                       .certified_vertical = {.above = l->flow.above,
                                              .below = l->flow.below,
                                              .ascent = l->flow.ascent,
                                              .leading = l->flow.leading}};
    out->facts[0] =
        (litryn_justification_line){.natural_advance = l->natural_advance,
                                    .effective_natural_advance = l->effective_natural_advance,
                                    .target_advance = l->fitting_target,
                                    .total_stretch = l->stretch,
                                    .total_shrink = l->shrink,
                                    .optically_fitted = l->optically_fitted,
                                    .optical_justify = l->optical_justify,
                                    .optical_left = l->optical_left,
                                    .optical_right = l->optical_right};
    out->lines[0] = (litryn_line_compose_line){.paragraph = c->line.paragraph,
                                               .logical_start = w->start,
                                               .logical_length = c->line.visible_end - w->start,
                                               .consumed_boundary = c->line.consumed_boundary,
                                               .end = c->line.end,
                                               .display_length = !l->empty,
                                               .natural_advance = l->natural_advance,
                                               .max_inline_advance = l->selected.measure};
    out->expansion[0] = (litryn_paragraph_expansion_line){.stretch = held->expansion.stretch,
                                                          .shrink = held->expansion.shrink};
    out->tracking[0] = (litryn_paragraph_tracking_line){.stretch = held->tracking.stretch,
                                                        .shrink = held->tracking.shrink};
    out->composed.prefix = rest_of(run, line - w->first);
    return litryn_compose_prefix_retain(out->composed.prefix);
}

/* Whether the path's line `line`, composed as `edge`, leaves the next what its run says. */
static litryn_result rest_proved(const builder *b, const path_walk *w, size_t line,
                                 const evaluated *edge)
{
    const litryn_optimizer_found *run = (const litryn_optimizer_found *)b->found.data + w->run;
    return !run->rested || line + 1 - w->first != run->count || !edge->usable || edge->count != 1 ||
                   litryn_compose_prefix_equal(run->rest, edge->composed.prefix)
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* A line being tried: its number in its paragraph, whether it is its last, and its bytes. `alone`:
 * where no line of the text stands above it in its region, what it takes of one from its top, with
 * nothing beside it; else negative. */
typedef struct line_try
{
    size_t paragraph, ordinal, start, end;
    bool last;
    litryn_layout_unit alone;
} line_try;

/* A line's consumed interval owns the marks whose notes compete for the space
 * below it. A carry may keep them waiting. The last line of a paragraph shorter than its drop cap
 * takes the cap's last lines too.
 * Check and advance the same cursor for a fresh edge and a held line. */
static litryn_result try_line(builder *b, litryn_optimizer_cursor *cursor, const wrap_where *where,
                              litryn_paragraph_vertical v, const line_try *t,
                              litryn_paragraph_flow_line *line, bool *placed)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_note_claim claim;
    litryn_layout_unit rest = 0;
    TRY(t->last ? litryn_optimizer_cap_rest(f, t->paragraph, t->ordinal + 1, &rest) : LITRYN_OK);
    /* Checked with the metrics. A row's later line stands within the row, and its notes below the
     * row's foot, where the cursor is. */
    const litryn_layout_unit height = where->row ? cursor->used - where->top : v.above + v.below;
    if (rest > INT64_MAX - height)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_note_text text = {.start = t->start,
                                   .end = t->end,
                                   .paragraph = t->paragraph,
                                   .before = t->ordinal,
                                   .lines = t->ordinal + 1,
                                   .last = t->last};
    if (t->alone > INT64_MAX - rest)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_optimizer_note_fits(b, cursor, &text, where->top, height + rest,
                                   t->alone < 0 ? t->alone : t->alone + rest, &claim, placed));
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
    litryn_optimizer_note_place(b, cursor, &text, &claim);
    if (claim.over)
    {
        close_row(cursor); /* The region is full beside it too. */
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
        litryn_optimizer_line_skip(b, paragraph, ordinal, &at);
        if (region_measure(b, at.region, ordinal) != measure)
        {
            return LITRYN_OK;
        }
        const bool opens = at.used <= litryn_optimizer_line_top(b, paragraph, ordinal, at.region);
        litryn_layout_unit top = at.used;
        TRY(litryn_optimizer_grid_top(b, paragraph, ordinal, at.region, at.used, v, &top));
        TRY(where_line(b, &at, ordinal, top, v, measure, 1, &where));
        if (where.action != WHERE_PLACE || where.count > 1)
        {
            return LITRYN_OK;
        }
        const line_try t = {.paragraph = paragraph,
                            .ordinal = ordinal,
                            .start = plan->logical_start,
                            .end = plan->consumed_boundary,
                            .last = last,
                            .alone = opens ? top + v.above + v.below : -1};
        TRY(try_line(b, &at, &where, v, &t, line, placed));
        if (*placed)
        {
            break;
        }
        litryn_optimizer_line_on(b, paragraph, ordinal, &at);
    }
    *cursor = at;
    return LITRYN_OK;
}

/* A line's place being sought, from a cursor on. */
typedef struct line_seek
{
    litryn_optimizer_cursor cursor;
    /* Beside a wrap, the measure its stretch gives (zero: the region's), and how often one place
     * asked for another: its height being the same at every measure, each time for a stretch
     * further left, since the least it needs only falls. */
    litryn_layout_unit wrapped;
    unsigned asked;
    /* The region it would be the first line of, below its wraps or not. */
    size_t opened;
    /* There, the first place with a stretch, but none that holds it, and whether it is back at it:
     * where nothing further down that region holds it either, it is set there all the same. */
    litryn_optimizer_cursor narrow;
    bool passed, yields;
} line_seek;

/* The line has left its region, or found no place in it: back to the first one it passed by, or on
 * from the next region's top. */
static void seek_left(line_seek *s)
{
    s->wrapped = 0;
    s->asked = 0;
    s->yields = s->passed && !s->yields;
    s->passed = s->yields;
    s->cursor = s->yields ? s->narrow : s->cursor;
}

/* The measure the line is composed at where it is sought next. */
static litryn_layout_unit seek_measure(builder *b, line_seek *s, size_t paragraph, size_t ordinal)
{
    /* A row's next stretch is tried before a full region is passed: the row is in it. */
    if (!s->cursor.row_next)
    {
        const size_t region = s->cursor.region;
        litryn_optimizer_line_skip(b, paragraph, ordinal, &s->cursor);
        if (s->cursor.region != region)
        {
            seek_left(s);
        }
    }
    s->opened = s->cursor.used > litryn_optimizer_line_top(b, paragraph, ordinal, s->cursor.region)
                    ? s->opened
                    : s->cursor.region;
    return s->wrapped ? s->wrapped : region_measure(b, s->cursor.region, ordinal);
}

/* The line of vertical `v`, composed at `measure`: placed, to be sought again from where the cursor
 * is now, or (SOUGHT_LEAST) once it is known how wide a line from its start is at the least: a
 * stretch that holds none of them is no room for it. One as wide as its region holds what the
 * region does. */
enum
{
    SOUGHT_PLACED,
    SOUGHT_AGAIN,
    SOUGHT_LEAST
};

static litryn_result seek(builder *b, line_seek *s, line_try t, litryn_paragraph_vertical v,
                          litryn_layout_unit measure, const litryn_optimizer_least *least,
                          litryn_paragraph_flow_line *line, int *out)
{
    litryn_optimizer_cursor *cursor = &s->cursor;
    *out = SOUGHT_AGAIN;
    /* On the baseline grid, the line starts where its baseline meets a grid line. */
    litryn_layout_unit top = cursor->used;
    if (!cursor->row_next)
    {
        TRY(litryn_optimizer_grid_top(b, t.paragraph, t.ordinal, cursor->region, cursor->used, v,
                                      &top));
    }
    const litryn_layout_unit most = region_measure(b, cursor->region, t.ordinal);
    wrap_where where;
    TRY(where_line(b, cursor, t.ordinal, top, v, measure,
                   s->yields               ? INT64_MIN
                   : least->measure < most ? least->measure
                                           : most,
                   &where));
    if (where.narrow && !least->whole)
    {
        *out = SOUGHT_LEAST;
        return LITRYN_OK;
    }
    t.alone = -1;
    if (s->opened == cursor->region)
    {
        litryn_layout_unit own = 0;
        TRY(litryn_optimizer_grid_top(
            b, t.paragraph, t.ordinal, cursor->region,
            litryn_optimizer_line_top(b, t.paragraph, t.ordinal, cursor->region), v, &own));
        t.alone = own + v.above + v.below;
    }
    if (where.narrow && t.alone >= 0 && !s->passed)
    {
        s->narrow = *cursor;
        s->passed = true;
    }
    if (where.action == WHERE_ASK)
    {
        s->wrapped = where.measure;
        /* Past that, its height followed its measure. */
        return ++s->asked > LITRYN_PARAGRAPH_STRETCHES ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    if (where.action == WHERE_PLACE)
    {
        bool placed;
        TRY(try_line(b, cursor, &where, v, &t, line, &placed));
        if (placed)
        {
            *out = SOUGHT_PLACED;
            return LITRYN_OK;
        }
    }
    if (where.row)
    {
        close_row(cursor); /* Its row has no place for it: on below the row. */
    }
    else if (where.action == WHERE_DOWN)
    {
        wrap_down(b, cursor, where.below);
    }
    else
    {
        litryn_optimizer_line_on(b, t.paragraph, t.ordinal, cursor);
        seek_left(s);
        return LITRYN_OK;
    }
    s->wrapped = 0;
    s->asked = 0;
    return LITRYN_OK;
}

/* All there is to know of the lines that can begin at `start`, where `previous` ends: those ending
 * in its first word, at that word's end and at the next one's, each composed as an edge at
 * `measure` is. A longer one holds both words and more. The evaluator's last composition is
 * replaced. */
static litryn_result least_whole(builder *b, const candidate *c, size_t start, bool indexed,
                                 const state *previous, litryn_layout_unit measure,
                                 litryn_optimizer_least *least)
{
    size_t first = (size_t)(c - (const candidate *)b->candidates->values.data);
    while (first && litryn_optimizer_candidate_at(b, first - 1)->line.consumed_boundary > start)
    {
        --first;
    }
    bool ended = false; /* No line holds a mandatory break. */
    for (size_t i = first, words = 0; i < b->candidates->count && !ended && words < 2; ++i)
    {
        candidate *to = litryn_optimizer_candidate_at(b, i);
        ended = to->mandatory;
        const bool automatic = to->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
        if (automatic && to->line.word_start > start)
        {
            continue; /* In a later word. */
        }
        litryn_optimizer_bar bar;
        TRY(litryn_optimizer_break(b, i, start, previous, NULL, &bar));
        if (bar.barred)
        {
            continue;
        }
        evaluated e;
        TRY(flow_measure(b, to, start, indexed, previous, measure, &e));
        litryn_layout_unit own = 0;
        const litryn_result status =
            e.usable ? litryn_optimizer_line_least(b, &e, 0, &own) : LITRYN_OK;
        litryn_compose_prefix_destroy(e.composed.prefix);
        TRY(status);
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        least->measure = own && own < least->measure ? own : least->measure;
        words += !automatic && !to->authored;
    }
    least->whole = true;
    return LITRYN_OK;
}

static litryn_result flow_evaluate(builder *b, candidate *c, size_t start, bool indexed,
                                   const state *previous, bool reuse_inline, inline_kept *kept,
                                   litryn_optimizer_least *least, evaluated *out)
{
    const litryn_paragraph_flow *f = b->request->flow;
    evaluated e = *out;
    litryn_result status = LITRYN_OK;
    litryn_paragraph_vertical base = {0};
    litryn_paragraph_flow_line first = {0};
    line_seek s = {.cursor = previous->cursor, .opened = SIZE_MAX};
    litryn_optimizer_cut_cursor(b, c->line.paragraph, previous->lines, &s.cursor);
    /* A single line's inline result depends on its measure and prefix, not
     * its physical cursor or predecessor line count. Re-run vertical policy
     * at each cursor; a move to another measure still requires real inline
     * evaluation. Display-only continuation pairs retain the exact route. */
    bool composed = reuse_inline && e.usable && e.count == 1;
    for (int sought = SOUGHT_AGAIN; sought != SOUGHT_PLACED;)
    {
        const litryn_layout_unit measure = seek_measure(b, &s, c->line.paragraph, previous->lines);
        if (!composed || e.lines[0].max_inline_advance != measure)
        {
            litryn_compose_prefix_destroy(e.composed.prefix);
            e = (evaluated){0};
            const evaluated *found = inline_kept_find(kept, measure);
            if (found)
            {
                status = litryn_compose_prefix_retain(found->composed.prefix);
                e = status == LITRYN_OK ? *found : e;
            }
            else
            {
                status = flow_measure(b, c, start, indexed, previous, measure, &e);
                status = status == LITRYN_OK ? inline_kept_add(f, kept, &e) : status;
            }
            composed = true;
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
        litryn_layout_unit own = 0;
        status = status == LITRYN_OK ? litryn_optimizer_line_least(b, &e, 0, &own) : status;
        if (status != LITRYN_OK)
        {
            break;
        }
        least->measure = least->measure && least->measure < own ? least->measure : own;
        const line_try t = {.paragraph = c->line.paragraph,
                            .ordinal = previous->lines,
                            .start = e.lines[0].logical_start,
                            .end = e.lines[0].consumed_boundary,
                            .last = c->last && e.count == 1};
        status = seek(b, &s, t, base, measure, least, &first, &sought);
        if (status == LITRYN_OK && sought == SOUGHT_LEAST)
        {
            status = least_whole(b, c, start, indexed, previous, measure, least);
            composed = false;
            if (status == LITRYN_OK && b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                e.usable = false;
            }
        }
        if (status != LITRYN_OK || !e.usable)
        {
            break;
        }
    }
    if (status == LITRYN_OK && e.usable && e.count == 2)
    {
        const litryn_layout_unit measure = e.lines[0].max_inline_advance;
        s = (line_seek){.cursor = s.cursor, .opened = SIZE_MAX};
        litryn_optimizer_cut_cursor(b, c->line.paragraph, previous->lines + 1, &s.cursor);
        for (int sought = SOUGHT_AGAIN; sought != SOUGHT_PLACED;)
        {
            const litryn_layout_unit following =
                seek_measure(b, &s, c->line.paragraph, previous->lines + 1);
            if (following != e.lines[1].max_inline_advance)
            {
                litryn_compose_prefix_destroy(e.composed.prefix);
                e = (evaluated){0};
                status = litryn_optimizer_evaluate_measure(b, c, start, previous->prefix, measure,
                                                           following, previous->lines, &e);
                litryn_paragraph_vertical check = {0};
                status = status != LITRYN_OK         ? status
                         : !e.usable || e.count != 2 ? LITRYN_ERROR_INVALID_ARGUMENT
                                                     : vertical(f, &e, 0, &check);
                if (status == LITRYN_OK && (check.above != base.above || check.below != base.below))
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            /* Nothing else can stand in it: it is the paragraph's last. */
            litryn_optimizer_least last = {.whole = true};
            litryn_paragraph_vertical extra = {0};
            status = status == LITRYN_OK ? vertical(f, &e, 1, &extra) : status;
            status =
                status == LITRYN_OK ? litryn_optimizer_line_least(b, &e, 1, &last.measure) : status;
            const line_try t = {.paragraph = c->line.paragraph,
                                .ordinal = previous->lines + 1,
                                .start = e.lines[1].logical_start,
                                .end = e.lines[1].consumed_boundary,
                                .last = c->last};
            status = status == LITRYN_OK
                         ? seek(b, &s, t, extra, following, &last, &e.flow[1], &sought)
                         : status;
            if (status != LITRYN_OK)
            {
                break;
            }
        }
    }
    if (status != LITRYN_OK)
    {
        litryn_compose_prefix_destroy(e.composed.prefix);
        return status;
    }
    if (e.usable)
    {
        e.flow[0] = first;
        e.cursor = s.cursor;
    }
    *out = e;
    return LITRYN_OK;
}

/* An edge as the exact search measures it, `least` what is known of the lines from its start. */
static litryn_result exact_edge(builder *b, candidate *c, size_t from, const state *previous,
                                litryn_optimizer_least *least, evaluated *e)
{
    return b->request->flow
               ? flow_evaluate(b, c, from, true, previous, false, NULL, least, e)
               : litryn_optimizer_evaluate(b, c, from, previous->prefix, previous->lines, e);
}

/* A line as the exact search measures it (litryn_optimizer_line_fn). */
static litryn_result exact_line(builder *b, candidate *c, size_t from, const state *previous,
                                evaluated *e)
{
    return exact_edge(b, c, from, previous, &(litryn_optimizer_least){0}, e);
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
static litryn_result flow_retirement_applies(const builder *b, size_t paragraph, bool *applies)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    *applies = false;
    if (!q->flow || b->options.complete_traversal || q->expansion_policy || q->tracking_policy ||
        q->fitting)
    {
        return LITRYN_OK;
    }
    /* Beside a text wrap and in a shaped frame too: every line of one height has one band from its
     * start, so one interval, which a longer line only overflows further. Lines of other heights
     * (inline objects, a footnote's mark) may fall elsewhere, in a wrap's stretch or a shape's room
     * at most as wide as the widest region (flow_widest). Without this bound every start stays open
     * to the paragraph's end and each pair of its breaks is composed. */
    return litryn_optimizer_fast_widening(b, paragraph, applies);
}

/* The widest measure a line `ordinal` of the paragraph has in any region of the flow, beside a
 * wrap, in a shape or in neither: a line of another height than one that overflowed may fall
 * anywhere past it. */
static litryn_layout_unit flow_widest(const builder *b, size_t ordinal)
{
    return line_measure(b, b->widest, ordinal);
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

static bool flow_retirement_point(const candidate *c)
{
    return !c->mandatory && !c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
           c->line.end == LITRYN_LINEFLOW_SOFT_WRAP && !c->unsafe;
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
        if (litryn_paragraph_flow_region(f, alike - 1).measure != measure ||
            obstructed(f, alike - 1))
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
    if (b->seen == SIZE_MAX || b->relaxed || b->reached <= b->seen || !b->request->flow)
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
    for (size_t k = 0; k < edge->count && k < LITRYN_OPTIMIZER_EDGE_LINES; ++k)
    {
        const litryn_paragraph_flow_line *l = &edge->flow[k];
        const litryn_paragraph_vertical v = {
            .above = l->above, .below = l->below, .ascent = l->ascent};
        const litryn_layout_unit height = v.above + v.below; /* Checked where it was placed. */
        for (; at->region < f->region_count;
             *at = (litryn_paragraph_depth){
                 at->region + 1,
                 litryn_optimizer_line_top(b, paragraph, ordinal + k, at->region + 1)})
        {
            const bool opens =
                at->end <= litryn_optimizer_line_top(b, paragraph, ordinal + k, at->region);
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
            if (opens && b->owed)
            {
                b->lost = true; /* Only the footnotes themselves would tell. */
                return LITRYN_OK;
            }
            if (opens && at->region != from->region && height > room - top &&
                !litryn_optimizer_later_holds(b, at->region, top + height))
            {
                at->end = room; /* It stands past the region's end, which it fills. */
                break;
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
    const candidate *terminal = litryn_optimizer_candidate_at(b, last);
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
    const size_t pi = b->candidates->paragraph;
    /* Lines of one height fall at one place, whatever they hold but footnotes, whose claims move
     * them on. */
    const litryn_paragraph_flow *flow = b->request->flow;
    const bool one_height =
        retire && litryn_optimizer_fast_uniform_vertical(b, pi) &&
        litryn_optimizer_note_lower_bound(b, start) ==
            litryn_optimizer_note_lower_bound(
                b, litryn_optimizer_candidate_at(b, last)->line.consumed_boundary);
    /* The lines beside a drop cap: one of them that is the paragraph's last takes the rest of the
     * cap's too. */
    const size_t beside_cap = flow ? litryn_paragraph_flow_cap_at(flow, pi).lines : 0;
    inline_kept kept = {0};
    /* The complete search, the reference, composes each pair at each measure afresh. */
    inline_kept *keep = b->options.complete_traversal ? NULL : &kept;
    /* Only open starts are searched (builder.starts). With `line_window`, a start closes once the
     * latest reached break's best state is more than the window of lines past its own
     * (PARAGRAPH_OPTIMIZATION "Window of lines"). Where states keep their placements apart, a break
     * keeps those near its best state's line count. */
    const bool placements = !b->relaxed && (b->request->line_measure_count || b->request->flow);
    size_t reached = root.lines;
    litryn_vector_clear(&b->starts);
    for (size_t ci = first; ci <= last; ++ci)
    {
        if (ci > first && litryn_optimizer_candidate_at(b, ci - 1)->mandatory)
        {
            litryn_vector_clear(&b->starts); /* No line crosses a mandatory break. */
        }
        candidate *c = litryn_optimizer_candidate_at(b, ci);
        c->first_state = b->states.length;
        c->state_count = 0;
        if (ci == first || litryn_optimizer_candidate_at(b, ci - 1)->state_count)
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
        const size_t open_count = b->starts.length;
        size_t still_open = 0;
        for (size_t o = 0; o < open_count; ++o)
        {
            const size_t from = open[o];
            const bool begins = from == first; /* Its lines begin the text, from the root. */
            const candidate *opens = begins ? NULL : litryn_optimizer_candidate_at(b, from - 1);
            if (line_window &&
                !litryn_optimizer_line_window_open(begins ? root.lines : opens->best_lines, reached,
                                                   LITRYN_OPTIMIZER_LINE_WINDOW))
            {
                ++b->report.interactive.line_window_closed_starts;
                continue;
            }
            size_t begin = begins ? 0 : opens->first_state;
            size_t count = begins ? 1 : opens->state_count;
            size_t byte = begins ? start : opens->line.consumed_boundary;
            evaluated edge = {0};
            inline_kept_clear(&kept);
            const litryn_compose_prefix *cached = NULL;
            size_t cached_line = SIZE_MAX;
            size_t cached_hyphens = 0;
            litryn_optimizer_cursor cached_cursor = {0};
            bool have = false;
            for (size_t j = begin; j < begin + count; ++j)
            {
                if (retire && ((const state *)b->states.data)[j].retired)
                {
                    continue;
                }
                const state previous =
                    litryn_optimizer_line_from(b, &((const state *)b->states.data)[j]);
                b->report.line_start = byte;
                b->report.boundary = c->line.consumed_boundary;
                ++b->report.work.edges;
                litryn_optimizer_bar bar;
                const litryn_result asked =
                    litryn_optimizer_break(b, ci, byte, &previous, exact_line, &bar);
                if (asked != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    inline_kept_clear(&kept);
                    return asked;
                }
                /* flow_evaluate reads the kept edge's composition again at another cursor. */
                have = have && !bar.measured;
                if (bar.barred)
                {
                    ++b->report.work.refused_edges;
                    continue;
                }
                if (!have || !litryn_compose_prefix_equal(cached, previous.prefix) ||
                    ((b->request->line_measure_count || b->request->flow) &&
                     cached_line != previous.lines) ||
                    (b->request->flow &&
                     (cached_hyphens != previous.hyphens || /* They bar parts of the first word. */
                      !litryn_optimizer_same_cursor(&cached_cursor, &previous.cursor))))
                {
                    const bool reuse_inline = b->interactive && have &&
                                              litryn_compose_prefix_equal(cached, previous.prefix);
                    if (!reuse_inline)
                    {
                        inline_kept_clear(&kept);
                    }
                    litryn_result status;
                    if (b->request->flow)
                    {
                        status = flow_evaluate(b, c, byte, true, &previous, reuse_inline, keep,
                                               &((state *)b->states.data)[j].least, &edge);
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
                    cached_hyphens = previous.hyphens;
                    cached_cursor = previous.cursor;
                }
                if (!edge.usable)
                {
                    ++b->report.work.refused_edges;
                    continue;
                }
                state next = litryn_optimizer_state_after(&previous, j, ci, &edge);
                next.cursor = b->request->flow ? edge.cursor : previous.cursor;
                next.merged = previous.merged;
                next.furthest = previous.furthest;
                litryn_result status = LITRYN_OK;
                if (flow && previous.merged)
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
                for (size_t k = 0;
                     k < edge.count && k < LITRYN_OPTIMIZER_EDGE_LINES && status == LITRYN_OK; ++k)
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
                        flow_retirement_point(c) &&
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
            if (live)
            {
                open[still_open++] = from;
            }
        }
        b->starts.length = still_open;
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
    if (b->bounded && !litryn_optimizer_candidate_at(b, last)->state_count)
    {
        /* Dropped placements can leave no path as good as the bound's: searched again without
         * it. */
        b->bounded = false;
        *escaped = true;
        return LITRYN_OK;
    }
    if (retire && !litryn_optimizer_candidate_at(b, last)->state_count)
    {
        *unreached = true;
        return LITRYN_OK;
    }
    return litryn_optimizer_finish_segment(b, last, summary);
}

litryn_result litryn_optimizer_next_line(builder *b, size_t first, size_t last, size_t start,
                                         litryn_optimizer_line_fn *line,
                                         litryn_optimizer_end_fn *end, void *head,
                                         litryn_optimizer_looked *looked)
{
    const size_t from = b->states.length - 1;
    const state previous = litryn_optimizer_line_from(b, &((const state *)b->states.data)[from]);
    const litryn_layout_unit widest = b->request->flow
                                          ? flow_widest(b, previous.lines)
                                          : litryn_optimizer_line_measure(b, previous.lines);
    const bool flow = b->request->flow != NULL;
    *looked = (litryn_optimizer_looked){.last = first};
    state best = {0};
    evaluated e = {0}; /* The line looked at; each sets all that is read of it. */
    litryn_result status = LITRYN_OK;
    bool past = false;
    for (size_t ci = first; ci <= last && !past; ++ci)
    {
        candidate *c = litryn_optimizer_candidate_at(b, ci);
        looked->last = ci;
        ++b->report.work.edges;
        b->report.line_start = start;
        b->report.boundary = c->line.consumed_boundary;
        litryn_optimizer_bar bar;
        status = litryn_optimizer_break(b, ci, start, &previous, line, &bar);
        if (status != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            break;
        }
        e.composed.prefix = NULL;
        status = bar.barred ? LITRYN_OK : end(b, c, start, &previous, head, &e);
        if (status != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            break;
        }
        if (bar.barred || !e.usable)
        {
            ++b->report.work.refused_edges;
            litryn_compose_prefix_destroy(e.composed.prefix);
            continue;
        }
        state chosen = litryn_optimizer_state_after(&previous, from, ci, &e);
        chosen.cursor = flow ? e.cursor : previous.cursor;
        for (size_t k = 0; k < e.count && k < LITRYN_OPTIMIZER_EDGE_LINES && status == LITRYN_OK;
             ++k)
        {
            status = litryn_optimizer_score_line(b, c, &e.facts[k], &e.lines[k], &e.expansion[k],
                                                 &e.tracking[k], &chosen, k);
            if (status == LITRYN_OK && flow)
            {
                chosen.records[k].flow = e.flow[k];
            }
        }
        if (status != LITRYN_OK)
        {
            litryn_compose_prefix_destroy(e.composed.prefix);
            break;
        }
        looked->most_score = chosen.score > looked->most_score ? chosen.score : looked->most_score;
        looked->most_overflow =
            chosen.overflow > looked->most_overflow ? chosen.overflow : looked->most_overflow;
        const bool better = !best.record_count || litryn_optimizer_better(b, &chosen, &best);
        litryn_compose_prefix_destroy(better ? best.prefix : chosen.prefix);
        best = better ? chosen : best;
        past =
            !b->options.complete_traversal && chosen.overflow - best.overflow > (litryn_u64)widest;
    }
    if (status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY &&
        best.record_count)
    {
        candidate *ended = litryn_optimizer_candidate_at(b, best.candidate);
        ended->first_state = b->states.length;
        ended->state_count = 0;
        status = litryn_optimizer_admit(b, ended, &best);
        looked->found = status == LITRYN_OK;
    }
    litryn_compose_prefix_destroy(best.prefix);
    return status;
}

/* An end of a line as the exact search measures it: in a flow through the index (flow_measure)
 * where it can be, as the paragraph search measures it, the same facts the exact line would give,
 * placed by certified vertical metrics. */
static litryn_result exact_end(builder *b, candidate *c, size_t from, const state *previous,
                               void *least, evaluated *e)
{
    return exact_edge(b, c, from, previous, least, e);
}

/* A segment composed line by line beside what its lines meet, or without an index. */
static litryn_result line_segment(builder *b, size_t first, size_t last, size_t start,
                                  state *summary, litryn_paragraph_optimizer_paragraph *paragraph)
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
    while (first <= last)
    {
        const size_t mandatory = litryn_optimizer_candidates_mandatory(b, first);
        litryn_optimizer_least least = {0};
        litryn_optimizer_looked looked;
        TRY(litryn_optimizer_next_line(b, first, mandatory < last ? mandatory : last, start,
                                       exact_line, exact_end, &least, &looked));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (!looked.found)
        {
            b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE;
            return LITRYN_OK;
        }
        first = ((const state *)b->states.data)[b->states.length - 1].candidate;
        start = litryn_optimizer_candidate_at(b, first++)->line.consumed_boundary;
    }
    if (b->states.length > paragraph->peak_active_states)
    {
        paragraph->peak_active_states = b->states.length;
    }
    return litryn_optimizer_finish_segment(b, last, summary);
}

litryn_result litryn_optimizer_exact_segment(builder *b, size_t first, size_t last, size_t start,
                                             state *summary,
                                             litryn_paragraph_optimizer_paragraph *paragraph)
{
    if (litryn_optimizer_line_oriented(b, b->candidates->paragraph))
    {
        return line_segment(b, first, last, start, summary, paragraph);
    }
    /* Set beside what its lines meet, a paragraph is searched as far as its lines are tried
     * (builder.seen). A relaxed search first finds one real path, whose overflow and score bound
     * the full one: a state worse than both is on no path better than it. Without that bound lines
     * of many heights (inline objects) keep a state for each place they reach, however many short
     * lines got it there. Where every path overflows it is one of those that do. */
    const litryn_paragraph_flow *f = b->request->flow;
    const bool beside = f && f->region_count && b->fast && b->indexed_flow && !b->free_measure;
    const bool bounds = beside && !b->limited;
    b->relaxed = bounds;
    b->bounded = b->apart = false;
    b->owed = beside ? litryn_optimizer_note_bound(
                           b, &summary->cursor,
                           litryn_optimizer_candidate_at(b, last)->line.consumed_boundary)
                     : 0;
    bool retire;
    TRY(flow_retirement_applies(b, b->candidates->paragraph, &retire));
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
            /* A paragraph whose overflow retirement found unavoidable, and, set beside what its
             * lines meet, one with protrusion, which flow retirement does not cover, or with glyph
             * scaling or letter spacing across unequal measures, is searched in the window of
             * lines. Without a flow, and of a paragraph set free, this is the reference build,
             * which searches a protruded paragraph in full: it defines what the uniform route's
             * width retirement must select. */
            status = exact_search(
                b, first, last, start, summary, paragraph, false,
                retire || (b->request->fitting && b->request->flow && !b->free_measure) ||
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

/* The path's lines go on past `c`, which its last one placed so far ends at, from *at, the state
 * that line left. The line after a mandatory break reads nothing of the one before. */
static void path_past(path_walk *w, const candidate *c, state *at)
{
    if (c->mandatory)
    {
        litryn_compose_prefix_destroy(at->prefix);
        *at = litryn_optimizer_afresh(*at);
    }
    w->start = c->line.consumed_boundary;
    w->segment = c->mandatory ? w->start : w->segment;
}

/* The path's lines from `line` on that stand in their run after the line they followed in its
 * plan, placed after *at, the state the one before left, which then is what the last leaves, up to
 * one that only an edge can place; *count of them. */
static litryn_result path_kept(builder *b, path_walk *w, size_t line, state *at, size_t *count)
{
    const litryn_optimizer_found *run = (const litryn_optimizer_found *)b->found.data + w->run;
    const size_t k = line - w->first;
    /* A run's first line follows another than it did, unless both begin their paragraphs. */
    if (line >= w->held || (!k && (line || run->kept[0].value.selected.logical_start)))
    {
        return LITRYN_OK;
    }
    const size_t end = w->held - w->first < run->count ? w->held : w->first + run->count;
    TRY(litryn_optimizer_output_kept(b, w->paragraph, &run->kept[k], end - line, run->start,
                                     end == b->path.length, at, count));
    const litryn_line_plan_line *lines = b->path.data;
    for (size_t i = line; i < line + *count; ++i)
    {
        w->segment =
            lines[i].end == LITRYN_LINEFLOW_HARD_BREAK ? lines[i].consumed_boundary : w->segment;
    }
    if (*count)
    {
        candidate c;
        TRY(litryn_optimizer_path_end(b, w->text, &lines[line + *count - 1], w->segment, &c));
        litryn_compose_prefix *rest = rest_of(run, k + *count - 1);
        TRY(litryn_compose_prefix_retain(rest));
        litryn_compose_prefix_destroy(at->prefix);
        at->prefix = rest;
        at->discretionary |= c.hyphen_end;
        path_past(w, &c, at);
    }
    return LITRYN_OK;
}

/* The path's line `line`, or the two that end the paragraph as one edge, placed after *at, the
 * state the one before left, which then is what it leaves; *count of them. */
static litryn_result path_step(builder *b, path_walk *w, size_t line, state *at, size_t *count)
{
    candidate c;
    const litryn_line_plan_line *lines = b->path.data;
    TRY(litryn_optimizer_path_end(b, w->text, &lines[line], w->segment, &c));
    /* A forced separator's pair, which ends its paragraph, is composed as one edge, and with
     * reuse_verify every line. */
    const bool held = w->told && line < w->held && !b->request->reuse_verify &&
                      !(line + 1 < b->path.length && lines[line + 1].continuation);
    b->report.line_start = w->start;
    b->report.boundary = c.line.consumed_boundary;
    b->report.work.edges += !held;
    b->report.work.kept_edges += held;
    b->report.counted.copied += held;
    evaluated edge = {0};
    litryn_optimizer_least least = {.whole = true}; /* Set free, it meets nothing narrower. */
    TRY(held ? kept_edge(b, w, line, &c, &edge) : LITRYN_OK);
    TRY(flow_evaluate(b, &c, w->start, true, at, held, NULL, &least, &edge));
    litryn_result status =
        w->told && b->request->reuse_verify ? rest_proved(b, w, line, &edge) : LITRYN_OK;
    if (status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY &&
        !edge.usable)
    {
        ++b->report.work.refused_edges;
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE;
    }
    const bool stands =
        status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
    state next = litryn_optimizer_state_after(at, SIZE_MAX, SIZE_MAX, &edge);
    next.cursor = edge.cursor;
    for (size_t k = 0; stands && k < edge.count && status == LITRYN_OK; ++k)
    {
        status = litryn_optimizer_score_line(b, &c, &edge.facts[k], &edge.lines[k],
                                             &edge.expansion[k], &edge.tracking[k], &next, k);
        next.records[k].flow = edge.flow[k];
    }
    status = stands && status == LITRYN_OK ? litryn_optimizer_set_state(b, &next) : status;
    litryn_compose_prefix_destroy(at->prefix);
    *at = next;
    path_past(w, &c, at);
    *count = edge.count;
    return status;
}

litryn_result litryn_optimizer_place_path(builder *b, size_t paragraph, state *summary, bool *held)
{
    const litryn_typesetting_paragraph text = litryn_typesetting_paragraph_at(&b->text, paragraph);
    path_walk walk = {.text = &text,
                      .paragraph = paragraph,
                      .start = text.logical_start,
                      .segment = text.logical_start,
                      .told = litryn_optimizer_found_whole(&b->found, b->path.length)};
    state at = litryn_optimizer_afresh(*summary);
    litryn_result status = LITRYN_OK;
    *held = walk.told;
    b->placing = true;
    for (size_t line = 0, count = 0; status == LITRYN_OK && line < b->path.length &&
                                     b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
         line += count)
    {
        count = 0;
        status = path_at(b, &walk, line);
        *held = *held && line < walk.held;
        status = status == LITRYN_OK && walk.told && !b->request->reuse_verify
                     ? path_kept(b, &walk, line, &at, &count)
                     : status;
        status = status == LITRYN_OK && !count ? path_step(b, &walk, line, &at, &count) : status;
    }
    b->placing = false;
    litryn_compose_prefix_destroy(at.prefix);
    at.prefix = NULL;
    *summary = at;
    return status;
}

litryn_result litryn_paragraph_optimizer_build(litryn_allocator allocator,
                                               const litryn_paragraph_optimizer_request *request,
                                               litryn_paragraph_optimizer_report *out)
{
    return litryn_optimizer_build_common(allocator, request, NULL, false,
                                         litryn_optimizer_exact_segment, out, NULL, 0, NULL);
}
