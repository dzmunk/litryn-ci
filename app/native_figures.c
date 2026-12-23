#include "native_layout_inputs.h"
#include "page_geometry.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

/* The anchor line of the object on lines of its own at line `line`: the first line of the paragraph
 * after it when that stands on its page, else SIZE_MAX. */
static size_t anchor_line(const litryn_text_display_view *display, size_t line)
{
    const size_t page = litryn_text_display_line_page(display, line);
    const size_t after = litryn_text_display_page_paragraph(display, page, line) + 1;
    const litryn_glyph_geometry_page on = litryn_text_display_page_at(display, page);
    size_t anchor = SIZE_MAX;
    size_t first = SIZE_MAX;
    for (size_t j = on.first_line; j < on.first_line + on.line_count; ++j)
    {
        const size_t k = litryn_text_display_page_composition_line(display, page, j);
        if (litryn_text_display_page_paragraph(display, page, j) == after && k < first)
        {
            anchor = j;
            first = k;
        }
    }
    /* A paragraph's lines are composed one after another: the first has none of it before it. */
    const size_t before = anchor != SIZE_MAX && first
                              ? litryn_text_display_source_line(display, first - 1)
                              : SIZE_MAX;
    return before != SIZE_MAX && litryn_text_display_line_paragraph(display, before) == after
               ? SIZE_MAX
               : anchor;
}

/* A margin note's place (LANGUAGE §5): beside its anchor line, the first line of the paragraph
 * written after it (its own line, of no extent, when that is elsewhere), in the margin of its page
 * away from the binding (`outside`) or towards it (`inside`); without a binding, outside is the
 * right margin and inside the left. It stands one gutter (its frame's, else 4mm) from its frame's
 * columns, its top at the anchor line's, below the notes before it in that margin on that page and
 * one gutter apart from them, within the page across and above the page's bottom margin. *fits
 * false when it does not. `lowest` holds, per page and side, the bottom reached so far. */
typedef struct margin_reach
{
    size_t page;
    bool right;
    litryn_layout_unit bottom;
} margin_reach;

/* `own_line`: its anchor line is the line holding it, as of a note written in a line of text
 * (litryn_text_object.margin) or last in its text; `outside` its side. One that does not fit is
 * marked in *unfit, its box where it would stand, within its paper (LANGUAGE "Problems and their
 * stand-ins"). */
static litryn_result margin_place(const litryn_publishing *publishing,
                                  const litryn_text_display_view *display, size_t line,
                                  bool own_line, bool outside, litryn_vector *lowest,
                                  litryn_native_figure *figure, bool *fits,
                                  litryn_publishing_problem *unfit)
{
    *fits = false;
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    if (!display->framed || litryn_text_display_line_frame(display, line) >= model.frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t frame = litryn_text_display_line_frame(display, line);
    const litryn_publishing_frame_view f_position = litryn_publishing_frame_at(model.order, frame);
    const litryn_publishing_frame *f = f_position.definition;
    if (f_position.page >= model.page_count || !f->columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its anchor line: the next paragraph's first line, on its page. */
    litryn_layout_unit top = litryn_text_display_line_placed(display, line)->block_start;
    const size_t anchor = own_line ? SIZE_MAX : anchor_line(display, line);
    if (anchor != SIZE_MAX && litryn_text_display_line_frame(display, anchor) < model.frame_count &&
        litryn_publishing_frame_at(model.order, litryn_text_display_line_frame(display, anchor))
                .page == f_position.page)
    {
        top = litryn_text_display_line_placed(display, anchor)->block_start;
    }
    litryn_publishing_column_box first;
    litryn_publishing_column_box last;
    TRY(litryn_publishing_column_materialize(publishing, frame, 0, &first));
    TRY(litryn_publishing_column_materialize(publishing, frame, f->columns - 1, &last));
    litryn_page_box paper;
    TRY(litryn_publishing_page_materialize(
        litryn_publishing_page_definition_at(model.order, f_position.page), &paper));
    litryn_layout_unit gutter = 0;
    litryn_layout_unit width = 0;
    litryn_layout_unit height = 0;
    const litryn_quantity_length four_mm = {.absolute = {20, 127, false}, .em = {0, 1, false}};
    TRY(litryn_layout_from_length(f->lengths[LITRYN_PUBLISHING_GUTTER].absolute.numerator
                                      ? f->lengths[LITRYN_PUBLISHING_GUTTER]
                                      : four_mm,
                                  &gutter));
    TRY(litryn_layout_from_length(figure->width, &width));
    TRY(litryn_layout_from_length(figure->height, &height));
    const unsigned char side =
        litryn_publishing_page_definition_at(model.order, f_position.page)->side;
    const bool right = side == LITRYN_PUBLISHING_SIDE_LEFT ? !outside : outside;
    const litryn_layout_unit x = right ? last.right + gutter : first.left - gutter - width;
    margin_reach *reaches = lowest->data;
    size_t at = 0;
    while (at < lowest->length &&
           (reaches[at].page != f_position.page || reaches[at].right != right))
    {
        ++at;
    }
    if (at == lowest->length)
    {
        const margin_reach none = {.page = f_position.page, .right = right, .bottom = INT64_MIN};
        TRY(litryn_vector_append(lowest, &none, 1));
        reaches = lowest->data;
    }
    if (reaches[at].bottom != INT64_MIN && top < reaches[at].bottom + gutter)
    {
        top = reaches[at].bottom + gutter; /* Below the note before it there. */
    }
    if (x < 0 || x > paper.paper_width - width || top > paper.body_bottom - height)
    {
        const litryn_i64 box[4] = {x < 0                   ? 0
                                   : x > paper.paper_width ? paper.paper_width
                                                           : x,
                                   top,
                                   x + width > paper.paper_width ? paper.paper_width
                                   : x + width < 0               ? 0
                                                                 : x + width,
                                   top + height > paper.paper_height ? paper.paper_height
                                                                     : top + height};
        unfit->marked = true;
        unfit->mark_owner = SIZE_MAX;
        unfit->mark_page =
            display->framed ? litryn_text_display_line_box(display, line).page : f_position.page;
        unfit->mark_frame = frame;
        memcpy(unfit->mark, box, sizeof(box));
        return LITRYN_OK;
    }
    reaches[at].bottom = top + height;
    figure->margin = true;
    figure->margin_x = x;
    figure->margin_y = top;
    *fits = true;
    return LITRYN_OK;
}

/* A free object's place (`anchor: free`, LANGUAGE §5): its box's top left at the left edge of the
 * column its anchor line stands in and at that line's top, paper-local, taking no room; its
 * nudge moves it from there. Its anchor line is a margin note's (margin_place): the line holding
 * it when written in a line of text or last in its text (`own_line`), else the first line of the
 * paragraph after it on its page, else its own line. The column is its frame's that holds the
 * line's start, not a wrap's stretch, so a wrap moving the line's text leaves it where it stands.
 */
static litryn_result free_place(const litryn_publishing *publishing,
                                const litryn_text_display_view *display, size_t line, bool own_line,
                                litryn_native_figure *figure)
{
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    if (!display->framed || litryn_text_display_line_frame(display, line) >= model.frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t anchor = own_line ? SIZE_MAX : anchor_line(display, line);
    anchor = anchor == SIZE_MAX ? line : anchor;
    if (litryn_text_display_line_frame(display, anchor) >= model.frame_count ||
        litryn_publishing_frame_at(model.order, litryn_text_display_line_frame(display, anchor))
                .page !=
            litryn_publishing_frame_at(model.order, litryn_text_display_line_frame(display, line))
                .page)
    {
        anchor = line;
    }
    const size_t frame = litryn_text_display_line_frame(display, anchor);
    const litryn_publishing_frame *f = litryn_publishing_frame_at(model.order, frame).definition;
    const litryn_line_box box = litryn_text_display_line_box(display, anchor);
    litryn_layout_unit left = box.left;
    for (size_t k = 0; k < f->columns; ++k)
    {
        litryn_publishing_column_box column;
        TRY(litryn_publishing_column_materialize(publishing, frame, k, &column));
        if (column.left <= box.left && box.left < column.right)
        {
            left = column.left;
            break;
        }
    }
    figure->margin = figure->free = true;
    figure->margin_x = left;
    figure->margin_y = litryn_text_display_line_placed(display, anchor)->block_start;
    return LITRYN_OK;
}

/* Where objects with a wrap at a column's top and foot reach so far (stand_place): per column,
 * the bottom of those at its top and the top of those at its foot, each with its gap. */
typedef struct column_reach
{
    size_t page, frame;
    litryn_layout_unit left, top, top_reach, bottom_reach;
} column_reach;

/* A wrap's gap edge `edge` (0 top, 2 bottom) in layout units: zero unwritten. */
static litryn_result wrap_gap_edge(const litryn_publishing_wrap *wrap, size_t edge,
                                   litryn_layout_unit *out)
{
    *out = 0;
    return ((wrap->gap.set >> edge) & 1u) && wrap->gap.v[edge].absolute.numerator
               ? litryn_layout_from_length(wrap->gap.v[edge], out)
               : LITRYN_OK;
}

/* Whether a line's box `line` stands in column `column`: on its page, in its frame and within it
 * across (a line beside a wrap is set in a stretch of its column). */
static bool in_column(const litryn_line_box *line, const litryn_line_box *column)
{
    return line->page == column->page && line->frame == column->frame &&
           line->left >= column->left && line->right <= column->right;
}

/* An object on lines of its own with a wrap (LANGUAGE "Text wrap"), which takes no room in its
 * text: its line shares its anchor line's place, as a margin note's does; its box's top left,
 * paper-local. Across, at its column's start, centre or end by its `align`. Down, `above`: its top
 * gap below where the text before it ends in its column (the last line before it there that is
 * no marker or object of no room), else its top gap below its column's top; `top`: at its
 * column's top, below the objects with a wrap there before it (each its bottom gap apart);
 * `bottom`: at its column's foot, above those there before it. Neither reads its anchor line's
 * place, which its own wrap may move. */
static litryn_result stand_place(const litryn_publishing *publishing,
                                 const litryn_text_display_view *display,
                                 const litryn_text_itemization_view *items, size_t line,
                                 const litryn_text_paragraph *q, litryn_vector *reaches,
                                 litryn_native_figure *figure)
{
    if (!display->framed || !display->framed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_box column = litryn_text_display_line_box(display, line);
    litryn_layout_unit width = 0;
    litryn_layout_unit height = 0;
    litryn_layout_unit above = 0;
    litryn_layout_unit below = 0;
    TRY(litryn_layout_from_length(q->record->object_width, &width));
    TRY(litryn_layout_from_length(q->record->object_height, &height));
    TRY(wrap_gap_edge(&q->record->object_wrap, 0, &above));
    TRY(wrap_gap_edge(&q->record->object_wrap, 2, &below));
    unsigned align = q->record->object_place & LITRYN_TYPOGRAPHY_ALIGN_MASK;
    if (align >= LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE)
    {
        litryn_publishing_view model;
        TRY(litryn_publishing_get(publishing, &model));
        if (column.page >= model.page_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool left = litryn_publishing_page_definition_at(model.order, column.page)->side ==
                          LITRYN_PUBLISHING_SIDE_LEFT;
        align = (align == LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE) != left ? 2 : 0;
    }
    litryn_layout_unit x = column.left;
    if (align && width < column.right - column.left)
    {
        x += align == 1 ? (column.right - column.left - width) / 2
                        : column.right - column.left - width;
    }
    litryn_layout_unit y = column.top + above;
    if (q->record->object_place & (LITRYN_TYPOGRAPHY_OBJECT_TOP | LITRYN_TYPOGRAPHY_OBJECT_BOTTOM))
    {
        column_reach *r = reaches->data;
        size_t at = 0;
        while (at < reaches->length && (r[at].page != column.page || r[at].frame != column.frame ||
                                        r[at].left != column.left || r[at].top != column.top))
        {
            ++at;
        }
        if (at == reaches->length)
        {
            const column_reach fresh = {.page = column.page,
                                        .frame = column.frame,
                                        .left = column.left,
                                        .top = column.top,
                                        .top_reach = column.top,
                                        .bottom_reach = column.bottom};
            TRY(litryn_vector_append(reaches, &fresh, 1));
            r = reaches->data;
        }
        if (q->record->object_place & LITRYN_TYPOGRAPHY_OBJECT_TOP)
        {
            y = r[at].top_reach;
            r[at].top_reach = y + height + below;
        }
        else
        {
            y = r[at].bottom_reach - height;
            r[at].bottom_reach = y - above;
        }
    }
    else
    {
        for (size_t k = line; k-- > 0;)
        {
            const litryn_line_box box = litryn_text_display_line_box(display, k);
            if (!in_column(&box, &column))
            {
                break;
            }
            const size_t before = litryn_text_display_line_paragraph(display, k);
            const litryn_text_paragraph_record *b =
                before < items->paragraph_count ? litryn_text_paragraph_of(items, before) : NULL;
            if (b && !b->list_marker && !litryn_text_edge_beside(b->edge) &&
                !(b->object && b->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE))
            {
                y = litryn_text_display_line_placed(display, k)->block_end + above;
                break;
            }
        }
    }
    figure->stands = true;
    figure->stand_x = x;
    figure->stand_y = y;
    return LITRYN_OK;
}

litryn_result litryn_native_collect_figures(litryn_allocator a, litryn_native_presentation *p,
                                            const litryn_document_result *document,
                                            const litryn_publishing *publishing)
{
    litryn_text_itemization_view items = {0};
    litryn_text_display_view display = {0};
    litryn_held_text_init(&p->names, a);
    litryn_result s = litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items);
    litryn_text_near near = {0};
    items.near = &near;
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_get(litryn_render_frame_display(p->frame), &display);
    }
    litryn_text_display_reader display_read = litryn_text_display_read(&display);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&p->figures, a, sizeof(litryn_native_figure),
                               _Alignof(litryn_native_figure));
    }
    litryn_vector margins = {0};
    litryn_vector columns = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&margins, a, sizeof(margin_reach), _Alignof(margin_reach));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&columns, a, sizeof(column_reach), _Alignof(column_reach));
    }
    if (s == LITRYN_OK && !p->stand_ins.element_size)
    {
        s = litryn_vector_init(&p->stand_ins, a, sizeof(litryn_publishing_problem),
                               _Alignof(litryn_publishing_problem));
    }
    /* Inline objects have their own inventory. Block figures are flagged
     * by the same input rows that supply their placement. */
    const bool any =
        litryn_text_sequence_has_objects(items.chunks) || !p->inputs ||
        (litryn_driver_sequence_flags(p->inputs->rows.sequence) & (1u << INPUT_FIGURES));
    /* A figure's lines are placed wherever it stands (litryn_input_places_of), and an inline object
     * is read on an exact page alone: a page whose lines are not placed holds neither. */
    for (size_t i = litryn_text_display_next_held(&display, 0, any ? display.line_count : 0);
         s == LITRYN_OK && any && i < display.line_count;
         i = litryn_text_display_next_held(&display, i + 1, display.line_count))
    {
        const size_t paragraph = litryn_text_display_read_paragraph(&display_read, i);
        if (paragraph >= items.paragraph_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const litryn_text_paragraph q_at = litryn_text_paragraph_get(&items, paragraph);
        const litryn_text_paragraph *q = &q_at;
        if (q->record->object)
        {
            litryn_native_figure figure = {
                .line = i,
                .width = q->record->object_width,
                .height = q->record->object_height,
                .artwork = q->record->object_artwork,
                .sized = q->record->object_sized,
                .fit = q->record->object_fit,
                .align = q->record->object_align,
                .clip = q->record->object_clip,
                .anchored = (q->record->object_place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED) != 0};
            memcpy(figure.digest, q->record->object_digest, sizeof(figure.digest));
            s = litryn_held_text_copy(&p->names, q->record->object_resource, &figure.resource);
            s = s == LITRYN_OK && q->record->object_nudged
                    ? litryn_input_figure_nudge(q->record->object_nudge, figure.nudge)
                    : s;
            figure.wrap = litryn_text_wrap_from(q->record->object_wrap, q->marker_origin, true);
            if (s == LITRYN_OK && q->record->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE &&
                !litryn_text_edge_beside(q->record->edge))
            {
                if (litryn_input_goes_on(&items, paragraph))
                {
                    s = stand_place(publishing, &display, &items, i, q, &columns, &figure);
                }
                else
                {
                    /* Written last in its text, with no line after it to hang on, it takes its
                     * own line and stands in it, as with no wrap, its wrap moving no text: listed
                     * (LANGUAGE "Problems and their stand-ins"). */
                    const litryn_publishing_problem last = {
                        .outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                        .hint = LITRYN_PUBLISHING_HINT_WRAP_LAST,
                        .origin = q->marker_origin};
                    figure.wrap = (litryn_publishing_wrap){0};
                    s = litryn_vector_append(&p->stand_ins, &last, 1);
                }
            }
            if (s == LITRYN_OK && q->record->edge == LITRYN_TEXT_EDGE_FREE)
            {
                /* A free object stands at its anchor line, written last in its text at its own
                 * line, wherever that is on its page. */
                s = free_place(publishing, &display, i, !litryn_input_goes_on(&items, paragraph),
                               &figure);
            }
            if (s == LITRYN_OK && (q->record->edge == LITRYN_TEXT_EDGE_OUTSIDE ||
                                   q->record->edge == LITRYN_TEXT_EDGE_INSIDE))
            {
                bool fits = false;
                litryn_publishing_problem unfit = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                                   .hint = LITRYN_PUBLISHING_HINT_MARGIN_NOTE,
                                                   .origin = q->marker_origin};
                const bool last = !litryn_input_goes_on(&items, paragraph);
                s = margin_place(publishing, &display, i, last,
                                 q->record->edge == LITRYN_TEXT_EDGE_OUTSIDE, &margins, &figure,
                                 &fits, &unfit);
                /* One that would leave its page or its margin is left out, marked where it would
                 * stand; one written last in its text, with no anchor line, stands beside its own
                 * line, listed (LANGUAGE "Problems and their stand-ins"). */
                if (s == LITRYN_OK && (!fits || last))
                {
                    s = litryn_vector_append(&p->stand_ins, &unfit, 1);
                }
                if (!fits)
                {
                    continue;
                }
            }
            s = s == LITRYN_OK ? litryn_vector_append(&p->figures, &figure, 1) : s;
        }
        /* Its inline objects (LANGUAGE §5): each where its one cluster stands, on an exact page
         * (a pending page is not painted). */
        const litryn_glyph_geometry_line line_value =
            litryn_text_display_read_line(&display_read, i);
        const litryn_glyph_geometry_line *line = &line_value;
        for (litryn_text_object_cursor at =
                 litryn_text_sequence_object(items.chunks, line->logical_start);
             s == LITRYN_OK && at.object && litryn_text_display_line_exact(&display, i) &&
             at.logical_start < line->logical_start + line->logical_length;
             litryn_text_object_next(&at))
        {
            const litryn_text_object *o = at.object;
            if (o->math)
            {
                continue; /* Maths paints as its glyphs and rules, never as a figure. */
            }
            for (size_t k = line->first_cluster; k < line->first_cluster + line->cluster_count; ++k)
            {
                const litryn_text_display_cluster c = litryn_text_display_cluster_at(&display, k);
                if (c.logical_start != at.logical_start)
                {
                    continue;
                }
                /* Checked apart from composition: its cell is exactly its width and its line's
                 * box holds its height above the baseline; a margin note's cell is empty. */
                litryn_layout_unit width = 0;
                litryn_layout_unit height = 0;
                s = litryn_layout_from_length(o->width, &width);
                if (s == LITRYN_OK)
                {
                    s = litryn_layout_from_length(o->height, &height);
                }
                if (s == LITRYN_OK && !o->margin &&
                    (c.geometry.inline_end - c.geometry.inline_start != width ||
                     line->baseline - line->block_start < height))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (s == LITRYN_OK && o->margin && c.geometry.inline_end != c.geometry.inline_start)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (s != LITRYN_OK)
                {
                    break;
                }
                if (o->margin)
                {
                    /* A margin note in its line (LANGUAGE §5): beside that line, in its page's
                     * margin, as one on lines of its own is beside the line after it. */
                    litryn_native_figure figure = {
                        .line = i,
                        .width = o->width,
                        .height = o->height,
                        .artwork = o->artwork,
                        .sized = o->sized,
                        .fit = o->fit,
                        .align = o->align,
                        .clip = o->clip,
                        .anchored = true,
                        .in_text = true,
                        .logical = at.logical_start,
                        .wrap =
                            litryn_text_wrap_from(o->wrap, litryn_text_object_origin(&at), true)};
                    memcpy(figure.digest, o->digest, sizeof(figure.digest));
                    s = litryn_held_text_copy(&p->names, o->resource, &figure.resource);
                    s = s == LITRYN_OK && o->nudged
                            ? litryn_input_figure_nudge(o->nudge, figure.nudge)
                            : s;
                    bool fits = o->margin == LITRYN_TEXT_EDGE_FREE;
                    litryn_publishing_problem unfit = {.outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                                                       .hint = LITRYN_PUBLISHING_HINT_MARGIN_NOTE,
                                                       .origin = litryn_text_object_origin(&at)};
                    if (s == LITRYN_OK && fits)
                    {
                        /* A free object in its line: at that line's column's left edge and top. */
                        s = free_place(publishing, &display, i, true, &figure);
                    }
                    else if (s == LITRYN_OK)
                    {
                        s = margin_place(publishing, &display, i, true,
                                         o->margin == LITRYN_TEXT_EDGE_OUTSIDE, &margins, &figure,
                                         &fits, &unfit);
                    }
                    /* Left out, marked where it would stand (above). */
                    if (s == LITRYN_OK && !fits)
                    {
                        s = litryn_vector_append(&p->stand_ins, &unfit, 1);
                    }
                    else
                    {
                        s = s == LITRYN_OK ? litryn_vector_append(&p->figures, &figure, 1) : s;
                    }
                    break;
                }
                litryn_native_figure figure = {.line = i,
                                               .width = o->width,
                                               .height = o->height,
                                               .artwork = o->artwork,
                                               .sized = o->sized,
                                               .fit = o->fit,
                                               .align = o->align,
                                               .clip = o->clip,
                                               .anchored = true,
                                               .in_line = true,
                                               .inline_start = c.geometry.inline_start,
                                               .in_text = true,
                                               .logical = at.logical_start};
                memcpy(figure.digest, o->digest, sizeof(figure.digest));
                s = litryn_held_text_copy(&p->names, o->resource, &figure.resource);
                s = s == LITRYN_OK && o->nudged ? litryn_input_figure_nudge(o->nudge, figure.nudge)
                                                : s;
                if (s != LITRYN_OK)
                {
                    break;
                }
                if (line->turned && litryn_input_cell_turn(&items, paragraph))
                {
                    /* In a turned cell it turns with its text: its line turns as one rigid block,
                     * so its cluster's glyph's turn maps its box too. */
                    if (!c.geometry.glyph_count)
                    {
                        s = LITRYN_ERROR_INVALID_ARGUMENT;
                        break;
                    }
                    const litryn_text_draw d =
                        litryn_text_display_draw_at(&display, c.geometry.first_glyph);
                    const litryn_text_draw_style st =
                        litryn_text_display_style_at(&display, d.style);
                    memcpy(figure.axes, st.axes, sizeof(figure.axes));
                    memcpy(figure.place, st.place, sizeof(figure.place));
                    memcpy(figure.anchor, st.anchor, sizeof(figure.anchor));
                }
                s = litryn_vector_append(&p->figures, &figure, 1);
                break;
            }
        }
    }
    litryn_vector_destroy(&margins);
    litryn_vector_destroy(&columns);
    return s;
}
