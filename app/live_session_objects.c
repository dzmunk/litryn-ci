#include "live_session_internal.h"

/* A layout length as an exact length on the drawing grid (litryn_live_free_place). */
static litryn_quantity_length grid_length(litryn_layout_unit value)
{
    const litryn_u64 step = (litryn_u64)LITRYN_LAYOUT_ONE_INCH / 64u;
    const bool negative = value < 0;
    const litryn_u64 magnitude = negative ? 0u - (litryn_u64)value : (litryn_u64)value;
    litryn_u64 sixty_fourths = (magnitude + step / 2u) / step;
    litryn_u64 denominator = 64;
    /* In lowest terms, as every exact length is. */
    while (sixty_fourths && !(sixty_fourths & 1u) && denominator > 1)
    {
        sixty_fourths >>= 1;
        denominator >>= 1;
    }
    return (litryn_quantity_length){
        .absolute = {sixty_fourths, sixty_fourths ? denominator : 1, negative && sixty_fourths},
        .em = {0, 1, false}};
}

litryn_result litryn_live_free_anchor(litryn_live_session *s, litryn_u64 revision,
                                      const litryn_publishing *graph, size_t page,
                                      const litryn_quantity_length point[2],
                                      litryn_live_free_place *out)
{
    const litryn_native_scene *scene = s ? snapshot_scene(&s->good) : NULL;
    if (!scene || !graph || !point || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit drawn[2] = {0, 0};
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_quantity_length magnitude = point[k];
        magnitude.absolute.negative = false;
        const litryn_result r = magnitude.absolute.numerator || magnitude.em.numerator
                                    ? litryn_layout_from_length(magnitude, &drawn[k])
                                    : LITRYN_OK;
        if (r != LITRYN_OK)
        {
            return r;
        }
        drawn[k] = point[k].absolute.negative ? -drawn[k] : drawn[k];
    }
    const litryn_layout_unit x = drawn[0];
    const litryn_layout_unit y = drawn[1];
    if (s->good.info.revision != revision || s->state.revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_publishing_view model;
    litryn_result r = litryn_publishing_get(graph, &model);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (page >= model.page_count ||
        litryn_publishing_page_definition_at(model.order, page)->sequence >= model.sequence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t story =
        model.sequences[litryn_publishing_page_definition_at(model.order, page)->sequence].story;
    if (story >= model.story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_presentation *child = NULL;
    r = litryn_live_story_current(s, story);
    r = r == LITRYN_OK ? litryn_native_scene_child(scene, story, &child) : r;
    litryn_text_display_view d;
    litryn_evaluated_snapshot v;
    r = r == LITRYN_OK ? litryn_text_display_get(litryn_render_frame_display(child->frame), &d) : r;
    r = r == LITRYN_OK ? litryn_evaluated_get(litryn_render_frame_semantics(child->frame), &v) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!d.framed || !d.framed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The line under the point, or nearest it on the page; on a page with none, the text's
     * first. */
    size_t best = SIZE_MAX;
    size_t first = SIZE_MAX;
    size_t at = 0;
    size_t first_at = 0;
    litryn_layout_unit best_down = 0;
    litryn_layout_unit best_across = 0;
    for (size_t l = 0; l < d.exact_lines; ++l)
    {
        if (!litryn_text_display_line_exact(&d, l))
        {
            continue;
        }
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(&d, l);
        const size_t frame = litryn_text_display_line_frame(&d, l);
        size_t written = 0;
        const litryn_text_paragraph paragraph =
            line.paragraph < v.paragraph_count
                ? litryn_text_paragraph_get(&v.records, line.paragraph)
                : (litryn_text_paragraph){0};
        if (frame >= model.frame_count || !paragraph.record || line.turned ||
            paragraph.record->object || paragraph.record->list_marker ||
            paragraph.record->kind != LITRYN_TEXT_PARAGRAPH_TEXT ||
            !free_source(&v, &paragraph, line.logical_start, s->state.source_length, &written))
        {
            continue;
        }
        if (first == SIZE_MAX ||
            line.logical_start < litryn_text_display_line_logical_start(&d, first))
        {
            first = l;
            first_at = written;
        }
        if (litryn_publishing_frame_at(model.order, frame).page != page)
        {
            continue;
        }
        const litryn_line_box box = litryn_text_display_line_box(&d, l);
        const litryn_layout_unit down = y < line.block_start ? line.block_start - y
                                        : y > line.block_end ? y - line.block_end
                                                             : 0;
        const litryn_layout_unit across = x < box.left    ? box.left - x
                                          : x > box.right ? x - box.right
                                                          : 0;
        if (best == SIZE_MAX || down < best_down || (down == best_down && across < best_across))
        {
            best = l;
            at = written;
            best_down = down;
            best_across = across;
        }
    }
    const bool on_page = best != SIZE_MAX;
    if (best == SIZE_MAX && first != SIZE_MAX)
    {
        best = first;
        at = first_at;
    }
    if (best != SIZE_MAX)
    {
        /* Its column: the one of its frame holding the line's start (a wrap's stretch is not). */
        const size_t frame = litryn_text_display_line_frame(&d, best);
        litryn_layout_unit left = litryn_text_display_line_box(&d, best).left;
        for (size_t k = 0; k < litryn_publishing_frame_at(model.order, frame).definition->columns;
             ++k)
        {
            litryn_publishing_column_box column;
            r = litryn_publishing_column_materialize(graph, frame, k, &column);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (column.left <= litryn_text_display_line_box(&d, best).left &&
                litryn_text_display_line_box(&d, best).left < column.right)
            {
                left = column.left;
                break;
            }
        }
        *out = (litryn_live_free_place){
            .at = at,
            .x = grid_length(x - left),
            .y = grid_length(y - litryn_text_display_line_placed(&d, best)->block_start),
            .story = story,
            .paragraph = on_page ? litryn_text_display_line_paragraph(&d, best) : SIZE_MAX};
        return LITRYN_OK;
    }
    /* A text holding no line: inside its braces, at its first frame's first column there. */
    const litryn_authored_origin text = model.stories[story].text;
    if (text.source_entry || text.length < 2 || text.start > s->state.source_length - 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t f = 0; f < model.frame_count; ++f)
    {
        if (litryn_publishing_frame_at(model.order, f).page == page &&
            litryn_publishing_frame_at(model.order, f).definition->story == story &&
            litryn_publishing_frame_at(model.order, f).definition->columns)
        {
            litryn_publishing_column_box column;
            r = litryn_publishing_column_materialize(graph, f, 0, &column);
            if (r == LITRYN_OK)
            {
                *out = (litryn_live_free_place){.at = text.start + 1,
                                                .x = grid_length(x - column.left),
                                                .y = grid_length(y - column.top),
                                                .story = story,
                                                .paragraph = SIZE_MAX};
            }
            return r;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* A generated list is selected by the command the author wrote in this story. Its
 * entries, including any text drawn from a different owner, give no authority.
 * The occurrence's position after this story's figures is a publication-local key. */
static bool list_command(const litryn_authored_result *authored,
                         const litryn_content_occurrence_node *o, litryn_authored_origin *whole)
{
    if (o->domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(o->authored))
    {
        return false;
    }
    litryn_authored_node_info info;
    litryn_authored_construct_info call;
    if (litryn_authored_result_node(authored, o->authored, &info) != LITRYN_OK ||
        info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || info.flags || info.issue_count ||
        litryn_authored_result_construct(authored, o->authored, &call) != LITRYN_OK ||
        !call.complete ||
        (call.core_form != LITRYN_AUTHORED_CORE_CONTENTS &&
         call.core_form != LITRYN_AUTHORED_CORE_ENDNOTES))
    {
        return false;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        if (litryn_authored_result_origin(authored, o->authored, i, &origin) != LITRYN_OK)
        {
            return false;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && !origin.source_entry && origin.length)
        {
            *whole = origin;
            return true;
        }
    }
    return false;
}

/* Placement only. A contents entry has its list's occurrence. An endnote's label and body
 * are descendants of the collector. No exact line means there is no painted location. */
static void list_place(const litryn_evaluated_snapshot *v, const litryn_text_display_view *display,
                       size_t occurrence, size_t *line, litryn_live_text_object *out)
{
    litryn_text_cursor chunk = {0};
    litryn_text_cursor made = {0};
    for (; display->framed && *line < display->exact_lines; ++*line)
    {
        if (!litryn_text_display_line_exact(display, *line))
        {
            continue;
        }
        const size_t p = litryn_text_display_line_paragraph(display, *line);
        if (p >= v->paragraph_count || !litryn_text_paragraph_get(&v->records, p).mapping_count)
        {
            continue;
        }
        const litryn_text_mapping m = litryn_text_mapping_at(
            &v->records, &chunk, litryn_text_paragraph_get(&v->records, p).first_mapping);
        size_t owner = m.owner.occurrence;
        if (owner < occurrence || owner >= v->occurrence_count)
        {
            continue;
        }
        while (owner > occurrence && owner < v->occurrence_count)
        {
            owner = litryn_content_occurrence_parent(v->records.chunks, &made, owner);
        }
        if (owner == occurrence)
        {
            out->paragraph = p;
            out->frame = litryn_text_display_line_frame(display, *line);
            return;
        }
        if (m.owner.occurrence > occurrence)
        {
            return;
        }
    }
}

static litryn_result
list_object(litryn_live_session *s, size_t story, const litryn_native_presentation *child,
            const litryn_evaluated_snapshot *v, const litryn_text_display_view *display,
            litryn_live_object_cursor *cursor, bool exact, litryn_live_text_object *out)
{
    if (!v->story_authored || v->story_authored != document_authored(s) ||
        v->story_source != s->source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_cursor made = {0};
    for (size_t i = cursor->index - child->figures.length; i < v->occurrence_count; ++i)
    {
        const litryn_content_occurrence_node item =
            litryn_content_occurrence_node_at(v->records.chunks, &made, i);
        const litryn_evaluated_placement placed = litryn_evaluated_placement_at(v, i);
        litryn_authored_origin origin;
        if (placed.component == SIZE_MAX && placed.forward == SIZE_MAX &&
            list_command(v->story_authored, &item, &origin) &&
            origin.start <= s->state.source_length &&
            origin.length <= s->state.source_length - origin.start)
        {
            if (i >= SIZE_MAX - child->figures.length)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            cursor->index = child->figures.length + i;
            *out = (litryn_live_text_object){.at = origin.start,
                                             .length = origin.length,
                                             .command = item.authored,
                                             .list = true,
                                             .story = story,
                                             .frame = SIZE_MAX,
                                             .paragraph = SIZE_MAX};
            list_place(v, display, i, &cursor->line, out);
            return LITRYN_OK;
        }
        if (exact)
        {
            break;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result read_object(litryn_live_session *s, litryn_u64 revision, size_t story,
                                 litryn_live_object_cursor *cursor, bool exact,
                                 litryn_live_text_object *out)
{
    const litryn_native_scene *scene = s ? snapshot_scene(&s->good) : NULL;
    if (!scene || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s->good.info.revision != revision || s->state.revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_native_presentation *child = NULL;
    litryn_result r = litryn_live_story_current(s, story);
    r = r == LITRYN_OK ? litryn_native_scene_child(scene, story, &child) : r;
    litryn_evaluated_snapshot v;
    r = r == LITRYN_OK ? litryn_evaluated_get(litryn_render_frame_semantics(child->frame), &v) : r;
    litryn_text_display_view display;
    r = r == LITRYN_OK
            ? litryn_text_display_get(litryn_render_frame_display(child->frame), &display)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (cursor->index >= child->figures.length)
    {
        return list_object(s, story, child, &v, &display, cursor, exact, out);
    }
    const size_t figure = cursor->index;
    /* An object on lines of its own, a \\figure included, is its paragraph's, one in a line of
     * text the object at its logical byte. */
    const litryn_native_figure *f = (const litryn_native_figure *)child->figures.data + figure;
    if (!litryn_text_display_line_exact(&display, f->line) || !display.framed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle owner = {0};
    litryn_authored_origin origin = {0};
    const size_t paragraph = litryn_text_display_line_paragraph(&display, f->line);
    if (!f->in_text && paragraph < v.paragraph_count &&
        litryn_text_paragraph_of(&v.records, paragraph)->object)
    {
        owner = litryn_text_paragraph_get(&v.records, paragraph).owner;
        origin = litryn_text_paragraph_get(&v.records, paragraph).marker_origin;
    }
    litryn_text_cursor chunk = {0};
    for (size_t i = 0; f->in_text && i < v.mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(&v.records, &chunk, i);
        if (m.role == LITRYN_TEXT_ITEM_OBJECT && m.logical_start == f->logical)
        {
            owner = m.text;
            origin = m.origin;
            break;
        }
    }
    /* Generated, or another file's, it is none of this source's. */
    if (!litryn_authored_handle_is_valid(owner) || origin.source_entry ||
        origin.start > s->state.source_length ||
        origin.length > s->state.source_length - origin.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A free object written before its paragraph's first word is a paragraph of its own, which
     * stands at the first line of the text after it (litryn_native_figure.free), past any other
     * object written there. */
    size_t anchored = paragraph;
    for (size_t q = paragraph + 1; f->free && !f->in_text && q < v.paragraph_count; ++q)
    {
        if (!litryn_text_paragraph_of(&v.records, q)->object)
        {
            anchored = q;
            break;
        }
    }
    litryn_layout_unit left = 0;
    litryn_layout_unit top = 0;
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(&display, f->line);
    const bool placed = litryn_native_figure_top_left(f, &line, &left, &top) == LITRYN_OK;
    *out = (litryn_live_text_object){.at = origin.start,
                                     .length = origin.length,
                                     .command = owner,
                                     .figure = !f->anchored,
                                     .free = f->free,
                                     .in_line = f->in_text,
                                     .size = {f->width, f->height},
                                     .sized = f->sized,
                                     .frame = litryn_text_display_line_frame(&display, f->line),
                                     .story = story,
                                     .paragraph = anchored,
                                     .placed = placed,
                                     .top_left = {grid_length(left), grid_length(top)}};
    return LITRYN_OK;
}

litryn_result litryn_live_text_object_at(litryn_live_session *s, litryn_u64 revision, size_t story,
                                         size_t figure, litryn_live_text_object *out)
{
    litryn_live_object_cursor cursor = {.index = figure};
    return read_object(s, revision, story, &cursor, true, out);
}

litryn_result litryn_live_text_object_next(litryn_live_session *s, litryn_u64 revision,
                                           size_t story, litryn_live_object_cursor *cursor,
                                           litryn_live_text_object *out)
{
    const litryn_native_scene *scene = s ? snapshot_scene(&s->good) : NULL;
    const litryn_native_presentation *child = NULL;
    if (!cursor || !out || !scene || litryn_native_scene_child(scene, story, &child) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t figures = child->figures.length;
    for (;; ++cursor->index)
    {
        const litryn_result r = read_object(s, revision, story, cursor, false, out);
        if (r != LITRYN_ERROR_INVALID_ARGUMENT || cursor->index >= figures)
        {
            return r;
        }
    }
}
