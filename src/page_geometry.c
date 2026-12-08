#include "page_geometry.h"
#include "integer_ratio.h"
#include <stdlib.h>
#include <string.h>

litryn_result litryn_page_materialize(const litryn_page_spec *spec, litryn_page_box *out)
{
    if (!spec || !out || !spec->present)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_page_spec_validate(spec);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_layout_unit v[LITRYN_PAGE_PROPERTY_COUNT];
    for (size_t i = 0; i < LITRYN_PAGE_PROPERTY_COUNT; ++i)
    {
        litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = spec->values[i]};
        if (!litryn_quantity_is_valid(q) || q.as.length.em.numerator ||
            q.as.length.absolute.negative)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!q.as.length.absolute.numerator)
        {
            v[i] = 0;
        }
        else
        {
            litryn_result s = litryn_layout_from_length(spec->values[i], &v[i]);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
    if (v[LITRYN_PAGE_RIGHT] >= v[LITRYN_PAGE_WIDTH] ||
        v[LITRYN_PAGE_BOTTOM] >= v[LITRYN_PAGE_HEIGHT])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_page_box p = {.paper_width = v[LITRYN_PAGE_WIDTH],
                         .paper_height = v[LITRYN_PAGE_HEIGHT],
                         .body_left = v[LITRYN_PAGE_LEFT],
                         .body_top = v[LITRYN_PAGE_TOP],
                         .body_right = v[LITRYN_PAGE_WIDTH] - v[LITRYN_PAGE_RIGHT],
                         .body_bottom = v[LITRYN_PAGE_HEIGHT] - v[LITRYN_PAGE_BOTTOM],
                         .source_page = true};
    if (p.body_left >= p.body_right || p.body_top >= p.body_bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = p;
    return LITRYN_OK;
}

litryn_result litryn_publishing_page_materialize(const litryn_publishing_page *page,
                                                 litryn_page_box *out)
{
    if (!page)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_page_spec spec = {.present = true};
    spec.values[LITRYN_PAGE_WIDTH] = page->width;
    spec.values[LITRYN_PAGE_HEIGHT] = page->height;
    /* A fixed page has no margins of its own: frames carry their coordinates. */
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    spec.values[LITRYN_PAGE_TOP] = zero;
    spec.values[LITRYN_PAGE_RIGHT] = zero;
    spec.values[LITRYN_PAGE_BOTTOM] = zero;
    spec.values[LITRYN_PAGE_LEFT] = zero;
    return litryn_page_materialize(&spec, out);
}

static litryn_result exact_binary(litryn_quantity left, litryn_quantity right,
                                  litryn_authored_operator op, litryn_quantity *out)
{
    litryn_quantity_outcome outcome;
    litryn_result result = litryn_quantity_binary(left, right, op, &outcome, out);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (outcome == LITRYN_QUANTITY_OVERFLOW)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return outcome == LITRYN_QUANTITY_EVALUATED ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result coordinate(litryn_quantity q, litryn_layout_unit *out)
{
    if (q.kind != LITRYN_QUANTITY_LENGTH || !litryn_quantity_is_valid(q) ||
        q.as.length.absolute.negative || q.as.length.em.numerator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!q.as.length.absolute.numerator)
    {
        *out = 0;
        return LITRYN_OK;
    }
    return litryn_layout_from_length(q.as.length, out);
}

litryn_result litryn_publishing_region_materialize(const litryn_publishing *model, size_t frame,
                                                   size_t first, size_t columns,
                                                   litryn_layout_unit measure, bool from_right,
                                                   litryn_layout_unit top,
                                                   litryn_layout_unit extent,
                                                   litryn_publishing_column_box *out)
{
    if (!out || !columns || columns > SIZE_MAX - first || measure <= 0 || top < 0 || extent <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_column_box start, end;
    litryn_result r = litryn_publishing_column_materialize(model, frame, first, &start);
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_column_materialize(model, frame, first + columns - 1, &end);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_publishing_column_box box = start;
    box.left = from_right ? end.right - measure : start.left;
    box.right = from_right ? end.right : start.left + measure;
    if (box.left < start.left || box.right > end.right || top > start.bottom - start.top ||
        extent > start.bottom - start.top - top)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    box.top = start.top + top;
    box.bottom = box.top + extent;
    *out = box;
    return LITRYN_OK;
}

litryn_result litryn_publishing_column_width(const litryn_publishing *model, size_t frame,
                                             litryn_quantity *out)
{
    litryn_publishing_view view;
    if (!model || !out || litryn_publishing_get(model, &view) != LITRYN_OK ||
        frame >= view.frame_count || !view.frames[frame].columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *f = &view.frames[frame];
    litryn_quantity q[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        q[i] = (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = f->lengths[i]};
    }
    litryn_quantity scalar = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {2, 1, false}};
    litryn_quantity used, width;
    litryn_result r =
        exact_binary(q[LITRYN_PUBLISHING_INSET], scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &used);
    if (r == LITRYN_OK)
    {
        r = exact_binary(q[LITRYN_PUBLISHING_WIDTH], used, LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                         &width);
    }
    scalar.as.scalar.numerator = f->columns - 1;
    if (r == LITRYN_OK)
    {
        r = exact_binary(q[LITRYN_PUBLISHING_GUTTER], scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                         &used);
    }
    if (r == LITRYN_OK)
    {
        r = exact_binary(width, used, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &width);
    }
    scalar.as.scalar.numerator = f->columns;
    if (r == LITRYN_OK)
    {
        r = exact_binary(width, scalar, LITRYN_AUTHORED_OPERATOR_DIVIDE, &width);
    }
    if (r == LITRYN_OK)
    {
        *out = width;
    }
    return r;
}

litryn_result litryn_publishing_column_materialize(const litryn_publishing *model, size_t frame,
                                                   size_t column, litryn_publishing_column_box *out)
{
    if (!model || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
#define EXACT(call) \
    do \
    { \
        litryn_result result_ = (call); \
        if (result_ != LITRYN_OK) \
            return result_; \
    } while (0)
    litryn_publishing_view view;
    EXACT(litryn_publishing_get(model, &view));
    if (frame >= view.frame_count || column >= view.frames[frame].columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *f = &view.frames[frame];
    litryn_quantity q[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        q[i] = (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = f->lengths[i]};
    }
    litryn_quantity scalar = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {2, 1, false}};
    litryn_quantity used;
    litryn_quantity width;
    litryn_quantity step;
    litryn_quantity left;
    litryn_quantity top;
    litryn_quantity right;
    litryn_quantity bottom;
    EXACT(
        exact_binary(q[LITRYN_PUBLISHING_INSET], scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &used));
    EXACT(
        exact_binary(q[LITRYN_PUBLISHING_WIDTH], used, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &width));
    scalar.as.scalar.numerator = f->columns - 1;
    EXACT(exact_binary(q[LITRYN_PUBLISHING_GUTTER], scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                       &used));
    EXACT(exact_binary(width, used, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &width));
    scalar.as.scalar.numerator = f->columns;
    EXACT(exact_binary(width, scalar, LITRYN_AUTHORED_OPERATOR_DIVIDE, &width));
    EXACT(exact_binary(q[LITRYN_PUBLISHING_X], q[LITRYN_PUBLISHING_INSET],
                       LITRYN_AUTHORED_OPERATOR_ADD, &left));
    if (column)
    {
        /* Column zero has no offset. An unused gutter must not introduce an
         * overflowing intermediate for an otherwise representable box. */
        EXACT(
            exact_binary(width, q[LITRYN_PUBLISHING_GUTTER], LITRYN_AUTHORED_OPERATOR_ADD, &step));
        scalar.as.scalar.numerator = column;
        EXACT(exact_binary(step, scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &used));
        EXACT(exact_binary(left, used, LITRYN_AUTHORED_OPERATOR_ADD, &left));
    }
    EXACT(exact_binary(left, width, LITRYN_AUTHORED_OPERATOR_ADD, &right));
    EXACT(exact_binary(q[LITRYN_PUBLISHING_Y], q[LITRYN_PUBLISHING_INSET],
                       LITRYN_AUTHORED_OPERATOR_ADD, &top));
    EXACT(exact_binary(q[LITRYN_PUBLISHING_Y], q[LITRYN_PUBLISHING_HEIGHT],
                       LITRYN_AUTHORED_OPERATOR_ADD, &bottom));
    EXACT(exact_binary(bottom, q[LITRYN_PUBLISHING_INSET], LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                       &bottom));
    litryn_publishing_column_box box = {.frame = frame,
                                        .page = f->page,
                                        .column = column,
                                        .side = f->page < view.page_count ? view.pages[f->page].side
                                                                          : 0};
    EXACT(coordinate(left, &box.left));
    EXACT(coordinate(right, &box.right));
    if (f->column_balance)
    {
        /* Balanced columns share one measure, which balancing needs to move a line between them
         * unchanged: the column width rounded once, rather than each edge. */
        litryn_layout_unit measure;
        EXACT(coordinate(width, &measure));
        if (measure > INT64_MAX - box.left)
        {
            return LITRYN_ERROR_LIMIT;
        }
        box.right = box.left + measure;
    }
    EXACT(coordinate(top, &box.top));
    EXACT(coordinate(bottom, &box.bottom));
    if (f->shaped)
    {
        /* A shaped frame's box is its outline's bounds where its origin stands (LANGUAGE_12 §5):
         * x and y place the origin, the bounds start shape_box from it. */
        const int64_t dx = f->shape_box[0], dy = f->shape_box[1];
        if ((dx > 0 && (box.left > INT64_MAX - dx || box.right > INT64_MAX - dx)) ||
            (dx < 0 && (box.left < INT64_MIN - dx || box.right < INT64_MIN - dx)) ||
            (dy > 0 && (box.top > INT64_MAX - dy || box.bottom > INT64_MAX - dy)) ||
            (dy < 0 && (box.top < INT64_MIN - dy || box.bottom < INT64_MIN - dy)))
        {
            return LITRYN_ERROR_LIMIT;
        }
        box.left += dx;
        box.right += dx;
        box.top += dy;
        box.bottom += dy;
        if (f->along)
        {
            /* A path frame's one line, unbent (STATUS "Text on a path"): from its bounds' top
             * left, its reach wide and LITRYN_PUBLISHING_ALONG_EXTENT high. */
            const int64_t measure = f->along_end - f->along_start;
            if (measure <= 0 || box.left > INT64_MAX - measure ||
                box.top > INT64_MAX - LITRYN_PUBLISHING_ALONG_EXTENT)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            box.right = box.left + measure;
            box.bottom = box.top + LITRYN_PUBLISHING_ALONG_EXTENT;
        }
    }
    if (box.left >= box.right || box.top >= box.bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = box;
    return LITRYN_OK;
#undef EXACT
}

static litryn_result signed_coordinate(litryn_quantity q, litryn_layout_unit *out)
{
    if (q.kind != LITRYN_QUANTITY_LENGTH || !litryn_quantity_is_valid(q) ||
        q.as.length.em.numerator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool negative = q.as.length.absolute.negative;
    q.as.length.absolute.negative = false;
    litryn_layout_unit value;
    litryn_result result = coordinate(q, &value);
    if (result == LITRYN_OK)
    {
        *out = negative ? -value : value;
    }
    return result;
}

litryn_result litryn_publishing_graphic_materialize(const litryn_publishing_graphic *g,
                                                    litryn_publishing_graphic_box *out)
{
    if (!g || !out || g->kind > LITRYN_PUBLISHING_ELLIPSE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
#define GRAPHIC_TRY(call) \
    do \
    { \
        litryn_result r_ = (call); \
        if (r_ != LITRYN_OK) \
        { \
            return r_; \
        } \
    } while (0)
    const bool line = g->kind == LITRYN_PUBLISHING_LINE;
    litryn_layout_unit positions[4];
    for (size_t i = 0; i < 2; ++i)
    {
        /* A box's far edge is its start plus its size, a line's end its start plus its `to:`,
         * summed exactly. */
        const litryn_quantity start = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = g->lengths[i]};
        const litryn_quantity second = {.kind = LITRYN_QUANTITY_LENGTH,
                                        .as.length = g->lengths[i + 2]};
        if (!litryn_quantity_is_valid(second) || second.as.length.em.numerator ||
            (!line && (second.as.length.absolute.negative || !second.as.length.absolute.numerator)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_quantity end;
        GRAPHIC_TRY(exact_binary(start, second, LITRYN_AUTHORED_OPERATOR_ADD, &end));
        GRAPHIC_TRY(signed_coordinate(start, &positions[i]));
        GRAPHIC_TRY(signed_coordinate(end, &positions[i + 2]));
    }
    litryn_layout_unit stroke = 0;
    if (line || (g->paints & LITRYN_PUBLISHING_STROKED))
    {
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = g->lengths[4]};
        GRAPHIC_TRY(coordinate(q, &stroke));
        if (!stroke)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (line ? positions[0] == positions[2] && positions[1] == positions[3]
             : positions[0] >= positions[2] || positions[1] >= positions[3])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_graphic_box box = {positions[0], positions[1], positions[2],
                                         positions[3], stroke,       {0, 0, 0, 0}};
    if (g->kind == LITRYN_PUBLISHING_RECTANGLE && g->corner.form)
    {
        for (size_t k = 0; k < 4; ++k)
        {
            const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length = g->corner.radius[k]};
            GRAPHIC_TRY(coordinate(q, &box.corner[k]));
        }
        litryn_path_corners_clamp(box.right - box.left, box.bottom - box.top, box.corner);
    }
    *out = box;
    return LITRYN_OK;
#undef GRAPHIC_TRY
}

litryn_result litryn_publishing_edges_materialize(const litryn_publishing_graphic *g,
                                                  const litryn_publishing_stroke_edges *edges,
                                                  litryn_publishing_edge_box *out)
{
    if (!g || !edges || !out || g->kind != LITRYN_PUBLISHING_RECTANGLE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
#define EDGE_TRY(call) \
    do \
    { \
        litryn_result r_ = (call); \
        if (r_ != LITRYN_OK) \
        { \
            return r_; \
        } \
    } while (0)
    litryn_publishing_edge_box box = {0};
    const litryn_quantity half = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {1, 2, false}};
    for (size_t k = 0; k < 4; ++k)
    {
        const litryn_line_value *line = &edges->edge[k].line;
        if (!(edges->written & (1u << k)) || !line->painted)
        {
            continue;
        }
        const litryn_quantity width = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = line->width};
        EDGE_TRY(coordinate(width, &box.stroke[k]));
        if (!box.stroke[k])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The box's edge: its x or y, plus its width or height for the right and bottom. */
        const size_t axis = k % 2 ? 0 : 1;
        litryn_quantity at = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = g->lengths[axis]};
        if (k == 1 || k == 2)
        {
            const litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH,
                                          .as.length = g->lengths[axis + 2]};
            EDGE_TRY(exact_binary(at, size, LITRYN_AUTHORED_OPERATOR_ADD, &at));
        }
        if (line->align != LITRYN_LINE_ALIGN_CENTER)
        {
            /* Half the width, into the box (down from the top, left from the right, up from the
             * bottom, right from the left) when inside, the other way when outside. */
            const bool forward = (k == 0 || k == 3) == (line->align == LITRYN_LINE_ALIGN_INSIDE);
            litryn_quantity shift;
            EDGE_TRY(exact_binary(width, half, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &shift));
            EDGE_TRY(exact_binary(
                at, shift,
                forward ? LITRYN_AUTHORED_OPERATOR_ADD : LITRYN_AUTHORED_OPERATOR_SUBTRACT, &at));
        }
        EDGE_TRY(signed_coordinate(at, &box.at[k]));
        box.painted |= 1u << k;
    }
    *out = box;
    return LITRYN_OK;
#undef EDGE_TRY
}

#define IMAGE_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* `start` and `size` per axis, exactly, as one rounding each end: the frame `box` from the
 * origin `origin`, and the image's rectangle, clipped to the frame when `clip`. */
static litryn_result image_box(const litryn_quantity origin[2], const litryn_quantity box[2],
                               const litryn_quantity start[2], const litryn_quantity size[2],
                               bool clip, litryn_publishing_image_box *out)
{
    litryn_publishing_image_box result = {.visible = true};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity frame_end;
        litryn_quantity image_end;
        IMAGE_TRY(exact_binary(origin[axis], box[axis], LITRYN_AUTHORED_OPERATOR_ADD, &frame_end));
        IMAGE_TRY(exact_binary(start[axis], size[axis], LITRYN_AUTHORED_OPERATOR_ADD, &image_end));
        IMAGE_TRY(signed_coordinate(origin[axis], &result.frame[axis]));
        IMAGE_TRY(signed_coordinate(frame_end, &result.frame[axis + 2]));
        IMAGE_TRY(signed_coordinate(start[axis], &result.image[axis]));
        IMAGE_TRY(signed_coordinate(image_end, &result.image[axis + 2]));
        if (result.image[axis] >= result.image[axis + 2] ||
            result.frame[axis] >= result.frame[axis + 2])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Later output widths must remain representable without signed overflow. */
        if (result.image[axis] < 0 && result.image[axis + 2] > INT64_MAX + result.image[axis])
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    memcpy(result.clip, result.image, sizeof(result.clip));
    for (size_t axis = 0; clip && axis < 2; ++axis)
    {
        if (result.frame[axis] > result.clip[axis])
        {
            result.clip[axis] = result.frame[axis];
        }
        if (result.frame[axis + 2] < result.clip[axis + 2])
        {
            result.clip[axis + 2] = result.frame[axis + 2];
        }
        if (result.clip[axis] >= result.clip[axis + 2])
        {
            result.visible = false;
        }
    }
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_publishing_image_materialize(const litryn_publishing_image *image,
                                                  const litryn_publishing_resource *file,
                                                  litryn_publishing_image_box *out)
{
    if (!image || !file || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity_length placed[2];
    IMAGE_TRY(litryn_publishing_image_size(image, file, placed));
    litryn_quantity start[2];
    litryn_quantity size[2];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        start[axis] =
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = image->lengths[axis]};
        size[axis] = (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = placed[axis]};
    }
    return image_box(start, size, start, size, false, out);
}

litryn_result litryn_publishing_picture_materialize(const litryn_quantity_length box[2],
                                                    const litryn_publishing_resource *file,
                                                    litryn_publishing_image_fit fit,
                                                    unsigned content_align, bool clip,
                                                    litryn_publishing_image_box *out)
{
    if (!box || !file || !out || fit > LITRYN_PUBLISHING_FIT_STRETCH || content_align > 8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_quantity zero = {.kind = LITRYN_QUANTITY_LENGTH,
                                  .as.length = {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    const litryn_quantity origin[2] = {zero, zero};
    litryn_quantity frame[2];
    litryn_quantity natural[2];
    litryn_quantity scales[2];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        frame[axis] = (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = box[axis]};
        natural[axis] =
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = file->natural[axis]};
        IMAGE_TRY(exact_binary(frame[axis], natural[axis], LITRYN_AUTHORED_OPERATOR_DIVIDE,
                               &scales[axis]));
    }
    litryn_quantity start[2] = {zero, zero};
    litryn_quantity size[2] = {natural[0], natural[1]};
    if (fit == LITRYN_PUBLISHING_FIT_STRETCH)
    {
        size[0] = frame[0];
        size[1] = frame[1];
    }
    else if (fit != LITRYN_PUBLISHING_FIT_NONE)
    {
        litryn_quantity_order order;
        IMAGE_TRY(litryn_quantity_compare(scales[0], scales[1], &order));
        if (order.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool cover = fit == LITRYN_PUBLISHING_FIT_COVER;
        const litryn_quantity scale = scales[(cover ? order.order < 0 : order.order > 0) ? 1 : 0];
        /* Content-align shares out the free space: none, half or all of it before. */
        static const litryn_quantity_rational shares[3] = {
            {0, 1, false}, {1, 2, false}, {1, 1, false}};
        const unsigned position[2] = {content_align % 3u, content_align / 3u};
        for (size_t axis = 0; axis < 2; ++axis)
        {
            litryn_quantity free_space;
            const litryn_quantity share = {.kind = LITRYN_QUANTITY_SCALAR,
                                           .as.scalar = shares[position[axis]]};
            IMAGE_TRY(
                exact_binary(scale, natural[axis], LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size[axis]));
            IMAGE_TRY(exact_binary(frame[axis], size[axis], LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                                   &free_space));
            IMAGE_TRY(
                exact_binary(free_space, share, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &start[axis]));
        }
    }
    return image_box(origin, frame, start, size, clip, out);
#undef IMAGE_TRY
}

/* One wrap's page box (LANGUAGE_12 §5): `box` (left, top, right, bottom) through `world`,
 * axis-aligned. */
static litryn_result wrap_box(const litryn_affine *world, const litryn_layout_unit box[4],
                              litryn_layout_unit out[4])
{
    out[0] = out[1] = INT64_MAX;
    out[2] = out[3] = INT64_MIN;
    for (size_t k = 0; k < 4; ++k)
    {
        int64_t x, y;
        const litryn_result r =
            litryn_affine_apply(world, box[k & 1u ? 2 : 0], box[k & 2u ? 3 : 1], &x, &y);
        if (r != LITRYN_OK)
        {
            return r;
        }
        out[0] = x < out[0] ? x : out[0];
        out[1] = y < out[1] ? y : out[1];
        out[2] = x > out[2] ? x : out[2];
        out[3] = y > out[3] ? y : out[3];
    }
    return LITRYN_OK;
}

/* A wrap's visible box (LANGUAGE_12 §12 "Wrap": `bounds` is the box after clipping): `box`, in
 * page coordinates, kept within the bounds of group `up`'s clip, if it has one, through the group's
 * own map (`world`: a clip is in the group's coordinates, outside its fit, as paint's scope opens
 * it) and `to_page` (page from its owner's coordinates). Upright, so under a turned clip a
 * superset of what shows. A clip with no outline clips everything, and so does one the box only
 * touches: `*hidden`. A mask does not narrow it. */
static litryn_result wrap_clip(const litryn_publishing_view *m, size_t up,
                               const litryn_affine *to_page, litryn_layout_unit box[4],
                               bool *hidden)
{
    const size_t clip = m->nodes[up].effect.clip;
    if (clip == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    if (clip >= m->shape_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    int64_t extent[4];
    if (!litryn_path_bounds(m->path_segments + m->shapes[clip].segments,
                            m->shapes[clip].segment_count, extent))
    {
        *hidden = true;
        return LITRYN_OK;
    }
    litryn_affine map;
    litryn_result r = litryn_affine_multiply(to_page, &m->nodes[up].world, &map);
    litryn_layout_unit seen[4];
    r = r == LITRYN_OK ? wrap_box(&map, extent, seen) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const bool extended = box[axis] < box[axis + 2];
        box[axis] = seen[axis] > box[axis] ? seen[axis] : box[axis];
        box[axis + 2] = seen[axis + 2] < box[axis + 2] ? seen[axis + 2] : box[axis + 2];
        /* A line along an axis keeps its zero extent; a box cut to an edge shows nothing. */
        if (box[axis] > box[axis + 2] || (extended && box[axis] == box[axis + 2]))
        {
            *hidden = true;
        }
    }
    return LITRYN_OK;
}

/* A use's inputs for one of its artwork's leaves (litryn_publishing_placement_override): its x, y,
 * width and height as that use gives them, as paint reads them. */
static void placed_lengths(const litryn_publishing_view *m,
                           const litryn_publishing_placement *placement, size_t node, unsigned side,
                           litryn_quantity_length lengths[4])
{
    for (size_t k = 0; placement && k < placement->override_count; ++k)
    {
        const litryn_publishing_placement_override *o =
            &m->placement_overrides[placement->first_override + k];
        for (size_t field = 0;
             o->target == node && litryn_publishing_override_on(o, side) && field < 4; ++field)
        {
            if (o->specified & (1u << field))
            {
                lengths[field] = o->lengths[field];
            }
        }
    }
}

/* x, y, width and height as a box (left, top, right, bottom): x and y signed, the size positive. */
static litryn_result sized_box(const litryn_quantity_length lengths[4], litryn_layout_unit box[4])
{
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < 4; ++k)
    {
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = lengths[k]};
        r = k < 2 ? signed_coordinate(q, &box[k]) : litryn_layout_from_length(lengths[k], &box[k]);
    }
    if (r == LITRYN_OK)
    {
        box[2] += box[0]; /* Within the grid's range plus a page coordinate. */
        box[3] += box[1];
    }
    return r;
}

/* A leaf's box in its own coordinates (W1, W2): a rectangle's, an ellipse's or an image's x, y
 * and size (an image's natural or written one); a line's from its start to its end, either way; a
 * path's or a drawn outline's end points and curves' extremes from its x and y; a frame's box. Its
 * stroke beyond the box is not counted. `placement` is the use whose artwork it is in, NULL on a
 * page. `*none` when it has no box: a path with no point, or a node that is no leaf. */
static litryn_result leaf_box(const litryn_publishing_view *m, size_t node,
                              const litryn_publishing_placement *placement, unsigned side,
                              litryn_layout_unit box[4], bool *none)
{
    const litryn_publishing_node *n = &m->nodes[node];
    *none = false;
    litryn_result r = LITRYN_OK;
    if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC && n->object < m->graphic_count)
    {
        litryn_publishing_graphic g = m->graphics[n->object];
        placed_lengths(m, placement, node, side, g.lengths);
        if (g.kind == LITRYN_PUBLISHING_PATH || g.shape != SIZE_MAX)
        {
            if (g.kind != LITRYN_PUBLISHING_PATH && g.shape >= m->shape_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t first =
                g.kind == LITRYN_PUBLISHING_PATH ? g.segments : m->shapes[g.shape].segments;
            const size_t count = g.kind == LITRYN_PUBLISHING_PATH
                                     ? g.segment_count
                                     : m->shapes[g.shape].segment_count;
            int64_t extent[4];
            if (!litryn_path_bounds(m->path_segments + first, count, extent))
            {
                *none = true; /* No point: nothing to wrap. */
                return LITRYN_OK;
            }
            for (size_t k = 0; r == LITRYN_OK && k < 4; ++k)
            {
                litryn_layout_unit origin;
                const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH,
                                           .as.length = g.lengths[k & 1u]};
                r = signed_coordinate(q, &origin);
                box[k] = extent[k] + origin; /* Within the grid's range plus a page coordinate. */
            }
            return r;
        }
        litryn_publishing_graphic_box b;
        r = litryn_publishing_graphic_materialize(&g, &b);
        box[0] = b.left < b.right ? b.left : b.right;
        box[1] = b.top < b.bottom ? b.top : b.bottom;
        box[2] = b.left < b.right ? b.right : b.left;
        box[3] = b.top < b.bottom ? b.bottom : b.top;
        return r;
    }
    if (n->kind == LITRYN_PUBLISHING_NODE_IMAGE && n->object < m->image_count)
    {
        litryn_publishing_image image = m->images[n->object];
        placed_lengths(m, placement, node, side, image.lengths);
        litryn_quantity_length size[2];
        r = image.resource < m->resource_count
                ? litryn_publishing_image_size(&image, &m->resources[image.resource], size)
                : LITRYN_ERROR_INVALID_ARGUMENT;
        const litryn_quantity_length lengths[4] = {image.lengths[0], image.lengths[1], size[0],
                                                   size[1]};
        return r == LITRYN_OK ? sized_box(lengths, box) : r;
    }
    if (n->kind == LITRYN_PUBLISHING_NODE_FRAME && n->object < m->frame_count)
    {
        return sized_box(m->frames[n->object].lengths + LITRYN_PUBLISHING_X, box);
    }
    if (n->kind == LITRYN_PUBLISHING_NODE_TEXT && n->object < m->furniture_count &&
        !m->furniture[n->object].area)
    {
        litryn_quantity_length lengths[4];
        memcpy(lengths, m->furniture[n->object].lengths, sizeof(lengths));
        placed_lengths(m, placement, node, side, lengths);
        return sized_box(lengths, box);
    }
    *none = true;
    return LITRYN_OK;
}

static void join_box(litryn_layout_unit into[4], bool *none, const litryn_layout_unit box[4])
{
    for (size_t axis = 0; axis < 2; ++axis)
    {
        into[axis] = *none || box[axis] < into[axis] ? box[axis] : into[axis];
        into[axis + 2] = *none || box[axis + 2] > into[axis + 2] ? box[axis + 2] : into[axis + 2];
    }
    *none = false;
}

/* What node `node` shows (LANGUAGE_12 §12, `bounds`), in page coordinates, upright: a leaf's box
 * through its transforms; a group's, the union of what its children show, within its own clip;
 * a use's, the union of what its artwork's top-level nodes show, through the use. `to_page` maps
 * its owner's coordinates to the page; `placement` is the use whose artwork it is in, NULL on a
 * page. `*none` when nothing of it shows. */
static litryn_result shown_box(const litryn_publishing_view *m, size_t node,
                               const litryn_affine *to_page,
                               const litryn_publishing_placement *placement, unsigned side,
                               unsigned depth, litryn_layout_unit out[4], bool *none)
{
    *none = true;
    if (node >= m->node_count || depth > 2 * LITRYN_PUBLISHING_GROUP_DEPTH)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_publishing_node *n = &m->nodes[node];
    litryn_result r = LITRYN_OK;
    if (n->kind == LITRYN_PUBLISHING_NODE_GROUP)
    {
        for (size_t k = node + 1; r == LITRYN_OK && k < n->end && k < m->node_count;
             k = m->nodes[k].end)
        {
            litryn_layout_unit seen[4];
            bool empty;
            r = shown_box(m, k, to_page, placement, side, depth + 1, seen, &empty);
            if (r == LITRYN_OK && !empty)
            {
                join_box(out, none, seen);
            }
            if (m->nodes[k].end <= k)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        bool hidden = false;
        r = r == LITRYN_OK && !*none ? wrap_clip(m, node, to_page, out, &hidden) : r;
        *none = *none || hidden;
        return r;
    }
    litryn_affine map;
    r = litryn_affine_multiply(to_page, &n->content, &map);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (n->kind == LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        if (n->object >= m->placement_count || m->placements[n->object].artwork >= m->owner_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_publishing_placement *use = &m->placements[n->object];
        const litryn_publishing_owner *artwork = &m->owners[use->artwork];
        for (size_t k = artwork->first;
             r == LITRYN_OK && k < artwork->end && k<m->node_count; k = m->nodes[k].end> k
                 ? m->nodes[k].end
                 : artwork->end)
        {
            litryn_layout_unit seen[4];
            bool empty;
            r = shown_box(m, k, &map, use, side, depth + 1, seen, &empty);
            if (r == LITRYN_OK && !empty)
            {
                join_box(out, none, seen);
            }
        }
        return r;
    }
    litryn_layout_unit box[4];
    r = leaf_box(m, node, placement, side, box, none);
    return r == LITRYN_OK && !*none ? wrap_box(&map, box, out) : r;
}

/* The wrap of node `node`, if it has one: a drawn shape's or an image's own, a group's, a
 * use's or a decoration's. */
static const litryn_publishing_wrap *node_wrap(const litryn_publishing_view *m, size_t node)
{
    const litryn_publishing_node *n = &m->nodes[node];
    switch (n->kind)
    {
        case LITRYN_PUBLISHING_NODE_GRAPHIC:
            return n->object < m->graphic_count ? &m->graphics[n->object].wrap : NULL;
        case LITRYN_PUBLISHING_NODE_IMAGE:
            return n->object < m->image_count ? &m->images[n->object].wrap : NULL;
        case LITRYN_PUBLISHING_NODE_GROUP:
        case LITRYN_PUBLISHING_NODE_INSTANCE:
            return &n->wrap;
        default:
            return NULL;
    }
}

/* Whether a page's tree node stands on page `page`: a decoration (an instance with no use of its
 * own) on the pages its owner's `decorations:` key gives it, as paint places it (`decoration_on`,
 * publishing.c), any other node on its own page. A node inside an artwork stands on no page. */
static bool node_placed(const litryn_publishing_view *m, size_t node, size_t page)
{
    size_t top = node;
    while (m->nodes[top].parent < m->node_count)
    {
        top = m->nodes[top].parent;
    }
    const litryn_publishing_node *t = &m->nodes[top];
    const litryn_publishing_page *p = &m->pages[page];
    if (t->owner >= m->owner_count)
    {
        return false;
    }
    if (t->kind == LITRYN_PUBLISHING_NODE_INSTANCE && t->object < m->placement_count &&
        !m->placements[t->object].use)
    {
        const unsigned class_bit = (p->occurrence == 1 ? 0u : 3u) + p->side;
        return ((t->on >> class_bit) & 1u) && (t->owner == p->owner || t->owner == p->decorated);
    }
    return m->owners[t->owner].kind == LITRYN_PUBLISHING_OWNER_PAGE &&
           !strcmp(m->owners[t->owner].id, p->id);
}

/* One use (or decoration) whose artwork a wrap stands in, outermost first: its node, and the page
 * from its artwork's coordinates. */
typedef struct wrap_level
{
    size_t use;
    litryn_affine map;
} wrap_level;

#define WRAP_LEVELS (2u * LITRYN_PUBLISHING_GROUP_DEPTH + 1u)

/* Whether anything inside the artwork placement `use` places has a wrap, through nested uses: a
 * walk descends only where one does, so artworks with none cost nothing and nest as deep as paint
 * takes them. Past `budget` levels it answers yes, and the walk then refuses at its bound. */
static bool wraps_inside(const litryn_publishing_view *m, size_t use, unsigned budget)
{
    if (!budget || use >= m->placement_count || m->placements[use].artwork >= m->owner_count)
    {
        return true;
    }
    const litryn_publishing_owner *artwork = &m->owners[m->placements[use].artwork];
    for (size_t k = artwork->first; k < artwork->end && k < m->node_count; ++k)
    {
        const litryn_publishing_wrap *wrap = node_wrap(m, k);
        if ((wrap && wrap->kind) || (m->nodes[k].kind == LITRYN_PUBLISHING_NODE_INSTANCE &&
                                     wraps_inside(m, m->nodes[k].object, budget - 1)))
        {
            return true;
        }
    }
    return false;
}

/* What one column's wraps are read against (litryn_publishing_wraps). */
typedef struct wrap_reader
{
    const litryn_publishing_view *m;
    size_t page, holder, text; /* text: an instance frame's artwork text node, else SIZE_MAX. */
    litryn_publishing_column_box c;
    litryn_affine to_frame, from_page;
    bool moved, inverted;
    litryn_publishing_wrap_block *out;
    size_t capacity, *count;
} wrap_reader;

/* Keeps `box` (page coordinates) within the clips above `node` in its artwork or page, then above
 * each use it stands in, innermost first. */
static litryn_result level_clips(const litryn_publishing_view *m, size_t node,
                                 const wrap_level *levels, size_t depth, litryn_layout_unit box[4],
                                 bool *hidden)
{
    const litryn_affine page_map = litryn_affine_identity();
    litryn_result r = LITRYN_OK;
    for (size_t d = depth + 1; r == LITRYN_OK && !*hidden && d-- > 0;)
    {
        const size_t from = d == depth ? node : levels[d].use;
        const litryn_affine *map = d ? &levels[d - 1].map : &page_map;
        for (size_t up = m->nodes[from].parent; r == LITRYN_OK && !*hidden && up < m->node_count;
             up = m->nodes[up].parent)
        {
            r = wrap_clip(m, up, map, box, hidden);
        }
    }
    return r;
}

/* One wrap's block in the reader's column: `placed` its visible box in page coordinates. */
static litryn_result wrap_block(wrap_reader *w, const litryn_publishing_wrap *wrap,
                                litryn_layout_unit placed[4])
{
    const litryn_publishing_column_box *c = &w->c;
    litryn_result r = LITRYN_OK;
    if (wrap->kind == LITRYN_PUBLISHING_WRAP_OUTLINE)
    {
        return LITRYN_OK; /* Its outline's room, not a block (litryn_publishing_wrap_outlines). */
    }
    if (w->moved)
    {
        if (!w->inverted)
        {
            r = litryn_affine_invert(&w->to_frame, &w->from_page);
            w->inverted = r == LITRYN_OK;
        }
        const litryn_layout_unit seen[4] = {placed[0], placed[1], placed[2], placed[3]};
        r = r == LITRYN_OK ? wrap_box(&w->from_page, seen, placed) : r;
    }
    /* Its gap: inside and outside by the page's side, as margins are. */
    const unsigned char side = w->m->pages[w->page].side;
    litryn_layout_unit gap[4] = {0, 0, 0, 0};
    for (size_t e = 0; r == LITRYN_OK && e < 6; ++e)
    {
        if (!((wrap->gap.set >> e) & 1u))
        {
            continue;
        }
        size_t edge = e;
        if (e >= 4)
        {
            const bool inside = e == 4;
            edge = (side == LITRYN_PUBLISHING_SIDE_LEFT) == inside ? 1 : 3;
        }
        /* A zero gap is none (the length reader takes no zero). */
        r = wrap->gap.v[e].absolute.numerator
                ? litryn_layout_from_length(wrap->gap.v[e], &gap[edge])
                : LITRYN_OK;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_layout_unit width = c->right - c->left;
    /* In the column's coordinates. */
    const litryn_layout_unit top = placed[1] - gap[0] - c->top;
    const litryn_layout_unit bottom = placed[3] + gap[2] - c->top;
    const litryn_layout_unit left = placed[0] - gap[3] - c->left;
    const litryn_layout_unit right = placed[2] + gap[1] - c->left;
    if (right <= 0 || left >= width || bottom <= 0 || top >= c->bottom - c->top || top >= bottom ||
        left >= right)
    {
        return LITRYN_OK; /* It misses the column, or blocks nothing (a line along an axis). */
    }
    litryn_publishing_wrap_block block = {.top = top, .bottom = bottom, .left = 0, .right = width};
    if (wrap->kind == LITRYN_PUBLISHING_WRAP_JUMP_COLUMN)
    {
        block.column = true;
    }
    else if (wrap->kind == LITRYN_PUBLISHING_WRAP_BOUNDS)
    {
        unsigned char keep = wrap->side;
        if (keep == LITRYN_PUBLISHING_WRAP_TOWARDS_SPINE ||
            keep == LITRYN_PUBLISHING_WRAP_AWAY_FROM_SPINE)
        {
            /* A right page's spine is on its left. */
            const bool towards = keep == LITRYN_PUBLISHING_WRAP_TOWARDS_SPINE;
            keep = (side == LITRYN_PUBLISHING_SIDE_RIGHT) == towards ? LITRYN_PUBLISHING_WRAP_LEFT
                                                                     : LITRYN_PUBLISHING_WRAP_RIGHT;
        }
        if (keep == LITRYN_PUBLISHING_WRAP_BOTH)
        {
            /* Text on both sides: it blocks only its own box (STATUS "Text wrap"). */
            block.left = left > 0 ? left : 0;
            block.right = right < width ? right : width;
        }
        else if (keep == LITRYN_PUBLISHING_WRAP_LARGEST)
        {
            keep =
                width - right > left ? LITRYN_PUBLISHING_WRAP_RIGHT : LITRYN_PUBLISHING_WRAP_LEFT;
        }
        if (keep == LITRYN_PUBLISHING_WRAP_LEFT)
        {
            block.left = left > 0 ? left : 0;
        }
        else if (keep == LITRYN_PUBLISHING_WRAP_RIGHT)
        {
            block.right = right < width ? right : width;
        }
    }
    if (*w->count < w->capacity)
    {
        w->out[*w->count] = block;
    }
    ++*w->count;
    return LITRYN_OK;
}

/* The wraps inside the artwork of use `levels[depth - 1].use` (W2e, STATUS "Text wrap"): every
 * drawn shape, image, group and nested use in it with a wrap, what it shows there through the
 * use's map and each use's inputs, within the clips above it in the artwork and above each use it
 * stands in, in the artwork's node order; a nested use's artwork next, at its place. A group
 * never reaches a frame of this use's own text inside it. */
static litryn_result artwork_wraps(wrap_reader *w, wrap_level *levels, size_t depth)
{
    const litryn_publishing_view *m = w->m;
    const size_t use = levels[depth - 1].use;
    const litryn_publishing_placement *placement = &m->placements[m->nodes[use].object];
    if (placement->artwork >= m->owner_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_owner *artwork = &m->owners[placement->artwork];
    litryn_result r = LITRYN_OK;
    for (size_t k = artwork->first; r == LITRYN_OK && k < artwork->end && k < m->node_count; ++k)
    {
        const litryn_publishing_node *n = &m->nodes[k];
        const litryn_publishing_wrap *wrap = node_wrap(m, k);
        if (wrap && wrap->kind &&
            !(depth == 1 && w->holder == use && w->text >= k && w->text < n->end))
        {
            litryn_layout_unit placed[4];
            bool hidden = false;
            r = shown_box(m, k, &levels[depth - 1].map, placement, m->pages[w->page].side, 0,
                          placed, &hidden);
            r = r == LITRYN_OK && !hidden ? level_clips(m, k, levels, depth, placed, &hidden) : r;
            r = r == LITRYN_OK && !hidden ? wrap_block(w, wrap, placed) : r;
        }
        if (r == LITRYN_OK && n->kind == LITRYN_PUBLISHING_NODE_INSTANCE &&
            wraps_inside(m, n->object, WRAP_LEVELS - (unsigned)depth))
        {
            if (depth >= WRAP_LEVELS || n->object >= m->placement_count)
            {
                return LITRYN_ERROR_LIMIT;
            }
            levels[depth].use = k;
            r = litryn_affine_multiply(&levels[depth - 1].map, &n->content, &levels[depth].map);
            r = r == LITRYN_OK ? artwork_wraps(w, levels, depth + 1) : r;
        }
    }
    return r;
}

/* The reader of the wraps reaching column `column` of `frame`: its page, its holder node and the
 * map from its own coordinates to the page's. `*none` when no wrap reaches it: a frame with
 * `wrap-ignore: true`, a path frame (STATUS "Text on a path"), an auto-size frame's provisional
 * box, a frame on no page. */
static litryn_result wrap_open(const litryn_publishing *p, size_t frame, size_t column,
                               const litryn_publishing_view *m, wrap_reader *w, bool *none)
{
    *none = true;
    if (frame >= m->frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (m->frames[frame].wrap_ignore || m->frames[frame].along ||
        (m->frames[frame].grow && !m->frames[frame].grow_measured))
    {
        /* An auto-size frame's provisional box reaches wraps its text never meets (STATUS "Frame
         * alignment and growth"): its measured one is checked in text layout. */
        return LITRYN_OK;
    }
    w->m = m;
    w->page = m->frames[frame].page;
    w->holder = m->frames[frame].node;
    w->text = SIZE_MAX;
    litryn_result r = litryn_publishing_column_materialize(p, frame, column, &w->c);
    if (r != LITRYN_OK || w->page >= m->page_count)
    {
        return r;
    }
    const size_t holder = w->holder;
    /* The frame's own coordinates, where its columns stand, from the page's: a frame in a group
     * stands in its group's coordinates, a use's text in its artwork's text node's through the
     * use. Inverted only once a wrap reaches it. */
    w->to_frame = holder < m->node_count ? m->nodes[holder].world : litryn_affine_identity();
    const size_t instance = m->frames[frame].instance;
    if (instance && instance <= m->instance_count && holder < m->node_count &&
        m->instances[instance - 1].resolved.node < m->node_count)
    {
        w->text = m->instances[instance - 1].resolved.node;
        r = litryn_affine_multiply(&m->nodes[holder].content, &m->nodes[w->text].world,
                                   &w->to_frame);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    w->moved = !litryn_affine_is_identity(&w->to_frame);
    *none = false;
    return LITRYN_OK;
}

litryn_result litryn_publishing_wraps(const litryn_publishing *p, size_t frame, size_t column,
                                      litryn_publishing_wrap_block *out, size_t capacity,
                                      size_t *count)
{
    if (!p || !count || (capacity && !out))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    litryn_publishing_view m;
    litryn_result r = litryn_publishing_get(p, &m);
    if (r != LITRYN_OK)
    {
        return r;
    }
    wrap_reader w = {.out = out, .capacity = capacity, .count = count};
    bool none = true;
    r = wrap_open(p, frame, column, &m, &w, &none);
    if (r != LITRYN_OK || none)
    {
        return r;
    }
    const size_t page = w.page, holder = w.holder;
    const litryn_affine page_map = litryn_affine_identity();
    /* Each drawn shape and image with a wrap (W1, W2a), then each group, use and decoration with
     * one (W2c, W2d, W2e). */
    for (size_t at = 0; at < m.graphic_count + m.image_count + m.node_count; ++at)
    {
        const bool graphic = at < m.graphic_count;
        const bool image = !graphic && at < m.graphic_count + m.image_count;
        const size_t node = graphic ? m.graphics[at].node
                            : image ? m.images[at - m.graphic_count].node
                                    : at - m.graphic_count - m.image_count;
        if (node >= m.node_count ||
            (!graphic && !image && m.nodes[node].kind != LITRYN_PUBLISHING_NODE_GROUP &&
             m.nodes[node].kind != LITRYN_PUBLISHING_NODE_INSTANCE))
        {
            continue;
        }
        const litryn_publishing_wrap *wrap = node_wrap(&m, node);
        const size_t on = graphic ? m.graphics[at].page
                          : image ? m.images[at - m.graphic_count].page
                                  : SIZE_MAX;
        if (!wrap || !wrap->kind)
        {
            continue;
        }
        if (graphic || image ? on != page : !node_placed(&m, node, page))
        {
            continue;
        }
        /* Not the frames inside the wrapping object itself (LANGUAGE_12 §12): a group's, or a
         * use's or a decoration's own text, whose frames stand at its node. */
        if (holder >= node && holder < m.nodes[node].end)
        {
            continue;
        }
        litryn_layout_unit placed[4];
        bool hidden = false;
        r = shown_box(&m, node, &page_map, NULL, m.pages[w.page].side, 0, placed, &hidden);
        r = r == LITRYN_OK && !hidden ? level_clips(&m, node, NULL, 0, placed, &hidden) : r;
        r = r == LITRYN_OK && !hidden ? wrap_block(&w, wrap, placed) : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    /* Then what wraps inside each artwork placed on the page, by a use or a decoration (W2e), in
     * node order. */
    for (size_t node = 0; node < m.node_count; ++node)
    {
        if (m.nodes[node].kind != LITRYN_PUBLISHING_NODE_INSTANCE ||
            m.nodes[node].object >= m.placement_count || !node_placed(&m, node, page))
        {
            continue;
        }
        if (!wraps_inside(&m, m.nodes[node].object, WRAP_LEVELS))
        {
            continue;
        }
        wrap_level levels[WRAP_LEVELS];
        levels[0] = (wrap_level){.use = node, .map = m.nodes[node].content};
        r = artwork_wraps(&w, levels, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

/* A drawn shape's outline (W3): its geometry, flattened as the boolean operations flatten it in
 * its own coordinates (chords within 1/4096in on the 1/65536in grid, nonzero), then each point
 * mapped to the page through its node's map, appended to `rings`. Its path, not its stroke. */
static litryn_result outline_leaf(const litryn_publishing_view *m, size_t node,
                                  litryn_vector *rings)
{
    const litryn_publishing_node *n = &m->nodes[node];
    if (n->kind != LITRYN_PUBLISHING_NODE_GRAPHIC || n->object >= m->graphic_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_graphic *g = &m->graphics[n->object];
    litryn_path_segment local[10];
    const litryn_path_segment *segments = local;
    size_t count = 0;
    litryn_layout_unit origin[2] = {0, 0};
    litryn_result r = LITRYN_OK;
    if (g->kind == LITRYN_PUBLISHING_PATH || g->shape != SIZE_MAX)
    {
        if (g->kind != LITRYN_PUBLISHING_PATH && g->shape >= m->shape_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t first =
            g->kind == LITRYN_PUBLISHING_PATH ? g->segments : m->shapes[g->shape].segments;
        count = g->kind == LITRYN_PUBLISHING_PATH ? g->segment_count
                                                  : m->shapes[g->shape].segment_count;
        segments = m->path_segments + first;
        for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
        {
            const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = g->lengths[k]};
            r = signed_coordinate(q, &origin[k]);
        }
    }
    else if (g->kind == LITRYN_PUBLISHING_RECTANGLE || g->kind == LITRYN_PUBLISHING_ELLIPSE)
    {
        litryn_publishing_graphic_box b;
        r = litryn_publishing_graphic_materialize(g, &b);
        const int64_t l = b.left < b.right ? b.left : b.right,
                      rt = b.left < b.right ? b.right : b.left;
        const int64_t tp = b.top < b.bottom ? b.top : b.bottom,
                      bt = b.top < b.bottom ? b.bottom : b.top;
        if (r != LITRYN_OK || rt <= l || bt <= tp)
        {
            return r;
        }
        if (g->kind == LITRYN_PUBLISHING_ELLIPSE)
        {
            r = litryn_path_ellipse_segments(l, tp, rt, bt, local);
            count = 6;
        }
        else if (b.corner[0] || b.corner[1] || b.corner[2] || b.corner[3])
        {
            r = litryn_path_rounded_rectangle_segments(l, tp, rt, bt, b.corner, local, &count);
        }
        else
        {
            r = litryn_path_rectangle_segments(l, tp, rt, bt, local);
            count = 5;
        }
    }
    else
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A line: refused where written (3158). */
    }
    if (r != LITRYN_OK || !count)
    {
        return r;
    }
    const litryn_path_operand operand = {segments, count};
    litryn_path_limits limits = {.segments = LITRYN_PUBLISHING_SHAPE_SEGMENTS,
                                 .work = (size_t)LITRYN_PUBLISHING_SHAPE_WORK};
    const size_t first = rings->length;
    r = litryn_path_combine(LITRYN_PATH_UNION, &operand, 1, &limits, rings);
    litryn_path_segment *s = (litryn_path_segment *)rings->data;
    for (size_t i = first; r == LITRYN_OK && i < rings->length; ++i)
    {
        if (s[i].verb != LITRYN_PATH_CLOSE)
        {
            /* Within the grid's range plus a page coordinate: no overflow. */
            r = litryn_affine_apply(&n->content, s[i].x[0] + origin[0], s[i].y[0] + origin[1],
                                    &s[i].x[0], &s[i].y[0]);
        }
    }
    if (r != LITRYN_OK)
    {
        rings->length = first;
    }
    return r;
}

/* Pixel edge `at` of `count` across `extent` layout units, exactly, rounded down or `up`. */
static litryn_result pixel_edge(uint32_t at, uint32_t count, int64_t extent, bool up, int64_t *out)
{
    litryn_u64 q = 0, rem = 0;
    const litryn_result r = litryn_integer_product_ratio(at, (litryn_u64)extent, count, &q, &rem);
    if (r != LITRYN_OK)
    {
        return r;
    }
    q += up && rem;
    if (q > (litryn_u64)extent)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A span past its row's end. */
    }
    *out = (int64_t)q;
    return LITRYN_OK;
}

/* An image's outline (LANGUAGE_12 §5, "follows its alpha channel"): its picture's rectangle, or
 * a transparent PNG's alpha outline, the outer span of each row's visible pixels with no hole,
 * one ring for each run of rows that show any, its edges on the pixel grid mapped outward onto
 * the layout grid (left and top down, right and bottom up), so no visible pixel lies outside it;
 * each point mapped through its node's map. */
static litryn_result outline_image(const litryn_publishing_view *m, size_t node,
                                   litryn_vector *rings)
{
    const litryn_publishing_node *n = &m->nodes[node];
    if (n->kind != LITRYN_PUBLISHING_NODE_IMAGE || n->object >= m->image_count ||
        m->images[n->object].resource >= m->resource_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_resource *file = &m->resources[m->images[n->object].resource];
    litryn_layout_unit box[4];
    bool none = false;
    litryn_result r = leaf_box(m, node, NULL, 0, box, &none);
    if (r != LITRYN_OK || none || box[2] <= box[0] || box[3] <= box[1])
    {
        return r;
    }
    const size_t first = rings->length;
    if (!file->transparent)
    {
        litryn_path_segment s[5];
        r = litryn_path_rectangle_segments(box[0], box[1], box[2], box[3], s);
        r = r == LITRYN_OK ? litryn_vector_append(rings, s, 5) : r;
    }
    else if (file->outline_first == SIZE_MAX || !file->pixels[0] || !file->pixels[1] ||
             file->outline_first > m->outline_span_count ||
             (m->outline_span_count - file->outline_first) / 2 < file->pixels[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Every host that places it supplies it. */
    }
    else
    {
        const uint32_t *outline = m->outline_spans + file->outline_first;
        const uint32_t columns = file->pixels[0], rows = file->pixels[1];
        const int64_t width = box[2] - box[0], height = box[3] - box[1];
        for (uint32_t row = 0; r == LITRYN_OK && row < rows;)
        {
            if (!outline[(size_t)row * 2 + 1])
            {
                ++row;
                continue;
            }
            /* A run of rows showing pixels: down its right side block by block of equal spans,
             * then up its left side. */
            uint32_t end = row;
            while (end < rows && outline[(size_t)end * 2 + 1])
            {
                ++end;
            }
            const size_t ring = rings->length;
            for (int side = 0; r == LITRYN_OK && side < 2; ++side)
            {
                for (uint32_t k = 0; r == LITRYN_OK && k < end - row;)
                {
                    const uint32_t at = side ? end - 1 - k : row + k;
                    uint32_t last = at;
                    while (side ? last > row : last + 1 < end)
                    {
                        const uint32_t next = side ? last - 1 : last + 1;
                        if (outline[(size_t)next * 2] != outline[(size_t)at * 2] ||
                            outline[(size_t)next * 2 + 1] != outline[(size_t)at * 2 + 1])
                        {
                            break;
                        }
                        last = next;
                    }
                    const uint32_t upper = side ? last : at, lower = side ? at : last;
                    /* Its pixel edges on the layout grid, exactly, rounded outward. */
                    int64_t x = 0, y[2] = {0, 0};
                    r = pixel_edge(side ? outline[(size_t)at * 2] : outline[(size_t)at * 2 + 1],
                                   columns, width, !side, &x);
                    r = r == LITRYN_OK ? pixel_edge(upper, rows, height, false, &y[0]) : r;
                    r = r == LITRYN_OK ? pixel_edge(lower + 1u, rows, height, true, &y[1]) : r;
                    x += box[0];
                    y[0] += box[1];
                    y[1] += box[1];
                    const litryn_path_segment edge[2] = {
                        {.verb = rings->length == ring ? LITRYN_PATH_MOVE : LITRYN_PATH_LINE,
                         .x = {x},
                         .y = {y[side]}},
                        {.verb = LITRYN_PATH_LINE, .x = {x}, .y = {y[!side]}}};
                    r = r == LITRYN_OK ? litryn_vector_append(rings, edge, 2) : r;
                    k += lower - upper + 1u;
                }
            }
            const litryn_path_segment close = {.verb = LITRYN_PATH_CLOSE};
            r = r == LITRYN_OK ? litryn_vector_append(rings, &close, 1) : r;
            row = end;
        }
    }
    litryn_path_segment *s = (litryn_path_segment *)rings->data;
    for (size_t i = first; r == LITRYN_OK && i < rings->length; ++i)
    {
        if (s[i].verb != LITRYN_PATH_CLOSE)
        {
            r = litryn_affine_apply(&n->content, s[i].x[0], s[i].y[0], &s[i].x[0], &s[i].y[0]);
        }
    }
    if (r != LITRYN_OK)
    {
        rings->length = first;
    }
    return r;
}

litryn_result litryn_publishing_wrap_outlines(const litryn_publishing *p, size_t frame,
                                              size_t column, litryn_vector *rings,
                                              litryn_vector *outlines)
{
    if (!p || !rings || !outlines || rings->element_size != sizeof(litryn_path_segment) ||
        outlines->element_size != sizeof(litryn_publishing_wrap_outline))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view m;
    litryn_result r = litryn_publishing_get(p, &m);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t unused = 0;
    wrap_reader w = {.count = &unused};
    bool none = true;
    r = wrap_open(p, frame, column, &m, &w, &none);
    if (r != LITRYN_OK || none)
    {
        return r;
    }
    const litryn_publishing_column_box *c = &w.c;
    const litryn_layout_unit width = c->right - c->left;
    for (size_t at = 0; at < m.graphic_count + m.node_count; ++at)
    {
        const bool graphic = at < m.graphic_count;
        const size_t node = graphic ? m.graphics[at].node : at - m.graphic_count;
        if (node >= m.node_count ||
            (!graphic && m.nodes[node].kind != LITRYN_PUBLISHING_NODE_GROUP &&
             m.nodes[node].kind != LITRYN_PUBLISHING_NODE_IMAGE))
        {
            continue;
        }
        const litryn_publishing_wrap *wrap = node_wrap(&m, node);
        if (!wrap || wrap->kind != LITRYN_PUBLISHING_WRAP_OUTLINE ||
            (graphic ? m.graphics[at].page != w.page : !node_placed(&m, node, w.page)) ||
            (w.holder >= node && w.holder < m.nodes[node].end))
        {
            continue;
        }
        /* A shape's or an image's outline, or a group's shapes' and images' together: only their
         * extent across a band is read, which is their union's. */
        const size_t first = rings->length;
        for (size_t k = node; r == LITRYN_OK && k < m.nodes[node].end && k < m.node_count; ++k)
        {
            r = m.nodes[k].kind == LITRYN_PUBLISHING_NODE_GRAPHIC ? outline_leaf(&m, k, rings)
                : m.nodes[k].kind == LITRYN_PUBLISHING_NODE_IMAGE ? outline_image(&m, k, rings)
                                                                  : r;
        }
        if (r == LITRYN_OK && w.moved && rings->length > first && !w.inverted)
        {
            r = litryn_affine_invert(&w.to_frame, &w.from_page);
            w.inverted = r == LITRYN_OK;
        }
        /* In the frame's own coordinates, and its extent there. */
        int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
        litryn_path_segment *s = (litryn_path_segment *)rings->data;
        for (size_t i = first; r == LITRYN_OK && i < rings->length; ++i)
        {
            if (s[i].verb == LITRYN_PATH_CLOSE)
            {
                continue;
            }
            if (w.moved)
            {
                r = litryn_affine_apply(&w.from_page, s[i].x[0], s[i].y[0], &s[i].x[0], &s[i].y[0]);
            }
            box[0] = s[i].x[0] < box[0] ? s[i].x[0] : box[0];
            box[1] = s[i].y[0] < box[1] ? s[i].y[0] : box[1];
            box[2] = s[i].x[0] > box[2] ? s[i].x[0] : box[2];
            box[3] = s[i].y[0] > box[3] ? s[i].y[0] : box[3];
        }
        if (r != LITRYN_OK)
        {
            rings->length = first;
            return r;
        }
        if (rings->length == first)
        {
            continue;
        }
        /* Its gap: inside and outside by the page's side, as a block's. */
        litryn_publishing_wrap_outline o = {.first = first, .count = rings->length - first};
        const unsigned char side = m.pages[w.page].side;
        for (size_t e = 0; r == LITRYN_OK && e < 6; ++e)
        {
            if ((wrap->gap.set >> e) & 1u)
            {
                const size_t edge = e < 4                                               ? e
                                    : (side == LITRYN_PUBLISHING_SIDE_LEFT) == (e == 4) ? 1
                                                                                        : 3;
                r = wrap->gap.v[e].absolute.numerator
                        ? litryn_layout_from_length(wrap->gap.v[e], &o.gap[edge])
                        : LITRYN_OK;
            }
        }
        const litryn_layout_unit top = box[1] - o.gap[0] - c->top,
                                 bottom = box[3] + o.gap[2] - c->top,
                                 left = box[0] - o.gap[3] - c->left,
                                 right = box[2] + o.gap[1] - c->left;
        if (r != LITRYN_OK || right <= 0 || left >= width || bottom <= 0 ||
            top >= c->bottom - c->top || top >= bottom || left >= right)
        {
            rings->length = first; /* It misses the column. */
            if (r != LITRYN_OK)
            {
                return r;
            }
            continue;
        }
        /* Its side, as a block's: the spine's by the page's side, the largest by its whole
         * extent, once for the object. */
        unsigned char keep = wrap->side;
        if (keep == LITRYN_PUBLISHING_WRAP_TOWARDS_SPINE ||
            keep == LITRYN_PUBLISHING_WRAP_AWAY_FROM_SPINE)
        {
            const bool towards = keep == LITRYN_PUBLISHING_WRAP_TOWARDS_SPINE;
            keep = (side == LITRYN_PUBLISHING_SIDE_RIGHT) == towards ? LITRYN_PUBLISHING_WRAP_LEFT
                                                                     : LITRYN_PUBLISHING_WRAP_RIGHT;
        }
        else if (keep == LITRYN_PUBLISHING_WRAP_LARGEST)
        {
            keep =
                width - right > left ? LITRYN_PUBLISHING_WRAP_RIGHT : LITRYN_PUBLISHING_WRAP_LEFT;
        }
        o.keep = keep;
        r = litryn_vector_append(outlines, &o, 1);
        if (r != LITRYN_OK)
        {
            rings->length = first;
            return r;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_frame_path(const litryn_publishing *p, size_t frame,
                                           litryn_vector *chords, litryn_publishing_path *out)
{
    litryn_publishing_view view;
    if (!p || !chords || !out || litryn_publishing_get(p, &view) != LITRYN_OK ||
        frame >= view.frame_count || !view.frames[frame].along ||
        view.frames[frame].shape >= view.shape_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *f = &view.frames[frame];
    const litryn_publishing_shape *shape = &view.shapes[f->shape];
    litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH,
                         .as.length = f->lengths[LITRYN_PUBLISHING_X]};
    litryn_layout_unit origin[2];
    litryn_result r = signed_coordinate(q, &origin[0]);
    q.as.length = f->lengths[LITRYN_PUBLISHING_Y];
    r = r == LITRYN_OK ? signed_coordinate(q, &origin[1]) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    int64_t length = 0;
    bool closed = false;
    const size_t first = chords->length;
    r = litryn_path_chords(view.path_segments + shape->segments, shape->segment_count,
                           LITRYN_PUBLISHING_SHAPE_SEGMENTS, origin[0], origin[1], chords, &length,
                           &closed);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* Gravity's centre: the middle of the flattened path's extent, its chords' ends (not its
     * control box, whose centre is a symmetric arc's apex). Within the grid range: no overflow. */
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    for (size_t k = first; k < chords->length; ++k)
    {
        const litryn_path_chord *c = (const litryn_path_chord *)chords->data + k;
        const int64_t xs[2] = {c->x0, c->x1}, ys[2] = {c->y0, c->y1};
        for (size_t e = 0; e < 2; ++e)
        {
            box[0] = xs[e] < box[0] ? xs[e] : box[0];
            box[1] = ys[e] < box[1] ? ys[e] : box[1];
            box[2] = xs[e] > box[2] ? xs[e] : box[2];
            box[3] = ys[e] > box[3] ? ys[e] : box[3];
        }
    }
    /* The model resolved these from the same chords (frame_path in publishing.c). */
    if (length != f->along_length || f->along_start < 0 || f->along_start >= f->along_end ||
        f->along_end > length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_publishing_path){
        .start = f->along_start,
        .end = f->along_end,
        .length = length,
        .reversed = f->path_bottom,
        .align = f->path_align,
        .effect = f->path_effect,
        .centre = {box[0] + (box[2] - box[0]) / 2, box[1] + (box[3] - box[1]) / 2}};
    return LITRYN_OK;
}

litryn_result litryn_publishing_frame_outline(const litryn_publishing *p, size_t frame,
                                              litryn_vector *rings, litryn_layout_unit *inset)
{
    litryn_publishing_view view;
    if (!p || !rings || !inset || litryn_publishing_get(p, &view) != LITRYN_OK ||
        frame >= view.frame_count || !view.frames[frame].shaped || view.frames[frame].along ||
        view.frames[frame].shape >= view.shape_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *f = &view.frames[frame];
    const litryn_publishing_shape *shape = &view.shapes[f->shape];
    litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH,
                         .as.length = f->lengths[LITRYN_PUBLISHING_X]};
    litryn_layout_unit origin[2];
    litryn_result r = signed_coordinate(q, &origin[0]);
    q.as.length = f->lengths[LITRYN_PUBLISHING_Y];
    r = r == LITRYN_OK ? signed_coordinate(q, &origin[1]) : r;
    q.as.length = f->lengths[LITRYN_PUBLISHING_INSET];
    r = r == LITRYN_OK ? coordinate(q, inset) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_path_operand operand = {view.path_segments + shape->segments,
                                         shape->segment_count};
    litryn_path_limits limits = {.segments = LITRYN_PUBLISHING_SHAPE_SEGMENTS,
                                 .work = (size_t)LITRYN_PUBLISHING_SHAPE_WORK};
    const size_t first = rings->length;
    r = litryn_path_combine(LITRYN_PATH_UNION, &operand, 1, &limits, rings);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_path_segment *s = (litryn_path_segment *)rings->data + first;
    for (size_t i = 0; i < rings->length - first; ++i)
    {
        if (s[i].verb == LITRYN_PATH_CLOSE)
        {
            continue;
        }
        /* Within the grid's range plus a page coordinate: no overflow. */
        s[i].x[0] += origin[0];
        s[i].y[0] += origin[1];
    }
    return LITRYN_OK;
}

/* One straight edge, top to bottom, and which way it ran: +1 down, -1 up. */
typedef struct room_edge
{
    int64_t x0, y0, x1, y1;
    int direction;
} room_edge;

/* An edge's x at height y (y0 <= y <= y1), rounded up or down. */
static litryn_result edge_x(const room_edge *e, int64_t y, bool up, int64_t *out)
{
    const litryn_u64 t = (litryn_u64)(y - e->y0), dy = (litryn_u64)(e->y1 - e->y0);
    const bool rising = e->x1 >= e->x0;
    const litryn_u64 dx = rising ? (litryn_u64)(e->x1 - e->x0) : (litryn_u64)(e->x0 - e->x1);
    litryn_u64 q = 0, rem = 0;
    if (t && dx)
    {
        litryn_result r = litryn_integer_product_ratio(t, dx, dy, &q, &rem);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    /* x0 + t*dx/dy toward +x, or x0 - t*dx/dy. */
    const int64_t whole = (int64_t)q;
    *out = rising ? e->x0 + whole + (up && rem) : e->x0 - whole - (!up && rem);
    return LITRYN_OK;
}

static int compare_heights(const void *a, const void *b)
{
    const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

/* An active edge with its x at a part's two ends, both rounded down, for ordering. */
typedef struct room_cut
{
    int64_t key0, key1;
    size_t edge;
} room_cut;

static int compare_cuts(const void *a, const void *b)
{
    const room_cut *x = a, *y = b;
    if (x->key0 + (x->key1 - x->key0) / 2 != y->key0 + (y->key1 - y->key0) / 2)
    {
        return x->key0 + (x->key1 - x->key0) / 2 < y->key0 + (y->key1 - y->key0) / 2 ? -1 : 1;
    }
    return (x->edge > y->edge) - (x->edge < y->edge);
}

litryn_result litryn_publishing_room(const litryn_path_segment *rings, size_t count,
                                     litryn_layout_unit inset, litryn_layout_unit left,
                                     litryn_layout_unit right, litryn_layout_unit top,
                                     litryn_layout_unit bottom, litryn_allocator allocator,
                                     litryn_layout_unit out[2 * LITRYN_PUBLISHING_STRETCHES],
                                     size_t *out_count)
{
    if ((!rings && count) || !out || !out_count || inset < 0 || bottom < top || right <= left ||
        count > SIZE_MAX / 8 || top < INT64_MIN / 4 || bottom > INT64_MAX / 4 ||
        inset > INT64_MAX / 4)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_count = 0;
    const int64_t band_top = top - inset, band_bottom = (bottom > top ? bottom : top + 1) + inset;
    /* Edges, their cuts across a part, and the heights with three interval lists. */
    const size_t slots = count + 1;
    const size_t numbers = (2 * count + 2) + 3 * 2 * slots;
    room_edge *edges = NULL;
    room_cut *cuts = NULL;
    int64_t *heights = NULL;
    litryn_result r =
        litryn_allocate(allocator, slots * sizeof(room_edge), _Alignof(room_edge), (void **)&edges);
    r = r == LITRYN_OK ? litryn_allocate(allocator, slots * sizeof(room_cut), _Alignof(room_cut),
                                         (void **)&cuts)
                       : r;
    r = r == LITRYN_OK ? litryn_allocate(allocator, numbers * sizeof(int64_t), _Alignof(int64_t),
                                         (void **)&heights)
                       : r;
    if (r != LITRYN_OK)
    {
        if (cuts)
        {
            litryn_deallocate(allocator, cuts, slots * sizeof(room_cut), _Alignof(room_cut));
        }
        if (edges)
        {
            litryn_deallocate(allocator, edges, slots * sizeof(room_edge), _Alignof(room_edge));
        }
        return r;
    }
    int64_t *kept = heights + (2 * count + 2);
    int64_t *part = kept + 2 * slots, *into = part + 2 * slots;
    size_t edge_count = 0, height_count = 0, kept_count = 0;
    bool any = false; /* Whether `kept` holds a part's intervals yet. */
    /* The rings' straight edges, horizontal ones aside (they bound nothing between heights). */
    int64_t start[2] = {0, 0}, at[2] = {0, 0};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_path_segment *s = &rings[i];
        int64_t to[2];
        if (s->verb == LITRYN_PATH_MOVE)
        {
            start[0] = at[0] = s->x[0];
            start[1] = at[1] = s->y[0];
            continue;
        }
        if (s->verb == LITRYN_PATH_LINE)
        {
            to[0] = s->x[0];
            to[1] = s->y[0];
        }
        else if (s->verb == LITRYN_PATH_CLOSE)
        {
            to[0] = start[0];
            to[1] = start[1];
        }
        else
        {
            litryn_deallocate(allocator, heights, numbers * sizeof(int64_t), _Alignof(int64_t));
            litryn_deallocate(allocator, cuts, slots * sizeof(room_cut), _Alignof(room_cut));
            litryn_deallocate(allocator, edges, slots * sizeof(room_edge), _Alignof(room_edge));
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Rings are straight. */
        }
        if (to[1] != at[1])
        {
            const bool down = to[1] > at[1];
            edges[edge_count++] = (room_edge){.x0 = down ? at[0] : to[0],
                                              .y0 = down ? at[1] : to[1],
                                              .x1 = down ? to[0] : at[0],
                                              .y1 = down ? to[1] : at[1],
                                              .direction = down ? 1 : -1};
        }
        at[0] = to[0];
        at[1] = to[1];
    }
    /* The band's parts: between its ends and every vertex height inside it. */
    heights[height_count++] = band_top;
    heights[height_count++] = band_bottom;
    for (size_t i = 0; i < edge_count; ++i)
    {
        if (edges[i].y0 > band_top && edges[i].y0 < band_bottom)
        {
            heights[height_count++] = edges[i].y0;
        }
        if (edges[i].y1 > band_top && edges[i].y1 < band_bottom)
        {
            heights[height_count++] = edges[i].y1;
        }
    }
    qsort(heights, height_count, sizeof(*heights), compare_heights);
    for (size_t h = 0; r == LITRYN_OK && h + 1 < height_count; ++h)
    {
        const int64_t a = heights[h], b = heights[h + 1];
        if (a == b)
        {
            continue;
        }
        /* The edges spanning this part, in order across it. */
        size_t active = 0;
        for (size_t i = 0; r == LITRYN_OK && i < edge_count; ++i)
        {
            if (edges[i].y0 <= a && edges[i].y1 >= b)
            {
                cuts[active].edge = i;
                r = edge_x(&edges[i], a, false, &cuts[active].key0);
                r = r == LITRYN_OK ? edge_x(&edges[i], b, false, &cuts[active].key1) : r;
                ++active;
            }
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        qsort(cuts, active, sizeof(*cuts), compare_cuts);
        /* Inside where the winding is not zero: from a left edge's furthest right (rounded up)
         * to the next edge's furthest left (rounded down). */
        size_t part_count = 0;
        int winding = 0;
        for (size_t k = 0; r == LITRYN_OK && k + 1 < active; ++k)
        {
            winding += edges[cuts[k].edge].direction;
            if (!winding)
            {
                continue;
            }
            int64_t l0 = 0, l1 = 0, r0 = 0, r1 = 0;
            r = edge_x(&edges[cuts[k].edge], a, true, &l0);
            r = r == LITRYN_OK ? edge_x(&edges[cuts[k].edge], b, true, &l1) : r;
            r = r == LITRYN_OK ? edge_x(&edges[cuts[k + 1].edge], a, false, &r0) : r;
            r = r == LITRYN_OK ? edge_x(&edges[cuts[k + 1].edge], b, false, &r1) : r;
            const int64_t lo = l0 > l1 ? l0 : l1, hi = r0 < r1 ? r0 : r1;
            if (r != LITRYN_OK || lo >= hi)
            {
                continue;
            }
            if (part_count && part[2 * part_count - 1] >= lo)
            {
                /* Touching the one before: one interval. */
                part[2 * part_count - 1] =
                    hi > part[2 * part_count - 1] ? hi : part[2 * part_count - 1];
                continue;
            }
            part[2 * part_count] = lo;
            part[2 * part_count + 1] = hi;
            ++part_count;
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        if (!any)
        {
            memcpy(kept, part, 2 * part_count * sizeof(*kept));
            kept_count = part_count;
            any = true;
            continue;
        }
        /* What holds over both: the two lists intersected. */
        size_t n = 0, i = 0, j = 0;
        while (i < kept_count && j < part_count)
        {
            const int64_t lo = kept[2 * i] > part[2 * j] ? kept[2 * i] : part[2 * j];
            const int64_t hi =
                kept[2 * i + 1] < part[2 * j + 1] ? kept[2 * i + 1] : part[2 * j + 1];
            if (lo < hi)
            {
                into[2 * n] = lo;
                into[2 * n + 1] = hi;
                ++n;
            }
            if (kept[2 * i + 1] < part[2 * j + 1])
            {
                ++i;
            }
            else
            {
                ++j;
            }
        }
        memcpy(kept, into, 2 * n * sizeof(*kept));
        kept_count = n;
    }
    if (r == LITRYN_OK && any)
    {
        /* Less the inset at each end, within the column; those a quarter of it wide or more,
         * which are disjoint, so no more than four. */
        const int64_t width = right - left;
        for (size_t i = 0; i < kept_count; ++i)
        {
            int64_t lo = kept[2 * i] + inset, hi = kept[2 * i + 1] - inset;
            lo = lo > left ? lo : left;
            hi = hi < right ? hi : right;
            if (hi > lo && (hi - lo) >= width / 4 + (width % 4 != 0) &&
                *out_count < LITRYN_PUBLISHING_STRETCHES)
            {
                out[2 * *out_count] = lo;
                out[2 * *out_count + 1] = hi;
                ++*out_count;
            }
        }
    }
    litryn_deallocate(allocator, heights, numbers * sizeof(int64_t), _Alignof(int64_t));
    litryn_deallocate(allocator, cuts, slots * sizeof(room_cut), _Alignof(room_cut));
    litryn_deallocate(allocator, edges, slots * sizeof(room_edge), _Alignof(room_edge));
    return r;
}

/* The x extent of `count` ring segments within heights (lo, hi): each straight edge meeting them
 * at its ends there, rounded outward. `*met` false when none does. */
static litryn_result rings_extent(const litryn_path_segment *rings, size_t count, int64_t lo,
                                  int64_t hi, int64_t *least, int64_t *most, bool *met)
{
    *met = false;
    int64_t start[2] = {0, 0}, at[2] = {0, 0};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_path_segment *s = &rings[i];
        if (s->verb == LITRYN_PATH_MOVE)
        {
            start[0] = at[0] = s->x[0];
            start[1] = at[1] = s->y[0];
            continue;
        }
        if (s->verb != LITRYN_PATH_LINE && s->verb != LITRYN_PATH_CLOSE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Rings are straight. */
        }
        const int64_t to[2] = {s->verb == LITRYN_PATH_LINE ? s->x[0] : start[0],
                               s->verb == LITRYN_PATH_LINE ? s->y[0] : start[1]};
        const bool down = to[1] >= at[1];
        const room_edge e = {.x0 = down ? at[0] : to[0],
                             .y0 = down ? at[1] : to[1],
                             .x1 = down ? to[0] : at[0],
                             .y1 = down ? to[1] : at[1]};
        at[0] = to[0];
        at[1] = to[1];
        int64_t xs[2];
        if (e.y0 == e.y1)
        {
            if (e.y0 <= lo || e.y0 >= hi)
            {
                continue;
            }
            xs[0] = e.x0 < e.x1 ? e.x0 : e.x1;
            xs[1] = e.x0 < e.x1 ? e.x1 : e.x0;
        }
        else
        {
            if (e.y1 <= lo || e.y0 >= hi)
            {
                continue;
            }
            const int64_t a = e.y0 > lo ? e.y0 : lo, b = e.y1 < hi ? e.y1 : hi;
            int64_t lows[2], highs[2];
            litryn_result r = edge_x(&e, a, false, &lows[0]);
            r = r == LITRYN_OK ? edge_x(&e, b, false, &lows[1]) : r;
            r = r == LITRYN_OK ? edge_x(&e, a, true, &highs[0]) : r;
            r = r == LITRYN_OK ? edge_x(&e, b, true, &highs[1]) : r;
            if (r != LITRYN_OK)
            {
                return r;
            }
            xs[0] = lows[0] < lows[1] ? lows[0] : lows[1];
            xs[1] = highs[0] > highs[1] ? highs[0] : highs[1];
        }
        *least = !*met || xs[0] < *least ? xs[0] : *least;
        *most = !*met || xs[1] > *most ? xs[1] : *most;
        *met = true;
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_outline_cut(
    const litryn_path_segment *rings, const litryn_publishing_wrap_outline *outlines, size_t count,
    litryn_layout_unit left, litryn_layout_unit right, litryn_layout_unit top,
    litryn_layout_unit bottom, litryn_layout_unit room[2 * LITRYN_PUBLISHING_STRETCHES],
    size_t *rooms)
{
    if ((!outlines && count) || !room || !rooms || *rooms > LITRYN_PUBLISHING_STRETCHES ||
        right <= left || top < INT64_MIN / 4 || top > INT64_MAX / 4 || bottom > INT64_MAX / 4 ||
        count > 64)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const int64_t band_bottom = bottom > top ? bottom : top + 1;
    /* Each outline's blocked interval across the band: its extent where it, grown by its gap,
     * meets the band, grown by its gap, to the column's edge on the side it keeps text from. */
    int64_t blocks[2 * 64];
    size_t block_count = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_publishing_wrap_outline *o = &outlines[k];
        if (!rings || o->gap[0] < 0 || o->gap[2] < 0 || o->gap[0] > INT64_MAX / 4 ||
            o->gap[2] > INT64_MAX / 4 || o->gap[1] > INT64_MAX / 4 || o->gap[3] > INT64_MAX / 4)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        int64_t least = 0, most = 0;
        bool met = false;
        const litryn_result r = rings_extent(rings + o->first, o->count, top - o->gap[2],
                                             band_bottom + o->gap[0], &least, &most, &met);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (!met)
        {
            continue;
        }
        least -= o->gap[3];
        most += o->gap[1];
        blocks[2 * block_count] = o->keep == LITRYN_PUBLISHING_WRAP_RIGHT ? left : least;
        blocks[2 * block_count + 1] = o->keep == LITRYN_PUBLISHING_WRAP_LEFT ? right : most;
        ++block_count;
    }
    /* Each room less the blocks, in pieces at least a quarter of the column wide. */
    const litryn_layout_unit width = right - left;
    const litryn_layout_unit quarter = width / 4 + (width % 4 != 0);
    litryn_layout_unit kept[2 * LITRYN_PUBLISHING_STRETCHES];
    size_t kept_count = 0;
    for (size_t k = 0; k < *rooms; ++k)
    {
        int64_t x = room[2 * k];
        const int64_t to = room[2 * k + 1];
        while (x < to)
        {
            for (bool moved = true; moved;)
            {
                moved = false;
                for (size_t i = 0; i < block_count; ++i)
                {
                    if (blocks[2 * i] <= x && blocks[2 * i + 1] > x)
                    {
                        x = blocks[2 * i + 1];
                        moved = true;
                    }
                }
            }
            if (x >= to)
            {
                break;
            }
            int64_t y = to;
            for (size_t i = 0; i < block_count; ++i)
            {
                y = blocks[2 * i] > x && blocks[2 * i] < y ? blocks[2 * i] : y;
            }
            if (y - x >= quarter && kept_count < LITRYN_PUBLISHING_STRETCHES)
            {
                kept[2 * kept_count] = x;
                kept[2 * kept_count + 1] = y;
                ++kept_count;
            }
            x = y;
        }
    }
    memcpy(room, kept, 2 * kept_count * sizeof(*room));
    *rooms = kept_count;
    return LITRYN_OK;
}
