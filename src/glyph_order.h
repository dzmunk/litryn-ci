#ifndef LITRYN_GLYPH_ORDER_H
#define LITRYN_GLYPH_ORDER_H
#include "pagination.h"

typedef struct litryn_glyph_column_position
{
    size_t page, frame, column;
    unsigned paint;
} litryn_glyph_column_position;

/* Validate frame membership and page order. NULL on success means that
 * the thread's columns already follow paint order. Otherwise the caller
 * owns column_count entries, each naming its original column index. */
litryn_result litryn_glyph_order_columns(litryn_allocator allocator,
                                         const litryn_publishing_view *model,
                                         const litryn_publishing_flow_view *flow,
                                         litryn_glyph_column_position **out);
#endif
