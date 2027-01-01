#ifndef LITRYN_NATIVE_LAYOUT_INPUTS_H
#define LITRYN_NATIVE_LAYOUT_INPUTS_H
#include "driver_rows.h"
#include "native_presentation.h"
#include "native_table_grid.h"
#include "page_moves.h"

/* One paragraph's place in a table, or none (table NULL): its table and that's columns, its row and
 * cell, the records these lie among, its cell's edges from the column's left, its insets (top,
 * right, bottom, left) and alignment. */
typedef struct table_place
{
    litryn_typography_tables in;
    const litryn_table *table;
    const litryn_table_column *columns;
    const litryn_table_part *row, *cell;
    size_t ordinal;
    litryn_layout_unit left, right, inset[4], measure, side_offset;
    unsigned char align;
    bool narrowed;
} table_place;

/* What paragraph_inputs makes of each input paragraph, in its flags: each a reason layout reads one
 * of the arrays, or a stand-in it reports. */
enum input_flag
{
    INPUT_INDENTS,
    INPUT_INSETS,
    INPUT_KEPT,
    INPUT_LINES,
    INPUT_LANES,
    INPUT_TABLE_START,
    INPUT_TABLE_END,
    INPUT_SPANS,
    INPUT_GRID,
    INPUT_ROLES,
    INPUT_ROW_SPANS,
    INPUT_ANCHORS,
    INPUT_TURNS,
    INPUT_NUDGES,
    INPUT_FLOORS,
    INPUT_KEEPS,
    INPUT_SIDES,
    INPUT_STOOD,    /* Set without a span it could not take. */
    INPUT_NARROWED, /* Opens a table written wider than the room it has. */
    INPUT_MARKS,
    INPUT_FIGURES,
    INPUT_BOXES,
    INPUT_TEXT_BOXES, /* As wide as their text (`box-width: text`). */
    INPUT_BOX_START,  /* The first and the last paragraph of the text in a box. */
    INPUT_BOX_END,
    INPUT_FLAGS
};

typedef struct litryn_native_layout_inputs
{
    litryn_allocator allocator, records;
    size_t story, count;
    litryn_u64 stamp;
    litryn_rows rows;
    litryn_driver_reader reader;
} layout_inputs;

/* What every paragraph's layout inputs read beside its own and its neighbours' (paragraph_inputs):
 * the story's settings and measures. */
typedef struct inputs_context
{
    const litryn_text_itemization_view *iv;
    const litryn_text_itemization *items;
    const litryn_publishing_paragraph *paragraph; /* The story's. */
    const litryn_layout_unit *lengths;            /* Its absolute lengths. */
    litryn_quantity_length notes_space;
    litryn_layout_unit body_floor; /* litryn_input_body_floor. */
    const litryn_vector *table_spans;
    const litryn_composition_spec *composition;
} inputs_context;

/* What a presentation reads of lines beside those of its exact pages (litryn_text_layout_request.
 * places): how far the text of a paragraph box as wide as that reaches, and the header and footer
 * rows a table shows again where it breaks. */
typedef struct input_places
{
    const litryn_text_itemization_view *iv;
    const layout_inputs *inputs; /* NULL: no table and no such box is known. */
} input_places;

litryn_glyph_geometry_places litryn_input_places_of(input_places *p);
/* The text paragraph i is written before, past list markers and the objects standing apart from the
 * text; i itself where it is text. */
size_t litryn_input_text_at(const litryn_text_itemization_view *iv, size_t i);
/* The paragraphs [*first, *end) of the paragraph box that paragraph i stands in, the markers and
 * the objects standing apart among its text with it; none, *first == *end, outside a box. `marks`
 * the layout inputs' sequence. */
litryn_result litryn_input_box_range(const litryn_text_itemization_view *iv,
                                     const litryn_driver_sequence *marks, size_t i, size_t *first,
                                     size_t *end);
/* The header rows (`after`: the footer rows) of paragraph i's table that a column beginning
 * (ending) with it shows again (LANGUAGE §8), paragraphs [*first, *end): none, *first == *end,
 * where the table begins (ends) there, or a header or footer row stands on either side of the
 * break. `marks` the layout inputs' sequence. */
litryn_result litryn_input_table_again(const litryn_text_itemization_view *iv,
                                       const litryn_driver_sequence *marks, size_t i, bool after,
                                       size_t *first, size_t *end);

/* The body text's leading above the baseline, by which a column's first line stands at the least
 * (LANGUAGE "Frame alignment"): the story's, of the document's font size. */
litryn_result litryn_input_body_floor(const litryn_text_itemization_view *iv,
                                      const litryn_publishing_paragraph *story,
                                      litryn_layout_unit *out);
/* Whether paragraph `i` has another after it in its own text: a table's cell and a footnote's body
 * are texts of their own, the body after the text its mark stands in. */
bool litryn_input_goes_on(const litryn_text_itemization_view *iv, size_t i);
bool litryn_input_apart(const litryn_text_itemization_view *iv, size_t i);
const litryn_paragraph_box *litryn_input_paragraph_box(const litryn_text_itemization_view *iv,
                                                       size_t i);
litryn_result litryn_input_paragraph_box_sides(const litryn_text_itemization_view *iv, size_t i,
                                               litryn_layout_unit sides[4], bool *opens,
                                               bool *closes);
litryn_result litryn_input_table_edge(const litryn_native_table_grid *g, unsigned k,
                                      litryn_layout_unit *out);
/* What stands behind the lines of each column of an exact page, and the rows it shows again: the
 * parts of its tables and paragraph boxes. They read their paint, boxes and stops from the
 * column's row while the presentation holds it. A column takes the row it had in `was`, the last
 * presentation, resolved against the same measures, or NULL, where all that row read stands: the
 * paragraphs `taken` names (NULL: none) and the pages in a run of `moves`, begun. */
litryn_result litryn_native_collect_columns(litryn_allocator, litryn_native_presentation *,
                                            const litryn_document_result *,
                                            const litryn_vector *stood,
                                            const litryn_live_native_policy *,
                                            const litryn_native_presentation *was,
                                            const litryn_evaluated_taken *taken,
                                            const litryn_page_moves *moves, litryn_stage_count *);

/* The table that paragraph i stands in, a row's or its caption's, or NULL. */
const litryn_table *litryn_input_table(const litryn_text_itemization_view *iv, size_t i);
litryn_result litryn_input_table_place_of(const litryn_text_itemization_view *iv, size_t i,
                                          const litryn_vector *measures, table_place *out);
bool litryn_input_same_cell(const table_place *a, const table_place *b);
bool litryn_input_same_row(const table_place *a, const table_place *b);
litryn_result litryn_native_collect_figures(litryn_allocator a, litryn_native_presentation *p,
                                            const litryn_document_result *document,
                                            const litryn_publishing *publishing);
/* Whether a paragraph is a footnote's body: a \\footnote's context holds it. */
bool litryn_input_footnote_body(const litryn_text_itemization_view *items, size_t paragraph);
void litryn_layout_inputs_drop(layout_inputs *in);
litryn_result litryn_input_declared_strut(void *user,
                                          const litryn_line_geometry_strut_request *request,
                                          litryn_line_geometry_strut *out);
litryn_result litryn_layout_inputs_collect(const inputs_context *c, const layout_inputs *was,
                                           const litryn_evaluated_run *runs, size_t run_count,
                                           bool verify, litryn_record_ids *ids, layout_inputs *in,
                                           litryn_vector *remade, litryn_stage_count *counted);
const litryn_paragraph_inputs *litryn_layout_inputs_at(void *user, size_t i);
unsigned char litryn_input_cell_turn(const litryn_text_itemization_view *iv, size_t i);
#endif
