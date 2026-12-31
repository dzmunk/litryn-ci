#ifndef LITRYN_NATIVE_EDIT_CAPTURE_H
#define LITRYN_NATIVE_EDIT_CAPTURE_H
#include "inspection_capture.h"
#include "native_edit.h"

/* Private, native-only stop evidence. Dense order is identical to query stop IDs;
 * source/revision belong to the query identity. Never serialized to Wasm. */
typedef struct litryn_native_edit_source
{
    size_t position;
    litryn_authored_edit_affinity affinity;
} litryn_native_edit_source;

/* A run of stops' sources kept in a chunk (PUBLISHING "Proportionate updates"):
 * immutable once built, freed with its last reference, so a later capture of the story passes it
 * on instead of copying it. Its positions are relative to the segment's base (SIZE_MAX: none). */
typedef struct litryn_native_edit_source_chunk litryn_native_edit_source_chunk;

typedef struct litryn_native_edit_source_segment
{
    const litryn_native_edit_source_chunk *chunk;
    const litryn_native_edit_source *stops; /* Positions relative to base. */
    size_t first, count;                    /* Its stops' numbers in the capture. */
    size_t base;
    /* Greatest relative position in the whole chunk (zero when none). A slice keeps
     * that bound. The closed interval from base to base + reach may wrap. */
    size_t reach;
    /* Greatest end through this segment and least start from here to the last. */
    size_t prefix_end, suffix_start;
} litryn_native_edit_source_segment;

typedef struct litryn_native_edit_capture
{
    litryn_native_edit *geometry;
    /* Every stop's source, two per cell in the index's cell order, as segments in stop order
     * (read through litryn_native_edit_source_read). */
    litryn_vector source_segments;
    size_t stop_count;
    size_t sources_kept;   /* Segments placed from the last capture's chunks (diagnostic). */
    size_t reserved_cells; /* Cells reserved for lines this capture builds. */
    size_t break_clusters; /* Clusters read to reserve cells for hard breaks. */
    size_t lines_passed;   /* Moved lines whose cells were the last capture's (diagnostic). */
    size_t read_cells;     /* Cells of kept pages and lines read again for their word edges. */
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

/* The range of an earlier capture's segments for a page: they are in the display's page order. */
litryn_result litryn_native_edit_page_range(const litryn_native_edit *index, size_t page,
                                            size_t *visits, size_t limit, size_t *first,
                                            size_t *end);
/* Check index quotas including passed pages and return the storage
 * needed for cells that this capture builds. */
litryn_result litryn_native_edit_cell_bound(litryn_allocator a, const litryn_text_display_view *d,
                                            const litryn_evaluated_snapshot *s,
                                            const litryn_forward_targets *targets,
                                            litryn_native_gaps *gaps,
                                            const litryn_inspection_reuse *reuse,
                                            litryn_native_edit_limits limits, size_t *out,
                                            size_t *visited);

/* Reads stop sources in any order, in constant time while the order is the capture's: it keeps
 * the segment of the last read. Zero-initialize, then set capture. */
typedef struct litryn_native_edit_source_reader
{
    const litryn_native_edit_capture *capture;
    size_t segment;
} litryn_native_edit_source_reader;

/* Stop i's source with its position made the capture's; refuses a stop past the capture's. */
static inline litryn_result litryn_native_edit_source_read(litryn_native_edit_source_reader *r,
                                                           size_t i, litryn_native_edit_source *out)
{
    const litryn_native_edit_capture *c = r->capture;
    const litryn_native_edit_source_segment *g = c->source_segments.data;
    const size_t n = c->source_segments.length;
    if (i >= c->stop_count || !n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t k = r->segment < n ? r->segment : 0;
    if (i < g[k].first || i - g[k].first >= g[k].count)
    {
        if (k + 1 < n && i >= g[k + 1].first && i - g[k + 1].first < g[k + 1].count)
        {
            ++k;
        }
        else
        {
            size_t lo = 0;
            size_t hi = n;
            while (hi - lo > 1)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (g[mid].first <= i)
                {
                    lo = mid;
                }
                else
                {
                    hi = mid;
                }
            }
            k = lo;
        }
        r->segment = k;
    }
    const litryn_native_edit_source *s = &g[k].stops[i - g[k].first];
    *out = (litryn_native_edit_source){s->position == SIZE_MAX ? SIZE_MAX : g[k].base + s->position,
                                       s->affinity};
    return LITRYN_OK;
}

/* Whether two edit captures hold equal cells and stop sources on the pages x's display `view`
 * makes exact (NULL: every page, and as many of each, and equal line boxes), x holding none on
 * another page. */
bool litryn_native_edit_captures_equal(const litryn_native_edit_capture *x,
                                       const litryn_native_edit_capture *y,
                                       const litryn_text_display_view *view);
#endif
