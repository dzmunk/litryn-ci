#include "paragraph_optimizer_internal.h"

typedef litryn_optimizer_builder builder;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* A region's extent; in a balancing trial a balanced column's is the trial's (limit_extent). */
static litryn_layout_unit region_extent(const builder *b, size_t region)
{
    return b->limited && region >= b->limit_first && region < b->limit_end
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
    if (paragraph >= b->cuts.length)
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
    litryn_layout_unit total = 0;
    litryn_layout_unit tallest = 0;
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
 * (litryn_optimizer_note_fits), and a part is as many lines as fit above their own notes. Every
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
        const litryn_paragraph_vertical opening = {.above = ls[at].flow.above,
                                                   .below = ls[at].flow.below,
                                                   .ascent = ls[at].flow.ascent,
                                                   .leading = ls[at].flow.leading};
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
        litryn_note_claim claim;
        const bool opens = !b->cursor.used;
        bool whole;
        TRY(litryn_optimizer_note_fits(b, &b->cursor, top, band, ls[at].selected.logical_start,
                                       ls[end - 1].selected.consumed_boundary, opens, &claim,
                                       &whole));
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
                    if (litryn_optimizer_note_claimed(b, &b->cursor, ls[at].selected.logical_start,
                                                      ls[at + count - 1].selected.consumed_boundary,
                                                      kept, &claim) &&
                        claim.demand <= INT64_MAX - top - held &&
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
                claim = (litryn_note_claim){0};
            }
        }
        const size_t placed = fill_lanes(b, at, end, lanes, region, top, held + claim.demand, whole,
                                         band, count, true);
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
            litryn_optimizer_note_place(b, &b->cursor, &claim);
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
        /* A footnote area stays with the region it is in: the floor's region opens without it. */
        while (b->cursor.region < litryn_paragraph_flow_start_region(f, pi))
        {
            litryn_optimizer_next_region(b, &b->cursor);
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
            const litryn_layout_unit extent =
                litryn_paragraph_flow_region(f, b->cursor.region).extent;
            if ((b->table_header && b->table_header >= extent) ||
                b->table_reserve >= extent - b->table_header)
            {
                b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_TABLE_ROWS;
                b->report.paragraph = b->table_first;
                return LITRYN_OK;
            }
            if (!b->feet.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ((litryn_optimizer_foot *)b->feet.data)[b->feet.length - 1].repeated = b->table_reserve;
            b->cursor.used = b->table_header;
            b->table_continued = true;
        }
        b->row_top = b->row_bottom = b->cursor;
        b->row_first = pi;
        b->row_line = b->result->line_count;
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
        b->turn_line = b->result->line_count;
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
        for (size_t i = b->turn_line; i < b->result->line_count; ++i)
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
            end.used > litryn_paragraph_flow_region(f, end.region).extent - b->turn_top.area)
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
        if (litryn_optimizer_paragraph_count(b->result) != pi + 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (p->line_count)
        {
            const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
            const size_t first = litryn_optimizer_active_index(b->result, p->first_line);
            const litryn_paragraph_flow_line *last = &ls[first + p->line_count - 1].flow;
            /* Its lowest line in that region: a split paragraph's longest lane's last. */
            litryn_layout_unit end = 0;
            for (size_t i = first; i < first + p->line_count; ++i)
            {
                const litryn_paragraph_flow_line *l = &ls[i].flow;
                const litryn_layout_unit bottom = l->block_start + l->above + l->below;
                end = l->region == last->region && bottom > end ? bottom : end;
            }
            end += litryn_paragraph_flow_spacing(f, pi).after;
            /* Above its region's footnote area (the row's carried notes). */
            if (last->region < f->region_count &&
                end > litryn_paragraph_flow_region(f, last->region).extent - b->cursor.area)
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
            if (end.region < f->region_count &&
                end.used > litryn_paragraph_flow_region(f, end.region).extent - end.area)
            {
                b->table_overflow = true;
                end.used = litryn_paragraph_flow_region(f, end.region).extent - end.area;
            }
        }
        const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
        const size_t lines = b->result->line_count;
        const litryn_optimizer_foot foot = {.end = lines, .used = end.used};
        TRY(litryn_vector_append(&b->feet, &foot, 1));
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
            litryn_note_claim claim;
            bool fits;
            const bool opens =
                !group->line || ls[group->line - 1].flow.region != ls[group->line].flow.region;
            TRY(litryn_optimizer_note_fits(
                b, &end, end.used, 0, ls[b->note_rows].selected.logical_start,
                ls[lines - 1].selected.consumed_boundary, opens, &claim, &fits));
            b->note_rows = SIZE_MAX;
            if (fits)
            {
                litryn_optimizer_note_place(b, &end, &claim);
            }
            else
            {
                b->table_overflow = true;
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
            end.used + end.area >
                litryn_paragraph_flow_region(f, end.region).extent - b->table_reserve)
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
                     b->table_reserve >=
                         litryn_paragraph_flow_region(f, end.region).extent - extent))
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
