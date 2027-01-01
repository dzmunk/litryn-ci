/* What stands behind the lines of a column: the paint of the tables and the paragraph boxes it
 * holds a part of, and the header and footer rows it shows again. */
#include "native_layout_inputs.h"
#include "text_object_place.h"
#include <limits.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* A table's paints [first, first + count) behind line `line`, in drawing order. */
typedef struct table_part_start
{
    size_t line, first, count;
} table_part_start;

/* A paragraph box's part, of box `box` of its column's. */
typedef struct box_part
{
    size_t box;
    litryn_native_box_part part;
} box_part;

/* A repeated line, which stands `page` pages past the column's (modular), its number from that
 * page's first line. */
typedef struct shown_again
{
    litryn_native_table_repeat repeat;
    size_t page;
} shown_again;

/* The lines a column's row read. */
typedef enum lines_read
{
    LINES_OWN,
    LINES_HEADS, /* The header rows it shows again, */
    LINES_FEET   /* or the footer rows. */
} lines_read;

/* What a column's row read of the text beside display line `line` of the page `page` past the
 * column's (modular), the line's number from that page's first: its paragraph and those round it,
 * the `before` before it and the `after` after it, the text's end counting as one, how many rows of
 * its table stand before its first, odd or even, and whether the composition line `lines` after it
 * is placed. */
typedef struct column_read
{
    lines_read which;
    size_t page, line, lines, before, after;
    bool odd, goes_on;
} column_read;

/* One column of a page: immutable once made. Lines count from its first. */
typedef struct column_row
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector boxes; /* litryn_paragraph_box, equal ones once. */
    litryn_vector paints, tables, parts, bands, again;
    litryn_stop_table stops; /* The lists its boxes name, so they outlive the typography. */
    bool lacks;              /* Rows it shows again stand on a page that is not built. */
    /* All it read beside what every column does (column_read), but where `loose`: it read what
     * stands nowhere. */
    litryn_vector reads;
    bool loose;
} column_row;

/* A column that a page shows: its placed ranges, its page and its first display line. */
typedef struct column_site
{
    size_t range, ranges, page, line;
} column_site;

/* How far the text of a box round paragraphs [first, end) reaches (text_reach), and whether some
 * of it stands nowhere. */
typedef struct box_text
{
    size_t first, end;
    litryn_layout_unit left, right;
    bool loose;
} box_text;

typedef struct column_walk
{
    litryn_allocator a, store;
    litryn_native_presentation *p;
    const litryn_text_itemization_view *items;
    const litryn_text_display_view *display;
    litryn_text_display_reader reader;
    litryn_stage_count *work;
    const column_site *site;
    /* Scratch: placed_row, span_down, column edges and a row's cells' records. */
    litryn_vector rows, heads, feet, painted, spanning, edges, written;
    /* Where the parts of tables begin that layout set without their header and footer rows
     * (REFUSAL_TABLE_ROWS), ascending. */
    litryn_vector without;
    box_text text;
    size_t walked;
    bool loose; /* The column's, so far (column_row.loose). */
    /* The last presentation's columns, its display, and what stands of it. */
    const litryn_native_presentation *was;
    const litryn_text_display_view *before;
    const litryn_page_moves *moves;
    size_t near_run;
    litryn_evaluated_cursor kept;
    litryn_text_cursor chunk, chunk_before; /* In its text and in the last one. */
    litryn_driver_reader rows_before;
} column_walk;

/* The number in `row` of a box equal to `box`, which it takes. */
static litryn_result box_held(column_row *row, const litryn_stop_table *from,
                              const litryn_paragraph_box *box, size_t *held)
{
    litryn_paragraph_box copy = *box;
    TRY(litryn_paragraph_box_translate(&copy, &row->stops, from));
    const litryn_paragraph_box *copies = row->boxes.data;
    size_t at = 0;
    while (at < row->boxes.length && !litryn_paragraph_box_equal(&copies[at], &copy))
    {
        ++at;
    }
    *held = at;
    return at < row->boxes.length ? LITRYN_OK : litryn_vector_append(&row->boxes, &copy, 1);
}

/* Append one table part's paint: `box`, masked to its fill (paint 1), its stroke (2) or both. */
static litryn_result table_part(column_row *row, const litryn_stop_table *from,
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
    size_t at;
    TRY(box_held(row, from, &copy, &at));
    const litryn_native_table_paint record = {.box = at,
                                              .rect = {rect[0], rect[1], rect[2], rect[3]}};
    return litryn_vector_append(&row->paints, &record, 1);
}

/* A rule's part (table_part's stroke), its gradient spanning `whole`, the table's box (LANGUAGE
 * §5: a gradient spans its object's bounding box, and a rule's object is its table). */
static litryn_result table_rule_part(column_row *row, const litryn_stop_table *from,
                                     const litryn_paragraph_box *rule,
                                     const litryn_layout_unit rect[4],
                                     const litryn_layout_unit whole[4])
{
    const size_t before = row->paints.length;
    TRY(table_part(row, from, rule, 2, rect));
    if (row->paints.length > before)
    {
        litryn_native_table_paint *last = (litryn_native_table_paint *)row->paints.data + before;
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
    bool measured; /* By a cell that spans no rows. */
} placed_row;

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

/* A paragraph's first and last placed display lines, SIZE_MAX for one placed nowhere, and the range
 * its first one stands in. */
typedef struct line_span
{
    size_t first, last;
    const litryn_glyph_placed_range *range;
} line_span;

static line_span lines_of(column_walk *w, size_t paragraph)
{
    const litryn_line_compose_view *c = w->display->composition;
    line_span at = {SIZE_MAX, SIZE_MAX, NULL};
    ++w->walked;
    if (paragraph >= c->paragraph_count)
    {
        w->loose = true;
        return at;
    }
    const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(c, paragraph);
    const size_t count = p.input_paragraph == paragraph ? p.line_count : 0;
    at.first = count ? litryn_text_display_read_source_line(&w->reader, p.first_line) : SIZE_MAX;
    at.range = at.first == SIZE_MAX ? NULL : w->reader.placed;
    w->loose = w->loose || !at.range;
    for (size_t k = count; at.range && at.last == SIZE_MAX; --k)
    {
        at.last = litryn_text_display_read_source_line(&w->reader, p.first_line + k - 1);
    }
    return at;
}

static bool one_column(const litryn_glyph_placed_range *a, const litryn_glyph_placed_range *b)
{
    return a->page == b->page && a->column == b->column && a->frame == b->frame &&
           a->flow == b->flow;
}

/* A cell's paragraphs from `first` on, before `end`: *last its last one; and where its content
 * begins and how deep it stands, by its paragraphs in `column`. A quarter-turned cell's lines lie
 * across it: it stands its measure (the length its lines turn in, on each of them) and its insets
 * deep. */
static litryn_result measure_cell(column_walk *w, const litryn_glyph_placed_range *column,
                                  const table_place *cell, size_t first, size_t end, size_t *last,
                                  litryn_layout_unit *top, litryn_layout_unit *height)
{
    const litryn_text_display_view *d = w->display;
    size_t line = SIZE_MAX;
    line_span foot = {SIZE_MAX, SIZE_MAX, NULL};
    size_t at = first;
    for (table_place next = *cell; at < end && litryn_input_same_cell(cell, &next);)
    {
        const line_span lines = lines_of(w, at);
        if (lines.range && one_column(lines.range, column))
        {
            line = line == SIZE_MAX ? lines.first : line;
            foot = lines;
        }
        ++at;
        TRY(at < end ? litryn_input_table_place_of(w->items, at, &w->p->table_spans, &next)
                     : LITRYN_OK);
    }
    if (line == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *last = at - 1;
    litryn_layout_unit reach[2];
    TRY(cell_reach(w->items, cell, first, *last, reach));
    *top = placed_top(d, line) - reach[0];
    *height = cell->cell && (cell->cell->turn & 1u)
                  ? litryn_text_display_line_placed(d, line)->turn_measure + cell->inset[0] +
                        cell->inset[2]
                  : placed_lowest(d, foot.first, foot.last) + reach[1] - *top;
    return LITRYN_OK;
}

/* The row `row` as layout placed its paragraphs in `column`: a cell starts its inset above its
 * first line and ends its inset below its last; the row is its tallest cell or its least height,
 * cells spanning rows apart, which stand down to their last row's foot, but where it `closes` its
 * part, with none of the rows they span after it; its first cell that spans no rows, aligned to the
 * center or bottom, sat that much lower. A cell spanning rows down to it may make it deeper, and
 * the rows after one whose cells all span more tell where that stands (rows_of). */
static litryn_result measure_row(column_walk *w, const litryn_glyph_placed_range *column,
                                 bool closes, placed_row *row)
{
    const size_t first = row->first;
    const size_t end = row->end;
    table_place place;
    TRY(litryn_input_table_place_of(w->items, first, &w->p->table_spans, &place));
    litryn_layout_unit least = 0;
    if (place.row->min_height.absolute.numerator)
    {
        TRY(litryn_layout_from_length(place.row->min_height, &least));
    }
    litryn_layout_unit tallest = 0;
    litryn_layout_unit first_height = 0;
    litryn_layout_unit first_top = 0;
    unsigned char first_align = 0;
    bool measured = false;
    for (size_t at = first, last; at < end; at = last + 1)
    {
        table_place cell;
        litryn_layout_unit cell_top;
        litryn_layout_unit cell_height;
        TRY(litryn_input_table_place_of(w->items, at, &w->p->table_spans, &cell));
        TRY(measure_cell(w, column, &cell, at, end, &last, &cell_top, &cell_height));
        const bool spans = !closes && cell.cell && cell.cell->row_span > 1;
        if (at == first || (!spans && !measured))
        {
            first_top = cell_top;
            first_height = spans ? 0 : cell_height;
            first_align = spans ? 0 : cell.align;
        }
        measured |= !spans;
        tallest = !spans && cell_height > tallest ? cell_height : tallest;
    }
    const litryn_layout_unit height = least > tallest ? least : tallest;
    const litryn_layout_unit room = height - first_height;
    const litryn_layout_unit top = first_top - (first_align == 2   ? room
                                                : first_align == 1 ? room / 2
                                                                   : 0);
    row->top = top;
    row->bottom = top + height;
    row->measured = measured;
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

/* Whether the first row of a table in paragraphs [first, past) has an odd number: text of the table
 * that stands before it is in no row. */
static bool row_odd(const litryn_text_itemization_view *iv, size_t first, size_t past)
{
    while (first < past &&
           litryn_text_context_at(iv, litryn_text_paragraph_get(iv, first).context)->table_kind ==
               1)
    {
        ++first;
    }
    return first < past && row_number(iv, first) % 2 != 0;
}

/* One part of a table as layout placed it, rows [rows, + count) all in the column of display line
 * `anchor`, its first, header and footer rows repeated there included: its parts in paint order,
 * the table's fill, rows' fills (each over its alternate fill), cells' fills, the inner rules,
 * cells', rows' and the table's strokes. Each part is drawn as a whole table: its fill, outer
 * stroke and corners close where it breaks; a row rule stands between its rows. */
static litryn_result paint_table(column_walk *w, column_row *painted, const placed_row *rows,
                                 size_t count, size_t anchor)
{
    const litryn_text_itemization_view *iv = w->items;
    const litryn_vector *measure = &w->p->table_spans;
    litryn_vector *written = &w->written;
    const litryn_stop_table *from = litryn_typography_stop_lists(iv->typography);
    /* Resolved as layout resolved it: against the thread's narrowest column, or its span's, from
     * this column's left. */
    table_place place;
    TRY(litryn_input_table_place_of(iv, rows[0].first, measure, &place));
    const litryn_table *t = place.table;
    litryn_native_table_grid grid;
    TRY(litryn_native_table_columns(t, place.columns, place.measure, &grid));
    if (grid.columns)
    {
        litryn_vector_clear(&w->edges);
        TRY(t->columns < UINT_MAX ? litryn_vector_reserve(&w->edges, (size_t)t->columns + 1)
                                  : LITRYN_ERROR_LIMIT);
        TRY(litryn_native_table_edges(&grid, w->edges.data));
    }
    const litryn_layout_unit left = grid.left;
    litryn_layout_unit right;
    TRY(litryn_input_table_edge(&grid, t->columns, &right));
    /* The cell line includes the table's horizontal nudge and its page side.
     * Its rows already include the vertical nudge (read_table). */
    const litryn_layout_unit x0 = litryn_text_display_line_box(w->display, anchor).left + left;
    const litryn_layout_unit x1 = x0 + right;
    const litryn_layout_unit whole[4] = {x0, rows[0].top, x1, rows[count - 1].bottom};
    TRY(table_part(painted, from, &t->box, 1, whole));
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
                TRY(alternates ? table_part(painted, from, &t->alternate, 1, band) : LITRYN_OK);
                TRY(table_part(painted, from, &row->box, 1, band));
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
                    TRY(table_rule_part(painted, from, &rule, rect, whole));
                }
                if (own[k])
                {
                    TRY(table_part(painted, from, &own[k]->box, pass, rect));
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
                    TRY(table_rule_part(painted, from, &rule, run, whole));
                }
            }
        }
    }
    for (size_t r = 0; r < count; ++r)
    {
        TRY(litryn_input_table_place_of(iv, rows[r].first, measure, &place));
        const litryn_layout_unit band[4] = {x0, rows[r].top, x1, rows[r].bottom};
        TRY(table_part(painted, from, &place.row->box, 2, band));
    }
    return table_part(painted, from, &t->box, 2, whole);
}

/* A cell spanning rows as layout placed it: the last row it spans, its top (its first row's) and
 * its depth. */
typedef struct span_down
{
    size_t last;
    litryn_layout_unit top, height;
} span_down;

/* The cells of row r of `rows` that span more, added to those standing, *spans of them. */
static litryn_result spans_from(column_walk *w, const litryn_glyph_placed_range *column,
                                const placed_row *rows, size_t r, size_t *spans)
{
    for (size_t i = rows[r].first, last; i < rows[r].end; i = last + 1)
    {
        table_place cell;
        litryn_layout_unit top;
        litryn_layout_unit height;
        TRY(litryn_input_table_place_of(w->items, i, &w->p->table_spans, &cell));
        TRY(measure_cell(w, column, &cell, i, rows[r].end, &last, &top, &height));
        if (cell.cell && cell.cell->row_span > 1)
        {
            const span_down held = {
                .last = r + cell.cell->row_span - 1, .top = rows[r].top, .height = height};
            w->spanning.length = *spans;
            TRY(litryn_vector_append(&w->spanning, &held, 1));
            ++*spans;
        }
    }
    return LITRYN_OK;
}

/* The row of paragraph `first` of a table that ends at `end`: *past the paragraph after it, and
 * whether it stands whole in `column`, the objects apart from its text aside. */
static litryn_result row_stands(column_walk *w, const litryn_glyph_placed_range *column,
                                size_t first, size_t end, size_t *past, bool *stands)
{
    table_place here;
    TRY(litryn_input_table_place_of(w->items, first, &w->p->table_spans, &here));
    *stands = true;
    for (*past = first; *past < end; ++*past)
    {
        table_place next;
        TRY(litryn_input_table_place_of(w->items, *past, &w->p->table_spans, &next));
        if (!litryn_input_same_row(&here, &next))
        {
            break;
        }
        const line_span lines = lines_of(w, *past);
        *stands = *stands && lines.range &&
                  (one_column(lines.range, column) || litryn_input_apart(w->items, *past));
    }
    return LITRYN_OK;
}

/* The rows of a table from paragraph `first` on, before `end`, as layout placed them, into `rows`:
 * those that stand whole in the first one's column (LANGUAGE §8, a table breaks between rows). Each
 * stands where the one before ends; a row a cell spans down to ends no higher than that cell, nor
 * does the last row of a part than one that spans on. At most a cell a column spans rows at once.
 */
static litryn_result rows_of(column_walk *w, size_t first, size_t end, size_t table_end,
                             litryn_vector *rows)
{
    const litryn_glyph_placed_range *column = lines_of(w, first).range;
    litryn_vector_clear(rows);
    if (!column)
    {
        return LITRYN_OK;
    }
    for (size_t i = first, past; i < end; i = past)
    {
        bool stands;
        TRY(row_stands(w, column, i, table_end, &past, &stands));
        if (!stands)
        {
            break;
        }
        const placed_row row = {.first = i, .end = past};
        TRY(litryn_vector_append(rows, &row, 1));
    }
    placed_row *row = rows->data;
    bool closes = false;
    if (rows->length)
    {
        const size_t past = row[rows->length - 1].end;
        const litryn_glyph_placed_range *next = past < table_end ? lines_of(w, past).range : NULL;
        closes = past >= table_end || (next && !one_column(next, column));
    }
    for (size_t r = 0; r < rows->length; ++r)
    {
        TRY(measure_row(w, column, closes && r + 1 == rows->length, row + r));
    }
    size_t known = 0;
    while (known < rows->length && !row[known].measured)
    {
        ++known;
    }
    for (size_t r = known < rows->length ? known : 0; r > 0; --r)
    {
        row[r - 1].top += row[r].top - row[r - 1].bottom;
        row[r - 1].bottom = row[r].top;
    }
    size_t spans = 0;
    for (size_t r = 0; r < rows->length; ++r)
    {
        if (r)
        {
            const litryn_layout_unit height = row[r].bottom - row[r].top;
            row[r].top = row[r - 1].bottom;
            row[r].bottom = row[r].top + height;
        }
        TRY(spans_from(w, column, row, r, &spans));
        span_down *down = w->spanning.data;
        for (size_t k = 0; k < spans;)
        {
            if (down[k].last != r && !(closes && r + 1 == rows->length))
            {
                ++k;
                continue;
            }
            const litryn_layout_unit bottom = down[k].top + down[k].height;
            row[r].bottom = bottom > row[r].bottom ? bottom : row[r].bottom;
            down[k] = down[--spans];
        }
    }
    return LITRYN_OK;
}

/* Whether layout set a part of a table whose first row but for header rows begins with one of
 * paragraphs [first, last] without its header and footer rows (REFUSAL_TABLE_ROWS). */
static bool set_without_repeats(const column_walk *w, size_t first, size_t last)
{
    const size_t start = litryn_text_paragraph_get(w->items, first).logical_start;
    const size_t *without = w->without.data;
    size_t low = 0;
    for (size_t high = w->without.length; low < high;)
    {
        const size_t mid = low + (high - low) / 2;
        low = without[mid] < start ? mid + 1 : low;
        high = without[mid] < start ? high : mid;
    }
    return low < w->without.length &&
           without[low] <= litryn_text_paragraph_get(w->items, last).logical_start;
}

/* Whether paragraph i is text where it is written: no list's marker, which hangs at the line after
 * it, and no object apart from the text. */
static bool in_text(const litryn_text_itemization_view *iv, size_t i)
{
    return !litryn_text_paragraph_of(iv, i)->list_marker && !litryn_input_apart(iv, i);
}

/* The row read the paragraphs from display line `line`'s, on page `page`, to `last`, set up to
 * composition line `past`, and on either side those up to the text beside them, and what tells
 * that this is not apart. */
static litryn_result row_read(column_walk *w, column_row *row, lines_read which, size_t page,
                              size_t line, size_t last, size_t past)
{
    const litryn_text_itemization_view *iv = w->items;
    const litryn_text_display_view *d = w->display;
    const size_t own = litryn_text_display_page_paragraph(d, page, line);
    size_t first = own;
    while (first > 0 && !in_text(iv, --first))
    {
    }
    while (last + 1 < iv->paragraph_count && !in_text(iv, ++last))
    {
    }
    const column_read read = {
        .which = which,
        .page = page - w->site->page,
        .line = line - litryn_text_display_page_at(d, page).first_line,
        .lines = past - litryn_text_display_page_composition_line(d, page, line),
        .before = own - first,
        .after = last + 1 - own,
        .odd = row_odd(iv, own, last + 1),
        .goes_on = litryn_text_display_read_source_line(&w->reader, past) != SIZE_MAX};
    return litryn_vector_append(&row->reads, &read, 1);
}

/* Rows of a table shown again: paragraphs [first, end) where they stand written, from display line
 * `line` on page `page` to before composition line `past`. */
typedef struct written_rows
{
    size_t first, end, page, line, past;
} written_rows;

/* The header rows (`after`: the footer rows) that the part of a table beginning (ending) with
 * paragraph i shows again: *shown false for none and where they are placed nowhere. */
static litryn_result shown_rows(column_walk *w, size_t i, bool after, written_rows *out,
                                bool *shown)
{
    *shown = false;
    TRY(litryn_input_table_again(w->items, w->p->inputs->rows.sequence, i, after, &out->first,
                                 &out->end));
    if (out->first == out->end)
    {
        return LITRYN_OK;
    }
    const line_span lines = lines_of(w, out->first);
    if (lines.range)
    {
        const litryn_lineflow_paragraph p =
            litryn_line_compose_paragraph_at(w->display->composition, out->end - 1);
        *shown = true;
        out->page = lines.range->page;
        out->line = lines.first;
        out->past = p.first_line + p.line_count;
    }
    return LITRYN_OK;
}

/* Those rows into `rows`. Where their page is not built they are lacking there. */
static litryn_result rows_again(column_walk *w, size_t i, bool after, column_row *row,
                                litryn_vector *rows)
{
    written_rows r;
    bool shown;
    litryn_vector_clear(rows);
    TRY(shown_rows(w, i, after, &r, &shown));
    if (!shown)
    {
        return LITRYN_OK;
    }
    if (!litryn_text_display_page_exact(w->display, r.page))
    {
        row->lacks = true;
        return LITRYN_OK;
    }
    TRY(row_read(w, row, after ? LINES_FEET : LINES_HEADS, r.page, r.line, r.end - 1, r.past));
    return rows_of(w, r.first, r.end, r.end, rows);
}

/* The table's rows `rows` painted again beside its part whose first line is `anchor` and whose
 * last is `last`: `shift` further down than they stand written, after the part or before it. Their
 * lines are painted again there, and a point there finds them, read-only. */
static litryn_result paint_again(column_walk *w, column_row *row, const litryn_vector *rows,
                                 litryn_layout_unit shift, litryn_layout_unit nudge, size_t anchor,
                                 size_t last, bool after)
{
    const litryn_text_display_view *d = w->display;
    const placed_row *r = rows->data;
    const size_t count = rows->length;
    if (!count)
    {
        return LITRYN_OK;
    }
    const litryn_line_box at = litryn_text_display_line_box(d, lines_of(w, r[0].first).first);
    const litryn_inspection_band band = {.line = (after ? last : anchor) - w->site->line,
                                         .top = r[0].top + shift + nudge,
                                         .bottom = r[count - 1].bottom + shift + nudge};
    TRY(litryn_vector_append(&row->bands, &band, 1));
    shown_again again = {
        .repeat = {.anchor = (after ? last : anchor) - w->site->line,
                   .inline_offset = litryn_text_display_line_box(d, anchor).left - at.left,
                   .block_offset = shift,
                   .after = after},
        .page = at.page - w->site->page};
    const size_t from = litryn_text_display_page_at(d, at.page).first_line;
    for (size_t i = r[0].first; i < r[count - 1].end; ++i)
    {
        const line_span lines = lines_of(w, i);
        for (size_t l = lines.first; l <= lines.last; ++l)
        {
            again.repeat.line = l - from;
            TRY(litryn_vector_append(&row->again, &again, 1));
        }
    }
    return LITRYN_OK;
}

/* Rows `rows` as painted `shift` further down, after those in `painted`. */
static litryn_result painted_add(litryn_vector *painted, const litryn_vector *rows,
                                 litryn_layout_unit shift)
{
    const size_t from = painted->length;
    TRY(litryn_vector_append(painted, rows->data, rows->length));
    placed_row *row = painted->data;
    for (size_t k = from; k < painted->length; ++k)
    {
        row[k].top += shift;
        row[k].bottom += shift;
    }
    return LITRYN_OK;
}

/* A table's part in the column, from paragraph `first` on (LANGUAGE §8): its rows there, its paint
 * behind its first line, with its header and footer rows again where the table broke and layout
 * left them room. Rows past an overset one are not painted. *past: the paragraph after what was
 * read. */
static litryn_result read_table(column_walk *w, size_t first, column_row *row, size_t *past)
{
    const litryn_text_itemization_view *iv = w->items;
    table_place place;
    *past = first + 1;
    TRY(litryn_input_table_place_of(iv, first, &w->p->table_spans, &place));
    if (!place.table || litryn_input_footnote_body(iv, first))
    {
        return LITRYN_OK;
    }
    const size_t end = litryn_driver_sequence_find_flagged(w->p->inputs->rows.sequence, first,
                                                           1u << INPUT_TABLE_END) +
                       1;
    if (end > iv->paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(rows_of(w, first, end, end, &w->rows));
    const size_t count = w->rows.length;
    if (!count)
    {
        *past = end;
        return LITRYN_OK;
    }
    const placed_row *rows = w->rows.data;
    *past = rows[count - 1].end;
    size_t body = 0;
    for (table_place at = place; body + 1 < count && at.row->header;)
    {
        TRY(litryn_input_table_place_of(iv, rows[++body].first, &w->p->table_spans, &at));
    }
    litryn_vector_clear(&w->heads);
    litryn_vector_clear(&w->feet);
    if (set_without_repeats(w, rows[body].first, rows[body].first))
    {
        w->loose = true;
    }
    else
    {
        TRY(rows_again(w, first, false, row, &w->heads));
        TRY(rows_again(w, *past - 1, true, row, &w->feet));
    }
    /* Its `y` nudge (LANGUAGE §5): its rows are painted, and their repeated lines read, that far
     * below where they are measured (its lines' places); its `x` is paint_table's. */
    litryn_layout_unit nudge[2] = {0, 0};
    TRY(place.table->nudged ? litryn_text_object_nudge(place.table->nudge, nudge) : LITRYN_OK);
    const placed_row *head = w->heads.data;
    const placed_row *foot = w->feet.data;
    const size_t anchor = lines_of(w, first).first;
    const size_t last = lines_of(w, *past - 1).last;
    /* The header rows stand at the part's top, the room layout left. */
    const litryn_layout_unit above =
        w->heads.length ? rows[0].top - head[w->heads.length - 1].bottom : 0;
    const litryn_layout_unit below = w->feet.length ? rows[count - 1].bottom - foot[0].top : 0;
    TRY(paint_again(w, row, &w->heads, above, nudge[1], anchor, last, false));
    TRY(paint_again(w, row, &w->feet, below, nudge[1], anchor, last, true));
    litryn_vector_clear(&w->painted);
    TRY(painted_add(&w->painted, &w->heads, above + nudge[1]));
    TRY(painted_add(&w->painted, &w->rows, nudge[1]));
    TRY(painted_add(&w->painted, &w->feet, below + nudge[1]));
    const size_t from = row->paints.length;
    TRY(paint_table(w, row, w->painted.data, w->painted.length, anchor));
    const table_part_start part = {anchor - w->site->line, from, row->paints.length - from};
    return part.count ? litryn_vector_append(&row->tables, &part, 1) : LITRYN_OK;
}

/* Where the text of display line `line` begins and ends from its column's left edge, into the
 * range at `left` and `right`: where layout placed it, as a nudged line's box moved with it and its
 * column did not. */
static void line_reach(const litryn_text_display_view *d, size_t line, litryn_layout_unit *left,
                       litryn_layout_unit *right)
{
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(d, line);
    const litryn_layout_unit from =
        l.inline_origin - l.nudge[0] - litryn_text_display_line_column(d, line).left;
    const litryn_layout_unit to = from + l.logical_inline_advance;
    *left = l.cluster_count && from < *left ? from : *left;
    *right = l.cluster_count && to > *right ? to : *right;
}

/* How far the text of the box round paragraph `of` reaches, in every column it stands in, into
 * w->text (`box-width: text`). */
static litryn_result text_reach(column_walk *w, size_t of)
{
    if (of < w->text.first || of >= w->text.end)
    {
        box_text t = {.left = INT64_MAX, .right = INT64_MIN};
        TRY(litryn_input_box_range(w->items, w->p->inputs->rows.sequence, of, &t.first, &t.end));
        const litryn_glyph_text_reach *reach = litryn_text_display_reach(w->display, t.first);
        const litryn_glyph_text_reach *past = w->display->reaches + w->display->reach_count;
        if (!reach || t.end - t.first > (size_t)(past - reach))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = t.first; i < t.end; ++i, ++reach)
        {
            ++w->walked;
            if (litryn_input_paragraph_box(w->items, i))
            {
                t.left = reach->left < t.left ? reach->left : t.left;
                t.right = reach->right > t.right ? reach->right : t.right;
                t.loose = t.loose || reach->overset;
            }
        }
        w->text = t;
    }
    w->loose = w->loose || w->text.loose;
    return LITRYN_OK;
}

/* The part of a box that the walk is in: the paragraph of its text read last, whether that closes
 * it, the composition line after its last one, and whether its paragraph has that. */
typedef struct open_box
{
    bool open, note, closes, more;
    size_t of, next;
    box_part part;
} open_box;

static litryn_result box_end(column_walk *w, open_box *b, column_row *row)
{
    if (!b->open)
    {
        return LITRYN_OK;
    }
    b->open = false;
    /* The box goes on below where its next line stands somewhere: an overset one does not. */
    b->part.part.open_bottom =
        !b->note && (b->more || !b->closes) &&
        litryn_text_display_read_source_line(&w->reader, b->next) != SIZE_MAX;
    return litryn_vector_append(&row->parts, &b->part, 1);
}

/* Display lines [line, end) of paragraph i, composed from composition line `composed` on, in the
 * box they stand in. The notes at a column's foot stand in one box, whatever they were read in: the
 * rule over them stands at the top of each area, a carried note's too (LANGUAGE §8). A line that
 * stands apart from the text is no line of its box, which goes on past it. */
static litryn_result read_box(column_walk *w, open_box *b, size_t i, size_t line, size_t end,
                              size_t composed, column_row *row)
{
    const litryn_text_itemization_view *iv = w->items;
    const litryn_text_display_view *d = w->display;
    /* A list's marker stands in its item's box. */
    const size_t of =
        litryn_text_paragraph_of(iv, i)->list_marker ? litryn_input_text_at(iv, i) : i;
    const litryn_paragraph_box *box = litryn_input_paragraph_box(iv, of);
    if (!box)
    {
        return litryn_input_apart(iv, i) ? LITRYN_OK : box_end(w, b, row);
    }
    const bool note = litryn_input_footnote_body(iv, i);
    litryn_layout_unit sides[4] = {0};
    bool opens = false;
    bool closes = false;
    size_t held;
    TRY(litryn_input_paragraph_box_sides(iv, of, sides, &opens, &closes));
    TRY(box_held(row, litryn_typography_stop_lists(iv->typography), box, &held));
    const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(d->composition, i);
    if (!b->open || b->note != note ||
        (note ? held != b->part.box : of != b->of && (opens || held != b->part.box)))
    {
        TRY(box_end(w, b, row));
        *b = (open_box){
            .open = true,
            .note = note,
            .part = {.box = held,
                     .part = {.line = line - w->site->line,
                              .top = INT64_MAX,
                              .bottom = INT64_MIN,
                              .text_left = INT64_MAX,
                              .text_right = INT64_MIN,
                              .open_top = !note && (!opens || composed > p.first_line)}}};
        /* In a table's cell, the cell's content edges stand for its column's. */
        table_place here = {0};
        TRY(litryn_input_table_place_of(iv, of, &w->p->table_spans, &here));
        if (here.table)
        {
            b->part.part.cell_left = here.left + here.inset[3];
            b->part.part.cell_right = here.right - here.inset[1];
        }
        if (box->width_kind == 1 && !note)
        {
            TRY(text_reach(w, of));
            b->part.part.text_left = w->text.left;
            b->part.part.text_right = w->text.right;
        }
    }
    litryn_native_box_part *part = &b->part.part;
    for (size_t l = line; l < end; ++l)
    {
        const litryn_layout_unit top = placed_top(d, l);
        const litryn_layout_unit bottom = placed_bottom(d, l);
        part->top = top < part->top ? top : part->top;
        part->bottom = bottom > part->bottom ? bottom : part->bottom;
        if (box->width_kind == 1 && note)
        {
            line_reach(d, l, &part->text_left, &part->text_right);
        }
    }
    b->of = of;
    b->closes = closes;
    b->next = composed + (end - line);
    b->more = b->next < p.first_line + p.line_count;
    return LITRYN_OK;
}

/* The column at `site`, its lines read once, in order: tables and boxes open and close as their
 * paragraphs begin and end. */
static litryn_result read_column(column_walk *w, const column_site *site, column_row *row)
{
    const litryn_text_display_view *d = w->display;
    open_box box = {0};
    size_t past = 0; /* The paragraph after the table's part read last. */
    w->site = site;
    w->loose = false;
    for (size_t k = site->range; k < site->range + site->ranges; ++k)
    {
        const litryn_glyph_placed_range *r = &d->placed[k];
        const size_t last = litryn_text_display_page_paragraph(d, r->page, r->line + r->count - 1);
        TRY(last < w->items->paragraph_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
        TRY(row_read(w, row, LINES_OWN, r->page, r->line, last, r->composition + r->count));
        for (size_t line = r->line, end; line < r->line + r->count; line = end)
        {
            const size_t i = litryn_text_display_page_paragraph(d, r->page, line);
            const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(d->composition, i);
            const size_t composed = r->composition + (line - r->line);
            const size_t left = p.first_line + p.line_count - composed;
            end = left < r->line + r->count - line ? line + left : r->line + r->count;
            ++w->walked;
            TRY(i >= past ? read_table(w, i, row, &past) : LITRYN_OK);
            TRY(read_box(w, &box, i, line, end, composed, row));
        }
    }
    TRY(box_end(w, &box, row));
    row->loose = w->loose;
    return LITRYN_OK;
}

/* Whether what a row of the column on page `page`, the same page of both displays, read there or
 * on another page stands as it did: the whole page, or on one that changed the lines read. */
static bool read_stands(column_walk *w, const column_read *r, size_t page)
{
    const litryn_text_display_view *d = w->display;
    const litryn_text_display_view *o = w->before;
    page += r->page;
    if (page >= o->page_count || !litryn_text_display_page_exact(d, page) ||
        !litryn_text_display_page_exact(o, page))
    {
        return false;
    }
    const litryn_glyph_geometry_page now = litryn_text_display_page_at(d, page);
    const litryn_glyph_geometry_page then = litryn_text_display_page_at(o, page);
    const size_t line = now.first_line + r->line;
    if (!litryn_page_moves_run(w->moves, &w->near_run, page) &&
        (r->line + r->lines > now.line_count || r->line + r->lines > then.line_count ||
         !litryn_text_display_lines_stand(d, line, o, then.first_line + r->line, r->lines)))
    {
        return false;
    }
    const size_t own = litryn_text_display_page_paragraph(d, page, line);
    const size_t was = litryn_text_display_page_paragraph(o, page, then.first_line + r->line);
    if (own < r->before || was < r->before || (own == r->before) != (was == r->before) ||
        r->after > w->items->paragraph_count - own)
    {
        return false;
    }
    /* Every chunk of their text was kept, and the first of what comes after them. */
    const litryn_text_sequence *text = w->items->chunks;
    const size_t first = litryn_text_place_of_paragraph(&w->chunk, text, own - r->before)->index;
    const size_t next = litryn_text_place_of_paragraph(&w->chunk, text, own + r->after)->index;
    const size_t stood =
        litryn_text_place_of_paragraph(&w->chunk_before, w->kept.taken->was, was - r->before)
            ->index;
    for (size_t i = first; i <= next; i = w->kept.end)
    {
        if (litryn_evaluated_kept(&w->kept, i) != stood + (i - first))
        {
            return false;
        }
    }
    const size_t past = litryn_text_display_page_composition_line(d, page, line) + r->lines;
    return row_odd(w->items, own, own + r->after) == r->odd &&
           (litryn_text_display_read_source_line(&w->reader, past) != SIZE_MAX) == r->goes_on &&
           !set_without_repeats(w, own - r->before, own + r->after - 1);
}

/* Whether the column at `t` shows the lines that its row read as its own. */
static bool lines_stand(const column_walk *w, const column_row *row, const column_site *t)
{
    const litryn_text_display_view *d = w->display;
    const size_t top = litryn_text_display_page_at(d, t->page).first_line;
    const column_read *read = row->reads.data;
    size_t own = 0;
    for (size_t i = 0; i < row->reads.length; ++i)
    {
        if (read[i].which == LINES_OWN)
        {
            const litryn_glyph_placed_range *r = &d->placed[t->range + own];
            if (own++ == t->ranges || r->line - top != read[i].line || r->count != read[i].lines)
            {
                return false;
            }
        }
    }
    return own == t->ranges;
}

/* Whether the column at `t` shows again before its lines (`after`: after them) the rows that its
 * row read, or none where that read none. */
static litryn_result again_stands(column_walk *w, const column_row *row, const column_site *t,
                                  bool after, bool *same)
{
    const litryn_text_display_view *d = w->display;
    const litryn_glyph_placed_range *edge = &d->placed[t->range + (after ? t->ranges - 1 : 0)];
    const size_t i =
        litryn_text_display_page_paragraph(d, t->page, edge->line + (after ? edge->count - 1 : 0));
    written_rows now;
    bool shown;
    TRY(shown_rows(w, i, after, &now, &shown));
    const column_read *read = row->reads.data;
    size_t k = 0;
    while (k < row->reads.length && read[k].which != (after ? LINES_FEET : LINES_HEADS))
    {
        ++k;
    }
    *same = shown == (k < row->reads.length) &&
            (!shown ||
             (read[k].page == now.page - t->page &&
              read[k].line == now.line - litryn_text_display_page_at(d, now.page).first_line &&
              read[k].lines ==
                  now.past - litryn_text_display_page_composition_line(d, now.page, now.line)));
    return LITRYN_OK;
}

/* Whether the text of each box as wide as it that goes on past the column at `t` reaches as far as
 * its row read. */
static litryn_result texts_stand(column_walk *w, const column_row *row, const column_site *t,
                                 bool *same)
{
    const box_part *parts = row->parts.data;
    const litryn_paragraph_box *boxes = row->boxes.data;
    for (size_t i = 0; *same && i < row->parts.length; ++i)
    {
        const litryn_native_box_part *part = &parts[i].part;
        if (boxes[parts[i].box].width_kind == 1 && (part->open_top || part->open_bottom))
        {
            const size_t at =
                litryn_text_display_page_paragraph(w->display, t->page, t->line + part->line);
            TRY(text_reach(w, litryn_input_text_at(w->items, at)));
            *same = !w->text.loose && w->text.left == part->text_left &&
                    w->text.right == part->text_right;
        }
    }
    return LITRYN_OK;
}

/* A column stands where its page shows the lines it showed and all that its row read stands. */
static litryn_result column_stands(void *user, size_t was, size_t now, bool *same)
{
    column_walk *w = user;
    const column_site *s = (const column_site *)w->was->column_sites.data + was;
    const column_site *t = (const column_site *)w->p->column_sites.data + now;
    *same = s->page == t->page;
    w->work->walked = litryn_stage_sum(w->work->walked, 1);
    if (*same)
    {
        const column_row *row =
            litryn_driver_record_at(w->was->columns.sequence, &w->rows_before, was);
        const column_read *reads = row->reads.data;
        *same = !row->lacks && !row->loose && lines_stand(w, row, t);
        for (size_t i = 0; *same && i < row->reads.length; ++i)
        {
            w->work->walked = litryn_stage_sum(w->work->walked, 1);
            *same = read_stands(w, reads + i, t->page);
        }
        for (size_t side = 0; *same && side < 2; ++side)
        {
            TRY(again_stands(w, row, t, side, same));
        }
        TRY(texts_stand(w, row, t, same));
    }
    return LITRYN_OK;
}

/* A column stands for none but the one that stood at its line of its page. */
static litryn_result column_candidate(void *user, size_t now, size_t from, size_t end, size_t *was)
{
    column_walk *w = user;
    const column_site *sites = w->was->column_sites.data;
    const column_site *t = (const column_site *)w->p->column_sites.data + now;
    const size_t line = t->line - litryn_text_display_page_at(w->display, t->page).first_line;
    size_t low = from;
    for (size_t high = end; low < high;)
    {
        const size_t mid = low + (high - low) / 2;
        const column_site *s = sites + mid;
        const bool before =
            s->page != t->page
                ? s->page < t->page
                : s->line - litryn_text_display_page_at(w->before, s->page).first_line < line;
        w->work->walked = litryn_stage_sum(w->work->walked, 1);
        low = before ? mid + 1 : low;
        high = before ? high : mid;
    }
    *was = low < end && low != *was && sites[low].page == t->page ? low : SIZE_MAX;
    return LITRYN_OK;
}

static void row_hold(void *user, const void *record)
{
    (void)user;
    ++((column_row *)record)->references;
}

static void row_drop(void *user, const void *record)
{
    (void)user;
    column_row *row = (column_row *)record;
    if (!--row->references)
    {
        litryn_vector_destroy(&row->boxes);
        litryn_vector_destroy(&row->paints);
        litryn_vector_destroy(&row->tables);
        litryn_vector_destroy(&row->parts);
        litryn_vector_destroy(&row->bands);
        litryn_vector_destroy(&row->again);
        litryn_vector_destroy(&row->reads);
        litryn_stop_table_destroy(&row->stops);
        litryn_deallocate(row->allocator, row, sizeof(*row), _Alignof(column_row));
    }
}

static const litryn_driver_records column_records = {.hold = row_hold, .drop = row_drop};

static litryn_result row_init(column_row *r, litryn_allocator a)
{
    *r = (column_row){.allocator = a, .references = 1};
    TRY(litryn_vector_init(&r->boxes, a, sizeof(litryn_paragraph_box),
                           _Alignof(litryn_paragraph_box)));
    TRY(litryn_vector_init(&r->paints, a, sizeof(litryn_native_table_paint),
                           _Alignof(litryn_native_table_paint)));
    TRY(litryn_vector_init(&r->tables, a, sizeof(table_part_start), _Alignof(table_part_start)));
    TRY(litryn_vector_init(&r->parts, a, sizeof(box_part), _Alignof(box_part)));
    TRY(litryn_vector_init(&r->bands, a, sizeof(litryn_inspection_band),
                           _Alignof(litryn_inspection_band)));
    TRY(litryn_vector_init(&r->again, a, sizeof(shown_again), _Alignof(shown_again)));
    TRY(litryn_vector_init(&r->reads, a, sizeof(column_read), _Alignof(column_read)));
    return litryn_stop_table_init(&r->stops, a);
}

static bool boxes_same(const column_row *a, const column_row *b)
{
    const litryn_paragraph_box *x = a->boxes.data;
    const litryn_paragraph_box *y = b->boxes.data;
    bool same = a->boxes.length == b->boxes.length;
    for (size_t i = 0; same && i < a->boxes.length; ++i)
    {
        same = litryn_paragraph_box_same(&a->stops, x + i, &b->stops, y + i);
    }
    return same;
}

static bool tables_same(const column_row *a, const column_row *b)
{
    const table_part_start *from = a->tables.data;
    const table_part_start *to = b->tables.data;
    const litryn_native_table_paint *x = a->paints.data;
    const litryn_native_table_paint *y = b->paints.data;
    bool same = a->tables.length == b->tables.length && a->paints.length == b->paints.length;
    for (size_t i = 0; same && i < a->tables.length; ++i)
    {
        same = from[i].line == to[i].line && from[i].first == to[i].first &&
               from[i].count == to[i].count;
    }
    for (size_t i = 0; same && i < a->paints.length; ++i)
    {
        same = x[i].box == y[i].box && !memcmp(x[i].rect, y[i].rect, sizeof(x[i].rect)) &&
               !memcmp(x[i].span, y[i].span, sizeof(x[i].span));
    }
    return same;
}

static bool parts_same(const column_row *a, const column_row *b)
{
    const box_part *x = a->parts.data;
    const box_part *y = b->parts.data;
    bool same = a->parts.length == b->parts.length;
    for (size_t i = 0; same && i < a->parts.length; ++i)
    {
        const litryn_native_box_part *p = &x[i].part;
        const litryn_native_box_part *q = &y[i].part;
        same = x[i].box == y[i].box && p->line == q->line && p->top == q->top &&
               p->bottom == q->bottom && p->text_left == q->text_left &&
               p->text_right == q->text_right && p->cell_left == q->cell_left &&
               p->cell_right == q->cell_right && p->open_top == q->open_top &&
               p->open_bottom == q->open_bottom;
    }
    return same;
}

static bool again_same(const column_row *a, const column_row *b)
{
    const litryn_inspection_band *g = a->bands.data;
    const litryn_inspection_band *h = b->bands.data;
    const shown_again *s = a->again.data;
    const shown_again *t = b->again.data;
    bool same = a->bands.length == b->bands.length && a->again.length == b->again.length &&
                a->lacks == b->lacks;
    for (size_t i = 0; same && i < a->bands.length; ++i)
    {
        same = g[i].line == h[i].line && g[i].top == h[i].top && g[i].bottom == h[i].bottom;
    }
    for (size_t i = 0; same && i < a->again.length; ++i)
    {
        same = s[i].page == t[i].page && s[i].repeat.line == t[i].repeat.line &&
               s[i].repeat.anchor == t[i].repeat.anchor &&
               s[i].repeat.inline_offset == t[i].repeat.inline_offset &&
               s[i].repeat.block_offset == t[i].repeat.block_offset &&
               s[i].repeat.after == t[i].repeat.after;
    }
    return same;
}

static bool reads_same(const column_row *a, const column_row *b)
{
    const column_read *x = a->reads.data;
    const column_read *y = b->reads.data;
    bool same = a->reads.length == b->reads.length && a->loose == b->loose;
    for (size_t i = 0; same && i < a->reads.length; ++i)
    {
        same = x[i].which == y[i].which && x[i].page == y[i].page && x[i].line == y[i].line &&
               x[i].lines == y[i].lines && x[i].before == y[i].before && x[i].after == y[i].after &&
               x[i].odd == y[i].odd && x[i].goes_on == y[i].goes_on;
    }
    return same;
}

static litryn_result row_equal(void *user, const litryn_driver_chunk *x,
                               const litryn_driver_chunk *y, bool *same)
{
    (void)user;
    const column_row *a = x->record;
    const column_row *b = y->record;
    *same = boxes_same(a, b) && tables_same(a, b) && parts_same(a, b) && again_same(a, b) &&
            reads_same(a, b);
    return LITRYN_OK;
}

static void row_shape(void *user, const litryn_driver_chunk *x, litryn_u64 *shape)
{
    (void)user;
    const column_row *row = x->record;
    *shape = (litryn_u64)row->paints.length ^ ((litryn_u64)row->again.length << 24) ^
             ((litryn_u64)row->parts.length << 48);
}

static litryn_result column_rows(void *user, litryn_row_writer *writer, size_t first, size_t length,
                                 const void *prefix)
{
    (void)prefix;
    column_walk *w = user;
    const column_site *sites = w->p->column_sites.data;
    for (size_t i = first; i < first + length; ++i)
    {
        column_row *row = NULL;
        TRY(litryn_allocate(w->store, sizeof(*row), _Alignof(column_row), (void **)&row));
        litryn_result s = row_init(row, w->store);
        w->walked = 0;
        s = s == LITRYN_OK ? read_column(w, sites + i, row) : s;
        if (s == LITRYN_OK)
        {
            litryn_row_visited(writer, w->walked);
            const size_t counts[LITRYN_DRIVER_SPACES] = {1, row->tables.length, row->parts.length,
                                                         row->bands.length, row->again.length};
            s = litryn_row_emit(writer, row, counts, 0, NULL);
        }
        row_drop(NULL, row);
        TRY(s);
    }
    return LITRYN_OK;
}

/* The columns of every exact page, in the order of its lines. */
static litryn_result list_columns(column_walk *w)
{
    const litryn_text_display_view *d = w->display;
    for (size_t page = litryn_text_display_next_exact(d, 0); page < d->page_count;
         page = litryn_text_display_next_exact(d, page + 1))
    {
        w->work->walked = litryn_stage_sum(w->work->walked, 1);
        const size_t lines = litryn_text_display_page_at(d, page).line_count;
        for (size_t i = d->page_lines[page].range;
             lines && i < d->placed_count && d->placed[i].page == page;)
        {
            const column_site first = {.range = i, .page = page, .line = d->placed[i].line};
            column_site site = first;
            while (i < d->placed_count && one_column(&d->placed[i], &d->placed[first.range]))
            {
                ++i;
            }
            site.ranges = i - first.range;
            TRY(litryn_vector_append(&w->p->column_sites, &site, 1));
        }
    }
    return LITRYN_OK;
}

/* What the rows hold, with this display's line and page numbers. */
static litryn_result place_columns(column_walk *w)
{
    litryn_native_presentation *p = w->p;
    const column_site *sites = p->column_sites.data;
    size_t counts[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(p->columns.sequence, counts);
    TRY(litryn_vector_reserve_exact(&p->table_parts, counts[1]));
    TRY(litryn_vector_reserve_exact(&p->box_parts, counts[2]));
    TRY(litryn_vector_reserve_exact(&p->table_bands, counts[3]));
    TRY(litryn_vector_reserve_exact(&p->table_repeats, counts[4]));
    litryn_driver_reader reader = {0};
    for (size_t i = 0; i < p->column_sites.length; ++i)
    {
        const column_row *row = litryn_driver_record_at(p->columns.sequence, &reader, i);
        const column_site *site = sites + i;
        const table_part_start *tables = row->tables.data;
        for (size_t k = 0; k < row->tables.length; ++k)
        {
            const litryn_native_table_part part = {
                .line = site->line + tables[k].line,
                .count = tables[k].count,
                .paints = (const litryn_native_table_paint *)row->paints.data + tables[k].first,
                .boxes = row->boxes.data,
                .box_count = row->boxes.length,
                .stops = &row->stops};
            TRY(litryn_vector_push(&p->table_parts, &part, sizeof(part)));
        }
        const box_part *parts = row->parts.data;
        for (size_t k = 0; k < row->parts.length; ++k)
        {
            litryn_native_box_part part = parts[k].part;
            part.line += site->line;
            part.box = (const litryn_paragraph_box *)row->boxes.data + parts[k].box;
            part.stops = &row->stops;
            TRY(litryn_vector_push(&p->box_parts, &part, sizeof(part)));
        }
        const litryn_inspection_band *bands = row->bands.data;
        for (size_t k = 0; k < row->bands.length; ++k)
        {
            litryn_inspection_band band = bands[k];
            band.line += site->line;
            TRY(litryn_vector_push(&p->table_bands, &band, sizeof(band)));
        }
        const shown_again *again = row->again.data;
        for (size_t k = 0; k < row->again.length; ++k)
        {
            litryn_native_table_repeat r = again[k].repeat;
            r.line +=
                litryn_text_display_page_at(w->display, site->page + again[k].page).first_line;
            r.anchor += site->line;
            r.page.own = site->page;
            TRY(litryn_vector_push(&p->table_repeats, &r, sizeof(r)));
        }
        const size_t *lacking = p->lacking_pages.data;
        const size_t lacked = p->lacking_pages.length;
        if (row->lacks && (!lacked || lacking[lacked - 1] != site->page))
        {
            TRY(litryn_vector_append(&p->lacking_pages, &site->page, 1));
        }
        w->work->copied = litryn_stage_sum(w->work->copied, 1);
    }
    return LITRYN_OK;
}

bool litryn_native_page_whole(const litryn_native_presentation *p,
                              const litryn_text_display_view *d, size_t page)
{
    const size_t *lacking = p->lacking_pages.data;
    size_t low = 0;
    for (size_t high = p->lacking_pages.length; low < high;)
    {
        const size_t mid = low + (high - low) / 2;
        low = lacking[mid] < page ? mid + 1 : low;
        high = lacking[mid] < page ? high : mid;
    }
    return litryn_text_display_page_exact(d, page) &&
           (low == p->lacking_pages.length || lacking[low] != page);
}

static litryn_result vectors_init(column_walk *w, const litryn_vector *stood)
{
    const litryn_allocator a = w->a;
    litryn_native_presentation *p = w->p;
    TRY(litryn_vector_init(&p->column_sites, a, sizeof(column_site), _Alignof(column_site)));
    TRY(litryn_vector_init(&p->table_parts, a, sizeof(litryn_native_table_part),
                           _Alignof(litryn_native_table_part)));
    TRY(litryn_vector_init(&p->box_parts, a, sizeof(litryn_native_box_part),
                           _Alignof(litryn_native_box_part)));
    TRY(litryn_vector_init(&p->table_repeats, a, sizeof(litryn_native_table_repeat),
                           _Alignof(litryn_native_table_repeat)));
    TRY(litryn_vector_init(&p->table_bands, a, sizeof(litryn_inspection_band),
                           _Alignof(litryn_inspection_band)));
    TRY(litryn_vector_init(&p->lacking_pages, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&w->rows, a, sizeof(placed_row), _Alignof(placed_row)));
    TRY(litryn_vector_init(&w->heads, a, sizeof(placed_row), _Alignof(placed_row)));
    TRY(litryn_vector_init(&w->feet, a, sizeof(placed_row), _Alignof(placed_row)));
    TRY(litryn_vector_init(&w->painted, a, sizeof(placed_row), _Alignof(placed_row)));
    TRY(litryn_vector_init(&w->spanning, a, sizeof(span_down), _Alignof(span_down)));
    TRY(litryn_vector_init(&w->edges, a, sizeof(litryn_layout_unit), _Alignof(litryn_layout_unit)));
    TRY(litryn_vector_init(&w->without, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&w->written, a, sizeof(const litryn_table_part *),
                           _Alignof(const litryn_table_part *)));
    const litryn_text_layout_stand_in *in = stood->data;
    for (size_t i = 0; i < stood->length; ++i)
    {
        if (in[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS)
        {
            TRY(litryn_vector_append(&w->without, &in[i].logical_start, 1));
        }
    }
    return LITRYN_OK;
}

static void scratch_destroy(column_walk *w)
{
    litryn_vector_destroy(&w->rows);
    litryn_vector_destroy(&w->heads);
    litryn_vector_destroy(&w->feet);
    litryn_vector_destroy(&w->painted);
    litryn_vector_destroy(&w->spanning);
    litryn_vector_destroy(&w->edges);
    litryn_vector_destroy(&w->written);
    litryn_vector_destroy(&w->without);
}

/* A row per column, those of the last presentation that stand taken. */
static litryn_result make_columns(column_walk *w, const litryn_live_native_policy *policy)
{
    const litryn_native_presentation *was = w->was;
    const litryn_row_stage stage = {.scratch = w->a,
                                    .store = w->store,
                                    .count = w->p->column_sites.length,
                                    .records = &column_records,
                                    .stage = {.user = w,
                                              .ids = policy->ids,
                                              .shape = row_shape,
                                              .equal = row_equal,
                                              .verify = policy->verify_pages},
                                    .make = column_rows};
    const litryn_row_matcher matcher = {
        .user = w, .stands = column_stands, .candidate = column_candidate};
    litryn_vector changes;
    TRY(litryn_vector_init(&changes, w->a, sizeof(litryn_edit_range), _Alignof(litryn_edit_range)));
    litryn_result s =
        was ? litryn_rows_match(&matcher, was->column_sites.length, stage.count, &changes)
            : LITRYN_OK;
    s = s == LITRYN_OK ? litryn_rows_build(&stage, was ? &was->columns : NULL, changes.data,
                                           changes.length, NULL, w->work, &w->p->columns)
                       : s;
    litryn_vector_destroy(&changes);
    return s;
}

litryn_result litryn_native_collect_columns(
    litryn_allocator a, litryn_native_presentation *p, const litryn_document_result *document,
    const litryn_vector *stood, const litryn_live_native_policy *policy,
    const litryn_native_presentation *was, const litryn_evaluated_taken *taken,
    const litryn_page_moves *moves, litryn_stage_count *work)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    litryn_text_display_view before;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    if (!display.framed || !p->inputs || !display.placed ||
        !(litryn_driver_sequence_flags(p->inputs->rows.sequence) &
          (1u << INPUT_BOXES | 1u << INPUT_TABLE_START)))
    {
        return LITRYN_OK;
    }
    column_walk w = {.a = a,
                     .p = p,
                     .work = work,
                     .store = p->inputs->records,
                     .items = &items,
                     .display = &display,
                     .reader = litryn_text_display_read(&display)};
    if (was && was->columns.sequence && was->column_sites.length && taken && moves->runs.length)
    {
        TRY(litryn_text_display_get(litryn_render_frame_display(was->frame), &before));
        w.was = was;
        w.before = &before;
        w.moves = moves;
        w.kept.taken = taken;
    }
    litryn_result s = vectors_init(&w, stood);
    s = s == LITRYN_OK ? list_columns(&w) : s;
    s = s == LITRYN_OK && p->column_sites.length ? make_columns(&w, policy) : s;
    s = s == LITRYN_OK && p->column_sites.length ? place_columns(&w) : s;
    scratch_destroy(&w);
    return s;
}
