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
 * after them; a row's body its cells, separated by `|`, each its text or exactly one \\cell. A row
 * is read where it is entered, its cells first, so that its spans are known before any of them is
 * built. The table reads ahead only its first row with cells, which gives its columns, and that it
 * has the header and footer rows it writes; a row, whether its footer rows begin with it; and a
 * cell spanning rows, whether it has those. */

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

static const char *const object_aligns[] = {"start",  "center", "end",   "outside",
                                            "inside", "left",   "right", NULL};

const char *litryn_typography_align_word(unsigned align)
{
    return object_aligns[align];
}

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
    litryn_authored_origin whole;
    TRY(litryn_authored_result_whole(authored, value, &whole));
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

/* Whether a value is a percentage above 0 and at most 100%, then `out`. */
litryn_result litryn_typography_share(builder *b, litryn_authored_handle value, bool *given,
                                      litryn_quantity_rational *out)
{
    litryn_quantity_evaluation q;
    TRY(litryn_typography_evaluate_named(b, value, &q));
    *given = q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_RATIO &&
             !q.value.as.ratio.negative && q.value.as.ratio.numerator &&
             q.value.as.ratio.numerator <= q.value.as.ratio.denominator;
    if (*given)
    {
        *out = q.value.as.ratio;
    }
    return LITRYN_OK;
}

/* One width: a nonnegative length, a percentage (of the table's width for a column, of the
 * column's measure for the table), or for a column `fr` parts. */
static litryn_result table_width(builder *b, litryn_authored_handle value, bool column,
                                 litryn_table_column *out)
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
    bool share = false;
    TRY(litryn_typography_share(b, value, &share, &out->share));
    out->kind = share ? 1 : 0;
    return share ? LITRYN_OK : litryn_typography_box_length(b, value, true, &out->length);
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
    TRY(litryn_typography_box_line(b, value, BOX_LINE, &one, &parts));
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
 * only layout whitespace around it, its span; any other part is a cell of span 1. `ahead`: every
 * cell is read as one that is a problem is, whether it is or not. */
static litryn_result table_row_cells(builder *b, litryn_authored_handle row, bool ahead,
                                     litryn_table_part *out)
{
    litryn_authored_handle body;
    TRY(table_body(b, row, &body));
    if (!litryn_authored_handle_is_valid(body))
    {
        return structure_error(b, row);
    }
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, body, &n));
    unsigned span = 1;
    unsigned row_span = 1;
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
            if (c.issue_count)
            {
                return structure_error(b, child); /* A blank line between bare cells. */
            }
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
                TRY(table_cell_span(b, part, problem || ahead, &span, &row_span));
                if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
                {
                    return LITRYN_OK;
                }
                continue;
            }
            bool blank = false;
            TRY(litryn_authored_blank_text(b->request->source, b->request->source_id,
                                           b->request->authored, part, &blank));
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
 * table's `columns`, spans counted, or the row is refused at `subject` (LANGUAGE §8). What is held
 * of the columns is a row's cells and those spanning rows, never a record a column. A row that is a
 * `problem` has no cells to judge. */
static litryn_result table_place_row(builder *b, unsigned columns, litryn_table_part *row,
                                     bool problem, litryn_authored_handle subject)
{
    const unsigned at = b->rows.entered;
    const litryn_table_spanned *down = b->spanned[b->rows.spanned].data;
    const size_t count = b->spanned[b->rows.spanned].length;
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
        fits = span <= UINT_MAX - column && column + span <= (n < count ? down[n].column : columns);
        column += fits ? span : 0;
    }
    if (!fits || (!problem && column != columns))
    {
        /* Rows with different column counts, spans counted, a row's cells beside the cells
         * spanning into it (LANGUAGE §8). */
        return refuse(b, LITRYN_TYPOGRAPHY_ROW_COLUMNS, subject, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* The next row's: those still spanning past this row and this row's own, in column order. */
    litryn_vector *next = &b->spanned[!b->rows.spanned];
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
    return LITRYN_OK;
}

static litryn_result native_row_cells(builder *b, const litryn_content_value *value,
                                      litryn_content_handle row, litryn_table_part *out);

/* A row of the table entered: a written one's node, and whether it is a problem, or one a script
 * made. */
typedef struct table_row
{
    litryn_authored_handle node;
    litryn_content_handle made;
    bool problem;
} table_row;

static litryn_result next_made(builder *b, litryn_typography_row_place *place, table_row *out,
                               bool *found)
{
    const litryn_content_value *value = b->table_value;
    litryn_content_node table;
    TRY(litryn_content_inspect(value, b->table_made, &table));
    while (!*found && place->child < table.child_count)
    {
        litryn_content_node c;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_content_child(value, b->table_made, place->child++, &out->made));
        TRY(litryn_content_inspect(value, out->made, &c));
        *found = c.kind == LITRYN_CONTENT_ROW;
    }
    return LITRYN_OK;
}

/* What stands in the body of the written table entered at `place`, directly, as a row alone on its
 * lines does, or in a paragraph there, and `place` past it; *found false at the body's end. */
static litryn_result next_part(builder *b, litryn_typography_row_place *place,
                               litryn_authored_handle *node, litryn_authored_kind *kind,
                               bool *found)
{
    const litryn_authored_result *authored = b->request->authored;
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(authored, b->table_body, &body));
    *found = place->child < body.child_count;
    *kind = body.kind;
    if (!*found)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info c;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_child(authored, b->table_body, place->child, node));
    TRY(litryn_authored_result_node(authored, *node, &c));
    if (c.kind == LITRYN_AUTHORED_PARAGRAPH && place->within < c.child_count && !left_out(b, *node))
    {
        const litryn_authored_handle paragraph = *node;
        TRY(litryn_authored_result_child(authored, paragraph, place->within++, node));
        TRY(litryn_authored_result_node(authored, *node, &c));
    }
    else
    {
        *place = (litryn_typography_row_place){.child = place->child + 1};
    }
    *kind = c.kind;
    return LITRYN_OK;
}

/* The table's row at `place` or the first after it, and `place` past it; *found false where none
 * is. */
static litryn_result next_row(builder *b, litryn_typography_row_place *place, table_row *out,
                              bool *found)
{
    *out = (table_row){.node = litryn_authored_handle_null()};
    *found = false;
    if (b->table_value)
    {
        return next_made(b, place, out, found);
    }
    for (bool more = true; more && !*found;)
    {
        litryn_authored_kind kind;
        TRY(next_part(b, place, &out->node, &kind, &more));
        if (more && kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !left_out(b, out->node))
        {
            litryn_authored_construct_info construct;
            TRY(litryn_authored_result_construct(b->request->authored, out->node, &construct));
            *found = construct.core_form == LITRYN_AUTHORED_CORE_ROW;
        }
    }
    return *found ? stands_as_bytes(b, out->node, &out->problem) : LITRYN_OK;
}

/* Whether the table has `count` rows from `place` on, `place` then past them. */
static litryn_result rows_follow(builder *b, litryn_typography_row_place *place, unsigned count,
                                 bool *all)
{
    *all = true;
    for (; count && *all; --count)
    {
        table_row row;
        TRY(next_row(b, place, &row, all));
    }
    return LITRYN_OK;
}

/* The same, a table with fewer refused at `written`, the option that asks for them. */
static litryn_result rows_asked(builder *b, litryn_typography_row_place *place, unsigned count,
                                litryn_authored_handle written)
{
    bool all;
    TRY(rows_follow(b, place, count, &all));
    return all ? LITRYN_OK
               : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, written,
                        LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

static litryn_result row_cells(builder *b, const table_row *row, bool ahead, litryn_table_part *out)
{
    return row->problem     ? LITRYN_OK
           : b->table_value ? native_row_cells(b, b->table_value, row->made, out)
                            : table_row_cells(b, row->node, ahead, out);
}

/* The columns of the first row with cells from `place` on, which tells them: zero for none, a row
 * its own reading refuses among them, which is told of where it is entered. *any: there is a row.
 */
static litryn_result rows_columns(builder *b, litryn_typography_row_place place, unsigned *columns,
                                  bool *any)
{
    const size_t held =
        litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_CELLS);
    *columns = 0;
    *any = false;
    for (bool found = true; found && !*columns;)
    {
        table_row row;
        TRY(next_row(b, &place, &row, &found));
        *any |= found;
        if (!found || row.problem)
        {
            continue;
        }
        litryn_table_part read = {.first_cell = held};
        const litryn_typography_resolution before = b->resolution;
        const litryn_result status = row_cells(b, &row, true, &read);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const bool told = b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED;
        const litryn_table_cell *cells =
            read.cells ? litryn_typography_record_making(b->result->store,
                                                         LITRYN_TYPOGRAPHY_TABLE_CELLS, held)
                       : NULL;
        for (unsigned k = 0; !told && k < read.cells; ++k)
        {
            if (cells[k].span > UINT_MAX - *columns)
            {
                *columns = 0; /* More than are counted: refused where it is entered. */
                break;
            }
            *columns += cells[k].span;
        }
        litryn_typography_record_trim(b->result->store, LITRYN_TYPOGRAPHY_TABLE_CELLS, held);
        b->resolution.outcome = before.outcome;
        b->resolution.subject = before.subject;
        b->resolution.property = before.property;
        b->resolution.quantity_outcome = before.quantity_outcome;
    }
    b->columns_told = place;
    return LITRYN_OK;
}

/* The table whose rows are entered next: `node` with its `body`, or the one `value` makes. */
static void table_open(builder *b, litryn_authored_handle node, litryn_authored_handle body,
                       const litryn_content_value *value)
{
    b->table_node = node;
    b->table_body = body;
    b->table_value = value;
    b->columns_told = (litryn_typography_row_place){0};
}

/* The columns `table` has, which its first row with cells tells. One with no row is refused, at the
 * first of its parts that stands in no table where it has one. */
static litryn_result table_columns(builder *b, litryn_table *table)
{
    bool any;
    TRY(rows_columns(b, (litryn_typography_row_place){0}, &table->columns, &any));
    if (any)
    {
        return LITRYN_OK;
    }
    b->rows = (litryn_typography_rows_read){0};
    litryn_typography_row_place place = {0};
    for (bool more = !b->table_value; more && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;)
    {
        litryn_authored_handle node;
        litryn_authored_kind kind;
        TRY(next_part(b, &place, &node, &kind, &more));
        TRY(more ? litryn_typography_stands_in_table(b, node, kind) : LITRYN_OK);
    }
    return b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED ? structure_error(b, b->table_node)
                                                               : LITRYN_OK;
}

/* The rows of the table entered read from `next` on, the cells before it all ended. */
static litryn_result rows_from(builder *b, litryn_typography_rows told,
                               litryn_typography_row_place next)
{
    b->rows = (litryn_typography_rows_read){.told = told, .next = next, .after = next};
    litryn_vector_clear(&b->spanned[0]);
    bool all;
    return rows_follow(b, &b->rows.after, told.footers, &all);
}

/* A header row has as many rows after it as there are header rows to come and footer rows. The
 * table's own reading saw to it (table_rows); one gone on with where an edit took rows away is
 * refused as there. `follows`: it is no footer row; `next` past it. */
static litryn_result header_followed(builder *b, bool follows, litryn_typography_row_place next)
{
    bool more = true;
    TRY(b->rows.told.headers > 1 ? rows_follow(b, &next, 1, &more) : LITRYN_OK);
    if (follows && more)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle written[2];
    TRY(litryn_typography_written_value(b, b->table_node, "header-rows", &written[0]));
    TRY(litryn_typography_written_value(b, b->table_node, "footer-rows", &written[1]));
    litryn_typography_row_place place = b->rows.next;
    TRY(rows_asked(b, &place, b->rows.told.headers, written[0]));
    return rows_asked(b, &place, b->rows.told.footers, written[1]);
}

/* The table's next row begun, `entered` it: its table, whether it is a header or footer row, its
 * cells and their columns. */
static litryn_result row_begin(builder *b, const table_row *entered, litryn_table_part *row)
{
    litryn_typography_store *store = b->result->store;
    const litryn_typography_table_place in =
        litryn_typography_table_of(store, &(litryn_typography_cursor){0}, b->parent);
    litryn_typography_row_place next = b->rows.next;
    litryn_typography_row_place after = b->rows.after;
    table_row expected = {0};
    bool stands = false;
    bool follows = false;
    if (in.table && !in.row)
    {
        TRY(next_row(b, &next, &expected, &stands));
        TRY(rows_follow(b, &after, 1, &follows));
    }
    if (!stands || !litryn_authored_handle_equal(expected.node, entered->node) ||
        expected.made.owner != entered->made.owner || expected.made.index != entered->made.index)
    {
        return structure_error(b, entered->node); /* In no table, or where none of it stands. */
    }
    if (store->rows > UINT_MAX || b->rows.entered == UINT_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(b->rows.told.headers ? header_followed(b, follows, next) : LITRYN_OK);
    *row = (litryn_table_part){
        .table = litryn_typography_table_named(store, b->parent),
        .row = SIZE_MAX,
        .ordinal = (unsigned)store->rows,
        .first_cell = litryn_typography_record_count(store, LITRYN_TYPOGRAPHY_TABLE_CELLS),
        .header = b->rows.told.headers != 0,
        .captioned = (b->rows.told.held & LITRYN_TYPOGRAPHY_ROWS_CAPTIONED) != 0,
        .footer = !follows,
        .min_height = {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    TRY(row_cells(b, entered, false, row));
    return table_place_row(b, in.table->columns, row, entered->problem, entered->node);
}

/* A row or cell recorded: *at 1 + its part. */
static litryn_result part_add(builder *b, const litryn_table_part *part, litryn_u32 *at)
{
    litryn_typography_store *store = b->result->store;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_typography_record_add(store, LITRYN_TYPOGRAPHY_TABLE_PARTS, part));
    *at = (litryn_u32)litryn_typography_record_count(store, LITRYN_TYPOGRAPHY_TABLE_PARTS);
    return LITRYN_OK;
}

/* The table's next row entered, one that gives it its `columns` or, with none, a problem. */
static litryn_result row_entered(builder *b, unsigned columns)
{
    litryn_typography_rows_read *r = &b->rows;
    b->rows_before = *r;
    r->told.headers -= r->told.headers != 0;
    r->told.columns = columns ? columns : r->told.columns;
    r->told.held |= LITRYN_TYPOGRAPHY_ROWS_ANY;
    r->spanned = !r->spanned;
    ++r->entered;
    bool any;
    TRY(rows_follow(b, &r->next, 1, &any));
    return rows_follow(b, &r->after, 1, &any);
}

/* Whether a node may stand directly in a table's body, or in a paragraph there: its rows, one
 * caption before or after them, or what the graph leaves out, as if not written. */
litryn_result litryn_typography_stands_in_table(builder *b, litryn_authored_handle node,
                                                litryn_authored_kind kind)
{
    if (kind == LITRYN_AUTHORED_PARAGRAPH || kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
        left_out(b, node))
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct = {0};
    if (kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_authored_result_construct(b->request->authored, node, &construct));
    }
    const unsigned bar =
        construct.core_form == LITRYN_AUTHORED_CORE_ROW       ? LITRYN_TYPOGRAPHY_ROWS_ENDED
        : construct.core_form == LITRYN_AUTHORED_CORE_CAPTION ? LITRYN_TYPOGRAPHY_ROWS_CAPTIONED
                                                              : 0;
    return bar && !(b->rows.told.held & bar) ? LITRYN_OK : structure_error(b, node);
}

litryn_result litryn_typography_table_call(builder *b, litryn_authored_handle node, size_t parent,
                                           bool entered)
{
    litryn_typography_store *store = b->result->store;
    const litryn_typography_context *in = litryn_typography_made(store, parent);
    if (in->body != LITRYN_TYPOGRAPHY_BODY_ROWS)
    {
        return LITRYN_OK;
    }
    b->rows = entered ? b->rows_before : b->rows;
    table_row row = {.node = node};
    TRY(stands_as_bytes(b, node, &row.problem));
    if (!row.problem)
    {
        return structure_error(b, node); /* A call that makes text. */
    }
    litryn_authored_node_info info;
    litryn_authored_construct_info construct = {0};
    TRY(litryn_authored_result_node(b->request->authored, node, &info));
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_authored_result_construct(b->request->authored, node, &construct));
    }
    if (construct.core_form != LITRYN_AUTHORED_CORE_ROW)
    {
        return LITRYN_OK;
    }
    b->parent = parent;
    litryn_table_part part;
    litryn_u32 at;
    TRY(row_begin(b, &row, &part));
    TRY(part_add(b, &part, &at));
    TRY(row_entered(b, 0));
    if (b->rows.next.child != b->columns_told.child ||
        b->rows.next.within != b->columns_told.within)
    {
        return LITRYN_OK;
    }
    /* It told the table's columns: now a row after it does. No cut stands between the two. */
    litryn_table *table =
        litryn_typography_record_making(store, LITRYN_TYPOGRAPHY_TABLES, in->table_at - 1);
    bool any;
    return rows_columns(b, b->rows.next, &table->columns, &any);
}

/* A table's row or caption, authored `node` or a made one, has its context, `at`: those after it
 * read that it was. */
litryn_result litryn_typography_part_entered(builder *b, litryn_authored_handle node, size_t parent,
                                             const shape *s, size_t at)
{
    litryn_typography_store *store = b->result->store;
    if (s->table_kind == 2)
    {
        return row_entered(b,
                           litryn_typography_table_of(store, &(litryn_typography_cursor){0}, parent)
                               .table->columns);
    }
    if (litryn_typography_made(store, parent)->body != LITRYN_TYPOGRAPHY_BODY_ROWS)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct = {0};
    if (s->info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
        litryn_authored_handle_is_valid(node))
    {
        TRY(litryn_authored_result_construct(b->request->authored, node, &construct));
    }
    if (s->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION ||
        construct.core_form == LITRYN_AUTHORED_CORE_CAPTION)
    {
        b->rows_before = b->rows;
        b->rows.told.held |=
            LITRYN_TYPOGRAPHY_ROWS_CAPTIONED |
            (b->rows.told.held & LITRYN_TYPOGRAPHY_ROWS_ANY ? LITRYN_TYPOGRAPHY_ROWS_ENDED : 0u);
        litryn_typography_making(store, at)->table_ordinal = b->rows.told.held;
    }
    return LITRYN_OK;
}

bool litryn_typography_rows_part(const builder *b)
{
    return b->rows.told.columns && !b->spanned[b->rows.spanned].length;
}

/* The table's columns, held with it from the first option of theirs that is read: each `1fr` wide
 * and as the text round the table aligned until an option says otherwise. Called once the list
 * written is known to fit them. */
static litryn_result table_columns_made(builder *b, litryn_table *table, litryn_table_column **out)
{
    const litryn_table_column plain = {.kind = 2, .share = {1, 1, false}};
    if (!table->columns_written)
    {
        table->first_column =
            litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLE_COLUMNS);
        table->columns_written = true;
        for (unsigned k = 0; k < table->columns; ++k)
        {
            TRY(litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLE_COLUMNS,
                                             &plain));
        }
    }
    *out = table->columns
               ? litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_COLUMNS,
                                                 table->first_column)
               : NULL;
    return LITRYN_OK;
}

static const unsigned space_fields[2] = {LITRYN_PUBLISHING_SPACE_BEFORE,
                                         LITRYN_PUBLISHING_SPACE_AFTER};
static const unsigned together_field = 1u << LITRYN_PUBLISHING_KEEP_TOGETHER;

void litryn_typography_caption_space(const builder *b, size_t parent, size_t side,
                                     litryn_publishing_paragraph *p)
{
    const litryn_typography_context *in = litryn_typography_made(b->result->store, parent);
    if (in->table_kind != 1)
    {
        return;
    }
    const litryn_table *table =
        litryn_typography_table_of(b->result->store, &(litryn_typography_cursor){0}, parent).table;
    if (table->spaced[side] && !(p->specified & (1u << space_fields[side])))
    {
        p->lengths[space_fields[side]] = table->spaces[side];
        p->specified |= 1u << space_fields[side];
    }
}

/* The table entered, its header and footer rows counted, recorded; its rows are read from its
 * first on. The spaces and the `keep-together` its styles write are the table's, and none of its
 * cells'. */
static litryn_result table_finish(builder *b, litryn_table *table, shape *out)
{
    for (size_t k = 0; k < 2; ++k)
    {
        const unsigned bit = 1u << space_fields[k];
        if (!table->spaced[k] && (out->paragraph_defaults.specified & bit))
        {
            table->spaced[k] = true;
            table->spaces[k] = out->paragraph_defaults.lengths[space_fields[k]];
        }
        out->paragraph_defaults.specified &= ~bit;
    }
    if (!table->kept && (out->paragraph_defaults.specified & together_field))
    {
        table->kept = true;
        table->together = out->paragraph_defaults.keep_together;
    }
    out->paragraph_defaults.specified &= ~together_field;
    TRY(rows_from(
        b, (litryn_typography_rows){.headers = table->header_rows, .footers = table->footer_rows},
        (litryn_typography_row_place){0}));
    table->first_row = b->result->store->rows;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_typography_record_add(b->result->store, LITRYN_TYPOGRAPHY_TABLES, table));
    out->style = out->paragraph = out->container = out->node_read = true;
    out->table_kind = 1;
    out->table_at =
        (litryn_u32)litryn_typography_record_count(b->result->store, LITRYN_TYPOGRAPHY_TABLES);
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

/* What a column option is written as (LANGUAGE §12 "Names"): a list of one item for each column, or
 * one item alone, every column's; in this document's bytes, or in those of the library whose list
 * it names, `named` where this document writes that name: an item wrong there is refused here. */
typedef struct column_list
{
    litryn_authored_list items;
    const litryn_authored_result *authored;
    const litryn_source *source;
    litryn_source_id id;
    litryn_authored_handle named;
    litryn_publishing_names scope;
    const litryn_quantity_names *names; /* The library's. */
} column_list;

/* One item read into its column. */
typedef litryn_result column_reader(builder *b, const column_list *l, litryn_authored_handle item,
                                    litryn_table_column *out);

static litryn_result refuse_column(builder *b, const column_list *l, litryn_authored_handle item,
                                   litryn_typography_outcome outcome)
{
    return refuse(b, outcome, litryn_authored_handle_is_valid(l->named) ? l->named : item,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* A column's width. */
static litryn_result column_width(builder *b, const column_list *l, litryn_authored_handle item,
                                  litryn_table_column *out)
{
    if (!litryn_authored_handle_is_valid(l->named))
    {
        return table_width(b, item, true, out);
    }
    bool fr = false, invalid = false;
    TRY(fr_literal(b, l->authored, l->source, l->id, item, &fr, &invalid, &out->share));
    if (invalid)
    {
        return refuse_column(b, l, item, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    if (fr)
    {
        out->kind = 2;
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate_named(b->result->allocator, l->source, l->id, l->authored, item,
                                       l->names, b->budget, &q));
    if (q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_RATIO &&
        !q.value.as.ratio.negative && q.value.as.ratio.numerator &&
        q.value.as.ratio.numerator <= q.value.as.ratio.denominator)
    {
        out->kind = 1;
        out->share = q.value.as.ratio;
        return LITRYN_OK;
    }
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH)
    {
        return refuse_column(b, l, item, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    if (q.value.as.length.absolute.negative || q.value.as.length.em.numerator ||
        !q.value.as.length.absolute.numerator)
    {
        return refuse_column(b, l, item, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    out->kind = 0;
    out->length = q.value.as.length;
    return LITRYN_OK;
}

/* The alignment of a column's cells: a word a style's `align` takes. False for any other. */
static bool column_word(const unsigned char *word, size_t length, litryn_table_column *out)
{
    litryn_composition_spec spec = litryn_composition_defaults();
    if (litryn_composition_apply(&spec, "align", word, length, NULL) !=
        LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return false;
    }
    out->align = (unsigned char)(1 + litryn_composition_value(&spec, LITRYN_COMPOSITION_ALIGNMENT));
    return true;
}

static litryn_result column_alignment(builder *b, const column_list *l, litryn_authored_handle item,
                                      litryn_table_column *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(l->authored, item, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL || own_issue(n))
    {
        return refuse_column(b, l, item, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    unsigned char word[WORD_BYTES];
    litryn_authored_origin whole;
    TRY(litryn_authored_result_whole(l->authored, item, &whole));
    bool known = whole.length <= sizeof(word);
    if (known)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, whole.length));
        TRY(litryn_authored_result_copy_origin(l->authored, &whole, l->id, l->source, word));
        b->resolution.work.source_bytes += whole.length;
        known = column_word(word, whole.length, out);
    }
    return known ? LITRYN_OK : refuse_column(b, l, item, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
}

/* A column option's `written` value, each item read into its column by `read`. */
static litryn_result columns_read(builder *b, litryn_authored_handle written, column_reader *read,
                                  litryn_table *table)
{
    if (!litryn_authored_handle_is_valid(written) || !table->columns ||
        b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    column_list l = {.authored = b->request->authored,
                     .source = b->request->source,
                     .id = b->request->source_id,
                     .named = litryn_authored_handle_null()};
    litryn_authored_handle list;
    TRY(named_list(b, written, &list));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(l.authored, list, &n));
    if (n.kind == LITRYN_AUTHORED_SYMBOL && !own_issue(n) && b->request->publishing)
    {
        litryn_publishing_argument got;
        litryn_publishing_names_init(&l.scope, b->request->publishing, l.source, l.id, l.authored);
        TRY(litryn_publishing_names_argument(&l.scope, list, LITRYN_PUBLISHING_ARGUMENT_LIST,
                                             &got));
        if (got.admitted && got.list_authored)
        {
            l.named = list;
            l.authored = got.list_authored;
            l.source = got.list_source;
            l.id = got.list_id;
            l.names =
                litryn_publishing_names_init(&l.scope, got.list_graph, l.source, l.id, l.authored);
            list = got.list;
            TRY(litryn_authored_result_node(l.authored, list, &n));
        }
    }
    TRY(litryn_authored_list_read(l.authored, list, &l.items));
    if (!l.items.bare && own_issue(n))
    {
        return refuse_column(b, &l, list, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    if (!l.items.bare && l.items.count != table->columns)
    {
        return refuse_column(b, &l, list, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    litryn_table_column *columns = NULL;
    TRY(table_columns_made(b, table, &columns));
    for (unsigned k = 0; columns && k < table->columns; ++k)
    {
        litryn_authored_handle item = litryn_authored_handle_null();
        TRY(litryn_authored_list_item(l.authored, &l.items, l.items.bare ? 0 : k, &item));
        TRY(read(b, &l, item, &columns[k]));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* \\table(id, column-widths, column-align, width, header-rows, footer-rows, cell-inset, fill,
 * stroke, corner, row-rule, column-rule, header-style, align, style, numbering, start){rows and a
 * caption}. */
litryn_result litryn_typography_collect_table(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {
        "id",          "column-widths", "column-align",   "width",       "header-rows",
        "footer-rows", "cell-inset",    "fill",           "stroke",      "corner",
        "row-rule",    "column-rule",   "header-style",   "align",       "style",
        "numbering",   "start",         "alternate-fill", "span",        "anchor",
        "wrap",        "wrap-gap",      "wrap-side",      "x",           "y",
        "contents",    "label-style",   "space-before",   "space-after", "keep-together",
        NULL};

    enum
    {
        ID,
        COLUMN_WIDTHS,
        COLUMN_ALIGN,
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
        SPACE_BEFORE, /* Read by the graph (litryn_publishing_element_paragraph). */
        SPACE_AFTER,
        KEEP_TOGETHER,
        KEYS
    };

    litryn_authored_handle values[KEYS];
    if (litryn_typography_made(b->result->store, b->parent)->table_kind)
    {
        return structure_error(b, node); /* A table holds none (LANGUAGE "Where blocks stand"). */
    }
    out->body_of = LITRYN_TYPOGRAPHY_BODY_TABLE;
    out->takes_indent_next = true;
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
        litryn_table_column w = {0};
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
        const char *unused;
        TRY(litryn_typography_style_reference(b, values[HEADER_STYLE],
                                              &unused)); /* Its header rows read it. */
    }
    table_open(b, node, out->body, NULL);
    TRY(table_columns(b, &table));
    litryn_typography_row_place asked = {0};
    for (unsigned k = 0; k < 2; ++k)
    {
        const litryn_authored_handle h = values[k ? FOOTER_ROWS : HEADER_ROWS];
        unsigned *count = k ? &table.footer_rows : &table.header_rows;
        TRY(litryn_authored_handle_is_valid(h)
                ? litryn_typography_table_integer(b, h, UINT_MAX, count)
                : LITRYN_OK);
        TRY(rows_asked(b, &asked, *count, h));
    }
    TRY(columns_read(b, values[COLUMN_WIDTHS], column_width, &table));
    TRY(columns_read(b, values[COLUMN_ALIGN], column_alignment, &table));
    /* Its own box: fill, the outer stroke and corner, its options over its style's. */
    if (litryn_authored_handle_is_valid(values[STYLE]))
    {
        out->own_style = values[STYLE];
    }
    out->table_kind = 1; /* Before its style's composition (litryn_typography_scope_composition). */
    TRY(litryn_typography_collect_for(b, "table", 0, "", node, out->own_style,
                                      &out->paragraph_defaults, &out->paragraph_style, NULL));
    TRY(litryn_typography_indent_next_of(b, node, "table", 0, "", out->own_style, NULL, out));
    if (!litryn_authored_handle_is_valid(values[ALIGN]))
    {
        litryn_typography_place at;
        TRY(litryn_typography_styled_align(b, node, "table", "", out->own_style, NULL, &at));
        table.align = at.align;
    }
    litryn_publishing_paragraph written = {0};
    if (litryn_publishing_element_paragraph(b->request->publishing, node, &written))
    {
        for (size_t k = 0; k < 2; ++k)
        {
            table.spaced[k] = (written.specified & (1u << space_fields[k])) != 0;
            table.spaces[k] = written.lengths[space_fields[k]];
        }
        table.written = (written.specified & together_field) != 0;
        table.whole = written.keep_together;
    }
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
    return table_finish(b, &table, out);
}

/* The table, row and cell the node being read stands in. */
static litryn_typography_table_place place_here(const builder *b)
{
    return litryn_typography_table_of(b->result->store, &(litryn_typography_cursor){0}, b->parent);
}

/* The `cell-inset` of the table entered, which a cell keeps on each side its own leaves out. */
static const litryn_quantity_length *table_inset(const builder *b)
{
    return place_here(b).table->cell_inset;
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

/* The box and inset of row part `at`'s bare cells: one record they share, read from the
 * `for: \\cell` styles alone (their text and paragraph properties are each bare paragraph's:
 * litryn_typography_bare_cell). The row's own shape `out` and its candidates are left as they were.
 */
static litryn_result bare_cells(builder *b, size_t at, const litryn_table_part *row, shape *out)
{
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
    litryn_table_part cell = {.table = row->table, .row = at, .cell = true, .row_span = 1};
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    cell.inset = (out->box_set & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    if (r == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        r = litryn_typography_box_read(b, out, NULL, LITRYN_TYPOGRAPHY_BOX_PLAIN, table_inset(b),
                                       &cell.box);
    }
    *out = kept;
    b->candidates.length = candidates;
    TRY(r);
    litryn_u32 bare;
    TRY(part_add(b, &cell, &bare));
    litryn_table_part *made =
        litryn_typography_record_making(b->result->store, LITRYN_TYPOGRAPHY_TABLE_PARTS, at);
    made->bare = bare;
    return LITRYN_OK;
}

/* The row entered last has its cells in `body`, none for one a script made: those its `|`
 * separators part, counted as typography reaches them, the first `before` of the body's children
 * reached already. */
static litryn_result row_cells_from(builder *b, litryn_authored_handle body, size_t before)
{
    litryn_vector_clear(&b->separators);
    b->row_body = body;
    b->rows.cell = 0;
    litryn_authored_node_info info = {0};
    TRY(litryn_authored_handle_is_valid(body)
            ? litryn_authored_result_node(b->request->authored, body, &info)
            : LITRYN_OK);
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info c;
        TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
        TRY(litryn_authored_result_node(b->request->authored, child, &c));
        /* One left out by the graph: as if not written. */
        if (c.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR && !left_out(b, child))
        {
            TRY(litryn_vector_append(&b->separators, &child, 1));
            b->rows.cell += i < before;
        }
    }
    return LITRYN_OK;
}

/* The row entered last opened, its bare cells read from the first `before` of the children of its
 * `body` on. */
static litryn_result row_open(builder *b, litryn_authored_handle body, size_t before)
{
    TRY(cell_styled(b, &b->bare_styled));
    return row_cells_from(b, body, before);
}

litryn_result litryn_typography_body_from(builder *b, litryn_authored_handle node,
                                          litryn_authored_handle body, size_t at,
                                          litryn_typography_row_place next)
{
    litryn_typography_store *store = b->result->store;
    const litryn_typography_context *own = litryn_typography_made(store, at);
    const size_t outer = litryn_typography_parent(store, own, at);
    const unsigned kind = own->table_kind;
    if ((kind != 1 && kind != 2) || (outer != LITRYN_TYPOGRAPHY_NONE &&
                                     litryn_typography_made(store, outer)->table_kind == kind))
    {
        return LITRYN_OK; /* It is no table or row itself. */
    }
    if (kind == 2)
    {
        return row_open(b, body, next.child);
    }
    table_open(b, node, body, NULL);
    return rows_from(b,
                     litryn_typography_rows_told(store, &(litryn_typography_cursor){0}, at,
                                                 litryn_typography_store_count(store)),
                     next);
}

/* The table's row read is recorded, and with it what its bare cells share: the paragraphs of its
 * `body`. */
static litryn_result row_finish(builder *b, const litryn_table_part *row,
                                litryn_authored_handle body, shape *out)
{
    out->box_set = 0;
    out->look.bold = row->header;
    litryn_table_part made = *row;
    made.aligned = out->align_written;
    TRY(part_add(b, &made, &out->table_at));
    TRY(row_open(b, body, 0));
    TRY(bare_cells(b, out->table_at - 1, row, out));
    out->style = out->paragraph = out->container = out->node_read = true;
    out->table_kind = 2;
    out->sums_up = true;
    return LITRYN_OK;
}

/* The alignment of the column (`column-align`) the cell reached starts in, one more than its value;
 * zero where none is written, or where the row's style says its cells'. */
static unsigned column_aligned(const builder *b)
{
    const litryn_typography_table_place in = place_here(b);
    if (!in.columns || !in.row || in.row->aligned || b->rows.cell >= in.row->cells)
    {
        return 0;
    }
    return in.columns[litryn_table_row_cells(&in.in, in.row)[b->rows.cell].column].align;
}

/* That alignment for the text of a cell whose own options and styles are read and say none. */
static litryn_result column_align(builder *b, shape *out)
{
    const unsigned align = out->align_written ? 0 : column_aligned(b);
    if (!align || !b->request->publishing || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    TRY(litryn_typography_composition_of(b, out));
    (void)litryn_composition_set(&out->paragraph_composition, LITRYN_COMPOSITION_ALIGNMENT,
                                 (long)align - 1);
    out->align_written = true;
    return LITRYN_OK;
}

/* A paragraph standing directly in a row's body outside any \\cell, a bare cell's (LANGUAGE §8):
 * with `for: \\cell` styles, their text and paragraph properties over its row's, as a written
 * cell takes them, and its column's alignment; its box is its row's bare record (bare_cells). */
litryn_result litryn_typography_bare_cell(builder *b, litryn_authored_handle node, shape *out)
{
    if (b->parent >= litryn_typography_store_count(b->result->store) ||
        (!b->bare_styled && !column_aligned(b)))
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
    return column_align(b, out);
}

/* The box the row read has where it writes none: below its table's last header row, the header's
 * edge. */
static litryn_typography_box_look header_look(const builder *b)
{
    return b->rows.told.headers == 1 ? LITRYN_TYPOGRAPHY_BOX_HEADER : LITRYN_TYPOGRAPHY_BOX_PLAIN;
}

/* \\row(fill, stroke, min-height, style){cells}: its style, else for a header row the table's
 * `header-style`, gives its cells text and paragraph properties and the row its box. */
litryn_result litryn_typography_collect_row(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"fill", "stroke", "min-height", "style", NULL};
    litryn_authored_handle values[4];
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    const table_row entered = {.node = node};
    litryn_table_part row;
    TRY(row_begin(b, &entered, &row));
    if (litryn_authored_handle_is_valid(values[2]))
    {
        TRY(litryn_typography_box_length(b, values[2], false, &row.min_height));
    }
    out->own_style = values[3];
    if (row.header && !litryn_authored_handle_is_valid(values[3]))
    {
        TRY(litryn_typography_written_value(b, b->table_node, "header-style", &out->own_style));
    }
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
    TRY(litryn_typography_box_read(b, out, NULL, header_look(b), NULL, &row.box));
    return row_finish(b, &row, out->body, out);
}

/* The cell the row entered last has reached, begun: one directly in that row alone. */
static litryn_result cell_begin(builder *b, litryn_authored_handle node, unsigned char turn,
                                litryn_table_part *cell)
{
    const litryn_typography_table_place in = place_here(b);
    if (!in.row || in.cell)
    {
        return structure_error(b, node);
    }
    const litryn_u32 row = litryn_typography_table_named(b->result->store, b->parent);
    const bool round = row == LITRYN_TYPOGRAPHY_TABLE_ROUND;
    *cell = (litryn_table_part){.table = round ? row : in.row->table,
                                .row = round ? row : row - 1,
                                .ordinal = b->rows.cell,
                                .cell = true,
                                .row_span = 1,
                                .turn = turn};
    return LITRYN_OK;
}

/* The rows a cell of the row entered last spans, from that on: all in its table, and with it all
 * header, body or footer rows (LANGUAGE §8: rows never split, so a group of rows spanned moves as
 * one), or it is refused at `written`. */
static litryn_result cell_rows(builder *b, unsigned rows, litryn_authored_handle written,
                               litryn_table_part *cell)
{
    const litryn_table_part *row = place_here(b).row;
    litryn_typography_row_place place = row->footer ? b->rows.next : b->rows.after;
    bool within = rows && (!row->header || rows - 1 <= b->rows.told.headers);
    TRY(within && !row->header ? rows_follow(b, &place, rows - 1, &within) : LITRYN_OK);
    cell->row_span = rows;
    return within ? LITRYN_OK
                  : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, written,
                           LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* A cell read is recorded. */
static litryn_result cell_finish(builder *b, const litryn_table_part *cell, shape *out)
{
    out->box_set = 0;
    out->style = out->paragraph = out->container = out->node_read = true;
    out->table_kind = 3;
    out->sums_up = true;
    return part_add(b, cell, &out->table_at);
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
    litryn_table_part cell;
    TRY(cell_begin(b, node, turn, &cell));
    if (litryn_authored_handle_is_valid(values[7]))
    {
        unsigned rows = 1;
        TRY(litryn_typography_table_integer(b, values[7], UINT_MAX, &rows));
        TRY(cell_rows(b, rows, values[7], &cell));
    }
    if (litryn_authored_handle_is_valid(values[5]))
    {
        static const char *const aligns[] = {"top", "center", "bottom", NULL};
        TRY(table_word(b, values[5], aligns, &cell.vertical_align));
    }
    out->own_style = values[6];
    TRY(litryn_typography_collect_for(b, "cell", 0, "", node, out->own_style,
                                      &out->paragraph_defaults, &out->paragraph_style, NULL));
    TRY(column_align(b, out));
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
    TRY(litryn_typography_box_read(b, out, NULL, LITRYN_TYPOGRAPHY_BOX_PLAIN, table_inset(b),
                                   &cell.box));
    return cell_finish(b, &cell, out);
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
    b->rows.cell = edge < UINT_MAX ? (unsigned)edge : UINT_MAX;
    litryn_vector_clear(&b->separators);
    TRY(native_blank(b, value, node, blank));
    b->cell_blank = *blank;
    return LITRYN_OK;
}

/* A table's `width` or a column's: a positive length, a percentage, or a column's `fr` share. */
static litryn_result native_width(builder *b, const litryn_content_setting *s, bool column,
                                  litryn_table_column *out)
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
        unsigned span = 1;
        unsigned row_span = 1;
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

/* A generated table's column option, read as columns_read reads a written one. */
typedef litryn_result native_column(builder *b, const litryn_content_setting *s,
                                    litryn_table_column *out);

static litryn_result native_column_width(builder *b, const litryn_content_setting *s,
                                         litryn_table_column *out)
{
    return native_width(b, s, true, out);
}

static litryn_result native_column_align(builder *b, const litryn_content_setting *s,
                                         litryn_table_column *out)
{
    const char *word = "";
    TRY(native_name(b, s, &word));
    return b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED ||
                   column_word((const unsigned char *)word, strlen(word), out)
               ? LITRYN_OK
               : litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
}

static litryn_result native_columns(builder *b, const native_option *o, const char *key,
                                    native_column *read, litryn_table *table)
{
    size_t below = 0;
    bool whole = false;
    TRY(litryn_typography_native_below(b, o, key, &below, &whole));
    if ((!below && !whole) || !table->columns)
    {
        return LITRYN_OK;
    }
    if (!whole && below != table->columns)
    {
        return litryn_typography_native_refuse(
            b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE); /* One a column. */
    }
    litryn_table_column *columns = NULL;
    TRY(table_columns_made(b, table, &columns));
    for (unsigned k = 0; columns && k < table->columns; ++k)
    {
        char item[LITRYN_CONTENT_SETTING_KEY_BYTES];
        (void)(whole ? snprintf(item, sizeof(item), "%s", key)
                     : snprintf(item, sizeof(item), "%s.%u", key, k + 1));
        litryn_content_setting s;
        if (!litryn_typography_native_find(o, item, &s))
        {
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        TRY(read(b, &s, &columns[k]));
    }
    return LITRYN_OK;
}

/* doc.table (litryn_typography_collect_table). */
litryn_result litryn_typography_native_table(builder *b, const litryn_content_value *value,
                                             litryn_content_handle node, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    if (litryn_typography_made(b->result->store, b->parent)->table_kind)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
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
        litryn_table_column w = {0};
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
    if (litryn_typography_native_find(&o, "header-style", &s))
    {
        const char *unused;
        TRY(native_name(b, &s, &unused)); /* Its header rows read it. */
    }
    /* Its rows; admission put a caption only first or last. */
    table_open(b, litryn_authored_handle_null(), litryn_authored_handle_null(), value);
    b->table_made = node;
    TRY(table_columns(b, &table));
    static const char *const counts[2] = {"header-rows", "footer-rows"};
    litryn_typography_row_place asked = {0};
    for (unsigned k = 0; k < 2; ++k)
    {
        unsigned *count = k ? &table.footer_rows : &table.header_rows;
        TRY(litryn_typography_native_find(&o, counts[k], &s)
                ? litryn_typography_native_integer(b, &s, UINT_MAX, count)
                : LITRYN_OK);
        TRY(rows_asked(b, &asked, *count, litryn_authored_handle_null()));
    }
    TRY(native_columns(b, &o, "column-widths", native_column_width, &table));
    TRY(native_columns(b, &o, "column-align", native_column_align, &table));
    const char *style = "";
    if (litryn_typography_native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, &style));
    }
    out->table_kind = 1; /* Before its style's composition (litryn_typography_scope_composition). */
    TRY(litryn_typography_collect_for_id(b, "table", 0, "", litryn_authored_handle_null(),
                                         litryn_authored_handle_null(), style,
                                         &out->paragraph_defaults, &out->paragraph_style, NULL));
    TRY(litryn_typography_indent_next_of(b, litryn_authored_handle_null(), "table", 0, "",
                                         litryn_authored_handle_null(), style, out));
    if (!litryn_typography_native_find(&o, "align", &s))
    {
        litryn_typography_place at;
        TRY(litryn_typography_styled_align(b, litryn_authored_handle_null(), "table", "",
                                           litryn_authored_handle_null(), style, &at));
        table.align = at.align;
    }
    static const char *const spaces[2] = {"space-before", "space-after"};
    for (size_t k = 0; k < 2; ++k)
    {
        if (litryn_typography_native_find(&o, spaces[k], &s))
        {
            /* A paragraph's space: absolute, or in em of the table's font size. */
            if (s.kind != LITRYN_CONTENT_SETTING_QUANTITY ||
                s.quantity.kind != LITRYN_QUANTITY_LENGTH)
            {
                return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
            }
            if (s.quantity.as.length.absolute.negative || s.quantity.as.length.em.negative)
            {
                return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            table.spaced[k] = true;
            table.spaces[k] = s.quantity.as.length;
        }
    }
    if (litryn_typography_native_find(&o, "keep-together", &s))
    {
        table.written = true;
        table.whole = s.boolean;
    }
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
    return table_finish(b, &table, out);
}

/* doc.row (litryn_typography_collect_row): its style, else for a header row the table's
 * `header-style`. */
litryn_result litryn_typography_native_row(builder *b, const litryn_content_value *value,
                                           litryn_content_handle node, shape *out)
{
    const native_option o = {value, node};
    const native_option table = {b->table_value, b->table_made};
    litryn_content_setting s;
    const table_row entered = {.node = litryn_authored_handle_null(), .made = node};
    litryn_table_part row;
    TRY(row_begin(b, &entered, &row));
    if (litryn_typography_native_find(&o, "min-height", &s))
    {
        TRY(litryn_typography_native_length(b, &s, false, &row.min_height));
    }
    const char *style = "";
    if (litryn_typography_native_find(&o, "style", &s) ||
        (row.header && litryn_typography_native_find(&table, "header-style", &s)))
    {
        TRY(native_name(b, &s, &style));
    }
    TRY(litryn_typography_collect_for_id(
        b, "row", 0, "", litryn_authored_handle_null(), litryn_authored_handle_null(), style,
        &out->paragraph_defaults, &out->paragraph_style, out->look_set));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE);
    native_box own = {
        .keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill", [LITRYN_PUBLISHING_BOX_STROKE] = "stroke"}};
    TRY(native_box_set(b, &o, &own));
    TRY(litryn_typography_box_read(b, out, &own, header_look(b), NULL, &row.box));
    /* Its bare cells, those a script gives no doc.cell, share one record as a source row's. */
    return row_finish(b, &row, litryn_authored_handle_null(), out);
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
    litryn_table_part cell;
    TRY(cell_begin(b, litryn_authored_handle_null(), turn, &cell));
    if (litryn_typography_native_find(&o, "row-span", &s))
    {
        unsigned rows = 1;
        TRY(litryn_typography_native_integer(b, &s, UINT_MAX, &rows));
        TRY(cell_rows(b, rows, litryn_authored_handle_null(), &cell));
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
    TRY(column_align(b, out));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    native_box own = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill",
                               [LITRYN_PUBLISHING_BOX_STROKE] = "stroke",
                               [LITRYN_PUBLISHING_BOX_CORNER] = "corner",
                               [LITRYN_PUBLISHING_BOX_INSET] = "inset"}};
    TRY(native_box_set(b, &o, &own));
    cell.inset = ((out->box_set | own.set) & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    TRY(litryn_typography_box_read(b, out, &own, LITRYN_TYPOGRAPHY_BOX_PLAIN, table_inset(b),
                                   &cell.box));
    return cell_finish(b, &cell, out);
}

/* A generated row's bare cell, its child that is no doc.cell (LANGUAGE §8): with `for: \\cell`
 * styles, their text and paragraph properties over its row's, as a source row's bare cell takes
 * them (litryn_typography_bare_cell); its box is its row's bare record. */
litryn_result litryn_typography_native_bare_cell(builder *b, litryn_content_node info,
                                                 size_t parent, shape *out)
{
    const litryn_typography_context *up = litryn_typography_made(b->result->store, parent);
    if (b->cell_blank || info.kind == LITRYN_CONTENT_CELL || out->paragraph ||
        up->table_kind != 2 || up->identity.domain == LITRYN_FLOW_AUTHORED ||
        b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED ||
        (!b->bare_styled && !column_aligned(b)))
    {
        return LITRYN_OK;
    }
    const litryn_authored_handle none = litryn_authored_handle_null();
    TRY(litryn_typography_collect_for(b, "cell", 0, "", none, none, &out->paragraph_defaults,
                                      &out->paragraph_style, NULL));
    out->box_set = 0; /* Its row's bare record draws its box. */
    out->paragraph = out->container = true;
    return column_align(b, out);
}
