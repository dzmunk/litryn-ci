#ifndef LITRYN_NATIVE_INSPECTION_H
#define LITRYN_NATIVE_INSPECTION_H
#include "litryn/allocator.h"
#include "litryn/types.h"
#include "page_box.h"
#include "page_line_boxes.h"
#include "record_ids.h"

/* Detached rectangular inspection, never a caret or an editing authority.
 * Coordinates are signed Q31.32 inches; nondegenerate cells are half-open.
 * No provider, source, VM or renderer is consulted by construction or queries. */
typedef struct litryn_native_inspection litryn_native_inspection;

typedef struct litryn_inspection_identity
{
    litryn_u64 frame, resources, evaluation, source, revision, source_length;
} litryn_inspection_identity;

/* One of a publication's texts: how many lines, edit targets, navigation groups and components are
 * its own. Each kind is numbered text by text, so a text's own numbers stand after those of the
 * texts before it. A written text's lines stand on any page; a copy of a repeated one is `page`'s
 * alone. */
typedef struct litryn_inspection_text
{
    size_t lines, targets, groups, components;
    size_t page; /* SIZE_MAX for a written text. */
} litryn_inspection_text;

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
    /* The first region, its cell, of a character that stands for bytes that are no text
     * (LITRYN_TEXT_ITEM_MALFORMED), or that no font of the document holds
     * (LITRYN_TYPESETTING_FACE_LACKS). */
    bool stands_in;
    litryn_inspection_edit_state edit_state;
    size_t edit_target; /* Meaningful only for EDIT_TARGET; otherwise zero. */
} litryn_inspection_region;

typedef struct litryn_inspection_descriptors
{
    litryn_inspection_identity identity;
    size_t pages, lines, clusters;
    size_t component_count; /* The placements of calls (litryn_content_component), by number. */
    const litryn_inspection_region *regions;
    size_t region_count;
    const size_t *contributors; /* nearest component IDs, strictly increasing per region */
    size_t contributor_count;
    size_t edit_target_count;
    const litryn_page_box *page_boxes;
    bool framed;
    /* When framed, the lines' boxes: `rows` (page_line_boxes.h), which the inspection holds, or
     * else `line_boxes`, exactly lines entries, made into its own. */
    const litryn_line_box *line_boxes;
    const litryn_page_rows *rows;
    /* Its texts, which its rows' runs name (litryn_line_run.text): the written ones, then the
     * copies in page order, their numbers together the counts above. None: one text has every
     * number. */
    const litryn_inspection_text *texts;
    size_t text_count;
} litryn_inspection_descriptors;

/* What an inspection holds and answers, without its records: regions and contributors are kept in
 * page chunks (litryn_inspection_segment) and read through litryn_native_inspection_region,
 * litryn_native_inspection_contributor or a segment. */
typedef struct litryn_inspection_view
{
    litryn_inspection_identity identity;
    size_t pages, lines, clusters;
    size_t component_count;
    size_t region_count, contributor_count;
    size_t edit_target_count;
    const litryn_page_box *page_boxes;
    bool framed;
    /* When framed: its pages' lines and their boxes, which the inspection holds
     * (litryn_native_inspection_line_box); else NULL. */
    const litryn_page_rows *rows;
    const litryn_inspection_text *texts; /* As its descriptors gave them. */
    size_t text_count;
    size_t segment_count;
    /* The regions read and checked one by one when it was made; the others were in segments
     * proved by their extents (litryn_native_inspection_assemble). */
    size_t checked_regions;
    /* The page entries its making's line box lookups read past (litryn_page_rows_box). */
    size_t box_walks;
} litryn_inspection_view;

/* One page's regions and contributors, relative to that page (PUBLISHING
 * "Proportionate updates"): immutable once built, freed with its last reference. Every number is
 * relative to a base its segment holds: line and cluster to the page's, a contributor to its first
 * component, an edit target to the page's first. 32 bits, a representation width the chunk refuses
 * past. */
typedef struct litryn_inspection_chunk litryn_inspection_chunk;

/* 40 bytes. A region's left and top are 40-bit signed numbers (high byte and low word), its width
 * and height 32-bit (a width of WIDE marks a wide region): exact for any region within 128 inches
 * of its page's origin and under an inch (2^32 units) across, which is every outline and almost
 * every cell. Any other region (a blank,
 * which spans its line; a cell an inch wide; a number out of range) is wide: width WIDE, its box
 * kept whole beside the chunk's records (litryn_inspection_chunk_box). */
#define LITRYN_INSPECTION_CHUNK_WIDE UINT32_MAX

typedef struct litryn_inspection_chunk_region
{
    litryn_u32 left, top; /* Low 32 bits. */
    litryn_u32 width, height;
    litryn_u32 line, cluster; /* cluster UINT32_MAX: none. */
    litryn_u32 first_contributor, contributor_count;
    litryn_u32 edit_target;
    signed char left_high, top_high;
    unsigned char kind;  /* kind | edit_state << 3 */
    unsigned char flags; /* ordinary 1, layout_generated 2, direct 4, stands_in 8. */
} litryn_inspection_chunk_region;

/* What a run of a chunk's regions spans: its smallest and largest line, its first and last
 * cluster, its smallest and largest edit target and component (each relative to its segment's
 * bases, has_ false: none), and the bounds of its regions (before the segment's offsets). */
typedef struct litryn_inspection_chunk_extent
{
    litryn_u32 max_line, first_cluster, last_cluster, max_target, max_component;
    litryn_u32 min_line, min_target, min_component;
    bool has_clusters, has_targets, has_components;
    /* Every flag its regions have, and 16 where one is a blank or a gap, whose position the page's
     * body bounds. */
    unsigned char flags;
    litryn_i64 left, top, right, bottom;
    /* The top of its highest region that is no outline and the bottom of its lowest (has_cells):
     * these lie within their line box's height, an outline need not. */
    bool has_cells;
    litryn_i64 cell_top, cell_bottom;
} litryn_inspection_chunk_extent;

/* Where a run of one chunk's regions stands in an inspection: its page, the global numbers of its
 * first region and contributor, the bases its relative numbers are added to and the offsets its
 * positions are. A segment is a whole chunk or, for lines moved from another page, the run of a
 * chunk's regions on some of its lines (PUBLISHING "Proportionate updates"): regions and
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

/* The box of a wide region of chunk c (left, top, right, bottom). */
void litryn_inspection_chunk_box(const litryn_inspection_chunk *c,
                                 const litryn_inspection_chunk_region *r, litryn_i64 box[4]);

/* A chunk region's box as built (before its segment's offsets). */
static inline void litryn_inspection_chunk_region_box(const litryn_inspection_chunk *chunk,
                                                      const litryn_inspection_chunk_region *c,
                                                      litryn_i64 box[4])
{
    if (c->width == LITRYN_INSPECTION_CHUNK_WIDE)
    {
        litryn_inspection_chunk_box(chunk, c, box);
        return;
    }
    /* High byte times 2^32 plus the low word: a 40-bit signed number, exact. */
    box[0] = (litryn_i64)c->left_high * INT64_C(4294967296) + (litryn_i64)c->left;
    box[1] = (litryn_i64)c->top_high * INT64_C(4294967296) + (litryn_i64)c->top;
    box[2] = box[0] + (litryn_i64)c->width;
    box[3] = box[1] + (litryn_i64)c->height;
}

/* The global line of region i of a segment: litryn_inspection_segment_region's, unboxed. */
static inline size_t litryn_inspection_segment_line(const litryn_inspection_segment *s, size_t i)
{
    return s->line + s->regions[i].line;
}

/* The fields an editing reader uses, without reconstructing the hit box or
 * contributor interval. A binding has exactly the full region's numbers. */
typedef struct litryn_inspection_binding
{
    size_t line, cluster, edit_target;
    litryn_inspection_edit_state edit_state;
    bool layout_generated;
} litryn_inspection_binding;

static inline litryn_inspection_binding
litryn_inspection_segment_binding(const litryn_inspection_segment *s, size_t i)
{
    const litryn_inspection_chunk_region *c = &s->regions[i];
    const unsigned edit_state = (unsigned)c->kind >> 3;
    return (litryn_inspection_binding){
        .line = litryn_inspection_segment_line(s, i),
        .cluster = c->cluster == UINT32_MAX ? SIZE_MAX : s->cluster + c->cluster,
        .layout_generated = (c->flags & 2u) != 0,
        .edit_state = (litryn_inspection_edit_state)edit_state,
        .edit_target =
            edit_state == (unsigned)LITRYN_INSPECTION_EDIT_TARGET ? s->target + c->edit_target : 0};
}

/* Region i of a segment with every number made global. Inline: a caller reading two fields of
 * it pays for two. */
static inline litryn_inspection_region
litryn_inspection_segment_region(const litryn_inspection_segment *s, size_t i)
{
    const litryn_inspection_chunk_region *c = &s->regions[i];
    const litryn_inspection_binding binding = litryn_inspection_segment_binding(s, i);
    litryn_i64 box[4];
    litryn_inspection_chunk_region_box(s->chunk, c, box);
    /* Each sum is a number the chunk was built from, so each fits its field again. */
    return (litryn_inspection_region){
        .left = box[0] + s->x,
        .top = box[1] + s->y,
        .right = box[2] + s->x,
        .bottom = box[3] + s->y,
        .cluster = binding.cluster,
        .page = (litryn_u32)s->page,
        .line = (litryn_u32)binding.line,
        .first_contributor =
            (litryn_u32)(s->first_contributor + c->first_contributor - s->contributor_shift),
        .contributor_count = c->contributor_count,
        .kind = (litryn_inspection_region_kind)(c->kind & 7u),
        .ordinary = (c->flags & 1u) != 0,
        .layout_generated = binding.layout_generated,
        .direct_source = (c->flags & 4u) != 0,
        .stands_in = (c->flags & 8u) != 0,
        .edit_state = binding.edit_state,
        .edit_target = binding.edit_target};
}

typedef struct litryn_inspection_limits
{
    size_t records, storage_bytes, query_visits, candidates, coverage;
    /* For a host that hit-tests elsewhere (the editor worker: the inspection module does, from the
     * packet): the bounding tree is not built, and hit and frame_hit refuse. The descriptors are
     * validated and every other query answers as with it. */
    bool without_hits;
    /* With without_hits, for a reader that builds it when a query first needs it
     * (litryn_native_inspection_prepare). A decoded packet's edit index is then made without
     * points and movement too (litryn_native_edit_prepare). */
    bool deferred;
    /* Capture only (litryn_inspection_capture_bands): a page's regions are staged at most this many
     * at a time (a run of moved lines' may add up to as many again) before they become a chunk, so
     * a page of a million regions stages a bounded part, not the page. Zero: 65536. */
    size_t part_regions;
} litryn_inspection_limits;

typedef struct litryn_inspection_work
{
    size_t visits, storage_bytes, records; /* Constructor reservation, not query count. */
} litryn_inspection_work;

/* What a query at a point finds: whether ordinary text is there, and how many components. */
typedef struct litryn_inspection_hit
{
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

/* An inspection from page chunks instead of record arrays: the descriptors give every count and
 * no regions or contributors; the segments partition them in order (pages not decreasing).
 * Validated as create validates; on success the inspection holds its own reference on each chunk,
 * so the caller keeps (and releases) its references either way. With sources (and from), segment k
 * that is segment from[k] of inspection sources[k] (or NULL), or a range of it moved with its line
 * boxes, is checked by its extent, page box and line boxes instead of region by region, as when
 * that inspection was made, when those still hold. */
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

/* A chunk just built, which nothing else holds, takes numbers from the session's counter: its own,
 * and with it a name for each of its lines (litryn_record_line_name), `kept` those of the lines
 * copied. Without a counter it stays as it is, unnumbered. */
litryn_result litryn_inspection_chunk_number(const litryn_inspection_chunk *, litryn_record_ids *,
                                             const litryn_record_kept *kept, size_t count);
/* The number of the chunk segment g's regions are of, zero for none, and which of the chunk's its
 * first one is. */
litryn_u64 litryn_inspection_segment_place(const litryn_inspection_segment *g, size_t *first);

/* How many regions a chunk holds. */
size_t litryn_inspection_chunk_regions(const litryn_inspection_chunk *);

/* One line's regions in a segment, from the chunk's line table: they end at `end` (relative to
 * the segment), the kinds they hold (bit 1 << kind), and whether any is an edit target or has
 * contributors. */
typedef struct litryn_inspection_line_run
{
    size_t end;
    unsigned kinds;
    bool targets, contributors;
    /* Every number global: the first region's first contributor and the line's contributor count,
     * whether each region's contributors follow the last's (tiled), the bounds of its regions and
     * their smallest cluster, edit target and component (has_: some region has one). */
    size_t first_contributor, contributor_count;
    bool tiled;
    litryn_i64 left, top, right, bottom;
    size_t min_cluster, min_target, min_component;
    bool has_cluster, has_target, has_component;
    litryn_u64 name; /* litryn_record_line_name; zero for none. */
} litryn_inspection_line_run;

/* The line whose regions start at region `at` of g, when g's chunk keeps a line table, a line
 * starts there and its regions lie within g: false otherwise (nothing written). */
bool litryn_inspection_segment_line_run(const litryn_inspection_segment *g, size_t at,
                                        litryn_inspection_line_run *out);
/* Regions [first, end) of segment g on their own, as a segment of the same chunk: its bases,
 * offsets and global numbers g's (first_region and first_contributor the caller's to set), its
 * extent theirs. */
litryn_inspection_segment litryn_inspection_segment_range(const litryn_inspection_segment *g,
                                                          size_t first, size_t end);
/* The first region of g, from region `first` on, on line `line` or a later one, g's regions being
 * in line order; its region_count for none. */
size_t litryn_inspection_segment_before(const litryn_inspection_segment *g, size_t first,
                                        size_t line);
/* Builds the region tree of an inspection made deferred (litryn_inspection_limits.deferred) and not
 * yet built: hit and frame_hit then answer as they would have. Admission is unchanged: every check
 * is made at construction. A refusal leaves it unbuilt and every other answer as before. An
 * inspection that has it succeeds at once; one made without_hits and not deferred refuses. */
litryn_result litryn_native_inspection_prepare(litryn_native_inspection *);
void litryn_native_inspection_destroy(litryn_native_inspection *);
litryn_result litryn_native_inspection_get(const litryn_native_inspection *,
                                           litryn_inspection_view *, litryn_inspection_work *);
/* The box of line `line` of a framed inspection. *page is a hint: the page read last, or any
 * number; it is set to the line's page, so reading lines in order finds each in constant time. */
litryn_result litryn_native_inspection_line_box(const litryn_native_inspection *, size_t line,
                                                size_t *page, litryn_line_box *);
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

static inline litryn_result litryn_inspection_bind_region(litryn_inspection_reader *r, size_t i)
{
    const litryn_inspection_segment *g = r->regions;
    return !g || i < g->first_region || i - g->first_region >= g->region_count
               ? litryn_inspection_reader_seek(r, i, false)
               : LITRYN_OK;
}

static inline litryn_result litryn_inspection_read_region(litryn_inspection_reader *r, size_t i,
                                                          litryn_inspection_region *out)
{
    const litryn_result status = litryn_inspection_bind_region(r, i);
    if (status == LITRYN_OK)
    {
        const litryn_inspection_segment *g = r->regions;
        *out = litryn_inspection_segment_region(g, i - g->first_region);
    }
    return status;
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

/* What is at a point: `components` its regions' nearest ones, each once and ascending. Which stand
 * in which is not told here: the text's own calls say it (litryn_content_component). */
litryn_result litryn_native_inspection_hit(const litryn_native_inspection *,
                                           litryn_inspection_identity, size_t page, litryn_i64 x,
                                           litryn_i64 y, litryn_inspection_scratch,
                                           size_t *components, size_t capacity,
                                           litryn_inspection_hit *);
/* The regions on pages [page, page_end) that components [component, end) are nearest to, in order.
 * It reads those pages' alone, and of them only the runs with such components. */
litryn_result litryn_native_inspection_coverage(const litryn_native_inspection *,
                                                litryn_inspection_identity, size_t component,
                                                size_t end, size_t page, size_t page_end,
                                                litryn_inspection_scratch, size_t *regions,
                                                size_t capacity, size_t *count, size_t *work);
/* The components a page's regions are nearest to, each once and ascending. */
litryn_result litryn_native_inspection_page_components(const litryn_native_inspection *,
                                                       litryn_inspection_identity, size_t page,
                                                       litryn_inspection_scratch,
                                                       size_t *components, size_t capacity,
                                                       size_t *count, size_t *work);
/* The regions of a page that say a character stands in there, in order. */
litryn_result litryn_native_inspection_stand_ins(const litryn_native_inspection *,
                                                 litryn_inspection_identity, size_t page,
                                                 litryn_inspection_scratch, size_t *regions,
                                                 size_t capacity, size_t *count, size_t *work);

/* The words a query at a point keeps to: whether those of an edit target are among them. */
typedef struct litryn_inspection_words
{
    bool (*hold)(void *context, size_t target);
    void *context;
} litryn_inspection_words;

/* litryn_native_inspection_hit, and the nearest query below, over one graph frame's lines
 * (`frame`, SIZE_MAX for all of them), at a point in that frame's local coordinates. Frames whose
 * local boxes overlap on a page stay distinct, so a caret is never placed by geometry alone in
 * another frame painting elsewhere. With `words` (NULL none) no region of others counts. */
litryn_result litryn_native_inspection_frame_hit(const litryn_native_inspection *,
                                                 litryn_inspection_identity, size_t frame,
                                                 size_t page, litryn_i64 x, litryn_i64 y,
                                                 const litryn_inspection_words *words,
                                                 litryn_inspection_scratch, size_t *components,
                                                 size_t capacity, litryn_inspection_hit *);
/* Project a blank-page click onto the nearest native region, preferring the
 * containing column, then vertical/horizontal distance, among the page's. Includes read-only
 * regions: callers must run the complete hit union and native caret query at the returned point.
 * Equal-distance different owners refuse; no permission comes from proximity. Outputs are unchanged
 * on failure. Work is bounded by query_visits. */
litryn_result litryn_native_inspection_frame_nearest(const litryn_native_inspection *,
                                                     litryn_inspection_identity, size_t frame,
                                                     size_t page, litryn_i64 x, litryn_i64 y,
                                                     const litryn_inspection_words *words,
                                                     litryn_i64 *near_x, litryn_i64 *near_y,
                                                     bool *found, size_t *work);
/* Approximate screen input only: nearest Q31.32, ties away from zero. */
litryn_result litryn_native_inspection_coordinate(double inches, litryn_i64 *);
/* Native region union for host overflow allocation only, never a hit cell. */
litryn_result litryn_native_inspection_page_bounds(const litryn_native_inspection *,
                                                   litryn_inspection_identity, size_t page,
                                                   litryn_inspection_region *, bool *present);
#endif
