#ifndef LITRYN_NATIVE_INSPECTION_H
#define LITRYN_NATIVE_INSPECTION_H
#include "litryn/allocator.h"
#include "litryn/types.h"
#include "page_box.h"

/* Detached rectangular inspection, never a caret or an editing authority.
 * Coordinates are signed Q31.32 inches; nondegenerate cells are half-open.
 * No provider, source, VM or renderer is consulted by construction or queries. */
typedef struct litryn_native_inspection litryn_native_inspection;

typedef struct litryn_inspection_identity
{
    litryn_u64 frame, resources, evaluation, source, revision, source_length;
} litryn_inspection_identity;

typedef struct litryn_inspection_component
{
    size_t parent, end; /* preorder [self,end), SIZE_MAX parent denotes root */
} litryn_inspection_component;

typedef enum litryn_inspection_region_kind
{
    LITRYN_INSPECTION_CELL = 1,
    LITRYN_INSPECTION_OUTLINE = 2,
    LITRYN_INSPECTION_BLANK = 3,
    LITRYN_INSPECTION_GAP = 4
} litryn_inspection_region_kind;

typedef enum litryn_inspection_edit_state
{
    LITRYN_INSPECTION_EDIT_NONE,
    LITRYN_INSPECTION_EDIT_TARGET,
    LITRYN_INSPECTION_EDIT_READONLY,
    LITRYN_INSPECTION_EDIT_REPEATED,
    LITRYN_INSPECTION_EDIT_MIXED
} litryn_inspection_edit_state;

typedef struct litryn_inspection_region
{
    litryn_i64 left, top, right, bottom;
    size_t cluster; /* SIZE_MAX: none. */
    /* 32-bit, a representation width like the display's: capture refuses past it. */
    litryn_u32 page, line, first_contributor, contributor_count;
    litryn_inspection_region_kind kind;
    bool ordinary, layout_generated;
    bool direct_source; /* Explicit story source admission; no generated contributor. */
    litryn_inspection_edit_state edit_state;
    size_t edit_target; /* Meaningful only for EDIT_TARGET; otherwise zero. */
} litryn_inspection_region;

typedef struct litryn_inspection_descriptors
{
    litryn_inspection_identity identity;
    size_t pages, lines, clusters;
    const litryn_inspection_component *components;
    size_t component_count;
    const litryn_inspection_region *regions;
    size_t region_count;
    const size_t *contributors; /* nearest component IDs, strictly increasing per region */
    size_t contributor_count;
    size_t edit_target_count;
    const litryn_page_box *page_boxes;
    bool framed;
    const litryn_line_box *line_boxes; /* Exactly lines entries when framed. */
} litryn_inspection_descriptors;

/* What an inspection holds and answers, without its records: regions and contributors are kept in
 * page chunks (litryn_inspection_segment) and read through litryn_native_inspection_region,
 * litryn_native_inspection_contributor or a segment. */
typedef struct litryn_inspection_view
{
    litryn_inspection_identity identity;
    size_t pages, lines, clusters;
    const litryn_inspection_component *components;
    size_t component_count;
    size_t region_count, contributor_count;
    size_t edit_target_count;
    const litryn_page_box *page_boxes;
    bool framed;
    const litryn_line_box *line_boxes;
    size_t segment_count;
} litryn_inspection_view;

/* One page's regions and contributors, relative to that page (LIVE_PUBLISHING, native records by
 * page): immutable once built, freed with its last reference. Every number is relative to a base
 * its segment holds: line and cluster to the page's, a contributor to its first component, an edit
 * target to the page's first. 32 bits, a representation width the chunk refuses past. */
typedef struct litryn_inspection_chunk litryn_inspection_chunk;

typedef struct litryn_inspection_chunk_region
{
    litryn_i64 left, top, right, bottom;
    litryn_u32 line, cluster; /* cluster UINT32_MAX: none. */
    litryn_u32 first_contributor, contributor_count;
    litryn_u32 edit_target;
    unsigned char kind, edit_state, flags; /* flags: ordinary 1, layout_generated 2, direct 4. */
} litryn_inspection_chunk_region;

/* What a run of a chunk's regions spans: its smallest and largest line, its first and last
 * cluster, its smallest and largest edit target and component (each relative to its segment's
 * bases, has_ false: none), and the bounds of its regions (before the segment's offsets). */
typedef struct litryn_inspection_chunk_extent
{
    litryn_u32 max_line, first_cluster, last_cluster, max_target, max_component;
    litryn_u32 min_line, min_target, min_component;
    bool has_clusters, has_targets, has_components;
    bool placed; /* Holds a blank or gap region, whose position the page's body bounds. */
    litryn_i64 left, top, right, bottom;
} litryn_inspection_chunk_extent;

/* Where a run of one chunk's regions stands in an inspection: its page, the global numbers of its
 * first region and contributor, the bases its relative numbers are added to and the offsets its
 * positions are. A segment is a whole chunk or, for lines moved from another page, the run of a
 * chunk's regions on some of its lines (LIVE_PUBLISHING, line records by reference): regions and
 * contributors then point into the chunk, a region's contributors are numbered from the chunk's
 * first less contributor_shift, and extent is the run's (a whole chunk's is the chunk's). */
typedef struct litryn_inspection_segment
{
    const litryn_inspection_chunk *chunk;
    const litryn_inspection_chunk_region *regions;
    const litryn_u32 *contributors;
    size_t region_count, contributor_count;
    size_t page, first_region, first_contributor;
    size_t line, cluster, component, target;
    size_t contributor_shift;
    litryn_i64 x, y;
    litryn_inspection_chunk_extent extent;
} litryn_inspection_segment;

/* Region i of a segment with every number made global. Inline: a caller reading two fields of
 * it pays for two. */
static inline litryn_inspection_region
litryn_inspection_segment_region(const litryn_inspection_segment *s, size_t i)
{
    const litryn_inspection_chunk_region *c = &s->regions[i];
    const bool targeted = c->edit_state == (unsigned char)LITRYN_INSPECTION_EDIT_TARGET;
    /* Each sum is a number the chunk was built from, so each fits its field again. */
    return (litryn_inspection_region){
        .left = c->left + s->x,
        .top = c->top + s->y,
        .right = c->right + s->x,
        .bottom = c->bottom + s->y,
        .cluster = c->cluster == UINT32_MAX ? SIZE_MAX : s->cluster + c->cluster,
        .page = (litryn_u32)s->page,
        .line = (litryn_u32)(s->line + c->line),
        .first_contributor =
            (litryn_u32)(s->first_contributor + c->first_contributor - s->contributor_shift),
        .contributor_count = c->contributor_count,
        .kind = (litryn_inspection_region_kind)c->kind,
        .ordinary = (c->flags & 1u) != 0,
        .layout_generated = (c->flags & 2u) != 0,
        .direct_source = (c->flags & 4u) != 0,
        .edit_state = (litryn_inspection_edit_state)c->edit_state,
        .edit_target = targeted ? s->target + c->edit_target : 0};
}

typedef struct litryn_inspection_limits
{
    size_t records, storage_bytes, depth, query_visits, candidates, coverage;
    /* For a host that hit-tests and selects elsewhere (the editor worker: the inspection module
     * does both from the packet): the bounding tree and the coverage index are not built, and
     * hit, frame_hit and coverage refuse. The descriptors are validated and nearest points and
     * page bounds answer as with them. */
    bool without_hits;
    /* With without_hits, for a reader that builds them when a query first needs them
     * (litryn_native_inspection_prepare). A decoded packet's edit index is then made without
     * points and movement too (litryn_native_edit_prepare). */
    bool deferred;
} litryn_inspection_limits;

typedef struct litryn_inspection_work
{
    size_t visits, storage_bytes, records; /* Constructor reservation, not query count. */
} litryn_inspection_work;

typedef enum litryn_inspection_outcome
{
    LITRYN_INSPECTION_NONE,
    LITRYN_INSPECTION_ORDINARY,
    LITRYN_INSPECTION_UNIQUE,
    LITRYN_INSPECTION_AMBIGUOUS
} litryn_inspection_outcome;

typedef struct litryn_inspection_hit
{
    litryn_inspection_outcome outcome;
    bool ordinary;
    size_t count, visits;
    size_t first_region, region_count;
    bool layout_generated;
    litryn_inspection_edit_state edit_state;
    size_t edit_target;
} litryn_inspection_hit;

/* Scratch is caller-owned and may change on failure. Published output arrays,
 * counts and records are unchanged on failure; they must not alias scratch. */
typedef struct litryn_inspection_scratch
{
    size_t *values;
    size_t capacity;
} litryn_inspection_scratch;

litryn_result litryn_native_inspection_create(litryn_allocator,
                                              const litryn_inspection_descriptors *,
                                              litryn_inspection_limits,
                                              litryn_native_inspection **);

/* The capacities, in elements, of the components, regions and contributors arrays handed over. */
typedef struct litryn_inspection_capacities
{
    size_t components, regions, contributors;
} litryn_inspection_capacities;

/* litryn_native_inspection_create that takes the descriptors' components, regions and
 * contributors arrays instead of copying them. Each was allocated with the allocator for its
 * capacity (at least its count). On success the inspection owns and frees them; on any failure
 * the caller still does. The other arrays are copied as by create. */
litryn_result litryn_native_inspection_adopt(litryn_allocator,
                                             const litryn_inspection_descriptors *,
                                             litryn_inspection_capacities, litryn_inspection_limits,
                                             litryn_native_inspection **);
/* An inspection from page chunks instead of record arrays: the descriptors give every count and
 * no regions or contributors; the segments partition them in order (one per page with regions,
 * pages increasing). Validated as create validates; on success the inspection holds its own
 * reference on each chunk, so the caller keeps (and releases) its references either way. With
 * sources (and from), segment k whose chunk is segment from[k] of inspection sources[k] (or NULL)
 * is checked by its extent, page box and line boxes instead of region by region, as when that
 * inspection was made, when those still hold. */
litryn_result litryn_native_inspection_assemble(
    litryn_allocator, const litryn_inspection_descriptors *, const litryn_inspection_segment *,
    const litryn_native_inspection *const *sources, const size_t *from, size_t,
    litryn_inspection_limits, litryn_native_inspection **);
/* One page's regions (global numbers, contiguous contributors starting at first_contributor,
 * contributors[0] being that contributor) as a new chunk with one reference, the caller's. The
 * segment's first region is zero: the caller sets it, as it sets a shared segment's bases. */
litryn_result litryn_inspection_chunk_build(litryn_allocator, const litryn_inspection_region *,
                                            size_t region_count, const size_t *contributors,
                                            size_t first_contributor, litryn_inspection_segment *);
void litryn_inspection_chunk_release(const litryn_inspection_chunk *);

litryn_inspection_chunk_extent litryn_inspection_chunk_extent_get(const litryn_inspection_chunk *);
/* How many regions a chunk holds. */
size_t litryn_inspection_chunk_regions(const litryn_inspection_chunk *);
/* Regions [first, end) of segment g on their own, as a segment of the same chunk: its bases,
 * offsets and global numbers g's (first_region and first_contributor the caller's to set), its
 * extent theirs. */
litryn_inspection_segment litryn_inspection_segment_range(const litryn_inspection_segment *g,
                                                          size_t first, size_t end);
/* Builds the region tree and coverage of an inspection made deferred (litryn_inspection_limits
 * .deferred) and not yet built: hit, frame_hit and coverage then answer as they would have.
 * Admission is unchanged: every check is made at construction. A refusal leaves both unbuilt and
 * every other answer as before. An inspection that has them succeeds at once; one made
 * without_hits and not deferred refuses. */
litryn_result litryn_native_inspection_prepare(litryn_native_inspection *);
void litryn_native_inspection_destroy(litryn_native_inspection *);
litryn_result litryn_native_inspection_get(const litryn_native_inspection *,
                                           litryn_inspection_view *, litryn_inspection_work *);
/* Region i, contributor i (a component number) and segment k, as the view numbers them. */
litryn_result litryn_native_inspection_region(const litryn_native_inspection *, size_t i,
                                              litryn_inspection_region *);
litryn_result litryn_native_inspection_contributor(const litryn_native_inspection *, size_t i,
                                                   size_t *);
litryn_result litryn_native_inspection_segment(const litryn_native_inspection *, size_t k,
                                               litryn_inspection_segment *);

/* Reads regions and contributors in any order, in constant time while the order is the
 * inspection's: it keeps the segment of the last read. Zero-initialize, then set inspection. */
typedef struct litryn_inspection_reader
{
    const litryn_native_inspection *inspection;
    /* Filled on the first read (litryn_inspection_reader_seek): the inspection's segments. */
    const litryn_inspection_segment *segments;
    size_t segment_count, region_count, contributor_count;
    const litryn_inspection_segment *regions, *contributors; /* The last read's segments. */
    bool bound;
} litryn_inspection_reader;

/* Points the reader at the segment holding region i (contributor i when `contributor`), binding
 * it to its inspection first; refuses an index past the inspection's. */
litryn_result litryn_inspection_reader_seek(litryn_inspection_reader *, size_t i, bool contributor);

static inline litryn_result litryn_inspection_read_region(litryn_inspection_reader *r, size_t i,
                                                          litryn_inspection_region *out)
{
    const litryn_inspection_segment *g = r->regions;
    if (!g || i < g->first_region || i - g->first_region >= g->region_count)
    {
        const litryn_result s = litryn_inspection_reader_seek(r, i, false);
        if (s != LITRYN_OK)
        {
            return s;
        }
        g = r->regions;
    }
    *out = litryn_inspection_segment_region(g, i - g->first_region);
    return LITRYN_OK;
}

static inline litryn_result litryn_inspection_read_contributor(litryn_inspection_reader *r,
                                                               size_t i, size_t *out)
{
    const litryn_inspection_segment *g = r->contributors;
    if (!g || i < g->first_contributor || i - g->first_contributor >= g->contributor_count)
    {
        const litryn_result s = litryn_inspection_reader_seek(r, i, true);
        if (s != LITRYN_OK)
        {
            return s;
        }
        g = r->contributors;
    }
    *out = g->component + g->contributors[i - g->first_contributor];
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_hit(const litryn_native_inspection *,
                                           litryn_inspection_identity, size_t page, litryn_i64 x,
                                           litryn_i64 y, litryn_inspection_scratch,
                                           size_t *components, size_t capacity,
                                           litryn_inspection_hit *);
litryn_result litryn_native_inspection_coverage(const litryn_native_inspection *,
                                                litryn_inspection_identity, size_t component,
                                                litryn_inspection_scratch, size_t *regions,
                                                size_t capacity, size_t *count, size_t *work);
/* Project a blank-page click onto the nearest native region, preferring the
 * containing column, then vertical/horizontal distance. Includes read-only regions:
 * callers must run the complete hit union and native caret query at the returned
 * point. Equal-distance different owners refuse; no permission comes from proximity.
 * Outputs are unchanged on failure. Work is bounded by query_visits. */
litryn_result litryn_native_inspection_nearest(const litryn_native_inspection *,
                                               litryn_inspection_identity, size_t page,
                                               litryn_i64 x, litryn_i64 y, litryn_i64 *near_x,
                                               litryn_i64 *near_y, bool *found, size_t *work);
/* The same two queries over one graph frame's lines (`frame`, SIZE_MAX for all of them), at a point
 * in that frame's local coordinates. Frames whose local boxes overlap on a page stay distinct, so
 * a caret is never placed by geometry alone in another frame painting elsewhere. */
litryn_result litryn_native_inspection_frame_hit(const litryn_native_inspection *,
                                                 litryn_inspection_identity, size_t frame,
                                                 size_t page, litryn_i64 x, litryn_i64 y,
                                                 litryn_inspection_scratch, size_t *components,
                                                 size_t capacity, litryn_inspection_hit *);
litryn_result litryn_native_inspection_frame_nearest(const litryn_native_inspection *,
                                                     litryn_inspection_identity, size_t frame,
                                                     size_t page, litryn_i64 x, litryn_i64 y,
                                                     litryn_i64 *near_x, litryn_i64 *near_y,
                                                     bool *found, size_t *work);
/* Approximate screen input only: nearest Q31.32, ties away from zero. */
litryn_result litryn_native_inspection_coordinate(double inches, litryn_i64 *);
/* Native region union for host overflow allocation only, never a hit cell. */
litryn_result litryn_native_inspection_page_bounds(const litryn_native_inspection *,
                                                   litryn_inspection_identity, size_t page,
                                                   litryn_inspection_region *, bool *present);
#endif
