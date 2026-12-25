#include "text_layout_internal.h"
#include <string.h>

/* A row owns no pointers into itemization, shaping, frames or a publication. Its strut's leading
 * is its setup's. */
typedef struct setup_row
{
    litryn_allocator allocator;
    size_t references;
    litryn_paragraph_record record;
    litryn_layout_unit strut[2], face[2]; /* Above and below the baseline. */
} setup_row;

static void setup_hold(void *user, const void *record)
{
    (void)user;
    ++((setup_row *)record)->references;
}

static void setup_drop(void *user, const void *record)
{
    (void)user;
    setup_row *r = (setup_row *)record;
    if (!--r->references)
    {
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(setup_row));
    }
}

static const litryn_driver_records setup_records = {.hold = setup_hold, .drop = setup_drop};

static const setup_row *read_row(frame_composition *f, size_t i)
{
    const litryn_driver_sequence *rows = f->measured ? f->measured : f->set.rows.sequence;
    return litryn_driver_record_at(rows, &f->reader, i);
}

const litryn_paragraph_record *litryn_frame_record_at(void *user, size_t paragraph)
{
    return &read_row(user, paragraph)->record;
}

litryn_line_geometry_strut litryn_frame_strut_at(frame_composition *f, size_t i)
{
    const setup_row *r = read_row(f, i);
    return (litryn_line_geometry_strut){.above_baseline = r->strut[0],
                                        .below_baseline = r->strut[1],
                                        .ascent = r->face[0],
                                        .descent = r->face[1],
                                        .leading = r->record.setup.leading};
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

static bool same_setup(const litryn_paragraph_setup *a, const litryn_paragraph_setup *b)
{
    return a->space.before == b->space.before && a->space.after == b->space.after &&
           a->kept_before == b->kept_before && keeps_equal(a->keep, b->keep) &&
           a->cap.lines == b->cap.lines && a->cap.width == b->cap.width &&
           a->cap.pitch == b->cap.pitch && a->cap.end == b->cap.end &&
           a->first_line_end == b->first_line_end &&
           pairs_equal(a->first_metrics, b->first_metrics) && a->first_floor == b->first_floor &&
           litryn_quantity_length_same(a->leading, b->leading) &&
           a->cell_measure == b->cell_measure &&
           !memcmp(a->identity, b->identity, sizeof(a->identity)) &&
           a->break_before == b->break_before && a->cell == b->cell && a->row_role == b->row_role &&
           a->anchor == b->anchor && a->line_oriented == b->line_oriented &&
           a->span_right == b->span_right && a->grid_align == b->grid_align &&
           a->split_lanes == b->split_lanes && a->row_span == b->row_span &&
           a->span_columns == b->span_columns && a->indent == b->indent &&
           pairs_equal(a->line_indents, b->line_indents) && a->split_measure == b->split_measure &&
           a->row_height == b->row_height && pairs_equal(a->table_spaces, b->table_spaces) &&
           a->span_measure == b->span_measure;
}

static litryn_result setup_equal(void *user, const litryn_driver_chunk *x,
                                 const litryn_driver_chunk *y, bool *equal)
{
    (void)user;
    const setup_row *u = x->record;
    const setup_row *v = y->record;
    const litryn_paragraph_record *a = &u->record;
    const litryn_paragraph_record *b = &v->record;
    *equal = x->flags == y->flags && pairs_equal(u->strut, v->strut) &&
             pairs_equal(u->face, v->face) && same_setup(&a->setup, &b->setup) &&
             a->hanging_end == b->hanging_end && pairs_equal(a->insets, b->insets) &&
             pairs_equal(a->cell_edges, b->cell_edges) && pairs_equal(a->nudges, b->nudges) &&
             a->side.object == b->side.object && a->side.table == b->side.table &&
             keeps_equal(a->frame_keep, b->frame_keep) && a->split_gutter == b->split_gutter &&
             a->split_left == b->split_left && a->split_width == b->split_width &&
             a->cell_turn == b->cell_turn && a->split_from_right == b->split_from_right;
    return LITRYN_OK;
}

static void setup_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const setup_row *r = chunk->record;
    *shape = chunk->flags ^ (litryn_u64)r->record.setup.indent ^ (litryn_u64)r->strut[0];
}

typedef struct setup_walk
{
    frame_composition *frame;
    litryn_allocator store;
    const litryn_typesetting_view *shaped;
    const litryn_text_itemization_view *items;
} setup_walk;

#define FRAME_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result paragraph_lanes(frame_composition *f, const litryn_typesetting_view *shaped,
                                     litryn_layout_unit narrowest, size_t i,
                                     litryn_paragraph_record *record, unsigned *flags)
{
    const litryn_text_layout_frames *input = f->request->frames;
    const bool even = f->lanes_even;
    const unsigned lanes = litryn_text_layout_input(input, i)->split_lanes;
    litryn_publishing_flow_split split = {
        .lanes = lanes,
        .from_right = lanes && (litryn_typesetting_paragraph_at(shaped, i).base_level & 1u),
        .gutter = lanes ? litryn_text_layout_input(input, i)->split_gutter : 0};
    record->setup.split_lanes = f->flow.region_count ? lanes : 0;
    record->setup.split_measure = 0;
    record->split_from_right = split.from_right;
    record->split_gutter = split.gutter;
    /* A story in no frame is unplaced, its text overset whole: it has no lanes to set. */
    if (!lanes || !f->flow.region_count)
    {
        return LITRYN_OK;
    }
    /* A list's marker hangs beside its item's first line, in no lane (the item's lanes each
     * take its indent, LANGUAGE "Split paragraphs"); a table's cell (§8) is never split. */
    if ((input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
        litryn_text_layout_input(input, i)->hanging_end)
    {
        record->setup.split_lanes = 0;
        return LITRYN_OK;
    }
    /* In an upright cell, its content is the lanes' area (LANGUAGE "Where blocks stand"). */
    const bool cell = (input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
                      litryn_text_layout_input(input, i)->cell;
    const bool turned = cell && (input->inputs_has & LITRYN_PARAGRAPH_HAS_TURNED_CELL) &&
                        litryn_text_layout_input(input, i)->cell_turn;
    if (cell && !turned)
    {
        if (litryn_text_layout_input(input, i)->cell_edges[0] < 0 ||
            litryn_text_layout_input(input, i)->cell_edges[0] >=
                litryn_text_layout_input(input, i)->cell_edges[1])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        split.left = litryn_text_layout_input(input, i)->cell_edges[0];
        split.width = litryn_text_layout_input(input, i)->cell_edges[1] -
                      litryn_text_layout_input(input, i)->cell_edges[0];
        record->split_left = split.left;
        record->split_width = split.width;
    }
    const litryn_layout_unit width = litryn_publishing_lane_width(narrowest, split);
    if (turned || record->setup.cap.lines || !even || !width)
    {
        *flags |= turned || record->setup.cap.lines ? SETUP_LANE_PARAGRAPH : SETUP_LANE_COLUMNS;
        return LITRYN_OK;
    }
    record->setup.split_measure = width;
    if (f->flow.identity_words)
    {
        record->setup.identity[9] = lanes;
        record->setup.identity[10] = (litryn_u64)split.gutter;
        record->setup.identity[11] = (litryn_u64)width;
    }
    return LITRYN_OK;
}

/* Paragraph i's span (frame_spans), in its record. */
static litryn_result paragraph_span(frame_composition *f, const litryn_typesetting_view *shaped,
                                    size_t i, litryn_paragraph_setup *r)
{
    const litryn_text_layout_frames *input = f->request->frames;
    const size_t columns = f->span_frame_columns;
    const unsigned asked = litryn_text_layout_input(input, i)->span_columns;
    const size_t n = asked == LITRYN_PUBLISHING_SPAN_ALL || asked > columns ? columns : asked;
    /* A table spanning some of the columns stands from the first, as its columns resolve. */
    const bool right = n >= 2 && n < columns &&
                       !((input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
                         litryn_text_layout_input(input, i)->cell) &&
                       (litryn_typesetting_paragraph_at(shaped, i).base_level & 1u);
    litryn_layout_unit measure = 0;
    if (n >= 2)
    {
        FRAME_TRY(
            litryn_text_layout_span_measure(input->publishing, input->story, n, right, &measure));
    }
    r->span_columns = (unsigned)(n >= 2 ? n : 0);
    r->span_right = right;
    r->span_measure = measure;
    if (f->flow.identity_words && n >= 2)
    {
        r->identity[12] = (litryn_u64)n | (right ? 256u : 0u);
        r->identity[13] = (litryn_u64)measure;
    }
    return LITRYN_OK;
}

/* The cap height and x-height of the face the paragraph starts with. */
static litryn_result first_metrics(const litryn_text_layout_request *q,
                                   const litryn_typesetting_view *shaped, size_t paragraph,
                                   litryn_layout_unit out[2])
{
    const litryn_typesetting_paragraph p_shaped =
        litryn_typesetting_paragraph_at(shaped, paragraph);
    const litryn_typesetting_paragraph *p = &p_shaped;
    for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
    {
        const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(shaped, k);
        const litryn_typesetting_run_view *run = &run_at;
        if (!run->record->face.value)
        {
            continue;
        }
        litryn_layout_unit size;
        FRAME_TRY(litryn_layout_from_length(run->record->key.size, &size));
        litryn_typesetting_face_metrics m = {0};
        if (q->face_metrics)
        {
            FRAME_TRY(q->face_metrics(q->face_metrics_user, run->record->face, &m));
        }
        const bool cap = m.units_per_em && m.cap_height > 0;
        const bool x = m.units_per_em && m.x_height > 0;
        FRAME_TRY(litryn_layout_scale_design(cap ? m.cap_height : 7, size,
                                             cap ? m.units_per_em : 10, &out[0]));
        FRAME_TRY(
            litryn_layout_scale_design(x ? m.x_height : 5, size, x ? m.units_per_em : 10, &out[1]));
        break;
    }
    return LITRYN_OK;
}

/* Whether a paragraph's text gives any of its lines another leading than its strut, whose leading
 * is in em: text of another size than the paragraph's own (LANGUAGE §6). *most is raised to the
 * most any of it stands above the baseline by its leading. */
static litryn_result own_leadings(const litryn_line_geometry_strut *strut,
                                  const litryn_typesetting_view *shaped,
                                  const litryn_typesetting_paragraph *p, litryn_layout_unit *most,
                                  bool *own)
{
    *own = false;
    const litryn_typesetting_key *last = NULL;
    for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
    {
        const litryn_typesetting_run *run = litryn_typesetting_run_at(shaped, k).record;
        if (run->object || run->drop_cap || !litryn_line_geometry_leads(&run->key) ||
            (last && litryn_quantity_length_same(last->size, run->key.size) &&
             litryn_typesetting_small_capitals(last) ==
                 litryn_typesetting_small_capitals(&run->key)))
        {
            continue;
        }
        last = &run->key;
        litryn_layout_unit above;
        litryn_layout_unit below;
        FRAME_TRY(litryn_line_geometry_leading(strut->leading, last, &above, &below));
        *own = *own || above != strut->above_baseline || below != strut->below_baseline;
        *most = above > *most ? above : *most;
    }
    return LITRYN_OK;
}

/* An empty paragraph after a list's marker or a note's label (an empty \item{} or note's caret
 * line, LANGUAGE §8) shares its one line with the marker, whose line is as deep as its strut
 * and its glyphs' font (as line geometry measures it): its strut takes that line's extents, so
 * the marker stands within the line it hangs on, in its column and its note area. A margin note
 * (an object's line) keeps its anchor line's own strut. */
static litryn_result marker_floor(const litryn_text_layout_request *q,
                                  const litryn_typesetting_view *shaped,
                                  const litryn_linebreak_result *breaks, size_t paragraph,
                                  litryn_line_geometry_strut floor, litryn_layout_unit next[2])
{
    const litryn_typesetting_paragraph p_shaped =
        litryn_typesetting_paragraph_at(shaped, paragraph);
    const litryn_typesetting_paragraph *p = &p_shaped;
    for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
    {
        if (litryn_typesetting_run_at(shaped, k).record->object)
        {
            return LITRYN_OK;
        }
    }
    for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
    {
        const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(shaped, k);
        const litryn_typesetting_run_view *run = &run_at;
        if (run->record->drop_cap)
        {
            continue;
        }
        litryn_line_geometry_font_metrics m = {0};
        FRAME_TRY(q->metrics(q->metrics_user,
                             &(litryn_line_geometry_font_metrics_request){
                                 .linebreak = breaks,
                                 .key = run->record->key,
                                 .face = run->record->face,
                                 .script = run->record->script,
                                 .shaping_direction = run->record->direction,
                                 .units_per_em = run->record->units_per_em},
                             &m));
        if (m.ascent < 0 || m.descent < 0)
        {
            return LITRYN_OK; /* Line geometry reports the invalid metrics. */
        }
        litryn_layout_unit size;
        litryn_layout_unit ascent;
        litryn_layout_unit descent;
        FRAME_TRY(litryn_layout_from_length(run->record->key.size, &size));
        FRAME_TRY(litryn_layout_scale_design(m.ascent, size, run->record->units_per_em, &ascent));
        FRAME_TRY(litryn_layout_scale_design(m.descent, size, run->record->units_per_em, &descent));
        floor.above_baseline = ascent > floor.above_baseline ? ascent : floor.above_baseline;
        floor.below_baseline = descent > floor.below_baseline ? descent : floor.below_baseline;
    }
    next[0] = floor.above_baseline;
    next[1] = floor.below_baseline;
    return LITRYN_OK;
}

/* An empty paragraph's line, and an empty body's number's or label's, is as deep as one line of
 * the text typed there: its strut takes the extents of its font's face, which a leading less than
 * them leaves to the glyphs of a line with text. */
static litryn_result empty_floor(litryn_line_geometry_strut *strut,
                                 const litryn_text_layout_request *q,
                                 const litryn_text_itemization_view *iv, size_t paragraph)
{
    const litryn_text_paragraph p_at = litryn_text_paragraph_get(iv, paragraph);
    const litryn_text_paragraph *p = &p_at;
    if ((p->record->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && !p->record->transient) ||
        p->record->object || !q->face_metrics)
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *context = litryn_text_context_at(iv, p->context);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typography_values *v = context->values;
    const litryn_typesetting_scalar space = {
        .value = ' ', .kind = LITRYN_TEXT_ITEM_TEXT, .logical_length = 1};
    litryn_typesetting_font_request request = {.key = {.family = v->font_family,
                                                       .language = v->language,
                                                       .size = v->font_size,
                                                       .weight = v->weight,
                                                       .width = v->width,
                                                       .style = v->style},
                                               .utf8 = (const unsigned char *)" ",
                                               .logical_start = p->logical_start,
                                               .logical_length = 1,
                                               .scalars = &space,
                                               .scalar_count = 1};
    FRAME_TRY(litryn_typography_get_text(iv->typography, v->font_family, &request.family));
    FRAME_TRY(litryn_typography_get_text(iv->typography, v->language, &request.language));
    litryn_typesetting_font font = {0};
    FRAME_TRY(q->resolve_font(q->font_user, &request, &font));
    /* A face standing in sets no line's height (line geometry). */
    if (!font.found || (font.face.value & LITRYN_TYPESETTING_FACE_STANDS_IN))
    {
        return LITRYN_OK;
    }
    litryn_typesetting_face_metrics m = {0};
    FRAME_TRY(q->face_metrics(q->face_metrics_user, font.face, &m));
    if (!m.units_per_em || m.ascent < 0 || m.descent < 0)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit size;
    litryn_layout_unit ascent;
    litryn_layout_unit descent;
    FRAME_TRY(litryn_layout_from_length(v->font_size, &size));
    FRAME_TRY(litryn_layout_scale_design(m.ascent, size, m.units_per_em, &ascent));
    FRAME_TRY(litryn_layout_scale_design(m.descent, size, m.units_per_em, &descent));
    strut->above_baseline = ascent > strut->above_baseline ? ascent : strut->above_baseline;
    strut->below_baseline = descent > strut->below_baseline ? descent : strut->below_baseline;
    strut->ascent = ascent;
    strut->descent = descent;
    return LITRYN_OK;
}

static litryn_result prepare(const setup_walk *w, size_t i, setup_row *row,
                             litryn_layout_unit handed[2], unsigned *flags)
{
    frame_composition *f = w->frame;
    const litryn_text_layout_request *q = f->request;
    const litryn_text_layout_frames *input = q->frames;
    const unsigned has = input->inputs_has;
    const bool turned =
        (has & LITRYN_PARAGRAPH_HAS_CELLS) && (has & LITRYN_PARAGRAPH_HAS_TURNED_CELL);
    const litryn_linebreak_result *breaks = f->linebreak;
    const litryn_typesetting_view *shaped = w->shaped;
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(shaped, i);
    const litryn_typesetting_paragraph *p = &p_shaped;
    /* Its inputs as the composer reads them; a value the flow has none of is what its reader
     * gives without it. Its cap, spacing, identity and first metrics follow; notes, lanes and
     * spans complete it. */
    litryn_paragraph_record *record = &row->record;
    *record = (litryn_paragraph_record){0};
    litryn_paragraph_setup *r = &record->setup;
    const litryn_paragraph_inputs *in =
        input->input_count ? litryn_text_layout_input(input, i) : &(litryn_paragraph_inputs){0};
    if (((has & LITRYN_PARAGRAPH_HAS_BREAKS) && in->break_before > 5) ||
        ((has & LITRYN_PARAGRAPH_HAS_KEEPS) &&
         (in->keep.minimum_before > 8 || in->keep.minimum_after > 8)) ||
        ((has & LITRYN_PARAGRAPH_HAS_SPLITS) &&
         (in->split_lanes == 1 || in->split_lanes > LITRYN_PUBLISHING_COLUMNS_MAX ||
          in->split_gutter < 0)) ||
        ((has & LITRYN_PARAGRAPH_HAS_SPANS) && in->span_columns == 1) ||
        ((has & LITRYN_PARAGRAPH_HAS_ANCHORS) && in->anchor > 2))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool cells = has & LITRYN_PARAGRAPH_HAS_CELLS;
    const bool indents = has & LITRYN_PARAGRAPH_HAS_INDENTS;
    *r = (litryn_paragraph_setup){
        .kept_before = has & LITRYN_PARAGRAPH_HAS_KEPT_BEFORE ? in->kept_before : 0,
        .first_line_end =
            p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE && !p->first_line_probe
                ? p->first_line
                : SIZE_MAX,
        .first_floor = -1,
        .cell_measure = cells && f->measures ? f->measures[i] : 0,
        .break_before = has & LITRYN_PARAGRAPH_HAS_BREAKS ? in->break_before : 0,
        .cell = cells ? in->cell : 0,
        .row_role =
            cells && (has & LITRYN_PARAGRAPH_HAS_ROW_ROLES) ? in->row_role : LITRYN_FLOW_ROW_BODY,
        .anchor = (has & LITRYN_PARAGRAPH_HAS_ANCHORS) ? in->anchor : 0,
        .line_oriented = (has & LITRYN_PARAGRAPH_HAS_COMPOSERS) && in->line_oriented,
        .grid_align = f->flow.grid_count && in->grid_align,
        .row_span = cells && (has & LITRYN_PARAGRAPH_HAS_ROW_SPANS) ? in->row_span : 0,
        .indent = indents ? in->indent : 0,
        .row_height = cells ? in->row_height : 0};
    if (indents && (has & LITRYN_PARAGRAPH_HAS_LINE_INDENTS))
    {
        r->line_indents[0] = in->line_indents[0];
        r->line_indents[1] = in->line_indents[1];
    }
    if (cells && (has & LITRYN_PARAGRAPH_HAS_TABLE_SPACES))
    {
        r->table_spaces[0] = in->table_spaces[0];
        r->table_spaces[1] = in->table_spaces[1];
    }
    if (has & LITRYN_PARAGRAPH_HAS_KEEPS)
    {
        r->keep = (litryn_paragraph_keep){.minimum_before = in->keep.minimum_before,
                                          .minimum_after = in->keep.minimum_after,
                                          .with_next = in->keep.with_next,
                                          .together = in->keep.together};
    }
    if (indents)
    {
        record->hanging_end = in->hanging_end;
        if (has & LITRYN_PARAGRAPH_HAS_INSETS)
        {
            record->insets[0] = in->insets[0];
            record->insets[1] = in->insets[1];
        }
    }
    if (turned)
    {
        record->cell_turn = in->cell_turn;
        record->cell_edges[0] = in->cell_edges[0];
        record->cell_edges[1] = in->cell_edges[1];
    }
    if (has & LITRYN_PARAGRAPH_HAS_NUDGES)
    {
        record->nudges[0] = in->nudges[0];
        record->nudges[1] = in->nudges[1];
    }
    if (has & LITRYN_PARAGRAPH_HAS_SIDES)
    {
        record->side = in->side;
    }
    if (has & LITRYN_PARAGRAPH_HAS_KEEPS)
    {
        record->frame_keep = in->keep;
    }
    const litryn_line_geometry_strut_request request = {.linebreak = breaks,
                                                        .paragraph = i,
                                                        .logical_start = p->logical_start,
                                                        .logical_length = p->logical_length,
                                                        .base_level = p->base_level};
    litryn_line_geometry_strut strut = {0};
    FRAME_TRY(q->strut(q->strut_user, &request, &strut));
    litryn_layout_unit most = strut.above_baseline;
    bool own = false;
    if (strut.leading.em.numerator)
    {
        FRAME_TRY(own_leadings(&strut, shaped, p, &most, &own));
    }
    if (own)
    {
        r->leading = strut.leading;
    }
    FRAME_TRY(empty_floor(&strut, q, w->items, i));
    if (!p->logical_length && handed[0] >= 0)
    {
        strut.above_baseline = handed[0] > strut.above_baseline ? handed[0] : strut.above_baseline;
        strut.below_baseline = handed[1] > strut.below_baseline ? handed[1] : strut.below_baseline;
    }
    /* A floor below which every line's strut stays changes nothing. */
    most = strut.above_baseline > most ? strut.above_baseline : most;
    if ((has & LITRYN_PARAGRAPH_HAS_FIRST_FLOORS) && f->flow.region_count && in->first_floor < most)
    {
        r->first_floor = in->first_floor;
    }
    handed[0] = handed[1] = -1;
    if (record->hanging_end)
    {
        FRAME_TRY(marker_floor(q, shaped, breaks, i, strut, handed));
    }
    row->strut[0] = strut.above_baseline;
    row->strut[1] = strut.below_baseline;
    row->face[0] = strut.ascent;
    row->face[1] = strut.descent;
    if (f->first_kinds)
    {
        FRAME_TRY(first_metrics(q, shaped, i, r->first_metrics));
    }
    if (f->flow.identity_words)
    {
        /* Every word the paragraph has, whatever others have: the flow's identity_words say
         * how many the keys read. Zero in words a paragraph has no use for. */
        litryn_u64 *identity = r->identity;
        identity[0] = (litryn_u64)strut.above_baseline;
        identity[1] = (litryn_u64)strut.below_baseline;
        identity[2] = (litryn_u64)(indents ? in->indent : 0);
        if (has & LITRYN_PARAGRAPH_HAS_INSETS)
        {
            /* Words 5 and 6 are a cap's. */
            identity[3] = (litryn_u64)in->insets[0];
            identity[4] = (litryn_u64)in->insets[1];
        }
        if (has & LITRYN_PARAGRAPH_HAS_LINE_INDENTS)
        {
            identity[7] = (litryn_u64)in->line_indents[0];
            identity[8] = (litryn_u64)in->line_indents[1];
        }
        if (f->flow.grid_count && in->grid_align)
        {
            /* On the baseline grid: its increment and start (words 14 to 16). */
            identity[14] = 1;
            identity[15] = (litryn_u64)f->flow.grid_increment;
            identity[16] = (litryn_u64)f->flow.grid_start;
        }
        identity[17] = (litryn_u64)r->cell_measure; /* A quarter-turned cell's measure. */
    }
    bool cap = false;
    for (size_t k = p->first_run; !cap && k < p->first_run + p->run_count; ++k)
    {
        cap = litryn_typesetting_run_at(shaped, k).record->drop_cap != 0;
    }
    if (cap)
    {
        /* Its cap: its lines, and its width as composition measures it, a fragment per
         * run; it drops by the height of a line of its text. */
        unsigned char lines = 0;
        litryn_layout_unit width = 0;
        size_t end = 0;
        for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
        {
            const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(shaped, k);
            const litryn_typesetting_run_view *run = &run_at;
            if (!run->record->drop_cap)
            {
                continue;
            }
            int64_t design = 0;
            for (size_t g = run->first_glyph; g < run->first_glyph + run->record->glyph_count; ++g)
            {
                design += litryn_typesetting_glyph_at(shaped, g)
                              .x_advance; /* 32-bit advances: no overflow. */
            }
            litryn_layout_unit size;
            litryn_layout_unit advance;
            FRAME_TRY(litryn_layout_from_length(run->record->key.size, &size));
            FRAME_TRY(
                litryn_layout_scale_advance(design, size, run->record->units_per_em, &advance));
            if (advance > INT64_MAX - width)
            {
                return LITRYN_ERROR_LIMIT;
            }
            width += advance;
            lines = run->record->drop_cap;
            end = run->logical_start + run->record->logical_length - p->logical_start;
        }
        /* A line of its text: its text's leading, or its text's font where that reaches
         * further, as line geometry measures it. */
        litryn_layout_unit above = strut.above_baseline;
        litryn_layout_unit below = strut.below_baseline;
        for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
        {
            const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(shaped, k);
            const litryn_typesetting_run_view *run = &run_at;
            if (!run->record->drop_cap || !run->record->cap_text_units_per_em)
            {
                continue;
            }
            if (strut.leading.em.numerator)
            {
                FRAME_TRY(litryn_layout_leading(strut.leading, run->record->cap_text_size, &above,
                                                &below));
            }
            litryn_line_geometry_font_metrics m = {0};
            FRAME_TRY(q->metrics(q->metrics_user,
                                 &(litryn_line_geometry_font_metrics_request){
                                     .linebreak = breaks,
                                     .key = {.size = run->record->cap_text_size},
                                     .face = run->record->cap_text_face,
                                     .script = run->record->script,
                                     .shaping_direction = run->record->direction,
                                     .units_per_em = run->record->cap_text_units_per_em},
                                 &m));
            litryn_layout_unit size;
            litryn_layout_unit ascent;
            litryn_layout_unit descent;
            FRAME_TRY(litryn_layout_from_length(run->record->cap_text_size, &size));
            FRAME_TRY(litryn_layout_scale_design(m.ascent, size, run->record->cap_text_units_per_em,
                                                 &ascent));
            FRAME_TRY(litryn_layout_scale_design(m.descent, size,
                                                 run->record->cap_text_units_per_em, &descent));
            above = ascent > above ? ascent : above;
            below = descent > below ? descent : below;
            break;
        }
        const litryn_layout_unit pitch = above <= INT64_MAX - below ? above + below : 0;
        /* A cap with no width narrows nothing and sets nothing apart. */
        if (width <= 0 || pitch <= 0)
        {
            lines = 0;
        }
        if (lines)
        {
            r->cap = (litryn_paragraph_flow_cap){
                .lines = lines, .width = width, .pitch = pitch, .end = end};
        }
        if (f->flow.identity_words)
        {
            r->identity[5] = lines;
            r->identity[6] = (litryn_u64)(lines ? width : 0);
        }
    }
    if (in->spacing.before < 0 || in->spacing.after < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r->space = in->spacing;
    if (f->flow.note_count && f->flow.note_bodies[i])
    {
        /* A note is set in its area: no space kept before it, no paragraph kept with the next,
         * never on the baseline grid. Its own lines keep together as they do in the text. */
        r->space = (litryn_paragraph_block_space){0};
        r->keep.with_next = 0;
        r->kept_before = 0;
        r->grid_align = false;
        r->identity[14] = r->identity[15] = r->identity[16] = 0;
    }
    if (f->flow.split_count)
    {
        FRAME_TRY(paragraph_lanes(f, shaped, f->set.narrowest, i, record, flags));
    }
    if (f->span_frame_columns)
    {
        FRAME_TRY(paragraph_span(f, shaped, i, r));
    }

    const bool body = (f->flow.note_count && f->flow.note_bodies[i]) || !p->logical_length;
    const bool span = (has & LITRYN_PARAGRAPH_HAS_SPANS) && in->span_columns;
    const bool wrap = r->cell || (record->hanging_end && !body) ||
                      ((has & LITRYN_PARAGRAPH_HAS_SPLITS) && in->split_lanes) || span ||
                      (f->flow.grid_count && in->grid_align) ||
                      p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE || r->cap.lines;
    *flags |= (litryn_paragraph_setup_check(r) ? 0u : SETUP_INVALID) |
              (r->cap.lines || r->first_line_end != SIZE_MAX ? SETUP_INDEXED : 0u) |
              (r->line_oriented ? SETUP_LINE : 0u) |
              (r->cell && record->cell_turn ? SETUP_TURNED : 0u) | (cap ? SETUP_CAP : 0u) |
              (r->first_line_end != SIZE_MAX ? SETUP_FIRST : 0u) | (r->anchor ? SETUP_ANCHOR : 0u) |
              (wrap ? SETUP_WRAP : 0u) | (span ? SETUP_SPAN : 0u) |
              (r->span_columns > 1 && f->flow.note_count && f->flow.note_bodies[i] ? SETUP_NOTE_SPAN
                                                                                   : 0u) |
              (record->cell_turn & 1u ? SETUP_QUARTER : 0u) |
              (r->keep.with_next ? SETUP_WITH_NEXT : 0u) | (r->first_floor >= 0 ? SETUP_FLOOR : 0u);
    return LITRYN_OK;
}

static litryn_result make_setup(void *user, litryn_row_writer *writer, size_t first, size_t length,
                                const void *prefix)
{
    setup_walk *w = user;
    litryn_layout_unit handed[2];
    memcpy(handed, prefix, sizeof(handed));
    for (size_t i = first; i < first + length; ++i)
    {
        setup_row *row = NULL;
        FRAME_TRY(litryn_allocate(w->store, sizeof(*row), _Alignof(setup_row), (void **)&row));
        *row = (setup_row){.allocator = w->store, .references = 1};
        unsigned flags = 0;
        litryn_result s = prepare(w, i, row, handed, &flags);
        if (s == LITRYN_OK)
        {
            s = litryn_row_emit(writer, row, flags, handed);
        }
        setup_drop(NULL, row);
        FRAME_TRY(s);
    }
    return LITRYN_OK;
}

/* Each shaped replacement must be covered by the inputs' edit with
 * exactly the same net movement. A mismatch cannot certify the gaps. */
static bool covered(const litryn_edit_range *edits, size_t count,
                    const litryn_typesetting_report *shape)
{
    size_t r = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_edit_range e = edits[i];
        if (e.start >= e.end)
        {
            return false;
        }
        size_t length = e.end - e.start;
        while (r < shape->change_count && shape->changes[r].start <= e.end)
        {
            const litryn_edit_range x = shape->changes[r];
            if (x.start == e.end && x.end > e.end)
            {
                break;
            }
            if (x.start < e.start || x.end > e.end)
            {
                return false;
            }
            length += x.length - (x.end - x.start);
            ++r;
        }
        if (length != e.length)
        {
            return false;
        }
    }
    return r == shape->change_count;
}

/* Whether every row the setup made again outside `here` is the last one's in every input the plan
 * reads. Setup may have had to revisit neighbours, for instance to resolve a keep. */
static litryn_result rows_alike(const frame_composition *f, const paragraph_set *last,
                                litryn_edit_range here, litryn_stage_work *work, bool *alike)
{
    *alike = false;
    const litryn_edit_range *ranges = f->changes.data;
    size_t shift = 0;
    for (size_t r = 0; r < f->changes.length; ++r)
    {
        const litryn_edit_range x = ranges[r];
        const size_t first = x.start + shift;
        shift += x.length - (x.end - x.start);
        for (size_t i = first; i < first + x.length; ++i)
        {
            if (i >= here.start && i - here.start < here.length)
            {
                i = here.start + here.length - 1;
                continue;
            }
            const size_t j = i < here.start ? i : i - here.length + (here.end - here.start);
            litryn_driver_chunk a;
            litryn_driver_chunk b;
            FRAME_TRY(litryn_driver_sequence_chunk(last->rows.sequence, j, &a));
            FRAME_TRY(litryn_driver_sequence_chunk(f->set.rows.sequence, i, &b));
            if (a.record == b.record && a.flags == b.flags)
            {
                continue;
            }
            ++work->stage[LITRYN_STAGE_LAYOUT_INPUTS].compared;
            bool same = false;
            FRAME_TRY(setup_equal(NULL, &a, &b, &same));
            if (!same)
            {
                return LITRYN_OK;
            }
        }
    }
    *alike = true;
    return LITRYN_OK;
}

/* A capture's text change and the paragraph setup are both driver products. A row outside the
 * text edit must still be the same in every input the plan reads. The optimizer checks
 * the shaping, candidates, flow and plan generation before taking any plans. Where the text is
 * the last layout's, only where it stands can be other: the change is the first paragraph that
 * reaches a region that is, or where none is, the last one. */
litryn_result litryn_frame_plan_change(frame_composition *f, const paragraph_set *last,
                                       const litryn_typesetting_report *shape, litryn_u64 plan_was,
                                       litryn_edit_range *change, litryn_stage_work *work)
{
    const litryn_text_layout_request *q = f->request;
    const bool edited = q->text.count != 0;
    if (!plan_was || !q->text.from || (edited && !q->text.change) || (!edited && !q->frames))
    {
        return LITRYN_OK;
    }
    const litryn_edit_range edit = edited ? q->text.change(q->text.ranges, 0)
                                          : (litryn_edit_range){f->paragraphs, f->paragraphs, 0};
    if (q->text.count > 1)
    {
        /* A source change can also invalidate a forwarded range whose text
         * did not change. Only propose the first replacement when every other
         * range keeps its indices. The patched setup below checks all its rows,
         * and the optimizer must certify every paragraph outside this edit. */
        if (!q->frames || !f->patched || !last)
        {
            return LITRYN_OK;
        }
        for (size_t i = 1; i < q->text.count; ++i)
        {
            const litryn_edit_range other = q->text.change(q->text.ranges, i);
            if (other.start >= other.end || other.end - other.start != other.length)
            {
                return LITRYN_OK;
            }
        }
        if (!covered(&edit, 1, shape))
        {
            return LITRYN_OK;
        }
    }
    if (!q->frames)
    {
        /* No frame inputs to reconcile. The optimizer still checks the
         * store generation, range bounds and every changed plan input. */
        *change = edit;
        return LITRYN_OK;
    }
    if (!f->patched || !last || last->inputs != q->text.from ||
        q->text.from != q->frames->inputs_from ||
        (edited && (!edit.length || edit.start >= edit.end)) || edit.start > f->paragraphs ||
        edit.length > f->paragraphs - edit.start || !f->paragraphs)
    {
        return LITRYN_OK;
    }
    const size_t old_count = litryn_driver_sequence_count(last->rows.sequence);
    if (edit.end > old_count || old_count - (edit.end - edit.start) != f->paragraphs - edit.length)
    {
        return LITRYN_OK;
    }
    bool alike = false;
    FRAME_TRY(rows_alike(f, last, edit, work, &alike));
    if (!alike)
    {
        return LITRYN_OK;
    }
    /* Once the splice is proved, spacing and struts only depend on the
     * setup rows within it. Omit a range only if all of its rows were retained. */
    litryn_edit_range *changed = f->changes.data;
    size_t kept = 0;
    size_t shift = 0;
    for (size_t r = 0; r < f->changes.length; ++r)
    {
        const litryn_edit_range x = changed[r];
        if (x.end - x.start == x.length)
        {
            litryn_edit_range checked = x;
            const litryn_edit_range empty = {x.end, x.end, 0};
            FRAME_TRY(
                litryn_rows_tighten(&last->rows, &f->set.rows, empty, x.end + shift, &checked));
            if (!checked.length)
            {
                continue;
            }
        }
        changed[kept++] = x;
        shift += x.length - (x.end - x.start);
    }
    f->changes.length = kept;
    const size_t from = litryn_paragraph_reuse_start(
        q->reuse, &f->composed, edit.start,
        (litryn_driver_sequence_flags(f->set.rows.sequence) & SETUP_WITH_NEXT) != 0,
        &work->stage[LITRYN_STAGE_COMPOSER]);
    if (!edited)
    {
        *change = (litryn_edit_range){from, from + 1, 1};
        return LITRYN_OK;
    }
    *change = (litryn_edit_range){from, edit.end, edit.length + (edit.start - from)};
    return LITRYN_OK;
}

static bool same_facts(const paragraph_set *a, const paragraph_set *b)
{
    return a->has == b->has && a->narrowest == b->narrowest && a->increment == b->increment &&
           a->start == b->start && a->columns == b->columns && a->first == b->first &&
           a->regions == b->regions && a->even == b->even && a->notes == b->notes &&
           a->identities == b->identities;
}

static litryn_result build_set(setup_walk *w, const litryn_rows *last,
                               const litryn_edit_range *changes, size_t count,
                               litryn_vector *remade, litryn_stage_count *work, litryn_rows *out)
{
    const frame_composition *f = w->frame;
    const litryn_text_layout_request *q = f->request;
    w->store = q->reuse ? litryn_paragraph_reuse_allocator(q->reuse) : f->allocator;
    const litryn_layout_unit initial[2] = {-1, -1};
    const litryn_row_stage stage = {.scratch = f->allocator,
                                    .store = w->store,
                                    .count = f->paragraphs,
                                    .initial = initial,
                                    .prefix_size = sizeof(initial),
                                    .records = &setup_records,
                                    .stage = {.user = w,
                                              .ids = q->ids,
                                              .shape = setup_shape,
                                              .equal = setup_equal,
                                              .verify = q->verify_reuse},
                                    .make = make_setup};
    return litryn_rows_build(&stage, last, changes, count, remade, work, out);
}

static litryn_result charge_rows(frame_composition *f, size_t count)
{
    const size_t limit = f->request->limits.storage_bytes;
    if (f->storage > limit || count > (limit - f->storage) / sizeof(setup_row))
    {
        return LITRYN_ERROR_LIMIT;
    }
    f->storage += count * sizeof(setup_row);
    return LITRYN_OK;
}

static litryn_result charge_sequence(frame_composition *f, const litryn_driver_sequence *sequence)
{
    const size_t bytes = litryn_driver_sequence_bytes(sequence);
    const size_t limit = f->request->limits.storage_bytes;
    if (f->storage > limit || bytes > limit - f->storage)
    {
        return LITRYN_ERROR_LIMIT;
    }
    f->storage += bytes;
    return LITRYN_OK;
}

litryn_result litryn_paragraph_set_build(frame_composition *f,
                                         const litryn_typesetting_report *shape,
                                         const litryn_typesetting_view *view,
                                         const litryn_text_itemization_view *items,
                                         litryn_layout_unit narrowest, const paragraph_set *last,
                                         litryn_stage_count *work)
{
    const litryn_text_layout_frames *input = f->request->frames;
    FRAME_TRY(charge_rows(f, f->paragraphs));
    f->set = (paragraph_set){.generation = litryn_typesetting_generation(shape->result),
                             .has = input->inputs_has,
                             .narrowest = f->flow.split_count ? narrowest : 0,
                             .increment = f->flow.grid_increment,
                             .start = f->flow.grid_start,
                             .columns = f->span_frame_columns,
                             .first = f->first_kinds != NULL,
                             .regions = f->flow.region_count != 0,
                             .even = f->lanes_even,
                             .notes = f->flow.note_count != 0,
                             .identities = f->flow.identity_words != 0};
    if (input->remade_count && !input->remade)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    FRAME_TRY(litryn_vector_init(&f->changes, f->allocator, sizeof(litryn_edit_range),
                                 _Alignof(litryn_edit_range)));
    litryn_vector between;
    FRAME_TRY(litryn_vector_init(&between, f->allocator, sizeof(litryn_edit_range),
                                 _Alignof(litryn_edit_range)));
    const litryn_edit_range *edits = input->remade;
    size_t count = input->remade_count;
    f->patched = last && last->rows.sequence && shape->work.kept_paragraphs &&
                 last->generation == shape->previous_generation &&
                 shape->was == litryn_driver_sequence_count(last->rows.sequence) &&
                 same_facts(&f->set, last);
    litryn_result s = LITRYN_OK;
    if (f->patched && last->inputs != input->inputs_from)
    {
        f->patched = last->from && last->from == input->inputs_from;
        if (f->patched)
        {
            s = litryn_rows_between(last->edits, last->edit_count, edits, count, &between);
            edits = between.data;
            count = between.length;
        }
    }
    if (s == LITRYN_OK)
    {
        setup_walk w = {.frame = f, .shaped = view, .items = items};
        f->patched = f->patched && covered(edits, count, shape);
        s = build_set(&w, f->patched ? &last->rows : NULL, edits, count, &f->changes, work,
                      &f->set.rows);
    }
    litryn_vector_destroy(&between);
    FRAME_TRY(s);
    return charge_sequence(f, f->set.rows.sequence);
}

/* The next shaping pass needs the input rows with the same unmeasured
 * widths it will start with. Keep that sequence intact. Compose with a
 * derived sequence that shares its records outside quarter turns. */
static litryn_result measured_set(frame_composition *f, litryn_stage_count *work)
{
    litryn_text_itemization_view items;
    FRAME_TRY(litryn_text_itemization_get(f->request->items, &items));
    setup_walk w = {.frame = f, .shaped = &f->context->shaped, .items = &items};
    litryn_vector changes;
    FRAME_TRY(litryn_vector_init(&changes, f->allocator, sizeof(litryn_edit_range),
                                 _Alignof(litryn_edit_range)));
    litryn_result s = LITRYN_OK;
    size_t replaced = 0;
    for (size_t i = 0; s == LITRYN_OK && i < f->paragraphs;)
    {
        i = litryn_driver_sequence_find_flagged(f->set.rows.sequence, i, SETUP_QUARTER);
        if (i == f->paragraphs)
        {
            break;
        }
        const size_t first = i;
        while (i < f->paragraphs && f->measures[i])
        {
            ++i;
        }
        const litryn_edit_range r = {first, i, i - first};
        replaced += r.length;
        s = i == first ? LITRYN_ERROR_INVALID_ARGUMENT : litryn_vector_append(&changes, &r, 1);
    }
    if (s == LITRYN_OK)
    {
        s = charge_rows(f, replaced);
    }
    litryn_rows rows = {0};
    if (s == LITRYN_OK)
    {
        s = build_set(&w, &f->set.rows, changes.data, changes.length, NULL, work, &rows);
    }
    litryn_vector_destroy(&changes);
    if (s != LITRYN_OK)
    {
        litryn_driver_sequence_drop(rows.sequence);
        return s;
    }
    f->measured = rows.sequence;
    f->reader = (litryn_driver_reader){0};
    return charge_sequence(f, f->measured);
}

/* Quarter-turned cells' measures (`rotation: 90deg | 270deg`, LANGUAGE §8): each such cell's
 * is the widest of its lines set unbroken, over all its paragraphs
 * (litryn_paragraph_optimizer_unbroken_widths, with the composition's own request), which every
 * paragraph of the cell is set at and whose identity word 17 it is: from the cell's own text, never
 * from its row's other cells or where composition reaches it. */
litryn_result litryn_learn_turned(frame_composition *f, const litryn_paragraph_optimizer_request *q,
                                  const litryn_paragraph_interactive_options *options,
                                  litryn_stage_count *work)
{
    if (!f->measures)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_optimizer_request probe = *q;
    probe.reuse = NULL;
    probe.reuse_verify = false;
    probe.ids = NULL;
    probe.shaped = NULL;
    probe.observe_work = NULL;
    litryn_result s =
        litryn_paragraph_optimizer_unbroken_widths(f->allocator, &probe, options, f->measures);
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < f->paragraphs;)
    {
        if (!f->measures[i])
        {
            ++i;
            continue;
        }
        /* One cell's paragraphs, all turned alike, from its first to the one closing it. */
        size_t end = i;
        litryn_layout_unit widest = f->measures[i];
        while (!(litryn_frame_record_at(f, end)->setup.cell & LITRYN_FLOW_CELL_CLOSES))
        {
            if (++end >= f->paragraphs || !f->measures[end])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            widest = f->measures[end] > widest ? f->measures[end] : widest;
        }
        for (; i <= end; ++i)
        {
            f->measures[i] = widest;
        }
    }
    return measured_set(f, work);
}
