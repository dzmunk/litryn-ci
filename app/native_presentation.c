#include "native_layout_inputs.h"
#include "native_timing.h"
#ifdef LITRYN_TEXT_OPTIMIZER
#include "paragraph_optimizer.h"
#endif
#include "authored_reuse.h"
#include "authored_value.h"
#include "evaluated_html.h"
#include "font_outline.h"
#include "native_inspection_packet.h"
#include "native_page_targets.h"
#include "native_policy.h"
#include "native_presentation.h"
#include "native_semantics.h"
#include "native_table_grid.h"
#include "optical_kerning.h"
#include "page_geometry.h"
#include "snapshot_chunks.h"
#include "text_object_place.h"
#include "text_svg.h"
#include "typesetting_harfbuzz.h"
#include <stddef.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

litryn_native_capture_limits litryn_native_capture_default_limits(void)
{
    return (litryn_native_capture_limits){
        /* No artificial ceiling (DEVELOPMENT "No artificial limits"): a document's pages, lines,
         * clusters, glyphs, mappings and bytes are bounded by the memory they take, which refuses
         * cleanly when an allocation really fails. The counts are still debited and reported. */
        .display = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .outlines = {SIZE_MAX, SIZE_MAX, SIZE_MAX, INT64_MAX},
        /* Counts, storage and construction work have no fixed allowance either; a depth, and the
         * visits and candidates of one query, stay as bounds on a single operation's work. */
        .targets = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .gaps = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX},
        .inspection = {SIZE_MAX, SIZE_MAX, 1000, 8000000, 1000, SIZE_MAX, false, false, 0},
        .edit = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, 8000000, SIZE_MAX, SIZE_MAX, SIZE_MAX,
                 SIZE_MAX, SIZE_MAX, false, false}};
}

/* A vector of `count` zeros. */
static litryn_result zeros(litryn_vector *v, size_t count)
{
    TRY(litryn_vector_reserve_exact(v, count));
    if (count)
    {
        memset(v->data, 0, count * v->element_size);
    }
    v->length = count;
    return LITRYN_OK;
}

/* A paragraph not read yet, in the runs of collect_boxes. */
#define RUN_UNREAD SIZE_MAX

/* The runs of paragraphs [first, end), which begin and end where no box runs on, into `runs`, and
 * a copy of each box they draw, equal boxes once. */
static litryn_result read_boxes(litryn_native_presentation *p,
                                const litryn_text_itemization_view *items, size_t first, size_t end,
                                size_t *runs)
{
    size_t open = 0;
    for (size_t i = first; i < end; ++i)
    {
        runs[i] = 0;
        const litryn_paragraph_box *box = litryn_input_paragraph_box(items, i);
        if (!box || litryn_text_paragraph_of(items, i)->list_marker)
        {
            continue; /* A marker takes its item's run, below. */
        }
        litryn_layout_unit sides[4] = {0};
        bool opens = false, closes = false;
        TRY(litryn_input_paragraph_box_sides(items, i, sides, &opens, &closes));
        if (opens || !open)
        {
            litryn_paragraph_box held = *box;
            TRY(litryn_paragraph_box_translate(&held, &p->stops,
                                               litryn_typography_stop_lists(items->typography)));
            const litryn_paragraph_box *copies = p->boxes.data;
            size_t copy = 0;
            while (copy < p->boxes.length && !litryn_paragraph_box_equal(&copies[copy], &held))
            {
                ++copy;
            }
            if (copy == p->boxes.length)
            {
                TRY(litryn_vector_append(&p->boxes, &held, 1));
            }
            litryn_native_box_run run = {
                .box = copy, .first = SIZE_MAX, .text_left = INT64_MAX, .text_right = INT64_MIN};
            /* In a table's cell, the cell's content edges stand for its column's. */
            table_place here = {0};
            TRY(litryn_input_table_place_of(items, i, &p->table_spans, &here));
            if (here.table)
            {
                run.cell_left = here.left + here.inset[3];
                run.cell_right = here.right - here.inset[1];
            }
            TRY(litryn_vector_append(&p->box_runs, &run, 1));
            open = p->box_runs.length;
        }
        runs[i] = open;
        open = closes ? 0 : open;
    }
    for (size_t i = end; i-- > first;)
    {
        /* A marker belongs to the run of the item it hangs in. */
        if (litryn_text_paragraph_of(items, i)->list_marker && i + 1 < items->paragraph_count &&
            runs[i + 1] != RUN_UNREAD)
        {
            runs[i] = runs[i + 1];
        }
    }
    return LITRYN_OK;
}

/* Each line's run on the pages whose lines are placed, and where each run's lines stand. */
static litryn_result place_boxes(litryn_native_presentation *p,
                                 const litryn_text_itemization_view *items,
                                 const litryn_text_display_view *display, const size_t *runs)
{
    size_t *line_runs = p->line_runs.data;
    bool *line_apart = p->line_apart.data;
    /* A footnote area (LANGUAGE §8) is a box of its own: the rule over its notes stands at
     * the top of each area, a carried note's too, once however many runs its notes were read
     * in. */
    size_t area_run = 0;
    size_t area_of = 0;
    litryn_line_box area = {0};
    for (size_t l = litryn_text_display_next_held(display, 0, display->line_count);
         l < display->line_count;
         l = litryn_text_display_next_held(display, l + 1, display->line_count))
    {
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(display, l);
        size_t run = line.paragraph < items->paragraph_count ? runs[line.paragraph] : 0;
        run = run == RUN_UNREAD ? 0 : run;
        if (run && display->framed && litryn_input_footnote_body(items, line.paragraph))
        {
            const litryn_line_box column = litryn_text_display_line_column(display, l);
            litryn_native_box_run copy = ((const litryn_native_box_run *)p->box_runs.data)[run - 1];
            if (!area_run || area_of != copy.box || column.page != area.page ||
                column.frame != area.frame || column.left != area.left || column.top != area.top)
            {
                copy.first = SIZE_MAX;
                copy.text_left = INT64_MAX;
                copy.text_right = INT64_MIN;
                TRY(litryn_vector_append(&p->box_runs, &copy, 1));
                area_run = p->box_runs.length;
                area_of = copy.box;
                area = column;
            }
            run = area_run;
        }
        line_runs[l] = run;
        line_apart[l] = line.paragraph < items->paragraph_count && !run &&
                        litryn_input_apart(items, line.paragraph);
        if (!run || !display->framed)
        {
            continue;
        }
        litryn_native_box_run *r = &((litryn_native_box_run *)p->box_runs.data)[run - 1];
        if (r->first == SIZE_MAX)
        {
            r->first = r->last = line.input_line;
        }
        r->first = line.input_line < r->first ? line.input_line : r->first;
        r->last = line.input_line > r->last ? line.input_line : r->last;
        if (line.cluster_count)
        {
            /* Where layout placed it: a nudged line's box moved with it, its column did not. */
            const litryn_layout_unit column_left = litryn_text_display_line_column(display, l).left;
            const litryn_layout_unit left = line.inline_origin - line.nudge[0] - column_left;
            const litryn_layout_unit right = left + line.logical_inline_advance;
            r->text_left = left < r->text_left ? left : r->text_left;
            r->text_right = right > r->text_right ? right : r->text_right;
        }
    }
    return LITRYN_OK;
}

/* The runs of paragraphs sharing a box as layout placed them (litryn_input_paragraph_box_sides
 * decides where one opens and closes), each line's run, and a copy of each box they draw, equal
 * boxes once: of the paragraphs with a line on a page whose lines are placed, each with the whole
 * of its box (litryn_input_together), whose lines are placed too where the page is exact. */
static litryn_result collect_boxes(litryn_allocator a, litryn_native_presentation *p,
                                   const litryn_document_result *document)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    litryn_text_near near = {0};
    items.near = &near;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    bool any =
        p->inputs && (litryn_driver_sequence_flags(p->inputs->rows.sequence) & (1u << INPUT_BOXES));
    for (size_t i = 0; !p->inputs && i < items.paragraph_count && !any; ++i)
    {
        any = litryn_input_paragraph_box(&items, i) != NULL;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&p->boxes, a, sizeof(litryn_paragraph_box),
                           _Alignof(litryn_paragraph_box)));
    TRY(litryn_stop_table_init(&p->stops, a));
    TRY(litryn_vector_init(&p->box_runs, a, sizeof(litryn_native_box_run),
                           _Alignof(litryn_native_box_run)));
    TRY(litryn_vector_init(&p->line_runs, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&p->line_apart, a, sizeof(bool), _Alignof(bool)));
    TRY(zeros(&p->line_runs, display.line_count));
    TRY(zeros(&p->line_apart, display.line_count));
    size_t *runs = NULL; /* Per input paragraph: one more than its run, or zero. */
    TRY(litryn_allocate(a, items.paragraph_count * sizeof(size_t), _Alignof(size_t),
                        (void **)&runs));
    for (size_t i = 0; i < items.paragraph_count; ++i)
    {
        runs[i] = RUN_UNREAD;
    }
    /* In composition order, which is the paragraphs'. */
    litryn_result s = LITRYN_OK;
    for (size_t k = 0; s == LITRYN_OK && k < display.placed_count; ++k)
    {
        const litryn_glyph_placed_range *r =
            &display.placed[display.placed_order ? display.placed_order[k] : k];
        if (!litryn_text_display_page_held(&display, r->page))
        {
            continue;
        }
        size_t first = litryn_text_display_page_paragraph(&display, r->page, r->line);
        size_t end =
            litryn_text_display_page_paragraph(&display, r->page, r->line + r->count - 1) + 1;
        end = end < items.paragraph_count ? end : items.paragraph_count;
        if (first >= end)
        {
            continue;
        }
        s = litryn_input_together(&items, p->inputs, &first, &end);
        while (first < end && runs[first] != RUN_UNREAD)
        {
            ++first; /* Read with the range before it. */
        }
        s = s == LITRYN_OK ? read_boxes(p, &items, first, end, runs) : s;
    }
    s = s == LITRYN_OK ? place_boxes(p, &items, &display, runs) : s;
    litryn_deallocate(a, runs, items.paragraph_count * sizeof(size_t), _Alignof(size_t));
    return s;
}

/* Append one table part's paint: `box`, masked to its fill (paint 1), its stroke (2) or both. */
static litryn_result table_part(litryn_native_presentation *p, const litryn_stop_table *from,
                                size_t line, const litryn_paragraph_box *box, unsigned paint,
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
    const litryn_native_table_paint record = {
        .line = line, .box = at, .rect = {rect[0], rect[1], rect[2], rect[3]}};
    return litryn_vector_append(&p->table_paints, &record, 1);
}

/* A rule's part (table_part's stroke), its gradient spanning `whole`, the table's box (LANGUAGE
 * §5: a gradient spans its object's bounding box, and a rule's object is its table). */
static litryn_result table_rule_part(litryn_native_presentation *p, const litryn_stop_table *from,
                                     size_t line, const litryn_paragraph_box *rule,
                                     const litryn_layout_unit rect[4],
                                     const litryn_layout_unit whole[4])
{
    const size_t before = p->table_paints.length;
    TRY(table_part(p, from, line, rule, 2, rect));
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

static litryn_layout_unit placed_bottom(const litryn_text_display_view *d, size_t line)
{
    return litryn_text_display_line_placed(d, line)->block_end -
           litryn_text_display_line_placed(d, line)->nudge[1];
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

static litryn_result measure_row(const litryn_text_itemization_view *iv,
                                 const litryn_text_display_view *d, size_t first, size_t end,
                                 const size_t (*lines)[2], const litryn_vector *measure,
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
        const litryn_layout_unit cell_top = placed_top(d, lines[at][0]) - reach[0];
        /* A quarter-turned cell's lines lie across it: it stands its measure (the length its lines
         * turn in, on each of them) and its insets deep. */
        const litryn_layout_unit cell_height =
            cell.cell && (cell.cell->turn & 1u)
                ? litryn_text_display_line_placed(d, lines[at][0])->turn_measure + cell.inset[0] +
                      cell.inset[2]
                : placed_lowest(d, lines[last][0], lines[last][1]) + reach[1] - cell_top;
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

/* The last row of a part, `count` rows as painted, that a cell of its row `*down` spans
 * `rows_spanned` from: the rows after it there up to that one, or the last before a break or a
 * repeated row. */
static litryn_result span_foot(const litryn_text_itemization_view *iv, const litryn_vector *measure,
                               const placed_row *rows, size_t count, unsigned rows_spanned,
                               size_t *down)
{
    table_place place;
    TRY(litryn_input_table_place_of(iv, rows[*down].first, measure, &place));
    unsigned ordinal = place.row->ordinal;
    for (unsigned k = 1; k < rows_spanned && *down + 1 < count; ++k)
    {
        TRY(litryn_input_table_place_of(iv, rows[*down + 1].first, measure, &place));
        if (place.row->ordinal != ++ordinal)
        {
            break;
        }
        ++*down;
    }
    return LITRYN_OK;
}

/* One part of a table as layout placed it, rows [rows, + count) all in the column of display line
 * `anchor`, its first, header and footer rows repeated there included: its parts in paint order,
 * the table's fill, rows' fills (each over its alternate fill), cells' fills, the inner rules,
 * cells', rows' and the table's strokes. Each part is drawn as a whole table: its fill, outer
 * stroke and corners close where it breaks; a row rule stands between its rows. `edges` holds its
 * columns' edges where it writes its widths (NULL: none written), `written` a row's cells'
 * records while it is painted. */
static litryn_result paint_table(litryn_native_presentation *p,
                                 const litryn_text_itemization_view *iv,
                                 const litryn_text_display_view *d, const placed_row *rows,
                                 size_t count, size_t anchor, litryn_layout_unit *edges,
                                 litryn_vector *written)
{
    const litryn_stop_table *from = litryn_typography_stop_lists(iv->typography);
    /* Resolved as layout resolved it: against the thread's narrowest column, or its span's, from
     * this column's left. */
    const litryn_vector *measure = &p->table_spans;
    table_place place;
    TRY(litryn_input_table_place_of(iv, rows[0].first, measure, &place));
    const litryn_table *t = place.table;
    litryn_native_table_grid grid;
    TRY(litryn_native_table_columns(&place.in, t, place.measure, &grid));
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
    TRY(table_part(p, from, anchor, &t->box, 1, whole));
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
                /* Every other body row's alternate fill, under its own (LANGUAGE §8),
                 * counted in the table from its first body row, so across breaks. */
                if (t->alternating && !row->header && !row->footer &&
                    (row->ordinal - t->header_rows) % 2 == 1)
                {
                    TRY(table_part(p, from, anchor, &t->alternate, 1, band));
                }
                TRY(table_part(p, from, anchor, &row->box, 1, band));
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
                size_t down = r;
                TRY(own[k] ? span_foot(iv, measure, rows, count, own[k]->row_span, &down)
                           : LITRYN_OK);
                litryn_layout_unit left_edge;
                litryn_layout_unit right_edge;
                TRY(litryn_input_table_edge(&grid, start, &left_edge));
                TRY(litryn_input_table_edge(&grid, end, &right_edge));
                const litryn_layout_unit rect[4] = {x0 + left_edge, rows[r].top, x0 + right_edge,
                                                    rows[down].bottom};
                if (pass == 2 && t->column_rule && end < t->columns)
                {
                    const litryn_paragraph_box rule = table_rule_box(&t->box, &t->rules[1], 1);
                    TRY(table_rule_part(p, from, anchor, &rule, rect, whole));
                }
                if (own[k])
                {
                    TRY(table_part(p, from, anchor, &own[k]->box, pass, rect));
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
                    TRY(table_rule_part(p, from, anchor, &rule, run, whole));
                }
            }
        }
    }
    for (size_t r = 0; r < count; ++r)
    {
        TRY(litryn_input_table_place_of(iv, rows[r].first, measure, &place));
        const litryn_layout_unit band[4] = {x0, rows[r].top, x1, rows[r].bottom};
        TRY(table_part(p, from, anchor, &place.row->box, 2, band));
    }
    return table_part(p, from, anchor, &t->box, 2, whole);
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
static litryn_result collect_table(litryn_allocator a, litryn_native_presentation *p,
                                   const litryn_text_itemization_view *iv,
                                   const litryn_text_display_view *d, size_t first, size_t end,
                                   const size_t (*lines)[2], const litryn_vector *stood,
                                   size_t *next_stood)
{
    const size_t capacity = end - first;
    placed_row *rows = NULL;
    TRY(litryn_allocate(a, capacity * sizeof(*rows), _Alignof(placed_row), (void **)&rows));
    size_t count = 0;
    litryn_result s = LITRYN_OK;
    for (size_t i = first; s == LITRYN_OK && i < end;)
    {
        placed_row row;
        bool placed = true;
        table_place here;
        table_place next;
        s = litryn_input_table_place_of(iv, i, &p->table_spans, &here);
        size_t row_end = i;
        while (s == LITRYN_OK && row_end < end)
        {
            s = litryn_input_table_place_of(iv, row_end, &p->table_spans, &next);
            if (s != LITRYN_OK || !litryn_input_same_row(&here, &next))
            {
                break;
            }
            placed &= lines[row_end][0] != SIZE_MAX;
            ++row_end;
        }
        if (s != LITRYN_OK || !placed)
        {
            break;
        }
        s = measure_row(iv, d, i, row_end, lines, &p->table_spans, &row);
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
        if (r && one_column(placed_box(d, lines[rows[r].first][0]),
                            placed_box(d, lines[rows[r - 1].first][0])))
        {
            const litryn_layout_unit height = rows[r].bottom - rows[r].top;
            rows[r].top = rows[r - 1].bottom;
            rows[r].bottom = rows[r].top + height;
        }
        for (size_t i = rows[r].first; s == LITRYN_OK && i < rows[r].end;)
        {
            table_place cell;
            table_place next;
            s = litryn_input_table_place_of(iv, i, &p->table_spans, &cell);
            size_t last = i;
            while (s == LITRYN_OK && last + 1 < rows[r].end)
            {
                s = litryn_input_table_place_of(iv, last + 1, &p->table_spans, &next);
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
                                  ? litryn_text_display_line_placed(d, lines[i][0])->turn_measure +
                                        cell.inset[0] + cell.inset[2]
                                  : placed_lowest(d, lines[last][0], lines[last][1]) + reach[1] -
                                        (placed_top(d, lines[i][0]) - reach[0])};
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
        const bool parts = r + 1 < count && !one_column(placed_box(d, lines[rows[r + 1].first][0]),
                                                        placed_box(d, lines[rows[r].first][0]));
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
    /* Its header rows, placed at its start, and its footer rows, when placed, at its end; but a
     * table in a footnote is set as the note's paragraphs (LANGUAGE "Problems and their
     * stand-ins", 3418): no row of it is repeated. */
    const size_t line = count ? lines[rows[0].first][0] : 0;
    const bool noted =
        count && litryn_text_display_page_flow(d, litryn_text_display_line_page(d, line), line) ==
                     LITRYN_PAGE_FLOW_NOTES;
    size_t heads = 0;
    size_t feet = 0;
    while (!noted && heads < count && rows[heads].header)
    {
        ++heads;
    }
    while (!noted && feet < count - heads && rows[count - 1 - feet].footer)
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
        s = litryn_input_table_place_of(iv, rows[0].first, &p->table_spans, &place);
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
        const litryn_line_box column = placed_box(d, lines[rows[r].first][0]);
        size_t e = r + 1;
        while (e < count && one_column(placed_box(d, lines[rows[e].first][0]), column))
        {
            ++e;
        }
        const size_t anchor = lines[rows[r].first][0];
        const size_t last = lines[rows[e - 1].end - 1][1];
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
            const litryn_line_box at = litryn_text_display_line_box(d, lines[from[0].first][0]);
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
                for (size_t l = lines[i][0]; s == LITRYN_OK && l <= lines[i][1]; ++l)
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
        s = s == LITRYN_OK ? paint_table(p, iv, d, painted, n, anchor, edges, &written) : s;
        if (s == LITRYN_OK && p->table_paints.length > from)
        {
            ((size_t *)p->line_tables.data)[anchor] = from + 1;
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

/* Every table of the story as layout placed it (LANGUAGE §8): its parts' paint, and for each
 * part's first placed line, one more than its first record. `stood`: the layout's stand-ins. */
static litryn_result collect_tables(litryn_allocator a, litryn_native_presentation *p,
                                    const litryn_document_result *document,
                                    const litryn_vector *stood)
{
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    if (!litryn_typography_summary_of(items.typography).tables || !display.framed)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&p->table_paints, a, sizeof(litryn_native_table_paint),
                           _Alignof(litryn_native_table_paint)));
    TRY(litryn_vector_init(&p->table_repeats, a, sizeof(litryn_native_table_repeat),
                           _Alignof(litryn_native_table_repeat)));
    TRY(litryn_vector_init(&p->table_bands, a, sizeof(litryn_inspection_band),
                           _Alignof(litryn_inspection_band)));
    TRY(litryn_vector_init(&p->line_tables, a, sizeof(size_t), _Alignof(size_t)));
    if (!p->boxes.element_size)
    {
        TRY(litryn_vector_init(&p->boxes, a, sizeof(litryn_paragraph_box),
                               _Alignof(litryn_paragraph_box)));
        TRY(litryn_stop_table_init(&p->stops, a));
    }
    TRY(zeros(&p->line_tables, display.line_count));
    /* Each paragraph's first and last display line; SIZE_MAX when it has none, and for its last
     * alone when one of its lines is not placed (litryn_text_display_page_held). */
    size_t (*lines)[2] = NULL;
    TRY(litryn_allocate(a, items.paragraph_count * sizeof(*lines), _Alignof(size_t),
                        (void **)&lines));
    for (size_t i = 0; i < items.paragraph_count; ++i)
    {
        lines[i][0] = lines[i][1] = SIZE_MAX;
    }
    for (size_t l = litryn_text_display_next_held(&display, 0, display.line_count);
         l < display.line_count;
         l = litryn_text_display_next_held(&display, l + 1, display.line_count))
    {
        const size_t paragraph = litryn_text_display_line_paragraph(&display, l);
        if (paragraph < items.paragraph_count)
        {
            lines[paragraph][0] = lines[paragraph][0] == SIZE_MAX ? l : lines[paragraph][0];
            lines[paragraph][1] = l;
        }
    }
    for (size_t k = 0; k < display.placed_count; ++k)
    {
        const litryn_glyph_placed_range *r = &display.placed[k];
        if (litryn_text_display_page_held(&display, r->page))
        {
            continue;
        }
        const size_t last =
            litryn_text_display_page_paragraph(&display, r->page, r->line + r->count - 1);
        for (size_t i = litryn_text_display_page_paragraph(&display, r->page, r->line);
             i <= last && i < items.paragraph_count; ++i)
        {
            lines[i][0] = r->line;
            lines[i][1] = SIZE_MAX;
        }
    }
    litryn_result s = LITRYN_OK;
    size_t next_stood = 0;
    for (size_t i = 0; s == LITRYN_OK && i < items.paragraph_count;)
    {
        table_place here;
        s = litryn_input_table_place_of(&items, i, &p->table_spans, &here);
        if (s != LITRYN_OK || !here.table)
        {
            ++i;
            continue;
        }
        size_t end = i + 1;
        bool away = lines[i][0] != SIZE_MAX && lines[i][1] == SIZE_MAX;
        while (s == LITRYN_OK && end < items.paragraph_count)
        {
            table_place next;
            s = litryn_input_table_place_of(&items, end, &p->table_spans, &next);
            if (s != LITRYN_OK || !litryn_input_same_table(&here, &next))
            {
                break;
            }
            away |= lines[end][0] != SIZE_MAX && lines[end][1] == SIZE_MAX;
            ++end;
        }
        if (away)
        {
            i = end; /* No exact page holds a line of it (litryn_input_places_of). */
            continue;
        }
        if (s == LITRYN_OK)
        {
            s = collect_table(a, p, &items, &display, i, end, (const size_t (*)[2])lines, stood,
                              &next_stood);
        }
        i = end;
    }
    litryn_deallocate(a, lines, items.paragraph_count * sizeof(*lines), _Alignof(size_t));
    return s;
}

/* A direct owner's locator in a result with locators (the session's reuse-backed one). */
static bool locate_owner(const void *user, litryn_authored_handle owner, const void **domain,
                         litryn_u64 *token)
{
    const litryn_authored_result *authored = user;
    litryn_authored_locator locator;
    if (!litryn_authored_result_has_locators(authored) ||
        litryn_authored_locator_from_handle(authored, owner, &locator) != LITRYN_OK)
    {
        return false;
    }
    *domain = locator.domain;
    *token = locator.token;
    return true;
}

void litryn_native_presentation_destroy(litryn_native_presentation *p)
{
    if (!p)
    {
        return;
    }
    litryn_native_edit_capture_destroy(&p->interaction);
    litryn_page_semantics_destroy(&p->page_semantics);
    litryn_section_unit **units = p->chunk_units.data;
    for (size_t i = 0; i < p->chunk_units.length; ++i)
    {
        litryn_section_unit_drop(units[i]);
    }
    litryn_vector_destroy(&p->chunk_units);
    units = p->context_units.data;
    for (size_t i = 0; i < p->context_units.length; ++i)
    {
        litryn_section_unit_drop(units[i]);
    }
    litryn_vector_destroy(&p->context_units);
    litryn_vector_destroy(&p->context_firsts);
    litryn_vector_destroy(&p->target_runs);
    litryn_snapshot_written_drop(p->previous_write);
    litryn_snapshot_written_drop(p->written);
    litryn_native_inspection_destroy(p->inspection);
    litryn_forward_targets_destroy(&p->edits);
    litryn_visual_answers_destroy(&p->answers);
    litryn_text_layout_continuation_destroy(p->continuation);
    litryn_render_frame_destroy(p->frame);
    litryn_source_text_drop(p->source);
    litryn_vector_destroy(&p->html);
    litryn_vector_destroy(&p->stand_ins);
    litryn_vector_destroy(&p->figures);
    litryn_vector_destroy(&p->objects);
    litryn_vector_destroy(&p->placed_composed);
    litryn_vector_destroy(&p->links);
    litryn_vector_destroy(&p->formulas);
    litryn_vector_destroy(&p->spans);
    litryn_vector_destroy(&p->labels);
    litryn_held_text_destroy(&p->names);
    litryn_vector_destroy(&p->headings);
    litryn_vector_destroy(&p->placed_tables);
    litryn_vector_destroy(&p->placed_figures);
    litryn_vector_destroy(&p->placed_items);
    litryn_vector_destroy(&p->semantic_bytes);
    litryn_vector_destroy(&p->tags);
    litryn_vector_destroy(&p->paragraph_tags);
    litryn_vector_destroy(&p->semantic_notes);
    litryn_vector_destroy(&p->paragraph_labels);
    litryn_driver_sequence_drop(p->semantic_chunks);
    litryn_vector_destroy(&p->boxes);
    litryn_stop_table_destroy(&p->stops);
    litryn_vector_destroy(&p->box_runs);
    litryn_vector_destroy(&p->line_runs);
    litryn_vector_destroy(&p->line_apart);
    litryn_vector_destroy(&p->table_paints);
    litryn_vector_destroy(&p->table_repeats);
    litryn_vector_destroy(&p->table_bands);
    litryn_vector_destroy(&p->table_spans);
    litryn_vector_destroy(&p->line_tables);
    litryn_layout_inputs_drop(p->inputs);
    *p = (litryn_native_presentation){0};
}

/* Whether x's page p is one it holds records for: every page with no display (a whole capture). */
static bool held_page(const litryn_text_display_view *d, size_t p)
{
    return !d || litryn_text_display_page_exact(d, p);
}

/* Whether two inspections hold equal regions and contributors on the pages x's display `d` makes
 * exact (NULL: every page, and as many of each), x holding none on another page: regions run in
 * page order, so y's on those pages, in order, are x's. */
static bool captures_equal(const litryn_native_inspection *x, const litryn_native_inspection *y,
                           const litryn_text_display_view *d)
{
    litryn_inspection_view a;
    litryn_inspection_view b;
    litryn_inspection_work w;
    if (litryn_native_inspection_get(x, &a, &w) != LITRYN_OK ||
        litryn_native_inspection_get(y, &b, &w) != LITRYN_OK ||
        a.component_count != b.component_count || a.pages != b.pages || a.lines > b.lines ||
        a.clusters > b.clusters || a.edit_target_count != b.edit_target_count ||
        (!d && (a.lines != b.lines || a.clusters != b.clusters)) ||
        a.region_count > b.region_count || a.contributor_count > b.contributor_count ||
        (!d && (a.region_count != b.region_count || a.contributor_count != b.contributor_count)))
    {
        return false;
    }
    /* Each side read through its own segments: a shared chunk is compared like any other. */
    size_t i = 0;
    for (size_t k = 0; k < b.region_count; ++k)
    {
        litryn_inspection_region rx;
        litryn_inspection_region qx;
        if (litryn_native_inspection_region(y, k, &qx) != LITRYN_OK)
        {
            return false;
        }
        if (!held_page(d, qx.page))
        {
            continue;
        }
        if (i == a.region_count || litryn_native_inspection_region(x, i++, &rx) != LITRYN_OK)
        {
            return false;
        }
        const litryn_inspection_region *r = &rx;
        const litryn_inspection_region *q = &qx;
        if (r->left != q->left || r->top != q->top || r->right != q->right ||
            r->bottom != q->bottom || r->page != q->page || r->line != q->line ||
            r->cluster != q->cluster || r->contributor_count != q->contributor_count ||
            r->kind != q->kind || r->ordinary != q->ordinary ||
            r->layout_generated != q->layout_generated || r->direct_source != q->direct_source ||
            r->edit_state != q->edit_state || r->edit_target != q->edit_target ||
            (!d && r->first_contributor != q->first_contributor))
        {
            return false;
        }
        for (size_t c = 0; c < r->contributor_count; ++c)
        {
            size_t cx;
            size_t cy;
            if (litryn_native_inspection_contributor(x, r->first_contributor + c, &cx) !=
                    LITRYN_OK ||
                litryn_native_inspection_contributor(y, q->first_contributor + c, &cy) !=
                    LITRYN_OK ||
                cx != cy)
            {
                return false;
            }
        }
    }
    return i == a.region_count;
}

typedef struct native_clock
{
    litryn_u64 previous;
    size_t slot;
    litryn_u64 *times;
} native_clock;

static void clock_stage(native_clock *timer, size_t slot)
{
    const litryn_u64 now = litryn_native_cpu_now();
    const litryn_u64 elapsed = litryn_native_cpu_elapsed(timer->previous, now);
    if (elapsed <= UINT64_MAX - timer->times[timer->slot])
    {
        timer->times[timer->slot] += elapsed;
    }
    timer->previous = now;
    timer->slot = slot;
}

static void layout_stage(void *user, litryn_text_layout_phase phase)
{
    native_clock *timer = user;
    size_t slot;
    switch (phase)
    {
        case LITRYN_TEXT_LAYOUT_SHAPE:
            slot = 1;
            break;
        case LITRYN_TEXT_LAYOUT_BREAK:
            slot = 2;
            break;
        case LITRYN_TEXT_LAYOUT_HYPHENATION:
            slot = 3;
            break;
        case LITRYN_TEXT_LAYOUT_COMPOSE:
            slot = 4;
            break;
        case LITRYN_TEXT_LAYOUT_GEOMETRY:
            slot = 5;
            break;
        case LITRYN_TEXT_LAYOUT_CAPTURE:
            slot = 6;
            break;
        default:
            return;
    }
    clock_stage(timer, slot);
}

static void svg_stage(void *user, unsigned stage)
{
    litryn_serialization_svg(user, stage);
}

static void optimizer_stage(void *user, unsigned stage, size_t paragraph)
{
    native_clock *timer = user;
    (void)paragraph;
    clock_stage(timer, stage < 4 ? stage : 4);
}

/* Whether page p of the display holds one of `bands`, which stand in the order of their lines. */
static bool page_banded(const litryn_vector *bands, const litryn_text_display_view *d, size_t p)
{
    const litryn_glyph_geometry_page page = litryn_text_display_page_at(d, p);
    const litryn_inspection_band *b = bands->data;
    size_t low = 0;
    size_t high = bands->length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        low = b[middle].line < page.first_line ? middle + 1 : low;
        high = b[middle].line < page.first_line ? high : middle;
    }
    return low < bands->length && b[low].line - page.first_line < page.line_count;
}

/* A line on a page holding a repeated table row's band (LANGUAGE §8), in this display or the
 * last, is captured afresh, as its page is: a band follows rows elsewhere, which no moved line's
 * records show, so a moved line's regions would keep a band it lost or lack one it gained. */
static litryn_result unband_moves(litryn_allocator a, const litryn_text_display_view *shown,
                                  const litryn_text_display *previous, const litryn_vector *now,
                                  const litryn_vector *before, litryn_vector *moves)
{
    litryn_text_display_view last;
    TRY(litryn_text_display_get(previous, &last));
    const size_t pages = shown->page_count + last.page_count;
    bool *banded = NULL;
    TRY(litryn_allocate(a, pages ? pages : 1, _Alignof(bool), (void **)&banded));
    memset(banded, 0, pages ? pages : 1);
    litryn_result s = LITRYN_OK;
    const litryn_inspection_band *bands = now->data;
    for (size_t k = 0; s == LITRYN_OK && k < now->length; ++k)
    {
        s = bands[k].line < shown->line_count &&
                    litryn_text_display_line_page(shown, bands[k].line) < shown->page_count
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT;
        if (s == LITRYN_OK)
        {
            banded[litryn_text_display_line_page(shown, bands[k].line)] = true;
        }
    }
    bands = before->data;
    for (size_t k = 0; s == LITRYN_OK && k < before->length; ++k)
    {
        s = bands[k].line < last.line_count &&
                    litryn_text_display_line_page(&last, bands[k].line) < last.page_count
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT;
        if (s == LITRYN_OK)
        {
            banded[shown->page_count + litryn_text_display_line_page(&last, bands[k].line)] = true;
        }
    }
    litryn_line_move *m = moves->data;
    for (size_t i = 0; s == LITRYN_OK && i < moves->length && i < shown->line_count; ++i)
    {
        if (m[i].from == SIZE_MAX)
        {
            continue;
        }
        if (m[i].from >= last.line_count ||
            litryn_text_display_line_page(shown, i) >= shown->page_count ||
            litryn_text_display_line_page(&last, m[i].from) >= last.page_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (banded[litryn_text_display_line_page(shown, i)] ||
            banded[shown->page_count + litryn_text_display_line_page(&last, m[i].from)])
        {
            m[i].from = SIZE_MAX;
        }
    }
    litryn_deallocate(a, banded, pages ? pages : 1, _Alignof(bool));
    return s;
}

/* A quarter-turned table cell (`rotation`, LANGUAGE §8) whose lines do not fit across it once
 * turned is refused at its text (problem 3155; text layout refuses a list in any turned cell). A
 * link's rectangle (pdf_fragment.turn), a strike's or a line's box (litryn_text_rule.axes) and an
 * inline picture (litryn_native_figure.axes) turn with its text. A turned cell holds no
 * paragraph box (typography refuses one) or maths at all. */
static litryn_result turned_fit(const litryn_document_result *document,
                                const litryn_vector *measures, litryn_text_layout_report *layout)
{
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    size_t at = SIZE_MAX;
    /* A quarter-turned cell's lines, from its first line's top to its last line's end, lie across
     * its cell once turned: they fit between its content's edges. */
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(layout->display, &shown));
    for (size_t p = 0; p < shown.page_count; ++p)
    {
        if (!litryn_text_display_page_held(&shown, p))
        {
            return LITRYN_OK; /* Only text with nothing turned leaves a page's lines unplaced. */
        }
    }
    for (size_t l = 0; l < shown.line_count && at == SIZE_MAX;)
    {
        const size_t paragraph = litryn_text_display_line_paragraph(&shown, l);
        table_place here = {0};
        if (paragraph < items.paragraph_count)
        {
            TRY(litryn_input_table_place_of(&items, paragraph, measures, &here));
        }
        if (!here.cell || !(here.cell->turn & 1u))
        {
            ++l;
            continue;
        }
        const litryn_layout_unit top = litryn_text_display_line_placed(&shown, l)->block_start;
        litryn_layout_unit bottom = litryn_text_display_line_placed(&shown, l)->block_end;
        size_t next = l + 1;
        for (; next < shown.line_count &&
               litryn_text_display_line_paragraph(&shown, next) < items.paragraph_count;
             ++next)
        {
            table_place there;
            TRY(litryn_input_table_place_of(
                &items, litryn_text_display_line_paragraph(&shown, next), measures, &there));
            if (!litryn_input_same_cell(&here, &there))
            {
                break;
            }
            bottom = litryn_text_display_line_placed(&shown, next)->block_end > bottom
                         ? litryn_text_display_line_placed(&shown, next)->block_end
                         : bottom;
        }
        const litryn_layout_unit across = here.right - here.inset[1] - here.left - here.inset[3];
        if (bottom - top > across)
        {
            at = litryn_text_paragraph_get(&items, paragraph).logical_start;
        }
        l = next;
    }
    if (at != SIZE_MAX)
    {
        litryn_text_display_destroy(layout->display);
        layout->display = NULL;
        layout->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN;
        layout->logical_start = at;
    }
    return LITRYN_OK;
}

/* Where the construct is written that made occurrence `i` of the text or holds it. */
static bool made_at(const litryn_evaluated_snapshot *view, size_t i, litryn_authored_origin *out)
{
    litryn_text_cursor at = {0};
    litryn_authored_handle maker = litryn_authored_handle_null();
    while (!litryn_authored_handle_is_valid(maker) && i < view->occurrence_count)
    {
        const litryn_content_occurrence_node o =
            litryn_content_occurrence_node_at(view->records.chunks, &at, i);
        maker = o.authored;
        i = o.parent;
    }
    return view->story_authored && litryn_authored_handle_is_valid(maker) &&
           litryn_authored_result_origin(view->story_authored, maker, 0, out) == LITRYN_OK &&
           out->length;
}

/* Where the text at logical offset `start` is written: the call whose component made it, its own
 * bytes, or the construct that generates it (a page number, a contents entry); false where none
 * is. */
static bool written_at(const litryn_evaluated_snapshot *view, size_t start,
                       litryn_authored_origin *out)
{
    litryn_evaluated_mapping_cursor at = {0};
    for (size_t i = 0; i < view->mapping_count; ++i)
    {
        const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(view, &at, i);
        if (start < m.source.logical_start ||
            start - m.source.logical_start >= m.source.logical_length)
        {
            continue;
        }
        if (m.placed.component != SIZE_MAX)
        {
            *out = litryn_evaluated_component_origin(view, m.placed.component);
            return true;
        }
        if (m.source.origin.length)
        {
            *out = m.source.origin;
            return true;
        }
        if (made_at(view, m.source.owner.occurrence, out))
        {
            return true;
        }
    }
    return false;
}

/* Where paragraph `i` is written: its text, else the marker of its empty line or its object, else
 * what holds it. */
static bool paragraph_at(const litryn_evaluated_snapshot *view,
                         const litryn_text_itemization_view *placed, size_t i,
                         litryn_authored_origin *out)
{
    const litryn_text_paragraph p = litryn_text_paragraph_get(placed, i);
    if (p.logical_length && written_at(view, p.logical_start, out))
    {
        return true;
    }
    *out = p.marker_origin;
    return out->length ||
           (view->story_authored && litryn_authored_handle_is_valid(p.owner) &&
            litryn_authored_result_origin(view->story_authored, p.owner, 0, out) == LITRYN_OK &&
            out->length);
}

/* Where the page marks text set without what it could not take, at paragraph `told` less one, or
 * for zero at the one starting at logical `start` (LANGUAGE "Problems and their stand-ins"): the
 * box of that paragraph's lines in the frame its first line is set in, on that frame's page.
 * Unmarked when no line of it is set in a frame. */
static void stand_in_mark(const litryn_text_display_view *d, size_t start, size_t told,
                          litryn_publishing_problem *problem)
{
    size_t first = SIZE_MAX;
    const size_t lines = d->framed ? d->line_count : 0;
    /* The paragraphs it may start in are placed (litryn_input_places_of). */
    for (size_t l = litryn_text_display_next_held(d, 0, lines); l < lines && first == SIZE_MAX;
         l = litryn_text_display_next_held(d, l + 1, lines))
    {
        first = (told ? litryn_text_display_line_paragraph(d, l) == told - 1
                      : litryn_text_display_line_logical_start(d, l) == start)
                    ? l
                    : SIZE_MAX;
    }
    if (first == SIZE_MAX)
    {
        return;
    }
    const litryn_line_box at = litryn_text_display_line_box(d, first);
    litryn_i64 box[4] = {at.left, at.top, at.right, at.bottom};
    const litryn_glyph_geometry_page on = litryn_text_display_page_at(d, at.page);
    for (size_t l = on.first_line; l < on.first_line + on.line_count; ++l)
    {
        const litryn_line_box b = litryn_text_display_line_box(d, l);
        if (litryn_text_display_line_paragraph(d, l) !=
                litryn_text_display_line_paragraph(d, first) ||
            b.frame != at.frame || b.page != at.page)
        {
            continue;
        }
        box[0] = b.left < box[0] ? b.left : box[0];
        box[1] = b.top < box[1] ? b.top : box[1];
        box[2] = b.right > box[2] ? b.right : box[2];
        box[3] = b.bottom > box[3] ? b.bottom : box[3];
    }
    problem->marked = true;
    problem->mark_owner = SIZE_MAX;
    problem->mark_page = at.page;
    problem->mark_frame = at.frame;
    memcpy(problem->mark, box, sizeof(box));
}

/* The object at a column's edge whose paragraph starts at logical `start`, or with `any` the first
 * such object: its paragraph holds no text, its construct its origin. */
static bool edge_object_at(const litryn_text_itemization_view *placed, size_t start, bool any,
                           litryn_authored_origin *out)
{
    litryn_text_cursor at = {0};
    for (size_t i = litryn_text_sequence_find(placed->chunks, 0, LITRYN_TEXT_PART_OBJECT);
         i != SIZE_MAX;
         i = litryn_text_sequence_find(placed->chunks, i + 1, LITRYN_TEXT_PART_OBJECT))
    {
        const litryn_text_paragraph p = litryn_text_paragraph_at(placed, &at, i);
        if (p.record->edge && p.marker_origin.length && (any || p.logical_start == start))
        {
            *out = p.marker_origin;
            return true;
        }
    }
    return false;
}

/* A frame whose `vertical-align` is left out: the problem at that value, marked by the box of the
 * frame's columns. */
static litryn_result unaligned_at(const litryn_publishing *publishing, size_t frame,
                                  litryn_publishing_problem *problem)
{
    litryn_publishing_view graph;
    TRY(litryn_publishing_get(publishing, &graph));
    const litryn_publishing_frame *f = litryn_publishing_frame_at(graph.order, frame).definition;
    litryn_publishing_column_box first;
    litryn_publishing_column_box last;
    TRY(litryn_publishing_column_materialize(publishing, frame, 0, &first));
    TRY(litryn_publishing_column_materialize(publishing, frame, f->columns - 1, &last));
    problem->origin = f->align_value;
    problem->marked = true;
    problem->mark_owner = SIZE_MAX;
    problem->mark_page = first.page;
    problem->mark_frame = frame;
    problem->mark[0] = first.left < last.left ? first.left : last.left;
    problem->mark[1] = first.top;
    problem->mark[2] = first.right > last.right ? first.right : last.right;
    problem->mark[3] = first.bottom;
    return LITRYN_OK;
}

/* The table the paragraph starting at logical `start` stands in, or NULL. */
static const litryn_table *table_at(const litryn_text_itemization_view *placed, size_t start)
{
    litryn_text_cursor at = {0};
    size_t i = litryn_text_cursor_seek_byte(&at, placed->chunks, start, true)->index;
    while (i < placed->paragraph_count &&
           litryn_text_paragraph_at(placed, &at, i).logical_start < start)
    {
        ++i;
    }
    return i < placed->paragraph_count ? litryn_input_table(placed, i) : NULL;
}

/* Each paragraph text layout set without lanes or a span it could not take, and each text set
 * without the wraps it could not be set beside, as the problem it is, where its text is written and
 * marked where it is set (LANGUAGE "Problems and their stand-ins"), into p->stand_ins: lines moved
 * into a wrap at the object at a column's edge that moves them, and a frame's lines not moved at
 * its `vertical-align`. */
static litryn_result stand_in_problems(litryn_allocator a, const litryn_publishing *publishing,
                                       const litryn_evaluated_snapshot *view,
                                       const litryn_text_itemization_view *placed,
                                       const litryn_text_display *display,
                                       const litryn_vector *found, litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(display, &shown));
    litryn_result s = litryn_vector_init(&p->stand_ins, a, sizeof(litryn_publishing_problem),
                                         _Alignof(litryn_publishing_problem));
    const litryn_text_layout_stand_in *stood = found->data;
    const litryn_table *table = NULL;
    for (size_t i = 0; s == LITRYN_OK && i < found->length; ++i)
    {
        static const litryn_publishing_hint hints[] = {
            [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS] = LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS,
            [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH] = LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,
            [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS] = LITRYN_PUBLISHING_HINT_SPAN_COLUMNS,
            [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH] = LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW] = LITRYN_PUBLISHING_HINT_WRAP_FLOW,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST] = LITRYN_PUBLISHING_HINT_WRAP_LIST,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP] = LITRYN_PUBLISHING_HINT_WRAP_CAP,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE] = LITRYN_PUBLISHING_HINT_WRAP_FIRST_LINE,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE] = LITRYN_PUBLISHING_HINT_WRAP_BALANCE,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES] = LITRYN_PUBLISHING_HINT_WRAP_NOTES,
            [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR] = LITRYN_PUBLISHING_HINT_WRAP_ANCHOR,
            [LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW] = LITRYN_PUBLISHING_HINT_ANCHOR_FLOW,
            [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW] = LITRYN_PUBLISHING_HINT_FOOTNOTE_FLOW,
            [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE] = LITRYN_PUBLISHING_HINT_FOOTNOTE_TABLE,
            [LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN] = LITRYN_PUBLISHING_HINT_CELL_TURN,
            [LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS] = LITRYN_PUBLISHING_HINT_TABLE_ROWS,
            [LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_HEADER] = LITRYN_PUBLISHING_HINT_TABLE_ROWS,
            [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN] = LITRYN_PUBLISHING_HINT_FRAME_ALIGN,
            [LITRYN_TEXT_LAYOUT_REFUSAL_COLUMN_ROOM] = LITRYN_PUBLISHING_HINT_COLUMN_ROOM,
            [LITRYN_TEXT_LAYOUT_REFUSAL_SCRIPT_SIZE] = LITRYN_PUBLISHING_HINT_SCRIPT_SIZE};
        litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED};
        if ((size_t)stood[i].refusal >= sizeof(hints) / sizeof(*hints) || !hints[stood[i].refusal])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        problem.hint = hints[stood[i].refusal];
        if (problem.hint == LITRYN_PUBLISHING_HINT_TABLE_ROWS)
        {
            /* Told once a table, at its first row without them that has room alone. */
            const size_t start = stood[i].logical_start;
            const litryn_table *const last = table;
            const litryn_table *const in = table_at(placed, start);
            size_t j = i + 1;
            while (j < found->length && stood[j].logical_start == start &&
                   stood[j].refusal != LITRYN_TEXT_LAYOUT_REFUSAL_COLUMN_ROOM)
            {
                ++j;
            }
            if (in == last || (j < found->length && stood[j].logical_start == start))
            {
                continue;
            }
            table = in;
        }
        if (stood[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN)
        {
            s = unaligned_at(publishing, stood[i].frame, &problem);
            s = s == LITRYN_OK && problem.origin.length
                    ? litryn_vector_append(&p->stand_ins, &problem, 1)
                    : s;
        }
        else if (stood[i].paragraph
                     ? paragraph_at(view, placed, stood[i].paragraph - 1, &problem.origin)
                     : ((stood[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR ||
                         stood[i].refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW) &&
                        edge_object_at(placed, stood[i].logical_start, false, &problem.origin)) ||
                           written_at(view, stood[i].logical_start, &problem.origin))
        {
            stand_in_mark(&shown, stood[i].logical_start, stood[i].paragraph, &problem);
            s = litryn_vector_append(&p->stand_ins, &problem, 1);
        }
    }
    return s;
}

/* Where mapping `i` is written: its own bytes, else the call whose component made it; empty where
 * neither is. */
static litryn_authored_origin mapping_origin(const litryn_evaluated_snapshot *view,
                                             litryn_evaluated_mapping_cursor *at, size_t i)
{
    const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(view, at, i);
    return m.source.origin.length ? m.source.origin
           : m.placed.component != SIZE_MAX
               ? litryn_evaluated_component_origin(view, m.placed.component)
               : (litryn_authored_origin){0};
}

/* Where mapping `i` is written, or the nearest text after it that is written, else before it: a
 * list marker's is its item's. */
static litryn_authored_origin mapping_written(const litryn_evaluated_snapshot *view, size_t i)
{
    litryn_evaluated_mapping_cursor at = {0};
    litryn_authored_origin origin = {0};
    for (size_t k = i; k < view->mapping_count && !origin.length; ++k)
    {
        origin = mapping_origin(view, &at, k);
    }
    for (size_t k = i; k-- > 0 && !origin.length;)
    {
        origin = mapping_origin(view, &at, k);
    }
    return origin;
}

/* Each run that is no text, standing as one U+FFFD (LANGUAGE "Problems and their stand-ins",
 * 3380), as the problem it is, into p->stand_ins: at the run's bytes, or where the text holding it
 * was made, marked where its U+FFFD is set and unmarked where it is set in no frame. Only
 * paragraphs holding one are read, and their lines are placed (litryn_input_places_of). */
static litryn_result malformed_problems(const litryn_evaluated_snapshot *view,
                                        const litryn_text_itemization_view *placed,
                                        const litryn_text_display *display,
                                        litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(display, &shown));
    litryn_text_cursor chunk = {0};
    for (size_t q = litryn_text_sequence_find(placed->chunks, 0, LITRYN_TEXT_PART_MALFORMED);
         q != SIZE_MAX;
         q = litryn_text_sequence_find(placed->chunks, q + 1, LITRYN_TEXT_PART_MALFORMED))
    {
        const litryn_text_paragraph paragraph_at = litryn_text_paragraph_at(placed, &chunk, q);
        const litryn_text_paragraph *paragraph = &paragraph_at;
        for (size_t i = paragraph->first_mapping;
             i < paragraph->first_mapping + paragraph->mapping_count; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(placed, &chunk, i);
            if (m.role != LITRYN_TEXT_ITEM_MALFORMED)
            {
                continue;
            }
            litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                                 .hint = LITRYN_PUBLISHING_HINT_MALFORMED_TEXT,
                                                 .origin = mapping_written(view, i)};
            const size_t lines = shown.framed ? shown.line_count : 0;
            for (size_t l = litryn_text_display_next_held(&shown, 0, lines);
                 l < lines && !problem.marked;
                 l = litryn_text_display_next_held(&shown, l + 1, lines))
            {
                const litryn_glyph_geometry_line line_value =
                    litryn_text_display_line_at(&shown, l);
                const litryn_glyph_geometry_line *line = &line_value;
                if (m.logical_start < line->logical_start ||
                    m.logical_start - line->logical_start >= line->logical_length)
                {
                    continue;
                }
                if (!litryn_text_display_line_exact(&shown, l))
                {
                    /* A pending page holds no character's place: its line's, until it is exact. */
                    const litryn_line_box at = litryn_text_display_line_box(&shown, l);
                    const litryn_i64 whole[4] = {at.left, line->block_start, at.right,
                                                 line->block_end};
                    problem.marked = true;
                    problem.mark_owner = SIZE_MAX;
                    problem.mark_page = at.page;
                    problem.mark_frame = at.frame;
                    memcpy(problem.mark, whole, sizeof(whole));
                    continue;
                }
                for (size_t k = line->first_cluster;
                     k < line->first_cluster + line->cluster_count && !problem.marked; ++k)
                {
                    const litryn_text_display_cluster c = litryn_text_display_cluster_at(&shown, k);
                    if (m.logical_start < c.logical_start ||
                        m.logical_start - c.logical_start >= c.logical_length)
                    {
                        continue;
                    }
                    const litryn_glyph_geometry_cluster *g = &c.geometry;
                    const litryn_i64 box[4] = {
                        g->inline_start < g->inline_end ? g->inline_start : g->inline_end,
                        line->block_start,
                        g->inline_start < g->inline_end ? g->inline_end : g->inline_start,
                        line->block_end};
                    problem.marked = true;
                    problem.mark_owner = SIZE_MAX;
                    problem.mark_page = litryn_text_display_line_box(&shown, l).page;
                    problem.mark_frame = litryn_text_display_line_box(&shown, l).frame;
                    memcpy(problem.mark, box, sizeof(box));
                }
            }
            TRY(litryn_vector_append(&p->stand_ins, &problem, 1));
        }
    }
    return LITRYN_OK;
}

static litryn_result create(litryn_allocator a, const litryn_document_result *document,
                            const litryn_source *source, const litryn_syntax_tree *syntax,
                            const litryn_authored_result *authored, litryn_u64 publication,
                            const litryn_live_native_policy *policy,
                            litryn_evaluated_limits projection, size_t cap,
                            const litryn_authored_edit_post_selection *post,
                            litryn_native_presentation *out, litryn_native_report *report,
                            bool serialize);

/* The whole story a stopped capture is checked against, with its report. Both are large, so the
 * check holds them on the heap (docs/VALIDATION.md "Stack"). */
typedef struct
{
    litryn_native_presentation shown;
    litryn_native_report report;
} whole_story;

/* The independent check of a capture that stops (PUBLISHING "Pending pages"): a capture left
 * pending past its exact pages holds the same display records, page semantics, inspection regions
 * and editing cells on every exact page as the same story captured whole and cold, from no last
 * capture or plan store. */
static litryn_result prefix_check(litryn_allocator a, const litryn_document_result *document,
                                  const litryn_source *source, const litryn_syntax_tree *syntax,
                                  const litryn_authored_result *authored, litryn_u64 publication,
                                  const litryn_live_native_policy *policy,
                                  litryn_evaluated_limits projection,
                                  const litryn_native_presentation *p)
{
    litryn_text_display_view shown;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &shown));
    if (shown.exact_pages == shown.page_count && !shown.pending)
    {
        return LITRYN_OK;
    }
    litryn_live_native_policy cold = *policy;
    cold.exact_pages = 0;
    cold.exact_given = false;
    cold.exact_pending = NULL;
    cold.previous = NULL;
    cold.reuse = NULL;
    cold.verify_pages = false;
    cold.records_allocator = (litryn_allocator){0};
    cold.capture_limits = NULL;
    cold.serialization = NULL;
    cold.work = NULL;
    cold.ids = NULL;
    cold.placed = NULL;
    cold.placed_user = NULL;
    void *held = NULL;
    TRY(litryn_allocate(a, sizeof(whole_story), _Alignof(whole_story), &held));
    whole_story *story = held;
    memset(story, 0, sizeof(*story));
    litryn_result s = create(a, document, source, syntax, authored, publication, &cold, projection,
                             0, NULL, &story->shown, &story->report, false);
    const litryn_native_presentation *part = p;
    const litryn_native_presentation *whole = &story->shown;
    litryn_text_display_view x;
    litryn_text_display_view y;
    if (s == LITRYN_OK)
    {
        s = whole->frame ? litryn_text_display_get(litryn_render_frame_display(part->frame), &x)
                         : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_get(litryn_render_frame_display(whole->frame), &y);
    }
    bool equal = s == LITRYN_OK && x.page_count == y.page_count && x.line_count == y.line_count &&
                 y.exact_pages == y.page_count &&
                 litryn_page_semantics_page_count(&part->page_semantics) == x.page_count &&
                 litryn_page_semantics_page_count(&whole->page_semantics) == y.page_count;
    if (s == LITRYN_OK && equal)
    {
        s = litryn_text_display_prefix_equal(a, litryn_render_frame_display(part->frame),
                                             litryn_render_frame_display(whole->frame), &equal);
    }
    for (size_t i = 0; s == LITRYN_OK && equal && i < x.exact_pages; ++i)
    {
        equal = !litryn_text_display_page_exact(&x, i) ||
                litryn_page_semantics_equal(&part->page_semantics, i, &whole->page_semantics, i);
    }
    if (s == LITRYN_OK && equal && (part->inspection || whole->inspection))
    {
        equal = part->inspection && whole->inspection &&
                captures_equal(part->inspection, whole->inspection, &x);
    }
    if (s == LITRYN_OK && equal && (part->interaction.geometry || whole->interaction.geometry))
    {
        equal = part->interaction.geometry && whole->interaction.geometry &&
                litryn_native_edit_captures_equal(&part->interaction, &whole->interaction, &x);
    }
    litryn_native_presentation_destroy(&story->shown);
    litryn_deallocate(a, held, sizeof(whole_story), _Alignof(whole_story));
    return s == LITRYN_OK && !equal ? LITRYN_ERROR_INVALID_ARGUMENT : s;
}

static litryn_edit_range text_change(const void *ranges, size_t i)
{
    const litryn_evaluated_run *runs = ranges;
    const litryn_evaluated_run run = runs[i];
    return (litryn_edit_range){run.was_first, run.was_first + run.was_count, run.count};
}

/* Whether two runs of `count` stand-ins are the same, field by field: a stand-in's padding is
 * never written, so its bytes may differ where every field is equal. */
static bool same_stand_ins(const litryn_text_layout_stand_in *a,
                           const litryn_text_layout_stand_in *z, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (a[i].refusal != z[i].refusal || a[i].logical_start != z[i].logical_start ||
            a[i].frame != z[i].frame || a[i].paragraph != z[i].paragraph)
        {
            return false;
        }
    }
    return true;
}

/* Whether two lists of lengths, such as those a table's rows are wide, are the same. */
static bool same_units(const litryn_vector *x, const litryn_vector *y)
{
    return x->length == y->length &&
           (!x->length || !memcmp(x->data, y->data, x->length * sizeof(litryn_layout_unit)));
}

/* Whether two lists of the objects that stand apart are the same, field by field too. */
static bool same_objects(const litryn_vector *x, const litryn_vector *y)
{
    const litryn_text_layout_object *a = x->data;
    const litryn_text_layout_object *z = y->data;
    bool same = x->length == y->length;
    for (size_t i = 0; same && i < x->length; ++i)
    {
        same = a[i].paragraph == z[i].paragraph && a[i].at == z[i].at && a[i].line == z[i].line &&
               a[i].page == z[i].page && a[i].frame == z[i].frame && a[i].column == z[i].column &&
               !memcmp(a[i].box, z[i].box, sizeof(a[i].box)) && a[i].left_out == z[i].left_out &&
               a[i].fixed == z[i].fixed && a[i].pile == z[i].pile && a[i].reach == z[i].reach &&
               a[i].group == z[i].group && a[i].floor == z[i].floor &&
               litryn_publishing_wrap_same(&a[i].wrap, &z[i].wrap);
    }
    return same;
}

/* Whether a story holds the caret's line alone: with no text in it, nothing is lost that no frame
 * holds. */
static bool unwritten(const litryn_document_result *document)
{
    litryn_text_itemization_view text;
    return litryn_text_itemization_get(
               litryn_content_realization_items(litryn_document_realization(document)), &text) ==
               LITRYN_OK &&
           text.paragraph_count == 1 && litryn_text_paragraph_of(&text, 0)->transient;
}

/* What the policy is told of where the lines stand (litryn_live_native_policy.placed). */
typedef struct placed_lines
{
    const litryn_live_native_policy *policy;
    layout_inputs *inputs;
} placed_lines;

static litryn_result lines_placed(void *user, const litryn_text_layout_report *layout,
                                  const litryn_text_layout_placed *at, bool *go_on)
{
    const placed_lines *to = user;
    return to->policy->placed(to->policy->placed_user, layout, at, to->inputs, go_on);
}

static litryn_result create(litryn_allocator a, const litryn_document_result *document,
                            const litryn_source *source, const litryn_syntax_tree *syntax,
                            const litryn_authored_result *authored, litryn_u64 publication,
                            const litryn_live_native_policy *policy,
                            litryn_evaluated_limits projection, size_t cap,
                            const litryn_authored_edit_post_selection *post,
                            litryn_native_presentation *out, litryn_native_report *report,
                            bool serialize)
{
    if (!document || !source || !policy || !policy->fonts || !out || !report)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_capture_limits limits =
        policy->capture_limits ? *policy->capture_limits : litryn_native_capture_default_limits();
    if (policy->queries_elsewhere)
    {
        limits.edit.without_movement = true;
        limits.edit.without_points = true;
        limits.inspection.without_hits = true;
    }
    litryn_result association = litryn_document_validate_live_source(document, source);
    if (association != LITRYN_OK)
    {
        return association;
    }
    litryn_document_identity scope;
    association = litryn_document_get_identity(document, &scope);
    if (association != LITRYN_OK)
    {
        return association;
    }
    litryn_publishing_view model = {0};
    if (policy->publishing)
    {
        association = litryn_publishing_get(policy->publishing, &model);
        if (association != LITRYN_OK)
        {
            return association;
        }
    }
    const litryn_publishing_story_view story =
        litryn_publishing_story_at(policy->publishing, policy->story);
    /* Every publication story has its own story identity and story authority. */
    if (!!policy->publishing != (scope.story_id[0] != 0) || !policy->publishing != !policy->stand ||
        (!policy->publishing && (policy->story || policy->direct_story)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (policy->publishing)
    {
        litryn_authored_handle body;
        association = litryn_publishing_bind(policy->publishing, source, scope.source_id,
                                             scope.story_authored, policy->story, &body);
        if (association != LITRYN_OK)
        {
            return association;
        }
        if (!litryn_authored_handle_equal(body, scope.story_content) ||
            strcmp(story.definition->id, scope.story_id))
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
    }
    *report = (litryn_native_report){.phase = LITRYN_NATIVE_SEMANTICS};
    litryn_serialization_profile *profile = policy->serialization;
    if (profile)
    {
        clock_t (*read_clock)(void) = profile->read_clock;
        *profile = (litryn_serialization_profile){.read_clock = read_clock,
                                                  .invoked = true,
                                                  .publication = publication,
                                                  .sections = policy->update_sections};
    }
    native_clock timer = {litryn_native_cpu_now(), 0, report->cpu_us};
    litryn_u64 optimizer_cpu[5] = {0};
    native_clock optimizer_timer = {litryn_native_cpu_now(), 4, optimizer_cpu};
    litryn_native_presentation p = {0};
    litryn_evaluated_report semantics = {0};
    /* Its layout report (about 5 KB) is held on the heap: this frame stays within its budget
     * (docs/VALIDATION.md "Stack"). */
    void *layout_held = NULL;
    const litryn_result layout_made = litryn_allocate(
        a, sizeof(litryn_text_layout_report), _Alignof(litryn_text_layout_report), &layout_held);
    if (layout_made != LITRYN_OK)
    {
        if (profile)
        {
            profile->result = layout_made;
        }
        return layout_made;
    }
    litryn_text_layout_report *layout = layout_held;
    *layout = (litryn_text_layout_report){0};
    litryn_stage_work stages = {0}; /* This capture's own stages' work, beside its layout's. */
    litryn_vector bounds = {0};
    litryn_vector bound_lines = {0}; /* Only the outlines the capture reads. */
    litryn_vector packet = {0};
    litryn_vector packet_ends = {0};
    size_t packet_length = 0;
    litryn_vector svg = {0};
    litryn_vector remade = {0}; /* The paragraphs whose layout inputs were made again. */
    litryn_vector frame_placements = {0};
    litryn_vector edit_runs = {0}; /* litryn_evaluated_paragraph_runs. */
    litryn_vector stood = {0};     /* litryn_text_layout_stand_in: paragraphs set without lanes. */
    /* The story's last capture, stopped or whole: every stage reads it. Its evaluated story is
     * complete even when some pages are pending. */
    const litryn_native_presentation *recent = policy->previous;
    const litryn_evaluated_view *last_view =
        recent && recent->frame && !policy->paragraph_edits_full
            ? litryn_render_frame_semantics(recent->frame)
            : NULL;
    litryn_result s =
        litryn_document_preview(a, document, last_view, publication, projection, &semantics);
    if (s == LITRYN_OK && !semantics.view)
    {
        s = LITRYN_ERROR_LIMIT;
    }
    /* Under verify, a view taken but for the chunks made again is also made in full and compared.
     */
    if (s == LITRYN_OK && semantics.taken && policy->verify_pages)
    {
        litryn_evaluated_report full = {0};
        s = litryn_document_preview(a, document, NULL, publication, projection, &full);
        if (s == LITRYN_OK && (!full.view || !litryn_evaluated_equal(semantics.view, full.view)))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_evaluated_destroy(full.view);
    }
    report->projection = semantics.work;
    const litryn_stage_count realized =
        litryn_content_realization_work(litryn_document_realization(document));
    litryn_stage_count_add(&stages.stage[LITRYN_STAGE_REALIZATION], &realized);
    litryn_stage_count_add(&stages.stage[LITRYN_STAGE_VIEW], &semantics.stage);
    litryn_evaluated_snapshot view = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_evaluated_get(semantics.view, &view);
    }
    if (s == LITRYN_OK && (view.identity.revision != litryn_source_revision(source) ||
                           view.identity.source_length != litryn_source_length(source)))
    {
        s = LITRYN_ERROR_REVISION_MISMATCH;
    }
    /* The paragraphs the view made again of the last capture's, when it took the rest and the
     * realization was driven from it: every byte changed stands in the story's text
     * (litryn_document_driven_from), so the story's settings are the last ones. */
    litryn_evaluated_taken view_kept = {0};
    bool ranged = false;
    const bool inherited = s == LITRYN_OK && last_view &&
                           litryn_evaluated_taken_from(semantics.view, last_view, &view_kept);
    const bool driven = inherited && litryn_document_driven_from(document, last_view);
    if (driven)
    {
        s = litryn_vector_init(&edit_runs, a, sizeof(litryn_evaluated_run),
                               _Alignof(litryn_evaluated_run));
        s = s == LITRYN_OK ? litryn_evaluated_paragraph_runs(&view_kept, view.paragraph_count,
                                                             &edit_runs, &ranged)
                           : s;
    }
    const litryn_evaluated_run *runs = edit_runs.data;
    const size_t run_count = ranged ? edit_runs.length : 0;
    litryn_composition_spec composition = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_document_composition(document, &composition);
    }
    litryn_edit_source text_source = {0};
    /* The graph as this text sees it: its own pages alone, for all that composes and shows it. */
    litryn_publishing *text_graph = NULL;
    if (s == LITRYN_OK && policy->publishing)
    {
        s = litryn_publishing_text_view(a, policy->publishing, policy->story, policy->stand,
                                        &text_graph);
    }
    litryn_text_layout_frames frames = {.publishing = text_graph};
    litryn_layout_unit measure = policy->measure;
    litryn_layout_unit page_extent = policy->page_extent;
    if (s == LITRYN_OK && policy->publishing)
    {
        const litryn_publishing_paragraph *paragraph = &story.definition->paragraph;
        litryn_layout_unit lengths[LITRYN_PUBLISHING_PARAGRAPH_LENGTHS] = {0};
        for (size_t i = 0; s == LITRYN_OK && i < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++i)
        {
            /* The graph has validated exact nonnegative absolute values. Zero
             * spacing is valid; the positive-size converter deliberately refuses it. */
            if ((paragraph->specified & (1u << i)) && paragraph->lengths[i].absolute.numerator &&
                !paragraph->lengths[i].em.numerator)
            {
                s = litryn_layout_from_length(paragraph->lengths[i], &lengths[i]);
            }
        }
        /* The virtual measure an unplaced story composes against, for its diagnostics:
         * the first page's body, or the language's flow body with no page at all. */
        if (s == LITRYN_OK && !litryn_native_default_body(&measure, &page_extent))
        {
            s = LITRYN_ERROR_LIMIT;
        }
        if (s == LITRYN_OK && model.page_count)
        {
            litryn_page_box paper;
            s = litryn_publishing_page_materialize(
                litryn_publishing_page_definition_at(model.order, 0), &paper);
            if (s == LITRYN_OK)
            {
                measure = paper.body_right - paper.body_left;
                page_extent = paper.body_bottom - paper.body_top;
            }
        }
        const litryn_text_itemization *items =
            litryn_content_realization_items(litryn_document_realization(document));
        litryn_text_itemization_view iv;
        litryn_text_near near = {0};
        if (s == LITRYN_OK)
        {
            s = litryn_text_itemization_get(items, &iv);
            iv.near = &near;
        }
        litryn_layout_unit body_floor = 0;
        s = s == LITRYN_OK ? litryn_input_body_floor(&iv, paragraph, &body_floor) : s;
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&frame_placements, a, sizeof(litryn_text_layout_placement),
                                   _Alignof(litryn_text_layout_placement));
        }
        /* Tables, split paragraphs and spans read the same thread geometry.
         * An unplaced story uses its virtual measure. */
        const litryn_publishing_thread_columns *thread = &story.definition->columns;
        if (s == LITRYN_OK)
        {
            s = thread->status;
        }
        const litryn_layout_unit table_measure = thread->regions ? thread->narrowest : measure;
        p.table_measure = table_measure;
        p.table_unequal = thread->unequal;
        const size_t columns = thread->minimum;
        /* [0] and [1] the narrowest column, [n] n columns side by side, the last all of them. */
        const size_t spans = columns != SIZE_MAX && columns >= 2 ? columns + 1 : 1;
        if (s == LITRYN_OK && !p.table_spans.element_size)
        {
            s = litryn_vector_init(&p.table_spans, a, sizeof(litryn_layout_unit),
                                   _Alignof(litryn_layout_unit));
        }
        p.table_spans.length = 0;
        s = s == LITRYN_OK ? litryn_vector_reserve(&p.table_spans, spans) : s;
        for (size_t n = 0; s == LITRYN_OK && n < spans; ++n)
        {
            litryn_layout_unit spanned = table_measure;
            if (n >= 2)
            {
                s = litryn_text_layout_span_measure(text_graph, 0, n, false, &spanned);
            }
            s = s == LITRYN_OK ? litryn_vector_append(&p.table_spans, &spanned, 1) : s;
        }
        const inputs_context context = {.iv = &iv,
                                        .items = items,
                                        .paragraph = paragraph,
                                        .lengths = lengths,
                                        .notes_space = story.definition->notes.space,
                                        .body_floor = body_floor,
                                        .table_unequal = p.table_unequal,
                                        .table_spans = &p.table_spans,
                                        .composition = &composition,
                                        .view = &view,
                                        .report = report};
        /* The last capture's, with the paragraphs the view made again (ranged): the story's
         * settings are the last ones, and its columns too where they measure what they did. */
        size_t grown = recent && recent->inputs ? recent->inputs->count : 0; /* Modular. */
        bool fits = run_count &&
                    runs[run_count - 1].first + runs[run_count - 1].count <= iv.paragraph_count;
        for (size_t r = 0; r < run_count; ++r)
        {
            grown += runs[r].count - runs[r].was_count;
        }
        const layout_inputs *was =
            ranged && policy->records_allocator.allocate && recent->inputs &&
                    recent->inputs->records.allocate == policy->records_allocator.allocate &&
                    recent->inputs->records.user == policy->records_allocator.user &&
                    recent->inputs->story == policy->story && fits && grown == iv.paragraph_count &&
                    recent->table_unequal == p.table_unequal &&
                    same_units(&recent->table_spans, &p.table_spans)
                ? recent->inputs
                : NULL;
        if (s == LITRYN_OK)
        {
            s = litryn_allocate(a, sizeof(layout_inputs), _Alignof(layout_inputs),
                                (void **)&p.inputs);
            if (s == LITRYN_OK)
            {
                *p.inputs = (layout_inputs){
                    .allocator = a,
                    .story = policy->story,
                    .count = iv.paragraph_count,
                    .records = policy->records_allocator.allocate ? policy->records_allocator : a};
            }
        }
        s = s == LITRYN_OK ? litryn_record_id_take(policy->ids, &p.inputs->stamp) : s;
        s = s == LITRYN_OK ? litryn_vector_init(&remade, a, sizeof(litryn_edit_range),
                                                _Alignof(litryn_edit_range))
                           : s;
        if (s == LITRYN_OK)
        {
            s = litryn_layout_inputs_collect(&context, was, runs, run_count, policy->verify_pages,
                                             policy->ids, p.inputs, &remade,
                                             &stages.stage[LITRYN_STAGE_LAYOUT_INPUTS]);
        }
        const layout_inputs *in = p.inputs;
        const litryn_u64 flags = in ? litryn_driver_sequence_flags(in->rows.sequence) : 0;
        /* Each paragraph set without a span it could not take, at its text. */
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&stood, a, sizeof(litryn_text_layout_stand_in),
                                   _Alignof(litryn_text_layout_stand_in));
        }
        for (size_t i = 0; s == LITRYN_OK && i < in->count; ++i)
        {
            i = litryn_driver_sequence_find_flagged(in->rows.sequence, i, 1u << INPUT_STOOD);
            if (i < in->count)
            {
                const litryn_text_layout_stand_in found = {
                    .refusal = LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH,
                    .logical_start = litryn_text_paragraph_get(&iv, i).logical_start};
                s = litryn_vector_append(&stood, &found, 1);
            }
        }
        if (s == LITRYN_OK)
        {
            /* The columns layout reads: each only where a paragraph has it, insets and line
             * indents only with indents, a table's only with its cells. */
            const bool cells = (flags & (1u << INPUT_CELLS)) != 0;
            const bool indents = (flags & (1u << INPUT_INDENTS)) != 0;
            frames.input_at = litryn_layout_inputs_at;
            frames.input_user = p.inputs;
            frames.input_count = in->count;
            frames.inputs_has =
                LITRYN_PARAGRAPH_HAS_COMPOSERS | LITRYN_PARAGRAPH_HAS_BREAKS |
                ((flags & (1u << INPUT_SIDES)) ? LITRYN_PARAGRAPH_HAS_SIDES : 0u) |
                (indents ? LITRYN_PARAGRAPH_HAS_INDENTS : 0u) |
                (indents && (flags & (1u << INPUT_INSETS)) ? LITRYN_PARAGRAPH_HAS_INSETS : 0u) |
                (indents && (flags & (1u << INPUT_LINES)) ? LITRYN_PARAGRAPH_HAS_LINE_INDENTS
                                                          : 0u) |
                ((flags & (1u << INPUT_KEPT)) ? LITRYN_PARAGRAPH_HAS_KEPT_BEFORE : 0u) |
                ((flags & (1u << INPUT_SPANS)) ? LITRYN_PARAGRAPH_HAS_SPANS : 0u) |
                ((flags & (1u << INPUT_GRID)) ? LITRYN_PARAGRAPH_HAS_GRID : 0u) |
                ((flags & (1u << INPUT_LANES)) ? LITRYN_PARAGRAPH_HAS_SPLITS : 0u) |
                (cells ? LITRYN_PARAGRAPH_HAS_CELLS | LITRYN_PARAGRAPH_HAS_TABLE_SPACES : 0u) |
                (cells && (flags & (1u << INPUT_ROLES)) ? LITRYN_PARAGRAPH_HAS_ROW_ROLES : 0u) |
                (cells && (flags & (1u << INPUT_ROW_SPANS)) ? LITRYN_PARAGRAPH_HAS_ROW_SPANS : 0u) |
                (cells && (flags & (1u << INPUT_TURNS)) ? LITRYN_PARAGRAPH_HAS_TURNED_CELL : 0u) |
                ((flags & (1u << INPUT_NUDGES)) ? LITRYN_PARAGRAPH_HAS_NUDGES : 0u) |
                ((flags & (1u << INPUT_ANCHORS)) ? LITRYN_PARAGRAPH_HAS_ANCHORS : 0u) |
                ((flags & (1u << INPUT_FLOORS)) ? LITRYN_PARAGRAPH_HAS_FIRST_FLOORS : 0u) |
                ((flags & (1u << INPUT_KEEPS)) ? LITRYN_PARAGRAPH_HAS_KEEPS : 0u);
            frames.features = (litryn_u32)(flags >> 32);
            frames.inputs = in->stamp;
            frames.inputs_from = was ? was->stamp : 0;
            frames.remade = remade.data;
            frames.remade_count = remade.length;
            /* Each taken range copies its paragraph and supplier records from
             * this very capture (assemble or take_to). A resumed realization
             * relocates context numbers and keeps their values. Its byte and
             * item bases move together up to the next range made again. */
            text_source.stamp = in->stamp;
            if (was && view.paragraph_count == iv.paragraph_count)
            {
                text_source.from = was->stamp;
                text_source.ranges = runs;
                text_source.count = run_count;
                text_source.change = text_change;
                text_source.records = &view_kept;
                text_source.previous = litryn_evaluated_previous_paragraph;
            }
        }
        /* A paginate starts on a new page (LANGUAGE §7), like an explicit page break. */
        frames.opens_page = story.definition->paginated;
    }

    /* `kerning: optical`'s glyph profiles, read once each for every shaping of this layout, and
     * HarfBuzz's buffers and each font's kerning facts, made once for it. */
    litryn_optical_cache optical;
    litryn_optical_cache_init(&optical, a);
    litryn_typesetting_harfbuzz_cache *shaping = NULL; /* This layout's, without the policy's. */
    if (s == LITRYN_OK && !policy->shaping)
    {
        s = litryn_typesetting_harfbuzz_cache_create(a, &shaping);
    }
    litryn_typesetting_harfbuzz_context hb = {
        .allocator = a, .optical = &optical, .cache = policy->shaping ? policy->shaping : shaping};
    if (s == LITRYN_OK)
    {
        report->phase = LITRYN_NATIVE_LAYOUT;
        litryn_text_layout_request request = {
            .text = text_source,
            .reuse = policy->reuse,
            .observe_optimizer = policy->profile_optimizer ? optimizer_stage : NULL,
            .observe_optimizer_user = &optimizer_timer,
            .items = litryn_content_realization_items(litryn_document_realization(document)),
            .resolve_font = litryn_font_opentype_resolve,
            .font_user = policy->fonts,
            .shape = litryn_typesetting_harfbuzz_shape,
            .shape_user = &hb,
            .metrics = litryn_font_opentype_metrics,
            .metrics_user = policy->fonts,
            .face_metrics = litryn_font_opentype_face_metrics,
            .face_metrics_user = policy->fonts,
            .face_margins = litryn_font_opentype_face_margins,
            .face_margins_user = policy->fonts,
            .script_glyphs = litryn_font_opentype_script_glyphs,
            .script_glyphs_user = policy->fonts,
            .math_face = litryn_font_opentype_math_face,
            .math_face_user = policy->fonts,
            .math_family = LITRYN_MATH_RELEASE_FAMILY,
            .math_family_length = sizeof(LITRYN_MATH_RELEASE_FAMILY) - 1,
            .strut = policy->publishing ? litryn_input_declared_strut : litryn_native_strut,
            .strut_user = policy->publishing ? p.inputs : NULL,
            .spacing = policy->publishing ? NULL : litryn_native_spacing,
            .spacing_user =
                (void *)litryn_content_realization_items(litryn_document_realization(document)),
            .resources = litryn_font_opentype_resources(policy->fonts),
            .publication = publication,
            .resource_namespace =
                litryn_font_resources_namespace(litryn_font_opentype_resources(policy->fonts)),
            .page = policy->page,
            .composition = composition.present ? &composition : NULL,
            .protrusion_tables = litryn_document_protrusion_tables(document),
            .hyphenate_exceptions = policy->publishing ? model.hyphenate_exceptions : NULL,
            .hyphenate_exceptions_length =
                policy->publishing ? model.hyphenate_exceptions_length : 0,
            .hyphenation = policy->hyphenation,
            .observe_phase = layout_stage,
            .observe_user = &timer,
            .placed = policy->publishing && policy->placed ? lines_placed : NULL,
            .placed_user = &(placed_lines){policy, p.inputs},
            .measure = measure,
            .page_extent = policy->publishing ? 0 : policy->page_extent,
            .frames = policy->publishing ? &frames : NULL,
            .previous = policy->previous && policy->previous->frame
                            ? litryn_render_frame_display(policy->previous->frame)
                            : NULL,
            .records = policy->records_allocator,
            .source_records = policy->source_records,
            .ids = policy->ids,
            .placements =
                policy->publishing && frame_placements.element_size ? &frame_placements : NULL,
            .limits = limits.display};
#ifdef LITRYN_TEXT_OPTIMIZER
        request.reference_search = policy->reference_search;
        request.verify_reuse = policy->verify_pages;
#endif
        request.exact_pages = serialize ? 0 : policy->exact_pages;
        request.exact_given = policy->exact_given && !serialize;
        request.exact_pending = policy->exact_pending;
        request.exact_from = policy->exact_from;
        request.exact_prefix = policy->exact_prefix;
        request.asked_from = policy->asked_from;
        request.asked_end = policy->asked_end;
        request.shared = policy->shared;
        request.shared_count = policy->shared_count;
        request.exact_sources = policy->exact_sources;
        request.exact_source_count = policy->exact_source_count;
        request.sources_shared = policy->sources_shared;
        /* What layout stands in follows what this presentation stood in for tables' cells. */
        if (s == LITRYN_OK && !stood.element_size)
        {
            s = litryn_vector_init(&stood, a, sizeof(litryn_text_layout_stand_in),
                                   _Alignof(litryn_text_layout_stand_in));
        }
        const size_t presented = stood.length;
        request.stand_ins = &stood;
        if (s == LITRYN_OK && policy->publishing)
        {
            s = litryn_vector_init(&p.objects, a, sizeof(litryn_text_layout_object),
                                   _Alignof(litryn_text_layout_object));
            request.objects = &p.objects;
        }
        litryn_text_itemization_view stood_in;
        s = s == LITRYN_OK ? litryn_text_itemization_get(request.items, &stood_in) : s;
        input_places places = {0};
        s = s == LITRYN_OK ? litryn_input_places_init(&places, a, &stood_in, p.inputs, &stood,
                                                      model.text_uses != 0)
                           : s;
        request.places = litryn_input_places_of(&places);
        /* A capture asked to stop keeps its layout's continuation; one of the same inputs past
         * the stop takes it, laying nothing out again (PUBLISHING "Pending pages"). */
        request.keep_continuation = policy->keep_continuation && request.exact_pages != 0;
        request.moved = policy->moved;
        if (s == LITRYN_OK && policy->continuation &&
            litryn_text_layout_continuable(policy->continuation, &request))
        {
            s = litryn_text_layout_continue(a, policy->continuation, &request, layout);
            if (s == LITRYN_OK && p.inputs && layout->continued_inputs)
            {
                p.inputs->stamp = layout->continued_inputs;
            }
            report->layout_continued = s == LITRYN_OK;
            p.layout_continued = s == LITRYN_OK;
        }
        else
        {
            s = s == LITRYN_OK ? litryn_text_layout(a, &request, layout) : s;
            /* Held by the presentation, destroyed with it. */
            p.continuation = layout->continuation;
            layout->continuation = NULL;
        }
        if (s == LITRYN_OK && layout->placement_stopped)
        {
            /* Nothing more is wanted of it: no refusal of its own, and no capture. */
            report->layout = *layout;
            report->layout.overset = layout->overset && !unwritten(document);
            s = LITRYN_ERROR_LIMIT;
        }
        /* The independent check behind pages taken from the last display: the same story
         * composed cold, with no previous display and no plan store, gives an equal display. */
        if (s == LITRYN_OK && layout->display && policy->verify_pages &&
            (layout->matched_pages || layout->matched_lines || layout->copied_paragraphs))
        {
            litryn_text_layout_request cold = request;
            /* Cold reads every outline again (no profile cache). */
            litryn_typesetting_harfbuzz_context cold_hb = {.allocator = a};
            cold.shape_user = &cold_hb;
            cold.previous = NULL;
            cold.reuse = NULL;
            cold.keep_continuation = false;
            cold.ids = NULL;
            cold.records = (litryn_allocator){0};
            /* Stopped where the warm one stopped: past the stop it took pages from the last
             * display, which the cold one has none of. */
            litryn_text_display_view warm;
            s = litryn_text_display_get(layout->display, &warm);
            cold.exact_given = s == LITRYN_OK && litryn_text_display_stopped(&warm);
            cold.exact_pages = cold.exact_given ? warm.exact_pages : 0;
            cold.exact_pending = cold.exact_given ? warm.pending : NULL;
            cold.observe_phase = NULL;
            cold.placements = NULL;
            /* And sets the same paragraphs without lanes or a span. */
            litryn_vector cold_stood = {0};
            s = s == LITRYN_OK
                    ? litryn_vector_init(&cold_stood, a, sizeof(litryn_text_layout_stand_in),
                                         _Alignof(litryn_text_layout_stand_in))
                    : s;
            cold.stand_ins = &cold_stood;
            litryn_vector cold_objects = {0};
            if (s == LITRYN_OK && request.objects)
            {
                s = litryn_vector_init(&cold_objects, a, sizeof(litryn_text_layout_object),
                                       _Alignof(litryn_text_layout_object));
                cold.objects = &cold_objects;
            }
            input_places cold_places = {0};
            s = s == LITRYN_OK ? litryn_input_places_init(&cold_places, a, &stood_in, p.inputs,
                                                          &cold_stood, model.text_uses != 0)
                               : s;
            cold.places = litryn_input_places_of(&cold_places);
            void *fresh_held = NULL; /* Its report is held as the warm one's is. */
            s = s == LITRYN_OK ? litryn_allocate(a, sizeof(litryn_text_layout_report),
                                                 _Alignof(litryn_text_layout_report), &fresh_held)
                               : s;
            litryn_text_layout_report *fresh = fresh_held;
            if (s == LITRYN_OK)
            {
                *fresh = (litryn_text_layout_report){0};
                s = litryn_text_layout(a, &cold, fresh);
            }
            bool equal = false;
            if (s == LITRYN_OK)
            {
                s = fresh->display
                        ? litryn_text_display_equal(layout->display, fresh->display, &equal)
                        : LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t laid = stood.length - presented;
            equal =
                equal && cold_stood.length == laid &&
                same_stand_ins(cold_stood.data,
                               (const litryn_text_layout_stand_in *)stood.data + presented, laid) &&
                same_objects(&cold_objects, &p.objects);
            litryn_vector_destroy(&cold_stood);
            litryn_vector_destroy(&cold_objects);
            litryn_input_places_destroy(&cold_places);
            if (fresh)
            {
                litryn_text_display_destroy(fresh->display);
                litryn_deallocate(a, fresh_held, sizeof(litryn_text_layout_report),
                                  _Alignof(litryn_text_layout_report));
            }
            if (s == LITRYN_OK && !equal)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_input_places_destroy(&places);
        if (s == LITRYN_OK && layout->display && authored && p.inputs &&
            (litryn_driver_sequence_flags(p.inputs->rows.sequence) & (1u << INPUT_TURNS)))
        {
            s = turned_fit(document, &p.table_spans, layout);
        }
        if (s == LITRYN_OK && layout->display)
        {
            litryn_text_itemization_view placed;
            s = litryn_text_itemization_get(
                litryn_content_realization_items(litryn_document_realization(document)), &placed);
            s = s == LITRYN_OK ? stand_in_problems(a, frames.publishing, &view, &placed,
                                                   layout->display, &stood, &p)
                               : s;
            s = s == LITRYN_OK ? malformed_problems(&view, &placed, layout->display, &p) : s;
        }
        report->layout = *layout;
        report->layout.display = NULL;
        if (s == LITRYN_OK && !layout->display)
        {
            size_t start = layout->phase == LITRYN_TEXT_LAYOUT_SHAPE ? layout->shaping.logical_start
                                                                     : layout->logical_start;
            if (layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW ||
                layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR)
            {
                /* At the object at a column's edge: its paragraph holds no text, its construct its
                 * origin; moving lines beside a wrap, the object at that paragraph. */
                litryn_text_itemization_view placed;
                s = litryn_text_itemization_get(
                    litryn_content_realization_items(litryn_document_realization(document)),
                    &placed);
                if (s == LITRYN_OK && !report->has_origin)
                {
                    report->has_origin = edge_object_at(
                        &placed, start, layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW,
                        &report->origin);
                }
            }
            if ((layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE ||
                 layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW) &&
                frames.publishing)
            {
                /* At the frame's own first-baseline or grow, else the frame. */
                litryn_publishing_view graph;
                s = litryn_publishing_get(frames.publishing, &graph);
                const litryn_authored_origin at =
                    s != LITRYN_OK || layout->refused_frame >= graph.frame_count
                        ? (litryn_authored_origin){0}
                    : layout->refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE
                        ? litryn_publishing_frame_at(graph.order, layout->refused_frame)
                              .definition->baseline_value
                    : litryn_publishing_frame_at(graph.order, layout->refused_frame)
                            .definition->grow_binding.length
                        ? litryn_publishing_frame_at(graph.order, layout->refused_frame)
                              .definition->grow_binding
                        : litryn_publishing_frame_origin(
                              litryn_publishing_frame_at(graph.order, layout->refused_frame)
                                  .definition,
                              graph.sequences);
                if (at.length)
                {
                    report->origin = at;
                    report->has_origin = true;
                }
            }
            if (!report->has_origin)
            {
                report->has_origin = written_at(&view, start, &report->origin);
            }
            static const litryn_publishing_hint hints[] = {
                [LITRYN_TEXT_LAYOUT_REFUSAL_NONE] = LITRYN_PUBLISHING_HINT_NONE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS] = LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH] =
                    LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS] = LITRYN_PUBLISHING_HINT_SPAN_COLUMNS,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH] = LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW] = LITRYN_PUBLISHING_HINT_FOOTNOTE_FLOW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE] = LITRYN_PUBLISHING_HINT_FOOTNOTE_TABLE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW] = LITRYN_PUBLISHING_HINT_ANCHOR_FLOW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW] = LITRYN_PUBLISHING_HINT_WRAP_FLOW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN] = LITRYN_PUBLISHING_HINT_CELL_TURN,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES] = LITRYN_PUBLISHING_HINT_WRAP_NOTES,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR] = LITRYN_PUBLISHING_HINT_WRAP_ANCHOR,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST] = LITRYN_PUBLISHING_HINT_WRAP_LIST,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP] = LITRYN_PUBLISHING_HINT_WRAP_CAP,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE] =
                    LITRYN_PUBLISHING_HINT_WRAP_FIRST_LINE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE] = LITRYN_PUBLISHING_HINT_WRAP_BALANCE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE] = LITRYN_PUBLISHING_HINT_FRAME_BASELINE,
                [LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW] = LITRYN_PUBLISHING_HINT_FRAME_GROW,
                [LITRYN_TEXT_LAYOUT_REFUSAL_SCRIPT_SIZE] = LITRYN_PUBLISHING_HINT_SCRIPT_SIZE};
            report->hint = (size_t)layout->refusal < sizeof(hints) / sizeof(*hints)
                               ? hints[layout->refusal]
                               : LITRYN_PUBLISHING_HINT_NONE;
            /* Maths with no face to set it in, or notation its face cannot set (3153). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                (layout->shaping.outcome == LITRYN_TYPESETTING_MATH_UNAVAILABLE ||
                 layout->shaping.outcome == LITRYN_TYPESETTING_MATH_REFUSED))
            {
                report->hint = LITRYN_PUBLISHING_HINT_MATH_FACE;
            }
            /* A part of it that cannot break is too large to place (3203). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_MATH_EXTENT)
            {
                report->hint = LITRYN_PUBLISHING_HINT_MATH_EXTENT;
            }
            /* Its `math-font` names no declared face, or one with no MATH table (3154). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_MATH_FONT)
            {
                report->hint = LITRYN_PUBLISHING_HINT_MATH_FONT;
            }
            /* Text needing a family or face the document does not have (3421). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_FONT_UNAVAILABLE)
            {
                report->hint = LITRYN_PUBLISHING_HINT_MISSING_FONT;
            }
            /* A script in a script too deep to be sized exactly (3201). */
            if (layout->phase == LITRYN_TEXT_LAYOUT_SHAPE &&
                layout->shaping.outcome == LITRYN_TYPESETTING_SCRIPT_SIZE)
            {
                report->hint = LITRYN_PUBLISHING_HINT_SCRIPT_SIZE;
            }
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (s == LITRYN_OK && syntax && authored && policy->publishing && last_view)
    {
        p.paragraph_edit =
            !inherited   ? LITRYN_PARAGRAPH_EDIT_REBUILT
            : !ranged    ? LITRYN_PARAGRAPH_EDIT_UNMAPPED
            : !run_count ? LITRYN_PARAGRAPH_EDIT_UNCHANGED
            : !litryn_content_realization_reads_kept(litryn_document_realization(document))
                ? LITRYN_PARAGRAPH_EDIT_READS
                : LITRYN_PARAGRAPH_EDIT_TAKEN;
    }
    p.taken |= litryn_document_driven(document) ? 1u << LITRYN_PARAGRAPH_STAGE_REALIZATION : 0u;
    p.taken |= semantics.taken ? 1u << LITRYN_PARAGRAPH_STAGE_VIEW : 0u;
    /* Report changes in placement. Reuse depends on the individual
     * page's placement and item ranges, never this classification. */
    if (s == LITRYN_OK && layout->display && p.paragraph_edit == LITRYN_PARAGRAPH_EDIT_TAKEN)
    {
        litryn_text_display_view prior_display;
        litryn_text_display_view laid;
        s = litryn_text_display_get(layout->display, &laid);
        if (s == LITRYN_OK)
        {
            s = litryn_text_display_get(litryn_render_frame_display(recent->frame), &prior_display);
        }
        if (s == LITRYN_OK)
        {
            p.taken |= laid.taken_pages ? 1u << LITRYN_PARAGRAPH_STAGE_DISPLAY : 0u;
            if (prior_display.line_count != laid.line_count || laid.lines_moved)
            {
                p.paragraph_edit = LITRYN_PARAGRAPH_EDIT_LINES;
            }
            else if (prior_display.page_count != laid.page_count)
            {
                p.paragraph_edit = LITRYN_PARAGRAPH_EDIT_PLACEMENT;
            }
        }
    }
    if (s == LITRYN_OK)
    {
        s = litryn_render_frame_create(
            a, layout->display, semantics.view,
            litryn_content_realization_items(litryn_document_realization(document)),
            policy->verify_pages, &p.frame);
    }
    if (p.frame)
    {
        layout->display = NULL;
        semantics.view = NULL;
        s = s == LITRYN_OK ? litryn_native_collect_figures(a, &p, document, text_graph) : s;
        s = s == LITRYN_OK ? collect_boxes(a, &p, document) : s;
        s = s == LITRYN_OK ? collect_tables(a, &p, document, &stood) : s;
        s = s == LITRYN_OK ? exact_repeats(&p) : s;
        /* The semantic lists, made from the last capture's where they can be. */
        bool listed = false;
        s = s == LITRYN_OK
                ? litryn_native_semantics_collect(a, &p, document, source, authored, policy, recent,
                                                  &listed, &stages.stage[LITRYN_STAGE_SEMANTICS])
                : s;
        p.taken |= listed ? 1u << LITRYN_PARAGRAPH_STAGE_SEMANTICS : 0u;
        if (s == LITRYN_OK && p.semantic_chunks && policy->verify_pages)
        {
            /* The independent checks: the lists made from nothing equal the ones taken, chunk for
             * chunk, and the chunks' relative records, read whole, equal the lists read whole
             * unsealed. Each holds its presentation on the heap, outside this frame's budget
             * (VALIDATION "Stack"). */
            void *held = NULL;
            s = litryn_allocate(a, sizeof(litryn_native_presentation),
                                _Alignof(litryn_native_presentation), &held);
            litryn_native_presentation *cold = held;
            for (unsigned pass = listed ? 0 : 1; s == LITRYN_OK && pass < 2; ++pass)
            {
                /* Its figures are read, never made: the boxes its tags take. */
                *cold = (litryn_native_presentation){.frame = p.frame, .figures = p.figures};
                litryn_held_text_init(&cold->names, a);
                litryn_native_semantic_lists made = {0};
                litryn_native_semantic_lists flat = {0};
                if (!pass)
                {
                    bool whole = false;
                    s = litryn_native_semantics_collect(a, cold, document, source, authored, policy,
                                                        NULL, &whole, &(litryn_stage_count){0});
                    s = s == LITRYN_OK && !litryn_native_semantics_equal(&p, cold)
                            ? LITRYN_ERROR_INVALID_ARGUMENT
                            : s;
                }
                else
                {
                    s = litryn_native_semantics_flat(a, cold, document, source, authored, policy,
                                                     &flat);
                    s = s == LITRYN_OK ? litryn_native_semantics_lists(a, &p, &made) : s;
                    s = s == LITRYN_OK && !litryn_native_semantic_lists_equal(&made, &flat)
                            ? LITRYN_ERROR_INVALID_ARGUMENT
                            : s;
                    litryn_native_semantic_lists_destroy(&made);
                    litryn_native_semantic_lists_destroy(&flat);
                }
#define DROP(name) litryn_vector_destroy(&cold->name)
                LITRYN_NATIVE_SEMANTIC_VECTORS(DROP);
                DROP(tags);
                DROP(semantic_notes);
                DROP(paragraph_labels);
#undef DROP
                litryn_driver_sequence_drop(cold->semantic_chunks);
                litryn_held_text_destroy(&cold->names);
            }
            if (held)
            {
                litryn_deallocate(a, held, sizeof(litryn_native_presentation),
                                  _Alignof(litryn_native_presentation));
            }
        }
        /* Explained from the layout's own records (litryn_native_placements_get). */
        p.placed_composed = frame_placements;
        frame_placements = (litryn_vector){0};
    }
    p.layout = *layout;
    p.layout.overset = layout->overset && !(policy->publishing && unwritten(document));
    p.fonts = policy->fonts;
    if (s == LITRYN_OK)
    {
        clock_stage(&timer, 7);
        report->phase = LITRYN_NATIVE_OUTLINES;
    }
    if (s == LITRYN_OK)
    {
        clock_stage(&timer, 8);
        report->phase = LITRYN_NATIVE_INSPECTION;
    }
    if (s == LITRYN_OK)
    {
        if (syntax && authored)
        {
            /* A book's text (LANGUAGE §7) is edited here only in a story of this session's own
             * file (entry 0); another file's is shown, and edited in that file's session. */
            const bool book = litryn_authored_result_source_count(authored) > 1 &&
                              (!policy->publishing || !policy->direct_story ||
                               story.definition->whole.source_entry != 0);
            /* A target can follow only a chunk the evaluated view took. */
            litryn_evaluated_snapshot was_view;
            litryn_visual_local moved = {0};
            const litryn_edit_map *edit_map = NULL;
            const bool taking = inherited && recent->edits.view == last_view &&
                                litryn_evaluated_get(last_view, &was_view) == LITRYN_OK;
            if (taking)
            {
                moved = (litryn_visual_local){.previous = &recent->edits,
                                              .view = &was_view,
                                              .taken = &view_kept,
                                              .runs = recent->written ? &p.target_runs : NULL};
                /* The edit in the source: the realization's map, when the driver made it from the
                 * last one. */
                const size_t *made = NULL;
                size_t made_count = 0;
                moved.map = litryn_content_realization_driven(litryn_document_realization(document),
                                                              was_view.records.chunks, &made,
                                                              &made_count, &edit_map)
                                ? edit_map
                                : NULL;
            }
            /* Repeated text is read-only, but for the header or footer a page shows written at
             * its option (EDITING "Headers and footers on the page"). */
            const bool repeated =
                story.copy.text && !litryn_publishing_margin_text_written(&model, policy->story);
            const bool own = !book && !repeated && policy->direct_story;
            s = litryn_visual_targets_create(
                a, litryn_render_frame_semantics(p.frame), source, syntax, authored, limits.targets,
                (litryn_visual_admission){.kind = book || repeated ? LITRYN_VISUAL_ADMIT_READ_ONLY
                                                  : policy->direct_story
                                                      ? LITRYN_VISUAL_ADMIT_STORY
                                                      : LITRYN_VISUAL_ADMIT_FORWARDED,
                                          .publishing = own ? policy->publishing : NULL,
                                          .story = own ? policy->story : 0,
                                          .previous = recent ? &recent->answers : NULL,
                                          .answers = &p.answers,
                                          .lineage = policy->authored_lineage,
                                          .locate = locate_owner,
                                          .locate_user = authored,
                                          .verify_answers = policy->verify_pages,
                                          .local = taking ? &moved : NULL,
                                          .records = policy->records_allocator},
                &p.edits);
            p.taken |= s == LITRYN_OK && p.edits.taken ? 1u << LITRYN_PARAGRAPH_STAGE_TARGETS : 0u;
            litryn_stage_count_add(&stages.stage[LITRYN_STAGE_TARGETS], &p.edits.work);
            stages.shared_object_chunks = p.edits.shared_object_chunks;
        }
    }
    litryn_native_gap_placements gaps = {0};
    if (s == LITRYN_OK && syntax && authored)
    {
        s = litryn_native_gap_create(a, p.frame, &p.edits, limits.gaps, &gaps);
    }
    /* Lines the display moved from the last display, each proved to read that line's items
     * moved, pass their semantic pieces, regions and cells on (PUBLISHING "Proportionate
     * updates"). */
    litryn_vector moves = {0}; /* litryn_line_move per line, while capturing. */
    if (s == LITRYN_OK && syntax && authored && policy->previous && policy->previous->frame &&
        policy->previous->inspection && policy->previous->interaction.geometry &&
        litryn_page_semantics_page_count(&policy->previous->page_semantics) &&
        policy->previous->edits.view == litryn_render_frame_semantics(policy->previous->frame))
    {
        litryn_text_display_view shown;
        s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
        if (s == LITRYN_OK && shown.line_matches)
        {
            s = litryn_line_moves_create(
                a, p.frame, &p.edits, &gaps, policy->previous->frame, &policy->previous->edits,
                &policy->previous->page_semantics, policy->verify_pages, &moves);
        }
    }
    /* A page whose display records were taken from the story's last display and whose semantic
     * signature equals that page's takes its regions and cells from there too. */
    if (s == LITRYN_OK && syntax && authored)
    {
        /* Pages the display matched to the story's last capture copy their items part from
         * there when their items are that page's moved (verify signs and compares them). */
        const litryn_native_presentation *last = policy->previous;
        litryn_page_semantics_previous previous = {0};
        litryn_text_display_view previous_display;
        litryn_text_display_view matched;
        litryn_evaluated_snapshot was_view;
        if (last_view && litryn_page_semantics_page_count(&last->page_semantics) &&
            litryn_text_display_get(litryn_render_frame_display(p.frame), &matched) == LITRYN_OK &&
            matched.matches &&
            litryn_evaluated_get(litryn_render_frame_semantics(last->frame), &was_view) ==
                LITRYN_OK &&
            last->edits.view == litryn_render_frame_semantics(last->frame))
        {
            previous = (litryn_page_semantics_previous){.semantics = &last->page_semantics,
                                                        .view = &was_view,
                                                        .targets = &last->edits,
                                                        .matches = matched.matches,
                                                        .match_count = matched.page_count,
                                                        .moves = moves.data,
                                                        .move_count = moves.length,
                                                        .verify = policy->verify_pages};
            if (litryn_text_display_get(litryn_render_frame_display(last->frame),
                                        &previous_display) == LITRYN_OK)
            {
                previous.display = &previous_display;
            }
        }
        s = litryn_page_semantics_create(a, policy->records_allocator, p.frame, &p.edits, &gaps,
                                         authored, previous.semantics ? &previous : NULL,
                                         &p.page_semantics);
        p.taken |=
            s == LITRYN_OK && p.page_semantics.taken ? 1u << LITRYN_PARAGRAPH_STAGE_PAGES : 0u;
        litryn_stage_count_add(&stages.stage[LITRYN_STAGE_PAGE_SEMANTICS], &p.page_semantics.work);
    }
    size_t *same_pages = NULL;
    size_t page_count = 0;
    litryn_inspection_reuse reuse = {0};
    unsigned char *passed = NULL; /* Per moved line: litryn_inspection_reuse.passed. */
    size_t copied_regions = 0;
    size_t made_lines = 0; /* litryn_inspection_reuse.made_lines */
    const litryn_native_presentation *was = policy->previous;
    if (s == LITRYN_OK && syntax && authored && was && was->frame && was->inspection &&
        was->interaction.geometry && litryn_page_semantics_page_count(&was->page_semantics))
    {
        litryn_text_display_view shown;
        litryn_text_display_view last;
        s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
        s = s == LITRYN_OK ? litryn_text_display_get(litryn_render_frame_display(was->frame), &last)
                           : s;
        size_t same = 0;
        if (s == LITRYN_OK && (shown.matches || shown.line_matches) && shown.page_count)
        {
            page_count = shown.page_count;
            s = litryn_allocate(a, page_count * sizeof(size_t), _Alignof(size_t),
                                (void **)&same_pages);
            /* A page holding a repeated table row's band (LANGUAGE §8), or that held one in the
             * last capture, is captured afresh: the band follows rows elsewhere, which its own
             * records do not show. */
            for (size_t i = 0; s == LITRYN_OK && i < page_count; ++i)
            {
                same_pages[i] =
                    shown.matches && shown.matches[i] != SIZE_MAX &&
                            litryn_page_semantics_equal(&p.page_semantics, i, &was->page_semantics,
                                                        shown.matches[i]) &&
                            !page_banded(&p.table_bands, &shown, i) &&
                            !page_banded(&was->table_bands, &last, shown.matches[i])
                        ? shown.matches[i]
                        : SIZE_MAX;
                same += same_pages[i] != SIZE_MAX;
            }
        }
        p.reused_records = s == LITRYN_OK ? same : 0;
        if (s == LITRYN_OK && same_pages &&
            was->edits.view == litryn_render_frame_semantics(was->frame))
        {
            s = litryn_line_moves_add_pages(a, p.frame, &p.edits, &gaps, was->frame, &was->edits,
                                            &was->page_semantics, policy->verify_pages, same_pages,
                                            &moves);
        }
        if (s == LITRYN_OK && moves.length && (p.table_bands.length || was->table_bands.length))
        {
            s = unband_moves(a, &shown, litryn_render_frame_display(was->frame), &p.table_bands,
                             &was->table_bands, &moves);
        }
        if (s == LITRYN_OK && moves.length)
        {
            s = litryn_allocate(a, moves.length, 1, (void **)&passed);
            if (s == LITRYN_OK)
            {
                memset(passed, 0, moves.length);
            }
        }
        if (s == LITRYN_OK && (same || moves.length))
        {
            reuse = (litryn_inspection_reuse){
                .pages = same_pages,
                .display = litryn_render_frame_display(p.frame),
                .previous_display = litryn_render_frame_display(was->frame),
                .bases = litryn_page_semantics_bases(&p.page_semantics),
                .previous_bases = litryn_page_semantics_bases(&was->page_semantics),
                .inspection = was->inspection,
                .interaction = &was->interaction,
                .lines = moves.length ? moves.data : NULL,
                .passed = passed,
                .copied_regions = &copied_regions,
                .made_lines = &made_lines};
        }
    }
    /* Glyph outlines, but none for a page whose regions are taken from the last capture: that
     * capture reads no outline of it. They are timed with the inspection they serve. */
    if (s == LITRYN_OK)
    {
        bool *skip = NULL;
        if (reuse.pages && page_count)
        {
            s = litryn_allocate(a, page_count * sizeof(bool), _Alignof(bool), (void **)&skip);
            for (size_t i = 0; s == LITRYN_OK && i < page_count; ++i)
            {
                skip[i] = same_pages[i] != SIZE_MAX;
            }
        }
        /* Nor for a moved line whose regions pass on from the last capture. */
        bool *passing = NULL;
        size_t lines = 0;
        if (s == LITRYN_OK && reuse.lines)
        {
            litryn_text_display_view shown;
            s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
            lines = s == LITRYN_OK ? shown.line_count : 0;
            s = s == LITRYN_OK && lines
                    ? litryn_allocate(a, lines * sizeof(bool), _Alignof(bool), (void **)&passing)
                    : s;
            s = s == LITRYN_OK && passing ? litryn_inspection_passing_lines(&reuse, passing, lines)
                                          : s;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_font_outline_bounds_pages(a, litryn_render_frame_display(p.frame), skip,
                                                 passing, limits.outlines, &bounds, &bound_lines,
                                                 &p.bounds);
        }
        litryn_deallocate(a, passing, lines * sizeof(bool), _Alignof(bool));
        litryn_deallocate(a, skip, skip ? page_count * sizeof(bool) : 0, _Alignof(bool));
    }
    report->bounds = p.bounds;
    const litryn_record_store records = {policy->records_allocator, policy->ids};
    if (s == LITRYN_OK)
    {
        s = litryn_inspection_capture_bands(
            a, records, p.frame, bounds.data, bounds.length, &bound_lines, syntax ? &p.edits : NULL,
            syntax ? &gaps : NULL, reuse.pages ? &reuse : NULL, p.table_bands.data,
            p.table_bands.length, limits.inspection, &p.inspection,
            &report->inspection_capture_visits);
    }
    if (s == LITRYN_OK && syntax && authored)
    {
        s = litryn_native_edit_capture_create(a, records, p.frame, p.inspection, &p.edits, &gaps,
                                              authored, reuse.pages ? &reuse : NULL, limits.edit,
                                              &p.interaction);
    }
    /* The independent check: the same capture from nothing gives equal regions and cells. */
    if (s == LITRYN_OK && reuse.pages && policy->verify_pages)
    {
        litryn_native_inspection *cold = NULL;
        litryn_native_edit_capture cold_edit = {0};
        litryn_vector every = {0};
        litryn_font_outline_work every_work = {0};
        s = litryn_font_outline_bounds(a, litryn_render_frame_display(p.frame), limits.outlines,
                                       &every, &every_work);
        if (s == LITRYN_OK)
        {
            s = litryn_inspection_capture_bands(a, (litryn_record_store){0}, p.frame, every.data,
                                                every.length, NULL, &p.edits, &gaps, NULL,
                                                p.table_bands.data, p.table_bands.length,
                                                limits.inspection, &cold, NULL);
        }
        litryn_vector_destroy(&every);
        if (s == LITRYN_OK)
        {
            s = litryn_native_edit_capture_create(a, (litryn_record_store){0}, p.frame, cold,
                                                  &p.edits, &gaps, authored, NULL, limits.edit,
                                                  &cold_edit);
        }
        if (s == LITRYN_OK &&
            !(captures_equal(p.inspection, cold, NULL) &&
              litryn_native_edit_captures_equal(&p.interaction, &cold_edit, NULL)))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_native_edit_capture_destroy(&cold_edit);
        litryn_native_inspection_destroy(cold);
    }
    /* The inspection's work: each exact line whose regions it built, each region copied
     * from a previous capture, each visit it made and each
     * page entry its and its editing index's line box lookups read past. */
    if (s == LITRYN_OK && policy->work)
    {
        litryn_text_display_view shown;
        s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
        litryn_stage_count *c = &stages.stage[LITRYN_STAGE_INSPECTION];
        c->made += reuse.pages ? made_lines : shown.exact_lines;
        c->copied += copied_regions;
        c->walked += report->inspection_capture_visits;
        stages.reserved_cells = p.interaction.reserved_cells;
        stages.break_clusters = p.interaction.break_clusters;
        litryn_inspection_view made;
        litryn_inspection_work made_work;
        if (s == LITRYN_OK && p.inspection &&
            litryn_native_inspection_get(p.inspection, &made, &made_work) == LITRYN_OK)
        {
            c->walked += made.box_walks;
        }
        litryn_native_edit_view index;
        if (s == LITRYN_OK && p.interaction.geometry &&
            litryn_native_edit_get(p.interaction.geometry, &index) == LITRYN_OK)
        {
            c->walked += index.box_walks;
            stages.checked_cells = index.checked_cells + p.interaction.read_cells;
        }
    }
    if (passed)
    {
        litryn_deallocate(a, passed, moves.length, 1);
    }
    litryn_deallocate(a, same_pages, page_count * sizeof(size_t), _Alignof(size_t));
    litryn_vector_destroy(&moves);
    /* Snapshot chunks equal to the last presentation's keep its written bytes. The store exists
     * from capture on, so a publication can fill it in its own allocator. */
    if (s == LITRYN_OK && !p.chunk_units.element_size)
    {
        /* Units outlive this presentation in the next one that keeps them: made where the
         * display's shared records are, else in its own allocator and never shared. */
        p.records = policy->records_allocator.allocate ? policy->records_allocator : a;
        s = litryn_vector_init(&p.chunk_units, a, sizeof(litryn_section_unit *),
                               _Alignof(litryn_section_unit *));
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&p.context_units, a, sizeof(litryn_section_unit *),
                                   _Alignof(litryn_section_unit *));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&p.context_firsts, a, sizeof(size_t), _Alignof(size_t));
        }
    }
    const bool share = s == LITRYN_OK && recent && policy->records_allocator.allocate &&
                       p.records.allocate == recent->records.allocate &&
                       p.records.user == recent->records.user;
    if (s == LITRYN_OK && inherited &&
        (policy->verify_pages || (share && recent->chunk_units.length)))
    {
        s = litryn_snapshot_chunks_take(last_view, litryn_render_frame_semantics(p.frame),
                                        &view_kept, policy->verify_pages,
                                        share ? &recent->chunk_units : NULL, &p.chunk_units);
    }
    /* What the last presentation's write left, which the next write compares its units with. */
    if (s == LITRYN_OK && share && recent->written)
    {
        litryn_snapshot_written_hold(recent->written);
        p.previous_write = recent->written;
    }
    /* Context units that write what one of the last presentation's did keep its unit. */
    if (s == LITRYN_OK && recent && recent->frame && recent->context_units.length &&
        recent->context_units.length == recent->context_firsts.length &&
        policy->records_allocator.allocate && p.records.allocate == recent->records.allocate &&
        p.records.user == recent->records.user)
    {
        s = litryn_snapshot_context_firsts(litryn_render_frame_semantics(p.frame),
                                           &p.context_firsts);
        const size_t count = p.context_firsts.length;
        size_t *match = NULL;
        if (s == LITRYN_OK && count)
        {
            s = litryn_allocate(a, count * sizeof(size_t), _Alignof(size_t), (void **)&match);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_snapshot_context_units_match(
                litryn_render_frame_semantics(recent->frame), recent->context_firsts.data,
                recent->context_firsts.length, litryn_render_frame_semantics(p.frame),
                p.context_firsts.data, count, match);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_reserve_exact(&p.context_units, count);
        }
        litryn_section_unit *const *old = recent->context_units.data;
        litryn_section_unit **equal = p.context_units.data;
        for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
        {
            litryn_section_unit *u = match[i] != SIZE_MAX ? old[match[i]] : NULL;
            if (u)
            {
                litryn_section_unit_hold(u);
            }
            equal[i] = u;
        }
        if (s == LITRYN_OK)
        {
            p.context_units.length = count;
        }
        else
        {
            p.context_firsts.length = 0;
        }
        if (match)
        {
            litryn_deallocate(a, match, count * sizeof(size_t), _Alignof(size_t));
        }
    }
    report->gap_visits = gaps.visits;
    litryn_native_gap_destroy(&gaps);
    litryn_vector_destroy(&bounds);
    litryn_vector_destroy(&bound_lines);
    if (s == LITRYN_OK)
    {
        litryn_inspection_view descriptors;
        litryn_inspection_work work = {0};
        s = litryn_native_inspection_get(p.inspection, &descriptors, &work);
        report->inspection = work;
        if (s == LITRYN_OK)
        {
            report->regions = descriptors.region_count;
            if (work.storage_bytes > SIZE_MAX - p.interaction.storage_bytes)
            {
                s = LITRYN_ERROR_LIMIT;
            }
            else
            {
                report->query_bytes = work.storage_bytes + p.interaction.storage_bytes;
            }
        }
        clock_stage(&timer, 9);
        report->phase = LITRYN_NATIVE_SERIALIZATION;
    }
    if (serialize)
    {
        if (s == LITRYN_OK)
        {
            if (profile)
            {
                profile->revision = view.identity.revision;
                profile->source_id = view.identity.source_id.value;
                profile->source_bytes = view.identity.source_length;
            }
            litryn_serialization_begin(profile, 0);
            const litryn_source_text *text = NULL;
            s = litryn_source_text_of(source, view.identity.revision, &text);
            p.source = s == LITRYN_OK ? litryn_source_text_hold(text) : NULL;
        }
        if (profile && (profile->entered & 1u))
        {
            litryn_serialization_end(profile, 0);
        }
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 1);
            s = litryn_native_inspection_segments(a, p.inspection, p.interaction.geometry, SIZE_MAX,
                                                  &packet, &packet_ends);
            packet_length = packet.length;
            litryn_serialization_end(profile, 1);
        }
        litryn_text_svg_work work;
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 2);
            litryn_text_svg_limits unbounded = litryn_text_svg_unlimited();
            unbounded.glyph_runs = policy->glyph_runs;
            s = litryn_text_svg_fragment_observe(a, litryn_render_frame_display(p.frame), unbounded,
                                                 &svg, &work, profile ? svg_stage : NULL, profile);
            litryn_serialization_svg(profile, 4);
            litryn_serialization_end(profile, 2);
        }
        litryn_text_display_view shown = {0};
        if (s == LITRYN_OK)
        {
            s = litryn_text_display_get(litryn_render_frame_display(p.frame), &shown);
        }
        if (s == LITRYN_OK)
        {
            litryn_serialization_begin(profile, 3);
            litryn_native_html_parts parts = {
                .pages = shown.page_count,
                .edits = syntax ? &p.edits : NULL,
                .story_id = policy->publishing ? scope.story_id : NULL,
                .overset = policy->publishing && layout->overset,
                .svg = svg.data,
                .svg_length = svg.length,
                .sections = policy->update_sections,
                .packet = packet.data,
                .packet_length = packet_length,
                .packet_ends = packet_ends.data,
                .packet_end_count = packet_ends.length,
                .resource_namespace =
                    litryn_font_resources_namespace(litryn_font_opentype_resources(policy->fonts))};
            parts.publication_work[0] = packet_length;
            parts.publication_work[1] = packet_length;
            parts.plan_reuse[0] = layout->reuse_hits;
            for (size_t k = 0; k < 4; ++k)
            {
                parts.optimizer_cpu[k] = optimizer_cpu[k];
            }
            parts.plan_reuse[1] = layout->reuse_misses;
            parts.plan_reuse[2] = layout->reuse_key_bytes;
            parts.plan_reuse[3] = layout->reuse_compare_bytes;
            parts.plan_reuse[4] = layout->reuse_probes;
            parts.plan_reuse[5] = layout->reuse_restacked;
            parts.shape_reuse[0] = layout->shaping.work.paragraphs;
            parts.shape_reuse[1] = layout->shaping.work.signed_paragraphs;
            s = authored ? litryn_evaluated_setup(authored, &parts.setup) : LITRYN_OK;
            s = s == LITRYN_OK
                    ? litryn_native_presentation_relocation(&p, post, policy->direct_story,
                                                            policy->verify_pages, policy->work,
                                                            &parts)
                    : s;
            litryn_serialization_end(profile, 3);
            if (s == LITRYN_OK)
            {
                litryn_serialization_begin(profile, 4);
                s = litryn_evaluated_native_html(a, litryn_render_frame_semantics(p.frame),
                                                 p.source->bytes, p.source->length, &parts, cap,
                                                 &p.html);
                litryn_serialization_end(profile, 4);
            }
        }
    }

    /* Earlier failures may never enter slot 9. Do not mislabel their unwind. */
    litryn_serialization_profile *cleanup_profile = timer.slot == 9 ? profile : NULL;
    litryn_serialization_begin(cleanup_profile, 5);
    report->packet_bytes = packet_length;
    report->svg_bytes = svg.length;
    litryn_vector_destroy(&packet);
    litryn_vector_destroy(&packet_ends);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&remade);
    litryn_vector_destroy(&frame_placements);
    litryn_vector_destroy(&edit_runs);
    litryn_vector_destroy(&stood);
    litryn_evaluated_destroy(semantics.view);
    litryn_text_display_destroy(layout->display);
    if (policy->work)
    {
        litryn_stage_work_add(policy->work, &layout->work);
        litryn_stage_work_add(policy->work, &stages);
    }
    litryn_deallocate(a, layout_held, sizeof(litryn_text_layout_report),
                      _Alignof(litryn_text_layout_report));
    litryn_publishing_destroy(text_graph);
    litryn_optical_cache_destroy(&optical);
    litryn_typesetting_harfbuzz_cache_destroy(shaping);
    litryn_serialization_end(cleanup_profile, 5);
    clock_stage(&timer, timer.slot);
    if (profile)
    {
        profile->result = s;
        profile->packet_bytes = report->packet_bytes;
        profile->svg_bytes = report->svg_bytes;
        profile->output_bytes = p.html.length;
    }
    if (s != LITRYN_OK)
    {
        litryn_native_presentation_destroy(&p);
        return s;
    }
    if (!serialize && policy->verify_pages && p.frame && !p.stop_refused)
    {
        s = prefix_check(a, document, source, syntax, authored, publication, policy, projection,
                         &p);
        if (s != LITRYN_OK)
        {
            litryn_native_presentation_destroy(&p);
            return s;
        }
    }
    report->phase = LITRYN_NATIVE_READY;
    *out = p;
    return LITRYN_OK;
}

litryn_result litryn_native_presentation_create(
    litryn_allocator a, const litryn_document_result *document, const litryn_source *source,
    const litryn_syntax_tree *syntax, const litryn_authored_result *authored,
    litryn_u64 publication, const litryn_live_native_policy *policy,
    litryn_evaluated_limits projection, size_t cap, const litryn_authored_edit_post_selection *post,
    litryn_native_presentation *out, litryn_native_report *report)
{
    return create(a, document, source, syntax, authored, publication, policy, projection, cap, post,
                  out, report, true);
}

litryn_result
litryn_native_presentation_capture(litryn_allocator a, const litryn_document_result *document,
                                   const litryn_source *source, const litryn_syntax_tree *syntax,
                                   const litryn_authored_result *authored, litryn_u64 publication,
                                   const litryn_live_native_policy *policy,
                                   litryn_evaluated_limits projection,
                                   litryn_native_presentation *out, litryn_native_report *report)
{
    if (!policy || !policy->publishing || !policy->direct_story || policy->serialization ||
        !syntax || !authored)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = create(a, document, source, syntax, authored, publication, policy, projection,
                             0, NULL, out, report, false);
    if (r == LITRYN_OK && out->stop_refused)
    {
        const litryn_native_stop_refusal cause = out->stop_refused;
        litryn_native_presentation_destroy(out);
        *out = (litryn_native_presentation){0};
        litryn_live_native_policy whole = *policy;
        whole.exact_pages = 0;
        whole.exact_given = false;
        whole.exact_pending = NULL;
        r = create(a, document, source, syntax, authored, publication, &whole, projection, 0, NULL,
                   out, report, false);
        report->stops_refused[cause] += r == LITRYN_OK;
    }
    return r;
}
