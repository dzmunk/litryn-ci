#ifndef LITRYN_EDITOR_VIEW_QUERY_H
#define LITRYN_EDITOR_VIEW_QUERY_H

#include "editor_view.h"

/* Read-only lookup shared by flat and persistent views. No publication authority. */
bool litryn_editor_view_is_persistent(const litryn_editor_view *view);

typedef struct litryn_editor_view_query_work
{
    size_t directory_nodes, page_owners;
} litryn_editor_view_query_work;

/* Measured point lookup. Work includes the actual lookup used to return the
 * record; flat storage contributes zero directory/path work. */
litryn_result litryn_editor_view_query_run(const litryn_editor_view *view, size_t index,
                                           litryn_editor_view_run *out_run,
                                           litryn_editor_view_query_work *out_work);
litryn_result litryn_editor_view_query_block(const litryn_editor_view *view, size_t index,
                                             litryn_editor_view_block *out_block,
                                             litryn_editor_view_query_work *out_work);

litryn_result litryn_editor_view_point_work(const litryn_editor_view *view, size_t index, bool runs,
                                            litryn_editor_view_query_work *out_work);

/* Upper bound of visible WHOLE starts <= position. Persistent descent is one
 * source-ordered path; flat descent retains its canonical binary search. */
litryn_result litryn_editor_view_source_upper_bound(const litryn_editor_view *view, size_t position,
                                                    size_t *out_upper,
                                                    litryn_editor_view_query_work *out_work);

#endif
