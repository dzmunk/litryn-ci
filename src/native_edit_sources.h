#ifndef LITRYN_NATIVE_EDIT_SOURCES_H
#define LITRYN_NATIVE_EDIT_SOURCES_H
#include "native_edit_capture.h"
#include "stage_work.h"

/* A position can occur in many cells, lines and pages, in either reading direction.
 * The index's segment bounds only rule stops out. All candidates still go through
 * the same affinity, visibility, owner and range checks. */
typedef struct litryn_native_stop_search
{
    const litryn_native_edit_capture *capture;
    litryn_stage_work *work;
    bool full;
} litryn_native_stop_search;

typedef struct litryn_native_stop_cursor
{
    litryn_native_edit_source_reader reader;
    litryn_stage_work *work;
    size_t from, to, segment, next, end;
} litryn_native_stop_cursor;

/* Read stops within [from, to] in capture order. Full verification ignores the bounds
 * stored with each segment and checks every position. */
litryn_native_stop_cursor litryn_native_stops_in(const litryn_native_stop_search *q, size_t from,
                                                 size_t to);
bool litryn_native_stop_next(litryn_native_stop_cursor *c, litryn_result *status, size_t *stop,
                             litryn_native_edit_source *source);
#endif
