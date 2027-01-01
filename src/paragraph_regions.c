#include "paragraph_optimizer_internal.h"

typedef litryn_optimizer_builder builder;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* A region's extent; in a balancing trial a balanced column's is the trial's (limit_extent). One a
 * table's row stands past the end of has none for that row, within the unit's range by far. */
static litryn_layout_unit region_extent(const builder *b, size_t region)
{
    return region == b->over ? INT64_MAX / 2
           : b->limited && region >= b->limit_first && region < b->limit_end
               ? b->limit_extent
               : litryn_paragraph_flow_region(b->request->flow, region).extent;
}

/* A path frame's region (litryn_paragraph_flow.along). */
static bool along_region(const builder *b, size_t region)
{
    const litryn_paragraph_flow *f = b->request->flow;
    return f && f->along && region < f->region_count && f->along[region];
}

void litryn_optimizer_cut_cursor(builder *b, size_t paragraph, size_t line,
                                 litryn_optimizer_cursor *cursor)
{
    const litryn_optimizer_cut cut = litryn_optimizer_cut_of(b, paragraph);
    while (cut.line == line && cursor->region < cut.region &&
           cursor->region < b->request->flow->region_count)
    {
        litryn_optimizer_line_on(b, paragraph, line, cursor);
    }
}

litryn_layout_unit litryn_optimizer_line_top(const builder *b, size_t paragraph, size_t line,
                                             size_t region)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (line || region >= f->region_count || along_region(b, region) ||
        litryn_paragraph_flow_cell(f, paragraph))
    {
        return 0;
    }
    const litryn_layout_unit kept = litryn_paragraph_flow_kept_before(f, paragraph);
    /* The region's own extent, not a balancing trial's (region_extent). */
    return kept < litryn_paragraph_flow_region(f, region).extent ? kept : 0;
}

void litryn_optimizer_line_on(builder *b, size_t paragraph, size_t line,
                              litryn_optimizer_cursor *cursor)
{
    litryn_optimizer_next_region(b, cursor);
    cursor->used = litryn_optimizer_line_top(b, paragraph, line, cursor->region);
}

void litryn_optimizer_line_skip(builder *b, size_t paragraph, size_t line,
                                litryn_optimizer_cursor *cursor)
{
    const size_t region = cursor->region;
    litryn_optimizer_skip_full(b, cursor);
    if (cursor->region != region)
    {
        cursor->used = litryn_optimizer_line_top(b, paragraph, line, cursor->region);
    }
}

bool litryn_optimizer_region_holds(const builder *b, size_t region, size_t lines,
                                   litryn_layout_unit height)
{
    if (region >= b->request->flow->region_count || along_region(b, region))
    {
        return region >= b->request->flow->region_count || lines <= 1;
    }
    /* The region's own extent, not a balancing trial's (region_extent). */
    return height <= 0 ||
           (litryn_layout_unit)lines <=
               litryn_paragraph_flow_region(b->request->flow, region).extent / height;
}

/* Its one line placed, a path frame's region is full. */
void litryn_optimizer_along_full(builder *b, litryn_optimizer_cursor *cursor)
{
    if (along_region(b, cursor->region))
    {
        cursor->used = region_extent(b, cursor->region) - cursor->area;
    }
}

litryn_layout_unit litryn_optimizer_region_extent(const builder *b, size_t region)
{
    return region_extent(b, region);
}

/* In a balancing trial, a test of a balanced column that failed would pass from `at` on. */
static void change_at(builder *b, size_t region, litryn_layout_unit at)
{
    if (b->limited && region >= b->limit_first && region < b->limit_end && at < b->limit_next)
    {
        b->limit_next = at;
    }
}

size_t litryn_optimizer_break_region(const litryn_paragraph_flow *f, unsigned kind, size_t region)
{
    while (kind > 1 && region < f->region_count &&
           (!f->region_starts ||
            !(litryn_paragraph_flow_region_start(f, region) & (1u << (kind - 2)))))
    {
        ++region;
    }
    return region;
}

void litryn_optimizer_past_break(builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned kind = f ? litryn_paragraph_flow_break(f, pi) : 0;
    if (!kind || b->cursor.region >= f->region_count)
    {
        return;
    }
    const size_t region =
        litryn_optimizer_break_region(f, kind, b->cursor.region + (b->cursor.used != 0));
    while (b->cursor.region < region)
    {
        litryn_optimizer_next_region(b, &b->cursor);
    }
}

void litryn_optimizer_skip_full(builder *b, litryn_optimizer_cursor *cursor)
{
    if (cursor->region < b->request->flow->region_count)
    {
        const litryn_layout_unit extent = region_extent(b, cursor->region);
        /* Its footnote area (litryn_paragraph_flow.notes) takes the region's foot. */
        if (cursor->used == extent - cursor->area)
        {
            /* A column its content fills exactly stops being full one unit higher; one a cut
             * spacing fills stays full up to where the cut stops (recorded with the cut). */
            if (!b->limit_cut)
            {
                change_at(b, cursor->region, extent + (extent < INT64_MAX));
            }
            litryn_optimizer_next_region(b, cursor);
            b->limit_cut = false;
        }
    }
}

bool litryn_optimizer_fits(builder *b, size_t region, litryn_layout_unit used,
                           litryn_layout_unit height)
{
    if (region == b->request->flow->region_count)
    {
        return true;
    }
    if (height <= region_extent(b, region) - used)
    {
        return true;
    }
    /* A column's first line may stand above its top (first_kinds): `used` below zero. */
    if (used < 0 || height <= INT64_MAX - used)
    {
        change_at(b, region, used + height);
    }
    return false;
}

litryn_layout_unit litryn_optimizer_added_extent(const builder *b, size_t region)
{
    return litryn_paragraph_flow_region(b->request->flow, region).extent +
           litryn_optimizer_region_origin(b, region);
}

bool litryn_optimizer_later_holds(const builder *b, size_t region, litryn_layout_unit need)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_region_map map = f->region_map;
    if (need > b->tallest)
    {
        return false;
    }
    bool holds = need <= litryn_optimizer_added_extent(b, region);
    for (size_t i = region + 1; !holds && i < f->region_count;)
    {
        size_t end = f->region_count;
        size_t period = end - i;
        if (map.count)
        {
            const size_t k = litryn_paragraph_region_range_at(map, i);
            end = k + 1 < map.count ? map.ranges[k + 1].start : end;
            period = map.ranges[k].period;
        }
        for (size_t r = i; !holds && r < end && r - i < period; ++r)
        {
            holds = need <= litryn_paragraph_flow_region(f, r).extent;
        }
        i = end;
    }
    return holds;
}

/* Where a line stands from `used` in a region (litryn_paragraph_flow.first_kinds, grid_align):
 * a column's first line, at the top of a region whose grid origin is zero, has its baseline its
 * frame's first-baseline offset below that top; and an aligned paragraph's lines, except a
 * table's, those a drop cap stands beside after its first (they keep the cap's pitch from it) and
 * a hanging marker's (no extent: it shares its item's line), go down to the grid, in a region,
 * never the virtual overset suffix. *top may be negative only for that first line. */
litryn_result litryn_optimizer_grid_top(const builder *b, size_t paragraph, size_t line,
                                        size_t region, litryn_layout_unit used,
                                        litryn_paragraph_vertical v, litryn_layout_unit *top)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_layout_unit above = v.above;
    *top = used;
    if (!f || region >= f->region_count || !above || litryn_paragraph_flow_cell(f, paragraph) ||
        (paragraph < f->cap_count && line > 0 &&
         line < litryn_paragraph_flow_cap_at(f, paragraph).lines))
    {
        return LITRYN_OK;
    }
    /* Its baseline, `stand` below its top. */
    litryn_layout_unit stand = above;
    if (!used && !litryn_paragraph_flow_lanes(f, paragraph) &&
        !litryn_optimizer_region_origin(b, region))
    {
        const size_t slot = litryn_paragraph_region_slot(f->region_map, region);
        const unsigned char kind = f->first_kinds ? f->first_kinds[slot] : 0;
        if (kind && paragraph < f->first_count)
        {
            stand = kind == LITRYN_FLOW_FIRST_LENGTH ? f->first_lengths[slot]
                    : kind == LITRYN_FLOW_FIRST_LEADING
                        ? v.leading
                        : litryn_paragraph_flow_first_metric(f, paragraph, kind);
        }
        else if (!kind && litryn_paragraph_flow_first_floor(f, paragraph) >= 0 &&
                 !along_region(b, region))
        {
            /* Ascent: its own extra leading dropped (first_floors), never standing lower. */
            const litryn_layout_unit floor = litryn_paragraph_flow_first_floor(f, paragraph);
            const litryn_layout_unit least = v.ascent > floor ? v.ascent : floor;
            stand = least < above ? least : above;
        }
    }
    if (f->grid_increment && litryn_paragraph_flow_grid(f, paragraph))
    {
        TRY(litryn_layout_grid_place(f->grid_increment, f->grid_start, f->grid_tolerance,
                                     litryn_optimizer_region_origin(b, region), used, stand, top));
    }
    /* Checked by the flow's validation: offsets and heights stay far inside the unit's range. */
    *top += stand - above;
    return LITRYN_OK;
}

/* Spacing never crosses a region's end (LANGUAGE §7): the part that does not fit is cut, and
 * the next line starts at the next region's top. The virtual overset suffix has no end. */
litryn_result litryn_optimizer_flow_spacing(builder *b, litryn_layout_unit amount)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (b->cursor.region < f->region_count)
    {
        const litryn_layout_unit available =
            region_extent(b, b->cursor.region) - b->cursor.used - b->cursor.area;
        /* The extent at which it would fit: below the area too. */
        if (amount > available && amount <= INT64_MAX - b->cursor.used - b->cursor.area)
        {
            change_at(b, b->cursor.region, b->cursor.used + b->cursor.area + amount);
        }
        if (amount)
        {
            b->limit_cut = amount > available;
        }
        b->cursor.used += amount < available ? amount : available;
        return LITRYN_OK;
    }
    if (amount > INT64_MAX - b->cursor.used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    b->cursor.used += amount;
    return LITRYN_OK;
}

/* Paragraph pi's before-space: at a region's top only its kept part (a paragraph box's top
 * inset), unless it follows an explicit page break, which keeps all of it, as the start of a
 * flow that opens a page of its own does (LANGUAGE §7), or stands in a table's cell, whose inset it
 * is (LANGUAGE §8): a row is as high there as below another. */
litryn_result litryn_optimizer_flow_before(builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    b->cursor.row_next = 0; /* Rows close with their paragraph. */
    b->cursor.row_top = b->cursor.row_above = b->cursor.row_below = 0;
    litryn_optimizer_skip_full(b, &b->cursor);
    litryn_layout_unit amount = litryn_paragraph_flow_spacing(f, pi).before;
    if (along_region(b, b->cursor.region))
    {
        amount = 0; /* A line on a path stands on its path. */
    }
    else if (b->cursor.region < f->region_count && b->cursor.used == 0 &&
             !(litryn_paragraph_flow_break(f, pi) >= 3) && !litryn_paragraph_flow_cell(f, pi) &&
             !(f->opens_page && b->cursor.region == 0) &&
             !litryn_optimizer_inner_top(b, b->cursor.region))
    {
        amount = litryn_paragraph_flow_kept_before(f, pi);
    }
    return litryn_optimizer_flow_spacing(b, amount);
}

litryn_layout_unit litryn_optimizer_fresh_height(void *user, size_t line)
{
    const litryn_paragraph_flow_line *l =
        &((const litryn_paragraph_optimizer_line *)user)[line].flow;
    return l->above + l->below; /* Checked as it was set. */
}

/* At least the tallest line and the lines' total over the lanes, at most their total. Whether a
 * height holds them only grows with it, so a bisection finds it. The lanes it fills reach it: were
 * the tallest lower, that height would hold the same lanes. */
litryn_result litryn_optimizer_least_band(litryn_optimizer_line_height_fn height_of, void *user,
                                          size_t count, unsigned lanes, litryn_layout_unit *out)
{
    litryn_layout_unit total = 0;
    litryn_layout_unit tallest = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_layout_unit height = height_of(user, i);
        if (height > INT64_MAX - total)
        {
            return LITRYN_ERROR_LIMIT;
        }
        total += height;
        tallest = height > tallest ? height : tallest;
    }
    litryn_layout_unit low = total / (litryn_layout_unit)lanes;
    low += low * (litryn_layout_unit)lanes < total;
    low = low > tallest ? low : tallest;
    litryn_layout_unit high = total;
    while (low < high)
    {
        const litryn_layout_unit middle = low + (high - low) / 2;
        unsigned used = 1;
        litryn_layout_unit lane = 0;
        for (size_t i = 0; i < count && used <= lanes; ++i)
        {
            const litryn_layout_unit height = height_of(user, i);
            if (height > middle - lane)
            {
                ++used;
                lane = 0;
            }
            lane += height;
        }
        if (used <= lanes)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    *out = low;
    return LITRYN_OK;
}

/* Fills a region's lanes from `top` with lines from `at` on, at most `most`: in a band of `band`
 * when `whole`, else each lane to the region's end above `held` (its footnote area). Writes their
 * places when `write`; the count placed. */
static size_t fill_lanes(builder *b, size_t at, size_t end, unsigned lanes, size_t region,
                         litryn_layout_unit top, litryn_layout_unit held, bool whole,
                         litryn_layout_unit band, size_t most, bool write)
{
    litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t from = at;
    for (unsigned lane = 0; lane < lanes && at < end && at - from < most; ++lane)
    {
        litryn_layout_unit used = 0;
        const size_t lane_from = at;
        while (at < end && at - from < most)
        {
            const litryn_layout_unit height = ls[at].flow.above + ls[at].flow.below;
            if (whole ? height > band - used
                      : !litryn_optimizer_fits(b, region, top + held + used, height))
            {
                break;
            }
            if (write)
            {
                ls[at].flow.region = region;
                ls[at].flow.lane = lane;
                ls[at].flow.block_start = top + used;
            }
            used += height;
            ++at;
        }
        if (at == lane_from && at == from)
        {
            break; /* Its first line does not fit here. */
        }
    }
    return at - from;
}

/* The part of a split paragraph's lines [first, end) that `t` opens ends before line `next`. */
static void part_ends(litryn_note_text *t, const litryn_paragraph_optimizer_line *ls, size_t first,
                      size_t next, size_t end)
{
    t->end = ls[next - 1].selected.consumed_boundary;
    t->lines = next - first;
    t->last = next == end;
}

/* Lanes (`split`, LANGUAGE §4): see litryn_paragraph_flow.split_lanes. Each lane takes lines
 * while they fit in the band, the first lane the first lines. A band that does not fit runs to the
 * region's end, its lanes each taking the lines that fit there, and the rest go on at the next
 * region's top; a region whose first lane takes none is passed over, as a line that does not fit
 * is. The virtual overset suffix, which has no end, holds them all in one band, as high as it would
 * be in a region with room for it. With footnotes the lines a region holds
 * are one part: the notes they reference stand below it in that region's area, as a line's do
 * (litryn_optimizer_note_fits), and a part is as many lines as fit above their own notes. Every
 * test of a region's extent is litryn_optimizer_fits, so a balancing trial learns where its
 * outcome would change. */
litryn_result litryn_optimizer_place_lanes(builder *b, unsigned lanes, size_t from, size_t to)
{
    litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t first = litryn_optimizer_active_index(b->result, from);
    const size_t end = litryn_optimizer_active_index(b->result, to);
    size_t at = first;
    while (at < end)
    {
        litryn_optimizer_line_skip(b, ls[at].selected.paragraph, at - first, &b->cursor);
        const size_t region = b->cursor.region;
        /* On the baseline grid, a band starts where its first line's baseline meets a grid
         * line; its lanes keep their leading from there. */
        litryn_layout_unit top = b->cursor.used;
        const litryn_paragraph_vertical opening = {.above = ls[at].flow.above,
                                                   .below = ls[at].flow.below,
                                                   .ascent = ls[at].flow.ascent,
                                                   .leading = ls[at].flow.leading};
        TRY(litryn_optimizer_grid_top(b, ls[at].selected.paragraph, at - first, region,
                                      b->cursor.used, opening, &top));
        const litryn_layout_unit held = b->cursor.area;
        if (held > INT64_MAX - top)
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_layout_unit band;
        TRY(litryn_optimizer_least_band(litryn_optimizer_fresh_height, &ls[at], end - at, lanes,
                                        &band));
        /* The notes of the lines [at, at + count). */
        litryn_note_claim claim;
        litryn_note_text part = {.start = ls[at].selected.logical_start,
                                 .end = ls[end - 1].selected.consumed_boundary,
                                 .paragraph = ls[at].selected.paragraph,
                                 .before = at - first,
                                 .lines = end - first,
                                 .last = true};
        const bool opens = b->cursor.used <= litryn_optimizer_line_top(b, ls[at].selected.paragraph,
                                                                       at - first, region);
        bool whole;
        TRY(litryn_optimizer_note_fits(b, &b->cursor, &part, top, band, opens ? top + band : -1,
                                       &claim, &whole));
        whole = whole && !claim.cut; /* It parts before its notes do. */
        if (whole && band > INT64_MAX - top)
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t count = end - at;
        if (!whole)
        {
            /* As many lines as fit above what they and their notes need, found from those that
             * fit above the area alone downward: fewer lines never need more. */
            const size_t most =
                fill_lanes(b, at, end, lanes, region, top, held, false, 0, end - at, false);
            count = 0;
            for (bool kept = true; !count; kept = false)
            {
                for (count = most; count; --count)
                {
                    part_ends(&part, ls, first, at + count, end);
                    litryn_optimizer_note_claimed(b, &b->cursor, &part, kept, &claim);
                    if (claim.demand <= INT64_MAX - top - held &&
                        fill_lanes(b, at, end, lanes, region, top, held + claim.demand, false, 0,
                                   count, false) == count)
                    {
                        break;
                    }
                }
                if (!kept || !opens)
                {
                    break;
                }
            }
            if (!count)
            {
                /* Its first line alone, with as many of its notes' lines as fit. */
                part_ends(&part, ls, first, at + 1, end);
                const litryn_layout_unit line = ls[at].flow.above + ls[at].flow.below;
                bool stands;
                TRY(litryn_optimizer_note_fits(b, &b->cursor, &part, top, line,
                                               opens ? top + line : -1, &claim, &stands));
                count = stands;
                claim = stands ? claim : (litryn_note_claim){0};
                band = claim.over ? line : band;
            }
        }
        const size_t placed = fill_lanes(b, at, end, lanes, region, top, held + claim.demand,
                                         whole || claim.over, band, count, true);
        if (placed != count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The part's foot, its lowest lane's, and its notes below it. */
        litryn_layout_unit bottom = top;
        for (size_t i = at; i < at + count; ++i)
        {
            const litryn_layout_unit e =
                ls[i].flow.block_start + ls[i].flow.above + ls[i].flow.below;
            bottom = e > bottom ? e : bottom;
        }
        at += count;
        b->limit_cut = false;
        if (count)
        {
            b->cursor.used = whole ? top + band : bottom;
            litryn_optimizer_note_place(b, &b->cursor, &part, &claim);
        }
        if (whole)
        {
            break;
        }
        litryn_optimizer_line_on(b, part.paragraph, at - first, &b->cursor);
    }
    return LITRYN_OK;
}
