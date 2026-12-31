#ifndef LITRYN_NATIVE_GAP_H
#define LITRYN_NATIVE_GAP_H
#include "forward_targets.h"
#include "render_frame.h"

/* Where the caret stands in a forwarded input with nothing in it: at the one cluster edge its words
 * would be read at, on line `line`. Geometry of one operation; it holds no source position. */
typedef struct litryn_native_gap_placement
{
    size_t target, component, page, line, logical;
    litryn_i64 x, left, right, top, bottom;
    bool singleton_right;
} litryn_native_gap_placement;

/* Reads the gaps on a frame's lines, a line at a time: what is shown on the line tells where each
 * stands. One at the line's start or end stands there unless the text goes on there on another
 * line. It borrows the frame and the targets. */
typedef struct litryn_native_gaps
{
    const litryn_render_frame *frame;
    const litryn_forward_targets *targets;
    litryn_text_display_view display;
    litryn_evaluated_snapshot semantics;
    /* No row from `from` on holds a gap before row `row`, whose text starts at `row_start`: both
     * SIZE_MAX where none does. */
    size_t from, row, row_start;
    size_t line, start, end; /* The line gone to, and the bytes it reads. */
    size_t next;             /* The gap read next, SIZE_MAX for none. */
    litryn_forward_cursor near;
    litryn_text_cursor text;
    litryn_evaluated_mapping_cursor mapped;
    litryn_content_cursor calls;
} litryn_native_gaps;

litryn_result litryn_native_gaps_of(const litryn_render_frame *, const litryn_forward_targets *,
                                    litryn_native_gaps *);

/* Whether the text holds a gap at all. */
static inline bool litryn_native_gaps_any(const litryn_native_gaps *g)
{
    return g->from || g->row != SIZE_MAX;
}

/* Goes to line `line`, of an exact page. */
void litryn_native_gaps_line(litryn_native_gaps *, size_t line);
/* The next gap on that line, in the order of the targets: false once there is no other. */
bool litryn_native_gaps_next(litryn_native_gaps *, litryn_native_gap_placement *);
#endif
