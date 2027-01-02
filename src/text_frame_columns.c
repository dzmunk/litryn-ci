/* The graph's frame ranges, expressed in the optimizer's column order. */
#include "text_layout_internal.h"

#define FRAME_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Count, then fill exactly the same samples. Written threads follow next.
 * A generated range advances by one frame per page and repeats by side. */
static litryn_result columns(frame_composition *f, const litryn_publishing_view *model, bool fill,
                             size_t *range_count)
{
    const litryn_text_layout_frames *input = f->request->frames;
    const litryn_publishing_story_view story =
        litryn_publishing_story_at(model->order, input->story);
    size_t boundary = 0;
    size_t logical = 0;
    size_t region = 0;
    size_t previous_page = SIZE_MAX;
    size_t runs = 0;
    f->runs_back = false;
    for (size_t at = story.first_frame; at != SIZE_MAX;)
    {
        if (at >= model->frame_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_publishing_frame_view head_position =
            litryn_publishing_frame_at(model->order, at);
        const litryn_publishing_frame *head = head_position.definition;
        litryn_publishing_geometry_range range = {.count = 1, .period = 1};
        if (head->generated)
        {
            range = litryn_publishing_geometry_at(
                input->publishing, LITRYN_PUBLISHING_BODY_GEOMETRY, head_position.page, &boundary);
        }
        if (!range.period || range.period > range.count || range.count > model->frame_count - at ||
            !head->columns || range.count > (f->flow.region_count - logical) / head->columns)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t period = (size_t)range.period * head->columns;
        if (fill && f->flow.region_map.count)
        {
            if (runs >= f->flow.region_map.count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ((litryn_paragraph_region_range *)f->flow.region_map.ranges)[runs] =
                (litryn_paragraph_region_range){
                    .start = logical, .first = region, .period = period};
        }
        if (fill && f->runs)
        {
            if (runs >= f->run_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->runs[runs] = (struct frame_run){.region = logical,
                                               .frame = at,
                                               .page = head_position.page,
                                               .count = range.count,
                                               .columns = head->columns};
            f->runs_back |= runs && head_position.page < previous_page;
        }
        ++runs;
        logical += (size_t)range.count * head->columns;
        if (!fill)
        {
            region += period;
        }
        for (size_t frame = at; fill && frame < at + range.period; ++frame)
        {
            for (size_t i = 0;
                 i < litryn_publishing_frame_at(model->order, frame).definition->columns; ++i)
            {
                if (region >= f->region_samples || !f->flow.regions)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                litryn_publishing_column_box box;
                FRAME_TRY(litryn_publishing_column_materialize(input->publishing, frame, i, &box));
                if (input->without & LITRYN_TEXT_LAYOUT_NO_SHAPES)
                {
                    litryn_publishing_column_straighten(input->publishing, &box);
                }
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
                        (unsigned char)(litryn_publishing_frame_at(model->order, frame)
                                                .definition->column_balance
                                            ? (i == 0 ? 3U : 1U)
                                            : 0U);
                }
                if (f->first_kinds)
                {
                    const litryn_publishing_frame *framed =
                        litryn_publishing_frame_at(model->order, frame).definition;
                    f->first_kinds[region] = framed->first_baseline;
                    f->first_lengths[region] = 0;
                    if (framed->first_baseline == LITRYN_PUBLISHING_BASELINE_LENGTH &&
                        framed->first_baseline_length.absolute.numerator)
                    {
                        FRAME_TRY(litryn_layout_from_length(framed->first_baseline_length,
                                                            &f->first_lengths[region]));
                    }
                }
                const litryn_layout_unit height = box.bottom - box.top;
                ((litryn_paragraph_region *)f->flow.regions)[region++] = (litryn_paragraph_region){
                    .measure = box.right - box.left,
                    .extent = (input->inputs_has & LITRYN_PARAGRAPH_HAS_ANCHORS)
                                  ? litryn_publishing_edge_capacity(head, height)
                                  : height};
            }
        }
        const litryn_publishing_frame_view last =
            litryn_publishing_frame_at(model->order, at + range.count - 1);
        previous_page = last.page;
        at = last.next;
    }
    if (logical != f->flow.region_count ||
        (fill && (region != f->region_samples || runs != *range_count)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *range_count = runs;
    f->region_samples = region;
    return LITRYN_OK;
}

litryn_result litryn_frame_columns(frame_composition *f, const litryn_publishing_view *model,
                                   bool turns, bool objects)
{
    const litryn_publishing_thread_columns *thread =
        litryn_publishing_story_at(model->order, f->request->frames->story).columns;
    size_t ranges = 0;
    FRAME_TRY(columns(f, model, false, &ranges));
    if (objects)
    {
        FRAME_TRY(litryn_frame_allocate(f, ranges, sizeof(*f->runs), _Alignof(struct frame_run),
                                        (void **)&f->runs));
        f->run_count = ranges;
    }
    if (f->region_samples < f->flow.region_count)
    {
        FRAME_TRY(litryn_frame_allocate(f, ranges, sizeof(litryn_paragraph_region_range),
                                        _Alignof(litryn_paragraph_region_range),
                                        (void **)&f->flow.region_map.ranges));
        f->flow.region_map.count = ranges;
    }
    /* Frames whose columns balance (litryn_paragraph_flow.balance): the one holding the last
     * line does. */
    if (thread->balanced)
    {
        FRAME_TRY(litryn_frame_allocate(f, f->region_samples, sizeof(unsigned char),
                                        _Alignof(unsigned char), (void **)&f->flow.balance));
    }
    FRAME_TRY(litryn_frame_allocate(f, f->region_samples, sizeof(litryn_paragraph_region),
                                    _Alignof(litryn_paragraph_region), (void **)&f->flow.regions));
    if (turns)
    {
        FRAME_TRY(litryn_frame_allocate(f, f->region_samples, sizeof(unsigned char),
                                        _Alignof(unsigned char), (void **)&f->flow.region_starts));
    }
    /* A frame's first baseline (litryn_paragraph_flow.first_kinds): only with one written. */
    f->first_framed = f->request->frames->without & LITRYN_TEXT_LAYOUT_NO_BASELINES
                          ? SIZE_MAX
                          : thread->first_baseline;
    if (f->first_framed != SIZE_MAX)
    {
        FRAME_TRY(litryn_frame_allocate(f, f->region_samples, sizeof(*f->first_kinds),
                                        _Alignof(unsigned char), (void **)&f->first_kinds));
        FRAME_TRY(litryn_frame_allocate(f, f->region_samples, sizeof(*f->first_lengths),
                                        _Alignof(litryn_layout_unit), (void **)&f->first_lengths));
        f->flow.first_count = f->paragraphs;
    }
    return columns(f, model, true, &ranges);
}
