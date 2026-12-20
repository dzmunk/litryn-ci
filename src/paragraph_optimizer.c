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
static litryn_layout_unit region_measure(const builder *b, size_t region, size_t ordinal)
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
    /* A spanning paragraph has its span's measure wherever it stands (span_measures). */
    const litryn_layout_unit measure =
        b->span_measure
            ? b->span_measure
            : f->regions[region < f->region_count ? region : f->region_count - 1].measure;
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

/* A region's extent; in a balancing trial a balanced column's is the trial's (limit_extent). */
static litryn_layout_unit region_extent(const builder *b, size_t region)
{
    return b->limited && region >= b->limit_first && region < b->limit_end
               ? b->limit_extent
               : b->request->flow->regions[region].extent;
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
    if (paragraph >= b->cuts.length || cursor->row_next)
    {
        return;
    }
    const litryn_optimizer_cut *cut = (const litryn_optimizer_cut *)b->cuts.data + paragraph;
    while (cut->line == line && cursor->region < cut->region &&
           cursor->region < b->request->flow->region_count)
    {
        litryn_optimizer_next_region(b, cursor);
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
           (litryn_layout_unit)lines <= b->request->flow->regions[region].extent / height;
}

/* Its one line placed, a path frame's region is full. */
static void along_full(builder *b, litryn_optimizer_cursor *cursor)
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

void litryn_optimizer_skip_full(builder *b, litryn_optimizer_cursor *cursor)
{
    if (cursor->region < b->request->flow->region_count)
    {
        const litryn_layout_unit extent = region_extent(b, cursor->region);
        /* Its footnote area (litryn_paragraph_flow.note_bodies) takes the region's foot. */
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
        !litryn_paragraph_flow_anchor(f, paragraph) && !litryn_optimizer_region_origin(b, region))
    {
        const unsigned char kind = f->first_kinds ? f->first_kinds[region] : 0;
        if (kind && paragraph < f->first_count)
        {
            stand = kind == LITRYN_FLOW_FIRST_LENGTH
                        ? f->first_lengths[region]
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
 * flow that opens a page of its own does (LANGUAGE §7). */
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
             !(litryn_paragraph_flow_break(f, pi) >= 3) &&
             !(f->opens_page && b->cursor.region == 0) &&
             !litryn_optimizer_inner_top(b, b->cursor.region))
    {
        amount = litryn_paragraph_flow_kept_before(f, pi);
    }
    return litryn_optimizer_flow_spacing(b, amount);
}

/* At least the tallest line and the lines' total over the lanes, at most their total. Whether a
 * height holds them only grows with it, so a bisection finds it. The lanes it fills reach it: were
 * the tallest lower, that height would hold the same lanes. */
litryn_result litryn_optimizer_least_band(const litryn_paragraph_optimizer_line *ls, size_t first,
                                          size_t end, unsigned lanes, litryn_layout_unit *out)
{
    litryn_layout_unit total = 0, tallest = 0;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_layout_unit height = ls[i].flow.above + ls[i].flow.below; /* Checked. */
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
        for (size_t i = first; i < end && used <= lanes; ++i)
        {
            const litryn_layout_unit height = ls[i].flow.above + ls[i].flow.below;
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

/* Lanes (`split`, LANGUAGE §4): see litryn_paragraph_flow.split_lanes. Each lane takes lines
 * while they fit in the band, the first lane the first lines. A band that does not fit runs to the
 * region's end, its lanes each taking the lines that fit there, and the rest go on at the next
 * region's top; a region whose first lane takes none is passed over, as a line that does not fit
 * is. The virtual overset suffix stacks them in one lane. Every test of a region's extent is
 * litryn_optimizer_fits, so a balancing trial learns where its outcome would change. */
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

/* Lanes (`split`, LANGUAGE §4): see litryn_paragraph_flow.split_lanes. Each lane takes lines
 * while they fit in the band, the first lane the first lines. A band that does not fit runs to the
 * region's end, its lanes each taking the lines that fit there, and the rest go on at the next
 * region's top; a region whose first lane takes none is passed over, as a line that does not fit
 * is. The virtual overset suffix stacks them in one lane. With footnotes the lines a region holds
 * are one part: the notes they reference stand below it in that region's area, as a line's do
 * (litryn_optimizer_note_demand), and a part is as many lines as fit above their own notes. Every
 * test of a region's extent is litryn_optimizer_fits, so a balancing trial learns where its
 * outcome would change. */
litryn_result litryn_optimizer_place_lanes(builder *b, unsigned lanes, size_t first, size_t end)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    size_t at = first;
    while (at < end)
    {
        litryn_optimizer_skip_full(b, &b->cursor);
        const size_t region = b->cursor.region;
        /* On the baseline grid, a band starts where its first line's baseline meets a grid
         * line; its lanes keep their leading from there. */
        litryn_layout_unit top = b->cursor.used;
        const litryn_paragraph_vertical opening = {
            .above = ls[at].flow.above, .below = ls[at].flow.below, .ascent = ls[at].flow.ascent};
        TRY(litryn_optimizer_grid_top(b, ls[at].selected.paragraph, at - first, region,
                                      b->cursor.used, opening, &top));
        if (region >= f->region_count)
        {
            for (; at < end; ++at)
            {
                const litryn_layout_unit height = ls[at].flow.above + ls[at].flow.below;
                if (height > INT64_MAX - b->cursor.used)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                ls[at].flow.region = region;
                ls[at].flow.lane = 0;
                ls[at].flow.block_start = b->cursor.used;
                b->cursor.used += height;
            }
            break;
        }
        const litryn_layout_unit held = b->cursor.area;
        if (held > INT64_MAX - top)
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_layout_unit band;
        TRY(litryn_optimizer_least_band(ls, at, end, lanes, &band));
        /* The notes of the lines [at, at + count). */
        size_t notes_first = 0, notes_last = 0;
        litryn_layout_unit demand = 0;
        bool placeable = litryn_optimizer_note_demand(b, &b->cursor, ls[at].selected.logical_start,
                                                      ls[end - 1].selected.consumed_boundary,
                                                      &notes_first, &notes_last, &demand);
        const bool whole = placeable && demand <= INT64_MAX - band &&
                           litryn_optimizer_fits(b, region, top + held, band + demand);
        if (whole && band > INT64_MAX - top)
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t count = end - at;
        if (!whole)
        {
            /* As many lines as fit above what they and their notes need, found from those that
             * fit above the area alone downward: fewer lines never need more. */
            count = fill_lanes(b, at, end, lanes, region, top, held, false, 0, end - at, false);
            demand = 0;
            notes_first = notes_last = 0;
            while (count)
            {
                placeable =
                    litryn_optimizer_note_demand(b, &b->cursor, ls[at].selected.logical_start,
                                                 ls[at + count - 1].selected.consumed_boundary,
                                                 &notes_first, &notes_last, &demand);
                if (placeable && demand <= INT64_MAX - top - held &&
                    fill_lanes(b, at, end, lanes, region, top, held + demand, false, 0, count,
                               false) == count)
                {
                    break;
                }
                --count;
            }
            if (!count)
            {
                demand = 0;
                notes_first = notes_last = 0;
            }
        }
        const size_t placed =
            fill_lanes(b, at, end, lanes, region, top, held + demand, whole, band, count, true);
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
            litryn_optimizer_note_place(b, &b->cursor, notes_first, notes_last, demand);
        }
        if (whole)
        {
            break;
        }
        litryn_optimizer_next_region(b, &b->cursor);
    }
    return LITRYN_OK;
}

/* A cell spanning `rows` rows from the one being placed, which ends no higher than `end`. */
static litryn_result span_open(builder *b, litryn_optimizer_cursor end, unsigned rows)
{
    const litryn_optimizer_span span = {.end = end, .rows = rows};
    if (b->spans < b->spanning.length)
    {
        ((litryn_optimizer_span *)b->spanning.data)[b->spans++] = span;
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(&b->spanning, &span, 1));
    ++b->spans;
    return LITRYN_OK;
}

/* A row's part of its table (litryn_paragraph_flow.row_roles): body, header or footer. */
static unsigned char row_role(const litryn_paragraph_flow *f, size_t pi)
{
    return litryn_paragraph_flow_row_role(f, pi);
}

/* A table's row opens where the cursor stands, past a full region and at the paragraph's floor,
 * and each later cell of the row starts again at its top (LANGUAGE §8). Rows break apart
 * between keep groups: whether a row overflows is asked again where the table or a group opens.
 * A row other than a header row that opens in another region than the row before it continues
 * the table there, below its header rows repeated at the region's top; header and footer rows
 * that leave no room there for a row refuse the table. */
litryn_result litryn_optimizer_table_open(builder *b, size_t pi,
                                          const litryn_optimizer_group *group)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned char cell = f ? litryn_paragraph_flow_cell(f, pi) : 0;
    if (cell & LITRYN_FLOW_TABLE_OPENS)
    {
        /* Placed again after its footer rows' extent was learnt: that much stays held back. */
        if (b->table_group.paragraph != group->paragraph || b->table_first != pi)
        {
            b->table_reserve = 0;
        }
        b->table_group = *group;
        b->table_first = pi;
        b->table_header = 0;
        b->table_continued = false;
    }
    if ((cell & LITRYN_FLOW_TABLE_OPENS) ||
        ((cell & LITRYN_FLOW_ROW_OPENS) && pi && !litryn_paragraph_flow_keep(f, pi - 1).with_next))
    {
        b->table_overflow = false;
        b->spans = 0; /* No cell spans rows into a keep group's first. */
        b->note_rows = SIZE_MAX;
    }
    /* A quarter-turned cell (litryn_paragraph_flow.cell_measures): its lines stack from the row's
     * top in the virtual overset suffix, unbounded, and stand in the row's region at its close,
     * where the cell ends its measure and its insets below the row's top. */
    const bool turned =
        (cell & LITRYN_FLOW_CELL_OPENS) && litryn_paragraph_flow_cell_measure(f, pi) != 0;
    if (cell & LITRYN_FLOW_ROW_OPENS)
    {
        /* Where the row before it ended: the cursor it closed at. */
        const size_t before = b->cursor.region;
        litryn_optimizer_skip_full(b, &b->cursor);
        if (b->cursor.region < litryn_paragraph_flow_start_region(f, pi))
        {
            b->cursor.region = litryn_paragraph_flow_start_region(f, pi);
            b->cursor.used = 0;
        }
        if ((cell & LITRYN_FLOW_TABLE_OPENS) &&
            LITRYN_FLOW_HAS(f, table_spaces, LITRYN_FLOW_HAS_TABLE_SPACES) &&
            (b->cursor.used || b->cursor.region >= f->region_count ||
             litryn_optimizer_inner_top(b, b->cursor.region)))
        {
            /* Its space above, which may end its region. */
            TRY(litryn_optimizer_flow_spacing(b, litryn_paragraph_flow_table_space(f, pi, 0)));
            litryn_optimizer_skip_full(b, &b->cursor);
        }
        /* A body row after a body row opens a part of its own: a header row's place is with the
         * rows after it, and the last body row's with the footer rows, in one keep group. */
        if (!(cell & LITRYN_FLOW_TABLE_OPENS) && row_role(f, pi) == LITRYN_FLOW_ROW_BODY &&
            row_role(f, pi - 1) == LITRYN_FLOW_ROW_BODY &&
            !litryn_paragraph_flow_keep(f, pi - 1).with_next && b->cursor.region != before &&
            b->cursor.region < f->region_count && !b->cursor.used)
        {
            const litryn_layout_unit extent = f->regions[b->cursor.region].extent;
            if ((b->table_header && b->table_header >= extent) ||
                b->table_reserve >= extent - b->table_header)
            {
                b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_TABLE_ROWS;
                b->report.paragraph = b->table_first;
                return LITRYN_OK;
            }
            b->cursor.used = b->table_header;
            b->table_continued = true;
        }
        b->row_top = b->row_bottom = b->cursor;
        b->row_first = pi;
        b->row_line = b->result->lines.length;
        if ((cell & LITRYN_FLOW_TABLE_OPENS) || (row_role(f, pi) == LITRYN_FLOW_ROW_FOOTER &&
                                                 row_role(f, pi - 1) != LITRYN_FLOW_ROW_FOOTER))
        {
            b->table_rows_top = b->cursor; /* Its header rows', or its footer rows'. */
        }
    }
    else if (cell & LITRYN_FLOW_CELL_OPENS)
    {
        b->cursor = b->row_top;
    }
    if (cell & LITRYN_FLOW_CELL_OPENS)
    {
        b->turning = false; /* A keep group placed again opens its cells afresh. */
    }
    if (turned)
    {
        b->turning = true;
        b->turn_top = b->cursor;
        b->turn_line = b->result->lines.length;
        b->turn_inset = litryn_paragraph_flow_spacing(f, pi).before;
        b->cursor = (litryn_optimizer_cursor){.region = f->region_count, .used = b->cursor.used};
    }
    return LITRYN_OK;
}

/* A cell's end is its last line's end and its whole after-space, which must fit in its region; a
 * row ends at its tallest cell or its least height below its top, whichever is lower. Past the
 * region's end the table does not fit (litryn_paragraph_flow.cells), and a body row does not fit
 * past where its table's footer rows, held back, would start. A row opening its keep group whose
 * lines all went on to a later region opens there: its group is placed again from that region
 * (its floor), as a row moved there is, below repeated header rows. The header rows' extent is
 * learnt as they close; the footer rows', as the table closes: when the table broke and it is
 * more than was held back, the table is placed again holding it back. */
litryn_result litryn_optimizer_table_close(builder *b, size_t pi,
                                           const litryn_optimizer_group *group)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned char cell = f ? litryn_paragraph_flow_cell(f, pi) : 0;
    if ((cell & LITRYN_FLOW_CELL_CLOSES) && b->turning)
    {
        /* A quarter-turned cell's lines stand in its row's region where they stacked. The cell
         * stands its top inset, its measure (the widest of its lines, which run along it) and its
         * bottom inset (its last paragraph's space after) deep from the row's top, which it ends
         * no higher, as an upright cell's end does, in its region above the region's footnote
         * area; the next cell, or the row's end, goes on from the row's top. */
        litryn_paragraph_optimizer_line *ls = b->result->lines.data;
        for (size_t i = b->turn_line; i < b->result->lines.length; ++i)
        {
            ls[i].flow.region = b->turn_top.region;
            ls[i].flow.area = 0;
        }
        const litryn_layout_unit after = litryn_paragraph_flow_spacing(f, pi).after;
        const litryn_layout_unit measure = litryn_paragraph_flow_cell_measure(f, pi);
        if (b->turn_inset < 0 || after < 0 || measure <= 0 || b->turn_inset > INT64_MAX - measure ||
            after > INT64_MAX - measure - b->turn_inset ||
            b->turn_top.used > INT64_MAX - measure - b->turn_inset - after)
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_optimizer_cursor end = b->turn_top;
        end.used += b->turn_inset + measure + after;
        if (end.region < f->region_count &&
            end.used > f->regions[end.region].extent - b->turn_top.area)
        {
            b->table_overflow = true;
        }
        const unsigned rows = litryn_paragraph_flow_row_span(f, pi);
        if (rows > 1)
        {
            /* Spanning rows, as an upright cell: an end of the last row it spans. */
            TRY(span_open(b, end, rows));
        }
        else if (end.region > b->row_bottom.region ||
                 (end.region == b->row_bottom.region && end.used > b->row_bottom.used))
        {
            b->row_bottom = end;
        }
        b->cursor = b->turn_top;
        b->turning = false;
    }
    else if (cell & LITRYN_FLOW_CELL_CLOSES)
    {
        const litryn_paragraph_optimizer_paragraph *p =
            (const litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
            b->result->paragraphs.length - 1;
        if (b->result->paragraphs.length != pi + 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (p->line_count)
        {
            const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
            const litryn_paragraph_flow_line *last = &ls[p->first_line + p->line_count - 1].flow;
            /* Its lowest line in that region: a split paragraph's longest lane's last. */
            litryn_layout_unit end = 0;
            for (size_t i = p->first_line; i < p->first_line + p->line_count; ++i)
            {
                const litryn_paragraph_flow_line *l = &ls[i].flow;
                const litryn_layout_unit bottom = l->block_start + l->above + l->below;
                end = l->region == last->region && bottom > end ? bottom : end;
            }
            end += litryn_paragraph_flow_spacing(f, pi).after;
            /* Above its region's footnote area (the row's carried notes). */
            if (last->region < f->region_count &&
                end > f->regions[last->region].extent - b->cursor.area)
            {
                b->table_overflow = true;
            }
        }
        const unsigned rows = litryn_paragraph_flow_row_span(f, pi);
        if (rows > 1)
        {
            /* A cell spanning rows: an end of the last row it spans. */
            TRY(span_open(b, b->cursor, rows));
        }
        else if (b->cursor.region > b->row_bottom.region ||
                 (b->cursor.region == b->row_bottom.region && b->cursor.used > b->row_bottom.used))
        {
            b->row_bottom = b->cursor;
        }
    }
    if (cell & LITRYN_FLOW_ROW_CLOSES)
    {
        /* Spanning cells whose last row this is end it no higher than themselves. */
        litryn_optimizer_span *open = b->spanning.data;
        for (size_t k = 0; k < b->spans;)
        {
            if (--open[k].rows)
            {
                ++k;
                continue;
            }
            const litryn_optimizer_cursor at = open[k].end;
            if (at.region > b->row_bottom.region ||
                (at.region == b->row_bottom.region && at.used > b->row_bottom.used))
            {
                b->row_bottom = at;
            }
            open[k] = open[--b->spans];
        }
        litryn_optimizer_cursor end = b->row_bottom;
        const litryn_layout_unit least = litryn_paragraph_flow_row_height(f, pi);
        if (least && end.region == b->row_top.region)
        {
            if (least > INT64_MAX - b->row_top.used)
            {
                return LITRYN_ERROR_LIMIT;
            }
            const litryn_layout_unit bottom = b->row_top.used + least;
            if (bottom > end.used)
            {
                end.used = bottom;
            }
            if (end.region < f->region_count && end.used > f->regions[end.region].extent - end.area)
            {
                b->table_overflow = true;
                end.used = f->regions[end.region].extent - end.area;
            }
        }
        const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
        const size_t lines = b->result->lines.length;
        if (f->note_count && b->note_rows == SIZE_MAX)
        {
            b->note_rows = b->row_line;
        }
        if (f->note_count && !b->spans && lines > b->note_rows)
        {
            /* The row's footnotes (litryn_paragraph_flow.note_bodies), referenced from any of its
             * cells, with those of the rows before it a cell spans into it, as one: below them in
             * their region's area, as a line's are below it; rows they do not fit beside, or that
             * would follow an unfinished carry, overflow. */
            size_t first = 0, last = 0;
            litryn_layout_unit demand = 0;
            const bool placeable = litryn_optimizer_note_demand(
                b, &end, ls[b->note_rows].selected.logical_start,
                ls[lines - 1].selected.consumed_boundary, &first, &last, &demand);
            b->note_rows = SIZE_MAX;
            if (end.region < f->region_count &&
                (!placeable || end.area > INT64_MAX - end.used ||
                 !litryn_optimizer_fits(b, end.region, end.used + end.area, demand)))
            {
                b->table_overflow = true;
            }
            else
            {
                litryn_optimizer_note_place(b, &end, first, last, demand);
            }
        }
        b->cursor = end;
        if (group->paragraph == b->row_first && b->row_top.region < f->region_count &&
            lines > b->row_line && ls[b->row_line].flow.region > b->row_top.region)
        {
            const size_t region = ls[b->row_line].flow.region;
            size_t at = b->row_line;
            while (at < lines && ls[at].flow.region == region)
            {
                ++at;
            }
            size_t *floors = b->floors.data;
            if (at == lines && group->paragraph < b->floors.length)
            {
                floors[group->paragraph] =
                    region > floors[group->paragraph] ? region : floors[group->paragraph];
                b->table_again = *group;
                b->table_redo = true;
                return LITRYN_OK;
            }
        }
        const unsigned char role = row_role(f, pi);
        const bool last = (cell & LITRYN_FLOW_TABLE_CLOSES) || row_role(f, pi + 1) != role;
        if (role == LITRYN_FLOW_ROW_BODY && b->table_reserve && end.region < f->region_count &&
            end.used + end.area > f->regions[end.region].extent - b->table_reserve)
        {
            b->table_overflow = true;
        }
        if (role != LITRYN_FLOW_ROW_BODY && last)
        {
            /* The header or footer rows' extent, when they stand in one region. */
            const litryn_optimizer_cursor top = b->table_rows_top;
            const litryn_layout_unit extent =
                end.region == top.region && !b->table_overflow ? end.used - top.used : 0;
            if (role == LITRYN_FLOW_ROW_HEADER)
            {
                /* Taller than a region from its top, or leaving no room in theirs beside the
                 * footer rows held back: no part could hold a body row. */
                b->table_header = extent;
                if ((!extent && !top.used && top.region < f->region_count) ||
                    (extent && b->table_reserve && end.region < f->region_count &&
                     b->table_reserve >= f->regions[end.region].extent - extent))
                {
                    b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_TABLE_ROWS;
                    b->report.paragraph = b->table_first;
                }
            }
            else if (b->table_continued && extent > b->table_reserve)
            {
                b->table_reserve = extent;
                b->table_again = b->table_group;
                b->table_redo = true;
            }
        }
        if ((cell & LITRYN_FLOW_TABLE_CLOSES) &&
            LITRYN_FLOW_HAS(f, table_spaces, LITRYN_FLOW_HAS_TABLE_SPACES) && !b->table_overflow &&
            !b->table_redo)
        {
            TRY(litryn_optimizer_flow_spacing(b, litryn_paragraph_flow_table_space(f, pi, 1)));
        }
    }
    return LITRYN_OK;
}

static litryn_result vertical(const litryn_paragraph_flow *f, const evaluated *e, size_t line,
                              litryn_paragraph_vertical *out, litryn_layout_unit *height)
{
    TRY(f->vertical(f->vertical_user, &e->composed.view, line, out));
    /* Both zero is a hanging list marker: it shares the next line's position. */
    if (out->above < 0 || out->below < 0 || out->ascent < 0 || out->ascent > out->above)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (out->above > INT64_MAX - out->below)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *height = out->above + out->below;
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
                                         .ascent = v.ascent};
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
        b->first_end != SIZE_MAX && start == b->breaks.paragraphs[c->line.paragraph].logical_start;
    if (indexed && b->fast && !forced_first &&
        (!b->uniform_flow || b->cap_lines || b->first_end != SIZE_MAX ||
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

static litryn_result wrap_room(const builder *b, size_t region, litryn_layout_unit top,
                               litryn_layout_unit height, wrap_band *out)
{
    const litryn_paragraph_flow *f = b->request->flow;
    *out = (wrap_band){.kind = WRAP_NONE, .below = top};
    const bool shaped = f && f->shaped && region < f->region_count && f->shaped[region];
    if (!f || (!f->wrap_count && !shaped) || region >= f->region_count)
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit full = f->regions[region].measure;
    const litryn_layout_unit band = height > 0 ? height : 1;
    /* The blocks meeting the band: one run of the list, which ascends by region. */
    size_t first = 0, end = 0;
    bool met = false, column = false;
    for (size_t i = 0; i < f->wrap_count; ++i)
    {
        const litryn_paragraph_wrap *w = &f->wraps[i];
        if (w->region != region)
        {
            if (w->region > region)
            {
                break;
            }
            first = end = i + 1;
            continue;
        }
        end = i + 1;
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
         * room it goes down one step, counted from the region's top. */
        TRY(f->room(f->room_user, region, top, height, room, &rooms));
        if (rooms > LITRYN_PARAGRAPH_STRETCHES)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        met = true;
        out->below = top - top % LITRYN_PARAGRAPH_ROOM_STEP + LITRYN_PARAGRAPH_ROOM_STEP;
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

bool litryn_optimizer_meets_wrap(const builder *b, size_t region, litryn_layout_unit top,
                                 litryn_layout_unit height)
{
    wrap_band band;
    /* A room's error is a meeting too: the caller refuses the move. */
    return wrap_room(b, region, top, height, &band) != LITRYN_OK || band.kind != WRAP_NONE;
}

/* Where a line of vertical `v`, composed at `measure`, its paragraph's line `ordinal`, stands
 * from `cursor`: at `top` (its grid place) in its band's first stretch,
 * opening a row when the band has more; or, a row being open, in the row's next stretch at its
 * baseline when the line's extents are within the row's (the row's band, so its stretches, being
 * the opening line's). WHERE_PLACE: at *top in stretch *seat of *count (a row's first line seat
 * zero; *measure its width less the line's indents); WHERE_ASK: compose it at *measure first;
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
    litryn_layout_unit top, measure, below;
    size_t seat, count;
} wrap_where;

static litryn_result where_line(const builder *b, const litryn_optimizer_cursor *cursor,
                                size_t ordinal, litryn_layout_unit top, litryn_paragraph_vertical v,
                                litryn_layout_unit measure, wrap_where *out)
{
    *out = (wrap_where){.action = WHERE_PLACE, .top = top, .measure = measure};
    const litryn_layout_unit full = cursor->region < b->request->flow->region_count
                                        ? b->request->flow->regions[cursor->region].measure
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
        const litryn_layout_unit width =
            band.stretches[2 * cursor->row_next + 1] - band.stretches[2 * cursor->row_next];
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
                                             .ascent = v.ascent};
        cursor->row_next = where->seat + 1 < where->count ? where->seat + 1 : 0;
        if (!cursor->row_next)
        {
            cursor->row_top = cursor->row_above = cursor->row_below = 0;
        }
        return LITRYN_OK;
    }
    cursor->used = where->top;
    TRY(advance_line(cursor, v, line));
    const bool open = where->count > 1;
    cursor->row_next = open ? 1 : 0;
    cursor->row_top = open ? where->top : 0;
    cursor->row_above = open ? v.above : 0;
    cursor->row_below = open ? v.below : 0;
    along_full(b, cursor);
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
        litryn_layout_unit height;
        TRY(vertical(f, e, 0, &kept.certified_vertical, &height));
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

/* A line of a plan composed before, placed from *cursor as flow_evaluate places a one-line edge
 * from there: `v` its vertical metrics, `measure` the measure it was composed at. *placed false,
 * and the cursor as it was, where that placement would compose it again (a region of another
 * measure) or decides what this one does not (a row, a wrap's band, footnotes). */
litryn_result litryn_optimizer_place_kept_line(builder *b, size_t paragraph, size_t ordinal,
                                               litryn_paragraph_vertical v,
                                               litryn_layout_unit measure,
                                               litryn_optimizer_cursor *cursor,
                                               litryn_paragraph_flow_line *line, bool *placed)
{
    *placed = false;
    const litryn_paragraph_flow *f = b->request->flow;
    if (!f || f->wrap_count || f->note_count || b->limited || cursor->row_next ||
        v.above > INT64_MAX - v.below)
    {
        return LITRYN_OK;
    }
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
        litryn_layout_unit top = at.used;
        TRY(litryn_optimizer_grid_top(b, paragraph, ordinal, at.region, at.used, v, &top));
        TRY(where_line(b, &at, ordinal, top, v, measure, &where));
        if (where.action != WHERE_PLACE || where.seat || where.count > 1)
        {
            return LITRYN_OK;
        }
        if (where.top > 0 && at.area > INT64_MAX - where.top)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (litryn_optimizer_fits(b, at.region, where.top + at.area, v.above + v.below))
        {
            break;
        }
        litryn_optimizer_next_region(b, &at);
    }
    TRY(place_line(b, &at, &where, v, line));
    *cursor = at;
    *placed = true;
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
    litryn_layout_unit height = 0;
    size_t notes_first = 0, notes_last = 0;
    litryn_layout_unit notes_demand = 0;
    const bool row_cell = litryn_paragraph_flow_cell(f, c->line.paragraph) != 0;
    /* Beside a wrap, the measure its stretch gives (zero: the region's), and how often it was
     * asked again at one place: a line's height is the same at every measure, so twice at most. */
    litryn_layout_unit wrapped = 0;
    unsigned asked = 0;
    wrap_where where = {0};
    litryn_optimizer_cut_cursor(b, c->line.paragraph, previous->lines, &cursor);
    for (;;)
    {
        /* A row's next stretch is tried before a full region is passed: the row is in it. */
        if (!cursor.row_next)
        {
            litryn_optimizer_skip_full(b, &cursor);
        }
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
            height = base.above + base.below; /* Certificates are range-checked. */
        }
        else
        {
            status = vertical(f, &e, 0, &base, &height);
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
        /* Its footnotes (litryn_paragraph_flow.note_bodies): it waits while a carry is
         * unfinished, else their demand stands below it in the region's area. */
        /* A table cell's notes are its row's (litryn_optimizer_table_close). */
        const bool placeable =
            row_cell || litryn_optimizer_note_demand(b, &cursor, e.lines[0].logical_start,
                                                     e.lines[0].consumed_boundary, &notes_first,
                                                     &notes_last, &notes_demand);
        if (notes_demand > INT64_MAX - height ||
            (where.top > 0 && cursor.area > INT64_MAX - where.top))
        {
            status = LITRYN_ERROR_LIMIT;
            break;
        }
        if (placeable &&
            litryn_optimizer_fits(b, cursor.region, where.top + cursor.area, height + notes_demand))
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
        litryn_paragraph_flow_line first;
        status = place_line(b, &cursor, &where, base, &first);
        if (status == LITRYN_OK)
        {
            litryn_optimizer_note_place(b, &cursor, notes_first, notes_last, notes_demand);
        }
        if (status == LITRYN_OK && e.count == 2)
        {
            const litryn_layout_unit measure = e.lines[0].max_inline_advance;
            litryn_layout_unit wrapped_following = 0;
            unsigned asked_following = 0;
            for (;;)
            {
                if (!cursor.row_next)
                {
                    litryn_optimizer_skip_full(b, &cursor);
                }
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
                    status = vertical(f, &e, 0, &check, &height);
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
                status = vertical(f, &e, 1, &extra, &height);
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
                size_t second_first = 0, second_last = 0;
                litryn_layout_unit second_demand = 0;
                const bool second_placeable =
                    row_cell ||
                    litryn_optimizer_note_demand(b, &cursor, e.lines[1].logical_start,
                                                 e.lines[1].consumed_boundary, &second_first,
                                                 &second_last, &second_demand);
                if (second_demand > INT64_MAX - height || cursor.area > INT64_MAX - second.top)
                {
                    status = LITRYN_ERROR_LIMIT;
                    break;
                }
                if (second_placeable &&
                    litryn_optimizer_fits(b, cursor.region, second.top + cursor.area,
                                          height + second_demand))
                {
                    status = place_line(b, &cursor, &second, extra, &e.flow[1]);
                    if (status == LITRYN_OK)
                    {
                        litryn_optimizer_note_place(b, &cursor, second_first, second_last,
                                                    second_demand);
                    }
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
static bool flow_retirement_applies(const builder *b, size_t paragraph)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    if (!q->flow || b->options.complete_traversal || b->forced.length || q->expansion_policy ||
        q->tracking_policy || q->fitting || q->line_oriented || !litryn_optimizer_fast_widening(b))
    {
        return false;
    }
    /* Beside a text wrap too: every line of one height has one band from its start, so one
     * interval, which a longer line only overflows further. Lines of other heights (inline
     * objects) may fall elsewhere, at most as wide as the widest region (flow_widest), except in a
     * shaped frame, whose room follows a line's height: those are left to the window of lines.
     * Without either bound every start stays open to the paragraph's end and each pair of its
     * breaks is composed. */
    bool shaped = false;
    for (size_t i = 0; q->flow->shaped && i < q->flow->region_count; ++i)
    {
        shaped |= q->flow->shaped[i];
    }
    return !shaped || litryn_optimizer_fast_uniform_vertical(b, paragraph);
}

/* The widest measure a line `ordinal` of the paragraph has in any region of the flow, beside a
 * wrap or not: a line of another height than one that overflowed may fall anywhere past it. */
static litryn_layout_unit flow_widest(const builder *b, size_t ordinal)
{
    const litryn_paragraph_flow *f = b->request->flow;
    size_t widest = 0;
    for (size_t i = 1; i < f->region_count; ++i)
    {
        widest = f->regions[i].measure > f->regions[widest].measure ? i : widest;
    }
    return region_measure(b, widest, ordinal);
}

/* Glyph scaling or letter spacing with lines of unequal measures (per-line measures, or a flow's
 * regions, wraps or shaped frames), which no retirement bounds: searched in the window of lines.
 * Decided from the request alone, so the reference build, the interactive search and the complete
 * traversal keep the same states (PARAGRAPH_OPTIMIZATION "Window of lines"). */
static bool scaled_unequal(const litryn_paragraph_optimizer_request *q)
{
    if (!q->expansion_policy && !q->tracking_policy)
    {
        return false;
    }
    for (size_t i = 1; i < q->line_measure_count; ++i)
    {
        if (q->line_measures[i] != q->line_measures[0])
        {
            return true;
        }
    }
    const litryn_paragraph_flow *f = q->flow;
    bool unequal = f && f->wrap_count;
    for (size_t i = 0; f && !unequal && i < f->region_count; ++i)
    {
        unequal = f->regions[i].measure != f->regions[0].measure || (f->shaped && f->shaped[i]);
    }
    return unequal;
}

static bool flow_retirement_point(const builder *b, const candidate *c)
{
    return !c->mandatory && !c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
           c->line.end == LITRYN_LINEFLOW_SOFT_WRAP &&
           litryn_optimizer_opportunity(b, c).safety == LITRYN_LINEBREAK_SHAPE_SAFE;
}

/* A paragraph's window (builder.window): from its incoming cursor on, every place where a line
 * has its region's measure, that of the cursor's region, and meets no wrap. It ends at the first
 * region of another measure (window_end, window_limit zero), or at the top of the first wrap
 * block, in a region of that measure, that a line from there could meet (window_end its region,
 * window_limit its top); past the last region when neither comes (window_end region_count). It
 * holds in a flow whose line placement is a region's lines one after another, each going to the
 * next region when it does not fit, footnote areas at their regions' feet: no grid, table cells,
 * lanes, span, drop cap, forced first line, balancing trial or per-line measures. In it a line's
 * measure is the same wherever it stands, so a state's future does not depend on its cursor while
 * no path leaves it: footnotes only move where its lines stand, never what they are. */
static bool window_eligible(const builder *b, const litryn_optimizer_cursor *at)
{
    const litryn_paragraph_flow *f = b->request->flow;
    return f && b->fast && b->indexed_flow && !b->forced.length && !b->forced_capture &&
           !b->limited && !b->cap_lines && b->first_end == SIZE_MAX && !b->split_lanes &&
           !b->span_measure && !b->request->line_measure_count && !f->grid_count &&
           !f->first_kinds && !f->cell_count &&
           !(b->has_stable_region && at->region >= b->stable_region);
}

static void window_open(builder *b, const litryn_optimizer_cursor *at)
{
    const litryn_paragraph_flow *f = b->request->flow;
    b->window = false;
    b->window_height = 0;
    /* Beside a wrap or not: a story of unequal measures and no wrap composes each paragraph inside
     * one measure in its window; one whose bound leaves the window (window_holds) is searched again
     * in full (PARAGRAPH_OPTIMIZATION "Certified vertical metrics"). */
    if (!f || !b->fast || !b->indexed_flow || b->forced.length || b->forced_capture || b->limited ||
        b->cap_lines || b->first_end != SIZE_MAX || b->split_lanes || b->span_measure ||
        b->request->line_measure_count || f->grid_count || f->first_kinds || f->cell_count ||
        at->region >= f->region_count || (b->has_stable_region && at->region >= b->stable_region))
    {
        return;
    }
    const litryn_layout_unit measure = f->regions[at->region].measure;
    size_t end = at->region, w = 0;
    litryn_layout_unit limit = 0;
    for (; end < f->region_count; ++end)
    {
        if (f->regions[end].measure != measure)
        {
            break;
        }
        if (f->shaped && f->shaped[end])
        {
            limit = 0; /* A shaped frame's region: every line there asks its room. */
            break;
        }
        /* The blocks a line from here could meet: in the cursor's region, those reaching below
         * it. Ascending by region; the least top among them. */
        const litryn_layout_unit floor = end == at->region ? at->used : 0;
        bool met = false;
        for (; w < f->wrap_count && f->wraps[w].region <= end; ++w)
        {
            const litryn_paragraph_wrap *block = &f->wraps[w];
            if (block->region == end && block->bottom > floor && (!met || block->top < limit))
            {
                limit = block->top;
                met = true;
            }
        }
        if (met)
        {
            break;
        }
    }
    if (end == at->region && limit <= at->used)
    {
        return; /* A block at the cursor itself, or another measure there. */
    }
    b->window = true;
    b->window_first = at->region;
    b->window_end = end;
    b->window_limit = end < f->region_count && f->regions[end].measure == measure ? limit : 0;
}

/* Whether the windowed search's best complete state is the full search's. Lines no taller than
 * the tallest evaluated, `room` of them, placed from the incoming cursor as the flow places
 * lines (to the next region when one does not fit), stay in the window, and so does any path of
 * at most that many such lines, since a line no taller and a cursor no further end no further.
 * Beside footnotes each region is taken as holding the most its area can while the paragraph is
 * placed (a line fits where it would fit beside that area, and a line waiting for a carry meets a
 * region whose carry did not fit, so one no line fits in either), so those lines stand no
 * earlier than the flow places any path of as many lines no taller. Every line adds at least the
 * line penalty squared to a state's score, so a path of more lines scores at least (room + 1) times
 * that. When the best state adds no overflow and scores less, every path at least as good has at
 * most `room` lines and stays in the window, where a line's measure, and so its evaluation, does
 * not depend on its cursor: a state merged away for a better one there is followed by the same
 * lines from that one, which stay in the window too, and the merged search's best is the full
 * search's (beside footnotes only a strictly better one before the cursor, or one at the same
 * cursor, takes another's place: litryn_optimizer_admit). Otherwise the paragraph is searched again
 * without the window. Past the last region is in the window only when the last region is. */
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

static bool window_holds(builder *b, const state *best, const state *root, size_t end)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (best->overflow != root->overflow || best->score < root->score ||
        (best->score == root->score && best->parts < root->parts))
    {
        return false;
    }
    const litryn_u64 penalty = b->request->scoring.line_penalty;
    /* A line's demerits are at least this, a balanced paragraph's its balance too. */
    const litryn_u64 least =
        penalty * penalty + (b->request->scoring.balance && b->request->start_aligned
                                 ? LITRYN_PARAGRAPH_BALANCE_DEMERITS
                                 : 0);
    if (!least)
    {
        return false;
    }
    /* The lines of the tallest height that stay in the window, enough to cover the score (its
     * 65536ths taken as a whole demerit). */
    const litryn_u64 whole = best->score - root->score;
    const litryn_u64 needed =
        whole / least + 1 + (best->parts > root->parts && whole % least == least - 1);
    const litryn_layout_unit h = b->window_height;
    const litryn_layout_unit band = h > 0 ? h : 1; /* A line's band meeting a wrap. */
    /* Beside footnotes, each region as if its area held the most it can while the paragraph is
     * placed: a line fits there only if it does so (litryn_optimizer_note_bound). */
    const litryn_layout_unit notes = litryn_optimizer_note_bound(b, &root->cursor, end);
    litryn_optimizer_cursor at = root->cursor;
    for (litryn_u64 k = 0; k < needed; ++k)
    {
        for (;;)
        {
            if (at.region >= f->region_count)
            {
                if (b->window_end != f->region_count)
                {
                    return false;
                }
                break;
            }
            if (at.region > b->window_end ||
                (at.region == b->window_end && band > b->window_limit - at.used))
            {
                return false; /* Past the window, or meeting its block's top. */
            }
            litryn_layout_unit extent = litryn_optimizer_region_extent(b, at.region);
            const litryn_layout_unit held =
                at.region == root->cursor.region ? root->cursor.area : 0;
            extent = notes > extent || held > extent - notes ? 0 : extent - notes - held;
            if (at.used < extent && h <= extent - at.used)
            {
                break;
            }
            ++at.region;
            at.used = 0;
        }
        if (at.region < f->region_count)
        {
            at.used += h;
        }
    }
    return true;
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
    const bool one_height =
        retire && litryn_optimizer_fast_uniform_vertical(b, candidates[first].line.paragraph);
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
        !b->forced.length && !b->window && !b->relaxed &&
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
                              .fast_records = edge.fast,
                              .expansion_range = edge.expansion_range,
                              .prepared = edge.prepared,
                              .prepared_use = edge.prepared_use};
                if (b->window)
                {
                    for (size_t k = 0; k < edge.count && k < 2; ++k)
                    {
                        const litryn_layout_unit h = edge.flow[k].above + edge.flow[k].below;
                        b->window_height = h > b->window_height ? h : b->window_height;
                    }
                }
                litryn_result status = LITRYN_OK;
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
                    const litryn_layout_unit widest =
                        one_height ? set : flow_widest(b, previous.lines);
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
    if (b->window || b->relaxed)
    {
        /* A window that holds is the full search; otherwise its best real path bounds that
         * search, as a relaxed search's does. */
        const state *best = best_terminal(b, last);
        if (!b->window || !best ||
            !window_holds(b, best, &root, candidates[last].line.consumed_boundary))
        {
            if (best)
            {
                b->bounded = true;
                b->bound_overflow = best->overflow;
                b->bound_score = best->score;
                b->bound_parts = best->parts;
            }
            *escaped = true;
            return LITRYN_OK;
        }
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
    /* In a window its states merge; a path that might have left it sends the paragraph to the
     * search in full, which keeps them apart. A relaxed search first finds one real path, whose
     * overflow and score bound the window's search as they bound the full one: a state worse than
     * both is on no path better than it. Without that bound a window holding lines of many heights
     * (inline objects) keeps a state for each place they reach, however many short lines got it
     * there. */
    window_open(b, &summary->cursor);
    const bool windowed = b->window;
    b->report.interactive.window_paragraphs += windowed;
    b->bounded = false;
    b->window = false;
    b->relaxed = windowed || window_eligible(b, &summary->cursor);
    const bool retire =
        flow_retirement_applies(b, ((const candidate *)b->candidates.data)[first].line.paragraph);
    for (;;)
    {
        bool unreached = false, escaped = false;
        litryn_result status = LITRYN_OK;
        if (retire)
        {
            status = exact_search(b, first, last, start, summary, paragraph, true, false,
                                  &unreached, &escaped);
        }
        if (status == LITRYN_OK && !escaped && retire && unreached &&
            b->pass < LITRYN_OPTIMIZER_PASS_ANY)
        {
            /* Retirement stops only lines that overflow, which these passes refuse. */
            status = litryn_optimizer_finish_segment(b, last, summary);
        }
        else if (status == LITRYN_OK && !escaped && (!retire || unreached))
        {
            /* Protrusion in a flow, which flow retirement does not cover, glyph scaling or
             * letter spacing across unequal measures and a paragraph whose overflow retirement
             * found unavoidable are searched in the window of lines. Without a flow this is the
             * reference build, which searches a protruded paragraph in full: it defines what the
             * uniform route's width retirement must select. */
            status = exact_search(b, first, last, start, summary, paragraph, false,
                                  retire || (b->request->fitting && b->request->flow) ||
                                      scaled_unequal(b->request),
                                  &unreached, &escaped);
        }
        if (status != LITRYN_OK || !escaped)
        {
            b->window = b->relaxed = b->bounded = false;
            return status;
        }
        if (windowed && b->relaxed)
        {
            b->relaxed = false;
            b->window = true; /* window_open's, which the relaxed search left as it was. */
            continue;
        }
        b->report.interactive.window_escapes += b->window;
        b->report.interactive.bounded_paragraphs += b->bounded;
        b->window = b->relaxed = false;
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
                                         litryn_optimizer_exact_segment, out, NULL, NULL);
}
