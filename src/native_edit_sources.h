#ifndef LITRYN_NATIVE_EDIT_SOURCES_H
#define LITRYN_NATIVE_EDIT_SOURCES_H
#include "native_edit_capture.h"
#include "stage_work.h"

/* The capture's stop sources as it makes them: the stops of the lines it builds on a page are
 * staged, then kept as one chunk when the page ends or a placed run follows; a passed page's or
 * moved line's are the parts of its last capture's segments that hold them, placed. */
typedef struct litryn_native_source_builder
{
    litryn_allocator chunks; /* Makes the chunks: the records allocator when valid. */
    litryn_vector staged;    /* litryn_native_edit_source: the line being built's stops. */
    litryn_vector segments;  /* Placed and made segments, in stop order. */
    size_t stops;            /* Stops so far. */
    size_t kept;             /* Segments placed from the last capture's chunks. */
} litryn_native_source_builder;

/* Whether two allocators are one. */
static inline bool litryn_capture_same_allocator(litryn_allocator x, litryn_allocator y)
{
    return x.user == y.user && x.allocate == y.allocate && x.deallocate == y.deallocate;
}

/* Append stops to staged, cutting at page boundaries. Passing a slice cuts
 * any pending run. Finish transfers ownership of the segments to the capture.
 * Destroy the builder on every path. */
litryn_result litryn_native_source_init(litryn_native_source_builder *b, litryn_allocator a,
                                        litryn_allocator records);
litryn_result litryn_native_source_cut(litryn_native_source_builder *b);
litryn_result litryn_native_source_pass(litryn_native_source_builder *b,
                                        const litryn_native_edit_capture *was, size_t first,
                                        size_t count, size_t delta, litryn_allocator share);
litryn_result litryn_native_source_finish(litryn_native_source_builder *b,
                                          litryn_native_edit_capture *v);
void litryn_native_source_destroy(litryn_native_source_builder *b);
void litryn_native_edit_sources_release(litryn_vector *segments);

/* A position can occur in many cells, lines and pages, in either reading direction.
 * The capture's segment bounds only rule stops out. All candidates still go through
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
