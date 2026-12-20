#include "text_layout_internal.h"
#include <string.h>

/* litryn_paragraph_flow.room: a shaped frame's region asks the outline's room (page_geometry.c),
 * the one reader pagination's walk asks too, in the region's coordinates. */
litryn_result litryn_frame_room(void *user, size_t region, litryn_layout_unit top,
                                litryn_layout_unit height,
                                litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES],
                                size_t *count)
{
    frame_composition *f = user;
    if (region >= f->flow.region_count || !f->rooms ||
        (!f->rooms[region].count && !f->rooms[region].along && !f->rooms[region].wrap_count) ||
        top < 0 || height < 0 || top > INT64_MAX / 4 || height > INT64_MAX / 4)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const struct room_region *r = &f->rooms[region];
    if (r->along)
    {
        /* A path frame's one line takes its whole reach; the optimizer gives it one line. */
        out[0] = 0;
        out[1] = r->right - r->left;
        *count = 1;
        return LITRYN_OK;
    }
    _Static_assert(LITRYN_PARAGRAPH_STRETCHES == LITRYN_PUBLISHING_STRETCHES, "one bound");
    litryn_result s = LITRYN_OK;
    if (r->count)
    {
        s = litryn_publishing_room((const litryn_path_segment *)f->outline_rings.data + r->first,
                                   r->count, r->inset, r->left, r->right, r->top + top,
                                   r->top + top + height, f->allocator, out, count);
    }
    else
    {
        out[0] = r->left; /* The column, which only outline wraps cut. */
        out[1] = r->right;
        *count = 1;
    }
    if (s == LITRYN_OK && r->wrap_count)
    {
        /* Less the outline wraps across the band, as pagination cuts it. */
        s = litryn_publishing_outline_cut(
            (const litryn_path_segment *)f->outline_rings.data,
            (const litryn_publishing_wrap_outline *)f->wrap_outlines.data + r->wrap_first,
            r->wrap_count, r->left, r->right, r->top + top, r->top + top + height, f->allocator,
            out, count);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < 2 * *count; ++i)
    {
        out[i] -= r->left;
    }
    return LITRYN_OK;
}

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
    unsigned *cleared = lanes ? &rows[i].split_lanes : &rows[i].span_columns;
    /* A list item's span goes with its marker's, the paragraph before it. */
    const bool marker = !lanes && i && (has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
                        rows[i - 1].hanging_end && rows[i - 1].span_columns;
    if (!*cleared && !marker)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Each stand-in clears one more. */
    }
    *cleared = 0;
    if (marker)
    {
        rows[i - 1].span_columns = 0;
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
    litryn_driver_sequence_drop(f->set.rows.sequence);
    litryn_vector_destroy(&f->changes);
    litryn_deallocate(f->allocator, f->first_kinds,
                      f->first_kinds ? f->flow.region_count * sizeof(*f->first_kinds) : 0,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, f->first_lengths,
                      f->first_lengths ? f->flow.region_count * sizeof(*f->first_lengths) : 0,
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
    litryn_deallocate(f->allocator, f->start_aligned, f->settings_count * sizeof(bool),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, f->fitting, f->settings_count * sizeof(bool), _Alignof(bool));
    litryn_deallocate(f->allocator, f->justify_last, f->settings_count * sizeof(bool),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, f->scoring, f->settings_count * sizeof(*f->scoring),
                      _Alignof(litryn_paragraph_scoring));
    litryn_deallocate(f->allocator, (void *)f->flow.regions,
                      f->flow.region_count * sizeof(*f->flow.regions),
                      _Alignof(litryn_paragraph_region));
    litryn_deallocate(f->allocator, (void *)f->flow.region_starts, f->flow.region_count,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, (void *)f->flow.balance, f->flow.region_count,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, f->positions, f->position_count * sizeof(*f->positions),
                      _Alignof(litryn_publishing_flow_position));
    litryn_deallocate(f->allocator, f->start_regions, f->paragraphs * sizeof(size_t),
                      _Alignof(size_t));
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
    litryn_deallocate(f->allocator, f->note_mark_lines, f->flow.note_count * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(f->allocator, f->note_starts, f->flow.note_count * sizeof(size_t),
                      _Alignof(size_t));
}

litryn_result litryn_frame_strut(void *user, const litryn_line_geometry_strut_request *q,
                                 litryn_line_geometry_strut *out)
{
    frame_composition *f = user;
    if (q->linebreak != f->linebreak || q->paragraph >= f->paragraphs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = *litryn_frame_strut_at(f, q->paragraph);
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
        .strut = *litryn_frame_strut_at(f, litryn_line_compose_line_at(v, line).paragraph),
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
                                       .ascent = measured.line.content_ascent};
    const litryn_text_layout_frames *frames = f->request->frames;
    if ((frames->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
        litryn_text_layout_input(frames, litryn_line_compose_line_at(v, line).paragraph)
            ->hanging_end)
    {
        *out = (litryn_paragraph_vertical){0}; /* A hanging marker takes no block extent. */
    }
    return LITRYN_OK;
}

/* Mirrors line geometry: a line's extents are the strut and each fragment's scaled
 * font metrics. Selected lines still go through frame_vertical in final replay. */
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
    const litryn_line_geometry_strut strut = *litryn_frame_strut_at(f, q->paragraph);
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
    if (!q->fragment)
    {
        *out = (litryn_paragraph_vertical_certificate){.certified = true,
                                                       .vertical = {.above = strut.above_baseline,
                                                                    .below = strut.below_baseline,
                                                                    .ascent = strut.ascent}};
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
        /* A drop cap sets no line's extent, as line geometry measures it: the floor alone. */
        *out = (litryn_paragraph_vertical_certificate){
            .certified = true,
            .vertical = {.above = strut.above_baseline, .below = strut.below_baseline}};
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
    if (s != LITRYN_OK)
    {
        return s;
    }
    /* A face standing in for its text's first family sets no line's content height, as line
     * geometry measures it. */
    const bool stands_in = (fragment->face.value & LITRYN_TYPESETTING_FACE_STANDS_IN) != 0;
    *out = (litryn_paragraph_vertical_certificate){
        .certified = true,
        .vertical = {.above = ascent > strut.above_baseline ? ascent : strut.above_baseline,
                     .below = descent > strut.below_baseline ? descent : strut.below_baseline,
                     .ascent = stands_in ? 0 : ascent}};
    return LITRYN_OK;
}

/* The room regions, once (shaped frames, path frames and outline wraps ask them). */
static litryn_result rooms_open(frame_composition *f)
{
    const size_t count = f->flow.region_count;
    if (!count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (f->rooms)
    {
        return LITRYN_OK;
    }
    litryn_result r = LITRYN_OK;
    if (!f->outline_rings.element_size)
    {
        r = litryn_vector_init(&f->outline_rings, f->allocator, sizeof(litryn_path_segment),
                               _Alignof(litryn_path_segment));
    }
    r = r == LITRYN_OK ? litryn_frame_allocate(f, count, sizeof(*f->rooms),
                                               _Alignof(struct room_region), (void **)&f->rooms)
                       : r;
    r = r == LITRYN_OK ? litryn_frame_allocate(f, count, sizeof(*f->shaped), _Alignof(litryn_u64),
                                               (void **)&f->shaped)
                       : r;
    r = r == LITRYN_OK
            ? litryn_frame_allocate(f, count, sizeof(*f->along), _Alignof(bool), (void **)&f->along)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(f->rooms, 0, count * sizeof(*f->rooms));
    memset(f->shaped, 0, count * sizeof(*f->shaped));
    memset(f->along, 0, count * sizeof(*f->along));
    f->flow.shaped = f->shaped;
    f->flow.along = f->along;
    f->flow.room = litryn_frame_room;
    f->flow.room_user = f;
    return LITRYN_OK;
}

#define FRAME_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Split paragraphs' lanes (`split`, LANGUAGE §4): in a thread whose frames' columns are all
 * as wide, exactly, each lane is the narrowest column, or an upright table cell's content (its
 * cell_edges), less the gutters over the lanes, rounded down (litryn_publishing_lane_width), and
 * the paragraph's lines are set in it as in a column of that width, its indent included. The
 * first paragraph that cannot be split is refused, and stands in set without lanes
 * (litryn_stand_in). */
static litryn_result frame_lanes(frame_composition *f, const litryn_publishing_view *model)
{
    const litryn_text_layout_frames *input = f->request->frames;
    f->flow.split_count = f->paragraphs;
    bool even = true;
    litryn_quantity first = {0};
    for (size_t frame = model->stories[input->story].first_frame; even && frame != SIZE_MAX;
         frame = model->frames[frame].next)
    {
        litryn_quantity width;
        FRAME_TRY(litryn_publishing_column_width(input->publishing, frame, &width));
        if (frame == model->stories[input->story].first_frame)
        {
            first = width;
        }
        else
        {
            FRAME_TRY(litryn_quantity_equal(first, width, &even));
        }
    }
    f->lanes_even = even;
    return LITRYN_OK;
}

/* Spanning paragraphs (`span`, LANGUAGE §4): in a thread whose frames have as many columns of
 * one width a gutter apart, exactly, a paragraph spans its columns, all of them when the frame has
 * fewer, from the first, or for a right-to-left paragraph spanning fewer than all to the last, at
 * the narrowest such span of the thread's frames (litryn_paragraph_flow.span_columns). In frames
 * all of one column nothing spans. The first that cannot span is refused: a list item, a table's
 * paragraph (LANGUAGE §8), a split paragraph or one with a drop cap wherever it stands, or any
 * in frames of other columns, and stands in set without its span (litryn_stand_in). */
static litryn_result frame_spans(frame_composition *f, const litryn_publishing_view *model)
{
    const litryn_text_layout_frames *input = f->request->frames;
    const size_t head = model->stories[input->story].first_frame;
    if (head == SIZE_MAX)
    {
        return LITRYN_OK; /* A story in no frame is unplaced, its text overset whole. */
    }
    bool even = true;
    {
        litryn_quantity width;
        FRAME_TRY(litryn_publishing_column_width(input->publishing, head, &width));
        for (size_t frame = model->frames[head].next; even && frame != SIZE_MAX;
             frame = model->frames[frame].next)
        {
            litryn_quantity other;
            FRAME_TRY(litryn_publishing_column_width(input->publishing, frame, &other));
            FRAME_TRY(litryn_quantity_equal(width, other, &even));
            const litryn_quantity g = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length =
                                           model->frames[head].lengths[LITRYN_PUBLISHING_GUTTER]};
            const litryn_quantity h = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length =
                                           model->frames[frame].lengths[LITRYN_PUBLISHING_GUTTER]};
            bool gutter = true;
            FRAME_TRY(litryn_quantity_equal(g, h, &gutter));
            even = even && gutter && model->frames[frame].columns == model->frames[head].columns;
        }
    }
    const size_t columns = model->frames[head].columns;
    /* Frames all of one column take a span as their column, whatever their widths. */
    bool multiple = columns > 1;
    for (size_t frame = head; frame != SIZE_MAX && !multiple; frame = model->frames[frame].next)
    {
        multiple = model->frames[frame].columns > 1;
    }
    f->spans_framed = true;
    f->spans_uneven = multiple && !even;
    if (columns >= 2) /* A one-column frame's span is its column. */
    {
        f->flow.span_count = f->paragraphs;
        f->span_frame_columns = columns;
    }
    return LITRYN_OK;
}

/* The first paragraph that cannot span (frame_spans), refused. */
static void spans_refused(frame_composition *f)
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
        const bool marked = (input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
                            (litryn_text_layout_input(input, i)->hanging_end ||
                             (i && litryn_text_layout_input(input, i - 1)->hanging_end));
        const bool paragraph = marked ||
                               ((input->inputs_has & LITRYN_PARAGRAPH_HAS_SPLITS) &&
                                litryn_text_layout_input(input, i)->split_lanes) ||
                               litryn_frame_record_at(f, i)->setup.cap.lines;
        if (litryn_text_layout_input(input, i)->span_columns && (paragraph || f->spans_uneven))
        {
            f->refusal = paragraph ? LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH
                                   : LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS;
            /* A list's marker is generated: its item's text locates it. */
            f->split_paragraph =
                marked && litryn_text_layout_input(input, i)->hanging_end && i + 1 < f->paragraphs
                    ? i + 1
                    : i;
            return;
        }
    }
}

/* The note whose body a paragraph is (LANGUAGE §8): the \\footnote its context is inside,
 * else null. */
static const litryn_typography_context *note_body(const litryn_typography_result *t, size_t context)
{
    for (size_t at = context; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_context_at(t, at);
        if (!c || (c->parent != LITRYN_TYPOGRAPHY_NONE && c->parent >= at))
        {
            return NULL;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
        {
            return c;
        }
        at = c->parent;
    }
    return NULL;
}

/* Whether a mark's or body's contexts are one note's: an authored \\footnote's by its call, a
 * generated one's by its key (litryn_typography_context.note). */
static bool same_note(const litryn_typography_context *a, const litryn_typography_context *b)
{
    if (!a || !b)
    {
        return false;
    }
    if (a->note || b->note)
    {
        return a->note == b->note;
    }
    return litryn_authored_handle_is_valid(a->owner) &&
           litryn_authored_handle_equal(a->owner, b->owner);
}

/* Whether hanging paragraph `i` holds nothing to set: an object's line on lines of its own (a
 * margin note's, or an object's with a wrap that takes no room), whose paint stands apart. */
static bool hanging_object(const litryn_typesetting_view *shaped, size_t i)
{
    return !shaped->paragraphs[i].logical_length;
}

/* Footnotes (LANGUAGE §8; litryn_paragraph_flow.note_bodies): the bodies' paragraphs, which the
 * realization entered after the text, and each mark, paired by the \\footnote both are of, in
 * the order the marks stand. The bodies are set at the thread's narrowest column's measure, in
 * every column alike. A body with a drop cap, a break or a table (or lanes or a span, below)
 * refuses at the first mark. The gap above an area is the first body's
 * before-space; the bodies are set with none. */
static litryn_result frame_notes(frame_composition *f, const litryn_typesetting_view *shaped,
                                 litryn_layout_unit narrowest)
{
    const litryn_text_layout_frames *input = f->request->frames;
    litryn_text_itemization_view iv;
    FRAME_TRY(litryn_text_itemization_get(f->request->items, &iv));
    if (iv.paragraph_count != f->paragraphs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A story none of whose contexts is a mark's has none: its mappings are not read. */
    bool marked = false;
    const size_t contexts = litryn_typography_context_count(iv.typography);
    for (size_t i = 0; i < contexts && !marked; ++i)
    {
        const litryn_typography_context *c = litryn_typography_context_at(iv.typography, i);
        marked = c && c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    }
    if (!marked)
    {
        return LITRYN_OK;
    }
    /* The marks: generated mappings of a mark's context, one mark per \\footnote met in turn. */
    size_t marks = 0;
    const litryn_typography_context *previous = NULL;
    size_t cursor = 0;
    for (size_t m = 0; m < iv.mapping_count; ++m)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(&iv, &cursor, m);
        const litryn_typography_context *c =
            litryn_typography_context_at(iv.typography, mapping.context);
        if (mapping.owner.domain == LITRYN_FLOW_GENERATED && c &&
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK && mapping.logical_length &&
            !same_note(previous, c))
        {
            ++marks;
            previous = c;
        }
    }
    if (!marks)
    {
        return LITRYN_OK;
    }
    FRAME_TRY(litryn_frame_allocate(f, f->paragraphs, sizeof(unsigned), _Alignof(unsigned),
                                    (void **)&f->flow.note_bodies));
    f->flow.note_body_count = f->paragraphs;
    FRAME_TRY(litryn_frame_allocate(f, marks, sizeof(size_t), _Alignof(size_t),
                                    (void **)&f->flow.note_marks));
    f->flow.note_count = marks;
    size_t *at = (size_t *)f->flow.note_marks;
    unsigned *bodies = (unsigned *)f->flow.note_bodies;
    /* Each mark's context, to pair its body. */
    const litryn_typography_context **owners = NULL;
    const size_t owner_count = marks;
    FRAME_TRY(litryn_frame_allocate(f, owner_count, sizeof(*owners),
                                    _Alignof(const litryn_typography_context *), (void **)&owners));
    /* Each mark's note, by its context, and its offset: the first of its bytes. */
    size_t k = 0;
    previous = NULL;
    cursor = 0;
    for (size_t m = 0; m < iv.mapping_count && k < marks; ++m)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(&iv, &cursor, m);
        const litryn_typography_context *c =
            litryn_typography_context_at(iv.typography, mapping.context);
        if (mapping.owner.domain != LITRYN_FLOW_GENERATED || !c ||
            c->semantic != LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK || !mapping.logical_length)
        {
            continue;
        }
        if (same_note(previous, c))
        {
            continue; /* A mark of several mappings is one mark. */
        }
        previous = c;
        owners[k] = c;
        at[k++] = mapping.logical_start;
    }
    /* The bodies, notes in their marks' order. */
    size_t note = 0;
    const litryn_typography_context *open = NULL;
    bool paired = true;
    size_t first_body = f->paragraphs;
    for (size_t i = 0; i < f->paragraphs; ++i)
    {
        const litryn_typography_context *owner = note_body(iv.typography, iv.paragraphs[i].context);
        bodies[i] = 0;
        if (!owner)
        {
            paired &= first_body == f->paragraphs; /* The bodies are the last paragraphs. */
            continue;
        }
        first_body = first_body < i ? first_body : i;
        if (!same_note(open, owner))
        {
            open = owner;
            /* The next mark's note. */
            paired &= note < marks && same_note(owners[note], owner);
            ++note;
        }
        bodies[i] = (unsigned)note;
    }
    paired &= note == marks;
    litryn_deallocate(f->allocator, owners, owner_count * sizeof(*owners),
                      _Alignof(const litryn_typography_context *));
    f->storage -= owner_count * sizeof(*owners);
    /* The paragraph of the first mark, where a refusal is located. */
    f->first_mark = 0;
    while (f->first_mark + 1 < f->paragraphs &&
           shaped->paragraphs[f->first_mark + 1].logical_start <= at[0])
    {
        ++f->first_mark;
    }
    /* A body breaks to no column, frame or page, and has no table: one that does stands in,
     * the paragraph set without its break, the table's paragraphs without their table. */
    size_t broken = SIZE_MAX;
    for (size_t i = first_body; i < f->paragraphs && broken == SIZE_MAX; ++i)
    {
        if ((i < f->flow.break_count && litryn_text_layout_input(input, i)->break_before != 0) ||
            ((input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
             litryn_text_layout_input(input, i)->cell))
        {
            broken = i;
        }
    }
    if (!paired || broken != SIZE_MAX)
    {
        f->refusal = paired && (input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
                             litryn_text_layout_input(input, broken)->cell
                         ? LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE
                         : LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW;
        f->split_paragraph = paired ? broken : f->first_mark;
        f->stand_end = f->split_paragraph + (paired ? 1 : 0);
        while (paired && (input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
               litryn_text_layout_input(input, broken)->cell && f->stand_end < f->paragraphs &&
               litryn_text_layout_input(input, f->stand_end)->cell)
        {
            ++f->stand_end;
        }
        return LITRYN_OK;
    }
    f->flow.note_measure = narrowest;
    /* The bodies: no spacing, no keep; the gap above an area is the first body's before-space. */
    /* The gap: the first body paragraph's before-space that is no marker's (a marker has none). */
    size_t gap_from = first_body;
    while (gap_from + 1 < f->paragraphs && (input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
           litryn_text_layout_input(input, gap_from)->hanging_end)
    {
        ++gap_from;
    }
    f->flow.note_gap = (input->paragraph_inputs || input->input_at) && gap_from < input->input_count
                           ? litryn_text_layout_input(input, gap_from)->spacing.before
                           : 0;
    return LITRYN_OK;
}

/* The plan's footnotes from composition (litryn_publishing_flow_plan.areas): the areas, each
 * mark's line and each note's first line. */
litryn_result litryn_frame_notes_plan(frame_composition *f,
                                      const litryn_paragraph_optimizer_view *selected)
{
    const size_t count = f->flow.note_count;
    f->area_count = selected->area_count;
    FRAME_TRY(litryn_frame_allocate(f, f->area_count, sizeof(*f->areas),
                                    _Alignof(litryn_publishing_flow_area), (void **)&f->areas));
    for (size_t k = 0; k < f->area_count; ++k)
    {
        f->areas[k] = (litryn_publishing_flow_area){.column = selected->areas[k].region,
                                                    .height = selected->areas[k].height};
    }
    FRAME_TRY(litryn_frame_allocate(f, count, sizeof(size_t), _Alignof(size_t),
                                    (void **)&f->note_mark_lines));
    FRAME_TRY(litryn_frame_allocate(f, count, sizeof(size_t), _Alignof(size_t),
                                    (void **)&f->note_starts));
    /* The bodies' first paragraph, and each note's first line: its first paragraph's. */
    f->note_paragraph = f->paragraphs;
    unsigned note = 0;
    for (size_t i = 0; i < selected->paragraph_count; ++i)
    {
        const size_t pi = selected->paragraphs[i].input_paragraph;
        if (pi != i || pi >= f->flow.note_body_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const unsigned body = f->flow.note_bodies[pi];
        if (body && f->note_paragraph == f->paragraphs)
        {
            f->note_paragraph = pi;
        }
        if (body && body != note)
        {
            if (note >= count || body != note + 1 || !selected->paragraphs[i].line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->note_starts[note] = selected->paragraphs[i].first_line;
            note = body;
        }
    }
    if (note != count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each mark's line: the text line whose bytes hold it. */
    size_t line = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const size_t mark = f->flow.note_marks[k];
        while (line < f->note_starts[0] &&
               !(selected->lines[line].selected.logical_start <= mark &&
                 mark < selected->lines[line].selected.consumed_boundary))
        {
            ++line;
        }
        if (line == f->note_starts[0])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        f->note_mark_lines[k] = line;
    }
    return LITRYN_OK;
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
    size_t frame = model.stories[input->story].first_frame;
    size_t visits = 0;
    bool balanced = false;
    while (frame != SIZE_MAX)
    {
        if (frame >= model.frame_count || ++visits > model.frame_count ||
            model.frames[frame].story != input->story ||
            model.frames[frame].columns > SIZE_MAX - f->flow.region_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        f->flow.region_count += model.frames[frame].columns;
        balanced |= model.frames[frame].column_balance && model.frames[frame].columns > 1;
        frame = model.frames[frame].next;
    }
    /* Frames whose columns balance (litryn_paragraph_flow.balance): the one holding the last
     * line does. */
    if (balanced)
    {
        FRAME_TRY(litryn_frame_allocate(f, f->flow.region_count, sizeof(unsigned char),
                                        _Alignof(unsigned char), (void **)&f->flow.balance));
    }
    FRAME_TRY(litryn_frame_allocate(f, f->flow.region_count, sizeof(litryn_paragraph_region),
                                    _Alignof(litryn_paragraph_region), (void **)&f->flow.regions));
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
    for (size_t i = 0; i < items.paragraph_count && !turns; ++i)
    {
        const litryn_publishing_paragraph *d = items.paragraphs[i].paragraph_defaults;
        turns = d && (d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS)) &&
                d->hyphenate_across == 2;
    }
    if (turns)
    {
        FRAME_TRY(litryn_frame_allocate(f, f->flow.region_count, sizeof(unsigned char),
                                        _Alignof(unsigned char), (void **)&f->flow.region_starts));
    }
    /* A frame's first baseline (litryn_paragraph_flow.first_kinds): only with one written. */
    f->first_framed = SIZE_MAX;
    for (frame = model.stories[input->story].first_frame; frame != SIZE_MAX;
         frame = model.frames[frame].next)
    {
        if (model.frames[frame].first_baseline && f->first_framed == SIZE_MAX)
        {
            f->first_framed = frame;
        }
    }
    if (f->first_framed != SIZE_MAX)
    {
        FRAME_TRY(litryn_frame_allocate(f, f->flow.region_count, sizeof(*f->first_kinds),
                                        _Alignof(unsigned char), (void **)&f->first_kinds));
        FRAME_TRY(litryn_frame_allocate(f, f->flow.region_count, sizeof(*f->first_lengths),
                                        _Alignof(litryn_layout_unit), (void **)&f->first_lengths));
        f->flow.first_count = f->paragraphs;
    }
    if ((has & LITRYN_PARAGRAPH_HAS_FIRST_FLOORS) && f->flow.region_count)
    {
        f->flow.floor_count = f->paragraphs;
    }
    size_t region = 0;
    size_t previous_page = SIZE_MAX;
    litryn_layout_unit narrowest = 0; /* The thread's narrowest column, which sets lane widths. */
    for (frame = model.stories[input->story].first_frame; frame != SIZE_MAX;
         frame = model.frames[frame].next)
    {
        for (size_t i = 0; i < model.frames[frame].columns; ++i)
        {
            if (region >= f->flow.region_count || !f->flow.regions)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_publishing_column_box box;
            FRAME_TRY(litryn_publishing_column_materialize(input->publishing, frame, i, &box));
            if (f->flow.region_starts)
            {
                /* A page's first region also says the page's side, which a side break asks for
                 * (bit 2 a left page, bit 3 a right one). */
                const unsigned sided = box.side == LITRYN_PUBLISHING_SIDE_LEFT    ? 4U
                                       : box.side == LITRYN_PUBLISHING_SIDE_RIGHT ? 8U
                                                                                  : 0U;
                ((unsigned char *)f->flow.region_starts)[region] =
                    (unsigned char)((i == 0 ? 1U : 0U) |
                                    (box.page != previous_page ? 2U | sided : 0U));
            }
            previous_page = box.page;
            if (f->flow.balance)
            {
                ((unsigned char *)f->flow.balance)[region] =
                    (unsigned char)(model.frames[frame].column_balance ? (i == 0 ? 3U : 1U) : 0U);
            }
            if (f->first_kinds)
            {
                const litryn_publishing_frame *framed = &model.frames[frame];
                f->first_kinds[region] = framed->first_baseline;
                f->first_lengths[region] = 0;
                if (framed->first_baseline == LITRYN_PUBLISHING_BASELINE_LENGTH &&
                    framed->first_baseline_length.absolute.numerator)
                {
                    FRAME_TRY(litryn_layout_from_length(framed->first_baseline_length,
                                                        &f->first_lengths[region]));
                }
            }
            ((litryn_paragraph_region *)f->flow.regions)[region++] = (litryn_paragraph_region){
                .measure = box.right - box.left, .extent = box.bottom - box.top};
            narrowest =
                region == 1 || box.right - box.left < narrowest ? box.right - box.left : narrowest;
        }
    }
    /* Text wrap (LANGUAGE §5): the blocks each wrap on a column's page makes there, read from
     * the graph as pagination reads them (litryn_publishing_wraps). */
    size_t wrapped = 0;
    size_t most = 0;
    for (int pass = 0; pass < 2 && !input->wraps_ignored; ++pass)
    {
        size_t column_at = 0;
        size_t at = 0;
        for (size_t holder = model.stories[input->story].first_frame;
             holder != SIZE_MAX && holder < model.frame_count; holder = model.frames[holder].next)
        {
            for (size_t i = 0; i < model.frames[holder].columns; ++i, ++column_at)
            {
                /* Counted first, then read whole: however many wraps reach the column. */
                size_t count = 0;
                const litryn_publishing_wrap_block *blocks = f->wrap_read;
                FRAME_TRY(litryn_publishing_wraps(input->publishing, holder, i,
                                                  pass ? f->wrap_read : NULL,
                                                  pass ? f->wrap_read_count : 0, &count));
                if (pass && count > f->wrap_read_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                most = count > most ? count : most;
                for (size_t k = 0; pass && k < count; ++k, ++at)
                {
                    f->wraps[at] = (litryn_paragraph_wrap){.region = column_at,
                                                           .top = blocks[k].top,
                                                           .bottom = blocks[k].bottom,
                                                           .left = blocks[k].left,
                                                           .right = blocks[k].right,
                                                           .column = blocks[k].column};
                }
                wrapped += pass ? 0 : count;
            }
        }
        if (!pass && wrapped)
        {
            FRAME_TRY(litryn_frame_allocate(f, wrapped, sizeof(*f->wraps),
                                            _Alignof(litryn_paragraph_wrap), (void **)&f->wraps));
            f->flow.wraps = f->wraps;
            f->flow.wrap_count = wrapped;
            if (most > SIZE_MAX / sizeof(*f->wrap_read))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            FRAME_TRY(litryn_allocate(f->allocator, most * sizeof(*f->wrap_read),
                                      _Alignof(litryn_publishing_wrap_block),
                                      (void **)&f->wrap_read));
            f->wrap_read_count = most;
        }
        if (!wrapped)
        {
            break;
        }
    }
    /* Shaped frames (LANGUAGE §5): each column of one asks its outline's room, read from the
     * graph as pagination reads it (litryn_publishing_frame_outline, litryn_publishing_room). */
    bool outlined = false;
    {
        size_t column_at = 0;
        for (size_t holder = model.stories[input->story].first_frame;
             holder != SIZE_MAX && holder < model.frame_count; holder = model.frames[holder].next)
        {
            if (!model.frames[holder].shaped)
            {
                column_at += model.frames[holder].columns;
                continue;
            }
            outlined = true;
            FRAME_TRY(rooms_open(f));
            if (model.frames[holder].along)
            {
                /* A path frame: one region of one line at its reach,
                 * searched as a shaped one; its identity holds that it is one. */
                litryn_publishing_column_box box;
                FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, 0, &box));
                if (column_at >= f->flow.region_count || model.frames[holder].columns != 1)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                f->rooms[column_at] = (struct room_region){
                    .left = box.left, .top = box.top, .right = box.right, .along = true};
                f->along[column_at] = true;
                f->shaped[column_at] = (UINT64_C(0x616c6f6e67) * UINT64_C(1099511628211)) ^
                                       (litryn_u64)(box.right - box.left);
                ++column_at;
                continue;
            }
            const size_t first = f->outline_rings.length;
            litryn_layout_unit inset = 0;
            FRAME_TRY(litryn_publishing_frame_outline(input->publishing, holder, &f->outline_rings,
                                                      &inset));
            const size_t count = f->outline_rings.length - first;
            for (size_t i = 0; i < model.frames[holder].columns; ++i, ++column_at)
            {
                litryn_publishing_column_box box;
                FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, i, &box));
                if (column_at >= f->flow.region_count || !count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                f->rooms[column_at] = (struct room_region){.first = first,
                                                           .count = count,
                                                           .inset = inset,
                                                           .left = box.left,
                                                           .top = box.top,
                                                           .right = box.right};
                /* Its identity: the rings in the column's coordinates and the inset (FNV-1a). */
                litryn_u64 h = UINT64_C(14695981039346656037);
                const litryn_path_segment *s =
                    (const litryn_path_segment *)f->outline_rings.data + first;
                for (size_t k = 0; k <= count; ++k)
                {
                    const litryn_u64 words[3] = {k < count ? (litryn_u64)s[k].verb
                                                           : (litryn_u64)inset,
                                                 k < count ? (litryn_u64)(s[k].x[0] - box.left) : 0,
                                                 k < count ? (litryn_u64)(s[k].y[0] - box.top) : 0};
                    for (size_t w = 0; w < 3; ++w)
                    {
                        h = (h ^ words[w]) * UINT64_C(1099511628211);
                    }
                }
                f->shaped[column_at] = h ? h : 1;
            }
        }
    }
    /* Outline wraps: a column one reaches asks its room too, the column
     * or its shape's stretches less each outline across a line's band, read from the graph as
     * pagination reads it; its identity folds in each outline's rings in the column's
     * coordinates, its gap and its side. Columns no outline reaches keep their route. */
    if (!input->wraps_ignored)
    {
        size_t column_at = 0;
        for (size_t holder = model.stories[input->story].first_frame;
             holder != SIZE_MAX && holder < model.frame_count; holder = model.frames[holder].next)
        {
            for (size_t i = 0; i < model.frames[holder].columns; ++i, ++column_at)
            {
                if (!f->wrap_outlines.element_size)
                {
                    FRAME_TRY(litryn_vector_init(&f->wrap_outlines, f->allocator,
                                                 sizeof(litryn_publishing_wrap_outline),
                                                 _Alignof(litryn_publishing_wrap_outline)));
                }
                if (!f->outline_rings.element_size)
                {
                    FRAME_TRY(litryn_vector_init(&f->outline_rings, f->allocator,
                                                 sizeof(litryn_path_segment),
                                                 _Alignof(litryn_path_segment)));
                }
                const size_t first = f->wrap_outlines.length;
                FRAME_TRY(litryn_publishing_wrap_outlines(input->publishing, holder, i,
                                                          &f->outline_rings, &f->wrap_outlines));
                const size_t count = f->wrap_outlines.length - first;
                if (!count)
                {
                    continue;
                }
                if (column_at >= f->flow.region_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                outlined = true;
                FRAME_TRY(rooms_open(f));
                litryn_publishing_column_box box;
                FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, i, &box));
                struct room_region *room = &f->rooms[column_at];
                room->left = box.left;
                room->top = box.top;
                room->right = box.right;
                room->wrap_first = first;
                room->wrap_count = count;
                litryn_u64 h =
                    f->shaped[column_at] ? f->shaped[column_at] : UINT64_C(14695981039346656037);
                const litryn_publishing_wrap_outline *o =
                    (const litryn_publishing_wrap_outline *)f->wrap_outlines.data + first;
                const litryn_path_segment *s = (const litryn_path_segment *)f->outline_rings.data;
                for (size_t k = 0; k < count; ++k)
                {
                    const litryn_u64 head[6] = {o[k].keep,
                                                (litryn_u64)o[k].gap[0],
                                                (litryn_u64)o[k].gap[1],
                                                (litryn_u64)o[k].gap[2],
                                                (litryn_u64)o[k].gap[3],
                                                o[k].count};
                    for (size_t w = 0; w < 6; ++w)
                    {
                        h = (h ^ head[w]) * UINT64_C(1099511628211);
                    }
                    for (size_t j = o[k].first; j < o[k].first + o[k].count; ++j)
                    {
                        const litryn_u64 words[3] = {(litryn_u64)s[j].verb,
                                                     (litryn_u64)(s[j].x[0] - box.left),
                                                     (litryn_u64)(s[j].y[0] - box.top)};
                        for (size_t w = 0; w < 3; ++w)
                        {
                            h = (h ^ words[w]) * UINT64_C(1099511628211);
                        }
                    }
                }
                f->shaped[column_at] = h ? h : 1;
            }
        }
    }
    if (f->first_kinds)
    {
        f->flow.first_kinds = f->first_kinds;
        f->flow.first_lengths = f->first_lengths;
    }
    if (f->flow.region_count)
    {
        /* Footnotes are set at the thread's narrowest column's measure in every column. */
        FRAME_TRY(frame_notes(f, &shaped, narrowest));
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
        FRAME_TRY(frame_lanes(f, &model));
    }
    if (spanning)
    {
        FRAME_TRY(frame_spans(f, &model));
    }
    FRAME_TRY(litryn_paragraph_set_build(f, shape, &shaped, &items, narrowest, last, work));
    const litryn_driver_sequence *rows = f->set.rows.sequence;
    const litryn_u64 flags = litryn_driver_sequence_flags(rows);
    f->caps = (flags & SETUP_CAP) != 0;
    f->flow.cap_count = f->caps ? f->paragraphs : 0;
    f->flow.keep_count = (has & LITRYN_PARAGRAPH_HAS_KEEPS) || f->caps ? f->paragraphs : 0;
    f->flow.first_line_count = flags & SETUP_FIRST ? f->paragraphs : 0;
    if (f->caps && f->flow.identity_words && f->flow.identity_words < 7)
    {
        f->flow.identity_words = 7;
    }
    const size_t anchored = flags & SETUP_ANCHOR
                                ? litryn_driver_sequence_find_flagged(rows, 0, SETUP_ANCHOR)
                                : SIZE_MAX;
    f->flow.anchor_count = anchored == SIZE_MAX ? 0 : f->paragraphs;
    if (wrapped || outlined)
    {
        /* Beside a wrap or in a shaped frame, plain paragraphs and footnotes only: the first one
         * with what it does not take yet is refused at its start. */
        size_t refused = SIZE_MAX;
        litryn_text_layout_refusal cause = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW;
        const size_t i = litryn_driver_sequence_find_flagged(rows, 0, SETUP_WRAP);
        if (i < f->paragraphs)
        {
            /* A note's body is set in its areas, which take no wrap: its label hangs. A margin
             * note's line, or an object's with a wrap, hangs with nothing set in it. */
            const bool body =
                (f->flow.note_count && f->flow.note_bodies[i]) || hanging_object(&shaped, i);
            const bool first_line =
                shaped.paragraphs[i].first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE;
            if (((input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
                 litryn_text_layout_input(input, i)->cell) ||
                ((input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
                 litryn_text_layout_input(input, i)->hanging_end && !body) ||
                ((input->inputs_has & LITRYN_PARAGRAPH_HAS_SPLITS) &&
                 litryn_text_layout_input(input, i)->split_lanes) ||
                ((input->inputs_has & LITRYN_PARAGRAPH_HAS_SPANS) &&
                 litryn_text_layout_input(input, i)->span_columns) ||
                ((input->inputs_has & LITRYN_PARAGRAPH_HAS_GRID) &&
                 litryn_text_layout_input(input, i)->grid_align && gridded) ||
                first_line || litryn_frame_record_at(f, i)->setup.cap.lines)
            {
                /* A list's marker is generated: its item's text locates it. */
                refused = (input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
                                  litryn_text_layout_input(input, i)->hanging_end &&
                                  i + 1 < f->paragraphs
                              ? i + 1
                              : i;
                /* Beside a wrap only, each its own; a table, lanes, a span or the grid
                 * first, and anything in a shaped frame, stay 3122. */
                if (!outlined &&
                    !((input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
                      litryn_text_layout_input(input, i)->cell) &&
                    !((input->inputs_has & LITRYN_PARAGRAPH_HAS_SPLITS) &&
                      litryn_text_layout_input(input, i)->split_lanes) &&
                    !((input->inputs_has & LITRYN_PARAGRAPH_HAS_SPANS) &&
                      litryn_text_layout_input(input, i)->span_columns) &&
                    !((input->inputs_has & LITRYN_PARAGRAPH_HAS_GRID) &&
                      litryn_text_layout_input(input, i)->grid_align && gridded))
                {
                    cause = (input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
                                    litryn_text_layout_input(input, i)->hanging_end && !body
                                ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST
                            : first_line ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE
                                         : LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP;
                }
            }
        }
        if (refused == SIZE_MAX && (balanced || f->caps))
        {
            refused = 0;
            cause = outlined   ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW
                    : balanced ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE
                               : LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP;
        }
        if (refused != SIZE_MAX)
        {
            f->refusal = cause;
            f->split_paragraph = refused;
            return LITRYN_OK;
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
        spans_refused(f);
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
     * footnote's mark, whose line places its note, spanning a frame's columns, or in text with an
     * object at a column's top or bottom, whose move takes a column's lines in order. A cell turned
     * at all holds no list: its hanging marker, which shares its item's first line's place, is not
     * placed in turned text (located at its item: the marker is generated). */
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
                      anchored != SIZE_MAX;
        const size_t start = shaped.paragraphs[i].logical_start;
        const size_t end = start + shaped.paragraphs[i].logical_length;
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
