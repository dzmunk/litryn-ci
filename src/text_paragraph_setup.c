#include "text_layout_internal.h"
#include <string.h>

static const setup_record *read_setup(frame_composition *f, size_t i)
{
    if (f->read && f->read_at == i)
    {
        return f->read;
    }
    f->read = litryn_paragraph_records(
        litryn_typesetting_start_at(&f->text, i).results[LITRYN_PARAGRAPH_SETUP]);
    f->read_at = i;
    if (f->turned && f->cells[i].width)
    {
        size_t at = 0;
        for (size_t left = f->turned_count; left > 1; left -= left / 2)
        {
            at += f->turned[at + left / 2].paragraph <= i ? left / 2 : 0;
        }
        f->read = &f->turned[at].setup;
    }
    return f->read;
}

const litryn_paragraph_record *litryn_frame_record_at(void *user, size_t paragraph)
{
    return &read_setup(user, paragraph)->record;
}

litryn_line_geometry_strut litryn_frame_strut_at(frame_composition *f, size_t i)
{
    const setup_record *r = read_setup(f, i);
    return (litryn_line_geometry_strut){.above_baseline = r->strut[0],
                                        .below_baseline = r->strut[1],
                                        .ascent = r->face[0],
                                        .descent = r->face[1],
                                        .leading = r->record.setup.leading};
}

static bool keeps_equal(litryn_paragraph_keep x, litryn_paragraph_keep y)
{
    return x.minimum_before == y.minimum_before && x.minimum_after == y.minimum_after &&
           x.with_next == y.with_next && x.together == y.together && x.pair == y.pair;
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
           a->scoring.hyphenate_zone == b->scoring.hyphenate_zone &&
           a->scoring.hyphenate_limit == b->scoring.hyphenate_limit &&
           a->scoring.across == b->scoring.across && a->scoring.balance == b->scoring.balance &&
           !memcmp(a->identity, b->identity, sizeof(a->identity)) &&
           a->break_before == b->break_before && a->cell == b->cell && a->row_role == b->row_role &&
           a->line_oriented == b->line_oriented && a->span_right == b->span_right &&
           a->grid_align == b->grid_align && a->split_lanes == b->split_lanes &&
           a->row_span == b->row_span && a->span_columns == b->span_columns &&
           a->indent == b->indent && pairs_equal(a->line_indents, b->line_indents) &&
           a->split_measure == b->split_measure && a->row_height == b->row_height &&
           pairs_equal(a->table_spaces, b->table_spaces) && a->span_measure == b->span_measure;
}

static bool same_record(const litryn_paragraph_result *x, const litryn_paragraph_result *y)
{
    const setup_record *u = litryn_paragraph_records(x);
    const setup_record *v = litryn_paragraph_records(y);
    const litryn_paragraph_record *a = &u->record;
    const litryn_paragraph_record *b = &v->record;
    return pairs_equal(u->strut, v->strut) && pairs_equal(u->face, v->face) &&
           same_setup(&a->setup, &b->setup) && a->hanging_end == b->hanging_end &&
           a->hanging_gap == b->hanging_gap && pairs_equal(a->insets, b->insets) &&
           pairs_equal(a->cell_edges, b->cell_edges) && pairs_equal(a->nudges, b->nudges) &&
           a->object_width == b->object_width && a->table_side == b->table_side &&
           a->split_gutter == b->split_gutter && a->split_left == b->split_left &&
           a->split_width == b->split_width && a->cell_turn == b->cell_turn &&
           a->anchor == b->anchor && a->split_from_right == b->split_from_right;
}

typedef struct setup_walk
{
    frame_composition *frame;
    const litryn_text_itemization_view *items;
    bool even; /* Whether the story's columns are of one width. */
    /* What a span of 2 columns measures, from the first and up to the last, of 3 and so on. */
    const litryn_u64 *spans;
    const litryn_paragraph_result *before; /* The setup of the paragraph before the one made. */
} setup_walk;

#define FRAME_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result paragraph_lanes(const setup_walk *w, size_t i, litryn_paragraph_record *record,
                                     unsigned *flags)
{
    const frame_composition *f = w->frame;
    const litryn_text_layout_frames *input = f->request->frames;
    const unsigned lanes = litryn_text_layout_input(input, i)->split_lanes;
    litryn_publishing_flow_split split = {
        .lanes = lanes,
        .from_right = lanes && (litryn_typesetting_start_at(&f->text, i).base_level & 1u),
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
    const litryn_layout_unit width = litryn_publishing_lane_width(f->narrowest, split);
    if (turned || record->setup.cap.lines || !w->even || !width)
    {
        *flags |= turned || record->setup.cap.lines ? SETUP_LANE_PARAGRAPH : SETUP_LANE_COLUMNS;
        return LITRYN_OK;
    }
    record->setup.split_measure = width;
    if (f->flow.identity_words)
    {
        record->setup.identity[6] = lanes;
        record->setup.identity[7] = (litryn_u64)split.gutter;
        record->setup.identity[8] = (litryn_u64)width;
    }
    return LITRYN_OK;
}

/* Paragraph i's span, in its record. */
static void paragraph_span(const setup_walk *w, size_t i, litryn_paragraph_setup *r)
{
    const frame_composition *f = w->frame;
    const litryn_text_layout_frames *input = f->request->frames;
    const size_t columns = f->span_frame_columns;
    const unsigned asked = litryn_text_layout_input(input, i)->span_columns;
    const size_t n = asked == LITRYN_PUBLISHING_SPAN_ALL || asked > columns ? columns : asked;
    /* A table spanning some of the columns stands from the first, as its columns resolve. */
    const bool right = n >= 2 && n < columns &&
                       !((input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
                         litryn_text_layout_input(input, i)->cell) &&
                       (litryn_typesetting_start_at(&f->text, i).base_level & 1u);
    if (n < 2)
    {
        return;
    }
    r->span_columns = (unsigned)n;
    r->span_right = right;
    r->span_measure = (litryn_layout_unit)w->spans[2 * (n - 2) + right];
    if (f->flow.identity_words)
    {
        r->identity[9] = (litryn_u64)n | (right ? 256u : 0u);
        r->identity[10] = (litryn_u64)r->span_measure;
    }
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
        const litryn_typesetting_run *run = litryn_typesetting_run_record(shaped, k);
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
                                  const litryn_typesetting_result *typesetting, size_t paragraph,
                                  const setup_record *marker, litryn_line_geometry_strut *strut)
{
    const litryn_typesetting_paragraph p_shaped =
        litryn_typesetting_paragraph_at(shaped, paragraph);
    const litryn_typesetting_paragraph *p = &p_shaped;
    for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
    {
        if (litryn_typesetting_run_record(shaped, k)->object)
        {
            return LITRYN_OK;
        }
    }
    litryn_layout_unit above = marker->strut[0];
    litryn_layout_unit below = marker->strut[1];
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
                                 .typesetting = typesetting,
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
        above = ascent > above ? ascent : above;
        below = descent > below ? descent : below;
    }
    strut->above_baseline = above > strut->above_baseline ? above : strut->above_baseline;
    strut->below_baseline = below > strut->below_baseline ? below : strut->below_baseline;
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

static litryn_result prepare(const setup_walk *w, size_t i, setup_record *row, unsigned *flags)
{
    frame_composition *f = w->frame;
    const litryn_text_layout_request *q = f->request;
    const litryn_text_layout_frames *input = q->frames;
    const unsigned has = input->inputs_has;
    const litryn_typesetting_result *typesetting = f->typesetting;
    const litryn_typesetting_view *shaped = &f->text;
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(shaped, i);
    const litryn_typesetting_paragraph *p = &p_shaped;
    /* Its inputs as the composer reads them; a value the flow has none of is what its reader
     * gives without it. Its cap, spacing, identity and first metrics follow; notes, lanes and
     * spans complete it. */
    litryn_paragraph_record *record = &row->record;
    *record = (litryn_paragraph_record){0};
    litryn_paragraph_setup *r = &record->setup;
    const litryn_paragraph_inputs *in = litryn_text_layout_input(input, i);
    if (((has & LITRYN_PARAGRAPH_HAS_BREAKS) && in->break_before > 5) ||
        ((has & LITRYN_PARAGRAPH_HAS_KEEPS) &&
         (in->keep.minimum_before > 8 || in->keep.minimum_after > 8)) ||
        ((has & LITRYN_PARAGRAPH_HAS_SPLITS) &&
         (in->split_lanes == 1 || in->split_lanes > LITRYN_PUBLISHING_COLUMNS_MAX ||
          in->split_gutter < 0)) ||
        ((has & LITRYN_PARAGRAPH_HAS_SPANS) && in->span_columns == 1) ||
        ((has & LITRYN_PARAGRAPH_HAS_ANCHORS) && in->anchor > LITRYN_PUBLISHING_FLOW_EDGE_FOOT))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    record->anchor = has & LITRYN_PARAGRAPH_HAS_ANCHORS ? in->anchor : 0;
    const bool cells = has & LITRYN_PARAGRAPH_HAS_CELLS;
    const bool indents = has & LITRYN_PARAGRAPH_HAS_INDENTS;
    *r = (litryn_paragraph_setup){
        .kept_before = has & LITRYN_PARAGRAPH_HAS_KEPT_BEFORE ? in->kept_before : 0,
        .first_line_end =
            p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE && !p->first_line_probe
                ? p->first_line
                : SIZE_MAX,
        .first_floor = -1,
        /* A quarter-turned cell's: one unit until learnt (litryn_learn_turned). */
        .cell_measure = cells && (has & LITRYN_PARAGRAPH_HAS_TURNED_CELL) && (in->cell_turn & 1u),
        .break_before = has & LITRYN_PARAGRAPH_HAS_BREAKS ? in->break_before : 0,
        .cell = cells ? in->cell : 0,
        .row_role =
            cells && (has & LITRYN_PARAGRAPH_HAS_ROW_ROLES) ? in->row_role : LITRYN_FLOW_ROW_BODY,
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
        /* Any lines are at least one, which asks for nothing. */
        r->keep = (litryn_paragraph_keep){
            .minimum_before = in->keep.minimum_before > 1 ? in->keep.minimum_before : 0,
            .minimum_after = in->keep.minimum_after > 1 ? in->keep.minimum_after : 0,
            .with_next = in->keep.with_next,
            .together = in->keep.together,
            .pair = in->keep.pair};
    }
    if (indents)
    {
        record->hanging_end = in->hanging_end;
        record->hanging_gap = in->hanging_gap;
        if (has & LITRYN_PARAGRAPH_HAS_INSETS)
        {
            record->insets[0] = in->insets[0];
            record->insets[1] = in->insets[1];
        }
    }
    if (cells && (has & LITRYN_PARAGRAPH_HAS_TURNED_CELL) && in->cell_turn)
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
        record->object_width = in->object_width;
        record->table_side = in->table_side;
    }
    const litryn_line_geometry_strut_request request = {.typesetting = typesetting,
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
    const setup_record *marker = w->before ? litryn_paragraph_records(w->before) : NULL;
    if (!p->logical_length && marker && marker->record.hanging_end)
    {
        FRAME_TRY(marker_floor(q, shaped, typesetting, i - 1, marker, &strut));
    }
    /* A floor below which every line's strut stays changes nothing. */
    most = strut.above_baseline > most ? strut.above_baseline : most;
    if ((has & LITRYN_PARAGRAPH_HAS_FIRST_FLOORS) && f->flow.region_count &&
        in->first_floor < most && !record->anchor)
    {
        r->first_floor = in->first_floor;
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
        /* Zero in words the paragraph has no use for. Whatever its strut, the line of a marker
         * has no height (frame_vertical): all ones, as no strut is. */
        litryn_u64 *identity = r->identity;
        identity[0] = record->hanging_end ? UINT64_MAX : (litryn_u64)strut.above_baseline;
        identity[1] = record->hanging_end ? UINT64_MAX : (litryn_u64)strut.below_baseline;
        identity[2] = (litryn_u64)(indents ? in->indent : 0);
        if (has & LITRYN_PARAGRAPH_HAS_INSETS)
        {
            identity[3] = (litryn_u64)in->insets[0];
            identity[4] = (litryn_u64)in->insets[1];
        }
        if (has & LITRYN_PARAGRAPH_HAS_LINE_INDENTS)
        {
            identity[5] = (litryn_u64)in->line_indents[1];
        }
        if (f->flow.grid_count && in->grid_align)
        {
            /* On the baseline grid: its increment and start (words 11 to 13). */
            identity[11] = 1;
            identity[12] = (litryn_u64)f->flow.grid_increment;
            identity[13] = (litryn_u64)f->flow.grid_start;
        }
        identity[14] = (litryn_u64)r->cell_measure; /* A quarter-turned cell's measure. */
        identity[15] = record->hanging_end ? UINT64_MAX : (litryn_u64)strut.ascent;
    }
    if (p->has_cap)
    {
        /* Its cap: its lines, and its width as composition measures it, a fragment per
         * run; it drops by the height of a line of its text. */
        unsigned char lines = 0;
        litryn_layout_unit width = 0;
        size_t end = 0;
        size_t cap_first;
        size_t cap_end;
        litryn_typesetting_cap_runs(shaped, p, &cap_first, &cap_end);
        for (size_t k = cap_first; k < cap_end; ++k)
        {
            const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(shaped, k);
            const litryn_typesetting_run_view *run = &run_at;
            int64_t design = 0;
            for (size_t g = run->first_glyph; g < run->first_glyph + run->glyph_count; ++g)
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
            end = run->logical_start + run->logical_length - p->logical_start;
        }
        /* A line of its text: its text's leading, or its text's font where that reaches
         * further, as line geometry measures it. */
        litryn_layout_unit above = strut.above_baseline;
        litryn_layout_unit below = strut.below_baseline;
        for (size_t k = cap_first; k < cap_end; ++k)
        {
            const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(shaped, k);
            const litryn_typesetting_run_view *run = &run_at;
            if (!run->record->cap_text_units_per_em)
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
                                     .typesetting = typesetting,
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
    }
    if (in->spacing.before < 0 || in->spacing.after < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r->space = in->spacing;
    FRAME_TRY(litryn_layout_own_scoring(w->items, i, &r->scoring));
    const bool note = f->flow.note_count && i >= f->note_paragraph;
    if (note)
    {
        /* A note is set in its area: no space kept before it, no paragraph kept with the next,
         * never on the baseline grid. Its own lines keep together as they do in the text; a
         * table's rows part. */
        r->space = (litryn_paragraph_block_space){0};
        r->keep.with_next = 0;
        r->keep.pair = false;
        r->keep.together = r->keep.together && !in->cell;
        r->kept_before = 0;
        r->grid_align = false;
        r->identity[11] = r->identity[12] = r->identity[13] = 0;
    }
    if (f->flow.split_count)
    {
        FRAME_TRY(paragraph_lanes(w, i, record, flags));
    }
    if (f->span_frame_columns)
    {
        paragraph_span(w, i, r);
    }

    const bool body = note || !p->logical_length;
    const bool span = (has & LITRYN_PARAGRAPH_HAS_SPANS) && in->span_columns;
    const bool wrap = r->cell || (record->hanging_end && !body) ||
                      ((has & LITRYN_PARAGRAPH_HAS_SPLITS) && in->split_lanes) || span ||
                      (f->flow.grid_count && in->grid_align) ||
                      p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE || r->cap.lines;
    *flags |= (litryn_paragraph_setup_check(r) ? 0u : SETUP_INVALID) |
              (note && (r->break_before || r->cell) ? SETUP_NOTE_FLOW : 0u) |
              (r->cell && record->cell_turn ? SETUP_TURNED : 0u) | (p->has_cap ? SETUP_CAP : 0u) |
              (r->first_line_end != SIZE_MAX ? SETUP_FIRST : 0u) |
              (record->anchor ? SETUP_ANCHOR : 0u) | (wrap ? SETUP_WRAP : 0u) |
              (span ? SETUP_SPAN : 0u) | (r->span_columns > 1 && note ? SETUP_NOTE_SPAN : 0u) |
              (r->first_floor >= 0 ? SETUP_FLOOR : 0u);
    return LITRYN_OK;
}

static litryn_result make_setup(void *maker, size_t i, litryn_allocator allocator,
                                litryn_paragraph_result **out)
{
    setup_record made;
    unsigned flags = 0;
    FRAME_TRY(prepare(maker, i, &made, &flags));
    const litryn_vector one = {.data = &made, .length = 1, .element_size = sizeof(made)};
    const litryn_vector none = {0};
    FRAME_TRY(litryn_paragraph_result_make(allocator, &one, &none, out));
    (*out)->flags = flags;
    return LITRYN_OK;
}

/* What the frames say to every paragraph, whether it asks or not: the words of its setup that are
 * not its own. */
static litryn_result frames_say(setup_walk *w, const litryn_publishing_view *model,
                                litryn_vector *said)
{
    frame_composition *f = w->frame;
    const litryn_text_layout_frames *input = f->request->frames;
    const litryn_publishing_story_view story =
        litryn_publishing_story_at(model->order, input->story);
    const size_t columns =
        story.first_frame == SIZE_MAX
            ? 0
            : litryn_publishing_frame_at(model->order, story.first_frame).definition->columns;
    const litryn_quantity_rational grid = model->baseline_grid.absolute;
    const litryn_quantity_rational start = model->baseline_grid_start.absolute;
    w->even = !story.columns->unequal;
    f->narrowest = story.columns->narrowest;
    const litryn_u64 words[] = {(litryn_u64)f->narrowest,
                                columns,
                                grid.numerator,
                                grid.denominator,
                                start.numerator,
                                start.denominator,
                                (w->even ? 1u : 0u) | (f->first_kinds ? 2u : 0u) |
                                    (f->flow.region_count ? 4u : 0u) |
                                    (f->flow.identity_words ? 8u : 0u) |
                                    (grid.negative ? 16u : 0u) | (start.negative ? 32u : 0u),
                                f->stood};
    const size_t count = sizeof(words) / sizeof(*words);
    FRAME_TRY(litryn_vector_append(said, words, count));
    for (size_t k = 4; k < 2 * (columns + 1); ++k)
    {
        litryn_layout_unit measure;
        FRAME_TRY(litryn_text_layout_span_measure(input->publishing, input->story, k / 2, k % 2,
                                                  &measure));
        FRAME_TRY(litryn_vector_append(said, &(litryn_u64){(litryn_u64)measure}, 1));
    }
    w->spans = (const litryn_u64 *)said->data + count;
    return LITRYN_OK;
}

/* Every paragraph's setup is a result in the shaping's rows, made of the paragraph there, of its
 * layout inputs, which move with its text, and of what the frames say. */
litryn_result litryn_frame_setups(frame_composition *f, const litryn_typesetting_report *shaped,
                                  const litryn_text_itemization_view *items,
                                  const litryn_publishing_view *model, litryn_vector *changes,
                                  litryn_stage_count *work)
{
    setup_walk w = {.frame = f, .items = items};
    litryn_vector said;
    FRAME_TRY(litryn_vector_init(&said, f->allocator, sizeof(litryn_u64), _Alignof(litryn_u64)));
    bool filled = true;
    litryn_result s = frames_say(&w, model, &said);
    if (s == LITRYN_OK)
    {
        const litryn_paragraph_result_stage stage = {.slot = LITRYN_PARAGRAPH_SETUP,
                                                     .settings = true,
                                                     .shared = said.data,
                                                     .shared_count = said.length,
                                                     .before = &w.before,
                                                     .make = make_setup,
                                                     .maker = &w,
                                                     .same = same_record};
        s = litryn_paragraphs_fill(shaped->result, shaped, &stage, changes, work);
        if (s == LITRYN_OK && f->request->verify_reuse && shaped->work.kept_paragraphs)
        {
            s = litryn_paragraphs_filled(shaped->result, &stage, &filled);
        }
    }
    litryn_vector_destroy(&said);
    return s == LITRYN_OK && !filled ? LITRYN_ERROR_INVALID_ARGUMENT : s;
}

/* Quarter-turned cells (`rotation: 90deg | 270deg`, LANGUAGE §8): each one's measure is the widest
 * of its lines set unbroken, over all its paragraphs (litryn_paragraph_optimizer_unbroken, with
 * the composition's own request), which every paragraph of the cell is set at and whose identity
 * word 14 it is: from the cell's own text, never from its row's other cells or where composition
 * reaches it. Its lines and the spaces between its paragraphs, one below another, lie across it:
 * the first cell too deep for its column is refused at its text. */
litryn_result litryn_learn_turned(frame_composition *f, const litryn_paragraph_optimizer_request *q,
                                  const litryn_paragraph_interactive_options *options,
                                  litryn_stage_count *work)
{
    if (!f->cells)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_optimizer_request probe = *q;
    probe.reuse = NULL;
    probe.reuse_verify = false;
    probe.ids = NULL;
    probe.shaped = NULL;
    probe.observe_work = NULL;
    litryn_result s = litryn_paragraph_optimizer_unbroken(f->allocator, &probe, options, f->cells);
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < f->paragraphs;)
    {
        if (!f->cells[i].width)
        {
            ++i;
            continue;
        }
        /* One cell's paragraphs, all turned alike, from its first to the one closing it. */
        const size_t first = i;
        litryn_paragraph_unbroken cell = f->cells[i];
        for (; !(litryn_frame_record_at(f, i)->setup.cell & LITRYN_FLOW_CELL_CLOSES); ++i)
        {
            if (i + 1 >= f->paragraphs || !f->cells[i + 1].width)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_paragraph_unbroken *next = &f->cells[i + 1];
            const litryn_layout_unit between = litryn_frame_record_at(f, i)->setup.space.after;
            const litryn_layout_unit above = litryn_frame_record_at(f, i + 1)->setup.space.before;
            if (between > INT64_MAX - above || next->depth > INT64_MAX - above - between ||
                cell.depth > INT64_MAX - above - between - next->depth)
            {
                return LITRYN_ERROR_LIMIT;
            }
            cell.width = next->width > cell.width ? next->width : cell.width;
            cell.depth += between + above + next->depth;
        }
        ++i;
        f->turned_count += i - first;
        for (size_t k = first; k < i; ++k)
        {
            f->cells[k] = cell;
        }
        if (!f->refusal && litryn_cell_too_deep(f, first))
        {
            f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN;
            f->split_paragraph = first;
        }
    }
    if (f->refusal)
    {
        return LITRYN_OK;
    }
    /* The shaping keeps the setups it has, which the next layout asks after. */
    turned_setup *turned = NULL;
    FRAME_TRY(litryn_frame_allocate(f, f->turned_count, sizeof(*turned), _Alignof(turned_setup),
                                    (void **)&turned));
    for (size_t i = 0, k = 0; i < f->paragraphs; ++i)
    {
        if (f->cells[i].width)
        {
            turned[k] = (turned_setup){.paragraph = i, .setup = *read_setup(f, i)};
            litryn_paragraph_setup *setup = &turned[k++].setup.record.setup;
            setup->cell_measure = f->cells[i].width;
            setup->identity[14] = f->flow.identity_words ? (litryn_u64)f->cells[i].width : 0;
        }
    }
    f->turned = turned;
    f->read = NULL;
    work->made += f->turned_count;
    return LITRYN_OK;
}
