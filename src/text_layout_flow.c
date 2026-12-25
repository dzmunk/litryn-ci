#include "text_layout_internal.h"

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Footnote areas follow thread columns. A virtual suffix follows both. */
static size_t column_of(const litryn_frame_selection *s, size_t region, size_t area)
{
    return !s->notes            ? region
           : area               ? s->thread + area - 1
           : region < s->thread ? region
                                : s->thread + s->areas;
}

/* Whether line `i` is a list's marker, which stands with the line after it. */
static bool marker_at(const litryn_frame_selection *s, size_t i)
{
    (void)litryn_paragraph_flow_read(s->lines, i);
    return litryn_frame_record_at(s->frames, s->lines->paragraph)->hanging_end != 0;
}

/* Positions include the area's gap exactly once. */
static litryn_publishing_flow_position position_at(const void *user, size_t i)
{
    const litryn_frame_selection *s = user;
    const size_t from = i;
    while (s->frames && marker_at(s, i) && i + 1 < s->line_count)
    {
        ++i;
    }
    const litryn_paragraph_flow_line line = litryn_paragraph_flow_read(s->lines, i);
    return (litryn_publishing_flow_position){.column = column_of(s, line.region, line.area),
                                             .block_start =
                                                 line.block_start + (line.area ? s->note_gap : 0),
                                             .lane = line.lane,
                                             .marks = i - from};
}

static litryn_publishing_flow_note note_at(const void *user, size_t note)
{
    const litryn_frame_selection *s = user;
    const litryn_paragraph_note_lines n =
        litryn_paragraph_note_read(s->lines->result, note, s->marks[note]);
    return (litryn_publishing_flow_note){.mark_line = n.mark, .first_line = n.first_line};
}

static litryn_publishing_flow_carry carried_at(const void *user, size_t paragraph, size_t limit)
{
    const litryn_frame_selection *s = user;
    litryn_optimizer_cursor from;
    litryn_optimizer_cursor to;
    const size_t end = litryn_paragraph_held_read(s->lines, paragraph, limit, &from, &to);
    return (litryn_publishing_flow_carry){
        .end = end, .column = column_of(s, from.region, 0), .from = from.used, .to = to.used};
}

static litryn_publishing_flow_block block_at(const void *user, size_t i)
{
    const litryn_paragraph_wrap *w = &((const litryn_frame_selection *)user)->wraps[i];
    return (litryn_publishing_flow_block){.column = w->region,
                                          .block = {.top = w->top,
                                                    .bottom = w->bottom,
                                                    .left = w->left,
                                                    .right = w->right,
                                                    .column = w->column}};
}

static size_t start_region_at(const void *user, size_t i)
{
    const litryn_frame_selection *s = user;
    return litryn_paragraph_selection_read(s->lines, i)->start_region_floor;
}

litryn_result litryn_layout_flow_plan(frame_composition *frames,
                                      const litryn_text_layout_request *q,
                                      const litryn_paragraph_optimizer_view *selected,
                                      litryn_paragraph_line_reader *lines,
                                      litryn_frame_selection *selection,
                                      litryn_publishing_flow_plan *plan)
{
    *lines = (litryn_paragraph_line_reader){.result = selected->result};
    *selection = (litryn_frame_selection){
        .lines = lines,
        .thread = selected->bands ? selected->region_count : frames->flow.region_count,
        .areas = selected->area_count,
        .note_gap = frames->flow.note_gap,
        .notes = frames->flow.note_count != 0,
        .marks = frames->flow.note_marks,
        .line_count = selected->line_count,
        /* Only an indented paragraph has a marker. */
        .frames = frames->set.rows.sequence && (frames->record_has & LITRYN_PARAGRAPH_HAS_INDENTS)
                      ? frames
                      : NULL};
    if (frames->flow.note_count)
    {
        TRY(litryn_frame_notes_plan(frames, selected));
    }
    /* Beside a wrap, a note area takes none: where a wrap reaches below the top of its column's
     * area, the gap included, the notes stand as if it did not, recorded at the text of the
     * area's first note line (a label is generated). The composer's blocks hold those of the
     * text's own objects too. */
    const litryn_paragraph_wrap *wraps =
        frames->composed.objects ? selected->wraps : frames->flow.wraps;
    const size_t wrap_count =
        frames->composed.objects ? selected->wrap_count : frames->flow.wrap_count;
    selection->wraps = wraps;
    for (size_t k = 0; q->stand_ins && k < selected->area_count && (wrap_count || frames->rooms);
         ++k)
    {
        litryn_note_area_place area;
        const size_t region =
            litryn_note_area_nth(selected->areas, k, &area) ? area.region : SIZE_MAX;
        if (region >= frames->flow.region_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_layout_unit extent =
            litryn_paragraph_flow_region(&frames->flow, region).extent;
        const litryn_layout_unit top = extent - area.fill.height - frames->flow.note_gap;
        bool reached = false;
        for (size_t w = 0; w < wrap_count; ++w)
        {
            const litryn_paragraph_wrap *block = &wraps[w];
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
            const size_t line = litryn_paragraph_area_text(lines, &area);
            if (line >= selected->line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_text_layout_stand_in stood = {
                LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES,
                litryn_paragraph_position_read(lines, line).logical_start};
            TRY(litryn_vector_append(q->stand_ins, &stood, 1));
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
        .plain =
            !frames->flow.cell_count && !frames->flow.split_count && !frames->flow.anchor_count,
        .carried_at = carried_at,
        .block_at = block_at,
        .block_count = wrap_count,
        .record_at = frames->set.rows.sequence ? litryn_frame_record_at : NULL,
        .record_user = frames,
        /* Spans with the regions composition made. */
        .record_has = frames->regions ? frames->record_has
                                      : frames->record_has & ~(unsigned)LITRYN_PARAGRAPH_HAS_SPANS,
        .start_region_at = frames->flow.keep_count ? start_region_at : NULL,
        .start_region_user = selection,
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
        .note_at = note_at,
        .note_user = selection,
        .note_count = frames->flow.note_count,
        .note_paragraph = frames->note_paragraph};
    return LITRYN_OK;
}
