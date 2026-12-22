#include "text_layout_internal.h"

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Footnote areas follow thread columns. A virtual suffix follows both.
 * Positions include the area's gap exactly once. */
static litryn_publishing_flow_position position_at(const void *user, size_t i)
{
    const litryn_frame_selection *s = user;
    const litryn_paragraph_flow_line flow = litryn_paragraph_optimizer_line_at(s->result, i).flow;
    const litryn_paragraph_flow_line *line = &flow;
    size_t column = line->region;
    if (s->notes)
    {
        if (line->area)
        {
            column = s->thread + line->area - 1;
        }
        else if (line->region >= s->thread)
        {
            column = s->thread + s->areas;
        }
    }
    return (litryn_publishing_flow_position){.column = column,
                                             .block_start =
                                                 line->block_start + (line->area ? s->note_gap : 0),
                                             .lane = line->lane};
}

static size_t start_region_at(const void *user, size_t i)
{
    return litryn_paragraph_optimizer_paragraph_at(user, i).start_region_floor;
}

litryn_result litryn_layout_flow_plan(frame_composition *frames,
                                      const litryn_text_layout_request *q,
                                      const litryn_paragraph_optimizer_view *selected,
                                      litryn_text_layout_report *report,
                                      litryn_frame_selection *selection,
                                      litryn_publishing_flow_plan *plan)
{
    *selection = (litryn_frame_selection){.result = selected->result,
                                          .thread = selected->bands ? selected->region_count
                                                                    : frames->flow.region_count,
                                          .areas = selected->area_count,
                                          .note_gap = frames->flow.note_gap,
                                          .notes = frames->flow.note_count != 0};
    if (frames->flow.note_count)
    {
        TRY(litryn_frame_notes_plan(frames, selected));
    }
    /* Beside a wrap, a note area takes none: a wrap reaching below the
     * top of its column's area, the gap included, refuses the notes there, at the text of the
     * area's first note line (a label is generated). */
    for (size_t k = 0; k < selected->area_count && (frames->flow.wrap_count || frames->rooms); ++k)
    {
        const size_t region = selected->areas[k].region;
        if (region >= frames->flow.region_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_layout_unit extent =
            litryn_paragraph_flow_region(&frames->flow, region).extent;
        const litryn_layout_unit top = extent - selected->areas[k].height - frames->flow.note_gap;
        bool reached = false;
        for (size_t w = 0; w < frames->flow.wrap_count; ++w)
        {
            const litryn_paragraph_wrap *block = &frames->flow.wraps[w];
            reached |= block->region == region && block->bottom > top && block->top < extent;
        }
        if (!reached && frames->rooms && frames->rooms[region].wrap_count)
        {
            litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES];
            size_t rooms = 0;
            TRY(litryn_frame_room(frames, region, top, extent - top, room, &rooms));
            reached = rooms != 1 || room[0] != 0 ||
                      room[1] != litryn_paragraph_flow_region(&frames->flow, region).measure;
        }
        if (reached)
        {
            size_t at = SIZE_MAX;
            for (size_t i = 0; i < selected->line_count && at == SIZE_MAX; ++i)
            {
                const litryn_paragraph_optimizer_line chosen =
                    litryn_paragraph_optimizer_line_at(selected->result, i);
                const litryn_paragraph_flow_line *line = &chosen.flow;
                if (line->area == k + 1 && line->above + line->below > 0)
                {
                    at = chosen.selected.logical_start;
                }
            }
            report->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES;
            report->logical_start = at == SIZE_MAX ? 0 : at;
            return LITRYN_OK;
        }
    }
    if (q->placements)
    {
        litryn_paragraph_line_reader choices = {.result = selected->result};
        TRY(litryn_vector_reserve(q->placements, selected->paragraph_count));
        for (size_t i = 0; i < selected->paragraph_count; ++i)
        {
            const litryn_paragraph_selection *choice = litryn_paragraph_selection_read(&choices, i);
            const litryn_text_layout_placement placement = {.floor = choice->start_region_floor,
                                                            .cause = choice->floor_cause,
                                                            .reason =
                                                                (unsigned)choice->floor_reason};
            TRY(litryn_vector_append(q->placements, &placement, 1));
        }
    }
    if (frames->flow.keep_count && selected->paragraph_count != frames->paragraphs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* With spans, the regions composition made, each band's frame by its graph index. */
    if (selected->bands)
    {
        frames->region_total = selected->region_count;
        TRY(litryn_frame_allocate(frames, frames->region_total, sizeof(*frames->regions),
                                  _Alignof(litryn_publishing_flow_region),
                                  (void **)&frames->regions));
        litryn_publishing_view model;
        TRY(litryn_publishing_get(q->frames->publishing, &model));
        size_t frame = model.stories[q->frames->story].first_frame;
        size_t ordinal = 0;
        for (size_t i = 0; i < selected->region_count; ++i)
        {
            const litryn_paragraph_band *band = &selected->bands[i];
            while (frame != SIZE_MAX && ordinal < band->frame)
            {
                frame = litryn_publishing_frame_at(model.order, frame).next;
                ++ordinal;
            }
            if (frame == SIZE_MAX || ordinal != band->frame)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            frames->regions[i] = (litryn_publishing_flow_region){
                .frame = frame,
                .first_column = band->first_column,
                .columns = band->columns,
                .from_right = band->columns > 1 && band->first_column > 0,
                .measure = selected->regions[i].measure,
                .top = band->top,
                .extent = selected->regions[i].extent};
        }
    }
    *plan = (litryn_publishing_flow_plan){
        .position_at = position_at,
        .position_user = selection,
        .line_count = selected->line_count,
        .record_at = frames->set.rows.sequence ? litryn_frame_record_at : NULL,
        .record_user = frames,
        /* Spans with the regions composition made. */
        .record_has = frames->regions ? frames->record_has
                                      : frames->record_has & ~(unsigned)LITRYN_PARAGRAPH_HAS_SPANS,
        .start_region_at = frames->flow.keep_count ? start_region_at : NULL,
        .start_region_user = selected->result,
        .start_region_count = frames->flow.keep_count ? frames->paragraphs : 0,
        .opens_page = q->frames->opens_page,
        .balance = {.first_column = selected->balance.first_region,
                    .column_count = selected->balance.region_count,
                    .extent = selected->balance.extent},
        .regions = frames->regions,
        .region_count = frames->regions ? frames->region_total : 0,
        .grid_tolerance = frames->flow.grid_tolerance,

        .areas = frames->areas,
        .area_count = frames->area_count,
        .note_gap = frames->flow.note_gap,
        .note_mark_lines = frames->note_mark_lines,
        .note_starts = frames->note_starts,
        .note_count = frames->note_mark_lines ? frames->flow.note_count : 0,
        .note_paragraph = frames->note_paragraph};
    return LITRYN_OK;
}
