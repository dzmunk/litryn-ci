#include "text_layout_internal.h"

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Footnote areas follow the thread's columns, and what no column holds both. */
static size_t column_of(const litryn_frame_selection *s, const litryn_paragraph_flow_line *line)
{
    if (!line->area)
    {
        return line->region < s->thread ? line->region : s->thread + s->area_count;
    }
    /* The areas ascend by column. */
    size_t low = 0;
    size_t high = s->area_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (s->areas[middle].column < line->region)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return s->thread + low;
}

/* The lines of the paragraph the reader is at that stand where its line `i` does, in its region or
 * area, `line` its place there. */
static const litryn_frame_lines *lane_part(const litryn_frame_selection *s, size_t i,
                                           const litryn_paragraph_flow_line *line)
{
    litryn_frame_lines *part = s->lines;
    if (i >= part->first && i < part->end)
    {
        return part;
    }
    const litryn_paragraph_selection p =
        *litryn_paragraph_selection_read(&part->reader, part->reader.paragraph);
    part->first = i;
    part->end = i + 1;
    part->top = line->block_start;
    part->bottom = line->block_start + line->above + line->below;
    for (size_t k = i; k-- > p.first_line; part->first = k)
    {
        const litryn_paragraph_flow_line other = litryn_paragraph_flow_read(&part->reader, k);
        if (other.region != line->region || other.area != line->area)
        {
            break;
        }
        const litryn_layout_unit bottom = other.block_start + other.above + other.below;
        part->top = other.block_start;
        part->bottom = bottom > part->bottom ? bottom : part->bottom;
    }
    for (size_t k = i + 1; k < p.first_line + p.line_count; part->end = ++k)
    {
        const litryn_paragraph_flow_line other = litryn_paragraph_flow_read(&part->reader, k);
        if (other.region != line->region || other.area != line->area)
        {
            break;
        }
        const litryn_layout_unit bottom = other.block_start + other.above + other.below;
        part->bottom = bottom > part->bottom ? bottom : part->bottom;
    }
    return part;
}

/* A split paragraph's line in its lane (litryn_publishing_flow_split). */
static void in_lane(const litryn_frame_selection *s, size_t i,
                    const litryn_paragraph_flow_line *line, const litryn_paragraph_record *record,
                    litryn_publishing_flow_position *out)
{
    const litryn_paragraph_flow *f = &s->frames->flow;
    const litryn_publishing_flow_split split = {.lanes = record->setup.split_lanes,
                                                .from_right = record->split_from_right,
                                                .gutter = record->split_gutter,
                                                .left = record->split_left,
                                                .width = record->split_width};
    const litryn_layout_unit width = litryn_publishing_lane_width(s->frames->narrowest, split);
    const litryn_layout_unit area = split.width  ? split.width
                                    : line->area ? f->note_measure
                                    : s->regions
                                        ? s->regions[line->region].measure
                                        : litryn_paragraph_flow_region(f, line->region).measure;
    const litryn_layout_unit step = (litryn_layout_unit)line->lane * (width + split.gutter);
    const litryn_frame_lines *part = lane_part(s, i, line);
    const litryn_layout_unit gap = line->area ? s->note_gap : 0;
    out->lane = true;
    out->left = split.left + (split.from_right ? area - width - step : step);
    out->right = out->left + width;
    out->top = part->top + gap;
    out->bottom = part->bottom + gap;
}

/* An area's lines stand below its gap. */
static litryn_publishing_flow_position position_at(const void *user, size_t i)
{
    const litryn_frame_selection *s = user;
    litryn_paragraph_line_reader *reader = &s->lines->reader;
    litryn_paragraph_flow_line line = litryn_paragraph_flow_read(reader, i);
    const litryn_paragraph_record *record =
        s->frames ? litryn_frame_record_at(s->frames, reader->paragraph) : NULL;
    /* A list's marker stands with its item's first line of text, past the markers of a list the
     * item opens with and past objects at their column's edge or in its margin. */
    size_t marks = 0;
    while (record && (record->hanging_end || (marks && record->anchor)) &&
           i + marks + 1 < s->line_count)
    {
        line = litryn_paragraph_flow_read(reader, i + ++marks);
        record = litryn_frame_record_at(s->frames, reader->paragraph);
    }
    litryn_publishing_flow_position at = {.column = column_of(s, &line),
                                          .block_start =
                                              line.block_start + (line.area ? s->note_gap : 0),
                                          .marks = marks};
    if (!marks && at.column < s->thread + s->area_count)
    {
        at.left = line.left;
        at.right = line.right;
        if (record && record->setup.split_lanes)
        {
            in_lane(s, i, &line, record, &at);
        }
    }
    return at;
}

/* What a line has below it of its paragraph's drop cap, the last of one shorter than that. */
static litryn_layout_unit cap_rest(const litryn_frame_selection *s, size_t line)
{
    litryn_paragraph_line_reader *reader = &s->lines->reader;
    const size_t paragraph = reader->paragraph;
    const litryn_paragraph_selection *p = litryn_paragraph_selection_read(reader, paragraph);
    litryn_layout_unit rest = 0;
    if (line + 1 == p->first_line + p->line_count)
    {
        /* Composition set the lines by it: no overflow. */
        (void)litryn_paragraph_cap_rest(litryn_paragraph_flow_cap_at(s->flow, paragraph),
                                        p->line_count, &rest);
    }
    return rest;
}

static litryn_layout_unit ends_at(const void *user, size_t line)
{
    const litryn_frame_selection *s = user;
    litryn_paragraph_line_reader *reader = &s->lines->reader;
    const litryn_paragraph_flow_line placed = litryn_paragraph_flow_read(reader, line);
    size_t paragraph = reader->paragraph;
    if (!litryn_paragraph_flow_cell(s->flow, paragraph))
    {
        const litryn_layout_unit rest = cap_rest(s, line);
        return rest ? placed.block_start + placed.above + placed.below + rest : 0;
    }
    while (!(litryn_paragraph_flow_cell(s->flow, paragraph) & LITRYN_FLOW_ROW_CLOSES))
    {
        ++paragraph;
    }
    const litryn_paragraph_row_foot foot = litryn_paragraph_row_read(reader, s->flow, paragraph);
    return foot.used + foot.repeated;
}

/* An object's lines at its column's edge, with what the paragraph each ends has below it. */
static litryn_publishing_flow_edge edge_at(const void *user, size_t line)
{
    const litryn_frame_selection *s = user;
    litryn_paragraph_line_reader *reader = &s->lines->reader;
    (void)litryn_paragraph_flow_read(reader, line);
    const size_t paragraph = reader->paragraph;
    const unsigned char edge = litryn_frame_record_at(s->frames, paragraph)->anchor;
    const litryn_paragraph_selection *p = litryn_paragraph_selection_read(reader, paragraph);
    return edge && line + 1 == p->first_line + p->line_count
               ? (litryn_publishing_flow_edge){.edge = edge,
                                               .rest = cap_rest(s, line),
                                               .after =
                                                   litryn_paragraph_flow_spacing(s->flow, paragraph)
                                                       .after}
               : (litryn_publishing_flow_edge){.edge = edge};
}

/* The blocks of the wraps the text was set around that reach column `column` of its thread, its own
 * objects' among them. */
typedef struct wrap_blocks
{
    const litryn_paragraph_wrap *data;
    size_t count;
} wrap_blocks;

static wrap_blocks column_wraps(const frame_composition *frames,
                                const litryn_paragraph_optimizer_view *selected, size_t column)
{
    const bool own = frames->composed.objects != NULL;
    const litryn_paragraph_wrap *wraps = own ? selected->wraps : frames->flow.wraps;
    const size_t count = !wraps ? 0 : own ? selected->wrap_count : frames->flow.wrap_count;
    size_t first = 0;
    size_t end = count;
    while (first < end)
    {
        const size_t middle = first + (end - first) / 2;
        if (wraps[middle].region < column)
        {
            first = middle + 1;
        }
        else
        {
            end = middle;
        }
    }
    while (end < count && wraps[end].region == column)
    {
        ++end;
    }
    return (wrap_blocks){.data = wraps ? wraps + first : NULL, .count = end - first};
}

/* Whether nothing narrows column `column` from `top` to `bottom` below its top: no wrap the text
 * was set around, no shape, and no path its one line stands on. */
static litryn_result band_clear(frame_composition *frames,
                                const litryn_paragraph_optimizer_view *selected, size_t column,
                                litryn_layout_unit top, litryn_layout_unit bottom, bool *clear)
{
    const wrap_blocks wraps = column_wraps(frames, selected, column);
    *clear = true;
    for (size_t k = 0; *clear && k < wraps.count; ++k)
    {
        *clear = wraps.data[k].bottom <= top || wraps.data[k].top >= bottom;
    }
    if (*clear && frames->rooms && frames->shaped[column])
    {
        litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES];
        size_t rooms = 0;
        TRY(litryn_frame_room(frames, column, top, bottom - top, room, &rooms));
        *clear = !frames->rooms[column].along && rooms == 1 && room[0] == 0 &&
                 room[1] == litryn_paragraph_flow_region(&frames->composed, column).measure;
    }
    return LITRYN_OK;
}

/* litryn_publishing_flow_plan.clear_at. */
static litryn_result clear_at(const void *mover, size_t column, litryn_layout_unit top,
                              litryn_layout_unit height, bool *clear)
{
    const litryn_frame_alignment *m = mover;
    return band_clear(m->frames, m->selected, column, top, top + (height > 0 ? height : 1), clear);
}

/* Whether a text wrap reaches column `k` of the thread, whose box is `box`, or a shape's or a
 * wrap's outline cuts it (frame_composition.rooms). */
static litryn_result column_cut(const litryn_frame_alignment *m, size_t k,
                                const litryn_publishing_column_box *box, bool *cut)
{
    const struct room_region *rooms =
        !m->selected->bands && k < m->frames->composed.region_count ? m->frames->rooms : NULL;
    litryn_publishing_view model;
    TRY(litryn_publishing_get(m->input->publishing, &model));
    *cut = (rooms && (rooms[k].count || rooms[k].wrap_count)) ||
           column_wraps(m->frames, m->selected, k).count;
    if (!*cut && !(m->input->without & LITRYN_TEXT_LAYOUT_NO_WRAPS) && model.wrap_sources.blocks)
    {
        size_t blocks = 0;
        TRY(litryn_publishing_wraps(m->input->publishing, box->frame, box->column, NULL, 0,
                                    &blocks));
        *cut = blocks != 0;
    }
    return LITRYN_OK;
}

/* The next paragraph with a line in a column, its lines from *line on: false past the last. */
static bool column_paragraph(const litryn_frame_alignment *m,
                             const litryn_publishing_flow_column *column, size_t *line,
                             size_t *paragraph)
{
    if (*line >= column->first_line + column->line_count)
    {
        return false;
    }
    litryn_paragraph_line_reader *reader = &m->selection->lines->reader;
    (void)litryn_paragraph_flow_read(reader, *line);
    *paragraph = reader->paragraph;
    const litryn_paragraph_selection *p = litryn_paragraph_selection_read(reader, *paragraph);
    *line = p->first_line + p->line_count;
    return true;
}

/* `vertical-align` moves a frame's lines once they are set, which holds where nothing that set one
 * depends on where it stands: not where a wrap or an outline cuts one of the frame's columns, nor
 * with a line on the baseline grid, an object at a column's top or bottom or a spanning paragraph's
 * line; justified, nor with a table's, a split paragraph's or a drop cap's. */
static litryn_result may_move(const void *mover, const litryn_publishing_flow_column *columns,
                              size_t from, size_t end, bool *may)
{
    const litryn_frame_alignment *m = mover;
    const litryn_paragraph_flow *flow = &m->frames->composed;
    const bool justify = columns[from].vertical_align == LITRYN_PUBLISHING_ALIGN_JUSTIFY;
    bool fixed = false;
    for (size_t k = from; !fixed && k < end; ++k)
    {
        TRY(column_cut(m, k, &columns[k].box, &fixed));
        size_t line = columns[k].first_line;
        for (size_t p; !fixed && column_paragraph(m, &columns[k], &line, &p);)
        {
            fixed = (flow->grid_increment && litryn_paragraph_flow_grid(flow, p)) ||
                    litryn_frame_record_at(m->frames, p)->anchor ||
                    litryn_paragraph_flow_span(flow, p) ||
                    (justify &&
                     (litryn_paragraph_flow_cell(flow, p) || litryn_paragraph_flow_lanes(flow, p) ||
                      litryn_paragraph_flow_cap_at(flow, p).lines));
        }
    }
    *may = !fixed;
    return LITRYN_OK;
}

litryn_result litryn_layout_flow_moved(const litryn_frame_alignment *m,
                                       const litryn_text_layout_request *q,
                                       const litryn_publishing_flow_view *view,
                                       litryn_text_layout_report *r)
{
    if (view->barred != SIZE_MAX)
    {
        /* An object at its column's edge would move a line set beside something, or set one there
         * or past it: at the object, whose paragraph the line is in. Set again without the wraps
         * that reach the column, else, in a shaped frame or on a path, with such objects at their
         * anchor lines. */
        litryn_paragraph_line_reader *reader = &m->selection->lines->reader;
        const size_t column = litryn_paragraph_flow_read(reader, view->barred).region;
        const size_t first = litryn_paragraph_selection_read(reader, reader->paragraph)->first_line;
        const bool wrapped = column_wraps(m->frames, m->selected, column).count ||
                             (m->frames->rooms && m->frames->rooms[column].wrap_count);
        r->refusal = wrapped ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR
                             : LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW;
        r->logical_start = litryn_paragraph_position_read(reader, first).logical_start;
        return LITRYN_OK;
    }
    litryn_publishing_view model;
    TRY(litryn_publishing_get(m->input->publishing, &model));
    const bool any = view->unmoved || view->grown >= 0;
    size_t told = SIZE_MAX;
    for (size_t k = 0; any && k < view->column_count && !view->columns[k].area_of; ++k)
    {
        const litryn_publishing_flow_column *column = &view->columns[k];
        const litryn_publishing_frame *frame =
            litryn_publishing_frame_at(model.order, column->box.frame).definition;
        /* A wrap reaching an auto-size frame's measured box would stand where its provisional box
         * put nothing; an object at its column's bottom has none to stand at, measured or not. */
        bool fixed = false;
        if (frame->fit.grow)
        {
            TRY(frame->fit.grow_measured ? column_cut(m, k, &column->box, &fixed) : LITRYN_OK);
            size_t line = column->first_line;
            for (size_t p; !fixed && column_paragraph(m, column, &line, &p);)
            {
                if (litryn_frame_record_at(m->frames, p)->anchor ==
                    LITRYN_PUBLISHING_FLOW_EDGE_FOOT)
                {
                    r->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW;
                    r->logical_start =
                        litryn_typesetting_start_at(&m->frames->text, p).logical_start;
                    return LITRYN_OK;
                }
            }
        }
        const bool left_out = frame->vertical_align != LITRYN_PUBLISHING_ALIGN_TOP &&
                              column->vertical_align == LITRYN_PUBLISHING_ALIGN_TOP;
        if (fixed || (left_out && !q->stand_ins))
        {
            r->refusal = fixed ? LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW
                               : LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN;
            r->refused_frame = column->box.frame;
            return LITRYN_OK;
        }
        if (left_out && column->line_count && told != column->box.frame)
        {
            told = column->box.frame;
            const litryn_text_layout_stand_in stood = {
                .refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN,
                .logical_start =
                    litryn_paragraph_position_read(&m->selection->lines->reader, column->first_line)
                        .logical_start,
                .frame = told};
            TRY(litryn_vector_append(q->stand_ins, &stood, 1));
        }
    }
    return LITRYN_OK;
}

/* Whether a footnote area is higher than its column, which holds it all the same. */
static bool area_past(const frame_composition *f, const litryn_paragraph_optimizer_view *selected,
                      const litryn_publishing_flow_area *area)
{
    return area->height > (selected->bands ? selected->regions[area->column]
                                           : litryn_paragraph_flow_region(&f->flow, area->column))
                              .extent;
}

/* The logical start of an area's first line of a note's text (a label is generated). */
static litryn_result area_begins(const frame_composition *f, litryn_frame_lines *lines,
                                 const litryn_publishing_flow_area *area, size_t *out)
{
    const litryn_note_area at = {.first = area->first_line - f->note_line,
                                 .lines = area->line_count};
    const size_t line = litryn_paragraph_area_text(&lines->reader, &at);
    if (line == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_paragraph_position_read(&lines->reader, line).logical_start;
    return LITRYN_OK;
}

size_t litryn_frame_roomless(const frame_composition *f,
                             const litryn_paragraph_optimizer_view *selected,
                             const litryn_publishing_flow_view *flow, size_t *covered)
{
    const bool wraps = f->composed.wrap_count || f->composed.objects;
    size_t count = 0;
    size_t last = SIZE_MAX; /* The last line of a paragraph without room beside an object. */
    for (size_t i = litryn_paragraph_gave_next(selected->result, 0); i < selected->paragraph_count;
         i = litryn_paragraph_gave_next(selected->result, i + 1), ++count)
    {
        const litryn_paragraph_optimizer_paragraph p =
            litryn_paragraph_optimizer_paragraph_at(selected->result, i);
        last = wraps && (p.gave & LITRYN_PARAGRAPH_GAVE_ROOM) && p.line_count
                   ? p.first_line + p.line_count - 1
                   : last;
    }
    for (size_t k = 0; k < f->area_count; ++k)
    {
        count += area_past(f, selected, &f->areas[k]);
    }
    /* The columns follow the thread, the notes' areas after it. */
    *covered = SIZE_MAX;
    for (size_t k = last == SIZE_MAX ? 0 : flow->column_count; k > 0 && *covered == SIZE_MAX; --k)
    {
        const litryn_publishing_flow_column *const column = &flow->columns[k - 1];
        *covered = column->line_count && !column->area_of && column->first_line <= last
                       ? column->box.frame
                       : SIZE_MAX;
    }
    return count;
}

/* What the composer found no room for from where it stands on, for the caller's list: the
 * paragraphs, of those in a row without room the first, and the footnotes, the first of each; and
 * in tables every part without its repeated rows, which its drawing reads, and every row without
 * the header row above it. A row without the footer row below it ends such a part. */
static litryn_result gave_way(const frame_composition *frames, const litryn_text_layout_request *q,
                              const litryn_paragraph_optimizer_view *selected,
                              litryn_frame_lines *lines)
{
    const litryn_text_itemization_view *items = &frames->context->items;
    size_t listed = 0;
    bool roomless = false; /* The paragraph `last` had no room. */
    for (size_t i = litryn_paragraph_gave_next(selected->result, 0), last = SIZE_MAX;
         i < selected->paragraph_count;
         last = i, i = litryn_paragraph_gave_next(selected->result, i + 1))
    {
        const litryn_paragraph_flow *f = &frames->composed;
        const unsigned gave = litryn_paragraph_optimizer_paragraph_at(selected->result, i).gave;
        const bool room = gave & LITRYN_PARAGRAPH_GAVE_ROOM;
        const bool row = (gave & LITRYN_PARAGRAPH_GAVE_WAY) && litryn_paragraph_flow_cell(f, i);
        const bool header = row && litryn_paragraph_flow_row_role(f, i) == LITRYN_FLOW_ROW_HEADER;
        const bool footer =
            row && litryn_paragraph_flow_row_role(f, i + 1) == LITRYN_FLOW_ROW_FOOTER;
        const bool told = room ? !(roomless && last + 1 == i)
                               : (gave & LITRYN_PARAGRAPH_GAVE_WAY) && !header && !footer;
        roomless = room;
        litryn_text_layout_stand_in stood = {.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS,
                                             .logical_start =
                                                 litryn_text_paragraph_get(items, i).logical_start};
        TRY(gave & LITRYN_PARAGRAPH_GAVE_ROWS ? litryn_vector_append(q->stand_ins, &stood, 1)
                                              : LITRYN_OK);
        stood.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_COLUMN_ROOM;
        stood.paragraph = i + litryn_text_paragraph_of(items, i)->list_marker + 1;
        TRY(told && listed++ < LITRYN_COMPOSITION_DIAGNOSTIC_LINES
                ? litryn_vector_append(q->stand_ins, &stood, 1)
                : LITRYN_OK);
        if (header && !room)
        {
            stood.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_HEADER;
            stood.paragraph = 0;
            stood.logical_start = litryn_text_paragraph_get(items, i + 1).logical_start;
            TRY(litryn_vector_append(q->stand_ins, &stood, 1));
        }
    }
    listed = 0;
    for (size_t k = 0; k < frames->area_count && listed < LITRYN_COMPOSITION_DIAGNOSTIC_LINES; ++k)
    {
        if (area_past(frames, selected, &frames->areas[k]))
        {
            litryn_text_layout_stand_in stood = {.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_COLUMN_ROOM};
            TRY(area_begins(frames, lines, &frames->areas[k], &stood.logical_start));
            TRY(litryn_vector_append(q->stand_ins, &stood, 1));
            ++listed;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_layout_flow_plan(frame_composition *frames,
                                      const litryn_text_layout_request *q,
                                      const litryn_paragraph_optimizer_view *selected,
                                      litryn_frame_lines *lines, litryn_frame_selection *selection,
                                      const litryn_frame_alignment *alignment,
                                      litryn_publishing_flow_plan *plan)
{
    *lines = (litryn_frame_lines){.reader = {.result = selected->result}};
    *selection = (litryn_frame_selection){
        .lines = lines,
        .thread = selected->bands ? selected->region_count : frames->flow.region_count,
        .note_gap = frames->flow.note_gap,
        .line_count = selected->line_count,
        .flow = &frames->composed,
        .regions = selected->bands ? selected->regions : NULL,
        /* Only an indented paragraph has a marker. */
        .frames = frames->edges || (frames->record_has &
                                    (LITRYN_PARAGRAPH_HAS_INDENTS | LITRYN_PARAGRAPH_HAS_SPLITS))
                      ? frames
                      : NULL};
    if (frames->flow.note_count)
    {
        TRY(litryn_frame_notes_plan(frames, selected));
        selection->areas = frames->areas;
        selection->area_count = frames->area_count;
    }
    TRY(q->stand_ins ? gave_way(frames, q, selected, lines) : LITRYN_OK);
    /* Beside a wrap, a note area takes none: where a wrap reaches below the top of its column's
     * area, the gap included, the notes stand as if it did not, recorded at the text of the
     * area's first note line (a label is generated). The composer's blocks hold those of the
     * text's own objects too. */
    const bool narrowed =
        frames->composed.objects ? selected->wrap_count != 0 : frames->flow.wrap_count != 0;
    for (size_t k = 0; q->stand_ins && k < frames->area_count && (narrowed || frames->rooms); ++k)
    {
        const litryn_publishing_flow_area *area = &frames->areas[k];
        if (area->column >= frames->flow.region_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_layout_unit extent =
            litryn_paragraph_flow_region(&frames->flow, area->column).extent;
        const litryn_layout_unit most = extent - frames->flow.note_gap;
        const litryn_layout_unit top = area->height < most ? most - area->height : 0;
        bool clear;
        TRY(band_clear(frames, selected, area->column, top, extent, &clear));
        if (!clear)
        {
            litryn_text_layout_stand_in stood = {.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES};
            TRY(area_begins(frames, lines, area, &stood.logical_start));
            TRY(litryn_vector_append(q->stand_ins, &stood, 1));
        }
    }
    if (q->placements)
    {
        TRY(litryn_paragraph_reasons_create(selected, q->reuse, q->placements));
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
        size_t frame = litryn_publishing_story_at(model.order, q->frames->story).first_frame;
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
        .ends_at = frames->flow.cell_count || frames->flow.cap_count ? ends_at : NULL,
        .edge_at = frames->edges ? edge_at : NULL,
        .user = selection,
        .clear_at = narrowed || frames->rooms ? clear_at : NULL,
        .may_move = may_move,
        .mover = alignment,
        .line_count = selected->line_count,
        .text_lines = frames->flow.note_count ? frames->note_line : selected->line_count,
        .regions = frames->regions,
        .region_count = frames->regions ? frames->region_total : 0,
        .balance = {.first_column = selected->balance.first_region,
                    .column_count = selected->balance.region_count,
                    .extent = selected->balance.extent},
        .areas = frames->areas,
        .area_count = frames->area_count,
        .note_gap = frames->flow.note_gap,
        .note_measure = frames->flow.note_measure,
        /* Whether or not a line stands beside a wrap yet: an edit that sets the first one there
         * changes nothing else. */
        .lanes = frames->flow.wrap_count || frames->flow.objects || frames->rooms ||
                 frames->flow.split_count,
        .straight = (frames->request->frames->without & LITRYN_TEXT_LAYOUT_NO_SHAPES) != 0};
    return LITRYN_OK;
}
