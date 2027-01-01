/* Exact column measures and their placement in the publishing graph. */
#include "layout_unit.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <string.h>

static litryn_result exact_width(const litryn_quantity *q, unsigned columns, litryn_quantity *out)
{
    if (!columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity scalar = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {columns - 1, 1, false}};
    litryn_quantity used;
    litryn_quantity width;
    TRY(litryn_layout_exact(q[LITRYN_PUBLISHING_INSET_LEFT], q[LITRYN_PUBLISHING_INSET_RIGHT],
                            LITRYN_AUTHORED_OPERATOR_ADD, &used));
    TRY(litryn_layout_exact(q[LITRYN_PUBLISHING_WIDTH], used, LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                            &width));
    TRY(litryn_layout_exact(q[LITRYN_PUBLISHING_GUTTER], scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                            &used));
    TRY(litryn_layout_exact(width, used, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &width));
    scalar.as.scalar.numerator = columns;
    TRY(litryn_layout_exact(width, scalar, LITRYN_AUTHORED_OPERATOR_DIVIDE, out));
    return LITRYN_OK;
}

/* Coordinate overflow can refuse one column without invalidating the width or
 * its neighbours. Round the exact measure once, independently of position. */
static litryn_result column_compute(const litryn_publishing_frame *f, const litryn_quantity *q,
                                    litryn_quantity width, size_t column,
                                    litryn_publishing_column_edges *out)
{
    litryn_quantity left;
    litryn_quantity top;
    litryn_quantity bottom;
    TRY(litryn_layout_exact(q[LITRYN_PUBLISHING_X], q[LITRYN_PUBLISHING_INSET_LEFT],
                            LITRYN_AUTHORED_OPERATOR_ADD, &left));
    if (column)
    {
        /* Column zero has no offset. An unused gutter must not introduce an
         * overflowing intermediate for an otherwise representable box. */
        litryn_quantity step;
        litryn_quantity used;
        litryn_quantity scalar = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {column, 1, false}};
        TRY(litryn_layout_exact(width, q[LITRYN_PUBLISHING_GUTTER], LITRYN_AUTHORED_OPERATOR_ADD,
                                &step));
        TRY(litryn_layout_exact(step, scalar, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &used));
        TRY(litryn_layout_exact(left, used, LITRYN_AUTHORED_OPERATOR_ADD, &left));
    }
    TRY(litryn_layout_exact(q[LITRYN_PUBLISHING_Y], q[LITRYN_PUBLISHING_INSET_TOP],
                            LITRYN_AUTHORED_OPERATOR_ADD, &top));
    TRY(litryn_layout_exact(q[LITRYN_PUBLISHING_Y], q[LITRYN_PUBLISHING_HEIGHT],
                            LITRYN_AUTHORED_OPERATOR_ADD, &bottom));
    TRY(litryn_layout_exact(bottom, q[LITRYN_PUBLISHING_INSET_BOTTOM],
                            LITRYN_AUTHORED_OPERATOR_SUBTRACT, &bottom));
    litryn_publishing_column_edges box = {0};
    TRY(litryn_layout_coordinate(left, &box.left));
    {
        /* A frame's columns share one measure, the column width rounded once rather than each
         * edge: balancing moves a line between them unchanged, and a story set in them has one
         * measure, which the paragraph composer's uniform route needs. */
        int64_t measure;
        TRY(litryn_layout_coordinate(width, &measure));
        if (box.left > 0 && measure > INT64_MAX - box.left)
        {
            return LITRYN_ERROR_LIMIT;
        }
        box.right = box.left + measure;
    }
    TRY(litryn_layout_coordinate(top, &box.top));
    TRY(litryn_layout_coordinate(bottom, &box.bottom));
    if (f->shaped)
    {
        /* A shaped frame's box is its outline's bounds where its origin stands (LANGUAGE §5):
         * x and y place the origin, the bounds start shape_box from it. */
        const int64_t dx = f->shape_box[0];
        const int64_t dy = f->shape_box[1];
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
            /* A path frame's one line, unbent: from its bounds' top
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
}

/* The text's gradient spans the outer painted box even when the frame
 * has columns or an inset. Its absence cannot refuse text layout. */
static void frame_bounds(const litryn_publishing_frame *f, int64_t out[4])
{
    int64_t box[4];
    if (f->shaped)
    {
        for (size_t i = 0; i < 2; ++i)
        {
            const litryn_quantity start = {.kind = LITRYN_QUANTITY_LENGTH,
                                           .as.length = f->lengths[i]};
            int64_t origin;
            if (litryn_layout_coordinate(start, &origin) != LITRYN_OK)
            {
                return;
            }
            for (size_t j = i; j < 4; j += 2)
            {
                const int64_t edge = f->shape_box[j];
                if ((edge > 0 && origin > INT64_MAX - edge) ||
                    (edge < 0 && origin < INT64_MIN - edge))
                {
                    return;
                }
                box[j] = origin + edge;
            }
        }
    }
    else if (litryn_layout_endpoints(f->lengths, false, box) != LITRYN_OK || box[0] >= box[2] ||
             box[1] >= box[3])
    {
        return;
    }
    memcpy(out, box, sizeof(box));
}

const int64_t *litryn_publishing_frame_bounds(const litryn_publishing *p, size_t frame)
{
    if (!p || frame >= litryn_publish_frame_count(p))
    {
        return NULL;
    }
    const column_set *sets = p->column_sets.data;
    const size_t index = litryn_publishing_frame_at(p, frame).definition->column_set;
    return index < p->column_sets.length ? sets[index].outer : NULL;
}

litryn_result litryn_publish_columns_add(litryn_publishing *p, const litryn_publishing_frame *f,
                                         size_t *out)
{
    litryn_quantity q[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        q[i] = (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = f->lengths[i]};
    }
    column_set set = {
        .first = p->column_edges.length, .count = 1, .next = f->generated ? SIZE_MAX : f->own_next};
    frame_bounds(f, set.outer);
    set.status = exact_width(q, f->columns, &set.width);
    if (f->columns > SIZE_MAX - set.first)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_reserve(&p->column_edges, set.first + f->columns));
    for (size_t k = 0; k < f->columns; ++k)
    {
        litryn_publishing_column_edges e = {0};
        e.status = set.status == LITRYN_OK ? column_compute(f, q, set.width, k, &e) : set.status;
        TRY(litryn_vector_push(&p->column_edges, &e, sizeof(e)));
    }
    *out = p->column_sets.length;
    return litryn_vector_push(&p->column_sets, &set, sizeof(set));
}

size_t litryn_publishing_next_column_frame(const litryn_publishing *p, size_t frame)
{
    if (!p || frame >= litryn_publish_frame_count(p))
    {
        return SIZE_MAX;
    }
    const litryn_publishing_frame *f = litryn_publishing_frame_at(p, frame).definition;
    return f->generated ? litryn_publish_own_frame(
                              p, ((const column_set *)p->column_sets.data)[f->column_set].next)
                        : f->own_next;
}

/* A flow contributes at most two geometries in first-use order. A written
 * frame or an artwork frame contributes its own. Preserve the first error
 * just as a walk of every physical frame would. */
static litryn_result thread_columns(const litryn_publishing *p, size_t story, size_t first,
                                    litryn_publishing_thread_columns *out)
{
    const litryn_publishing_frame *head = litryn_publishing_frame_at(p, first).definition;
    const column_set *sets = p->column_sets.data;
    const litryn_publishing_column_edges *edges = p->column_edges.data;
    size_t visited = 0;
    litryn_quantity first_width = {0};
    bool multiple = false;
    bool different = false;
    out->first_baseline = SIZE_MAX;
    size_t next = SIZE_MAX;
    for (size_t i = first; i != SIZE_MAX; i = next)
    {
        const litryn_publishing_frame *f = litryn_publishing_frame_at(p, i).definition;
        if (!f || f->story != story || f->column_set >= p->column_sets.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        next = sets[f->column_set].next;
        const column_set *set = sets + f->column_set;
        if (!set->count || set->count > litryn_publish_frame_count(p) - visited ||
            f->columns > (SIZE_MAX - out->regions) / set->count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        visited += set->count;
        litryn_quantity width;
        TRY(litryn_publishing_column_width(p, i, &width));
        out->regions += f->columns * set->count;
        if (f->first_baseline && out->first_baseline == SIZE_MAX)
        {
            out->first_baseline = i;
        }
        out->balanced |= f->column_balance && f->columns > 1;
        out->shaped |= f->shaped;
        multiple |= f->columns > 1;
        if (i == first || f->columns < out->minimum)
        {
            out->minimum = f->columns;
        }
        if (i == first)
        {
            first_width = width;
        }
        else
        {
            bool equal;
            TRY(litryn_quantity_equal(first_width, width, &equal));
            out->unequal |= !equal;
            const litryn_quantity a = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length = head->lengths[LITRYN_PUBLISHING_GUTTER]};
            const litryn_quantity b = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length = f->lengths[LITRYN_PUBLISHING_GUTTER]};
            TRY(litryn_quantity_equal(a, b, &equal));
            different |= !equal || f->columns != head->columns;
        }
        for (size_t k = 0; k < f->columns; ++k)
        {
            const litryn_publishing_column_edges *e = edges + set->first + k;
            if (e->status != LITRYN_OK)
            {
                return e->status;
            }
            const int64_t measure = e->right - e->left;
            if (!out->narrowest || measure < out->narrowest)
            {
                out->narrowest = measure;
            }
        }
    }
    /* A span in a thread of single columns is just the column. */
    out->uneven_span = multiple && (out->unequal || different);
    return LITRYN_OK;
}

/* The body frames already have columns. Only written and artwork frames
 * require final placement before their geometry is known. */
litryn_result litryn_publish_placed_columns(litryn_publishing *p)
{
    litryn_publishing_frame *frames = p->frames.data;
    litryn_publishing_instance *instances = p->instances.data;
    for (size_t i = 0; i < p->frames.length; ++i)
    {
        const litryn_publishing_frame *frame = frames + i;
        TRY(litryn_publish_columns_add(p, frame, &frames[i].column_set));
        if (frame->instance)
        {
            /* The whole thread is this one frame. Copies of the placement
             * share its column measure even when the text is set elsewhere. */
            litryn_publishing_thread_columns *columns = &instances[frame->instance - 1].columns;
            const size_t first = litryn_publishing_story_at(p, frame->story).first_frame;
            columns->status = thread_columns(p, frame->story, first, columns);
        }
    }
    litryn_publishing_story *stories = p->stories.data;
    for (size_t i = 0; i < p->single_story_count; ++i)
    {
        litryn_publishing_thread_columns *columns = &stories[i].own_columns;
        columns->status = thread_columns(p, i, stories[i].first_frame, columns);
    }
    return LITRYN_OK;
}

litryn_result
litryn_publish_lengths_column(const litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS],
                              unsigned columns, litryn_quantity *out)
{
    litryn_quantity q[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        q[i] = (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = lengths[i]};
    }
    return exact_width(q, columns, out);
}

litryn_result litryn_publishing_column_width(const litryn_publishing *p, size_t frame,
                                             litryn_quantity *out)
{
    if (!p || !out || frame >= litryn_publish_frame_count(p))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *f = litryn_publishing_frame_at(p, frame).definition;
    const column_set *set = (const column_set *)p->column_sets.data + f->column_set;
    if (set->status == LITRYN_OK)
    {
        *out = set->width;
    }
    return set->status;
}

litryn_result litryn_publishing_column_edges_at(const litryn_publishing *p, size_t frame,
                                                size_t column, litryn_publishing_column_edges *out)
{
    if (!p || !out || frame >= litryn_publish_frame_count(p))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame_view located = litryn_publishing_frame_at(p, frame);
    const litryn_publishing_frame *f = located.definition;
    if (column >= f->columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const column_set *set = (const column_set *)p->column_sets.data + f->column_set;
    *out = ((const litryn_publishing_column_edges *)p->column_edges.data)[set->first + column];
    if (out->status == LITRYN_OK)
    {
        const litryn_publishing_page *page = litryn_publishing_page_definition_at(p, located.page);
        out->page = located.page;
        out->side = page ? page->side : 0;
    }
    return LITRYN_OK;
}
