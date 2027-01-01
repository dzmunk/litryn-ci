#ifndef LITRYN_NATIVE_EDIT_CAPTURE_H
#define LITRYN_NATIVE_EDIT_CAPTURE_H
#include "inspection_capture.h"
#include "native_edit.h"

/* Private and native: its index's stops say where they stand in the source, which no packet holds.
 * Source and revision belong to the query identity. */
typedef struct litryn_native_edit_capture
{
    litryn_native_edit *geometry;
    size_t stop_count;   /* Two for each cell, in the index's cell order. */
    size_t made_cells;   /* Cells of the lines this capture builds. */
    size_t lines_passed; /* Moved lines whose cells were the last capture's (diagnostic). */
    size_t read_cells;   /* Cells of kept pages and lines read again for their word edges. */
    size_t word_bytes, word_boundaries, word_visits;
    size_t edge_visits;  /* The cells, targets and text read for word and sentence edges. */
    size_t edge_targets; /* The targets of the cells, and the paragraphs, whose edges were read. */
    size_t visits,
        storage_bytes; /* Mapping visits plus index reservation; retained source/query storage. */
} litryn_native_edit_capture;

/* `records` keeps the index's page chunks, which a later capture of the story takes for the pages
 * and lines that are its own (`reuse`, as litryn_inspection_capture_bands): it must outlive every
 * index that may reference them. A zero allocator gives the index its own chunks and takes
 * nothing. */
litryn_result
litryn_native_edit_capture_create(litryn_allocator, litryn_record_store records,
                                  const litryn_render_frame *, const litryn_native_inspection *,
                                  const litryn_forward_targets *, litryn_native_gaps *,
                                  const litryn_authored_result *, const litryn_inspection_reuse *,
                                  litryn_native_edit_limits, litryn_native_edit_capture *);
void litryn_native_edit_capture_destroy(litryn_native_edit_capture *);

/* Reads stop sources in any order, in constant time while the order is the capture's.
 * Zero-initialize, then set capture. */
typedef struct litryn_native_edit_source_reader
{
    const litryn_native_edit_capture *capture;
    litryn_native_edit_reader cells;
} litryn_native_edit_source_reader;

/* Stop i's source; refuses a stop past the capture's. */
static inline litryn_result litryn_native_edit_source_read(litryn_native_edit_source_reader *r,
                                                           size_t i, litryn_native_edit_source *out)
{
    if (i >= r->capture->stop_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_edit_segment *g = r->cells.current;
    if (!g || i / 2 < g->first_cell || i / 2 - g->first_cell >= g->count)
    {
        r->cells.index = r->capture->geometry;
        const litryn_result s = litryn_native_edit_reader_seek(&r->cells, i / 2);
        if (s != LITRYN_OK)
        {
            return s;
        }
        g = r->cells.current;
    }
    *out = litryn_native_edit_segment_source(g, i / 2 - g->first_cell, i % 2 != 0);
    return LITRYN_OK;
}

/* Whether two edit captures hold equal cells and stop sources on the pages x's display `view`
 * makes exact (NULL: every page, and as many of each, and equal line boxes), x holding none on
 * another page. */
bool litryn_native_edit_captures_equal(const litryn_native_edit_capture *x,
                                       const litryn_native_edit_capture *y,
                                       const litryn_text_display_view *view);
#endif
