#include "live_session_internal.h"
#include <string.h>

#include "edit_general.h"

litryn_quantity_length litryn_live_steps(litryn_u64 count, bool negative)
{
    litryn_u64 denominator = LITRYN_LIVE_STEPS;
    /* In lowest terms, as every exact length is. */
    while (count && !(count & 1u) && denominator > 1)
    {
        count >>= 1;
        denominator >>= 1;
    }
    return (litryn_quantity_length){.absolute = {count, count ? denominator : 1, negative && count},
                                    .em = {0, 1, false}};
}

/* A layout length as an exact length, to a gesture's nearest step (half away from zero). */
static litryn_quantity_length grid_length(litryn_layout_unit value)
{
    const litryn_u64 step = (litryn_u64)LITRYN_LAYOUT_ONE_INCH / LITRYN_LIVE_STEPS;
    const bool negative = value < 0;
    const litryn_u64 magnitude = negative ? 0u - (litryn_u64)value : (litryn_u64)value;
    return litryn_live_steps((magnitude + step / 2u) / step, negative);
}

size_t litryn_live_free_page(const litryn_publishing *graph, const char *page_id)
{
    litryn_publishing_view view;
    if (!graph || !page_id || litryn_publishing_get(graph, &view) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    for (size_t i = 0; i < view.page_count; ++i)
    {
        if (!strcmp(litryn_publishing_page_at(view.order, i).id, page_id))
        {
            return litryn_publishing_page_definition_at(view.order, i)->sequence != SIZE_MAX
                       ? i
                       : SIZE_MAX;
        }
    }
    return SIZE_MAX;
}

/* The end of the free objects the text [start, end) starts with, before its first words or empty
 * block; `start` where it starts with none. */
static size_t free_objects_end(const litryn_evaluated_snapshot *v, size_t start, size_t end)
{
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_text_paragraph q = litryn_text_paragraph_get(&v->records, i);
        if (!q.record->object || !(q.record->object_place & LITRYN_TYPOGRAPHY_OBJECT_FREE) ||
            q.marker_origin.source_entry || q.marker_origin.start < start ||
            q.marker_origin.start > end || q.marker_origin.length > end - q.marker_origin.start)
        {
            break;
        }
        start = q.marker_origin.start + q.marker_origin.length;
    }
    return start;
}

/* A line of a paginate's text a free object goes to: `line` of its display, SIZE_MAX for none, and
 * where its call goes for it. */
typedef struct free_line
{
    size_t line;
    litryn_form_spot spot;
} free_line;

/* Where a call goes for `at`'s line; no line where its place is literal text, or no character
 * written in this document's source starts it. */
static litryn_result line_spot(const litryn_live_session *s, const litryn_text_display_view *d,
                               const litryn_evaluated_snapshot *v, free_line *at)
{
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(d, at->line);
    const litryn_text_paragraph paragraph = litryn_text_paragraph_get(&v->records, line.paragraph);
    size_t written = 0;
    bool literal =
        !free_source(v, &paragraph, line.logical_start, s->state.source_length, &written);
    const litryn_result r =
        literal ? LITRYN_OK
                : litryn_general_edit_object_place(s->source, s->state.revision, s->syntax, written,
                                                   line.logical_start <= paragraph.logical_start,
                                                   &at->spot, &literal);
    at->line = literal ? SIZE_MAX : at->line;
    return r;
}

/* The line of the text under (x, y) on page `page`, or nearest it there, *on_page then; on a page
 * with none, the text's first. Each line's place is asked for as it is met only when `careful`:
 * else the line found has yet to be. */
static litryn_result nearest_line(const litryn_live_session *s, const litryn_text_display_view *d,
                                  const litryn_text_stand *stand,
                                  const litryn_evaluated_snapshot *v, size_t page,
                                  litryn_layout_unit x, litryn_layout_unit y, bool careful,
                                  free_line *out, bool *on_page)
{
    free_line first = {.line = SIZE_MAX};
    litryn_layout_unit best_down = 0;
    litryn_layout_unit best_across = 0;
    *out = first;
    for (size_t l = 0; l < d->exact_lines; ++l)
    {
        if (!litryn_text_display_line_exact(d, l))
        {
            continue;
        }
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(d, l);
        const size_t on = litryn_native_line_page(d, stand, l);
        const litryn_text_paragraph paragraph =
            line.paragraph < v->paragraph_count
                ? litryn_text_paragraph_get(&v->records, line.paragraph)
                : (litryn_text_paragraph){0};
        size_t written = 0;
        if (on == SIZE_MAX || !paragraph.record || line.turned || paragraph.record->object ||
            paragraph.record->list_marker || paragraph.record->kind != LITRYN_TEXT_PARAGRAPH_TEXT ||
            !free_source(v, &paragraph, line.logical_start, s->state.source_length, &written))
        {
            continue;
        }
        const bool here = on == page;
        const bool earlier =
            first.line == SIZE_MAX ||
            line.logical_start < litryn_text_display_line_logical_start(d, first.line);
        const litryn_line_box box = litryn_text_display_line_box(d, l);
        const litryn_layout_unit down = y < line.block_start ? line.block_start - y
                                        : y > line.block_end ? y - line.block_end
                                                             : 0;
        const litryn_layout_unit across = x < box.left    ? box.left - x
                                          : x > box.right ? x - box.right
                                                          : 0;
        const bool nearer = here && (out->line == SIZE_MAX || down < best_down ||
                                     (down == best_down && across < best_across));
        free_line at = {.line = l};
        const litryn_result r =
            careful && (nearer || earlier) ? line_spot(s, d, v, &at) : LITRYN_OK;
        if (r != LITRYN_OK)
        {
            return r;
        }
        first = earlier && at.line != SIZE_MAX ? at : first;
        if (nearer && at.line != SIZE_MAX)
        {
            *out = at;
            best_down = down;
            best_across = across;
        }
    }
    *on_page = out->line != SIZE_MAX;
    *out = *on_page ? *out : first;
    return LITRYN_OK;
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
    const litryn_text_stand *stand = litryn_native_scene_stand(scene, story);
    litryn_text_display_view d;
    litryn_evaluated_snapshot v;
    r = r == LITRYN_OK ? litryn_text_display_get(litryn_render_frame_display(child->frame), &d) : r;
    r = r == LITRYN_OK ? litryn_evaluated_get(litryn_render_frame_semantics(child->frame), &v) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!d.framed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    free_line at;
    bool on_page = false;
    r = nearest_line(s, &d, stand, &v, page, x, y, false, &at, &on_page);
    if (r == LITRYN_OK && at.line != SIZE_MAX)
    {
        r = line_spot(s, &d, &v, &at);
        r = r == LITRYN_OK && at.line == SIZE_MAX
                ? nearest_line(s, &d, stand, &v, page, x, y, true, &at, &on_page)
                : r;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t best = at.line;
    if (best != SIZE_MAX)
    {
        /* Its column: the one of its frame holding the line's start (a wrap's stretch is not). */
        const size_t frame = litryn_native_line_frame(&d, stand, best);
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
            .spot = at.spot,
            .x = grid_length(x - left),
            .y = grid_length(y - litryn_text_display_line_placed(&d, best)->block_start),
            .story = story,
            .paragraph = on_page ? litryn_text_display_line_paragraph(&d, best) : SIZE_MAX};
        return LITRYN_OK;
    }
    /* A text holding no line: inside its braces, at its first frame's first column there. */
    const litryn_authored_origin text = litryn_publishing_story_at(graph, story).definition->text;
    if (text.source_entry || text.length < 2 || text.start > s->state.source_length - 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t f = 0; f < model.frame_count; ++f)
    {
        const litryn_publishing_frame_view at_frame = litryn_publishing_frame_at(graph, f);
        if (at_frame.page == page && at_frame.story == story && at_frame.definition->columns)
        {
            litryn_publishing_column_box column;
            litryn_form_spot spot = {0};
            bool literal;
            r = litryn_publishing_column_materialize(graph, f, 0, &column);
            r = r == LITRYN_OK
                    ? litryn_general_edit_object_place(
                          s->source, revision, s->syntax,
                          free_objects_end(&v, text.start + 1, text.start + text.length - 1), true,
                          &spot, &literal)
                    : r;
            if (r == LITRYN_OK)
            {
                *out = (litryn_live_free_place){.spot = spot,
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
    return litryn_authored_result_whole(authored, o->authored, whole) == LITRYN_OK &&
           !whole->source_entry && whole->length;
}

/* Placement only. A contents entry has its list's occurrence. An endnote's label and body
 * are descendants of the collector. No exact line means there is no painted location. */
static void list_place(const litryn_evaluated_snapshot *v, const litryn_text_display_view *display,
                       const litryn_text_stand *stand, size_t occurrence, size_t *line,
                       litryn_live_text_object *out)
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
            out->frame = litryn_native_line_frame(display, stand, *line);
            return;
        }
        if (m.owner.occurrence > occurrence)
        {
            return;
        }
    }
}

/* `origin`, a command's, without its first line's indentation and its last line's ending, which one
 * standing alone on its lines names with it. */
static litryn_result call_alone(const litryn_live_session *s, litryn_authored_origin *origin)
{
    size_t start = origin->start;
    size_t end = origin->start + origin->length;
    unsigned endings;
    litryn_result r =
        litryn_form_blanks(s->source, s->state.revision, start, 1, end, &start, &endings);
    r = r == LITRYN_OK
            ? litryn_form_blanks(s->source, s->state.revision, end, -1, start, &end, &endings)
            : r;
    origin->start = start;
    origin->length = end - start;
    return r;
}

static litryn_result list_object(litryn_live_session *s, size_t story,
                                 const litryn_native_presentation *child,
                                 const litryn_text_stand *stand, const litryn_evaluated_snapshot *v,
                                 const litryn_text_display_view *display,
                                 litryn_live_object_cursor *cursor, bool exact,
                                 litryn_live_text_object *out)
{
    if (!v->story_authored || v->story_authored != document_authored(s) ||
        v->story_source != s->source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_cursor made = {0};
    litryn_content_cursor at = {0};
    for (size_t i = cursor->index - child->figures.length; i < v->occurrence_count; ++i)
    {
        const litryn_content_occurrence_node item =
            litryn_content_occurrence_node_at(v->records.chunks, &made, i);
        const litryn_content_placement placed = litryn_evaluated_placement_at(v, &at, i);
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
            const litryn_result r = call_alone(s, &origin);
            if (r != LITRYN_OK)
            {
                return r;
            }
            *out = (litryn_live_text_object){.at = origin.start,
                                             .length = origin.length,
                                             .command = item.authored,
                                             .list = true,
                                             .story = story,
                                             .frame = SIZE_MAX,
                                             .paragraph = SIZE_MAX};
            list_place(v, display, stand, i, &cursor->line, out);
            return LITRYN_OK;
        }
        if (exact)
        {
            break;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The whole of the command `at`, in the file that writes it. */
static bool command_whole(const litryn_authored_result *authored, litryn_authored_handle at,
                          litryn_live_made_by *out)
{
    litryn_authored_node_info info;
    if (!authored || litryn_authored_result_node(authored, at, &info) != LITRYN_OK ||
        info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        litryn_authored_result_whole(authored, at, &out->call) != LITRYN_OK || !out->call.length)
    {
        return false;
    }
    out->invocation = at;
    return true;
}

/* The call whose evaluation made occurrence `i` of a story's text, one a call made (LANGUAGE §9):
 * the nearest authored occurrence above it, an invocation, as a generated entry's place is its
 * calling invocation's (litryn_semantic_origin). The occurrences above `i` are read one by one,
 * never the story. */
static bool made_by(const litryn_evaluated_snapshot *v, size_t i, litryn_live_made_by *out)
{
    litryn_text_cursor made = {0};
    out->steps = 0;
    while (i < v->occurrence_count)
    {
        const litryn_content_occurrence_node o =
            litryn_content_occurrence_node_at(v->records.chunks, &made, i);
        ++out->steps;
        if (o.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(o.authored))
        {
            return command_whole(v->story_authored, o.authored, out);
        }
        i = o.parent;
    }
    return false;
}

/* The align word a figure of paragraph `q` stands by without an `align` of its own; an object that
 * is no figure, and one beside its text, reads `center` or none (LANGUAGE §5). */
static const char *styled_align(const litryn_native_figure *f, const litryn_text_paragraph *q)
{
    const unsigned place = f->in_text ? 0 : q->record->object_place;
    const bool placed = !f->anchored && !f->in_text && !(place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN);
    return litryn_typography_align_word(
        placed ? place >> LITRYN_TYPOGRAPHY_OBJECT_STYLED & LITRYN_TYPOGRAPHY_ALIGN_MASK : 1);
}

static litryn_result read_object(litryn_live_session *s, litryn_u64 revision, size_t story,
                                 litryn_live_object_cursor *cursor, bool exact,
                                 litryn_live_text_object *out, litryn_live_made_by *by)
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
    const litryn_text_stand *stand = litryn_native_scene_stand(scene, story);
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
        return list_object(s, story, child, stand, &v, &display, cursor, exact, out);
    }
    const size_t figure = cursor->index;
    /* An object on lines of its own, a \\figure included, is its paragraph's, one in a line of
     * text the object at its logical byte. */
    const litryn_native_figure *f = (const litryn_native_figure *)child->figures.data + figure;
    const bool shown = f->apart ? litryn_text_display_page_exact(&display, f->page.own)
                                : litryn_text_display_line_exact(&display, f->line);
    if (!shown || !display.framed || f->paragraph >= v.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle owner = {0};
    litryn_authored_origin origin = {0};
    litryn_flow_owner flow = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = SIZE_MAX};
    const litryn_text_paragraph written = litryn_text_paragraph_get(&v.records, f->paragraph);
    if (!f->in_text)
    {
        owner = written.owner;
        origin = written.marker_origin;
        flow = written.identity;
    }
    litryn_text_cursor chunk = {0};
    for (size_t i = written.first_mapping;
         f->in_text && i < written.first_mapping + written.mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(&v.records, &chunk, i);
        if (m.role == LITRYN_TEXT_ITEM_OBJECT && m.logical_start == f->logical)
        {
            owner = m.text;
            origin = m.origin;
            flow = m.owner;
            break;
        }
    }
    const size_t frame = f->apart ? litryn_text_stand_frame(stand, f->frame)
                                  : litryn_native_line_frame(&display, stand, f->line);
    /* Generated, or written in another file of the book, it is none of this source's: it is listed
     * for a reader, naming the call that made it or its own command there, and grants nothing. */
    const bool authored = litryn_authored_handle_is_valid(owner);
    if (!authored || origin.source_entry || origin.start > s->state.source_length ||
        origin.length > s->state.source_length - origin.start)
    {
        if (!by ||
            (authored ? !origin.source_entry || !command_whole(v.story_authored, owner, by) ||
                            by->call.source_entry != origin.source_entry
                      : flow.domain != LITRYN_FLOW_GENERATED || !made_by(&v, flow.occurrence, by)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        by->made = true;
        *out = (litryn_live_text_object){.command = litryn_authored_handle_null(),
                                         .frame = frame,
                                         .story = story,
                                         .paragraph = SIZE_MAX};
        return LITRYN_OK;
    }
    r = call_alone(s, &origin);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* A free object written before its paragraph's first word is a paragraph of its own, which
     * stands at the first line of the text after it (litryn_native_figure.free), past any other
     * object written there. */
    size_t anchored = f->paragraph;
    for (size_t q = f->paragraph + 1; f->free && !f->in_text && q < v.paragraph_count; ++q)
    {
        if (!litryn_text_paragraph_of(&v.records, q)->object)
        {
            anchored = q;
            break;
        }
    }
    litryn_layout_unit left = 0;
    litryn_layout_unit top = 0;
    const bool placed = litryn_native_figure_top_left(f, &display, &left, &top) == LITRYN_OK;
    *out = (litryn_live_text_object){.at = origin.start,
                                     .length = origin.length,
                                     .command = owner,
                                     .artwork = f->artwork ? f->resource : NULL,
                                     .figure = !f->anchored,
                                     .free = f->free,
                                     .in_line = f->in_text,
                                     .align = styled_align(f, &written),
                                     .size = {f->width, f->height},
                                     .sized = f->sized,
                                     .frame = frame,
                                     .story = story,
                                     .paragraph = anchored,
                                     .placed = placed,
                                     .top_left = {grid_length(left), grid_length(top)}};
    return LITRYN_OK;
}

/* Shapes with the same spelling share one drawing. Use the same key as the page, including
 * for a figure's picture. A named artwork or a call has no Stroke field of its own. */
/* What the object `artwork` draws where it is one shape, or NULL. */
static const litryn_publishing_graphic *drawn_shape(const litryn_publishing_view *view,
                                                    const char *artwork)
{
    const size_t index = artwork ? litryn_native_artwork_index(view, artwork) : SIZE_MAX;
    if (index == SIZE_MAX)
    {
        return NULL;
    }
    const litryn_publishing_owner *owner = view->owners + index;
    if (!owner->drawn[0] || owner->called || owner->used || owner->first >= owner->end)
    {
        return NULL;
    }
    const litryn_publishing_node *node = view->nodes + owner->first;
    return node->kind == LITRYN_PUBLISHING_NODE_GRAPHIC ? view->graphics + node->object : NULL;
}

const litryn_publishing_line_ends *litryn_live_line_ends(const litryn_publishing_view *view,
                                                         const char *artwork)
{
    const litryn_publishing_graphic *g = drawn_shape(view, artwork);
    return g && g->ends ? view->line_ends + g->ends - 1 : NULL;
}

bool litryn_live_default_stroke(const litryn_publishing_view *view, const char *artwork)
{
    const litryn_publishing_graphic *g = drawn_shape(view, artwork);
    return g && (g->paints & LITRYN_PUBLISHING_STROKED) && !g->stroke_value.length &&
           !(g->styled_options & LITRYN_PUBLISHING_STYLED_STROKE);
}

litryn_result litryn_live_text_object_at(litryn_live_session *s, litryn_u64 revision, size_t story,
                                         size_t figure, litryn_live_text_object *out)
{
    litryn_live_object_cursor cursor = {.index = figure};
    return read_object(s, revision, story, &cursor, true, out, NULL);
}

static litryn_result next_object(litryn_live_session *s, litryn_u64 revision, size_t story,
                                 litryn_live_object_cursor *cursor, litryn_live_text_object *out,
                                 litryn_live_made_by *by)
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
        if (by)
        {
            *by = (litryn_live_made_by){0};
        }
        const litryn_result r = read_object(s, revision, story, cursor, false, out, by);
        if (r != LITRYN_ERROR_INVALID_ARGUMENT || cursor->index >= figures)
        {
            return r;
        }
    }
}

litryn_result litryn_live_text_object_next(litryn_live_session *s, litryn_u64 revision,
                                           size_t story, litryn_live_object_cursor *cursor,
                                           litryn_live_text_object *out)
{
    return next_object(s, revision, story, cursor, out, NULL);
}

litryn_result litryn_live_listed_object_next(litryn_live_session *s, litryn_u64 revision,
                                             size_t story, litryn_live_object_cursor *cursor,
                                             litryn_live_text_object *out, litryn_live_made_by *by)
{
    return by ? next_object(s, revision, story, cursor, out, by) : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_authored_text_edit_request objects_request(const litryn_live_session *s,
                                                         litryn_source_id id)
{
    return (litryn_authored_text_edit_request){.source = s->source,
                                               .syntax = s->syntax,
                                               .result = document_authored(s),
                                               .source_id = id,
                                               .expected_revision = s->state.revision,
                                               .expected_length = litryn_source_length(s->source)};
}

litryn_result litryn_live_free_within(litryn_live_session *s, size_t from, size_t to,
                                      litryn_vector *out)
{
    const litryn_result r = litryn_vector_init(out, s->allocator, sizeof(litryn_authored_origin),
                                               _Alignof(litryn_authored_origin));
    return r == LITRYN_OK ? litryn_general_edit_free_within(s->source, s->state.revision, s->syntax,
                                                            from, to, false, out)
                          : r;
}

litryn_result litryn_live_free_round(litryn_live_session *s, litryn_source_id id, size_t at,
                                     litryn_vector *out)
{
    const litryn_authored_text_edit_request request = objects_request(s, id);
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle content;
    litryn_authored_origin whole;
    size_t from = at;
    size_t to = at;
    litryn_result r = litryn_edit_content_at(document_authored(s), at, &content);
    r = r == LITRYN_OK ? litryn_edit_node_whole(document_authored(s), content, &whole) : r;
    r = r == LITRYN_OK ? litryn_authored_free_before(&request, content, at, &from, &work) : r;
    r = r == LITRYN_OK
            ? litryn_authored_free_run(&request, content, whole.start + whole.length, &to, &work)
            : r;
    return r == LITRYN_OK ? litryn_live_free_within(s, from, to, out) : r;
}

litryn_result litryn_live_free_alone(litryn_live_session *s, const native_selection *ranged,
                                     bool *out)
{
    size_t shown = ranged->logical_length;
    size_t objects = 0;
    litryn_forward_cursor hint = {0};
    litryn_vector free = {0};
    for (size_t i = ranged->first_target; i <= ranged->last_target; ++i)
    {
        const litryn_forward_target t = litryn_forward_target_at(&ranged->owner->edits, &hint, i);
        const bool within =
            t.kind == LITRYN_FORWARD_TARGET_OBJECT && t.logical_start >= ranged->logical &&
            t.logical_start - ranged->logical + t.logical_length <= ranged->logical_length;
        shown -= within ? t.logical_length : 0;
        objects += within;
    }
    const size_t start = ranged->source.start;
    const litryn_result r =
        shown ? LITRYN_OK : litryn_live_free_within(s, start, start + ranged->source.length, &free);
    *out = r == LITRYN_OK && free.length && objects <= free.length;
    litryn_vector_destroy(&free);
    return r;
}

bool litryn_live_object_beside(const native_selection *proved, bool forward)
{
    const litryn_forward_targets *targets = &proved->owner->edits;
    const size_t count = litryn_forward_target_count(targets);
    litryn_forward_cursor hint = {0};
    litryn_forward_target_kind kind = litryn_forward_target_at(targets, &hint, proved->target).kind;
    bool object = kind == LITRYN_FORWARD_TARGET_OBJECT;
    for (size_t i = proved->target; !object && (forward ? ++i < count : i-- > 0);)
    {
        kind = litryn_forward_target_at(targets, &hint, i).kind;
        object = kind == LITRYN_FORWARD_TARGET_OBJECT;
        if (kind != LITRYN_FORWARD_TARGET_GAP)
        {
            break;
        }
    }
    return object;
}

litryn_result litryn_live_text_object_delete(litryn_live_session *s, litryn_u64 revision,
                                             const litryn_live_text_object *o, bool *done,
                                             litryn_live_update *out)
{
    const litryn_live_format_selection whole = {
        .target = {.epoch = s->state.epoch, .revision = revision},
        .source = {.start = o->at,
                   .length = o->length,
                   .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                   .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
    litryn_authored_edit_selection shown = {0};
    litryn_live_edit_target target = {0};
    *done = false;
    litryn_result r = litryn_live_reveal(s, whole, &shown, &target);
    if (r == LITRYN_OK && shown.start == o->at && shown.length == o->length)
    {
        r = litryn_live_edit(s, target, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", 0, out);
        *done = r == LITRYN_OK && out->committed;
    }
    if (*done)
    {
        s->post = (litryn_authored_edit_post_selection){0};
    }
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}
