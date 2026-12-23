#include "native_layout_inputs.h"
#include "native_policy.h"
#include <stdlib.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

/* Join what the composer recorded with its own inputs and the paragraph's first
 * authored bytes. Copied facts only; they grant no edit authority. */
#define TRY_PLACEMENT(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Each input paragraph's inputs, its keep and break before as its layout placed them (its layout
 * inputs), and how many there are; NULL and zero for none. */
static size_t placed_count(const litryn_native_presentation *p);
static const litryn_paragraph_inputs *placed_input(const litryn_native_presentation *p, size_t i);

/* Paragraph i's placement: its composition's inputs and floor, and the first authored bytes it
 * holds. */
static litryn_native_placement placement_of(const litryn_text_itemization_view *items, size_t i,
                                            const litryn_native_presentation *p)
{
    const litryn_paragraph_inputs *row = placed_input(p, i);
    litryn_native_placement placement = {
        .composed = ((const litryn_text_layout_placement *)p->placed_composed.data)[i],
        .keep = row->keep,
        .transition = row->break_before,
        .generated = true};
    const litryn_text_paragraph q_at = litryn_text_paragraph_get(items, i);
    const litryn_text_paragraph *q = &q_at;
    if (q->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && q->marker_origin.length)
    {
        placement.generated = false;
        placement.source = q->marker_origin.start;
        placement.length = q->marker_origin.length;
    }
    litryn_text_cursor mapping_at = {0};
    for (size_t m = 0; placement.generated && m < q->mapping_count; ++m)
    {
        const litryn_text_mapping mapping =
            litryn_text_mapping_at(items, &mapping_at, q->first_mapping + m);
        if (mapping.origin.length)
        {
            placement.generated = false;
            placement.source = mapping.origin.start;
            placement.length = mapping.origin.length;
        }
    }
    for (size_t m = 0; !placement.generated && m < q->mapping_count; ++m)
    {
        const litryn_text_mapping mapping =
            litryn_text_mapping_at(items, &mapping_at, q->first_mapping + m);
        if (mapping.origin.length &&
            mapping.origin.start + mapping.origin.length > placement.source + placement.length)
        {
            placement.length = mapping.origin.start + mapping.origin.length - placement.source;
        }
    }
    return placement;
}

/* The paragraphs a capture's view made again of the last one's: the last view's [first, first +
 * was) became [first, first + count), every later one moved by their difference. */
litryn_result litryn_native_placements_get(const litryn_native_presentation *p,
                                           litryn_native_placements *out)
{
    *out = (litryn_native_placements){.presentation = p};
    const litryn_evaluated_view *view = p->frame ? litryn_render_frame_semantics(p->frame) : NULL;
    const size_t n = p->placed_composed.length;
    if (!view || !n || n != placed_count(p))
    {
        return LITRYN_OK;
    }
    litryn_evaluated_snapshot snapshot;
    TRY_PLACEMENT(litryn_evaluated_get(view, &snapshot));
    if (snapshot.paragraph_count != n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->items = snapshot.records;
    out->count = n;
    return LITRYN_OK;
}

/* The first list marker of those standing just before paragraph `item` whose break is not none:
 * the one whose break the item takes when it has none. SIZE_MAX: none. */
static size_t marker_break(const litryn_native_placements *r, size_t item)
{
    size_t first = SIZE_MAX;
    for (size_t j = item; j-- > 0 && litryn_text_paragraph_of(&r->items, j)->list_marker;)
    {
        first = placed_input(r->presentation, j)->break_before ? j : first;
    }
    return first;
}

litryn_native_placement litryn_native_placement_at(const litryn_native_placements *r, size_t i)
{
    litryn_native_placement x = placement_of(&r->items, i, r->presentation);
    /* A list item's break, which its marker took to stand with it, is the item's to explain. */
    if (!litryn_text_paragraph_of(&r->items, i)->list_marker)
    {
        const size_t marker = x.transition ? SIZE_MAX : marker_break(r, i);
        x.transition =
            marker != SIZE_MAX ? placed_input(r->presentation, marker)->break_before : x.transition;
        return x;
    }
    size_t item = i;
    while (item < r->count && litryn_text_paragraph_of(&r->items, item)->list_marker)
    {
        ++item;
    }
    if (item < r->count && x.transition && !placed_input(r->presentation, item)->break_before &&
        marker_break(r, item) == i)
    {
        x.transition = 0;
    }
    return x;
}

/* A paragraph length as layout units (LANGUAGE §6): an em part resolves against the font size
 * of the paragraph's own context (relative values inherit as written), the magnitude only; zero
 * is zero. SIZE_MAX: the body text's (litryn_typography_body_context). */
litryn_result litryn_input_paragraph_length(const litryn_text_itemization_view *iv,
                                            size_t paragraph, litryn_quantity_length q,
                                            litryn_layout_unit *out)
{
    q.absolute.negative = q.em.negative = false;
    if (q.em.numerator)
    {
        const litryn_typography_context *context =
            paragraph < iv->paragraph_count
                ? litryn_text_context_at(iv, litryn_text_paragraph_get(iv, paragraph).context)
                : litryn_typography_body_context(
                      iv->typography,
                      iv->paragraph_count ? litryn_text_paragraph_get(iv, 0).context : 0);
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
        litryn_quantity_length resolved = {0};
        const litryn_result s =
            litryn_quantity_resolve_em(q, context->values->font_size, &outcome, &resolved);
        if (s != LITRYN_OK || outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return s != LITRYN_OK ? s : LITRYN_ERROR_LIMIT;
        }
        q = resolved;
    }
    *out = 0;
    return q.absolute.numerator ? litryn_layout_from_length(q, out) : LITRYN_OK;
}

/* `leading`'s default (LANGUAGE §6): 1.2em of the paragraph's own font size, as layout and the
 * editor's presets read it (litryn_publishing_paragraph_default). */
litryn_quantity_length litryn_input_default_leading(void)
{
    litryn_quantity_length leading = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    (void)litryn_publishing_paragraph_default(LITRYN_PUBLISHING_LEADING, 0, &leading);
    return leading;
}

/* A line's strut for a leading: ten thirteenths of it above the baseline, the rest below. */
litryn_result litryn_input_leading_strut(litryn_layout_unit leading,
                                         litryn_line_geometry_strut *out)
{
    if (leading <= 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_layout_scale_ratio(leading, 10, 13, &out->above_baseline));
    out->below_baseline = leading - out->above_baseline;
    return LITRYN_OK;
}

/* Whether paragraph i is an object on lines of its own with a wrap, before more of its text: it
 * takes no room there (LANGUAGE "Text wrap"). A margin note and a free object take none with or
 * without one. */
static bool wrapped_object(const litryn_text_itemization_view *iv, size_t i)
{
    const litryn_text_paragraph_record *own = litryn_text_paragraph_of(iv, i);
    return own->object && own->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE &&
           !litryn_text_edge_beside(own->edge) && litryn_input_goes_on(iv, i);
}

/* An object at its column's top or bottom, a margin note or one with a wrap, and its caption stand
 * apart from a paragraph box around where they are written: the box holds the text that stays in
 * it. */
bool litryn_input_apart(const litryn_text_itemization_view *iv, size_t i)
{
    return litryn_text_paragraph_of(iv, i)->edge != LITRYN_TEXT_EDGE_NONE || wrapped_object(iv, i);
}

/* Whether paragraph i's line takes no room and stands at the place of the line after it, which it
 * goes with: a list's marker, or an object on lines of its own beside its text or with a wrap. */
static bool hangs(const litryn_text_itemization_view *iv, size_t i)
{
    return litryn_text_paragraph_of(iv, i)->list_marker || wrapped_object(iv, i) ||
           (litryn_text_edge_beside(litryn_text_paragraph_of(iv, i)->edge) &&
            litryn_input_goes_on(iv, i));
}

static litryn_typography_table_place context_table(const litryn_text_itemization_view *iv, size_t i)
{
    return litryn_typography_context_table(
        iv->typography, i < iv->paragraph_count
                            ? litryn_text_context_at(iv, litryn_text_paragraph_get(iv, i).context)
                            : NULL);
}

/* Input paragraph i's paragraph box (LANGUAGE §6): its own, or for a list's marker its item's, in
 * whose run it hangs; or NULL. */
const litryn_paragraph_box *litryn_input_paragraph_box(const litryn_text_itemization_view *iv,
                                                       size_t i)
{
    const litryn_text_paragraph_record *p =
        i < iv->paragraph_count ? litryn_text_paragraph_of(iv, i) : NULL;
    if (!p || litryn_input_apart(iv, i))
    {
        return NULL;
    }
    while ((p->list_marker || p->edge != LITRYN_TEXT_EDGE_NONE) && i + 1 < iv->paragraph_count)
    {
        /* Markers in a run (an item opening with a list) share the line after them. */
        p = litryn_text_paragraph_of(iv, ++i);
    }
    return p->edge != LITRYN_TEXT_EDGE_NONE ? NULL : p->paragraph_defaults->box;
}

/* Whether paragraphs i and j share one box: both have one, it is the same box, and both stand in
 * one table cell or in none (a box in a cell stands in that cell alone). */
static bool same_box(const litryn_text_itemization_view *iv, size_t i, size_t j)
{
    const litryn_paragraph_box *x = litryn_input_paragraph_box(iv, i);
    const litryn_paragraph_box *y = litryn_input_paragraph_box(iv, j);
    if (!x || !y || (x != y && !litryn_paragraph_box_equal(x, y)))
    {
        return false;
    }
    const litryn_typography_table_place a = context_table(iv, i);
    const litryn_typography_table_place b = context_table(iv, j);
    return a.row == b.row && a.ordinal == b.ordinal;
}

/* Paragraph i's box insets materialized, top, right, bottom, left (zeros without a box), and
 * whether it opens or closes a run of paragraphs sharing it. A list's marker stands in its item's
 * run and opens or closes none: the paragraphs around it do. */
litryn_result litryn_input_paragraph_box_sides(const litryn_text_itemization_view *iv, size_t i,
                                               litryn_layout_unit sides[4], bool *opens,
                                               bool *closes)
{
    const litryn_paragraph_box *box = litryn_input_paragraph_box(iv, i);
    *opens = *closes = false;
    if (!box)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        if (box->inset[k].absolute.numerator)
        {
            TRY(litryn_layout_from_length(box->inset[k], &sides[k]));
        }
    }
    if (litryn_text_paragraph_of(iv, i)->list_marker)
    {
        return LITRYN_OK;
    }
    size_t before = i;
    size_t after = i + 1;
    while (before > 0 && (litryn_text_paragraph_of(iv, before - 1)->list_marker ||
                          litryn_input_apart(iv, before - 1)))
    {
        --before;
    }
    while (after < iv->paragraph_count &&
           (litryn_text_paragraph_of(iv, after)->list_marker || litryn_input_apart(iv, after)))
    {
        ++after;
    }
    *opens = !before || !same_box(iv, before - 1, i);
    *closes = after == iv->paragraph_count || !same_box(iv, i, after);
    return LITRYN_OK;
}

/* Edge k of a grid's columns, from the table's left: 0 the first column's left, `columns` the
 * last column's right. Columns each `1fr` share the rest evenly, each edge rounded once. */
litryn_result litryn_input_table_edge(const litryn_native_table_grid *g, unsigned k,
                                      litryn_layout_unit *out)
{
    if (g->edges)
    {
        *out = g->edges[k];
        return LITRYN_OK;
    }
    if (!g->widths)
    {
        *out = 0;
        return k ? litryn_layout_scale_ratio(g->rest, k, g->parts, out) : LITRYN_OK;
    }
    return litryn_native_table_walk_edges(g, k, NULL, out);
}

/* Paragraph i's place in a table; all zero past the paragraphs. */
/* What a table or object spanning `span` columns resolves against (table_spans): the narrowest
 * column without a span, the span's own measure, or every column's past them. */
static litryn_layout_unit span_measure(const litryn_vector *spans, unsigned span)
{
    if (!spans->length)
    {
        return 0; /* No column measured: the story stands in no frame. */
    }
    const litryn_layout_unit *measure = spans->data;
    const size_t all = spans->length - 1;
    return span < all ? measure[span] : measure[all];
}

litryn_result litryn_input_table_place_of(const litryn_text_itemization_view *iv, size_t i,
                                          const litryn_vector *measures, table_place *out)
{
    *out = (table_place){0};
    const litryn_typography_table_place place = context_table(iv, i);
    if (!place.row)
    {
        return LITRYN_OK;
    }
    const litryn_table_part *row = litryn_typography_table_part_at(iv->typography, place.row);
    const litryn_table *t = row ? litryn_typography_table_at(iv->typography, row->table) : NULL;
    if (!t || place.ordinal >= row->cells)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its written cell, or the record its row's bare cells share (litryn_table_part.bare). */
    const litryn_table_part *cell =
        litryn_typography_table_part_at(iv->typography, place.cell ? place.cell : row->bare);
    /* Its columns' measure: the narrowest column's, or its span's. */
    const litryn_layout_unit measure = span_measure(measures, t->span);
    litryn_native_table_grid grid;
    TRY(litryn_native_table_columns(iv->typography, t, measure, &grid));
    const litryn_table_cell *own = &litryn_typography_row_cells(iv->typography, row)[place.ordinal];
    if (own->span > t->columns - own->column || own->column > t->columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit start;
    litryn_layout_unit end;
    TRY(litryn_input_table_edge(&grid, own->column, &start));
    TRY(litryn_input_table_edge(&grid, own->column + own->span, &end));
    *out = (table_place){.table = t,
                         .row = row,
                         .cell = cell,
                         .table_index = row->table,
                         .row_part = place.row,
                         .ordinal = place.ordinal,
                         .left = grid.left + start,
                         .side_offset = grid.side_offset,
                         .right = grid.left + end,
                         .align = cell ? cell->vertical_align : 0,
                         .measure = measure,
                         .fits = grid.fits};
    const litryn_quantity_length *inset = cell && cell->inset ? cell->box.inset : t->cell_inset;
    for (size_t k = 0; k < 4; ++k)
    {
        if (inset[k].absolute.numerator)
        {
            TRY(litryn_layout_from_length(inset[k], &out->inset[k]));
        }
    }
    return LITRYN_OK;
}

/* The quarter turns of the table cell paragraph i is in (`rotation`, LANGUAGE §8), or zero. */
unsigned char litryn_input_cell_turn(const litryn_text_itemization_view *iv, size_t i)
{
    const litryn_typography_table_place place = context_table(iv, i);
    const litryn_table_part *cell =
        place.row && place.cell ? litryn_typography_table_part_at(iv->typography, place.cell)
                                : NULL;
    return cell ? cell->turn : 0;
}

/* Whether paragraphs i and j are in one cell (one row of one table and one ordinal), one row, or
 * one table. */
bool litryn_input_same_cell(const table_place *a, const table_place *b)
{
    return a->table && b->table && a->row_part == b->row_part && a->ordinal == b->ordinal;
}

bool litryn_input_same_row(const table_place *a, const table_place *b)
{
    return a->table && b->table && a->row_part == b->row_part;
}

bool litryn_input_same_table(const table_place *a, const table_place *b)
{
    return a->table && b->table && a->table_index == b->table_index;
}

/* The table whose caption paragraph i is, plus one, or zero. */
static size_t caption_table(const litryn_text_itemization_view *iv, size_t i)
{
    const litryn_typography_table_place place = context_table(iv, i);
    return place.row ? 0 : place.table;
}

/* Whether a box draws a fill, or a line at its top (edge 0) or bottom (2). */
static bool box_draws(const litryn_paragraph_box *box, unsigned edge)
{
    return (box->paint.paints & LITRYN_PUBLISHING_FILLED) ||
           (box->edged ? (box->edges.written & (1u << edge)) && box->edges.edge[edge].line.painted
                       : (box->paint.paints & LITRYN_PUBLISHING_STROKED) != 0);
}

/* Whether a table draws a line or a fill at its top (edge 0) or bottom (2): its own box, its first
 * or last row's, or a cell's there. `at` is its first or last paragraph. */
static bool table_draws(const litryn_text_itemization_view *iv, const litryn_table *t, size_t at,
                        unsigned edge)
{
    const litryn_typography_result *r = iv->typography;
    const unsigned end = edge ? t->rows - 1 : 0;
    const litryn_table_part *row = litryn_typography_table_part_at(r, t->first_row + end + 1);
    const litryn_table_part *bare = row ? litryn_typography_table_part_at(r, row->bare) : NULL;
    if (!row || box_draws(&t->box, edge) || box_draws(&row->box, edge) ||
        (bare && box_draws(&bare->box, edge)) ||
        (t->alternating && !row->header && !row->footer && (end - t->header_rows) % 2 == 1 &&
         box_draws(&t->alternate, edge)))
    {
        return row != NULL;
    }
    /* Its written cells, one of an earlier row where it spans down to the last. */
    const size_t table = context_table(iv, at).table;
    for (size_t i = at; i < iv->paragraph_count; i = edge ? i - 1 : i + 1)
    {
        const litryn_typography_table_place place = context_table(iv, i);
        const litryn_table_part *cell = litryn_typography_table_part_at(r, place.cell);
        const litryn_table_part *own = litryn_typography_table_part_at(r, place.row);
        if (place.table != table || !own || (!edge && own != row))
        {
            break;
        }
        const unsigned down = cell && cell->row_span > 1 ? cell->row_span - 1 : 0;
        if (cell && (!edge || own->ordinal + down >= end) && box_draws(&cell->box, edge))
        {
            return true;
        }
    }
    return false;
}

/* The space above the table paragraph i opens and below the one it closes (LANGUAGE "Built-in
 * looks"): text beside an edge that draws stands 6pt off it, or the space after a paragraph there
 * where that is more; its caption there keeps its own. `above` is the space what came before left,
 * negative with nothing before it. */
static litryn_result table_spaces(const litryn_text_itemization_view *iv, size_t i, size_t table,
                                  unsigned char cell, litryn_layout_unit above,
                                  litryn_layout_unit out[2])
{
    const litryn_table *t = litryn_typography_table_at(iv->typography, table);
    litryn_layout_unit least;
    litryn_layout_unit own = 0;
    TRY(litryn_layout_from_length(
        (litryn_quantity_length){.absolute = {1, 12, false}, .em = {0, 1, false}}, &least));
    if (t->space_after.absolute.numerator)
    {
        TRY(litryn_layout_from_length(t->space_after, &own));
    }
    if ((cell & LITRYN_PUBLISHING_TABLE_OPENS) && above >= 0 && above < least &&
        !(i && caption_table(iv, i - 1) == table + 1) && table_draws(iv, t, i, 0))
    {
        out[0] = least - above;
    }
    if ((cell & LITRYN_PUBLISHING_TABLE_CLOSES) && caption_table(iv, i + 1) != table + 1 &&
        table_draws(iv, t, i, 2))
    {
        out[1] = own > least ? own : least;
    }
    return LITRYN_OK;
}

/* An object's `x` and `y` nudge in layout units, of either sign: its magnitude rounded as any
 * length's is, so a nudge and its opposite are exact opposites. */
litryn_result litryn_input_figure_nudge(const litryn_quantity_length nudge[2],
                                        litryn_layout_unit out[2])
{
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_quantity_length magnitude = nudge[k];
        magnitude.absolute.negative = false;
        out[k] = 0;
        if (magnitude.absolute.numerator)
        {
            TRY(litryn_layout_from_length(magnitude, &out[k]));
            out[k] = nudge[k].absolute.negative ? -out[k] : out[k];
        }
    }
    return LITRYN_OK;
}

/* The \\footnote whose body holds a paragraph, by its context: LITRYN_TYPOGRAPHY_NONE for none. */
static size_t footnote_of(const litryn_text_itemization_view *items, size_t paragraph)
{
    for (size_t at = litryn_text_paragraph_get(items, paragraph).context;
         at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_text_context_at(items, at);
        const size_t parent = c ? litryn_typography_parent(c, at) : at;
        if (parent != LITRYN_TYPOGRAPHY_NONE && parent >= at)
        {
            return LITRYN_TYPOGRAPHY_NONE;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
        {
            return at;
        }
        at = parent;
    }
    return LITRYN_TYPOGRAPHY_NONE;
}

bool litryn_input_footnote_body(const litryn_text_itemization_view *items, size_t paragraph)
{
    return footnote_of(items, paragraph) != LITRYN_TYPOGRAPHY_NONE;
}

bool litryn_input_goes_on(const litryn_text_itemization_view *iv, size_t i)
{
    return i + 1 < iv->paragraph_count && footnote_of(iv, i) == footnote_of(iv, i + 1);
}

/* A paragraph's immutable frame inputs. The driver owns one reference for each
 * holder. Its prefix carries the space left by the preceding table. */
typedef struct input_row
{
    litryn_allocator allocator;
    size_t references;
    litryn_paragraph_inputs values;
    litryn_line_geometry_strut strut;
    litryn_layout_unit above;
    litryn_u64 flags;
} input_row;

static void input_hold(void *user, const void *record)
{
    (void)user;
    ++((input_row *)record)->references;
}

static void input_drop(void *user, const void *record)
{
    (void)user;
    input_row *r = (input_row *)record;
    if (!--r->references)
    {
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(input_row));
    }
}

static const litryn_driver_records input_records = {.hold = input_hold, .drop = input_drop};

static const input_row *read_input(layout_inputs *in, size_t i)
{
    return litryn_driver_record_at(in->rows.sequence, &in->reader, i);
}

const litryn_paragraph_inputs *litryn_layout_inputs_at(void *user, size_t i)
{
    return &read_input(user, i)->values;
}

static size_t placed_count(const litryn_native_presentation *p)
{
    return p->inputs ? p->inputs->count : 0;
}

static const litryn_paragraph_inputs *placed_input(const litryn_native_presentation *p, size_t i)
{
    litryn_driver_cursor c;
    (void)litryn_driver_cursor_begin(p->inputs->rows.sequence, i, &c);
    const input_row *row = litryn_driver_cursor_record(&c);
    return &row->values;
}

void litryn_layout_inputs_drop(layout_inputs *in)
{
    if (in)
    {
        litryn_driver_sequence_drop(in->rows.sequence);
        litryn_deallocate(in->allocator, in, sizeof(*in), _Alignof(layout_inputs));
    }
}

static bool keeps_equal(litryn_paragraph_keep x, litryn_paragraph_keep y)
{
    return x.minimum_before == y.minimum_before && x.minimum_after == y.minimum_after &&
           x.with_next == y.with_next && x.together == y.together;
}

static bool pairs_equal(const litryn_layout_unit x[2], const litryn_layout_unit y[2])
{
    return x[0] == y[0] && x[1] == y[1];
}

/* Whether two paragraphs' inputs are the same, field by field. */
static bool rows_equal(const litryn_paragraph_inputs *x, const litryn_paragraph_inputs *y)
{
    return x->spacing.before == y->spacing.before && x->spacing.after == y->spacing.after &&
           keeps_equal(x->keep, y->keep) && x->side.object == y->side.object &&
           x->side.table == y->side.table && x->kept_before == y->kept_before &&
           x->first_floor == y->first_floor && x->indent == y->indent &&
           x->hanging_end == y->hanging_end && pairs_equal(x->insets, y->insets) &&
           pairs_equal(x->line_indents, y->line_indents) && x->split_gutter == y->split_gutter &&
           x->row_height == y->row_height && pairs_equal(x->table_spaces, y->table_spaces) &&
           pairs_equal(x->cell_edges, y->cell_edges) && pairs_equal(x->nudges, y->nudges) &&
           x->split_lanes == y->split_lanes && x->span_columns == y->span_columns &&
           x->row_span == y->row_span && x->break_before == y->break_before && x->cell == y->cell &&
           x->row_role == y->row_role && x->cell_turn == y->cell_turn && x->anchor == y->anchor &&
           x->line_oriented == y->line_oriented && x->grid_align == y->grid_align;
}

static litryn_result input_equal(void *user, const litryn_driver_chunk *x,
                                 const litryn_driver_chunk *y, bool *equal)
{
    (void)user;
    const input_row *a = x->record;
    const input_row *b = y->record;
    *equal = a->above == b->above && a->flags == b->flags &&
             a->values.opens_first == b->values.opens_first &&
             a->strut.above_baseline == b->strut.above_baseline &&
             a->strut.below_baseline == b->strut.below_baseline &&
             a->strut.ascent == b->strut.ascent && a->strut.descent == b->strut.descent &&
             rows_equal(&a->values, &b->values);
    return LITRYN_OK;
}

static void input_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const input_row *r = chunk->record;
    *shape = chunk->flags ^ (litryn_u64)r->values.indent ^ (litryn_u64)r->strut.above_baseline;
}

/* Whether paragraph i's line takes no room and stands where the next line of text does: a list's
 * marker, a margin note, a free object, or an object on lines of its own with a wrap. */
static bool takes_no_room(const litryn_text_itemization_view *iv, size_t i)
{
    const litryn_text_paragraph_record *p = litryn_text_paragraph_of(iv, i);
    return p->list_marker || litryn_text_edge_beside(p->edge) ||
           (p->object && p->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE);
}

/* The paragraph on whose first line paragraph i's stands, as the pages place it: past those that
 * take no room, and the objects at their column's edge among them, to the text's last; itself
 * where it takes room. */
static size_t line_of(const litryn_text_itemization_view *iv, size_t i)
{
    size_t at = i;
    while (at + 1 < iv->paragraph_count &&
           (takes_no_room(iv, at) || (at != i && litryn_input_apart(iv, at))))
    {
        ++at;
    }
    return at;
}

/* The paragraphs paragraph_inputs reads beside paragraph i, [*first, *last]: its neighbours past
 * those taking no room and the objects standing apart from the text between them (a marker's item,
 * the run a paragraph box spans), and the paragraphs of a table it is in or captions, with their
 * own neighbours. */
static void paragraph_reach(const litryn_text_itemization_view *iv, size_t i, size_t *first,
                            size_t *last)
{
    const size_t n = iv->paragraph_count;
    size_t before = i;
    while (before > 0 && (takes_no_room(iv, before - 1) || litryn_input_apart(iv, before - 1)))
    {
        --before;
    }
    size_t after = i + 1;
    while (after < n && (takes_no_room(iv, after) || litryn_input_apart(iv, after)))
    {
        ++after;
    }
    const size_t table = context_table(iv, i).table;
    while (table && before > 0 && context_table(iv, before - 1).table == table)
    {
        --before;
    }
    while (table && after < n && context_table(iv, after).table == table)
    {
        ++after;
    }
    *first = before ? before - 1 : 0;
    *last = after < n ? after : n - 1;
}

/* Whether paragraph i and the one after it share a paragraph box or a table: the text either side
 * of the objects standing apart between them, neither a footnote's body. */
static bool runs_on(const litryn_text_itemization_view *iv, size_t i)
{
    size_t before = i;
    size_t after = i + 1;
    while (before > 0 && litryn_input_apart(iv, before))
    {
        --before;
    }
    while (after < iv->paragraph_count && litryn_input_apart(iv, after))
    {
        ++after;
    }
    if (after >= iv->paragraph_count)
    {
        return false;
    }
    const size_t table = context_table(iv, before).table;
    return ((table && context_table(iv, after).table == table) || same_box(iv, before, after)) &&
           !litryn_input_footnote_body(iv, before) && !litryn_input_footnote_body(iv, after);
}

litryn_result litryn_input_together(const litryn_text_itemization_view *iv,
                                    const layout_inputs *inputs, size_t *first, size_t *end)
{
    if (*first >= *end || *end > iv->paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (inputs && !(litryn_driver_sequence_flags(inputs->rows.sequence) &
                    (1u << INPUT_BOXES | 1u << INPUT_CELLS)))
    {
        return LITRYN_OK;
    }
    while (*first > 0 && runs_on(iv, *first - 1))
    {
        --*first;
    }
    while (*end < iv->paragraph_count && runs_on(iv, *end - 1))
    {
        ++*end;
    }
    return LITRYN_OK;
}

/* A footnote's body is read on its own page alone (runs_on). */
static litryn_result places_together(void *user, size_t paragraph, size_t *first, size_t *end)
{
    const input_places *p = user;
    *first = *end = paragraph;
    if (paragraph >= p->iv->paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((!litryn_input_paragraph_box(p->iv, paragraph) && !context_table(p->iv, paragraph).table) ||
        litryn_input_footnote_body(p->iv, paragraph))
    {
        return LITRYN_OK;
    }
    *end = paragraph + 1;
    return litryn_input_together(p->iv, p->inputs, first, end);
}

static int ascending(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a;
    const size_t y = *(const size_t *)b;
    return (x > y) - (x < y);
}

/* The paragraphs a stand-in at logical `start` is marked in: the last one starting before it and
 * those starting there. */
static litryn_result mark_at(input_places *p, size_t start)
{
    litryn_text_cursor at = {0};
    const size_t count = p->iv->paragraph_count;
    const size_t reached = litryn_text_cursor_seek_byte(&at, p->iv->chunks, start, true)->index;
    size_t last = reached ? reached - 1 : 0;
    while (last < count && litryn_text_paragraph_at(p->iv, &at, last).logical_start <= start)
    {
        const size_t i = last++;
        if (last == count || litryn_text_paragraph_at(p->iv, &at, last).logical_start >= start)
        {
            TRY(litryn_vector_append(&p->marked, &i, 1));
        }
    }
    return LITRYN_OK;
}

static litryn_result places_anywhere(void *user, size_t from, size_t *paragraph)
{
    input_places *p = user;
    const size_t count = p->iv->paragraph_count;
    if (!from)
    {
        /* The stand-ins layout found before it placed anything. */
        p->marked.length = p->next = 0;
        const litryn_text_layout_stand_in *stood = p->stood ? p->stood->data : NULL;
        for (size_t i = 0; stood && i < p->stood->length; ++i)
        {
            TRY(mark_at(p, stood[i].logical_start));
        }
        if (p->marked.length)
        {
            qsort(p->marked.data, p->marked.length, sizeof(size_t), ascending);
        }
    }
    const size_t *marked = p->marked.data;
    while (p->next < p->marked.length && marked[p->next] < from)
    {
        ++p->next;
    }
    size_t at = litryn_text_sequence_find(p->iv->chunks, from,
                                          LITRYN_TEXT_PART_OBJECT | LITRYN_TEXT_PART_MALFORMED);
    at = p->next < p->marked.length && marked[p->next] < at ? marked[p->next] : at;
    *paragraph = at < count ? at : SIZE_MAX;
    return LITRYN_OK;
}

litryn_result litryn_input_places_init(input_places *p, litryn_allocator a,
                                       const litryn_text_itemization_view *iv,
                                       const layout_inputs *inputs, const litryn_vector *stood)
{
    *p = (input_places){.iv = iv, .inputs = inputs, .stood = stood};
    return litryn_vector_init(&p->marked, a, sizeof(size_t), _Alignof(size_t));
}

void litryn_input_places_destroy(input_places *p)
{
    litryn_vector_destroy(&p->marked);
}

litryn_glyph_geometry_places litryn_input_places_of(input_places *p)
{
    return (litryn_glyph_geometry_places){
        .together = places_together, .anywhere = places_anywhere, .user = p};
}

litryn_result litryn_input_declared_strut(void *user,
                                          const litryn_line_geometry_strut_request *request,
                                          litryn_line_geometry_strut *out)
{
    layout_inputs *in = user;
    if (request->paragraph >= in->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = read_input(in, request->paragraph)->strut;
    return LITRYN_OK;
}

/* Input paragraph i's layout inputs, its flags among them, from its own settings, its neighbours'
 * (paragraph_reach) and *above, the space the paragraphs before it left, which it carries on. */
/* Paragraph i's own break before, before any moves to a neighbour (place_moves): a table's
 * paragraphs break nowhere of their own. */
static unsigned char own_break(const inputs_context *c, size_t i)
{
    const litryn_publishing_paragraph *local =
        litryn_text_paragraph_of(c->iv, i)->paragraph_defaults;
    return context_table(c->iv, i).table
               ? 0
               : (unsigned char)(local->specified & (1u << LITRYN_PUBLISHING_BREAK_BEFORE)
                                     ? local->break_before
                                     : c->paragraph->break_before);
}

static litryn_result paragraph_inputs(const inputs_context *c, input_row *in, size_t i,
                                      litryn_layout_unit *carried)
{
    const litryn_text_itemization_view *iv = c->iv;
    const litryn_text_paragraph stands = litryn_text_paragraph_get(iv, i);
    const litryn_text_paragraph_record *own = stands.record;
    const litryn_publishing_paragraph *paragraph = c->paragraph;
    const litryn_layout_unit *lengths = c->lengths;
    const litryn_evaluated_snapshot *view = c->view;
    litryn_native_report *report = c->report;
    litryn_layout_unit above = *carried;
    unsigned flags = 0;
    /* This built-in spacing policy depends only on resolved paragraph
     * identity/style, never on a provisional line count or geometry. */
    const litryn_block_layout_spacing_request q = {.input_paragraph = i};
    litryn_block_layout_spacing spacing;
    litryn_result s = litryn_native_spacing((void *)c->items, &q, &spacing);
    /* The story's space before and after, an em of each paragraph's own font size. */
    for (size_t field = LITRYN_PUBLISHING_SPACE_BEFORE;
         s == LITRYN_OK && field <= LITRYN_PUBLISHING_SPACE_AFTER; ++field)
    {
        litryn_layout_unit *into =
            field == LITRYN_PUBLISHING_SPACE_BEFORE ? &spacing.before : &spacing.after;
        if (!(paragraph->specified & (1u << field)))
        {
            continue;
        }
        *into = lengths[field];
        if (paragraph->lengths[field].em.numerator)
        {
            s = litryn_input_paragraph_length(iv, i, paragraph->lengths[field], into);
        }
    }
    const litryn_publishing_paragraph *local = own->paragraph_defaults;
    litryn_layout_unit local_lengths[LITRYN_PUBLISHING_PARAGRAPH_LENGTHS] = {0};
    for (size_t field = 0; s == LITRYN_OK && field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++field)
    {
        if (local->specified & (1u << field))
        {
            s = litryn_input_paragraph_length(iv, i, local->lengths[field], &local_lengths[field]);
        }
    }
    /* A line taking no room has the strut of the line it stands on, so that the two share their
     * baseline and none of it stands above a column's top. */
    const size_t line = line_of(iv, i);
    const litryn_publishing_paragraph *leads =
        litryn_text_paragraph_of(iv, line)->paragraph_defaults;
    const bool leading_own = (leads->specified & (1u << LITRYN_PUBLISHING_LEADING)) != 0;
    litryn_line_geometry_strut strut = c->story_strut;
    if (s == LITRYN_OK && (leading_own || !c->has_story_strut))
    {
        /* By default 1.2em of the paragraph's own font size (LANGUAGE §6). */
        litryn_layout_unit leading = local_lengths[LITRYN_PUBLISHING_LEADING];
        if (line != i || !leading_own)
        {
            s = litryn_input_paragraph_length(iv, line,
                                              leading_own
                                                  ? leads->lengths[LITRYN_PUBLISHING_LEADING]
                                                  : litryn_input_default_leading(),
                                              &leading);
        }
        s = s == LITRYN_OK ? litryn_input_leading_strut(leading, &strut) : s;
    }
    if (s == LITRYN_OK && litryn_input_footnote_body(iv, i))
    {
        /* A note's space before is the space above its footnote area, its text owner's
         * `footnote-space:` (LANGUAGE "Notes"). */
        s = litryn_input_paragraph_length(iv, i, c->notes_space, &spacing.before);
    }
    else if (local->specified & (1u << LITRYN_PUBLISHING_SPACE_BEFORE))
    {
        spacing.before = local_lengths[LITRYN_PUBLISHING_SPACE_BEFORE];
    }
    if (local->specified & (1u << LITRYN_PUBLISHING_SPACE_AFTER))
    {
        spacing.after = local_lengths[LITRYN_PUBLISHING_SPACE_AFTER];
    }
    /* 24pt after the last paragraph of a title block (litryn_typography_title_end). */
    if (s == LITRYN_OK &&
        litryn_typography_title_end(
            iv->typography, stands.context,
            i + 1 < iv->paragraph_count ? litryn_text_paragraph_get(iv, i + 1).context : 0))
    {
        s = litryn_input_paragraph_length(
            iv, i, (litryn_quantity_length){.absolute = {1, 3, false}, .em = {0, 1, false}},
            &spacing.after);
    }
    /* The text after a block inside its paragraph goes on from it (LANGUAGE §12): no
     * space before, and no first indent below. */
    const bool continues = own->continues;
    if (continues)
    {
        spacing.before = 0;
    }
    litryn_layout_unit indent = 0;
    if (s == LITRYN_OK && (local->specified & (1u << LITRYN_PUBLISHING_START_INDENT)))
    {
        s = litryn_input_paragraph_length(iv, i, local->start_indent, &indent);
    }
    litryn_layout_unit hanging = 0;
    if (s == LITRYN_OK && own->list_marker)
    {
        /* The marker ends its item's `marker-gap:` (LANGUAGE §6), else 0.5em, an em of
         * the item's font size, before the item's indent. A marker before
         * another, of an item opening with a list (LANGUAGE §12), or before a table's
         * cell, of an item opening with a table, hangs at its own item's indent, which
         * its context holds: the next paragraph is the inner item's marker, of no indent,
         * or a cell's, whose table the item's indent places. */
        litryn_layout_unit gap = 0;
        const litryn_publishing_paragraph *next =
            i + 1 < iv->paragraph_count ? litryn_text_paragraph_of(iv, i + 1)->paragraph_defaults
                                        : NULL;
        /* Its item's paragraph, whose font size an em of its indent takes. */
        size_t item = i + 1;
        if (next &&
            (litryn_text_paragraph_of(iv, i + 1)->list_marker || context_table(iv, i + 1).row))
        {
            const litryn_typography_context *listed = litryn_text_context_at(iv, stands.context);
            next = listed && listed->list_item ? listed->paragraph_defaults : NULL;
            item = i;
        }
        if (!next || (!next->start_indent.absolute.numerator && !next->start_indent.em.numerator))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (s == LITRYN_OK)
        {
            const litryn_quantity_length half = {.absolute = {0, 1, false}, .em = {1, 2, false}};
            s = litryn_input_paragraph_length(
                iv, item,
                (next->specified & (1u << LITRYN_PUBLISHING_MARKER_GAP)) ? next->marker_gap : half,
                &gap);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_input_paragraph_length(iv, item, next->start_indent, &hanging);
        }
        hanging = hanging > gap ? hanging - gap : 1;
        spacing = (litryn_block_layout_spacing){0};
    }
    /* A margin note (`outside`, `inside`, LANGUAGE §5) or a free object (`free`) is placed
     * as a marker is: its line, of no extent, shares the next line's place, its anchor's,
     * and it paints in the page margin beside it or at its column's left edge
     * (collect_figures). Text after it is its anchor line: one written last in its text
     * has none. */
    const bool margin = litryn_text_edge_beside(own->edge);
    /* An object on lines of its own with a wrap (LANGUAGE "Text wrap") takes no room in
     * its text: its line is placed as a margin note's, sharing its anchor line's place,
     * and its box stands where the text before it ends, or at its column's top or
     * bottom, the text going around it (collect_figures). One written last in its text
     * stands as with no wrap. */
    const bool unroomed = wrapped_object(iv, i);
    if (s == LITRYN_OK && (margin || unroomed))
    {
        /* In the margin, no indent of a list or block around it reaches it. Written last
         * in its text, with no line after it to hang on, it takes its own line there, a
         * problem (collect_figures). */
        indent = 0;
        hanging = hangs(iv, i) ? 1 : 0;
        spacing = (litryn_block_layout_spacing){0};
    }
    /* Its first and end indents (LANGUAGE §4), which a marker never takes: the end one
     * narrows every line, the first one only its first line of text, and not a drop cap's
     * nor a block object's. */
    litryn_layout_unit first = 0;
    litryn_layout_unit end = 0;
    if (s == LITRYN_OK && !hanging && !own->object && !continues &&
        (local->specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)) &&
        !((local->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && local->drop_cap))
    {
        /* Its parts take one sign (the reader refuses mixed ones). */
        const litryn_quantity_length f = local->first_indent;
        s = litryn_input_paragraph_length(iv, i, f, &first);
        first = (f.absolute.numerator ? f.absolute.negative : f.em.negative) ? -first : first;
        /* The first paragraph of a text, or one directly after a heading or an element
         * whose `indent-after` is false, takes no positive first indent its scope
         * inherits; a hang stays (LANGUAGE §4). */
        first = own->unindented && first > 0 ? 0 : first;
    }
    if (s == LITRYN_OK && !hanging && (local->specified & (1u << LITRYN_PUBLISHING_END_INDENT)))
    {
        s = litryn_input_paragraph_length(iv, i, local->end_indent, &end);
    }
    if (s == LITRYN_OK && end)
    {
        s = indent > INT64_MAX - end ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        indent += s == LITRYN_OK ? end : 0;
    }
    /* Typography refused a first indent reaching past the start edge; an end indent and
     * rounding never make it so. */
    if (s == LITRYN_OK && first < 0 && indent - end + first < 0)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    flags |= (first != 0 || end != 0) ? 1u << INPUT_LINES : 0u;
    in->values.line_indents[0] = first;
    in->values.line_indents[1] = end;
    /* Its paragraph box (LANGUAGE §6): the left and right insets narrow its measure,
     * the left one moving its lines; the top inset opens a run of paragraphs sharing
     * the box and the bottom one closes it, after and before their own spacing. */
    litryn_layout_unit sides[4] = {0};
    bool opens = false, closes = false;
    if (s == LITRYN_OK)
    {
        s = litryn_input_paragraph_box_sides(iv, i, sides, &opens, &closes);
    }
    /* A table's cell (LANGUAGE §8): narrowed and moved to its cell by the box's left and
     * right insets, its cell's top inset space inside its first paragraph (a marker's
     * item's) and its bottom inset after its last, where the paragraph's own spacing
     * stops. Its row and cell open and close where its neighbours leave them. */
    table_place here = {0};
    unsigned char cell = 0;
    litryn_layout_unit row_height = 0;
    if (s == LITRYN_OK)
    {
        s = litryn_input_table_place_of(iv, i, c->table_spans, &here);
    }
    /* An anchored object's `align` in its column (LANGUAGE §5): the left inset moves
     * its line, and so its paint, within the narrowest column's measure. */
    litryn_glyph_side_offset offset = {.table = here.side_offset};
    const unsigned place = own->object_place & LITRYN_TYPOGRAPHY_ALIGN_MASK;
    if (s == LITRYN_OK && own->object && place)
    {
        litryn_layout_unit width = 0;
        s = litryn_layout_from_length(own->object_width, &width);
        /* Within the columns it spans (LANGUAGE §5), as a spanning table's measure. */
        const unsigned spanned =
            local->specified & (1u << LITRYN_PUBLISHING_SPAN) ? local->span : 0;
        const litryn_layout_unit column = span_measure(c->table_spans, spanned);
        if (s == LITRYN_OK && width < column)
        {
            const litryn_layout_unit room = column - width;
            if (place < LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE)
            {
                sides[3] += place == 1 ? room / 2 : room;
            }
            else
            {
                /* Its empty line breaks the same on either side. Move it
                 * when the flow gives it a page, with its ink and tag. */
                offset.object = place == LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE ? room : -room;
            }
        }
    }
    in->values.side = offset;
    flags |= offset.object || offset.table ? 1u << INPUT_SIDES : 0u;
    /* A table's paragraphs span as it does (LANGUAGE §8): a cell's own other span stands
     * in set without it, at its text (problem 3086). */
    const unsigned own_span = local->specified & (1u << LITRYN_PUBLISHING_SPAN) ? local->span : 0;
    flags |= here.table && own_span && own_span != here.table->span ? 1u << INPUT_STOOD : 0u;
    /* A turned cell (`rotation`, LANGUAGE §8): text layout learns a quarter turn's
     * measure from its text. */
    const unsigned char turn = here.table && here.cell ? here.cell->turn : 0;
    if (s == LITRYN_OK && here.table && (c->table_unequal || !here.fits))
    {
        /* Not set: a table wider than its column, or in a thread of unequal ones; refused
         * at the cell's text, or at the call that made a generated table (doc.table,
         * LANGUAGE §9). */
        const size_t start = stands.logical_start;
        litryn_text_cursor at = {0};
        for (size_t k = 0; k < view->mapping_count && !report->has_origin; ++k)
        {
            const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(view, &at, k);
            if (start < m.source.logical_start ||
                start - m.source.logical_start >= m.source.logical_length)
            {
                continue;
            }
            if (m.component != SIZE_MAX)
            {
                report->origin = view->calls[view->components[m.component].call].whole;
                report->has_origin = true;
            }
            else if (m.source.origin.length)
            {
                report->origin = m.source.origin;
                report->has_origin = true;
            }
        }
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s == LITRYN_OK && here.table)
    {
        table_place before = {0};
        table_place after = {0};
        table_place spaced = {0};
        s = i ? litryn_input_table_place_of(iv, i - 1, c->table_spans, &before) : LITRYN_OK;
        s = s == LITRYN_OK ? litryn_input_table_place_of(iv, i + 1, c->table_spans, &after) : s;
        size_t prior = i;
        while (prior > 0 && litryn_text_paragraph_of(iv, prior - 1)->list_marker)
        {
            --prior;
        }
        s = s == LITRYN_OK && prior
                ? litryn_input_table_place_of(iv, prior - 1, c->table_spans, &spaced)
                : s;
        cell =
            (unsigned char)((litryn_input_same_cell(&before, &here)
                                 ? 0
                                 : LITRYN_PUBLISHING_CELL_OPENS) |
                            (litryn_input_same_row(&before, &here) ? 0
                                                                   : LITRYN_PUBLISHING_ROW_OPENS) |
                            (litryn_input_same_cell(&here, &after)
                                 ? 0
                                 : LITRYN_PUBLISHING_CELL_CLOSES) |
                            (litryn_input_same_row(&here, &after) ? 0
                                                                  : LITRYN_PUBLISHING_ROW_CLOSES) |
                            (litryn_input_same_table(&before, &here)
                                 ? 0
                                 : LITRYN_PUBLISHING_TABLE_OPENS) |
                            (litryn_input_same_table(&here, &after)
                                 ? 0
                                 : LITRYN_PUBLISHING_TABLE_CLOSES) |
                            (here.align + 1) << LITRYN_PUBLISHING_CELL_ALIGN_SHIFT);
        if (s == LITRYN_OK && (cell & LITRYN_PUBLISHING_ROW_CLOSES) &&
            here.row->min_height.absolute.numerator)
        {
            s = litryn_layout_from_length(here.row->min_height, &row_height);
        }
        const bool cell_opens = !litryn_input_same_cell(&spaced, &here);
        const bool cell_closes = (cell & LITRYN_PUBLISHING_CELL_CLOSES) != 0;
        spacing.before = cell_opens && !own->list_marker ? 0 : spacing.before;
        spacing.after = cell_closes ? 0 : spacing.after;
        /* A paragraph box in the cell (LANGUAGE "Where blocks stand") stands inside the
         * cell's insets: its own insets add to them where its run opens and closes. */
        sides[0] = (cell_opens ? here.inset[0] : 0) + (opens ? sides[0] : 0);
        sides[2] = (cell_closes ? here.inset[2] : 0) + (closes ? sides[2] : 0);
        /* An upright cell's lanes (LANGUAGE "Where blocks stand") stand in its content
         * (its edges, below): its insets narrow and move the lanes, not each lane. */
        const bool laned =
            !turn && (local->specified & (1u << LITRYN_PUBLISHING_SPLIT)) && local->split;
        sides[3] += laned ? 0 : here.left + here.inset[3];
        sides[1] += laned ? 0 : here.measure - here.right + here.inset[1];
        opens = cell_opens || opens;
        closes = cell_closes || closes;
        flags |= 1u << INPUT_CELLS;
    }
    in->values.cell = cell;
    in->values.row_height = row_height;
    /* Header and footer rows repeat after every break (LANGUAGE §8). */
    const unsigned char role = !here.table        ? LITRYN_PUBLISHING_ROW_BODY
                               : here.row->header ? LITRYN_PUBLISHING_ROW_HEADER
                               : here.row->footer ? LITRYN_PUBLISHING_ROW_FOOTER
                                                  : LITRYN_PUBLISHING_ROW_BODY;
    flags |= (role != LITRYN_PUBLISHING_ROW_BODY) ? 1u << INPUT_ROLES : 0u;
    in->values.row_role = role;
    /* A cell spanning rows (LANGUAGE §8): its rows, its own first. */
    const unsigned row_span =
        here.table && here.cell && here.cell->row_span > 1 ? here.cell->row_span : 0;
    flags |= (row_span != 0) ? 1u << INPUT_ROW_SPANS : 0u;
    in->values.row_span = row_span;
    /* A cell's content's edges from the column's left, inside its insets: a turned cell's
     * (`rotation`, LANGUAGE §8), which glyph geometry turns its lines in, and an upright
     * one's lanes' area. */
    const litryn_layout_unit edges[2] = {here.table ? here.left + here.inset[3] : 0,
                                         here.table ? here.right - here.inset[1] : 0};
    flags |= (turn != 0) ? 1u << INPUT_TURNS : 0u;
    in->values.cell_turn = turn;
    memcpy(in->values.cell_edges, edges, sizeof(in->values.cell_edges));
    /* A list's marker hangs at its item's indent, moved by the left inset alone: it
     * takes the whole column's measure, as every marker does. */
    flags |= (sides[1] || sides[3]) ? 1u << INPUT_INSETS : 0u;
    if (s == LITRYN_OK && (sides[1] || sides[3]) && !hanging)
    {
        s = indent > INT64_MAX - sides[1] - sides[3] ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        indent += s == LITRYN_OK ? sides[1] + sides[3] : 0;
    }
    /* Space inside the box, not before it: a region's top keeps the top inset where it
     * drops the space-before (LANGUAGE §7). */
    const litryn_layout_unit kept = opens && !hanging ? sides[0] : 0;
    if (s == LITRYN_OK && kept)
    {
        s = spacing.before > INT64_MAX - kept ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        spacing.before += s == LITRYN_OK ? kept : 0;
    }
    flags |= (kept != 0) ? 1u << INPUT_KEPT : 0u;
    /* An object at its column's top or bottom (LANGUAGE §5), with its caption, takes no
     * space before it where it is written: its space-after stands between it and the
     * text. */
    /* A margin note is no block at a column's edge (above). */
    const unsigned char edge = margin ? 0 : own->edge;
    if (edge && (!i || litryn_text_paragraph_of(iv, i - 1)->edge != edge))
    {
        spacing.before = kept;
    }
    flags |= (edge != 0) ? 1u << INPUT_ANCHORS : 0u;
    in->values.anchor = edge;
    /* A captioned figure's caption moves with its picture by the figure's `x` and `y`
     * (LANGUAGE §5): its lines stand that far from where the flow sets them, as the
     * picture's paint does (collect_figures); its object's line keeps its place. */
    litryn_layout_unit nudge[2] = {0, 0};
    if (s == LITRYN_OK && !own->object && own->object_nudged)
    {
        s = litryn_input_figure_nudge(own->object_nudge, nudge);
    }
    /* A table's cells and caption move with its rules and fills (paint_table). */
    const litryn_typography_table_place in_table = context_table(iv, i);
    const litryn_table *nudged_table =
        in_table.table ? litryn_typography_table_at(iv->typography, in_table.table - 1) : NULL;
    if (s == LITRYN_OK && nudged_table && nudged_table->nudged)
    {
        litryn_layout_unit more[2];
        s = litryn_input_figure_nudge(nudged_table->nudge, more);
        for (size_t k = 0; s == LITRYN_OK && k < 2; ++k)
        {
            s = (more[k] > 0 && nudge[k] > INT64_MAX - more[k]) ||
                        (more[k] < 0 && nudge[k] < INT64_MIN - more[k])
                    ? LITRYN_ERROR_LIMIT
                    : LITRYN_OK;
            nudge[k] += s == LITRYN_OK ? more[k] : 0;
        }
    }
    flags |= (nudge[0] || nudge[1]) ? 1u << INPUT_NUDGES : 0u;
    memcpy(in->values.nudges, nudge, sizeof(in->values.nudges));
    /* Its lanes (LANGUAGE §4), their gutter 1 em of its own font size unless written,
     * an em of it resolved the same way. */
    unsigned lanes = 0;
    litryn_layout_unit gutter = 0;
    if (s == LITRYN_OK && (local->specified & (1u << LITRYN_PUBLISHING_SPLIT)))
    {
        lanes = local->split;
        const litryn_typography_context *context = litryn_text_context_at(iv, stands.context);
        const litryn_quantity_length em = {.absolute = {0, 1, false}, .em = {1, 1, false}};
        litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
        litryn_quantity_length resolved = {0};
        s = context ? litryn_quantity_resolve_em(local->specified &
                                                         (1u << LITRYN_PUBLISHING_SPLIT_GUTTER)
                                                     ? local->split_gutter
                                                     : em,
                                                 context->values->font_size, &outcome, &resolved)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
        if (s == LITRYN_OK && outcome != LITRYN_QUANTITY_EVALUATED)
        {
            s = LITRYN_ERROR_LIMIT;
        }
        if (s == LITRYN_OK && resolved.absolute.numerator)
        {
            s = litryn_layout_from_length(resolved, &gutter);
        }
    }
    flags |= (lanes != 0) ? 1u << INPUT_LANES : 0u;
    in->values.split_lanes = lanes;
    /* The columns it spans (LANGUAGE §4), all of them as LITRYN_PUBLISHING_SPAN_ALL. A
     * table's paragraphs span as the table does (§8), and so does its caption when the
     * table spans. */
    const size_t caption_of = here.table ? 0 : caption_table(iv, i);
    const litryn_table *spanning = here.table ? here.table
                                   : caption_of
                                       ? litryn_typography_table_at(iv->typography, caption_of - 1)
                                       : NULL;
    const unsigned span = here.table || (spanning && spanning->span) ? spanning->span : own_span;
    flags |= (span != 0) ? 1u << INPUT_SPANS : 0u;
    in->values.span_columns = span;
    /* On the document's baseline grid (LANGUAGE §4). */
    const bool aligned = (local->specified & (1u << LITRYN_PUBLISHING_BASELINE_GRID_ALIGN)) &&
                         local->baseline_grid_align;
    flags |= aligned ? 1u << INPUT_GRID : 0u;
    in->values.grid_align = aligned;
    in->values.split_gutter = gutter;
    in->values.kept_before = kept;
    if (s == LITRYN_OK)
    {
        litryn_layout_unit spaces[2] = {0, 0};
        if (here.table)
        {
            s = table_spaces(iv, i, here.table_index, cell, above, spaces);
        }
        /* What the next paragraph stands below: not a marker, nor an object its text goes
         * around. */
        if (here.table)
        {
            above = spaces[1];
        }
        else if (!hanging && !margin && !unroomed && !own->edge)
        {
            above = spacing.after;
        }
        memcpy(in->values.table_spaces, spaces, sizeof(spaces));
    }
    if (s == LITRYN_OK && closes && !hanging)
    {
        s = spacing.after > INT64_MAX - sides[2] ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        spacing.after += s == LITRYN_OK ? sides[2] : 0;
    }
    in->values.insets[0] = sides[3];
    in->values.insets[1] = sides[1];
    flags |= (indent != 0 || sides[1] || sides[3] || first != 0 || hanging != 0)
                 ? 1u << INPUT_INDENTS
                 : 0u;
    /* A margin note's line keeps its text's strut: its box paints in the margin; so does
     * an object's with a wrap, which takes no room. */
    if (s == LITRYN_OK && own->object && !margin && !unroomed)
    {
        litryn_layout_unit height = 0;
        s = litryn_layout_from_length(own->object_height, &height);
        strut = (litryn_line_geometry_strut){.above_baseline = height};
    }
    /* At a column's top its line stands by the body text's leading above the baseline,
     * or its content's ascent where that is more, never lower than by its own height
     * (LANGUAGE "Frame alignment"); an object's, a note's or a table's by its own height.
     * Without a paragraph whose own leading reaches higher, every line stands by its own
     * height alike. */
    const litryn_layout_unit floor = own->object || here.table || litryn_input_footnote_body(iv, i)
                                         ? -1
                                         : c->body_strut.above_baseline;
    flags |= (floor >= 0 && floor < strut.above_baseline) ? 1u << INPUT_FLOORS : 0u;
    in->values.first_floor = floor;
    /* A generated marker is one short line placed against its item. */
    /* Its composer (LANGUAGE §6): its own composition's, else the story's; a ragged
     * paragraph balancing its lines weighs them all at once, by the paragraph's. */
    const litryn_composition_spec *chosen =
        own->paragraph_composition.present ? &own->paragraph_composition : c->composition;
    const litryn_publishing_paragraph *defaults = own->paragraph_defaults;
    const bool balanced = defaults &&
                          (defaults->specified & (1u << LITRYN_PUBLISHING_BALANCE_LINES)) &&
                          defaults->balance_lines && !(chosen->present && chosen->justify);
    const bool composer =
        hanging || (!balanced && chosen->present && chosen->composer == LITRYN_COMPOSER_LINE);
    in->values.indent = indent;
    in->values.hanging_end = hanging;
    in->values.spacing =
        (litryn_paragraph_block_space){.before = spacing.before, .after = spacing.after};
    in->strut = strut;
    in->values.line_oriented = composer;
    in->values.break_before = own_break(c, i);
    /* `first` is where a `break-before` starts a page, not a `\\break` alone (LANGUAGE §7). */
    in->values.opens_first = !own->written_break;
    if (s == LITRYN_OK)
    {
        /* Orphans and widows are 2 unless written (LANGUAGE §6); 0 turns them off. */
        const unsigned orphans = (1u << LITRYN_PUBLISHING_ORPHANS);
        const unsigned widows = (1u << LITRYN_PUBLISHING_WIDOWS);
        const litryn_paragraph_keep keep = {
            .minimum_before = (unsigned char)(local->specified & orphans       ? local->orphans
                                              : paragraph->specified & orphans ? paragraph->orphans
                                                                               : 2u),
            .minimum_after = (unsigned char)(local->specified & widows       ? local->widows
                                             : paragraph->specified & widows ? paragraph->widows
                                                                             : 2u),
            .with_next = local->specified & (1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT)
                             ? local->keep_with_next
                             : paragraph->keep_with_next,
            .together = local->specified & (1u << LITRYN_PUBLISHING_KEEP_TOGETHER)
                            ? local->keep_together
                            : paragraph->keep_together};
        litryn_paragraph_keep kept_keep = keep;
        /* A table's row keeps together, and breaks from the next row (LANGUAGE §8)
         * but where a header row precedes it, a footer row follows or a cell spans into
         * the next: its header rows keep with its first body row, its last body row with
         * its footer rows, so every part holds a body row, and the rows a cell spans keep
         * together. Its caption keeps with the row beside it. */
        const size_t captioned = caption_table(iv, i);
        if (here.table || captioned)
        {
            table_place next = {0};
            s = litryn_input_table_place_of(iv, i + 1, c->table_spans, &next);
            /* Its own count where it keeps anyway, at least a line. */
            const unsigned held = keep.with_next ? keep.with_next : 1;
            kept_keep.with_next =
                here.table
                    ? (!(cell & LITRYN_PUBLISHING_ROW_CLOSES) ? 1
                       : (cell & LITRYN_PUBLISHING_TABLE_CLOSES)
                           ? (caption_table(iv, i + 1) == here.table_index + 1 ? held
                                                                               : keep.with_next)
                       : here.row->header || (next.row && (next.row->footer || next.row->covered))
                           ? 1
                           : 0)
                : next.table && next.table_index + 1 == captioned ? held
                                                                  : keep.with_next;
        }
        /* A line that hangs (a list's marker, an object with a wrap) has no extent and
         * shares the next paragraph's first line, so a chain kept into it (a heading's keep
         * with next) goes on to that one: else the optimizer holds the chain where the
         * hanging line fits, at a column's very end, and that line then stands on the next
         * paragraph's in the next column. */
        if (hangs(iv, i) && !kept_keep.with_next)
        {
            kept_keep.with_next = 1;
        }
        /* An object at its column's top or bottom stands in the column of the line it is
         * written before, its anchor (LANGUAGE §5): it keeps with that line, and its
         * caption keeps whole. */
        if (own->edge)
        {
            kept_keep.with_next = kept_keep.with_next ? kept_keep.with_next : 1;
            if (!own->object)
            {
                kept_keep.minimum_before = kept_keep.minimum_after = 8;
            }
        }
        flags |= (kept_keep.minimum_before > 1 || kept_keep.minimum_after > 1 ||
                  kept_keep.with_next || kept_keep.together || here.table)
                     ? 1u << INPUT_KEEPS
                     : 0u;
        in->values.keep = kept_keep;
    }
    /* The low word selects columns. The high word describes what the
     * paragraphs themselves ask of shaping and composition. */
    flags |= own->object ? 1u << INPUT_FIGURES : 0u;
    flags |= litryn_input_paragraph_box(iv, i) ? 1u << INPUT_BOXES : 0u;
    _Static_assert(INPUT_FLAGS <= 32, "layout input columns");
    in->flags = flags | ((litryn_u64)litryn_text_layout_features(own) << 32);
    in->above = above;
    *carried = above;
    return s;
}

/* Paragraph i's column edge as layout inputs hold it (anchors): a margin note's is none. */
static unsigned char column_edge(const litryn_text_itemization_view *iv, size_t i)
{
    const unsigned char edge = litryn_text_paragraph_of(iv, i)->edge;
    return litryn_text_edge_beside(edge) ? 0 : edge;
}

/* A line that hangs or an object standing apart from the text: the paragraphs a break moves
 * across. */
static bool moves_break(const litryn_text_itemization_view *iv, size_t i)
{
    return hangs(iv, i) || litryn_input_apart(iv, i);
}

/* Paragraphs [lo, hi) of `in`, made with their own breaks and `first`s (paragraph_inputs), take
 * them as layout places them, with the kept before-space and keep that follow:
 * - a break before an object's anchor line is the object's: the two stand in one column, so the
 *   first object of a run at one column edge takes the break of the paragraph past the run when
 *   it has none (that paragraph then has none);
 * - then a break before a paragraph is its hanging line's (a list item's marker's, an object's
 *   with a wrap), which shares its first line, so a hanging line without one takes the break of
 *   the paragraph after it (the outer marker of nested ones last), and that paragraph, after a page
 *   break (3 to 5, the plan's), keeps its before-space at that top, as any paragraph after an
 *   explicit page break does (LANGUAGE §7);
 * - a break ends a keep with next (LANGUAGE §7): the paragraph it starts opens its column, frame
 *   or page whatever stands before it, so a paragraph before one that has a break keeps nothing
 *   with it, unless its line hangs or it is an object at its column's edge, which go where their
 *   line goes.
 * A `first` goes where its break goes. So a paragraph's placed values read the paragraphs a
 * break moves across before it and after it, and the one past those (paragraph_reach reads
 * them all). */
static litryn_result place_moves(const inputs_context *c, input_row **rows, litryn_allocator a,
                                 size_t lo, size_t hi)
{
    const litryn_text_itemization_view *iv = c->iv;
    const size_t n = iv->paragraph_count;
    if (lo >= hi)
    {
        return LITRYN_OK;
    }
    size_t from = lo;
    while (from > 0 && moves_break(iv, from - 1))
    {
        --from;
    }
    size_t to = hi;
    while (to < n && moves_break(iv, to))
    {
        ++to;
    }
    to += to < n;
    const size_t w = to - from;
    unsigned char *breaks = NULL;
    TRY(litryn_allocate(a, w * (1 + sizeof(bool)), _Alignof(bool), (void **)&breaks));
    bool *firsts = (bool *)(breaks + w);
    for (size_t k = from; k < to; ++k)
    {
        breaks[k - from] = own_break(c, k);
        firsts[k - from] = !litryn_text_paragraph_of(iv, k)->written_break;
    }
    for (size_t k = from; k < to; ++k)
    {
        const unsigned char edge = column_edge(iv, k);
        if (edge && (!k || column_edge(iv, k - 1) != edge))
        {
            size_t past = k;
            while (past < to && column_edge(iv, past) == edge)
            {
                ++past;
            }
            if (past < to && breaks[past - from] && !breaks[k - from])
            {
                breaks[k - from] = breaks[past - from];
                firsts[k - from] = firsts[past - from];
                breaks[past - from] = 0;
                firsts[past - from] = false;
            }
        }
    }
    for (size_t k = to; k-- > from + 1;)
    {
        if (breaks[k - from] && !breaks[k - 1 - from] && hangs(iv, k - 1))
        {
            if (k >= lo && k < hi && breaks[k - from] >= 3 &&
                rows[k - lo]->values.spacing.before > rows[k - lo]->values.kept_before)
            {
                rows[k - lo]->values.kept_before = rows[k - lo]->values.spacing.before;
                rows[k - lo]->flags |= 1u << INPUT_KEPT;
            }
            breaks[k - 1 - from] = breaks[k - from];
            firsts[k - 1 - from] = firsts[k - from];
            breaks[k - from] = 0;
            firsts[k - from] = false;
        }
    }
    for (size_t k = lo; k < hi; ++k)
    {
        rows[k - lo]->values.break_before = breaks[k - from];
        rows[k - lo]->values.opens_first = firsts[k - from];
        if (k + 1 < n && breaks[k + 1 - from] && !moves_break(iv, k))
        {
            rows[k - lo]->values.keep.with_next = 0;
        }
    }
    litryn_deallocate(a, breaks, w * (1 + sizeof(bool)), _Alignof(bool));
    return LITRYN_OK;
}

/* The view's changed paragraphs and the neighbours that read them, as ranges of
 * last generation's paragraphs with their replacement lengths. A later paragraph
 * may also need the space the last changed one hands it (input_make). */
static litryn_result input_windows(const litryn_text_itemization_view *iv, const layout_inputs *was,
                                   const litryn_evaluated_run *runs, size_t run_count,
                                   litryn_vector *windows, litryn_stage_count *counted)
{
    const size_t count = iv->paragraph_count;
    size_t grown = was->count; /* Modular: exact. */
    for (size_t r = 0; r < run_count; ++r)
    {
        const litryn_evaluated_run *x = &runs[r];
        if (!x->was_count || x->first + x->count > count ||
            x->was_first + x->was_count > was->count ||
            (r && x->first <= runs[r - 1].first + runs[r - 1].count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        grown += x->count - x->was_count;
    }
    if (!run_count || grown != count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t done = 0;  /* The paragraphs set so far. */
    size_t shift = 0; /* Their growth: a kept paragraph's index less its last one, modular. */
    size_t first = 0;
    size_t last = 0;
    for (size_t r = 0; r < run_count;)
    {
        /* The window: the run, the paragraphs reading it, and any run they reach. */
        const size_t p = runs[r].first;
        size_t end = p + runs[r].count;
        size_t after = shift + runs[r].count - runs[r].was_count;
        size_t in_runs = runs[r].count;
        ++r;
        size_t lo = p;
        for (; lo > done; --lo)
        {
            paragraph_reach(iv, lo - 1, &first, &last);
            if (last < p)
            {
                break;
            }
        }
        size_t hi = end;
        for (;;)
        {
            for (; hi < count; ++hi)
            {
                paragraph_reach(iv, hi, &first, &last);
                if (first >= end)
                {
                    break;
                }
            }
            if (r == run_count || runs[r].first > hi)
            {
                break;
            }
            end = runs[r].first + runs[r].count;
            after += runs[r].count - runs[r].was_count;
            in_runs += runs[r].count;
            hi = hi > end ? hi : end;
            ++r;
        }
        counted->walked += hi - lo - in_runs;
        const litryn_edit_range range = {.start = lo - shift, .end = hi - after, .length = hi - lo};
        if (range.start >= range.end || range.end > was->count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(windows, &range, 1));
        done = hi;
        shift = after;
    }
    return LITRYN_OK;
}

typedef struct input_walk
{
    const inputs_context *context;
    layout_inputs *in;
} input_walk;

/* Resolve a window before handing its rows to the driver. Breaks and keeps can
 * move within it. No sealed row is ever changed. */
static litryn_result input_run(void *user, litryn_row_writer *writer, size_t first, size_t length,
                               const void *prefix)
{
    input_walk *w = user;
    litryn_layout_unit above;
    memcpy(&above, prefix, sizeof(above));
    if (!length)
    {
        return LITRYN_OK;
    }
    const litryn_allocator a = w->in->allocator;
    const litryn_allocator store = w->in->records;
    input_row **rows = NULL;
    if (length > SIZE_MAX / sizeof(*rows) || first > w->in->count || length > w->in->count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_allocate(a, length * sizeof(*rows), _Alignof(input_row *), (void **)&rows));
    size_t made = 0;
    litryn_result s = LITRYN_OK;
    while (made < length && s == LITRYN_OK)
    {
        input_row *row = NULL;
        s = litryn_allocate(store, sizeof(*row), _Alignof(input_row), (void **)&row);
        if (s == LITRYN_OK)
        {
            *row = (input_row){.allocator = store, .references = 1};
            rows[made] = row;
            s = paragraph_inputs(w->context, row, first + made, &above);
            ++made;
        }
    }
    if (s == LITRYN_OK)
    {
        s = place_moves(w->context, rows, a, first, first + length);
    }
    for (size_t i = 0; i < made; ++i)
    {
        if (s == LITRYN_OK)
        {
            /* A marker or anchored object can have taken its neighbour's break.
             * Only the final break can open a first page or leave a side blank. */
            const litryn_paragraph_inputs *row = &rows[i]->values;
            if (row->break_before >= 4 || (row->break_before == 3 && row->opens_first))
            {
                rows[i]->flags |= 1u << INPUT_MARKS;
            }
            s = litryn_row_emit(writer, rows[i], rows[i]->flags, &rows[i]->above);
        }
        input_drop(NULL, rows[i]);
    }
    litryn_deallocate(a, rows, length * sizeof(*rows), _Alignof(input_row *));
    return s;
}

litryn_result litryn_layout_inputs_collect(const inputs_context *c, const layout_inputs *was,
                                           const litryn_evaluated_run *runs, size_t run_count,
                                           bool verify, litryn_record_ids *ids, layout_inputs *in,
                                           litryn_vector *remade, litryn_stage_count *counted)
{
    input_walk walk = {.context = c, .in = in};
    const litryn_layout_unit top = -1;
    const litryn_row_stage stage = {.scratch = in->allocator,
                                    .store = in->records,
                                    .count = in->count,
                                    .prefix_size = sizeof(top),
                                    .initial = &top,
                                    .records = &input_records,
                                    .stage = {.user = &walk,
                                              .ids = ids,
                                              .shape = input_shape,
                                              .equal = input_equal,
                                              .verify = verify},
                                    .make = input_run};
    litryn_vector windows;
    TRY(litryn_vector_init(&windows, in->allocator, sizeof(litryn_edit_range),
                           _Alignof(litryn_edit_range)));
    litryn_result s =
        was ? input_windows(c->iv, was, runs, run_count, &windows, counted) : LITRYN_OK;
    if (s == LITRYN_OK)
    {
        s = litryn_rows_build(&stage, was ? &was->rows : NULL, windows.data, windows.length, remade,
                              counted, &in->rows);
    }
    /* Keep a multi-edit window intact. For a single splice or a change
     * moving later paragraph indices, trim the retained neighbours of
     * each isolated run. The whole changed text interval stays visible. */
    size_t r = 0;
    for (size_t i = 0; s == LITRYN_OK && was && remade && i < remade->length &&
                       (run_count == 1 || was->count != in->count);
         ++i)
    {
        litryn_edit_range *range = (litryn_edit_range *)remade->data + i;
        const size_t first = r;
        while (r < run_count && runs[r].was_first < range->end)
        {
            ++r;
        }
        if (r - first == 1)
        {
            const litryn_evaluated_run *run = &runs[first];
            const litryn_edit_range text = {run->was_first, run->was_first + run->was_count,
                                            run->count};
            s = litryn_rows_tighten(&was->rows, &in->rows, text, run->first, range);
        }
    }
    litryn_vector_destroy(&windows);
    return s;
}
