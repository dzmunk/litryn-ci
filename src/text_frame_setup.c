#include "text_layout_internal.h"
#include <string.h>

litryn_result litryn_frame_allocate(frame_composition *f, size_t count, size_t size,
                                    size_t alignment, void **out)
{
    if (!count)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    const size_t limit = f->request->limits.storage_bytes;
    if (f->storage > limit || count > (limit - f->storage) / size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result s = litryn_allocate(f->allocator, count * size, alignment, out);
    if (s == LITRYN_OK)
    {
        f->storage += count * size;
    }
    return s;
}

static bool wrap_refusal(litryn_text_layout_refusal refusal)
{
    return refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE;
}

/* Whether `refusal` is a footnote's body's: a break or span, or a table. */
bool litryn_footnote_refusal(litryn_text_layout_refusal refusal)
{
    return refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE;
}

/* Whether `refusal` of request q's frames stands in: lanes and spans always, each clearing one
 * more; a wrap once, all of them ignored, after which one is refused (a shaped frame's text). */
bool litryn_stands_in(const litryn_text_layout_request *q, const frame_composition *f)
{
    const litryn_text_layout_refusal refusal = f->refusal;
    return (litryn_footnote_refusal(refusal) && f->stand_end > f->split_paragraph) ||
           (refusal == LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN && q->frames &&
            (q->frames->inputs_has & LITRYN_PARAGRAPH_HAS_TURNED_CELL) &&
            f->split_paragraph < f->paragraphs && f->split_paragraph < q->frames->input_count &&
            litryn_text_layout_input(q->frames, f->split_paragraph)->cell_turn) ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH ||
           (wrap_refusal(refusal) && q->frames && !q->frames->wraps_ignored) ||
           (refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW && q->frames &&
            (q->frames->inputs_has & LITRYN_PARAGRAPH_HAS_ANCHORS));
}

/* Paragraph `i` of *q, refused for `refusal`, set without its lanes or span from now on, or its
 * text without wraps: *q is the standing request, and the stand-in is recorded for the caller. */
litryn_result litryn_stand_in(litryn_allocator a, standing_request *standing,
                              const litryn_text_layout_request **q, const frame_composition *f,
                              size_t logical_start)
{
    const litryn_text_layout_refusal refusal = f->refusal;
    const size_t i = f->split_paragraph;
    const litryn_text_layout_frames *input = (*q)->frames;
    if (*q != &standing->request)
    {
        standing->request = **q;
        standing->frames = *input;
        standing->frames.inputs = 0;
        standing->frames.inputs_from = 0;
        standing->request.frames = &standing->frames;
        if (input->paragraph_inputs || input->input_at)
        {
            if (input->input_count > SIZE_MAX / sizeof(litryn_paragraph_inputs))
            {
                return LITRYN_ERROR_LIMIT;
            }
            const litryn_result r =
                litryn_allocate(a, input->input_count * sizeof(litryn_paragraph_inputs),
                                _Alignof(litryn_paragraph_inputs), (void **)&standing->rows);
            if (r != LITRYN_OK)
            {
                return r;
            }
            standing->count = input->input_count;
            for (size_t j = 0; j < input->input_count; ++j)
            {
                standing->rows[j] = *litryn_text_layout_input(input, j);
            }
            standing->frames.input_at = NULL;
            standing->frames.paragraph_inputs = standing->rows;
        }
        *q = &standing->request;
    }
    const litryn_text_layout_stand_in found = {refusal, logical_start};
    litryn_paragraph_inputs *rows = standing->rows;
    if (litryn_footnote_refusal(refusal))
    {
        /* A note's paragraph set without its break, a table's without the table, a span's
         * without the span: each is then a plain paragraph of the note. */
        for (size_t k = i; rows && k < f->stand_end && k < standing->count; ++k)
        {
            rows[k].break_before = 0;
            rows[k].cell = 0;
            rows[k].row_role = 0;
            rows[k].row_span = 0;
            rows[k].cell_turn = 0;
            rows[k].span_columns = 0;
        }
        /* With its last table the text has no cells, nor what belongs to them. */
        bool cells = false;
        for (size_t k = 0; !cells && rows && k < standing->count; ++k)
        {
            cells = rows[k].cell != 0;
        }
        if (!cells)
        {
            standing->frames.inputs_has &=
                ~(unsigned)(LITRYN_PARAGRAPH_HAS_CELLS | LITRYN_PARAGRAPH_HAS_ROW_ROLES |
                            LITRYN_PARAGRAPH_HAS_ROW_SPANS | LITRYN_PARAGRAPH_HAS_TURNED_CELL |
                            LITRYN_PARAGRAPH_HAS_TABLE_SPACES);
        }
        return standing->request.stand_ins
                   ? litryn_vector_append(standing->request.stand_ins, &found, 1)
                   : LITRYN_OK;
    }
    if (refusal == LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN)
    {
        /* The cell is set upright: each of its paragraphs, from the one opening it to the one
         * closing it, loses its turn. */
        const size_t n = standing->count;
        if (!rows || i >= n)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t from = i;
        size_t to = i + 1;
        while (from && !(rows[from].cell & LITRYN_FLOW_CELL_OPENS))
        {
            --from;
        }
        while (to < n && !(rows[to - 1].cell & LITRYN_FLOW_CELL_CLOSES))
        {
            ++to;
        }
        for (size_t k = from; k < to; ++k)
        {
            rows[k].cell_turn = 0;
        }
        return standing->request.stand_ins
                   ? litryn_vector_append(standing->request.stand_ins, &found, 1)
                   : LITRYN_OK;
    }
    if (refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW)
    {
        /* Each object at a column's edge stands at its anchor line. */
        standing->frames.inputs_has &= ~(unsigned)LITRYN_PARAGRAPH_HAS_ANCHORS;
        return standing->request.stand_ins
                   ? litryn_vector_append(standing->request.stand_ins, &found, 1)
                   : LITRYN_OK;
    }
    if (wrap_refusal(refusal))
    {
        standing->frames.wraps_ignored = true;
        return standing->request.stand_ins
                   ? litryn_vector_append(standing->request.stand_ins, &found, 1)
                   : LITRYN_OK;
    }
    const bool lanes = refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS ||
                       refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH;
    const unsigned has = standing->frames.inputs_has;
    if (!rows || !(has & (lanes ? LITRYN_PARAGRAPH_HAS_SPLITS : LITRYN_PARAGRAPH_HAS_SPANS)) ||
        i >= standing->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned *field = lanes ? &rows[i].split_lanes : &rows[i].span_columns;
    bool cleared = *field != 0;
    *field = 0;
    /* Its span goes with that of each line hanging on its first: a list's marker, an object. */
    for (size_t k = i;
         !lanes && (has & LITRYN_PARAGRAPH_HAS_INDENTS) && k && rows[k - 1].hanging_end; --k)
    {
        cleared |= rows[k - 1].span_columns != 0;
        rows[k - 1].span_columns = 0;
    }
    if (!cleared)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Each stand-in clears one more. */
    }
    return standing->request.stand_ins
               ? litryn_vector_append(standing->request.stand_ins, &found, 1)
               : LITRYN_OK;
}

void litryn_standing_destroy(litryn_allocator a, standing_request *standing)
{
    litryn_deallocate(a, standing->rows,
                      standing->rows ? standing->count * sizeof(litryn_paragraph_inputs) : 0,
                      _Alignof(litryn_paragraph_inputs));
}

void litryn_frame_destroy(frame_composition *f)
{
    litryn_driver_sequence_drop(f->measured);
    litryn_driver_sequence_drop(f->set.rows.sequence);
    litryn_vector_destroy(&f->changes);
    litryn_deallocate(f->allocator, f->first_kinds,
                      f->first_kinds ? f->region_samples * sizeof(*f->first_kinds) : 0,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, f->first_lengths,
                      f->first_lengths ? f->region_samples * sizeof(*f->first_lengths) : 0,
                      _Alignof(litryn_layout_unit));
    litryn_vector_destroy(&f->outline_rings);
    litryn_vector_destroy(&f->wrap_outlines);
    litryn_deallocate(f->allocator, f->rooms, f->flow.region_count * sizeof(*f->rooms),
                      _Alignof(struct room_region));
    litryn_deallocate(f->allocator, f->shaped, f->flow.region_count * sizeof(*f->shaped),
                      _Alignof(litryn_u64));
    litryn_deallocate(f->allocator, f->along, f->flow.region_count * sizeof(*f->along),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, f->wraps, f->flow.wrap_count * sizeof(*f->wraps),
                      _Alignof(litryn_paragraph_wrap));
    litryn_deallocate(f->allocator, f->wrap_read, f->wrap_read_count * sizeof(*f->wrap_read),
                      _Alignof(litryn_publishing_wrap_block));
    litryn_deallocate(f->allocator, f->runs, f->run_count * sizeof(*f->runs),
                      _Alignof(struct frame_run));
    litryn_deallocate(f->allocator, (void *)f->fixed, f->fixed_count * sizeof(*f->fixed),
                      _Alignof(const litryn_publishing_anchor_wrap *));
    litryn_deallocate(f->allocator, f->floors, f->floors ? f->paragraphs * sizeof(*f->floors) : 0,
                      _Alignof(size_t));
    litryn_deallocate(f->allocator, f->standing, f->standing_room * sizeof(*f->standing),
                      _Alignof(litryn_publishing_flow_object));
    litryn_deallocate(f->allocator, f->start_aligned, f->settings_count * sizeof(bool),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, f->fitting, f->settings_count * sizeof(bool), _Alignof(bool));
    litryn_deallocate(f->allocator, f->justify_last, f->settings_count * sizeof(bool),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, f->scoring, f->settings_count * sizeof(*f->scoring),
                      _Alignof(litryn_paragraph_scoring));
    litryn_deallocate(f->allocator, (void *)f->flow.region_map.ranges,
                      f->flow.region_map.count * sizeof(*f->flow.region_map.ranges),
                      _Alignof(litryn_paragraph_region_range));
    litryn_deallocate(f->allocator, (void *)f->flow.regions,
                      f->region_samples * sizeof(*f->flow.regions),
                      _Alignof(litryn_paragraph_region));
    litryn_deallocate(f->allocator, (void *)f->flow.region_starts, f->region_samples,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, (void *)f->flow.balance, f->region_samples,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, f->measures,
                      f->measures ? f->paragraphs * sizeof(*f->measures) : 0,
                      _Alignof(litryn_layout_unit));
    litryn_deallocate(f->allocator, f->regions, f->region_total * sizeof(*f->regions),
                      _Alignof(litryn_publishing_flow_region));
    litryn_deallocate(f->allocator, (void *)f->flow.note_bodies,
                      f->flow.note_body_count * sizeof(unsigned), _Alignof(unsigned));
    litryn_deallocate(f->allocator, (void *)f->flow.note_marks, f->flow.note_count * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(f->allocator, f->areas, f->area_count * sizeof(*f->areas),
                      _Alignof(litryn_publishing_flow_area));
}

litryn_result litryn_frame_strut(void *user, const litryn_line_geometry_strut_request *q,
                                 litryn_line_geometry_strut *out)
{
    frame_composition *f = user;
    if (q->linebreak != f->linebreak || q->paragraph >= f->paragraphs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_frame_strut_at(f, q->paragraph);
    return LITRYN_OK;
}

litryn_result litryn_frame_spacing(void *user, const litryn_block_layout_spacing_request *q,
                                   litryn_block_layout_spacing *out)
{
    frame_composition *f = user;
    if (q->input_paragraph >= f->flow.spacing_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_paragraph_setup *r = &litryn_frame_record_at(f, q->input_paragraph)->setup;
    *out = (litryn_block_layout_spacing){.before = r->space.before, .after = r->space.after};
    /* A paragraph shorter than its drop cap ends where the cap's last line would, as the search
     * placed it: its after-space grows by the lines it lacks. */
    if (r->cap.lines > q->line_count)
    {
        const litryn_layout_unit missing = (litryn_layout_unit)(r->cap.lines - q->line_count);
        if (r->cap.pitch > (INT64_MAX - out->after) / missing)
        {
            return LITRYN_ERROR_LIMIT;
        }
        out->after += missing * r->cap.pitch;
    }
    return LITRYN_OK;
}

static litryn_result frame_vertical(void *user, const litryn_line_compose_view *v, size_t line,
                                    litryn_paragraph_vertical *out)
{
    frame_composition *f = user;
    if (line >= v->line_count || litryn_line_compose_line_at(v, line).paragraph >= f->paragraphs ||
        v->linebreak != f->linebreak)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_geometry_measure_request q = {
        .composition = v,
        .line = line,
        .strut = litryn_frame_strut_at(f, litryn_line_compose_line_at(v, line).paragraph),
        .font_metrics = f->request->metrics,
        .font_metrics_user = f->request->metrics_user};
    litryn_line_geometry_measurement measured;
    litryn_result s = litryn_line_geometry_measure(&q, &measured);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (measured.outcome != LITRYN_LINE_GEOMETRY_READY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_paragraph_vertical){.above = measured.line.above_baseline,
                                       .below = measured.line.below_baseline,
                                       .ascent = measured.line.content_ascent,
                                       .leading =
                                           measured.line.strut_above + measured.line.strut_below};
    const litryn_text_layout_frames *frames = f->request->frames;
    if ((frames->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
        litryn_text_layout_input(frames, litryn_line_compose_line_at(v, line).paragraph)
            ->hanging_end)
    {
        *out = (litryn_paragraph_vertical){0}; /* A hanging marker takes no block extent. */
    }
    return LITRYN_OK;
}

/* Mirrors line geometry: a line's extents are its strut and each fragment's scaled font metrics,
 * its strut its paragraph's or, where the paragraph's leading is its text's (setup.leading), that
 * of its largest text. Selected lines still go through frame_vertical in final replay. */
static litryn_result frame_vertical_intrinsic(void *user,
                                              const litryn_paragraph_vertical_intrinsic_request *q,
                                              litryn_paragraph_vertical_certificate *out)
{
    frame_composition *f = user;
    if (q->paragraph >= f->paragraphs || q->linebreak != f->linebreak)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_layout_frames *frames = f->request->frames;
    const litryn_line_geometry_strut strut = litryn_frame_strut_at(f, q->paragraph);
    if ((frames->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
        litryn_text_layout_input(frames, q->paragraph)->hanging_end)
    {
        *out = (litryn_paragraph_vertical_certificate){.certified = true};
        return LITRYN_OK;
    }
    if (strut.above_baseline < 0 || strut.below_baseline < 0 ||
        (!strut.above_baseline && !strut.below_baseline))
    {
        return LITRYN_OK; /* Exact composition reports the invalid strut. */
    }
    const bool sized = strut.leading.em.numerator != 0;
    const litryn_paragraph_vertical own = {.above = strut.above_baseline,
                                           .below = strut.below_baseline,
                                           .ascent = strut.ascent,
                                           .leading = strut.above_baseline + strut.below_baseline};
    if (!q->fragment)
    {
        *out = (litryn_paragraph_vertical_certificate){.certified = true};
        *(sized ? &out->unled : &out->vertical) = own;
        return LITRYN_OK;
    }
    const litryn_shaped_fragment *fragment = q->fragment;
    if (q->object)
    {
        /* An inline object stands on the baseline at its box's extents, as line geometry sets
         * them (LANGUAGE §5). */
        *out = (litryn_paragraph_vertical_certificate){.certified = true,
                                                       .vertical = q->object_extents};
        return LITRYN_OK;
    }
    if (cap_fragment(f->context, q->paragraph, &fragment->key, fragment->face))
    {
        /* A drop cap sets no line's extent, as line geometry measures it. */
        *out = (litryn_paragraph_vertical_certificate){.certified = true};
        return LITRYN_OK;
    }
    const litryn_line_geometry_font_metrics_request metrics_request = {
        .linebreak = f->linebreak,
        .key = fragment->key,
        .face = fragment->face,
        .script = fragment->script,
        .shaping_direction = fragment->shaping_direction,
        .units_per_em = fragment->units_per_em};
    litryn_line_geometry_font_metrics m = {0};
    litryn_result s = f->request->metrics(f->request->metrics_user, &metrics_request, &m);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (m.ascent < 0 || m.descent < 0)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit size;
    litryn_layout_unit ascent;
    litryn_layout_unit descent;
    s = litryn_layout_from_length(fragment->key.size, &size);
    if (s == LITRYN_OK)
    {
        s = litryn_layout_scale_design(m.ascent, size, fragment->units_per_em, &ascent);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_layout_scale_design(m.descent, size, fragment->units_per_em, &descent);
    }
    litryn_layout_unit lead[2] = {0, 0};
    if (s == LITRYN_OK && sized && litryn_line_geometry_leads(&fragment->key))
    {
        s = litryn_line_geometry_leading(strut.leading, &fragment->key, &lead[0], &lead[1]);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (fragment->face.value & LITRYN_TYPESETTING_FACE_STANDS_IN)
    {
        /* A face standing in for its text's first family sets no line's height, as line geometry
         * measures it. */
        ascent = descent = 0;
    }
    *out = (litryn_paragraph_vertical_certificate){
        .certified = true,
        .leads = lead[0] || lead[1],
        .vertical = {.above = ascent > lead[0] ? ascent : lead[0],
                     .below = descent > lead[1] ? descent : lead[1],
                     .ascent = ascent,
                     .leading = lead[0] + lead[1]}};
    return LITRYN_OK;
}

#define FRAME_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Whether hanging paragraph `i` holds nothing to set: an object's line on lines of its own (a
 * margin note's, or an object's with a wrap that takes no room), whose paint stands apart. */
static bool hanging_object(const litryn_typesetting_view *shaped, size_t i)
{
    return !litryn_typesetting_paragraph_at(shaped, i).logical_length;
}

/* Whether a list's marker stands on paragraph `i`'s first line, itself or hanging before it. */
static bool marked_line(const litryn_text_layout_frames *input,
                        const litryn_typesetting_view *shaped, size_t i)
{
    bool marker = litryn_text_layout_input(input, i)->hanging_end && !hanging_object(shaped, i);
    for (; !marker && i && litryn_text_layout_input(input, i - 1)->hanging_end; --i)
    {
        marker = !hanging_object(shaped, i - 1);
    }
    return marker;
}

/* The first paragraph that cannot span (LANGUAGE §4), refused. */
static void spans_refused(frame_composition *f, const litryn_typesetting_view *shaped)
{
    const litryn_text_layout_frames *input = f->request->frames;
    for (size_t i = 0; f->spans_framed && i < f->paragraphs; ++i)
    {
        i = litryn_driver_sequence_find_flagged(f->set.rows.sequence, i, SETUP_SPAN);
        if (i >= f->paragraphs)
        {
            break;
        }
        /* A table spans whole, its caller giving each of its paragraphs the table's span. */
        const bool indents = (input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) != 0;
        const bool marked = indents && marked_line(input, shaped, i);
        const bool paragraph = marked ||
                               ((input->inputs_has & LITRYN_PARAGRAPH_HAS_SPLITS) &&
                                litryn_text_layout_input(input, i)->split_lanes) ||
                               litryn_frame_record_at(f, i)->setup.cap.lines;
        if (litryn_text_layout_input(input, i)->span_columns && (paragraph || f->spans_uneven))
        {
            f->refusal = paragraph ? LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH
                                   : LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS;
            /* What hangs is located at the text it stands on, as a list's marker is generated. */
            while (indents && litryn_text_layout_input(input, i)->hanging_end &&
                   i + 1 < f->paragraphs)
            {
                ++i;
            }
            f->split_paragraph = i;
            return;
        }
    }
}

/* What the text holds that no line beside a wrap or in a shaped frame takes yet, plain paragraphs
 * and footnotes only: the first such paragraph, a list's by its item's text (its marker is
 * generated), or the first of all where the columns balance; SIZE_MAX for none. */
static size_t wrap_refused(frame_composition *f, const litryn_typesetting_view *shaped,
                           bool gridded, bool balanced, bool outlined,
                           litryn_text_layout_refusal *cause)
{
    const litryn_text_layout_frames *input = f->request->frames;
    const unsigned has = input->inputs_has;
    *cause = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW;
    const size_t i = litryn_driver_sequence_find_flagged(f->set.rows.sequence, 0, SETUP_WRAP);
    if (i < f->paragraphs)
    {
        const litryn_paragraph_inputs none = {0};
        const litryn_paragraph_inputs *row =
            input->input_count ? litryn_text_layout_input(input, i) : &none;
        /* A note's body is set in its areas, which take no wrap: its label hangs. A margin
         * note's line, or an object's with a wrap, hangs with nothing set in it. */
        const bool hangs = (has & LITRYN_PARAGRAPH_HAS_INDENTS) && row->hanging_end;
        const bool item =
            hangs && !(f->flow.note_count && f->flow.note_bodies[i]) && !hanging_object(shaped, i);
        const bool first_line = litryn_typesetting_paragraph_at(shaped, i).first_line !=
                                LITRYN_TYPESETTING_FIRST_LINE_NONE;
        const bool flow = ((has & LITRYN_PARAGRAPH_HAS_CELLS) && row->cell) ||
                          ((has & LITRYN_PARAGRAPH_HAS_SPLITS) && row->split_lanes) ||
                          ((has & LITRYN_PARAGRAPH_HAS_SPANS) && row->span_columns) ||
                          ((has & LITRYN_PARAGRAPH_HAS_GRID) && row->grid_align && gridded);
        if (flow || item || first_line || litryn_frame_record_at(f, i)->setup.cap.lines)
        {
            /* Beside a wrap only, each its own; a table, lanes, a span or the grid first, and
             * anything in a shaped frame, stay 3122. */
            *cause = outlined || flow ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW
                     : item           ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST
                     : first_line     ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE
                                      : LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP;
            return hangs && i + 1 < f->paragraphs ? i + 1 : i;
        }
    }
    if (!balanced && !f->caps)
    {
        return SIZE_MAX;
    }
    *cause = outlined   ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW
             : balanced ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE
                        : LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP;
    return 0;
}

litryn_result litryn_frame_setup(frame_composition *f, const litryn_linebreak_result *breaks,
                                 const litryn_typesetting_report *shape, const paragraph_set *last,
                                 litryn_stage_count *work)
{
    const litryn_text_layout_request *q = f->request;
    const litryn_text_layout_frames *input = q->frames;
    litryn_publishing_view model;
    litryn_typesetting_view shaped;
    FRAME_TRY(litryn_publishing_get(input->publishing, &model));
    FRAME_TRY(litryn_typesetting_get(shape->result, &shaped));
    if (f->context->optical)
    {
        f->storage = f->context->optical->changes.capacity * sizeof(optical_edge);
    }
    if (model.page_count > q->limits.pages)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (input->story >= model.story_count || !q->metrics || !q->strut ||
        ((input->paragraph_inputs || input->input_at) ? input->input_count != shaped.paragraph_count
                                                      : input->input_count || input->inputs_has))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned has = input->inputs_has;
    /* Insets and line indents are an indent's, a table's columns its keeps' and its cells'. */
    if (((has & (LITRYN_PARAGRAPH_HAS_INSETS | LITRYN_PARAGRAPH_HAS_LINE_INDENTS)) &&
         !(has & LITRYN_PARAGRAPH_HAS_INDENTS)) ||
        ((has & LITRYN_PARAGRAPH_HAS_CELLS) && !(has & LITRYN_PARAGRAPH_HAS_KEEPS)) ||
        ((has & (LITRYN_PARAGRAPH_HAS_ROW_ROLES | LITRYN_PARAGRAPH_HAS_ROW_SPANS |
                 LITRYN_PARAGRAPH_HAS_TURNED_CELL | LITRYN_PARAGRAPH_HAS_TABLE_SPACES)) &&
         !(has & LITRYN_PARAGRAPH_HAS_CELLS)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    f->flow.break_count = has & LITRYN_PARAGRAPH_HAS_BREAKS ? input->input_count : 0;
    /* The story's composer (LANGUAGE §6), for paragraphs given none. */
    f->line_oriented = q->composition && q->composition->present &&
                       q->composition->composer == LITRYN_COMPOSER_LINE;
    f->flow.indent_count = has & LITRYN_PARAGRAPH_HAS_INDENTS ? input->input_count : 0;
    f->flow.composer_count = has & LITRYN_PARAGRAPH_HAS_COMPOSERS ? input->input_count : 0;
    /* The sequence states exact presence. An array may have an empty column
     * (including after a stand-in clears the last span). */
    bool split = (has & LITRYN_PARAGRAPH_HAS_SPLITS) && input->input_at;
    bool spanning = (has & LITRYN_PARAGRAPH_HAS_SPANS) && input->input_at;
    bool gridded = (has & LITRYN_PARAGRAPH_HAS_GRID) && input->input_at;
    for (size_t i = 0; !input->input_at && i < input->input_count; ++i)
    {
        const litryn_paragraph_inputs *row = litryn_text_layout_input(input, i);
        split |= (has & LITRYN_PARAGRAPH_HAS_SPLITS) && row->split_lanes;
        spanning |= (has & LITRYN_PARAGRAPH_HAS_SPANS) && row->span_columns;
        gridded |= (has & LITRYN_PARAGRAPH_HAS_GRID) && row->grid_align;
    }
    gridded &= model.baseline_grid.absolute.numerator != 0;
    if (gridded)
    {
        FRAME_TRY(litryn_layout_from_length(model.baseline_grid, &f->flow.grid_increment));
        if (model.baseline_grid_start.absolute.numerator)
        {
            FRAME_TRY(litryn_layout_from_length(model.baseline_grid_start, &f->flow.grid_start));
        }
        if (f->flow.grid_increment <= 0)
        {
            return LITRYN_ERROR_LIMIT; /* Below a layout unit. */
        }
        f->flow.grid_tolerance = LITRYN_LAYOUT_GRID_TOLERANCE;
        f->flow.grid_count = input->input_count;
    }
    f->linebreak = breaks;
    f->paragraphs = shaped.paragraph_count;
    f->flow.spacing_count = shaped.paragraph_count;
    bool quartered = false; /* A cell turned a quarter or three (the flow's cell_measures). */
    for (size_t i = 0; (has & LITRYN_PARAGRAPH_HAS_TURNED_CELL) && i < f->paragraphs; ++i)
    {
        /* A turned cell's paragraph is a cell's, its content between its edges. */
        const unsigned char turn = litryn_text_layout_input(input, i)->cell_turn;
        if (turn > 3 || (turn && (!litryn_text_layout_input(input, i)->cell ||
                                  litryn_text_layout_input(input, i)->cell_edges[0] < 0 ||
                                  litryn_text_layout_input(input, i)->cell_edges[0] >=
                                      litryn_text_layout_input(input, i)->cell_edges[1])))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        quartered |= (turn & 1u) != 0;
    }
    if (quartered)
    {
        /* One unit until learnt (litryn_learn_turned), which marks the paragraph turned a quarter.
         */
        FRAME_TRY(litryn_frame_allocate(f, f->paragraphs, sizeof(*f->measures),
                                        _Alignof(litryn_layout_unit), (void **)&f->measures));
        for (size_t i = 0; i < f->paragraphs; ++i)
        {
            f->measures[i] = litryn_text_layout_input(input, i)->cell_turn & 1u ? 1 : 0;
        }
    }
    f->flow.cell_count = has & LITRYN_PARAGRAPH_HAS_CELLS ? f->paragraphs : 0;
    f->flow.opens_page = input->opens_page;
    f->flow.vertical = frame_vertical;
    f->flow.vertical_intrinsic = frame_vertical_intrinsic;
    f->flow.vertical_user = f;
    const litryn_publishing_story *story = &model.stories[input->story];
    const litryn_publishing_thread_columns *thread = &story->columns;
    FRAME_TRY(thread->status);
    f->flow.region_count = thread->regions;
    const bool balanced = thread->balanced;
    if (q->reuse && f->paragraphs)
    {
        /* With box insets, the left and right ones too: the left moves the lines; with drop caps
         * (after the insets, zero without them), each cap's lines and width; with first or end
         * indents (after those, zero without them), the first line's and the end one; with split
         * paragraphs (after those, zero where unused), each one's lanes, gutter and lane measure;
         * with spans (after those), its columns and edge and its span's measure; on the baseline
         * grid (after those), whether it is aligned, the increment and the start. */
        f->flow.identity_count = f->paragraphs;
        f->flow.identity_words = f->measures                               ? 18
                                 : gridded                                 ? 17
                                 : spanning                                ? 14
                                 : split                                   ? 12
                                 : has & LITRYN_PARAGRAPH_HAS_LINE_INDENTS ? 9
                                 : has & LITRYN_PARAGRAPH_HAS_INSETS       ? 5
                                                                           : 3;
    }
    /* Spans make their bands from each frame's first column and page (span_columns), and
     * `hyphenate-across: spread` finds a page turn by them (litryn_paragraph_scoring.across). */
    bool turns = (has & LITRYN_PARAGRAPH_HAS_BREAKS) || spanning;
    litryn_text_itemization_view items;
    FRAME_TRY(litryn_text_itemization_get(q->items, &items));
    litryn_text_cursor placed = {0};
    for (size_t i = 0; i < items.paragraph_count && !turns; ++i)
    {
        const litryn_publishing_paragraph *d =
            litryn_text_paragraph_at(&items, &placed, i).record->paragraph_defaults;
        turns = d && (d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS)) &&
                d->hyphenate_across == 2;
    }
    /* The text's objects with a wrap, which the composer sets it around as it places them. */
    const unsigned parts = litryn_text_sequence_flags(items.chunks);
    const bool objects =
        (parts & LITRYN_TEXT_PART_WRAPS) && !input->wraps_ignored && f->flow.region_count;
    FRAME_TRY(litryn_frame_columns(f, &model, turns, objects));
    if ((parts & LITRYN_TEXT_PART_WRAPS) && model.anchor_wrap_count)
    {
        FRAME_TRY(litryn_frame_fixed_objects(f, &model));
    }
    const litryn_layout_unit narrowest = thread->narrowest;
    FRAME_TRY(litryn_frame_prepare_rooms(f, &model));
    const bool wrapped = f->flow.wrap_count != 0;
    const bool outlined = f->rooms != NULL;
    if (f->first_kinds)
    {
        f->flow.first_kinds = f->first_kinds;
        f->flow.first_lengths = f->first_lengths;
    }
    if (f->flow.region_count)
    {
        /* Footnotes are set at the thread's narrowest column's measure in every column. */
        FRAME_TRY(litryn_frame_notes(f, &shaped, narrowest));
        if (f->refusal)
        {
            return LITRYN_OK;
        }
        /* A note area stands at its column's foot, which a shaped or path frame's outline does
         * not keep: footnotes there are refused at the first mark (beside a wrap, outline wraps
         * included, they are set; their areas take no wrap). */
        for (size_t i = 0; f->flow.note_count && f->rooms && i < f->flow.region_count; ++i)
        {
            if (f->rooms[i].count || f->rooms[i].along)
            {
                f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW;
                f->split_paragraph = f->first_mark;
                return LITRYN_OK;
            }
        }
    }
    if ((wrapped || outlined) && f->first_kinds)
    {
        /* A first baseline in a thread a wrap reaches or holding a shaped frame: their searches
         * take a line's height wherever it stands. */
        f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE;
        f->split_paragraph = 0;
        return LITRYN_OK;
    }
    if (split)
    {
        /* A footnote's split paragraph sets its lanes in its area, whose measure is the
         * narrowest column's as theirs is (litryn_paragraph_flow.note_measure). */
        f->flow.split_count = f->paragraphs;
        f->lanes_even = !thread->unequal;
    }
    if (spanning && story->first_frame != SIZE_MAX)
    {
        f->spans_framed = true;
        f->spans_uneven = thread->uneven_span;
        const size_t count =
            litryn_publishing_frame_at(model.order, story->first_frame).definition->columns;
        if (count >= 2)
        {
            f->flow.span_count = f->paragraphs;
            f->span_frame_columns = count;
        }
    }
    FRAME_TRY(litryn_paragraph_set_build(f, shape, &shaped, &items, narrowest, last, work));
    const litryn_driver_sequence *rows = f->set.rows.sequence;
    const litryn_u64 flags = litryn_driver_sequence_flags(rows);
    f->caps = (flags & SETUP_CAP) != 0;
    f->flow.cap_count = f->caps ? f->paragraphs : 0;
    f->flow.keep_count = (has & LITRYN_PARAGRAPH_HAS_KEEPS) || f->caps ? f->paragraphs : 0;
    f->flow.first_line_count = flags & SETUP_FIRST ? f->paragraphs : 0;
    f->flow.floor_count = flags & SETUP_FLOOR ? f->paragraphs : 0;
    if (f->caps && f->flow.identity_words && f->flow.identity_words < 7)
    {
        f->flow.identity_words = 7;
    }
    const size_t anchored = flags & SETUP_ANCHOR
                                ? litryn_driver_sequence_find_flagged(rows, 0, SETUP_ANCHOR)
                                : SIZE_MAX;
    f->flow.anchor_count = anchored == SIZE_MAX ? 0 : f->paragraphs;
    if (wrapped || outlined || objects)
    {
        litryn_text_layout_refusal cause;
        const size_t refused = wrap_refused(f, &shaped, gridded, balanced, outlined, &cause);
        if (refused != SIZE_MAX && (wrapped || outlined))
        {
            f->refusal = cause;
            f->split_paragraph = refused;
            return LITRYN_OK;
        }
        if (objects && (refused != SIZE_MAX || f->first_kinds))
        {
            f->object_refusal = f->first_kinds ? LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE : cause;
            f->object_refused = f->first_kinds ? 0 : refused;
        }
        else if (objects)
        {
            litryn_frame_place_objects(f, parts);
        }
    }
    if (flags & (SETUP_LANE_PARAGRAPH | SETUP_LANE_COLUMNS))
    {
        f->split_paragraph =
            litryn_driver_sequence_find_flagged(rows, 0, SETUP_LANE_PARAGRAPH | SETUP_LANE_COLUMNS);
        litryn_driver_chunk refused;
        FRAME_TRY(litryn_driver_sequence_chunk(rows, f->split_paragraph, &refused));
        f->refusal = refused.flags & SETUP_LANE_PARAGRAPH
                         ? LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH
                         : LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS;
    }
    if (spanning && !f->refusal)
    {
        spans_refused(f, &shaped);
        /* A footnote's text never spans: it is set in its areas. */
        if (!f->refusal && (flags & SETUP_NOTE_SPAN))
        {
            f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW;
            f->split_paragraph = litryn_driver_sequence_find_flagged(rows, 0, SETUP_NOTE_SPAN);
            f->stand_end = f->split_paragraph + 1;
        }
    }
    /* An object at its column's top or bottom (LANGUAGE §5) is placed in plain columns: not
     * yet beside footnotes, a table's header or footer rows (repeated at a column's top and
     * foot), split or spanning paragraphs, the baseline grid or columns that balance. */
    if (anchored != SIZE_MAX && !f->refusal &&
        (f->flow.note_count || (has & LITRYN_PARAGRAPH_HAS_ROW_ROLES) || split || spanning ||
         gridded || balanced))
    {
        f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW;
        f->split_paragraph = anchored;
    }
    /* An object at a column's edge moves a column's first lines: not with a first baseline. */
    if (anchored != SIZE_MAX && !f->refusal && f->first_kinds)
    {
        f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE;
        f->split_paragraph = anchored;
    }
    /* A quarter-turned cell (cell_measures) is set apart from its row's depth: not yet with a
     * footnote's mark, whose line places its note, a drop cap, which its measure does not count,
     * spanning a frame's columns, or in text with an object at a column's top or bottom, whose
     * move takes a column's lines in order. A cell turned at all holds no list: its hanging marker,
     * which shares its item's first line's place, is not placed in turned text (located at its
     * item: the marker is generated). */
    for (size_t i = 0;
         (input->inputs_has & LITRYN_PARAGRAPH_HAS_TURNED_CELL) && !f->refusal && i < f->paragraphs;
         ++i)
    {
        const bool marker = litryn_text_layout_input(input, i)->cell_turn &&
                            (input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
                            litryn_text_layout_input(input, i)->hanging_end;
        if (!marker && !litryn_frame_record_at(f, i)->setup.cell_measure)
        {
            continue;
        }
        bool marked = (spanning && litryn_frame_record_at(f, i)->setup.span_columns > 1) ||
                      litryn_frame_record_at(f, i)->setup.cap.lines || anchored != SIZE_MAX;
        const litryn_typesetting_paragraph para = litryn_typesetting_paragraph_at(&shaped, i);
        const size_t start = para.logical_start;
        const size_t end = start + para.logical_length;
        for (size_t k = 0; !marked && k < f->flow.note_count; ++k)
        {
            marked = f->flow.note_marks[k] >= start && f->flow.note_marks[k] < end;
        }
        if (marked || marker)
        {
            f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN;
            f->split_paragraph = marker && i + 1 < f->paragraphs ? i + 1 : i;
        }
    }
    return LITRYN_OK;
}

#undef FRAME_TRY

static const litryn_paragraph_setup *frame_setup_at(void *user, size_t paragraph)
{
    frame_composition *f = user;
    return &litryn_frame_record_at(f, paragraph)->setup;
}

/* The composer's flow (composed): `flow` reading each paragraph's inputs from its record (made by
 * litryn_frame_setup), each record checked (litryn_paragraph_setup_check), and the facts the
 * composer would scan the records for. */
litryn_result litryn_frame_records(frame_composition *f)
{
    const litryn_paragraph_flow *a = &f->flow;
    f->composed = *a;
    if (!f->paragraphs)
    {
        return LITRYN_OK;
    }
    if (a->identity_words > LITRYN_PARAGRAPH_SETUP_WORDS || !f->set.rows.sequence)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_layout_frames *input = f->request->frames;
    const litryn_u64 flags = litryn_driver_sequence_flags(f->set.rows.sequence);
    if (flags & SETUP_INVALID)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool indexed = (flags & SETUP_INDEXED) != 0;
    const bool line = (flags & SETUP_LINE) != 0;
    const bool turned = (flags & SETUP_TURNED) != 0;
    const unsigned has = input->inputs_has;
    f->record_has =
        (has & (LITRYN_PARAGRAPH_HAS_INDENTS | LITRYN_PARAGRAPH_HAS_KEEPS)) |
        (has & LITRYN_PARAGRAPH_HAS_INDENTS ? has & LITRYN_PARAGRAPH_HAS_LINE_INDENTS : 0u) |
        (turned ? LITRYN_PARAGRAPH_HAS_TURNED_CELL : 0u) |
        (a->split_count ? LITRYN_PARAGRAPH_HAS_SPLITS : 0u) |
        (has & LITRYN_PARAGRAPH_HAS_ROW_ROLES) | (a->span_count ? LITRYN_PARAGRAPH_HAS_SPANS : 0u) |
        (a->grid_count ? LITRYN_PARAGRAPH_HAS_GRID : 0u) |
        (a->anchor_count ? LITRYN_PARAGRAPH_HAS_ANCHORS : 0u) |
        (f->first_kinds ? LITRYN_PARAGRAPH_HAS_FIRST_METRICS : 0u) |
        (a->floor_count ? LITRYN_PARAGRAPH_HAS_FIRST_FLOORS : 0u);
    litryn_paragraph_flow *c = &f->composed;
    c->setup_at = frame_setup_at;
    c->setup_user = f;
    c->setup_indexed = indexed;
    c->setup_line_oriented = line;
    c->setup_has = (has & LITRYN_PARAGRAPH_HAS_TABLE_SPACES ? LITRYN_FLOW_HAS_TABLE_SPACES : 0u) |
                   (has & LITRYN_PARAGRAPH_HAS_ROW_ROLES ? LITRYN_FLOW_HAS_ROW_ROLES : 0u) |
                   (has & LITRYN_PARAGRAPH_HAS_ROW_SPANS ? LITRYN_FLOW_HAS_ROW_SPANS : 0u);
    return LITRYN_OK;
}
