#ifndef LITRYN_INSPECTION_CAPTURE_H
#define LITRYN_INSPECTION_CAPTURE_H
#include "native_inspection.h"
#include "page_moves.h"

/* A line's top as its regions and cells have it: a framed column's first line raised by a first
 * baseline (`first-baseline`) reaches above its column, whose regions stop at its top. */
static inline litryn_i64 litryn_inspection_line_top(const litryn_text_display_view *d, size_t line,
                                                    litryn_i64 top)
{
    const litryn_i64 box = d->framed ? litryn_text_display_line_box(d, line).top : top;
    return top < box ? box : top;
}

/* Provider-produced page-local bounds of a draw. Empty is a proved empty outline, not a provider
 * failure. Provider work happens before capture, never while inspecting an immutable result. */
typedef struct litryn_inspection_outline
{
    litryn_i64 left, top, right, bottom;
    bool empty;
    bool lacks; /* Its face lacks the character (LITRYN_TYPESETTING_FACE_LACKS). */
} litryn_inspection_outline;

/* How the words of mapping m, which hold no target, are given: by an input shown more than once,
 * written in the source and shown by a component, or neither. */
static inline litryn_inspection_edit_state
litryn_inspection_words_given(const litryn_evaluated_snapshot *s,
                              litryn_evaluated_mapping_cursor *at,
                              const litryn_evaluated_mapping *m)
{
    return m->placed.forward != SIZE_MAX &&
                   litryn_content_forward_at(s->records.chunks, &at->occurrence, m->placed.forward)
                       .repeated
               ? LITRYN_INSPECTION_EDIT_REPEATED
           : m->source.owner.domain == LITRYN_FLOW_AUTHORED && m->placed.component != SIZE_MAX
               ? LITRYN_INSPECTION_EDIT_READONLY
               : LITRYN_INSPECTION_EDIT_NONE;
}

/* A line a capture builds, and where its draws' outlines start among those bounded for it
 * (litryn_font_outline_bounds): one a draw, line after line. */
typedef struct litryn_inspection_line
{
    size_t line, outline;
} litryn_inspection_line;

/* What a capture takes from the last one of the same story: the pages and lines the moves prove
 * show what a page or line of its display did. Their regions and cells are not read; they stand in
 * chunks both captures hold, so a capture that takes them is given the records allocator that
 * outlives both. */
typedef struct litryn_inspection_reuse
{
    const litryn_text_display *display, *previous_display;
    litryn_page_moves *moves; /* From previous_display's pages and lines to display's. */
    const litryn_native_inspection *inspection;           /* The last capture's. */
    const struct litryn_native_edit_capture *interaction; /* Likewise; editing capture only. */
    size_t *copied_regions; /* Regions rebuilt from held records instead of referenced. */
} litryn_inspection_reuse;

/* The exact lines whose regions a capture builds, litryn_inspection_line in line order: without
 * `reuse` every one, else those of no page taken whose regions do not pass on with their line's
 * move, which is told where in the last inspection they are (litryn_line_move.segment). They pass
 * on where the last inspection holds them in one segment and each is a cell or a glyph's outline
 * (the other kinds read the page's body or a gap) whose numbers the move has. *visits counts what
 * it read of the last inspection. After a failure *out holds nothing. */
litryn_result litryn_inspection_lines_built(litryn_allocator, const litryn_text_display *,
                                            const litryn_inspection_reuse *, litryn_vector *out,
                                            size_t *visits);

/* Cluster i of display line `line`, among its page's records, as a point and the caret take it: a
 * tab that ends its paragraph or a forced break's line reaches its stop, within its column, though
 * the line's extent leaves it out (litryn_line_compose_line.tab_rest). */
litryn_text_display_cluster litryn_inspection_cluster(const litryn_text_display_view *,
                                                      const litryn_text_display_page_records *,
                                                      const litryn_glyph_geometry_line *line,
                                                      size_t i);

/* A frame's inspection. `lines` are those it builds (litryn_inspection_lines_built, with the same
 * reuse) and `outlines` their draws'; every other exact line's regions are the last capture's.
 * Without `lines`, for a frame that is only output, nothing but the frame is given and it has no
 * component and no region: it tells the pages and their lines' boxes alone.
 * Each band (optional) is a blank region of its line, across its line's column, generated and
 * read-only (EDIT_REPEATED, no edit target), so a point there is no caret and grants no edit.
 * `records` keeps the page chunks, which a later capture of the story takes for the pages and lines
 * that are its own: it must outlive every inspection that may reference them. A zero allocator
 * gives the inspection its own chunks and takes nothing. Optional capture_visits excludes the
 * detached index constructor; unchanged on failure. */
litryn_result litryn_inspection_capture_bands(
    litryn_allocator, litryn_record_store records, const litryn_render_frame *,
    const litryn_vector *lines, const litryn_vector *outlines, const litryn_forward_targets *,
    litryn_native_gaps *, const litryn_inspection_reuse *, const litryn_vector *bands,
    litryn_inspection_limits, litryn_native_inspection **, size_t *capture_visits);
#endif
