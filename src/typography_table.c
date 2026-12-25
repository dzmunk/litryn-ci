/* Tables: their widths, rules, rows and cells, written in text or set natively. */
#include "authored_value.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "typography_build.h"
#include "typography_internal.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Tables (LANGUAGE §8). A table's body holds its rows and at most one \\caption before or
 * after them; a row's body its cells, separated by `|`, each its text or exactly one \\cell. The
 * table reads every row's cells first, so that every row has its spans and the column count is
 * known before any of them is built. */

litryn_result litryn_typography_table_integer(builder *b, litryn_authored_handle value,
                                              unsigned limit, unsigned *out)
{
    litryn_quantity_evaluation q;
    TRY(litryn_typography_evaluate_named(b, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
        q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
        q.value.as.scalar.numerator > limit)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = (unsigned)q.value.as.scalar.numerator;
    return LITRYN_OK;
}

/* A word among `words` (NULL-terminated): its index. */
static litryn_result table_word(builder *b, litryn_authored_handle value, const char *const *words,
                                unsigned char *out)
{
    char word[WORD_BYTES];
    TRY(litryn_typography_value_word(b, value, word));
    for (unsigned char k = 0; words[k]; ++k)
    {
        if (!strcmp(word, words[k]))
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

static const char *const object_aligns[] = {"start", "center", "end", "outside", "inside", NULL};

litryn_result litryn_typography_align_value(builder *b, litryn_authored_handle value,
                                            unsigned char *align)
{
    return table_word(b, value, object_aligns, align);
}

litryn_result litryn_typography_native_align(builder *b, const litryn_content_setting *s,
                                             unsigned char *align)
{
    return litryn_typography_native_choice(b, s, object_aligns, align);
}

/* An anchored object's `anchor:` (LANGUAGE §5), one of the words below in that order: those
 * `admits` holds (bit k for word k) are set; the others, among them `inline` and `free` on a
 * figure or table and `top`, `bottom`, `outside` and `inside` on a table, are refused where
 * written, an anchor that places nothing; any other word is no anchor. */
litryn_result litryn_typography_anchor_word(builder *b, litryn_authored_handle value,
                                            unsigned admits, unsigned char *anchor)
{
    static const char *const anchors[] = {"above",   "inline", "top",  "bottom",
                                          "outside", "inside", "free", NULL};
    *anchor = 0;
    TRY(table_word(b, value, anchors, anchor));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && !(admits & (1u << *anchor)))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

/* An object at the top or bottom of its column, or in a page margin beside its anchor line
 * (LANGUAGE §5, "Where blocks stand"), is placed from any text it is written in: a list item, a
 * note, a heading, a caption or a paragraph box alike. None stands at a column's top or bottom
 * from a footnote, whose text stands in its area at that column's foot, or from a table's cell: one
 * written so stands at its anchor line, the problem at its `anchor` value (LANGUAGE "Problems and
 * their stand-ins"), and one Lua made, which has none, is refused. Its paragraph records its edge
 * or margin (shape.object_place). */
litryn_result litryn_typography_edge_site(builder *b, litryn_authored_handle value,
                                          unsigned char anchor, shape *out)
{
    if (anchor < ANCHOR_TOP)
    {
        return LITRYN_OK;
    }
    for (size_t at = b->parent; anchor <= ANCHOR_BOTTOM && at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_made(b->result->store, at);
        const bool noted = c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE;
        if (noted || c->table_kind)
        {
            const litryn_typography_outcome why =
                noted ? LITRYN_TYPOGRAPHY_ANCHOR_EDGE_SITE : LITRYN_TYPOGRAPHY_ANCHOR_CELL_SITE;
            if (!litryn_authored_handle_is_valid(value))
            {
                return refuse(b, why, value, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            b->edgeless = why;
            b->edgeless_at = value;
            return LITRYN_OK;
        }
        at = litryn_typography_parent(b->result->store, c, at);
    }
    static const unsigned short places[] = {[ANCHOR_TOP] = LITRYN_TYPOGRAPHY_OBJECT_TOP,
                                            [ANCHOR_BOTTOM] = LITRYN_TYPOGRAPHY_OBJECT_BOTTOM,
                                            [ANCHOR_OUTSIDE] = LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE,
                                            [ANCHOR_INSIDE] = LITRYN_TYPOGRAPHY_OBJECT_INSIDE,
                                            [ANCHOR_FREE] = LITRYN_TYPOGRAPHY_OBJECT_FREE};
    out->object_place |= places[anchor];
    return LITRYN_OK;
}

/* An anchored object's `span` (LANGUAGE §5): `all` of its frame's columns or 2 to 16 of them,
 * as a table's (litryn_typography_collect_table); its paragraphs, a figure's caption with them,
 * span as the paragraph `span` does. */
litryn_result litryn_typography_object_span(builder *b, litryn_authored_handle value, shape *out)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    char word[WORD_BYTES] = {0};
    bool fits = false;
    if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_typography_name(b, value, word, sizeof(word), &fits));
    }
    if (fits && !strcmp(word, "all"))
    {
        out->object_span = LITRYN_PUBLISHING_SPAN_ALL;
        return LITRYN_OK;
    }
    unsigned n = 0;
    TRY(litryn_typography_table_integer(b, value, LITRYN_PUBLISHING_COLUMNS_MAX, &n));
    if (n < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->object_span = n;
    return LITRYN_OK;
}

/* `2fr` at `value` of `authored` (the document's, or a library's list): *fr false when it is no
 * `fr` literal, *invalid when it is one with no positive count. */
static litryn_result fr_literal(builder *b, const litryn_authored_result *authored,
                                const litryn_source *source, litryn_source_id id,
                                litryn_authored_handle value, bool *fr, bool *invalid,
                                litryn_quantity_rational *out)
{
    *fr = *invalid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, value, &n));
    if (n.kind != LITRYN_AUTHORED_NUMBER_LITERAL || own_issue(n))
    {
        return LITRYN_OK;
    }
    litryn_authored_number_info number;
    TRY(litryn_authored_result_number(authored, value, &number));
    litryn_authored_origin whole = {0};
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(authored, value, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            whole = o;
        }
    }
    unsigned char spelled[40];
    if (!number.has_unit || whole.length < 3 || whole.length > sizeof(spelled))
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, whole.length));
    TRY(litryn_authored_result_copy_origin(authored, &whole, id, source, spelled));
    b->resolution.work.source_bytes += whole.length;
    if (memcmp(spelled + whole.length - 2, "fr", 2) != 0)
    {
        return LITRYN_OK;
    }
    litryn_quantity_outcome outcome;
    litryn_quantity q;
    TRY(litryn_quantity_decimal(spelled, whole.length - 2, NULL, 0, &outcome, &q));
    *fr = true;
    *invalid = outcome != LITRYN_QUANTITY_EVALUATED || q.kind != LITRYN_QUANTITY_SCALAR ||
               q.as.scalar.negative || !q.as.scalar.numerator;
    *out = q.as.scalar;
    return LITRYN_OK;
}

/* `2fr`: parts of what the other columns leave. Read from its own spelling, so `fr` is a unit
 * nowhere else (LANGUAGE §1). *fr false: not an `fr` literal. */
static litryn_result table_fr(builder *b, litryn_authored_handle value, bool *fr,
                              litryn_quantity_rational *out)
{
    bool invalid = false;
    TRY(fr_literal(b, b->request->authored, b->request->source, b->request->source_id, value, fr,
                   &invalid, out));
    if (invalid)
    {
        *fr = false;
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

/* One width: a nonnegative length, a percentage (of the table's width for a column, of the
 * column's measure for the table), or for a column `fr` parts. */
static litryn_result table_width(builder *b, litryn_authored_handle value, bool column,
                                 litryn_table_width *out)
{
    bool fr = false;
    TRY(table_fr(b, value, &fr, &out->share));
    if (fr)
    {
        if (!column)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->kind = 2;
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(litryn_typography_evaluate_named(b, value, &q));
    if (q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_RATIO &&
        !q.value.as.ratio.negative && q.value.as.ratio.numerator &&
        q.value.as.ratio.numerator <= q.value.as.ratio.denominator)
    {
        out->kind = 1;
        out->share = q.value.as.ratio;
        return LITRYN_OK;
    }
    out->kind = 0;
    return litryn_typography_box_length(b, value, true, &out->length);
}

/* A rule: one line of a box's parts, merging with the default line, as an edge of a box. */
static litryn_result table_rule(builder *b, litryn_authored_handle value,
                                litryn_publishing_stroke_edge *edge, bool *painted)
{
    litryn_publishing_graphic one = {
        .id = "",
        .page_id = "",
        .shape = SIZE_MAX,
        .kind = LITRYN_PUBLISHING_RECTANGLE,
        .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                           .em = {0, 1, false}}}};
    litryn_publishing_parts parts = {0};
    TRY(litryn_typography_box_line(b, value, &one, &parts));
    *edge = (litryn_publishing_stroke_edge){.line = parts.line.line};
    edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
    edge->line.rgb =
        (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
    edge->line.ink = one.stroke_ink;
    edge->line.gradient = parts.gradients.stroke;
    edge->line.width = one.lengths[4];
    *painted = edge->line.painted;
    return LITRYN_OK;
}

/* Whether a Text node is layout whitespace only: whitespace fragments, or literal spaces and tabs
 * (text beside a written \\cell in its row's paragraph). */
litryn_result litryn_typography_table_blank(builder *b, litryn_authored_handle node, bool *blank)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, node, &n));
    *blank = n.kind == LITRYN_AUTHORED_TEXT;
    size_t count = 0;
    if (*blank)
    {
        TRY(litryn_authored_result_text_fragment_count(b->request->authored, node, &count));
    }
    for (size_t f = 0; f < count && *blank; ++f)
    {
        litryn_authored_text_fragment fragment;
        TRY(litryn_authored_result_text_fragment(b->request->authored, node, f, &fragment));
        if (fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
            fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE)
        {
            continue;
        }
        *blank = fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES;
        for (size_t at = 0; *blank && at < fragment.origin.length; at += 32)
        {
            unsigned char bytes[32];
            litryn_authored_origin piece = fragment.origin;
            piece.start += at;
            piece.length = fragment.origin.length - at < 32 ? fragment.origin.length - at : 32;
            TRY(litryn_typography_copy_origin(b, piece, bytes));
            for (size_t k = 0; k < piece.length && *blank; ++k)
            {
                *blank = bytes[k] == ' ' || bytes[k] == '\t';
            }
        }
    }
    return LITRYN_OK;
}

/* The body of `node` (a construct with one Content body), or null. */
static litryn_result table_body(builder *b, litryn_authored_handle node,
                                litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, node, &n));
    *out = litryn_authored_handle_null();
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &e));
        if (left_out(b, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out = e.target;
        }
    }
    return LITRYN_OK;
}

/* A written cell's `span:` and `row-span:`, each any unsigned count from 1, read where its row is
 * counted: the table's columns and rows bound them once all its rows are read. A cell that is a
 * `problem` holds its place all the same, one of its own problem's values as if not written. */
static litryn_result table_cell_span(builder *b, litryn_authored_handle cell, bool problem,
                                     unsigned *span, unsigned *row_span)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, cell, &n));
    *span = *row_span = 1;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, cell, i, &e));
        if (left_out(b, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &argument));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || argument.kind != LITRYN_AUTHORED_BINDING ||
            argument.entry_count != 1)
        {
            continue; /* The cell's own reading locates it. */
        }
        char key[16] = {0};
        bool fits = false;
        TRY(litryn_typography_name(b, e.target, key, sizeof(key), &fits));
        if (fits && (!strcmp(key, "span") || !strcmp(key, "row-span")))
        {
            unsigned *into = key[0] == 'r' ? row_span : span;
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
            litryn_authored_node_info written;
            TRY(litryn_authored_result_node(b->request->authored, value.target, &written));
            const litryn_result read =
                problem && own_issue(written)
                    ? LITRYN_OK
                    : litryn_typography_table_integer(b, value.target, UINT_MAX, into);
            if (read == LITRYN_OK && problem &&
                (!*into || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED))
            {
                *into = 1;
                b->resolution.outcome = LITRYN_TYPOGRAPHY_RESOLVED;
            }
            TRY(read);
            if (!*into)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
    }
    return LITRYN_OK;
}

/* A row's next cell, its `span` columns and `row_span` rows, held with its table (each row's in
 * order from its first_cell); refused past the row's unsigned count. */
static litryn_result row_cell(builder *b, litryn_table_part *row, unsigned span, unsigned row_span,
                              bool empty, litryn_authored_handle subject)
{
    if (row->cells == UINT_MAX)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_table_cell cell = {.span = span, .row_span = row_span, .empty = empty};
    TRY(litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLE_CELLS, &cell));
    ++row->cells;
    return LITRYN_OK;
}

/* A row's cells in order: one per `|`-separated part, a written \\cell alone in its part with
 * only layout whitespace around it, its span; any other part is a cell of span 1. */
static litryn_result table_row_cells(builder *b, litryn_authored_handle row, litryn_table_part *out)
{
    litryn_authored_handle body;
    TRY(table_body(b, row, &body));
    if (!litryn_authored_handle_is_valid(body))
    {
        return structure_error(b, row);
    }
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, body, &n));
    unsigned span = 1, row_span = 1;
    bool written = false, text = false;
    out->cells = 0;
    out->first_cell =
        litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_CELLS);
    for (size_t i = 0; i <= n.child_count; ++i)
    {
        litryn_authored_handle child = litryn_authored_handle_null();
        litryn_authored_node_info c = {.kind = LITRYN_AUTHORED_PARAGRAPH_SEPARATOR};
        if (i < n.child_count)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
            TRY(litryn_authored_result_node(b->request->authored, child, &c));
        }
        if (c.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            TRY(row_cell(b, out, span, row_span, !written && !text, row));
            span = row_span = 1;
            written = text = false;
            continue;
        }
        /* A written cell alone on its lines stands directly in the body. */
        const bool direct = c.kind != LITRYN_AUTHORED_PARAGRAPH;
        for (size_t k = 0; k < (direct ? 1 : c.child_count); ++k)
        {
            litryn_authored_handle part = child;
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            if (!direct)
            {
                TRY(litryn_authored_result_child(b->request->authored, child, k, &part));
            }
            litryn_authored_node_info p;
            TRY(litryn_authored_result_node(b->request->authored, part, &p));
            litryn_authored_construct_info construct = {0};
            bool problem = false;
            if (p.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                TRY(litryn_authored_result_construct(b->request->authored, part, &construct));
                TRY(stands_as_bytes(b, part, &problem));
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_CELL)
            {
                /* A written cell is its part's whole content. */
                if (written || text)
                {
                    return structure_error(b, part);
                }
                written = true;
                TRY(table_cell_span(b, part, problem, &span, &row_span));
                if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
                {
                    return LITRYN_OK;
                }
                continue;
            }
            bool blank = false;
            TRY(litryn_typography_table_blank(b, part, &blank));
            if (!blank && written)
            {
                return structure_error(b, part);
            }
            text |= !blank;
        }
    }
    return LITRYN_OK;
}

/* A row whose cells are read (spans, row spans, which bare cells are empty) takes its columns:
 * its cells stand in those no cell of an earlier row spans into, in order, and every row has the
 * same count, spans counted, or the row is refused at `subject` (LANGUAGE §8). The first row's
 * cells make the table's columns, any unsigned count; what is held of them is its cells and those
 * spanning rows, never a record a column. A row that is a problem has no cells to judge. */
static litryn_result table_place_row(builder *b, litryn_table *table, litryn_table_part *row,
                                     litryn_authored_handle subject)
{
    const unsigned at = table->rows;    /* This row's ordinal. */
    const bool first = !table->columns; /* Of those with cells. */
    if (!at)
    {
        b->spanned_at = 0;
        litryn_vector_clear(&b->spanned[0]);
    }
    const litryn_table_spanned *down = b->spanned[b->spanned_at].data;
    const size_t count = b->spanned[b->spanned_at].length;
    litryn_table_cell *cells =
        row->cells ? litryn_typography_record_making(b->result->store,
                                                     LITRYN_TYPOGRAPHY_TABLE_CELLS, row->first_cell)
                   : NULL;
    unsigned column = 0;
    size_t n = 0;
    bool fits = true;
    for (unsigned k = 0; fits; ++k)
    {
        /* Past the columns cells of earlier rows span into, and those whose rows have ended. */
        for (; n < count && (down[n].end <= at || down[n].column == column); ++n)
        {
            if (down[n].end > at)
            {
                column += down[n].span;
                row->covered += down[n].span;
            }
        }
        if (k == row->cells)
        {
            break;
        }
        const unsigned span = cells[k].span;
        cells[k].column = column;
        fits = span <= UINT_MAX - column && (n < count ? column + span <= down[n].column
                                                       : first || column + span <= table->columns);
        column += fits ? span : 0;
    }
    if (!fits || (!first && !row->problem && column != table->columns))
    {
        /* Rows with different column counts, spans counted, a row's cells beside the cells
         * spanning into it (LANGUAGE §8), or more columns than an unsigned count holds. */
        return refuse(b, LITRYN_TYPOGRAPHY_ROW_COLUMNS, subject, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* The next row's: those still spanning past this row and this row's own, in column order. */
    litryn_vector *next = &b->spanned[!b->spanned_at];
    litryn_vector_clear(next);
    for (size_t i = 0, k = 0;;)
    {
        while (i < count && down[i].end - 1 <= at)
        {
            ++i;
        }
        while (k < row->cells && cells[k].row_span <= 1)
        {
            ++k;
        }
        if (i == count && k == row->cells)
        {
            break;
        }
        litryn_table_spanned one;
        if (k == row->cells || (i < count && down[i].column < cells[k].column))
        {
            one = down[i++];
        }
        else
        {
            one = (litryn_table_spanned){
                .column = cells[k].column,
                .span = cells[k].span,
                .end = cells[k].row_span > UINT_MAX - at ? UINT_MAX : at + cells[k].row_span};
            ++k;
        }
        TRY(litryn_vector_append(next, &one, 1));
    }
    b->spanned_at = !b->spanned_at;
    table->columns = first && !row->problem ? column : table->columns;
    ++table->rows;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, row);
}

/* The table's written column widths, one a column, held with it: `widths` to read them into, each
 * `1fr` until read. Called once the list written is known to hold one a column. */
static litryn_result table_widths(builder *b, litryn_table *table, litryn_table_width **widths)
{
    table->first_width =
        litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_WIDTHS);
    table->widths_written = true;
    const litryn_table_width fr = {.kind = 2, .share = {1, 1, false}};
    for (unsigned k = 0; k < table->columns; ++k)
    {
        TRY(litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLE_WIDTHS, &fr));
    }
    *widths = table->columns ? litryn_typography_record_making(b->result->store,
                                                               LITRYN_TYPOGRAPHY_TABLE_WIDTHS,
                                                               table->first_width)
                             : NULL;
    return LITRYN_OK;
}

/* A table whose rows are read is recorded, its header and footer rows marked, and becomes the
 * table its rows and cells are built in. */
static litryn_result table_finish(builder *b, litryn_table *table, size_t first_row, shape *out)
{
    table->first_row = first_row;
    litryn_table_part *rows =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, first_row);
    for (unsigned k = 0; k < table->rows; ++k)
    {
        rows[k].header = k < table->header_rows;
        rows[k].footer = k >= table->rows - table->footer_rows;
    }
    b->table = litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLES);
    b->rows_seen = 0;
    b->row = 0;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLES, table));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 1;
    return LITRYN_OK;
}

/* A list an option names (LANGUAGE §12 "Names"): `column-widths: widths`, a `\\let` list, or
 * a record's field holding one, `column-widths: page.widths`, as written in this document; `h`
 * itself when it names none (a library's list has no bytes here). */
static litryn_result named_list(builder *b, litryn_authored_handle h, litryn_authored_handle *out)
{
    *out = h;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL || n.issue_count || !b->request->publishing)
    {
        return LITRYN_OK;
    }
    const char *name = "";
    bool fits = false;
    TRY(litryn_typography_declared_name(b, h, &name, &fits));
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    for (size_t i = 0; fits && i < view.value_count + view.field_count; ++i)
    {
        const litryn_publishing_value *at =
            i < view.value_count ? &view.values[i] : &view.fields[i - view.value_count];
        if (!strcmp(at->id, name) && litryn_authored_handle_is_valid(at->expression))
        {
            litryn_authored_node_info written;
            TRY(litryn_authored_result_node(b->request->authored, at->expression, &written));
            *out = written.kind == LITRYN_AUTHORED_SEQUENCE ? at->expression : h;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* A library's list `column-widths` names, `column-widths: house.widths` (LANGUAGE §12 "Names"):
 * its widths read in the library's own bytes and names, each as a column's width is; a wrong one
 * is refused at the name, where this document writes it. *library false when `h` names no
 * library's list. */
static litryn_result library_widths(builder *b, litryn_authored_handle h, litryn_table *table,
                                    bool *library)
{
    *library = false;
    if (!b->request->publishing)
    {
        return LITRYN_OK;
    }
    litryn_publishing_names scope;
    litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                 b->request->source_id, b->request->authored);
    litryn_publishing_argument got;
    TRY(litryn_publishing_names_argument(&scope, h, LITRYN_PUBLISHING_ARGUMENT_LIST, &got));
    if (!got.admitted || !got.list_authored)
    {
        return LITRYN_OK;
    }
    *library = true;
    litryn_authored_node_info l;
    TRY(litryn_authored_result_node(got.list_authored, got.list, &l));
    if (l.kind != LITRYN_AUTHORED_SEQUENCE || own_issue(l))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (l.entry_count != table->columns)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_table_width *widths = NULL;
    TRY(table_widths(b, table, &widths));
    litryn_publishing_names own;
    const litryn_quantity_names *names = litryn_publishing_names_init(
        &own, got.list_graph, got.list_source, got.list_id, got.list_authored);
    for (size_t k = 0; k < l.entry_count; ++k)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(got.list_authored, got.list, k, &e));
        litryn_table_width *w = &widths[k];
        bool fr = false, invalid = false;
        TRY(fr_literal(b, got.list_authored, got.list_source, got.list_id, e.target, &fr, &invalid,
                       &w->share));
        if (invalid)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (fr)
        {
            w->kind = 2;
            continue;
        }
        litryn_quantity_evaluation q;
        TRY(litryn_quantity_evaluate_named(b->result->allocator, got.list_source, got.list_id,
                                           got.list_authored, e.target, names, b->budget, &q));
        if (q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_RATIO &&
            !q.value.as.ratio.negative && q.value.as.ratio.numerator &&
            q.value.as.ratio.numerator <= q.value.as.ratio.denominator)
        {
            w->kind = 1;
            w->share = q.value.as.ratio;
            continue;
        }
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, h,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (q.value.as.length.absolute.negative || q.value.as.length.em.numerator ||
            !q.value.as.length.absolute.numerator)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        w->kind = 0;
        w->length = q.value.as.length;
    }
    return LITRYN_OK;
}

/* \\table(id, column-widths, width, header-rows, footer-rows, cell-inset, fill, stroke, corner,
 * row-rule, column-rule, header-style, align, style, numbering, start){rows and a caption}. */
litryn_result litryn_typography_collect_table(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"id",
                                       "column-widths",
                                       "width",
                                       "header-rows",
                                       "footer-rows",
                                       "cell-inset",
                                       "fill",
                                       "stroke",
                                       "corner",
                                       "row-rule",
                                       "column-rule",
                                       "header-style",
                                       "align",
                                       "style",
                                       "numbering",
                                       "start",
                                       "alternate-fill",
                                       "span",
                                       "anchor",
                                       "wrap",
                                       "wrap-gap",
                                       "wrap-side",
                                       "x",
                                       "y",
                                       "contents",
                                       "label-style",
                                       NULL};

    enum
    {
        ID,
        COLUMN_WIDTHS,
        WIDTH,
        HEADER_ROWS,
        FOOTER_ROWS,
        CELL_INSET,
        FILL,
        STROKE,
        CORNER,
        ROW_RULE,
        COLUMN_RULE,
        HEADER_STYLE,
        ALIGN,
        STYLE,
        NUMBERING,
        START,
        ALTERNATE_FILL,
        SPAN,
        ANCHOR,
        WRAP,
        WRAP_GAP,
        WRAP_SIDE,
        X,
        Y,
        CONTENTS,
        LABEL_STYLE,
        KEYS
    };

    litryn_authored_handle values[KEYS];
    out->takes_indent_after = true;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[LABEL_STYLE]))
    {
        const char *unused;
        TRY(litryn_typography_style_reference(b, values[LABEL_STYLE],
                                              &unused)); /* Its caption's label reads it. */
    }
    TRY(litryn_typography_listed_value(b, values[CONTENTS]));
    TRY(litryn_typography_anchored_wrap(b, values + WRAP, false, true, out));
    if (litryn_authored_handle_is_valid(values[ANCHOR]))
    {
        /* `above`, a table's own place (LANGUAGE §5); the others are refused where written. */
        unsigned char anchor;
        TRY(litryn_typography_anchor_word(b, values[ANCHOR], 1u << ANCHOR_ABOVE, &anchor));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (!b->request->publishing)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (litryn_authored_handle_is_valid(values[ID]))
    {
        const char *label;
        TRY(litryn_typography_value_symbol(b, values[ID], &label));
    }
    for (size_t k = NUMBERING; k <= START; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(litryn_typography_counter_value(b, values[k], k == START));
        }
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_table table = {.width_share = {1, 1, false},
                          .width = zero,
                          .cell_inset = {zero, zero, zero, zero},
                          .align = 1}; /* Centred in its column, as a figure and an equation. */
    /* The default cell inset: 2pt above and below, 4pt at the sides. */
    table.cell_inset[0] = table.cell_inset[2] =
        (litryn_quantity_length){.absolute = {1, 36, false}, .em = {0, 1, false}};
    table.cell_inset[1] = table.cell_inset[3] =
        (litryn_quantity_length){.absolute = {1, 18, false}, .em = {0, 1, false}};
    /* Its nudge (LANGUAGE §5), as an anchored object's: an absolute length of either sign. */
    for (size_t k = 0; k < 2; ++k)
    {
        table.nudge[k] = zero;
        if (litryn_authored_handle_is_valid(values[X + k]))
        {
            TRY(litryn_typography_nudge_length(b, values[X + k], &table.nudge[k]));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            table.nudged = true;
        }
    }
    if (litryn_authored_handle_is_valid(values[WIDTH]))
    {
        litryn_table_width w = {0};
        TRY(table_width(b, values[WIDTH], false, &w));
        table.width_kind = w.kind == 1 ? 2 : 1;
        table.width = w.length;
        table.width_share = w.share;
    }
    if (litryn_authored_handle_is_valid(values[CELL_INSET]))
    {
        static const char *const sides[4] = {"top", "right", "bottom", "left"};
        TRY(litryn_typography_box_parts(b, values[CELL_INSET], sides, table.cell_inset));
    }
    if (litryn_authored_handle_is_valid(values[ALIGN]))
    {
        TRY(litryn_typography_align_value(b, values[ALIGN], &table.align));
    }
    if (litryn_authored_handle_is_valid(values[SPAN]))
    {
        /* Its frame's columns it spans, as a paragraph's `span` (LANGUAGE §4). */
        unsigned span = 0;
        TRY(litryn_typography_span_value(b, values[SPAN], &span));
        table.span = span;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_authored_handle rule = values[k ? COLUMN_RULE : ROW_RULE];
        if (litryn_authored_handle_is_valid(rule))
        {
            bool painted = false;
            TRY(table_rule(b, rule, &table.rules[k], &painted));
            *(k ? &table.column_rule : &table.row_rule) = painted;
        }
    }
    if (litryn_authored_handle_is_valid(values[HEADER_STYLE]))
    {
        const char *id = "";
        TRY(litryn_typography_style_reference(b, values[HEADER_STYLE], &id));
    }
    /* Its rows, each one's cells, and the caption only before or after them. */
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    const size_t first_row =
        litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS);
    bool caption = false, caption_closed = false;
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle paragraph;
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &paragraph));
        if (left_out(b, paragraph))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info p;
        TRY(litryn_authored_result_node(b->request->authored, paragraph, &p));
        if (p.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        /* A row alone on its lines stands directly in the body; others in a paragraph. */
        const bool direct = p.kind != LITRYN_AUTHORED_PARAGRAPH;
        for (size_t k = 0; k < (direct ? 1 : p.child_count); ++k)
        {
            litryn_authored_handle child = paragraph;
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            if (!direct)
            {
                TRY(litryn_authored_result_child(b->request->authored, paragraph, k, &child));
            }
            bool blank = false;
            TRY(litryn_typography_table_blank(b, child, &blank));
            if (blank)
            {
                continue;
            }
            litryn_authored_node_info c;
            TRY(litryn_authored_result_node(b->request->authored, child, &c));
            litryn_authored_construct_info construct = {0};
            bool problem = false;
            if (c.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
                TRY(stands_as_bytes(b, child, &problem));
            }
            if (problem && construct.core_form != LITRYN_AUTHORED_CORE_ROW)
            {
                continue;
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_CAPTION)
            {
                if (caption)
                {
                    return structure_error(b, child);
                }
                caption = true;
                caption_closed = table.rows != 0;
                continue;
            }
            if (construct.core_form != LITRYN_AUTHORED_CORE_ROW || caption_closed)
            {
                return structure_error(b, child);
            }
            litryn_table_part row = {
                .table = litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLES),
                .row = SIZE_MAX,
                .ordinal = table.rows,
                .problem = problem,
                .min_height = zero};
            TRY(problem ? LITRYN_OK : table_row_cells(b, child, &row));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            TRY(table_place_row(b, &table, &row, child));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
    }
    if (!table.rows)
    {
        return structure_error(b, node);
    }
    for (unsigned k = 0; k < 2; ++k)
    {
        const litryn_authored_handle h = values[k ? FOOTER_ROWS : HEADER_ROWS];
        if (litryn_authored_handle_is_valid(h))
        {
            TRY(litryn_typography_table_integer(b, h, table.rows,
                                                k ? &table.footer_rows : &table.header_rows));
            if (table.header_rows + table.footer_rows > table.rows)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
    }
    if (litryn_authored_handle_is_valid(values[COLUMN_WIDTHS]) && table.columns)
    {
        litryn_authored_handle list;
        TRY(named_list(b, values[COLUMN_WIDTHS], &list));
        litryn_authored_node_info l;
        TRY(litryn_authored_result_node(b->request->authored, list, &l));
        bool library = false;
        if (l.kind == LITRYN_AUTHORED_SYMBOL && !own_issue(l))
        {
            TRY(library_widths(b, list, &table, &library));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        /* A library's list is read in its own bytes; the document's here, one width written
         * without brackets the list of it alone. */
        litryn_authored_list listed;
        TRY(litryn_authored_list_read(b->request->authored, list, &listed));
        if (!library && !listed.bare && own_issue(l))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, list,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (!library && listed.count != table.columns)
        {
            /* One width a column. */
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, list,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_table_width *widths = NULL;
        if (!library)
        {
            TRY(table_widths(b, &table, &widths));
        }
        for (size_t k = 0; !library && k < listed.count; ++k)
        {
            litryn_authored_handle item = litryn_authored_handle_null();
            TRY(litryn_authored_list_item(b->request->authored, &listed, k, &item));
            TRY(table_width(b, item, true, &widths[k]));
        }
    }
    /* Its own box: fill, the outer stroke and corner, its options over its style's. */
    if (litryn_authored_handle_is_valid(values[STYLE]))
    {
        out->own_style = values[STYLE];
    }
    out->table_kind = 1; /* Before its style's composition (litryn_typography_scope_composition). */
    TRY(litryn_typography_collect_for(b, "table", 0, "", node, out->own_style,
                                      &out->paragraph_defaults, &out->paragraph_style, NULL));
    TRY(litryn_typography_indent_after_of(b, node, "table", 0, "", out->own_style, NULL, out));
    const litryn_authored_handle own[3] = {values[FILL], values[STROKE], values[CORNER]};
    for (size_t k = 0; k < 3; ++k)
    {
        if (litryn_authored_handle_is_valid(own[k]))
        {
            TRY(litryn_typography_box_own(b, out, (unsigned)k, own[k]));
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER);
    TRY(litryn_typography_box_read(b, out, NULL, LITRYN_TYPOGRAPHY_BOX_TABLE, NULL, &table.box));
    out->box_set = 0;
    if (litryn_authored_handle_is_valid(values[ALTERNATE_FILL]))
    {
        /* Every other body row's fill: a fill as `fill` is read. */
        const litryn_authored_handle kept = out->box[LITRYN_PUBLISHING_BOX_FILL];
        const unsigned library = out->box_library;
        out->box[LITRYN_PUBLISHING_BOX_FILL] = values[ALTERNATE_FILL];
        out->box_set = 1u << LITRYN_PUBLISHING_BOX_FILL;
        out->box_library = 0;
        const litryn_result read = litryn_typography_box_read(
            b, out, NULL, LITRYN_TYPOGRAPHY_BOX_PLAIN, NULL, &table.alternate);
        out->box[LITRYN_PUBLISHING_BOX_FILL] = kept;
        out->box_library = library;
        out->box_set = 0;
        TRY(read);
        table.alternating = true;
    }
    b->header_style = values[HEADER_STYLE];
    b->header_style_id = "";
    return table_finish(b, &table, first_row, out);
}

/* Table `at`'s `cell-inset`, which a cell keeps on each side its own inset leaves out. */
static const litryn_quantity_length *table_inset(const builder *b, size_t at)
{
    const litryn_table *table =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLES, at);
    return table->cell_inset;
}

/* Whether `for: \\cell` styles apply here: then a row's bare cells, written between `|` with no
 * \\cell, take them as a written cell does (LANGUAGE §8). */
static litryn_result cell_styled(builder *b, bool *out)
{
    *out = false;
    if (!b->request->publishing)
    {
        return LITRYN_OK;
    }
    size_t count = 0; /* Counted only. */
    TRY(litryn_publishing_for_styles(b->request->publishing, "cell", 0, "", NULL, 0, &count));
    *out = count != 0;
    return LITRYN_OK;
}

/* Row part `at`'s bare cells' box and inset: one record its bare cells share, read from the
 * `for: \\cell` styles alone (their text and paragraph properties are each bare paragraph's:
 * litryn_typography_bare_cell). The row's own shape `out` and its candidates are left as they were.
 */
static litryn_result bare_cells(builder *b, size_t at, shape *out)
{
    TRY(cell_styled(b, &b->bare_styled));
    if (!b->bare_styled)
    {
        return LITRYN_OK;
    }
    const shape kept = *out;
    const size_t candidates = b->candidates.length;
    out->box_set = 0;
    out->box_library = 0;
    litryn_publishing_paragraph unused = {0};
    litryn_result r =
        litryn_typography_collect_for_id(b, "cell", 0, "", litryn_authored_handle_null(),
                                         litryn_authored_handle_null(), NULL, &unused, NULL, NULL);
    const litryn_table_part *row =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, at);
    litryn_table_part cell = {.table = row->table, .row = at, .cell = true, .row_span = 1};
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    cell.inset = (out->box_set & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    if (r == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        r = litryn_typography_box_read(b, out, NULL, LITRYN_TYPOGRAPHY_BOX_PLAIN,
                                       table_inset(b, cell.table), &cell.box);
    }
    *out = kept;
    b->candidates.length = candidates;
    TRY(r);
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, &cell));
    litryn_table_part *made =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, at);
    made->bare = litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS);
    return LITRYN_OK;
}

/* A paragraph standing directly in a row's body outside any \\cell, a bare cell's (LANGUAGE §8):
 * with `for: \\cell` styles, their text and paragraph properties over its row's, as a written
 * cell takes them; its box is its row's bare record (bare_cells). */
litryn_result litryn_typography_bare_cell(builder *b, litryn_authored_handle node, shape *out)
{
    if (!b->row || !b->bare_styled || b->parent >= litryn_typography_store_count(b->result->store))
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *parent = litryn_typography_made(b->result->store, b->parent);
    if (parent->identity.domain != LITRYN_FLOW_AUTHORED ||
        !litryn_authored_handle_equal(parent->owner, b->row_body))
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < out->info.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(b->request->authored, node, i, &child));
        litryn_authored_node_info c;
        TRY(litryn_authored_result_node(b->request->authored, child, &c));
        litryn_authored_construct_info construct = {0};
        bool problem = false;
        if (c.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
            TRY(stands_as_bytes(b, child, &problem));
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_CELL && !problem)
        {
            return LITRYN_OK; /* A written cell's paragraph: the cell takes them. */
        }
    }
    TRY(litryn_typography_collect_for(b, "cell", 0, "", node, litryn_authored_handle_null(),
                                      &out->paragraph_defaults, &out->paragraph_style, NULL));
    out->box_set = 0; /* Its row's bare record draws its box. */
    out->paragraph = out->container = true;
    return LITRYN_OK;
}

/* The box a row has where it writes none: below a table's last header row, the header's edge. */
static litryn_typography_box_look header_look(const litryn_table *table,
                                              const litryn_table_part *row)
{
    return row->header && row->ordinal + 1 == table->header_rows ? LITRYN_TYPOGRAPHY_BOX_HEADER
                                                                 : LITRYN_TYPOGRAPHY_BOX_PLAIN;
}

/* The part of the table's next row to be entered, past those that are problems: SIZE_MAX
 * where none is left. */
static size_t next_row(builder *b, const litryn_table *table)
{
    while (b->rows_seen < table->rows)
    {
        const size_t at = table->first_row + b->rows_seen++;
        const litryn_table_part *row =
            litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, at);
        if (!row->problem)
        {
            return at;
        }
    }
    return SIZE_MAX;
}

/* \\row(fill, stroke, min-height, style){cells}: its style, else for a header row the table's
 * `header-style`, gives its cells text and paragraph properties and the row its box. */
litryn_result litryn_typography_collect_row(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"fill", "stroke", "min-height", "style", NULL};
    litryn_authored_handle values[4];
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->table >= litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLES))
    {
        return structure_error(b, node);
    }
    const litryn_table *table =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLES, b->table);
    const size_t at = next_row(b, table);
    if (at == SIZE_MAX)
    {
        return structure_error(b, node);
    }
    litryn_table_part *row =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, at);
    if (litryn_authored_handle_is_valid(values[2]))
    {
        TRY(litryn_typography_box_length(b, values[2], false, &row->min_height));
    }
    out->own_style = litryn_authored_handle_is_valid(values[3]) ? values[3]
                     : row->header                              ? b->header_style
                                                                : litryn_authored_handle_null();
    TRY(litryn_typography_collect_for(b, "row", 0, "", node, out->own_style,
                                      &out->paragraph_defaults, &out->paragraph_style,
                                      out->look_set));
    for (size_t k = 0; k < 2; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(litryn_typography_box_own(b, out, (unsigned)k, values[k]));
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE);
    litryn_paragraph_box box;
    TRY(litryn_typography_box_read(b, out, NULL, header_look(table, row), NULL, &box));
    out->box_set = 0;
    row = litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, at);
    row->box = box;
    out->look.bold = row->header;
    TRY(bare_cells(b, at, out));
    /* Its `|` separators, which count its cells as typography reaches them. */
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    litryn_vector_clear(&b->separators);
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &child));
        if (left_out(b, child))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info c;
        TRY(litryn_authored_result_node(b->request->authored, child, &c));
        if (c.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            TRY(litryn_vector_append(&b->separators, &child, 1));
        }
    }
    b->row = at + 1;
    b->row_body = out->body;
    b->cell_ordinal = 0;
    out->style = out->paragraph = out->container = true;
    out->table_kind = 2;
    out->table_part = (uint32_t)(at + 1); /* Below UINT32_MAX: litryn_typography_collect_table. */
    return LITRYN_OK;
}

/* \\cell(span, fill, stroke, corner, inset, vertical-align, style, row-span, rotation, and its
 * paragraphs' properties){blocks}. */
litryn_result litryn_typography_collect_cell(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"span",           "fill",  "stroke",   "corner",   "inset",
                                       "vertical-align", "style", "row-span", "rotation", NULL};
    litryn_authored_handle values[9];
    /* Its paragraphs' text, paragraph and composition properties among its own options, as an
     * item's (LANGUAGE §6 step 1); its box options are the cell's own box, never a paragraph
     * box (the box read below takes them and clears the shape's). */
    out->own_classes =
        OWN_TEXT | (1u << LITRYN_PROPERTY_PARAGRAPH) | (1u << LITRYN_PROPERTY_COMPOSITION);
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    unsigned char turn = 0;
    if (litryn_authored_handle_is_valid(values[8]))
    {
        /* `rotation: 0deg | 90deg | 180deg | 270deg` (LANGUAGE §8), counter-clockwise; any
         * other angle is refused where written. */
        litryn_quantity_evaluation q;
        TRY(litryn_typography_evaluate_named(b, values[8], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_ANGLE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[8],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        const litryn_quantity_rational angle = q.value.as.angle;
        if (angle.denominator != 1 || (angle.negative && angle.numerator) || angle.numerator % 90 ||
            angle.numerator > 270)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[8],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        turn = (unsigned char)(angle.numerator / 90);
    }
    if (!b->row ||
        b->row > litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS))
    {
        return structure_error(b, node);
    }
    const litryn_table_part *row = litryn_typography_record_making(
        b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, b->row - 1);
    litryn_table_part cell = {.table = row->table,
                              .row = b->row - 1,
                              .ordinal = b->cell_ordinal,
                              .cell = true,
                              .row_span = 1,
                              .turn = turn};
    if (litryn_authored_handle_is_valid(values[7]))
    {
        /* Its rows from its own: within the table, and within its header, body or footer rows
         * (LANGUAGE §8: rows never split, so a group of rows spanned moves as one). */
        const litryn_table *table =
            litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLES, row->table);
        unsigned rows = 1;
        TRY(litryn_typography_table_integer(b, values[7], UINT_MAX, &rows));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        const unsigned at = row->ordinal, end = rows <= table->rows - at ? at + rows : 0;
        const unsigned body = table->header_rows, foot = table->rows - table->footer_rows;
        if (!rows || !end || (at < body && end > body) || (at < foot && end > foot))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[7],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        cell.row_span = rows;
    }
    if (litryn_authored_handle_is_valid(values[5]))
    {
        static const char *const aligns[] = {"top", "center", "bottom", NULL};
        TRY(table_word(b, values[5], aligns, &cell.vertical_align));
    }
    out->own_style = values[6];
    TRY(litryn_typography_collect_for(b, "cell", 0, "", node, out->own_style,
                                      &out->paragraph_defaults, &out->paragraph_style, NULL));
    for (size_t k = 0; k < 4; ++k)
    {
        if (litryn_authored_handle_is_valid(values[1 + k]))
        {
            TRY(litryn_typography_box_own(b, out, (unsigned)k, values[1 + k]));
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    cell.inset = (out->box_set & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    TRY(litryn_typography_box_read(b, out, NULL, LITRYN_TYPOGRAPHY_BOX_PLAIN,
                                   table_inset(b, cell.table), &cell.box));
    out->box_set = 0;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, &cell));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 3;
    out->table_part =
        (uint32_t)litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS);
    return LITRYN_OK;
}

/* Generated tables (LANGUAGE §8, §9): doc.table, doc.row and doc.cell, read from their
 * Content's settings into the records an authored table's readers make, with the same defaults
 * and admission, so that both lay out, paint and tag alike. */

/* Whether generated Content holds no text: only spaces, tabs and line breaks, through sequences,
 * presentation and links, or an empty forwarded input. */
static litryn_result native_blank(builder *b, const litryn_content_value *value,
                                  litryn_content_handle node, bool *blank)
{
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, b->result->allocator, sizeof(node),
                           _Alignof(litryn_content_handle)));
    litryn_result status = litryn_vector_append(&stack, &node, 1);
    *blank = true;
    while (status == LITRYN_OK && *blank && stack.length)
    {
        const litryn_content_handle at =
            ((const litryn_content_handle *)stack.data)[--stack.length];
        litryn_content_node info;
        status = litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1);
        if (status == LITRYN_OK)
        {
            status = litryn_content_inspect(value, at, &info);
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        if (info.kind == LITRYN_CONTENT_TEXT)
        {
            const unsigned char *bytes;
            size_t length;
            status = litryn_content_bytes(value, at, &bytes, &length);
            for (size_t i = 0; status == LITRYN_OK && i < length && *blank; ++i)
            {
                *blank =
                    bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\n' || bytes[i] == '\r';
            }
        }
        else if (info.kind == LITRYN_CONTENT_AUTHORED)
        {
            litryn_authored_node_info content;
            status = b->request->authored
                         ? litryn_authored_result_node(b->request->authored, info.reference.content,
                                                       &content)
                         : LITRYN_ERROR_INVALID_ARGUMENT;
            *blank = status == LITRYN_OK && content.child_count == 0;
        }
        else if (info.kind == LITRYN_CONTENT_SEQUENCE || info.kind == LITRYN_CONTENT_STRONG ||
                 info.kind == LITRYN_CONTENT_EMPHASIS || info.kind == LITRYN_CONTENT_STRIKE ||
                 info.kind == LITRYN_CONTENT_STYLE || info.kind == LITRYN_CONTENT_LINK ||
                 info.kind == LITRYN_CONTENT_FORWARD || info.kind == LITRYN_CONTENT_CELL ||
                 info.kind == LITRYN_CONTENT_NOBREAK)
        {
            for (size_t i = 0; status == LITRYN_OK && i < info.child_count; ++i)
            {
                litryn_content_handle child;
                status = litryn_content_child(value, at, i, &child);
                if (status == LITRYN_OK)
                {
                    status = litryn_vector_append(&stack, &child, 1);
                }
            }
        }
        else
        {
            *blank = false;
        }
    }
    litryn_vector_destroy(&stack);
    return status;
}

litryn_result litryn_typography_build_cell(builder *b, const litryn_content_value *value,
                                           litryn_content_handle node, size_t edge, bool *blank)
{
    b->cell_ordinal = edge < UINT_MAX ? (unsigned)edge : UINT_MAX;
    litryn_vector_clear(&b->separators);
    TRY(native_blank(b, value, node, blank));
    b->cell_blank = *blank;
    return LITRYN_OK;
}

/* A table's `width` or a column's: a positive length, a percentage, or a column's `fr` share. */
static litryn_result native_width(builder *b, const litryn_content_setting *s, bool column,
                                  litryn_table_width *out)
{
    if (s->kind == LITRYN_CONTENT_SETTING_FR)
    {
        if (!column)
        {
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        out->kind = 2;
        out->share = s->quantity.as.scalar;
        return LITRYN_OK;
    }
    if (s->kind == LITRYN_CONTENT_SETTING_QUANTITY && s->quantity.kind == LITRYN_QUANTITY_RATIO)
    {
        const litryn_quantity_rational r = s->quantity.as.ratio;
        if (r.negative || !r.numerator || r.numerator > r.denominator)
        {
            /* Past 100% or not above zero: a length's reading refuses it, as in source. */
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
        out->kind = 1;
        out->share = r;
        return LITRYN_OK;
    }
    out->kind = 0;
    return litryn_typography_native_length(b, s, true, &out->length);
}

/* A row's cells: each value of its body one cell, a doc.cell with its spans, any other a bare cell
 * of span 1, empty when it holds no text. */
static litryn_result native_row_cells(builder *b, const litryn_content_value *value,
                                      litryn_content_handle row, litryn_table_part *out)
{
    litryn_content_node info;
    TRY(litryn_content_inspect(value, row, &info));
    out->cells = 0;
    out->first_cell =
        litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_CELLS);
    for (size_t i = 0; i < info.child_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_handle cell;
        litryn_content_node c;
        TRY(litryn_content_child(value, row, i, &cell));
        TRY(litryn_content_inspect(value, cell, &c));
        unsigned span = 1, row_span = 1;
        if (c.kind == LITRYN_CONTENT_CELL)
        {
            const native_option o = {value, cell};
            litryn_content_setting s;
            if (litryn_typography_native_find(&o, "span", &s))
            {
                TRY(litryn_typography_native_integer(b, &s, UINT_MAX, &span));
            }
            if (litryn_typography_native_find(&o, "row-span", &s))
            {
                TRY(litryn_typography_native_integer(b, &s, UINT_MAX, &row_span));
            }
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            if (!span || !row_span)
            {
                return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
        }
        bool blank = false;
        if (c.kind != LITRYN_CONTENT_CELL)
        {
            TRY(native_blank(b, value, cell, &blank));
        }
        TRY(row_cell(b, out, span, row_span, blank, litryn_authored_handle_null()));
    }
    return LITRYN_OK;
}

/* A setting's name, held whole in the builder's names, or a refusal when it is not a name. */
static litryn_result native_name(builder *b, const litryn_content_setting *s, const char **out)
{
    if (s->kind != LITRYN_CONTENT_SETTING_SYMBOL)
    {
        return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    return litryn_held_text_hold(&b->names, s->text, s->text_length, out);
}

/* Which of a box's own options (by `keys`) a generated element writes. */
static litryn_result native_box_set(builder *b, const native_option *o, native_box *box)
{
    box->option = o;
    box->set = 0;
    for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
    {
        size_t below = 0;
        bool whole = false;
        if (box->keys[k])
        {
            TRY(litryn_typography_native_below(b, o, box->keys[k], &below, &whole));
        }
        box->set |= below || whole ? 1u << k : 0u;
    }
    return LITRYN_OK;
}

/* doc.table (litryn_typography_collect_table). */
litryn_result litryn_typography_native_table(builder *b, const litryn_content_value *value,
                                             litryn_content_handle node, litryn_content_node info,
                                             shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    if (litryn_typography_native_find(&o, "anchor", &s))
    {
        /* `above`, a table's own place (LANGUAGE §5); the others are refused, unplaced. */
        static const char *const anchors[] = {"above",   "inline", "top",  "bottom",
                                              "outside", "inside", "free", NULL};
        unsigned char anchor = 0;
        TRY(litryn_typography_native_choice(b, &s, anchors, &anchor));
        if (anchor)
        {
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED);
        }
    }
    if (!b->request->publishing)
    {
        return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_table table = {.width_share = {1, 1, false},
                          .width = zero,
                          .cell_inset = {zero, zero, zero, zero},
                          .align = 1}; /* Centred in its column, as a figure and an equation. */
    table.cell_inset[0] = table.cell_inset[2] =
        (litryn_quantity_length){.absolute = {1, 36, false}, .em = {0, 1, false}};
    table.cell_inset[1] = table.cell_inset[3] =
        (litryn_quantity_length){.absolute = {1, 18, false}, .em = {0, 1, false}};
    /* Its nudge, as \\table's. */
    TRY(litryn_typography_generated_nudge(b, value, node, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    table.nudged = out->object_nudged;
    table.nudge[0] = out->object_nudge[0];
    table.nudge[1] = out->object_nudge[1];
    out->object_nudged = false;
    if (litryn_typography_native_find(&o, "width", &s))
    {
        litryn_table_width w = {0};
        TRY(native_width(b, &s, false, &w));
        table.width_kind = w.kind == 1 ? 2 : 1;
        table.width = w.length;
        table.width_share = w.share;
    }
    size_t below = 0;
    bool whole = false;
    TRY(litryn_typography_native_below(b, &o, "cell-inset", &below, &whole));
    if (below || whole)
    {
        static const char *const sides[4] = {"top", "right", "bottom", "left"};
        TRY(litryn_typography_native_parts(b, &o, "cell-inset", sides, table.cell_inset));
    }
    if (litryn_typography_native_find(&o, "align", &s))
    {
        TRY(litryn_typography_native_align(b, &s, &table.align));
    }
    if (litryn_typography_native_find(&o, "span", &s))
    {
        if (litryn_typography_native_word(&s, "all"))
        {
            table.span = LITRYN_PUBLISHING_SPAN_ALL;
        }
        else
        {
            unsigned n = 0;
            TRY(litryn_typography_native_integer(b, &s, LITRYN_PUBLISHING_COLUMNS_MAX, &n));
            if (n < 2)
            {
                return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            table.span = n;
        }
    }
    static const char *const rules[2] = {"row-rule", "column-rule"};
    for (size_t k = 0; k < 2; ++k)
    {
        TRY(litryn_typography_native_below(b, &o, rules[k], &below, &whole));
        if (below || whole)
        {
            litryn_publishing_graphic one = {
                .id = "",
                .page_id = "",
                .shape = SIZE_MAX,
                .kind = LITRYN_PUBLISHING_RECTANGLE,
                .lengths = {
                    [4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                           .em = {0, 1, false}}}};
            litryn_publishing_parts parts = {0};
            TRY(litryn_typography_native_line(b, &o, rules[k], &one, &parts));
            litryn_publishing_stroke_edge *edge = &table.rules[k];
            *edge = (litryn_publishing_stroke_edge){.line = parts.line.line};
            edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
            edge->line.rgb =
                (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
            edge->line.ink = one.stroke_ink;
            edge->line.gradient = parts.gradients.stroke;
            edge->line.width = one.lengths[4];
            *(k ? &table.column_rule : &table.row_rule) = edge->line.painted;
        }
    }
    const char *header_style = "";
    if (litryn_typography_native_find(&o, "header-style", &s))
    {
        TRY(native_name(b, &s, &header_style));
    }
    /* Its rows, each one's cells; admission put a caption only first or last. */
    const size_t first_row =
        litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS);
    for (size_t i = 0; i < info.child_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_handle child;
        litryn_content_node c;
        TRY(litryn_content_child(value, node, i, &child));
        TRY(litryn_content_inspect(value, child, &c));
        if (c.kind != LITRYN_CONTENT_ROW)
        {
            continue;
        }
        litryn_table_part row = {
            .table = litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLES),
            .row = SIZE_MAX,
            .ordinal = table.rows,
            .min_height = zero};
        TRY(native_row_cells(b, value, child, &row));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(table_place_row(b, &table, &row, litryn_authored_handle_null()));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (!table.rows)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    static const char *const counts[2] = {"header-rows", "footer-rows"};
    for (unsigned k = 0; k < 2; ++k)
    {
        if (litryn_typography_native_find(&o, counts[k], &s))
        {
            TRY(litryn_typography_native_integer(b, &s, table.rows,
                                                 k ? &table.footer_rows : &table.header_rows));
            if (table.header_rows + table.footer_rows > table.rows)
            {
                return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
        }
    }
    TRY(litryn_typography_native_below(b, &o, "column-widths", &below, &whole));
    if (below)
    {
        if (below != table.columns)
        {
            return litryn_typography_native_refuse(
                b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE); /* One a column. */
        }
        litryn_table_width *widths = NULL;
        TRY(table_widths(b, &table, &widths));
        for (unsigned k = 0; k < table.columns; ++k)
        {
            char key[LITRYN_CONTENT_SETTING_KEY_BYTES];
            (void)snprintf(key, sizeof(key), "column-widths.%u", k + 1);
            if (!litryn_typography_native_find(&o, key, &s))
            {
                return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            TRY(native_width(b, &s, true, &widths[k]));
        }
    }
    const char *style = "";
    if (litryn_typography_native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, &style));
    }
    out->table_kind = 1; /* Before its style's composition (litryn_typography_scope_composition). */
    TRY(litryn_typography_collect_for_id(b, "table", 0, "", litryn_authored_handle_null(),
                                         litryn_authored_handle_null(), style,
                                         &out->paragraph_defaults, &out->paragraph_style, NULL));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER);
    native_box own = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill",
                               [LITRYN_PUBLISHING_BOX_STROKE] = "stroke",
                               [LITRYN_PUBLISHING_BOX_CORNER] = "corner"}};
    TRY(native_box_set(b, &o, &own));
    TRY(litryn_typography_box_read(b, out, &own, LITRYN_TYPOGRAPHY_BOX_TABLE, NULL, &table.box));
    out->box_set = 0;
    if (litryn_typography_native_find(&o, "alternate-fill", &s))
    {
        /* Every other body row's fill, read as `fill` is. */
        native_box alternate = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "alternate-fill"}};
        TRY(native_box_set(b, &o, &alternate));
        TRY(litryn_typography_box_read(b, out, &alternate, LITRYN_TYPOGRAPHY_BOX_PLAIN, NULL,
                                       &table.alternate));
        table.alternating = true;
    }
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_TABLE;
    if (litryn_typography_native_find(&o, "id", &s))
    {
        TRY(litryn_held_text_hold(&b->names, s.text, s.text_length, &out->semantic_label));
    }
    b->header_style = litryn_authored_handle_null();
    b->header_style_id = header_style;
    return table_finish(b, &table, first_row, out);
}

/* doc.row (litryn_typography_collect_row): its style, else for a header row the table's
 * `header-style`. */
litryn_result litryn_typography_native_row(builder *b, const litryn_content_value *value,
                                           litryn_content_handle node, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    if (b->table >= litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLES))
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    const litryn_table *table =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLES, b->table);
    const size_t at = next_row(b, table);
    if (at == SIZE_MAX)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    litryn_table_part *row =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, at);
    if (litryn_typography_native_find(&o, "min-height", &s))
    {
        TRY(litryn_typography_native_length(b, &s, false, &row->min_height));
    }
    const char *style = "";
    if (litryn_typography_native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, &style));
    }
    else if (row->header)
    {
        style = b->header_style_id ? b->header_style_id : "";
    }
    TRY(litryn_typography_collect_for_id(
        b, "row", 0, "", litryn_authored_handle_null(), litryn_authored_handle_null(), style,
        &out->paragraph_defaults, &out->paragraph_style, out->look_set));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE);
    native_box own = {
        .keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill", [LITRYN_PUBLISHING_BOX_STROKE] = "stroke"}};
    TRY(native_box_set(b, &o, &own));
    litryn_paragraph_box box;
    TRY(litryn_typography_box_read(b, out, &own, header_look(table, row), NULL, &box));
    out->box_set = 0;
    row = litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, at);
    row->box = box;
    out->look.bold = row->header;
    /* Its bare cells, those a script gives no doc.cell, share one record as a source row's. */
    TRY(bare_cells(b, at, out));
    litryn_vector_clear(&b->separators);
    b->row = at + 1;
    b->row_body = litryn_authored_handle_null();
    b->cell_ordinal = 0;
    out->style = out->paragraph = out->container = true;
    out->table_kind = 2;
    out->table_part = (uint32_t)(at + 1);
    return LITRYN_OK;
}

/* doc.cell (litryn_typography_collect_cell): `rotation` is a Lua number of degrees, as Lua has no
 * angle unit. */
litryn_result litryn_typography_native_cell(builder *b, const litryn_content_value *value,
                                            litryn_content_handle node, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    unsigned char turn = 0;
    if (litryn_typography_native_find(&o, "rotation", &s))
    {
        /* Lua has no angle unit: a generated cell's plain number is its turn in degrees. */
        if (s.quantity.kind != LITRYN_QUANTITY_ANGLE && s.quantity.kind != LITRYN_QUANTITY_SCALAR)
        {
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
        const litryn_quantity_rational angle =
            s.quantity.kind == LITRYN_QUANTITY_ANGLE ? s.quantity.as.angle : s.quantity.as.scalar;
        if (angle.denominator != 1 || (angle.negative && angle.numerator) || angle.numerator % 90 ||
            angle.numerator > 270)
        {
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        turn = (unsigned char)(angle.numerator / 90);
    }
    if (!b->row ||
        b->row > litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS))
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    const litryn_table_part *row = litryn_typography_record_making(
        b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, b->row - 1);
    litryn_table_part cell = {.table = row->table,
                              .row = b->row - 1,
                              .ordinal = b->cell_ordinal,
                              .cell = true,
                              .row_span = 1,
                              .turn = turn};
    if (litryn_typography_native_find(&o, "row-span", &s))
    {
        const litryn_table *table =
            litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLES, row->table);
        unsigned rows = 1;
        TRY(litryn_typography_native_integer(b, &s, UINT_MAX, &rows));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        const unsigned at = row->ordinal, end = rows <= table->rows - at ? at + rows : 0;
        const unsigned body = table->header_rows, foot = table->rows - table->footer_rows;
        if (!rows || !end || (at < body && end > body) || (at < foot && end > foot))
        {
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        cell.row_span = rows;
    }
    if (litryn_typography_native_find(&o, "vertical-align", &s))
    {
        static const char *const aligns[] = {"top", "center", "bottom", NULL};
        TRY(litryn_typography_native_choice(b, &s, aligns, &cell.vertical_align));
    }
    const char *style = "";
    if (litryn_typography_native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, &style));
    }
    TRY(litryn_typography_collect_for_id(b, "cell", 0, "", litryn_authored_handle_null(),
                                         litryn_authored_handle_null(), style,
                                         &out->paragraph_defaults, &out->paragraph_style, NULL));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    native_box own = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill",
                               [LITRYN_PUBLISHING_BOX_STROKE] = "stroke",
                               [LITRYN_PUBLISHING_BOX_CORNER] = "corner",
                               [LITRYN_PUBLISHING_BOX_INSET] = "inset"}};
    TRY(native_box_set(b, &o, &own));
    cell.inset = ((out->box_set | own.set) & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    TRY(litryn_typography_box_read(b, out, &own, LITRYN_TYPOGRAPHY_BOX_PLAIN,
                                   table_inset(b, cell.table), &cell.box));
    out->box_set = 0;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, &cell));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 3;
    out->table_part =
        (uint32_t)litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS);
    return LITRYN_OK;
}

/* A generated row's bare cell, its child that is no doc.cell (LANGUAGE §8): with `for: \\cell`
 * styles, their text and paragraph properties over its row's, as a source row's bare cell takes
 * them (litryn_typography_bare_cell); its box is its row's bare record. */
litryn_result litryn_typography_native_bare_cell(builder *b, litryn_content_node info,
                                                 size_t parent, shape *out)
{
    const litryn_typography_context *up = litryn_typography_made(b->result->store, parent);
    if (!b->bare_styled || b->cell_blank || info.kind == LITRYN_CONTENT_CELL || out->paragraph ||
        up->table_kind != 2 || up->identity.domain == LITRYN_FLOW_AUTHORED ||
        b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const litryn_authored_handle none = litryn_authored_handle_null();
    TRY(litryn_typography_collect_for(b, "cell", 0, "", none, none, &out->paragraph_defaults,
                                      &out->paragraph_style, NULL));
    out->box_set = 0; /* Its row's bare record draws its box. */
    out->paragraph = out->container = true;
    return LITRYN_OK;
}
