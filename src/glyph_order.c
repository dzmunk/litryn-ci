/* The paint order of one thread's columns, including note areas. */
#include "glyph_order.h"
#include <stdlib.h>

/* Equal paint positions keep model order, then thread order within a frame. */
static int compare(const void *left, const void *right)
{
    const litryn_glyph_column_position *a = left;
    const litryn_glyph_column_position *b = right;
    if (a->page != b->page)
    {
        return a->page < b->page ? -1 : 1;
    }
    if (a->paint != b->paint)
    {
        return a->paint < b->paint ? -1 : 1;
    }
    if (a->frame != b->frame)
    {
        return a->frame < b->frame ? -1 : 1;
    }
    return a->column < b->column ? -1 : a->column > b->column;
}

static litryn_glyph_column_position position(const litryn_publishing_column_box *box,
                                             unsigned paint, size_t column)
{
    return (litryn_glyph_column_position){
        .page = box->page, .frame = box->frame, .column = column, .paint = paint};
}

litryn_result litryn_glyph_order_columns(litryn_allocator allocator,
                                         const litryn_publishing_view *model,
                                         const litryn_publishing_flow_view *flow,
                                         litryn_glyph_column_position **out)
{
    *out = NULL;
    bool ordered = true;
    litryn_glyph_column_position previous = {0};
    for (size_t i = 0; i < flow->column_count; ++i)
    {
        const litryn_publishing_column_box *box = &flow->columns[i].box;
        const litryn_publishing_frame_view frame =
            litryn_publishing_frame_at(model->order, box->frame);
        if (!frame.definition || frame.definition->story != flow->story ||
            box->page >= model->page_count || box->page != frame.page)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_glyph_column_position here = position(box, frame.paint, i);
        ordered = ordered && (!i || compare(&previous, &here) <= 0);
        previous = here;
    }
    if (ordered)
    {
        return LITRYN_OK;
    }
    if (flow->column_count > SIZE_MAX / sizeof(**out))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_result status =
        litryn_allocate(allocator, flow->column_count * sizeof(**out),
                        _Alignof(litryn_glyph_column_position), (void **)out);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < flow->column_count; ++i)
    {
        const litryn_publishing_column_box *box = &flow->columns[i].box;
        const litryn_publishing_frame_view frame =
            litryn_publishing_frame_at(model->order, box->frame);
        (*out)[i] = position(box, frame.paint, i);
    }
    qsort(*out, flow->column_count, sizeof(**out), compare);
    return LITRYN_OK;
}
