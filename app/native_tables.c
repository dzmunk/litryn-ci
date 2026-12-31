/* A table's paint and repeated rows from its placed lines. */
#include "native_edit_order.h"
#include "native_layout_inputs.h"
#include "page_moves.h"
#include "text_object_place.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* One painted part per column, with paint records in drawing order. */
typedef struct table_part_start
{
    size_t line, first, count;
} table_part_start;

/* Immutable after collection. Lines count from the table's first placed
 * line. Pages are local to the text and can only move to their own page. */
typedef struct table_row
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector boxes, table_paints, starts, table_bands, table_repeats;
    litryn_stop_table stops;
} table_row;

/* Append one table part's paint: `box`, masked to its fill (paint 1), its stroke (2) or both. */
static litryn_result table_part(table_row *p, const litryn_stop_table *from,
                                const litryn_paragraph_box *box, unsigned paint,
                                const litryn_layout_unit rect[4])
{
    litryn_paragraph_box copy = *box;
    copy.paint.paints &= (unsigned char)((paint & 1 ? LITRYN_PUBLISHING_FILLED : 0u) |
                                         (paint & 2 ? LITRYN_PUBLISHING_STROKED : 0u));
    if (!(paint & 2))
    {
        copy.edged = false;
        copy.edges = (litryn_publishing_stroke_edges){0};
    }
    if (!copy.paint.paints || rect[0] >= rect[2] || rect[1] >= rect[3])
    {
        return LITRYN_OK;
    }
    TRY(litryn_paragraph_box_translate(&copy, &p->stops, from));
    const litryn_paragraph_box *copies = p->boxes.data;
    size_t at = 0;
    while (at < p->boxes.length && !litryn_paragraph_box_equal(&copies[at], &copy))
    {
        ++at;
    }
    if (at == p->boxes.length)
    {
        TRY(litryn_vector_append(&p->boxes, &copy, 1));
    }
    const litryn_native_table_paint record = {.box = at,
                                              .rect = {rect[0], rect[1], rect[2], rect[3]}};
    return litryn_vector_append(&p->table_paints, &record, 1);
}

/* A rule's part (table_part's stroke), its gradient spanning `whole`, the table's box (LANGUAGE
 * §5: a gradient spans its object's bounding box, and a rule's object is its table). */
static litryn_result table_rule_part(table_row *p, const litryn_stop_table *from,
                                     const litryn_paragraph_box *rule,
                                     const litryn_layout_unit rect[4],
                                     const litryn_layout_unit whole[4])
{
    const size_t before = p->table_paints.length;
    TRY(table_part(p, from, rule, 2, rect));
    if (p->table_paints.length > before)
    {
        litryn_native_table_paint *last =
            (litryn_native_table_paint *)p->table_paints.data + before;
        memcpy(last->span, whole, sizeof(last->span));
    }
    return LITRYN_OK;
}

/* A rule (LANGUAGE §8, `row-rule`, `column-rule`) as one edge of a box: 1 right, 2 bottom. */
static litryn_paragraph_box table_rule_box(const litryn_paragraph_box *base,
                                           const litryn_publishing_stroke_edge *rule, unsigned edge)
{
    litryn_paragraph_box box = *base;
    box.paint.paints = LITRYN_PUBLISHING_STROKED;
    box.parts.corner.corner = (litryn_publishing_corner){0};
    box.edged = true;
    box.edges = (litryn_publishing_stroke_edges){.written = (unsigned char)(1u << edge)};
    box.edges.edge[edge] = *rule;
    return box;
}

/* One placed row of a table (LANGUAGE §8): its paragraphs [first, end), and its top and bottom
 * as layout placed it. */
typedef struct placed_row
{
    size_t first, end;
    litryn_layout_unit top, bottom;
    bool header, footer;
} placed_row;

/* The row whose first paragraph is `first`, of paragraphs before `end`, as layout placed it: a
 * cell starts its inset above its first line and ends its inset below its last; the row is its
 * tallest cell or its least height, cells spanning rows apart; its first cell that spans no rows,
 * aligned to the center or bottom, sat that much lower. A cell spanning rows down to it may make
 * it deeper (collect_table). `lines` holds each paragraph's first and last display line. */
/* Where layout placed display line `line`, a nudge it stands moved by taken back
 * (litryn_glyph_geometry_line.nudge): a table is measured from its lines' places, so a nudged
 * caption in a cell moves no row, and a table's own nudge moves its paint once (paint_table). */
static litryn_layout_unit placed_top(const litryn_text_display_view *d, size_t line)
{
    return litryn_text_display_line_placed(d, line)->block_start -
           litryn_text_display_line_placed(d, line)->nudge[1];
}

/* Its paragraph's drop cap may reach below it (litryn_glyph_geometry_line.rest). */
static litryn_layout_unit placed_bottom(const litryn_text_display_view *d, size_t line)
{
    const litryn_glyph_geometry_line *placed = litryn_text_display_line_placed(d, line);
    return placed->block_end - placed->nudge[1] + placed->rest;
}

/* Where layout placed the lowest of display lines [first, last]: a split paragraph's longest
 * lane's last line, not its last line (LANGUAGE "Where blocks stand"). */
static litryn_layout_unit placed_lowest(const litryn_text_display_view *d, size_t first,
                                        size_t last)
{
    litryn_layout_unit lowest = placed_bottom(d, last);
    for (size_t line = first; line < last; ++line)
    {
        const litryn_layout_unit bottom = placed_bottom(d, line);
        lowest = bottom > lowest ? bottom : lowest;
    }
    return lowest;
}

static litryn_line_box placed_box(const litryn_text_display_view *d, size_t line)
{
    litryn_line_box box = litryn_text_display_line_box(d, line);
    box.left -= litryn_text_display_line_placed(d, line)->nudge[0];
    box.right -= litryn_text_display_line_placed(d, line)->nudge[0];
    box.top -= litryn_text_display_line_placed(d, line)->nudge[1];
    box.bottom -= litryn_text_display_line_placed(d, line)->nudge[1];
    return box;
}

/* A cell's content beyond its lines' extent, above and below: its insets, and a paragraph box's
 * where a run of its paragraphs opens the cell or closes it (LANGUAGE "Where blocks stand"). */
static litryn_result cell_reach(const litryn_text_itemization_view *iv, const table_place *cell,
                                size_t first, size_t last, litryn_layout_unit reach[2])
{
    litryn_layout_unit sides[4] = {0};
    bool opens = false, closes = false;
    reach[0] = cell->inset[0];
    reach[1] = cell->inset[2];
    TRY(litryn_input_paragraph_box_sides(iv, first, sides, &opens, &closes));
    reach[0] += opens ? sides[0] : 0;
    memset(sides, 0, sizeof(sides));
    TRY(litryn_input_paragraph_box_sides(iv, last, sides, &opens, &closes));
    reach[1] += closes ? sides[2] : 0;
    return LITRYN_OK;
}

/* A paragraph's first and last display lines. SIZE_MAX when none placed. */
typedef struct table_span
{
    size_t first, last;
} table_span;

typedef struct table_lines
{
    const table_span *spans;
    size_t first;
} table_lines;

static table_span span_of(const table_lines *lines, size_t i)
{
    return lines->spans[i - lines->first];
}

static litryn_result measure_row(const litryn_text_itemization_view *iv,
                                 const litryn_text_display_view *d, size_t first, size_t end,
                                 const table_lines *lines, const litryn_vector *measure,
                                 placed_row *out)
{
    table_place place;
    TRY(litryn_input_table_place_of(iv, first, measure, &place));
    litryn_layout_unit least = 0;
    if (place.row->min_height.absolute.numerator)
    {
        TRY(litryn_layout_from_length(place.row->min_height, &least));
    }
    litryn_layout_unit tallest = 0;
    litryn_layout_unit first_height = 0;
    unsigned char first_align = 0;
    litryn_layout_unit first_top = 0;
    bool measured = false;
    size_t at = first;
    while (at < end)
    {
        table_place cell;
        TRY(litryn_input_table_place_of(iv, at, measure, &cell));
        if (cell.row != place.row)
        {
            break;
        }
        size_t last = at;
        while (last + 1 < end)
        {
            table_place next;
            TRY(litryn_input_table_place_of(iv, last + 1, measure, &next));
            if (!litryn_input_same_cell(&cell, &next))
            {
                break;
            }
            ++last;
        }
        litryn_layout_unit reach[2];
        TRY(cell_reach(iv, &cell, at, last, reach));
        const litryn_layout_unit cell_top = placed_top(d, span_of(lines, at).first) - reach[0];
        /* A quarter-turned cell's lines lie across it: it stands its measure (the length its lines
         * turn in, on each of them) and its insets deep. */
        const litryn_layout_unit cell_height =
            cell.cell && (cell.cell->turn & 1u)
                ? litryn_text_display_line_placed(d, span_of(lines, at).first)->turn_measure +
                      cell.inset[0] + cell.inset[2]
                : placed_lowest(d, span_of(lines, last).first, span_of(lines, last).last) +
                      reach[1] - cell_top;
        /* A cell spanning rows stands down to its last row's foot: not this row's measure. */
        if (!(cell.cell && cell.cell->row_span > 1))
        {
            if (!measured)
            {
                first_top = cell_top;
                first_height = cell_height;
                first_align = cell.align;
                measured = true;
            }
            tallest = cell_height > tallest ? cell_height : tallest;
        }
        at = last + 1;
    }
    const litryn_layout_unit height = least > tallest ? least : tallest;
    const litryn_layout_unit room = height - first_height;
    const litryn_layout_unit top = first_top - (first_align == 2   ? room
                                                : first_align == 1 ? room / 2
                                                                   : 0);
    *out = (placed_row){.first = first,
                        .end = at,
                        .top = top,
                        .bottom = top + height,
                        .header = place.row->header,
                        .footer = place.row->footer};
    return LITRYN_OK;
}

/* The last row of a part, `count` rows as painted, that a cell of its row `r` spans `rows_spanned`
 * from: the rows after it there up to that one, or the last before a break or a repeated row. */
static size_t span_foot(const placed_row *rows, size_t count, size_t r, unsigned rows_spanned)
{
    size_t down = r;
    while (down + 1 < count && down + 1 - r < rows_spanned &&
           rows[down + 1].first == rows[down].end)
    {
        ++down;
    }
    return down;
}

/* Which row of its table, from zero, paragraph `first` opens. */
static size_t row_number(const litryn_text_itemization_view *iv, size_t first)
{
    litryn_typography_cursor own = {0};
    return litryn_typography_row_number(iv->contexts, iv->near ? &iv->near->contexts : &own,
                                        litryn_text_paragraph_get(iv, first).context);
}

/* One part of a table as layout placed it, rows [rows, + count) all in the column of display line
 * `anchor`, its first, header and footer rows repeated there included: its parts in paint order,
 * the table's fill, rows' fills (each over its alternate fill), cells' fills, the inner rules,
 * cells', rows' and the table's strokes. Each part is drawn as a whole table: its fill, outer
 * stroke and corners close where it breaks; a row rule stands between its rows. `edges` holds its
 * columns' edges where it writes its widths (NULL: none written), `written` a row's cells'
 * records while it is painted. */
static litryn_result paint_table(table_row *p, const litryn_vector *measure,
                                 const litryn_text_itemization_view *iv,
                                 const litryn_text_display_view *d, const placed_row *rows,
                                 size_t count, size_t anchor, litryn_layout_unit *edges,
                                 litryn_vector *written)
{
    const litryn_stop_table *from = litryn_typography_stop_lists(iv->typography);
    /* Resolved as layout resolved it: against the thread's narrowest column, or its span's, from
     * this column's left. */

    table_place place;
    TRY(litryn_input_table_place_of(iv, rows[0].first, measure, &place));
    const litryn_table *t = place.table;
    litryn_native_table_grid grid;
    TRY(litryn_native_table_columns(t, place.widths, place.measure, &grid));
    if (grid.widths)
    {
        TRY(litryn_native_table_edges(&grid, edges));
    }
    const litryn_layout_unit left = grid.left;
    litryn_layout_unit right;
    TRY(litryn_input_table_edge(&grid, t->columns, &right));
    /* The cell line includes the table's horizontal nudge and its page side.
     * Its rows already include the vertical nudge (collect_table). */
    const litryn_layout_unit x0 = litryn_text_display_line_box(d, anchor).left + left;
    const litryn_layout_unit x1 = x0 + right;
    const litryn_layout_unit whole[4] = {x0, rows[0].top, x1, rows[count - 1].bottom};
    TRY(table_part(p, from, &t->box, 1, whole));
    /* The rows' fills, then the cells' (so a cell spanning rows covers them), then the rules and
     * strokes. */
    for (unsigned pass = 0; pass < 3; ++pass)
    {
        for (size_t r = 0; r < count; ++r)
        {
            TRY(litryn_input_table_place_of(iv, rows[r].first, measure, &place));
            const litryn_table_part *row = place.row;
            const litryn_layout_unit band[4] = {x0, rows[r].top, x1, rows[r].bottom};
            if (pass == 0)
            {
                /* Under its own fill the alternate one: every other body row's, counted in the
                 * table from its first, so across breaks. */
                const bool alternates = t->alternating && !row->header && !row->footer &&
                                        (row_number(iv, rows[r].first) - t->header_rows) % 2 == 1;
                TRY(alternates ? table_part(p, from, &t->alternate, 1, band) : LITRYN_OK);
                TRY(table_part(p, from, &row->box, 1, band));
                continue;
            }
            /* Its cells' records, from the row's paragraphs: a written cell's own, a bare cell's
             * its row's shared one, an empty bare cell's too. */
            const litryn_table_part *bare = litryn_table_bare(&place.in, row);
            litryn_vector_clear(written);
            for (unsigned k = 0; k < row->cells; ++k)
            {
                TRY(litryn_vector_append(written, &bare, 1));
            }
            const litryn_table_part **own = written->data;
            for (size_t i = rows[r].first; i < rows[r].end; ++i)
            {
                table_place cell;
                TRY(litryn_input_table_place_of(iv, i, measure, &cell));
                if (cell.cell && cell.ordinal < row->cells)
                {
                    own[cell.ordinal] = cell.cell;
                }
            }
            /* Its cells' boxes: fills, then the inner rules and strokes. A cell spanning rows
             * stands down to its last row's foot. */
            const litryn_table_cell *cells = litryn_table_row_cells(&place.in, row);
            for (unsigned k = 0; k < row->cells; ++k)
            {
                const unsigned start = cells[k].column;
                const unsigned end = start + cells[k].span;
                const size_t down = own[k] ? span_foot(rows, count, r, own[k]->row_span) : r;
                litryn_layout_unit left_edge;
                litryn_layout_unit right_edge;
                TRY(litryn_input_table_edge(&grid, start, &left_edge));
                TRY(litryn_input_table_edge(&grid, end, &right_edge));
                const litryn_layout_unit rect[4] = {x0 + left_edge, rows[r].top, x0 + right_edge,
                                                    rows[down].bottom};
                if (pass == 2 && t->column_rule && end < t->columns)
                {
                    const litryn_paragraph_box rule = table_rule_box(&t->box, &t->rules[1], 1);
                    TRY(table_rule_part(p, from, &rule, rect, whole));
                }
                if (own[k])
                {
                    TRY(table_part(p, from, &own[k]->box, pass, rect));
                }
            }
            if (pass == 2 && t->row_rule && r + 1 < count)
            {
                /* Between this row and the next, but across a cell spanning both. */
                table_place below;
                TRY(litryn_input_table_place_of(iv, rows[r + 1].first, measure, &below));
                const litryn_paragraph_box rule = table_rule_box(&t->box, &t->rules[0], 2);
                /* Each run of columns the next row's own cells stand in, side by side. */
                const litryn_table_cell *next = litryn_table_row_cells(&below.in, below.row);
                for (unsigned k = 0; k < below.row->cells;)
                {
                    const unsigned c = next[k].column;
                    unsigned e = c + next[k++].span;
                    while (k < below.row->cells && next[k].column == e)
                    {
                        e += next[k++].span;
                    }
                    litryn_layout_unit from_edge;
                    litryn_layout_unit to_edge;
                    TRY(litryn_input_table_edge(&grid, c, &from_edge));
                    TRY(litryn_input_table_edge(&grid, e, &to_edge));
                    const litryn_layout_unit run[4] = {x0 + from_edge, rows[r].top, x0 + to_edge,
                                                       rows[r].bottom};
                    TRY(table_rule_part(p, from, &rule, run, whole));
                }
            }
        }
    }
    for (size_t r = 0; r < count; ++r)
    {
        TRY(litryn_input_table_place_of(iv, rows[r].first, measure, &place));
        const litryn_layout_unit band[4] = {x0, rows[r].top, x1, rows[r].bottom};
        TRY(table_part(p, from, &place.row->box, 2, band));
    }
    return table_part(p, from, &t->box, 2, whole);
}

/* A cell spanning rows as layout placed it: the last row it spans, its top (its first row's) and
 * its depth. */
typedef struct span_down
{
    size_t last;
    litryn_layout_unit top, height;
} span_down;

/* Whether two display lines stand in one column: its box, page and frame. */
static bool one_column(litryn_line_box a, litryn_line_box b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
           a.page == b.page && a.frame == b.frame;
}

/* Whether layout set the part of a table whose first row but for header rows begins at logical
 * `start` without its header and footer rows (REFUSAL_TABLE_ROWS): `stood` its stand-ins, among
 * which those ascend; `*next` the first not passed. */
static bool set_without_repeats(const litryn_vector *stood, size_t *next, size_t start)
{
    const litryn_text_layout_stand_in *in = stood ? stood->data : NULL;
    while (stood && *next < stood->length &&
           (in[*next].refusal != LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS ||
            in[*next].logical_start < start))
    {
        ++*next;
    }
    return stood && *next < stood->length && in[*next].logical_start == start;
}

/* Whether a table may break between two of its rows, `above` before `below`, so that its header
 * and footer rows stand again there (LANGUAGE §8). */
static bool breaks_between(const placed_row *above, const placed_row *below)
{
    return !above->header && !above->footer && !below->header && !below->footer;
}

/* One table, paragraphs [first, end), as layout placed it (LANGUAGE §8): its placed rows, a
 * part for each column they stand in (rows break apart only between rows), each part's paint
 * anchored at its first line, with its header and footer rows repeated where layout repeated
 * them: a part may stand without them (set_without_repeats). Rows past an overset one are not
 * painted. */
static litryn_result collect_table(litryn_allocator a, table_row *p, const litryn_vector *measure,
                                   const litryn_text_itemization_view *iv,
                                   const litryn_text_display_view *d, size_t first, size_t end,
                                   const table_lines *lines, const litryn_vector *stood,
                                   size_t *next_stood)
{
    const size_t capacity = end - first;
    placed_row *rows = NULL;
    if (capacity > SIZE_MAX / sizeof(*rows))
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(a, capacity * sizeof(*rows), _Alignof(placed_row), (void **)&rows));
    size_t count = 0;
    litryn_result s = LITRYN_OK;
    for (size_t i = first; s == LITRYN_OK && i < end;)
    {
        placed_row row;
        bool placed = true;
        table_place here;
        table_place next;
        s = litryn_input_table_place_of(iv, i, measure, &here);
        size_t row_end = i;
        while (s == LITRYN_OK && row_end < end)
        {
            s = litryn_input_table_place_of(iv, row_end, measure, &next);
            if (s != LITRYN_OK || !litryn_input_same_row(&here, &next))
            {
                break;
            }
            placed &= span_of(lines, row_end).first != SIZE_MAX;
            ++row_end;
        }
        if (s != LITRYN_OK || !placed)
        {
            break;
        }
        s = measure_row(iv, d, i, row_end, lines, measure, &row);
        if (s == LITRYN_OK)
        {
            rows[count++] = row;
        }
        i = row_end;
    }
    /* Rows of one part stand each where the one before ends; a row a cell spans down to ends no
     * higher than that cell (LANGUAGE §8), nor does a part's last row than one that spans on. At
     * most a cell a column spans rows at once. */
    litryn_vector spanning = {0}; /* span_down, `spans` of them standing */
    size_t spans = 0;
    s = s == LITRYN_OK ? litryn_vector_init(&spanning, a, sizeof(span_down), _Alignof(span_down))
                       : s;
    for (size_t r = 0; s == LITRYN_OK && r < count; ++r)
    {
        if (r && one_column(placed_box(d, span_of(lines, rows[r].first).first),
                            placed_box(d, span_of(lines, rows[r - 1].first).first)))
        {
            const litryn_layout_unit height = rows[r].bottom - rows[r].top;
            rows[r].top = rows[r - 1].bottom;
            rows[r].bottom = rows[r].top + height;
        }
        for (size_t i = rows[r].first; s == LITRYN_OK && i < rows[r].end;)
        {
            table_place cell;
            table_place next;
            s = litryn_input_table_place_of(iv, i, measure, &cell);
            size_t last = i;
            while (s == LITRYN_OK && last + 1 < rows[r].end)
            {
                s = litryn_input_table_place_of(iv, last + 1, measure, &next);
                if (s != LITRYN_OK || !litryn_input_same_cell(&cell, &next))
                {
                    break;
                }
                ++last;
            }
            litryn_layout_unit reach[2] = {0, 0};
            s = s == LITRYN_OK ? cell_reach(iv, &cell, i, last, reach) : s;
            if (s == LITRYN_OK && cell.cell && cell.cell->row_span > 1)
            {
                /* A quarter-turned cell is its measure and its insets deep (measure_row). */
                const span_down held = {
                    .last = r + cell.cell->row_span - 1,
                    .top = rows[r].top,
                    .height = cell.cell->turn & 1u
                                  ? litryn_text_display_line_placed(d, span_of(lines, i).first)
                                            ->turn_measure +
                                        cell.inset[0] + cell.inset[2]
                                  : placed_lowest(d, span_of(lines, last).first,
                                                  span_of(lines, last).last) +
                                        reach[1] -
                                        (placed_top(d, span_of(lines, i).first) - reach[0])};
                if (spans < spanning.length)
                {
                    ((span_down *)spanning.data)[spans] = held;
                }
                else
                {
                    s = litryn_vector_append(&spanning, &held, 1);
                }
                spans += s == LITRYN_OK;
            }
            i = last + 1;
        }
        const bool parts =
            r + 1 < count && !one_column(placed_box(d, span_of(lines, rows[r + 1].first).first),
                                         placed_box(d, span_of(lines, rows[r].first).first));
        span_down *down = spanning.data;
        for (size_t k = 0; k < spans;)
        {
            if (down[k].last != r && !parts)
            {
                ++k;
                continue;
            }
            const litryn_layout_unit bottom = down[k].top + down[k].height;
            rows[r].bottom = bottom > rows[r].bottom ? bottom : rows[r].bottom;
            down[k] = down[--spans];
        }
    }
    /* Its header rows, placed at its start, and its footer rows, when placed, at its end. */
    size_t heads = 0;
    size_t feet = 0;
    while (heads < count && rows[heads].header)
    {
        ++heads;
    }
    while (feet < count - heads && rows[count - 1 - feet].footer)
    {
        ++feet;
    }
    const placed_row *head = rows;
    const placed_row *foot = rows + count - feet;
    const litryn_layout_unit header = heads ? head[heads - 1].bottom - head[0].top : 0;
    /* Its `y` nudge (LANGUAGE §5): its rows are painted, and their repeated lines read, that
     * far below where they are measured (its lines' places); its `x` is paint_table's. */
    litryn_layout_unit nudge[2] = {0, 0};
    /* Its columns' edges where it writes its widths, one a column; a row's cells' records. */
    litryn_layout_unit *edges = NULL;
    size_t columns = 0;
    litryn_vector written = {0};
    s = s == LITRYN_OK ? litryn_vector_init(&written, a, sizeof(const litryn_table_part *),
                                            _Alignof(const litryn_table_part *))
                       : s;
    if (s == LITRYN_OK && count)
    {
        table_place place;
        s = litryn_input_table_place_of(iv, rows[0].first, measure, &place);
        s = s == LITRYN_OK && place.table->nudged
                ? litryn_text_object_nudge(place.table->nudge, nudge)
                : s;
        columns = s == LITRYN_OK && place.table->widths_written ? place.table->columns : 0;
        s = s == LITRYN_OK && columns
                ? (columns < SIZE_MAX / sizeof(*edges) ? LITRYN_OK : LITRYN_ERROR_LIMIT)
                : s;
        s = s == LITRYN_OK && columns
                ? litryn_allocate(a, (columns + 1) * sizeof(*edges), _Alignof(litryn_layout_unit),
                                  (void **)&edges)
                : s;
    }
    /* Each part's rows as painted: the header rows repeated above it and the footer rows below. */
    const size_t most = count + heads + feet;
    placed_row *painted = NULL;
    if (s == LITRYN_OK && count)
    {
        s = litryn_allocate(a, most * sizeof(*painted), _Alignof(placed_row), (void **)&painted);
    }
    for (size_t r = 0; s == LITRYN_OK && r < count;)
    {
        const litryn_line_box column = placed_box(d, span_of(lines, rows[r].first).first);
        size_t e = r + 1;
        while (e < count && one_column(placed_box(d, span_of(lines, rows[e].first).first), column))
        {
            ++e;
        }
        const size_t anchor = span_of(lines, rows[r].first).first;
        const size_t last = span_of(lines, rows[e - 1].end - 1).last;
        size_t n = 0;
        size_t body = r;
        while (body + 1 < e && rows[body].header)
        {
            ++body;
        }
        const bool without = set_without_repeats(
            stood, next_stood, litryn_text_paragraph_get(iv, rows[body].first).logical_start);
        /* A part after a break: the header rows stand at its top, the room layout left. */
        const bool headed = r && heads && !without && breaks_between(&rows[r - 1], &rows[r]);
        const bool footed = e < count && feet && !without && breaks_between(&rows[e - 1], &rows[e]);
        for (size_t k = 0; headed && k < heads; ++k)
        {
            const litryn_layout_unit shift = rows[r].top - header - head[0].top;
            painted[n] = head[k];
            painted[n].top += shift;
            painted[n++].bottom += shift;
        }
        for (size_t k = r; k < e; ++k)
        {
            painted[n++] = rows[k];
        }
        for (size_t k = 0; footed && k < feet; ++k)
        {
            const litryn_layout_unit shift = rows[e - 1].bottom - foot[0].top;
            painted[n] = foot[k];
            painted[n].top += shift;
            painted[n++].bottom += shift;
        }
        /* Their lines painted again there, moved as their rows are. */
        for (size_t side = 0; side < 2 && s == LITRYN_OK; ++side)
        {
            const placed_row *from = side ? foot : head;
            const size_t rows_count = side ? feet : heads;
            if (!(side ? footed : headed) || !rows_count)
            {
                continue;
            }
            const litryn_line_box at =
                litryn_text_display_line_box(d, span_of(lines, from[0].first).first);
            /* The band they stand in, read-only for a point there. */
            const litryn_inspection_band band = {
                .line = side ? last : anchor,
                .top = (side ? rows[e - 1].bottom : rows[r].top - header) + nudge[1],
                .bottom = (side ? rows[e - 1].bottom + from[rows_count - 1].bottom - from[0].top
                                : rows[r].top) +
                          nudge[1]};
            s = litryn_vector_append(&p->table_bands, &band, 1);
            const litryn_native_table_repeat base = {
                .anchor = side ? last : anchor,
                .page = {column.page},
                .inline_offset = litryn_text_display_line_box(d, anchor).left - at.left,
                .block_offset =
                    side ? rows[e - 1].bottom - from[0].top : rows[r].top - header - from[0].top,
                .after = side != 0};
            for (size_t i = from[0].first; s == LITRYN_OK && i < from[rows_count - 1].end; ++i)
            {
                for (size_t l = span_of(lines, i).first;
                     s == LITRYN_OK && l <= span_of(lines, i).last; ++l)
                {
                    litryn_native_table_repeat repeat = base;
                    repeat.line = l;
                    s = litryn_vector_append(&p->table_repeats, &repeat, 1);
                }
            }
        }
        for (size_t k = 0; k < n; ++k)
        {
            painted[k].top += nudge[1];
            painted[k].bottom += nudge[1];
        }
        const size_t from = p->table_paints.length;
        s = s == LITRYN_OK ? paint_table(p, measure, iv, d, painted, n, anchor, edges, &written)
                           : s;
        if (s == LITRYN_OK && p->table_paints.length > from)
        {
            const table_part_start start = {anchor, from, p->table_paints.length - from};
            s = litryn_vector_append(&p->starts, &start, 1);
        }
        r = e;
    }
    if (painted)
    {
        litryn_deallocate(a, painted, most * sizeof(*painted), _Alignof(placed_row));
    }
    if (edges)
    {
        litryn_deallocate(a, edges, (columns + 1) * sizeof(*edges), _Alignof(litryn_layout_unit));
    }
    litryn_vector_destroy(&written);
    litryn_vector_destroy(&spanning);
    litryn_deallocate(a, rows, capacity * sizeof(*rows), _Alignof(placed_row));
    return s;
}

/* A table's rows repeated on a pending page (PUBLISHING "Pending pages") are not painted: only an
 * exact page's are kept. One of those repeating a line past the stop would read what the stop
 * left out: the capture refuses to stop, and is made again whole. */
static litryn_result exact_repeats(litryn_native_presentation *p)
{
    litryn_text_display_view d;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &d));
    litryn_native_table_repeat *r = p->table_repeats.data;
    size_t kept = 0;
    const bool stopped = d.exact_lines < d.line_count || d.pending;
    for (size_t k = 0; stopped && k < p->table_repeats.length; ++k)
    {
        if (litryn_text_display_line_exact(&d, r[k].anchor))
        {
            if (!litryn_text_display_line_exact(&d, r[k].line))
            {
                p->stop_refused = LITRYN_NATIVE_STOP_REPEATED_ROWS;
                return LITRYN_OK;
            }
            r[kept++] = r[k];
        }
    }
    p->table_repeats.length = stopped ? kept : p->table_repeats.length;
    return LITRYN_OK;
}

/* Paragraphs [first, end), whose text is that of chunks [chunk, past), are one table. Its lines
 * [line, after) start in page, with through one past their last page. A partial placement
 * (overset, pending or standing in) offers no page for a later edit. */
typedef struct table_site
{
    size_t first, end, chunk, past, line, after, page, through;
} table_site;

typedef struct table_walk
{
    litryn_allocator a, store;
    litryn_native_presentation *p;
    const litryn_vector *stood;
    const litryn_text_itemization_view *items, *items_before;
    const litryn_text_display_view *display, *before;
    litryn_stage_count *work;
    litryn_vector lines;
    const table_site *prior;
    litryn_text_cursor text;
    litryn_evaluated_cursor cursor;
    const litryn_page_moves *moves;
    size_t near;
} table_walk;

static void row_hold(void *user, const void *record)
{
    (void)user;
    ++((table_row *)record)->references;
}

static void row_drop(void *user, const void *record)
{
    (void)user;
    table_row *row = (table_row *)record;
    if (!--row->references)
    {
        litryn_vector_destroy(&row->boxes);
        litryn_vector_destroy(&row->table_paints);
        litryn_vector_destroy(&row->starts);
        litryn_vector_destroy(&row->table_bands);
        litryn_vector_destroy(&row->table_repeats);
        litryn_stop_table_destroy(&row->stops);
        litryn_deallocate(row->allocator, row, sizeof(*row), _Alignof(table_row));
    }
}

static const litryn_driver_records table_records = {.hold = row_hold, .drop = row_drop};

static litryn_result row_init(table_row *r, litryn_allocator a)
{
    *r = (table_row){.allocator = a, .references = 1};
    TRY(litryn_vector_init(&r->boxes, a, sizeof(litryn_paragraph_box),
                           _Alignof(litryn_paragraph_box)));
    TRY(litryn_vector_init(&r->table_paints, a, sizeof(litryn_native_table_paint),
                           _Alignof(litryn_native_table_paint)));
    TRY(litryn_vector_init(&r->starts, a, sizeof(table_part_start), _Alignof(table_part_start)));
    TRY(litryn_vector_init(&r->table_bands, a, sizeof(litryn_inspection_band),
                           _Alignof(litryn_inspection_band)));
    TRY(litryn_vector_init(&r->table_repeats, a, sizeof(litryn_native_table_repeat),
                           _Alignof(litryn_native_table_repeat)));
    return litryn_stop_table_init(&r->stops, a);
}

static bool boxes_same(const table_row *a, const table_row *b)
{
    const litryn_paragraph_box *x = a->boxes.data;
    const litryn_paragraph_box *y = b->boxes.data;
    if (a->boxes.length != b->boxes.length)
    {
        return false;
    }
    for (size_t i = 0; i < a->boxes.length; ++i)
    {
        if (!litryn_paragraph_box_same(&a->stops, x + i, &b->stops, y + i))
        {
            return false;
        }
    }
    return true;
}

static bool row_same(const table_row *a, const table_row *b)
{
    if (a->starts.length != b->starts.length || a->table_paints.length != b->table_paints.length ||
        a->table_bands.length != b->table_bands.length ||
        a->table_repeats.length != b->table_repeats.length || !boxes_same(a, b))
    {
        return false;
    }
    const table_part_start *from = a->starts.data;
    const table_part_start *to = b->starts.data;
    for (size_t i = 0; i < a->starts.length; ++i)
    {
        if (from[i].line != to[i].line || from[i].first != to[i].first ||
            from[i].count != to[i].count)
        {
            return false;
        }
    }
    const litryn_native_table_paint *x = a->table_paints.data;
    const litryn_native_table_paint *y = b->table_paints.data;
    for (size_t i = 0; i < a->table_paints.length; ++i)
    {
        if (x[i].box != y[i].box || memcmp(x[i].rect, y[i].rect, sizeof(x[i].rect)) ||
            memcmp(x[i].span, y[i].span, sizeof(x[i].span)))
        {
            return false;
        }
    }
    const litryn_inspection_band *g = a->table_bands.data;
    const litryn_inspection_band *h = b->table_bands.data;
    for (size_t i = 0; i < a->table_bands.length; ++i)
    {
        if (g[i].line != h[i].line || g[i].top != h[i].top || g[i].bottom != h[i].bottom)
        {
            return false;
        }
    }
    const litryn_native_table_repeat *s = a->table_repeats.data;
    const litryn_native_table_repeat *t = b->table_repeats.data;
    for (size_t i = 0; i < a->table_repeats.length; ++i)
    {
        if (s[i].line != t[i].line || s[i].anchor != t[i].anchor ||
            s[i].page.own != t[i].page.own || s[i].inline_offset != t[i].inline_offset ||
            s[i].block_offset != t[i].block_offset || s[i].after != t[i].after)
        {
            return false;
        }
    }
    return true;
}

static litryn_result row_equal(void *user, const litryn_driver_chunk *x,
                               const litryn_driver_chunk *y, bool *same)
{
    (void)user;
    *same = row_same(x->record, y->record);
    return LITRYN_OK;
}

static void row_shape(void *user, const litryn_driver_chunk *x, litryn_u64 *shape)
{
    (void)user;
    const table_row *row = x->record;
    *shape = (litryn_u64)row->table_paints.length ^ ((litryn_u64)row->table_repeats.length << 32);
}

/* Place the row's numbers at the table, so it can move as a unit. */
static void relative_lines(table_row *row, size_t line)
{
    table_part_start *start = row->starts.data;
    for (size_t i = 0; i < row->starts.length; ++i)
    {
        start[i].line -= line;
    }
    litryn_inspection_band *band = row->table_bands.data;
    for (size_t i = 0; i < row->table_bands.length; ++i)
    {
        band[i].line -= line;
    }
    litryn_native_table_repeat *repeat = row->table_repeats.data;
    for (size_t i = 0; i < row->table_repeats.length; ++i)
    {
        repeat[i].anchor -= line;
        repeat[i].line -= line;
    }
}

/* Read only the paragraphs of this table, through the composition's
 * paragraph records and the display's ranges in composition order. The
 * reader follows successive lines in the same range without a search. */
static litryn_result read_table(table_walk *w, table_site *site, table_row *row, size_t *next_stood,
                                size_t *walked)
{
    const litryn_text_display_view *d = w->display;
    const litryn_line_compose_view *c = d->composition;
    litryn_text_display_reader reader = litryn_text_display_read(d);
    bool complete = !w->stood->length;
    size_t first = SIZE_MAX;
    size_t after = 0;
    w->lines.length = 0;
    TRY(litryn_vector_reserve(&w->lines, site->end - site->first));
    for (size_t i = site->first; i < site->end; ++i)
    {
        ++*walked;
        table_span span = {SIZE_MAX, SIZE_MAX};
        if (i < c->paragraph_count)
        {
            const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(c, i);
            if (p.input_paragraph != i)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t k = 0; k < p.line_count; ++k)
            {
                const size_t line = litryn_text_display_read_source_line(&reader, p.first_line + k);
                ++*walked;
                if (line == SIZE_MAX)
                {
                    continue;
                }
                const size_t page = litryn_text_display_line_page(d, line);
                if (!litryn_text_display_page_held(d, page))
                {
                    /* No exact page holds a line of this table (litryn_input_places_of). */
                    return site->page == SIZE_MAX ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (line < span.first)
                {
                    span.first = line;
                }
                if (span.last == SIZE_MAX || line > span.last)
                {
                    span.last = line;
                }
            }
        }
        TRY(litryn_vector_append(&w->lines, &span, 1));
        if (span.first == SIZE_MAX)
        {
            complete = false;
            continue;
        }
        if (span.first < first)
        {
            first = span.first;
        }
        if (span.last >= after)
        {
            after = span.last + 1;
        }
        complete = complete && litryn_text_display_line_exact(d, span.first) &&
                   litryn_text_display_line_exact(d, span.last);
    }
    const size_t page =
        complete && first < after ? litryn_text_display_line_page(d, first) : SIZE_MAX;
    const size_t through = page == SIZE_MAX ? 0 : litryn_text_display_line_page(d, after - 1) + 1;
    if (site->page != SIZE_MAX && (first != site->line || after != site->after ||
                                   page != site->page || through != site->through))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    site->line = first == SIZE_MAX ? 0 : first;
    site->after = after;
    site->page = page;
    site->through = through;
    const table_lines lines = {w->lines.data, site->first};
    TRY(collect_table(w->a, row, &w->p->table_spans, w->items, d, site->first, site->end, &lines,
                      w->stood, next_stood));
    relative_lines(row, site->line);
    return LITRYN_OK;
}

static litryn_result table_run(void *user, litryn_row_writer *writer, size_t first, size_t length,
                               const void *prefix)
{
    (void)prefix;
    table_walk *w = user;
    table_site *sites = w->p->table_sites.data;
    size_t next_stood = 0;
    for (size_t i = first; i < first + length; ++i)
    {
        table_row *row = NULL;
        TRY(litryn_allocate(w->store, sizeof(*row), _Alignof(table_row), (void **)&row));
        litryn_result s = row_init(row, w->store);
        size_t walked = 0;
        s = s == LITRYN_OK ? read_table(w, sites + i, row, &next_stood, &walked) : s;
        if (s == LITRYN_OK)
        {
            litryn_row_visited(writer, walked);
            const size_t counts[LITRYN_DRIVER_SPACES] = {
                1, row->starts.length, row->table_bands.length, row->table_repeats.length};
            s = litryn_row_emit(writer, row, counts, 0, NULL);
        }
        row_drop(NULL, row);
        TRY(s);
    }
    return LITRYN_OK;
}

/* Each table starts and ends at the delimiters its layout inputs already give the composer.
 * The last row of one interval may extend into the next. One in a footnote is set as the note's
 * paragraphs, with nothing of a table (LANGUAGE "Problems and their stand-ins", 3418). */
static litryn_result list_tables_in(table_walk *w, size_t *next, size_t start, size_t end)
{
    const litryn_driver_sequence *s = w->p->inputs->rows.sequence;
    const size_t count = litryn_driver_sequence_count(s);
    *next = *next < start ? start : *next;
    while (*next < end)
    {
        const size_t first = litryn_driver_sequence_find_flagged(s, *next, 1u << INPUT_TABLE_START);
        if (first >= end)
        {
            *next = first;
            break;
        }
        const size_t last = litryn_driver_sequence_find_flagged(s, first, 1u << INPUT_TABLE_END);
        if (last == count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_sequence *text = w->items->chunks;
        const table_site site = {
            .first = first,
            .end = last + 1,
            .chunk = litryn_text_place_of_paragraph(&w->text, text, first)->index,
            .past = litryn_text_place_of_paragraph(&w->text, text, last + 1)->index,
            .page = SIZE_MAX};
        TRY(litryn_input_footnote_body(w->items, first)
                ? LITRYN_OK
                : litryn_vector_append(&w->p->table_sites, &site, 1));
        *next = last + 1;
    }
    return LITRYN_OK;
}

/* A text's frame order can put columns out of story order. Keep the
 * selected table starts in composition order, once per table even
 * where several columns begin in its first paragraph. */
static bool site_before(const void *user, const void *left, const void *right)
{
    const table_walk *w = user;
    w->work->walked = litryn_stage_sum(w->work->walked, 1);
    return ((const table_site *)left)->first < ((const table_site *)right)->first;
}

static litryn_result sort_sites(table_walk *w)
{
    litryn_vector *a = &w->p->table_sites;
    table_site *sites = a->data;
    TRY(litryn_edit_run_sort(w->a, sites, a->length, sizeof(table_site), _Alignof(table_site),
                             site_before, w));
    w->work->walked = litryn_stage_sum(w->work->walked, a->length);
    size_t kept = 0;
    for (size_t i = 0; i < a->length; ++i)
    {
        if (!kept || sites[kept - 1].first != sites[i].first)
        {
            sites[kept++] = sites[i];
        }
    }
    a->length = kept;
    return LITRYN_OK;
}

/* Geometry places the paragraphs of a table together when it places
 * any of them for an exact page. Ask for starts only on pages that
 * hold lines, skipping unplaced stretches in one step. */
static litryn_result list_tables(table_walk *w)
{
    const litryn_text_display_view *d = w->display;
    size_t next = 0;
    if (!d->unbuilt_lines)
    {
        return list_tables_in(w, &next, 0,
                              litryn_driver_sequence_count(w->p->inputs->rows.sequence));
    }
    bool sorted = true;
    size_t previous = 0;
    for (size_t line = 0; line < d->line_count;)
    {
        size_t read = 0;
        const size_t page = litryn_text_display_held_page(d, line, &read);
        w->work->walked = litryn_stage_sum(w->work->walked, read);
        if (page == d->page_count)
        {
            break;
        }
        for (size_t i = d->page_lines[page].range; i < d->placed_count && d->placed[i].page == page;
             ++i)
        {
            const litryn_glyph_placed_range *r = d->placed + i;
            w->work->walked = litryn_stage_sum(w->work->walked, 1);
            if (r->composition < previous)
            {
                sorted = false;
                next = 0;
            }
            previous = r->composition;
            const size_t first = litryn_text_display_page_paragraph(d, page, r->line);
            const size_t last = litryn_text_display_page_paragraph(d, page, r->line + r->count - 1);
            TRY(list_tables_in(w, &next, first, last + 1));
        }
        const litryn_glyph_geometry_page placed = litryn_text_display_page_at(d, page);
        line = placed.first_line + placed.line_count;
    }
    return sorted || w->p->table_sites.length < 2 ? LITRYN_OK : sort_sites(w);
}

static bool in_table(const table_site *site, const litryn_text_display_view *d, size_t line)
{
    const size_t paragraph = litryn_text_display_line_paragraph(d, line);
    return paragraph >= site->first && paragraph < site->end;
}

/* Every paragraph and the table declaration stay, and which rows take its alternate fill. The same
 * pages show the same lines in the same places. A table crossing a break must stay whole. */
static litryn_result stands(void *user, size_t was, size_t now, bool *same)
{
    table_walk *w = user;
    const table_site *s = w->prior + was;
    table_site *t = (table_site *)w->p->table_sites.data + now;
    *same = false;
    w->work->walked = litryn_stage_sum(w->work->walked, 1);
    if (litryn_evaluated_kept(&w->cursor, t->chunk) != s->chunk || w->cursor.end < t->past ||
        s->page == SIZE_MAX || s->past - s->chunk != t->past - t->chunk)
    {
        return LITRYN_OK;
    }
    const litryn_table *table = litryn_input_table(w->items, t->first);
    const litryn_page_run *run = litryn_page_moves_run(w->moves, &w->near, s->page);
    if (!table || table != litryn_input_table(w->items_before, s->first) || !run ||
        run->end < s->through ||
        (table->alternating &&
         row_number(w->items, t->first) % 2 != row_number(w->items_before, s->first) % 2))
    {
        return LITRYN_OK;
    }
    const litryn_text_display_view *d = w->display;
    const size_t line = litryn_text_display_page_at(d, s->page).first_line +
                        (s->line - litryn_text_display_page_at(w->before, s->page).first_line);
    const size_t after = line + (s->after - s->line);
    if (line < after && after <= d->line_count &&
        litryn_text_display_line_paragraph(d, line) == t->first &&
        litryn_text_display_line_paragraph(d, after - 1) == t->end - 1 &&
        !(line && in_table(t, d, line - 1)) && !(after < d->line_count && in_table(t, d, after)))
    {
        t->line = line;
        t->after = after;
        t->page = s->page;
        t->through = s->through;
        *same = true;
    }
    return LITRYN_OK;
}

/* Only a displaced table can need a lookup. Its first chunk, kept, names at most one previous site
 * among those the driver still offers. */
static litryn_result table_candidate(void *user, size_t now, size_t from, size_t end, size_t *was)
{
    table_walk *w = user;
    const table_site *sites = w->p->table_sites.data;
    const size_t first = litryn_evaluated_kept(&w->cursor, sites[now].chunk);
    if (first == SIZE_MAX || w->cursor.end < sites[now].past ||
        (*was != end && w->prior[*was].chunk == first))
    {
        *was = SIZE_MAX;
        return LITRYN_OK;
    }
    size_t hi = end;
    while (from < hi)
    {
        const size_t mid = from + (hi - from) / 2;
        w->work->walked = litryn_stage_sum(w->work->walked, 1);
        const bool before = w->prior[mid].chunk < first;
        from = before ? mid + 1 : from;
        hi = before ? hi : mid;
    }
    *was = from < end && w->prior[from].chunk == first ? from : SIZE_MAX;
    return LITRYN_OK;
}

static litryn_result make_rows(table_walk *w, const litryn_native_presentation *was,
                               const litryn_live_native_policy *policy)
{
    litryn_native_presentation *p = w->p;
    const litryn_row_stage stage = {.scratch = w->a,
                                    .store = w->store,
                                    .count = p->table_sites.length,
                                    .records = &table_records,
                                    .stage = {.user = w,
                                              .ids = policy->ids,
                                              .shape = row_shape,
                                              .equal = row_equal,
                                              .verify = policy->verify_pages},
                                    .make = table_run};
    litryn_vector changes;
    TRY(litryn_vector_init(&changes, w->a, sizeof(litryn_edit_range), _Alignof(litryn_edit_range)));
    litryn_result result =
        litryn_vector_init(&w->lines, w->a, sizeof(table_span), _Alignof(table_span));
    if (result != LITRYN_OK)
    {
        litryn_vector_destroy(&changes);
        return result;
    }
    const litryn_row_matcher matcher = {.user = w, .stands = stands, .candidate = table_candidate};
    result =
        was ? litryn_rows_match(&matcher, was->table_sites.length, p->table_sites.length, &changes)
            : LITRYN_OK;
    if (result == LITRYN_OK)
    {
        result = litryn_rows_build(&stage, was ? &was->table_rows : NULL, changes.data,
                                   changes.length, NULL, w->work, &p->table_rows);
    }
    litryn_vector_destroy(&changes);
    litryn_vector_destroy(&w->lines);
    return result;
}

static bool part_before(const void *user, const void *left, const void *right)
{
    (void)user;
    return ((const litryn_native_table_part *)left)->line <
           ((const litryn_native_table_part *)right)->line;
}

static bool band_before(const void *user, const void *left, const void *right)
{
    (void)user;
    return ((const litryn_inspection_band *)left)->line <
           ((const litryn_inspection_band *)right)->line;
}

/* Paint owns its boxes and gradient stops. Only column anchors, inspection
 * bands and repeated lines get this display's line numbers. Parts and bands
 * are found by them: in line order, where frames stand out of story order too. */
static litryn_result place_rows(litryn_allocator a, litryn_native_presentation *p,
                                litryn_stage_count *work)
{
    const table_site *sites = p->table_sites.data;
    size_t counts[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(p->table_rows.sequence, counts);
    TRY(litryn_vector_reserve_exact(&p->table_parts, counts[1]));
    TRY(litryn_vector_reserve_exact(&p->table_bands, counts[2]));
    TRY(litryn_vector_reserve_exact(&p->table_repeats, counts[3]));
    litryn_driver_reader reader = {0};
    for (size_t i = 0; i < p->table_sites.length; ++i)
    {
        const table_row *row = litryn_driver_record_at(p->table_rows.sequence, &reader, i);
        const size_t line = sites[i].line;
        const table_part_start *starts = row->starts.data;
        for (size_t k = 0; k < row->starts.length; ++k)
        {
            const litryn_native_table_part part = {
                .line = line + starts[k].line,
                .count = starts[k].count,
                .paints =
                    (const litryn_native_table_paint *)row->table_paints.data + starts[k].first,
                .boxes = row->boxes.data,
                .box_count = row->boxes.length,
                .stops = &row->stops};
            TRY(litryn_vector_push(&p->table_parts, &part, sizeof(part)));
        }
        const litryn_inspection_band *bands = row->table_bands.data;
        for (size_t k = 0; k < row->table_bands.length; ++k)
        {
            litryn_inspection_band b = bands[k];
            b.line += line;
            TRY(litryn_vector_push(&p->table_bands, &b, sizeof(b)));
        }
        const litryn_native_table_repeat *repeats = row->table_repeats.data;
        for (size_t k = 0; k < row->table_repeats.length; ++k)
        {
            litryn_native_table_repeat r = repeats[k];
            r.line += line;
            r.anchor += line;
            TRY(litryn_vector_push(&p->table_repeats, &r, sizeof(r)));
        }
    }
    TRY(litryn_edit_run_sort(a, p->table_parts.data, p->table_parts.length,
                             sizeof(litryn_native_table_part), _Alignof(litryn_native_table_part),
                             part_before, NULL));
    TRY(litryn_edit_run_sort(a, p->table_bands.data, p->table_bands.length,
                             sizeof(litryn_inspection_band), _Alignof(litryn_inspection_band),
                             band_before, NULL));
    work->copied = litryn_stage_sum(work->copied, p->table_parts.length);
    work->copied = litryn_stage_sum(work->copied, p->table_bands.length);
    work->copied = litryn_stage_sum(work->copied, p->table_repeats.length);
    return exact_repeats(p);
}

litryn_result litryn_native_collect_tables(litryn_allocator a, litryn_native_presentation *p,
                                           const litryn_document_result *document,
                                           const litryn_vector *stood,
                                           const litryn_live_native_policy *policy,
                                           const litryn_native_presentation *was,
                                           const litryn_evaluated_taken *taken,
                                           const litryn_page_moves *moves, litryn_stage_count *work)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    litryn_text_near near = {0};
    items.near = &near; /* A table's paragraphs are read in order. */
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    if (!litryn_typography_summary_of(items.typography).tables || !display.framed)
    {
        return LITRYN_OK;
    }
    if (!p->inputs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    table_walk w = {.a = a,
                    .p = p,
                    .stood = stood,
                    .work = work,
                    .store = p->inputs->records,
                    .items = &items,
                    .display = &display};
    TRY(litryn_vector_init(&p->table_sites, a, sizeof(table_site), _Alignof(table_site)));
    TRY(litryn_vector_init(&p->table_parts, a, sizeof(litryn_native_table_part),
                           _Alignof(litryn_native_table_part)));
    TRY(litryn_vector_init(&p->table_repeats, a, sizeof(litryn_native_table_repeat),
                           _Alignof(litryn_native_table_repeat)));
    TRY(litryn_vector_init(&p->table_bands, a, sizeof(litryn_inspection_band),
                           _Alignof(litryn_inspection_band)));
    TRY(list_tables(&w));
    if (!p->table_sites.length)
    {
        return LITRYN_OK;
    }
    work->walked = litryn_stage_sum(work->walked, p->table_sites.length);
    litryn_evaluated_snapshot old;
    litryn_text_display_view before;
    if (was && was->table_sites.length && was->table_rows.sequence && !stood->length && taken &&
        moves->runs.length)
    {
        w.prior = was->table_sites.data;
        w.cursor.taken = taken;
        w.moves = moves;
        TRY(litryn_evaluated_get(litryn_render_frame_semantics(was->frame), &old));
        TRY(litryn_text_display_get(litryn_render_frame_display(was->frame), &before));
        old.records.contexts = old.contexts;
        w.items_before = &old.records;
        w.before = &before;
    }
    else
    {
        was = NULL;
    }
    TRY(make_rows(&w, was, policy));
    return place_rows(a, p, work);
}
