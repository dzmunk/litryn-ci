#include "native_inspection.h"
#include "hash_slot.h"
#include <math.h>
#include <string.h>

#define REQUIRE(x) \
    do \
    { \
        if (!(x)) \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
    } while (0)
#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* Tree nodes number pages and regions in 32 bits, a representation width (DEVELOPMENT "No
 * artificial limits"): create refuses an inspection whose regions or pages it cannot number. EMPTY
 * marks no region. */
typedef struct node
{
    litryn_i64 left, top, right, bottom;
    litryn_u32 first_page, last_page, region;
} node;

#define EMPTY UINT32_MAX

/* Regions per leaf of the region tree: a query tests a leaf's regions one by one. */
#define LEAF_REGIONS 16u

typedef struct association
{
    size_t component, region;
} association;

/* One allocation: this header, then the regions, then the contributors. */
_Static_assert(sizeof(litryn_inspection_chunk_region) == 40, "a chunk region is 40 bytes");

/* A wide region's box (litryn_inspection_chunk_region): its region's index in the chunk. */
typedef struct wide_box
{
    litryn_i64 left, top, right, bottom;
    size_t region;
} wide_box;

/* The head, the regions, their contributors and the wide regions' boxes in region order, in one
 * allocation. */
/* One line's regions in a chunk, [first, first + count), and their extent (range_extent). */
typedef struct chunk_line
{
    size_t first, count;
    litryn_inspection_chunk_extent extent;
    unsigned kinds;             /* Bit 1 << kind of each. */
    bool targets, contributors; /* Any an edit target; any with contributors. */
    /* Its contributors' count, and whether each region's follow the last's. */
    size_t contributor_count;
    bool tiled;
    litryn_u64 name; /* litryn_record_line_name. */
} chunk_line;

struct litryn_inspection_chunk
{
    litryn_allocator allocator;
    size_t references, bytes;
    size_t region_count, contributor_count, wide_count;
    const wide_box *wide;
    litryn_inspection_chunk_extent extent; /* Relative to its segment's bases. */
    /* Its lines in region order, when each line's regions follow the last's and its contributors
     * theirs (line_count 0 otherwise): a range of whole lines takes its extent from them. */
    const chunk_line *lines;
    size_t line_count;
    litryn_u64 number; /* litryn_inspection_chunk_number; zero for none. */
};

#define CHUNK_HEAD \
    ((sizeof(litryn_inspection_chunk) + _Alignof(litryn_inspection_chunk_region) - 1) / \
     _Alignof(litryn_inspection_chunk_region) * _Alignof(litryn_inspection_chunk_region))

static void chunk_release(const litryn_inspection_chunk *c)
{
    if (c)
    {
        /* Only the count changes after a chunk is built; the records never do. */
        litryn_inspection_chunk *m = (litryn_inspection_chunk *)(void *)c;
        if (!--m->references)
        {
            litryn_deallocate(m->allocator, m, m->bytes, _Alignof(litryn_inspection_chunk));
        }
    }
}

static litryn_result relative(size_t value, size_t base, litryn_u32 *out)
{
    if (value < base)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (value - base >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT; /* Past the chunk's 32-bit width. */
    }
    *out = (litryn_u32)(value - base);
    return LITRYN_OK;
}

/* Whether a region's box takes the 40-byte form: left and top 40-bit signed, width under WIDE
 * (the wide mark) and height 32-bit. */
static bool narrow(const litryn_inspection_region *r)
{
    const litryn_i64 bound = INT64_C(1) << 39;
    /* A right or bottom before its left or top wraps past WIDE. */
    return r->left >= -bound && r->left < bound && r->top >= -bound && r->top < bound &&
           (litryn_u64)r->right - (litryn_u64)r->left < LITRYN_INSPECTION_CHUNK_WIDE &&
           (litryn_u64)r->bottom - (litryn_u64)r->top <= UINT32_MAX;
}

void litryn_inspection_chunk_box(const litryn_inspection_chunk *c,
                                 const litryn_inspection_chunk_region *r, litryn_i64 box[4])
{
    /* The chunk's regions follow its head; its wide boxes are in region order. */
    const litryn_inspection_chunk_region *regions =
        (const litryn_inspection_chunk_region *)(const void *)((const unsigned char *)c +
                                                               CHUNK_HEAD);
    const size_t at = (size_t)(r - regions);
    size_t lo = 0;
    size_t hi = c->wide_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (c->wide[mid].region < at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const wide_box *w = &c->wide[lo]; /* Present: the chunk was built with it. */
    box[0] = w->left;
    box[1] = w->top;
    box[2] = w->right;
    box[3] = w->bottom;
}

/* What regions [0, n) of chunk c and their contributors [0, m) span, relative to their segment's
 * bases. */
static litryn_inspection_chunk_extent range_extent(const litryn_inspection_chunk *c,
                                                   const litryn_inspection_chunk_region *regions,
                                                   size_t n, const litryn_u32 *contributors,
                                                   size_t m)
{
    litryn_inspection_chunk_extent e = {
        .first_cluster = UINT32_MAX, .min_line = UINT32_MAX, .min_target = UINT32_MAX};
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_inspection_chunk_region *w = &regions[i];
        const unsigned kind = w->kind & 7u;
        litryn_i64 box[4];
        litryn_inspection_chunk_region_box(c, w, box);
        e.max_line = w->line > e.max_line ? w->line : e.max_line;
        e.min_line = w->line < e.min_line ? w->line : e.min_line;
        if (w->cluster != UINT32_MAX)
        {
            e.has_clusters = true;
            e.first_cluster = w->cluster < e.first_cluster ? w->cluster : e.first_cluster;
            e.last_cluster = w->cluster > e.last_cluster ? w->cluster : e.last_cluster;
        }
        if ((unsigned)w->kind >> 3 == (unsigned)LITRYN_INSPECTION_EDIT_TARGET)
        {
            e.has_targets = true;
            e.max_target = w->edit_target > e.max_target ? w->edit_target : e.max_target;
            e.min_target = w->edit_target < e.min_target ? w->edit_target : e.min_target;
        }
        if (kind == (unsigned)LITRYN_INSPECTION_BLANK || kind == (unsigned)LITRYN_INSPECTION_GAP)
        {
            e.placed = true;
        }
        if (kind == (unsigned)LITRYN_INSPECTION_CELL)
        {
            e.cell_top = !e.has_cells || box[1] < e.cell_top ? box[1] : e.cell_top;
            e.cell_bottom = !e.has_cells || box[3] > e.cell_bottom ? box[3] : e.cell_bottom;
            e.has_cells = true;
        }
        e.left = !i || box[0] < e.left ? box[0] : e.left;
        e.top = !i || box[1] < e.top ? box[1] : e.top;
        e.right = !i || box[2] > e.right ? box[2] : e.right;
        e.bottom = !i || box[3] > e.bottom ? box[3] : e.bottom;
    }
    e.min_line = n ? e.min_line : 0;
    e.min_target = e.has_targets ? e.min_target : 0;
    e.min_component = UINT32_MAX;
    for (size_t i = 0; i < m; ++i)
    {
        e.has_components = true;
        e.max_component = contributors[i] > e.max_component ? contributors[i] : e.max_component;
        e.min_component = contributors[i] < e.min_component ? contributors[i] : e.min_component;
    }
    e.min_component = e.has_components ? e.min_component : 0;
    return e;
}

/* The extent of regions [a's, then b's]: range_extent over both, a's first. */
static void extent_merge(litryn_inspection_chunk_extent *a, const litryn_inspection_chunk_extent *b)
{
    a->max_line = b->max_line > a->max_line ? b->max_line : a->max_line;
    a->min_line = b->min_line < a->min_line ? b->min_line : a->min_line;
    if (b->has_clusters)
    {
        a->first_cluster = !a->has_clusters || b->first_cluster < a->first_cluster
                               ? b->first_cluster
                               : a->first_cluster;
        a->last_cluster = !a->has_clusters || b->last_cluster > a->last_cluster ? b->last_cluster
                                                                                : a->last_cluster;
        a->has_clusters = true;
    }
    if (b->has_targets)
    {
        a->max_target =
            !a->has_targets || b->max_target > a->max_target ? b->max_target : a->max_target;
        a->min_target =
            !a->has_targets || b->min_target < a->min_target ? b->min_target : a->min_target;
        a->has_targets = true;
    }
    if (b->has_components)
    {
        a->max_component = !a->has_components || b->max_component > a->max_component
                               ? b->max_component
                               : a->max_component;
        a->min_component = !a->has_components || b->min_component < a->min_component
                               ? b->min_component
                               : a->min_component;
        a->has_components = true;
    }
    a->placed = a->placed || b->placed;
    if (b->has_cells)
    {
        a->cell_top = !a->has_cells || b->cell_top < a->cell_top ? b->cell_top : a->cell_top;
        a->cell_bottom =
            !a->has_cells || b->cell_bottom > a->cell_bottom ? b->cell_bottom : a->cell_bottom;
        a->has_cells = true;
    }
    a->left = b->left < a->left ? b->left : a->left;
    a->top = b->top < a->top ? b->top : a->top;
    a->right = b->right > a->right ? b->right : a->right;
    a->bottom = b->bottom > a->bottom ? b->bottom : a->bottom;
}

/* The extent of chunk regions [first, end) when they are whole lines of its line table: false
 * otherwise. */
/* The entry of c's line table starting at region `first`, or line_count. */
static size_t line_starting(const litryn_inspection_chunk *c, size_t first)
{
    size_t lo = 0;
    size_t hi = c->line_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (c->lines[mid].first < first)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < c->line_count && c->lines[lo].first == first ? lo : c->line_count;
}

static bool lines_extent(const litryn_inspection_chunk *c, size_t first, size_t end,
                         litryn_inspection_chunk_extent *out)
{
    if (!c->line_count || first >= end)
    {
        return false;
    }
    const size_t lo = line_starting(c, first);
    if (lo == c->line_count)
    {
        return false;
    }
    litryn_inspection_chunk_extent e = c->lines[lo].extent;
    size_t at = first + c->lines[lo].count;
    for (size_t k = lo + 1; at < end; ++k)
    {
        if (k == c->line_count || c->lines[k].first != at)
        {
            return false;
        }
        extent_merge(&e, &c->lines[k].extent);
        at += c->lines[k].count;
    }
    if (at != end)
    {
        return false;
    }
    *out = e;
    return true;
}

size_t litryn_inspection_segment_before(const litryn_inspection_segment *g, size_t first,
                                        size_t line)
{
    if (g->line + g->extent.max_line < line)
    {
        return g->region_count;
    }
    size_t hi = g->line + g->extent.min_line < line ? g->region_count : first;
    while (first < hi)
    {
        const size_t mid = first + (hi - first) / 2;
        if (litryn_inspection_segment_line(g, mid) < line)
        {
            first = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return first;
}

litryn_inspection_segment litryn_inspection_segment_range(const litryn_inspection_segment *g,
                                                          size_t first, size_t end)
{
    litryn_inspection_segment r = *g;
    if (!g->chunk || first >= end || end > g->region_count)
    {
        return (litryn_inspection_segment){0};
    }
    /* Contributor numbers in a chunk's regions count from the chunk's first contributor. */
    const size_t from = g->regions[first].first_contributor;
    const size_t to =
        (size_t)g->regions[end - 1].first_contributor + g->regions[end - 1].contributor_count;
    r.regions = g->regions + first;
    r.region_count = end - first;
    r.contributors = g->contributors + (from - g->contributor_shift);
    r.contributor_count = to - from;
    r.contributor_shift = from;
    /* Whole lines take their extent from the chunk's line table (its regions are the chunk's
     * from the segment's first on). */
    const litryn_inspection_chunk_region *all =
        (const litryn_inspection_chunk_region *)(const void *)((const unsigned char *)g->chunk +
                                                               CHUNK_HEAD);
    const size_t base = (size_t)(g->regions - all);
    if (!lines_extent(g->chunk, base + first, base + end, &r.extent))
    {
        r.extent =
            range_extent(g->chunk, r.regions, r.region_count, r.contributors, r.contributor_count);
    }
    return r;
}

bool litryn_inspection_segment_line_run(const litryn_inspection_segment *g, size_t at,
                                        litryn_inspection_line_run *out)
{
    const litryn_inspection_chunk *c = g->chunk;
    if (!c || !c->line_count || at >= g->region_count)
    {
        return false;
    }
    const litryn_inspection_chunk_region *all =
        (const litryn_inspection_chunk_region *)(const void *)((const unsigned char *)c +
                                                               CHUNK_HEAD);
    const size_t base = (size_t)(g->regions - all);
    const size_t k = line_starting(c, base + at);
    if (k == c->line_count || c->lines[k].count > g->region_count - at)
    {
        return false;
    }
    const chunk_line *l = &c->lines[k];
    const litryn_inspection_chunk_extent *e = &l->extent;
    *out = (litryn_inspection_line_run){.end = at + l->count,
                                        .kinds = l->kinds,
                                        .targets = l->targets,
                                        .contributors = l->contributors,
                                        .first_contributor = g->first_contributor +
                                                             g->regions[at].first_contributor -
                                                             g->contributor_shift,
                                        .contributor_count = l->contributor_count,
                                        .tiled = l->tiled,
                                        .left = e->left + g->x,
                                        .top = e->top + g->y,
                                        .right = e->right + g->x,
                                        .bottom = e->bottom + g->y,
                                        .min_cluster = g->cluster + e->first_cluster,
                                        .min_target = g->target + e->min_target,
                                        .min_component = g->component + e->min_component,
                                        .has_cluster = e->has_clusters,
                                        .has_target = e->has_targets,
                                        .has_component = e->has_components,
                                        .name = l->name};
    return true;
}

/* Regions [first, end) of in, one page's, and their contributors as one chunk; the segment's
 * page, first region and first contributor are the input's, its bases the smallest values. */
static litryn_result chunk_make(litryn_allocator a, const litryn_inspection_region *in,
                                size_t first, size_t end, const size_t *values,
                                litryn_inspection_segment *out)
{
    const size_t contributor = in[first].first_contributor;
    const size_t contributors =
        (size_t)in[end - 1].first_contributor + in[end - 1].contributor_count - contributor;
    size_t line = SIZE_MAX;
    size_t cluster = SIZE_MAX;
    size_t component = SIZE_MAX;
    size_t target = SIZE_MAX;
    size_t wide = 0;
    /* Its lines' runs of regions, a table when their contributors follow one another too. */
    size_t runs = 0;
    bool tiled = true;
    for (size_t i = first; i < end; ++i)
    {
        if (i == first || in[i].line != in[i - 1].line)
        {
            ++runs;
            tiled = tiled &&
                    (i == first || in[i].first_contributor ==
                                       in[i - 1].first_contributor + in[i - 1].contributor_count);
        }
        wide += !narrow(&in[i]);
        line = in[i].line < line ? in[i].line : line;
        cluster = in[i].cluster < cluster ? in[i].cluster : cluster;
        if (in[i].edit_state == LITRYN_INSPECTION_EDIT_TARGET)
        {
            target = in[i].edit_target < target ? in[i].edit_target : target;
        }
    }
    for (size_t i = 0; i < contributors; ++i)
    {
        const size_t c = values[i];
        component = c < component ? c : component;
    }
    *out = (litryn_inspection_segment){.region_count = end - first,
                                       .contributor_count = contributors,
                                       .page = in[first].page,
                                       .first_region = first,
                                       .first_contributor = contributor,
                                       .line = line,
                                       .cluster = cluster == SIZE_MAX ? 0 : cluster,
                                       .component = component == SIZE_MAX ? 0 : component,
                                       .target = target == SIZE_MAX ? 0 : target};
    if (out->region_count >= UINT32_MAX || contributors >= UINT32_MAX ||
        out->region_count > (SIZE_MAX - CHUNK_HEAD) / sizeof(litryn_inspection_chunk_region) ||
        contributors >
            (SIZE_MAX - CHUNK_HEAD - out->region_count * sizeof(litryn_inspection_chunk_region)) /
                sizeof(litryn_u32))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t packed = CHUNK_HEAD + out->region_count * sizeof(litryn_inspection_chunk_region) +
                          contributors * sizeof(litryn_u32);
    /* The wide boxes after the contributors, at their own alignment. */
    const size_t boxes =
        (packed + _Alignof(wide_box) - 1) / _Alignof(wide_box) * _Alignof(wide_box);
    if (boxes < packed || wide > (SIZE_MAX - boxes) / sizeof(wide_box))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t boxed_end = wide ? boxes + wide * sizeof(wide_box) : packed;
    /* The line table after them, at its alignment. */
    runs = tiled ? runs : 0;
    const size_t table =
        (boxed_end + _Alignof(chunk_line) - 1) / _Alignof(chunk_line) * _Alignof(chunk_line);
    if (table < boxed_end || runs > (SIZE_MAX - table) / sizeof(chunk_line))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t bytes = runs ? table + runs * sizeof(chunk_line) : boxed_end;
    litryn_inspection_chunk *c = NULL;
    TRY(litryn_allocate(a, bytes, _Alignof(litryn_inspection_chunk), (void **)&c));
    wide_box *kept_boxes = wide ? (wide_box *)(void *)((unsigned char *)c + boxes) : NULL;
    *c = (litryn_inspection_chunk){.allocator = a,
                                   .references = 1,
                                   .bytes = bytes,
                                   .region_count = out->region_count,
                                   .contributor_count = contributors,
                                   .wide_count = wide,
                                   .wide = kept_boxes};
    litryn_inspection_chunk_region *regions =
        (litryn_inspection_chunk_region *)(void *)((unsigned char *)c + CHUNK_HEAD);
    litryn_u32 *kept = (litryn_u32 *)(void *)(regions + out->region_count);
    size_t boxed = 0;
    out->chunk = c;
    out->regions = regions;
    out->contributors = kept;
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < contributors; ++i)
    {
        s = relative(values[i], out->component, &kept[i]);
    }
    for (size_t i = first; s == LITRYN_OK && i < end; ++i)
    {
        const litryn_inspection_region *r = &in[i];
        litryn_inspection_chunk_region *w = &regions[i - first];
        if ((unsigned)r->kind > 7u || (unsigned)r->edit_state > 31u)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        *w = (litryn_inspection_chunk_region){
            .width = LITRYN_INSPECTION_CHUNK_WIDE,
            .cluster = UINT32_MAX,
            .contributor_count = r->contributor_count,
            .kind = (unsigned char)((unsigned)r->kind | (unsigned)r->edit_state << 3),
            .flags = (unsigned char)((r->ordinary ? 1u : 0u) | (r->layout_generated ? 2u : 0u) |
                                     (r->direct_source ? 4u : 0u))};
        if (narrow(r))
        {
            /* Two's complement split: the high part is the floor of left over 2^32. */
            const litryn_u64 left = (litryn_u64)r->left;
            const litryn_u64 top = (litryn_u64)r->top;
            w->left = (litryn_u32)left;
            w->top = (litryn_u32)top;
            w->left_high = (signed char)((r->left - (litryn_i64)w->left) / INT64_C(4294967296));
            w->top_high = (signed char)((r->top - (litryn_i64)w->top) / INT64_C(4294967296));
            w->width = (litryn_u32)((litryn_u64)r->right - left);
            w->height = (litryn_u32)((litryn_u64)r->bottom - top);
        }
        else
        {
            kept_boxes[boxed++] = (wide_box){.left = r->left,
                                             .top = r->top,
                                             .right = r->right,
                                             .bottom = r->bottom,
                                             .region = i - first};
        }
        s = relative(r->line, out->line, &w->line);
        if (s == LITRYN_OK && r->cluster != SIZE_MAX)
        {
            s = relative(r->cluster, out->cluster, &w->cluster);
        }
        if (s == LITRYN_OK)
        {
            s = relative(r->first_contributor, contributor, &w->first_contributor);
        }
        if (s == LITRYN_OK && r->edit_state == LITRYN_INSPECTION_EDIT_TARGET)
        {
            s = relative(r->edit_target, out->target, &w->edit_target);
        }
    }
    if (s == LITRYN_OK)
    {
        c->extent = range_extent(c, regions, out->region_count, kept, contributors);
        out->extent = c->extent;
    }
    if (s == LITRYN_OK && runs)
    {
        chunk_line *lines = (chunk_line *)(void *)((unsigned char *)c + table);
        size_t k = 0;
        for (size_t i = 0; i < out->region_count; ++k)
        {
            size_t e = i + 1;
            while (e < out->region_count && regions[e].line == regions[i].line)
            {
                ++e;
            }
            const size_t from = regions[i].first_contributor;
            const size_t to =
                (size_t)regions[e - 1].first_contributor + regions[e - 1].contributor_count;
            lines[k] =
                (chunk_line){.first = i,
                             .count = e - i,
                             .extent = range_extent(c, regions + i, e - i, kept + from, to - from)};
            lines[k].contributor_count = to - from;
            lines[k].tiled = true;
            for (size_t j = i; j < e; ++j)
            {
                lines[k].tiled =
                    lines[k].tiled && (j == i || regions[j].first_contributor ==
                                                     regions[j - 1].first_contributor +
                                                         regions[j - 1].contributor_count);
                lines[k].kinds |= 1u << (regions[j].kind & 7u);
                lines[k].targets = lines[k].targets || (unsigned)regions[j].kind >> 3 ==
                                                           (unsigned)LITRYN_INSPECTION_EDIT_TARGET;
                lines[k].contributors = lines[k].contributors || regions[j].contributor_count;
            }
            i = e;
        }
        c->lines = lines;
        c->line_count = k;
    }
    if (s != LITRYN_OK)
    {
        chunk_release(c);
        *out = (litryn_inspection_segment){0};
    }
    return s;
}

size_t litryn_inspection_chunk_regions(const litryn_inspection_chunk *c)
{
    return c ? c->region_count : 0;
}

/* The line each cluster of one page's checked regions is on: open addressing, a slot's key one
 * more than the cluster it holds, zero empty. A page's clusters follow every earlier page's, so a
 * cluster met again on a later page is refused by that order: the page's alone are held, and
 * neither a proved segment nor the document's length sizes it. */
typedef struct held
{
    size_t *keys, *values;
    size_t slots, count, page;
} held;

struct litryn_native_inspection
{
    litryn_allocator allocator;
    litryn_inspection_view data;
    litryn_inspection_segment *segments; /* data.segment_count, in region order. */
    size_t segment_capacity;
    bool assembling; /* Segments of an assembly not yet referenced: destroy releases none. */
    litryn_inspection_limits limits;
    litryn_inspection_work work;
    size_t leaves;
    node *nodes;
    node *pages;
    size_t *line_pages; /* Unframed, while construct checks regions: the page each line is on. */
    held cluster_lines; /* While construct checks regions. */
    size_t *outermost;
    bool apart; /* Some component stands apart from its parent (litryn_inspection_component). */
    association *coverage;
};

/* The segment holding region i (one exists: i < data.region_count). */
static const litryn_inspection_segment *segment_of(const litryn_native_inspection *v, size_t i)
{
    size_t lo = 0;
    size_t hi = v->data.segment_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (v->segments[mid].first_region <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &v->segments[lo];
}

static litryn_inspection_region region_at(const litryn_native_inspection *v, size_t i)
{
    const litryn_inspection_segment *g = segment_of(v, i);
    return litryn_inspection_segment_region(g, i - g->first_region);
}

/* Region k's box as a node of the tree. */
static node region_node(const litryn_native_inspection *v, size_t k)
{
    const litryn_inspection_region r = region_at(v, k);
    return (node){.left = r.left,
                  .top = r.top,
                  .right = r.right,
                  .bottom = r.bottom,
                  .first_page = r.page,
                  .last_page = r.page,
                  .region = (litryn_u32)k};
}

/* The union of nodes a and b (EMPTY region: none). */
static node join(node a, node b)
{
    if (a.region == EMPTY)
    {
        return b;
    }
    if (b.region != EMPTY)
    {
        a.left = b.left < a.left ? b.left : a.left;
        a.top = b.top < a.top ? b.top : a.top;
        a.right = b.right > a.right ? b.right : a.right;
        a.bottom = b.bottom > a.bottom ? b.bottom : a.bottom;
        a.first_page = b.first_page < a.first_page ? b.first_page : a.first_page;
        a.last_page = b.last_page > a.last_page ? b.last_page : a.last_page;
    }
    return a;
}

static bool identity(litryn_inspection_identity a, litryn_inspection_identity b)
{
    return a.frame == b.frame && a.resources == b.resources && a.evaluation == b.evaluation &&
           a.source == b.source && a.revision == b.revision && a.source_length == b.source_length;
}

static bool less(association a, association b)
{
    return a.component < b.component || (a.component == b.component && a.region < b.region);
}

static void sift(association *a, size_t root, size_t count)
{
    while (root < count / 2)
    {
        size_t child = root * 2 + 1;
        if (child + 1 < count && less(a[child], a[child + 1]))
        {
            ++child;
        }
        if (!less(a[root], a[child]))
        {
            break;
        }
        association t = a[root];
        a[root] = a[child];
        a[child] = t;
        root = child;
    }
}

static void sort(association *a, size_t count)
{
    for (size_t i = count / 2; i; --i)
    {
        sift(a, i - 1, count);
    }
    for (size_t i = count; i > 1; --i)
    {
        association t = a[0];
        a[0] = a[i - 1];
        a[i - 1] = t;
        sift(a, 0, i - 1);
    }
}

static litryn_result allocate(litryn_allocator a, const void *src, size_t n, size_t size,
                              size_t align, void **out)
{
    if (!n)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    void *p = NULL;
    TRY(litryn_allocate(a, n * size, align, &p));
    if (src)
    {
        memcpy(p, src, n * size);
    }
    else
    {
        memset(p, 0, n * size);
    }
    *out = p;
    return LITRYN_OK;
}

static void held_free(litryn_allocator a, held *h)
{
    if (h->slots)
    {
        litryn_deallocate(a, h->keys, h->slots * sizeof(size_t), _Alignof(size_t));
        litryn_deallocate(a, h->values, h->slots * sizeof(size_t), _Alignof(size_t));
    }
    *h = (held){0};
}

static size_t held_slot(const held *h, size_t key)
{
    size_t k = litryn_hash_slot((litryn_u64)key + 1, h->slots - 1);
    while (h->keys[k] && h->keys[k] != key + 1)
    {
        k = (k + 1) & (h->slots - 1);
    }
    return k;
}

/* Whether cluster `key` of page `page` is on line `value`: so once it is first checked on that
 * page. */
static litryn_result held_check(litryn_allocator a, held *h, size_t page, size_t key, size_t value,
                                bool *same)
{
    if (h->page != page)
    {
        if (h->count)
        {
            memset(h->keys, 0, h->slots * sizeof(size_t));
        }
        h->count = 0;
        h->page = page;
    }
    if (h->count >= h->slots / 2)
    {
        /* Check both arrays at twice the capacity before doubling. */
        if (h->slots > SIZE_MAX / sizeof(size_t) / 4)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const size_t slots = h->slots ? 2 * h->slots : 16;
        held g = {.slots = slots, .count = h->count, .page = page};
        TRY(allocate(a, NULL, slots, sizeof(size_t), _Alignof(size_t), (void **)&g.keys));
        litryn_result s =
            allocate(a, NULL, slots, sizeof(size_t), _Alignof(size_t), (void **)&g.values);
        if (s != LITRYN_OK)
        {
            litryn_deallocate(a, g.keys, slots * sizeof(size_t), _Alignof(size_t));
            return s;
        }
        for (size_t i = 0; i < h->slots; ++i)
        {
            if (h->keys[i])
            {
                const size_t k = held_slot(&g, h->keys[i] - 1);
                g.keys[k] = h->keys[i];
                g.values[k] = h->values[i];
            }
        }
        held_free(a, h);
        *h = g;
    }
    const size_t k = held_slot(h, key);
    if (!h->keys[k])
    {
        h->keys[k] = key + 1;
        h->values[k] = value;
        ++h->count;
    }
    *same = h->values[k] == value;
    return LITRYN_OK;
}

void litryn_native_inspection_destroy(litryn_native_inspection *v)
{
    if (!v)
    {
        return;
    }
#define FREE(p, n, T) litryn_deallocate(v->allocator, (void *)(p), (n) * sizeof(T), _Alignof(T))
    FREE(v->data.components, v->data.component_count, litryn_inspection_component);
    for (size_t i = 0; v->segments && !v->assembling && i < v->data.segment_count; ++i)
    {
        chunk_release(v->segments[i].chunk);
    }
    FREE(v->segments, v->segment_capacity, litryn_inspection_segment);
    FREE(v->outermost, v->data.component_count, size_t);
    FREE(v->coverage, v->limits.without_hits ? 0 : v->data.contributor_count, association);
    FREE(v->nodes, v->limits.without_hits ? 0 : 2 * v->leaves, node);
    FREE(v->pages, v->data.pages, node);
    FREE(v->data.page_boxes, v->data.pages, litryn_page_box);
    FREE(v->data.texts, v->data.text_count, litryn_inspection_text);
    FREE(v->line_pages, v->data.lines, size_t);
    litryn_page_rows_drop(v->data.rows);
    held_free(v->allocator, &v->cluster_lines);
    FREE(v, 1, litryn_native_inspection);
#undef FREE
}

/* The records construction validates: the caller's flat arrays, or segments of chunks
 * (litryn_native_inspection_assemble), read in order. */
typedef struct source
{
    const litryn_inspection_segment *segments;
    size_t count;
    size_t region_at, contributor_at; /* The segments holding the last region and contributor. */
    /* Per segment, the inspection its chunk was validated in and its segment there, or NULL. */
    const litryn_native_inspection *const *sources;
    const size_t *from;
    size_t segment_at; /* The segment holding the region the construction is at. */
} source;

static litryn_inspection_region source_region(const litryn_inspection_descriptors *d, source *s,
                                              size_t i)
{
    if (!s->segments)
    {
        return d->regions[i];
    }
    while (i - s->segments[s->region_at].first_region >= s->segments[s->region_at].region_count)
    {
        ++s->region_at;
    }
    const litryn_inspection_segment *g = &s->segments[s->region_at];
    return litryn_inspection_segment_region(g, i - g->first_region);
}

static size_t source_contributor(const litryn_inspection_descriptors *d, source *s, size_t at)
{
    if (!s->segments)
    {
        return d->contributors[at];
    }
    while (at - s->segments[s->contributor_at].first_contributor >=
           s->segments[s->contributor_at].contributor_count)
    {
        ++s->contributor_at;
    }
    const litryn_inspection_segment *g = &s->segments[s->contributor_at];
    return g->component + g->contributors[at - g->first_contributor];
}

/* Whether segments partition the descriptors' regions and contributors in order, each holding a
 * region, so source_region and source_contributor read them in order without running past. */
static bool segments_cover(const litryn_inspection_descriptors *d,
                           const litryn_inspection_segment *segments, size_t count)
{
    size_t regions = 0;
    size_t contributors = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_inspection_segment *g = &segments[k];
        if (!g->chunk || !g->region_count || g->first_region != regions ||
            g->first_contributor != contributors || g->region_count > d->region_count - regions ||
            g->contributor_count > d->contributor_count - contributors ||
            (k && g->page < segments[k - 1].page))
        {
            return false;
        }
        regions += g->region_count;
        contributors += g->contributor_count;
    }
    return regions == d->region_count && contributors == d->contributor_count;
}

/* The inspection's lines from the descriptors: their rows held, or rows made of their boxes. */
static litryn_result take_rows(litryn_native_inspection *v, const litryn_inspection_descriptors *d)
{
    if (d->rows)
    {
        litryn_page_rows_hold(d->rows);
        v->data.rows = d->rows;
    }
    else
    {
        litryn_page_rows *made = NULL;
        TRY(litryn_page_rows_make(v->allocator, d->line_boxes, d->lines, d->pages, &made));
        v->data.rows = made;
    }
    const litryn_page_rows *r = v->data.rows;
    REQUIRE(r->page_count == d->pages && r->line_count == d->lines);
    if (r->storage > v->limits.storage_bytes - v->work.storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    v->work.storage_bytes += r->storage;
    for (size_t p = 0; p < d->pages; ++p)
    {
        REQUIRE(!r->pages[p].count || !d->page_boxes[p].blank);
    }
    return LITRYN_OK;
}

/* Whether the texts have every line, target and component between them, the written ones before the
 * copies and those in page order, a component's place in the tree within its text; and whether each
 * run is of one of them, a copy's on its page. */
static bool texts_hold(const litryn_inspection_descriptors *d, const litryn_page_rows *rows)
{
    size_t lines = 0;
    size_t targets = 0;
    size_t components = 0;
    size_t page = 0; /* The last copy's, once `copies`. */
    bool copies = false;
    for (size_t t = 0; t < d->text_count; ++t)
    {
        const litryn_inspection_text *x = &d->texts[t];
        const bool copy = x->page != SIZE_MAX;
        if ((copies && (!copy || x->page < page)) || (copy && x->page >= d->pages) ||
            x->lines > d->lines - lines || x->targets > d->edit_target_count - targets ||
            x->components > d->component_count - components)
        {
            return false;
        }
        for (size_t i = components; i < components + x->components; ++i)
        {
            const litryn_inspection_component *c = &d->components[i];
            if ((c->parent != SIZE_MAX && c->parent < components) ||
                c->end > components + x->components)
            {
                return false;
            }
        }
        copies = copy;
        page = copy ? x->page : 0;
        lines += x->lines;
        targets += x->targets;
        components += x->components;
    }
    for (size_t p = 0; p < rows->page_count; ++p)
    {
        const litryn_page_lines *e = &rows->pages[p];
        for (size_t k = 0; k < e->run_count; ++k)
        {
            const size_t t = e->runs[k].text;
            if (t >= d->text_count || (d->texts[t].page != SIZE_MAX && d->texts[t].page != p))
            {
                return false;
            }
        }
    }
    return lines == d->lines && targets == d->edit_target_count && components == d->component_count;
}

/* Whether segment k is a chunk validated in another inspection whose every check still holds here:
 * the same chunk and counts there, the same page box, line boxes equal on every line it spans,
 * and its largest numbers within this inspection's counts. Regions are checked against no more
 * than these (and themselves), so they need not be read again. */
static bool proved(const litryn_native_inspection *v, const litryn_inspection_descriptors *d,
                   const source *src, size_t k, size_t *walked)
{
    const litryn_native_inspection *o = src->sources ? src->sources[k] : NULL;
    const size_t f = src->from ? src->from[k] : SIZE_MAX;
    if (!o || o == v || f >= o->data.segment_count || !d->framed || !o->data.framed)
    {
        return false;
    }
    const litryn_inspection_segment *g = &src->segments[k];
    const litryn_inspection_segment *old = &o->segments[f];
    const litryn_inspection_chunk_extent e = g->extent;
    /* Bases may lie below a range's numbers (it shares its chunk's): its smallest and largest
     * numbers are checked. Unsigned sums: each is a number the chunk was built from, moved. */
    const size_t line = g->line + e.min_line;
    const size_t was_line = old->line + e.min_line;
    const size_t lines = (size_t)e.max_line - e.min_line;
    const litryn_i64 dx = g->x - old->x;
    const litryn_i64 dy = g->y - old->y;
    /* g is that segment or a range of it (litryn_inspection_segment_range): its regions and
     * contributors within the old segment's, at the same offset from its chunk's. */
    if (!g->chunk || old->chunk != g->chunk || g->regions < old->regions ||
        g->region_count > old->region_count ||
        (size_t)(g->regions - old->regions) > old->region_count - g->region_count ||
        g->contributor_shift < old->contributor_shift ||
        g->contributor_shift - old->contributor_shift > old->contributor_count ||
        g->contributor_count >
            old->contributor_count - (g->contributor_shift - old->contributor_shift) ||
        g->contributors != old->contributors + (g->contributor_shift - old->contributor_shift) ||
        g->page >= d->pages || old->page >= o->data.pages || (e.placed && (dx || dy)) ||
        !litryn_page_box_equal(o->data.page_boxes[old->page], d->page_boxes[g->page]) ||
        d->page_boxes[g->page].blank || line >= d->lines || lines >= d->lines - line ||
        was_line >= o->data.lines || lines >= o->data.lines - was_line ||
        (e.has_clusters && (g->cluster + e.first_cluster >= d->clusters ||
                            (size_t)e.last_cluster - e.first_cluster >=
                                d->clusters - (g->cluster + e.first_cluster))) ||
        (e.has_targets && (g->target + e.min_target >= d->edit_target_count ||
                           (size_t)e.max_target - e.min_target >=
                               d->edit_target_count - (g->target + e.min_target))) ||
        (e.has_components && (g->component + e.min_component >= d->component_count ||
                              (size_t)e.max_component - e.min_component >=
                                  d->component_count - (g->component + e.min_component))))
    {
        return false;
    }
    const litryn_page_lines *now = &v->data.rows->pages[g->page];
    const litryn_page_lines *was = &o->data.rows->pages[old->page];
    if (!dx && !dy &&
        litryn_page_lines_same_boxes(now, line - now->first_line, was, was_line - was->first_line,
                                     lines + 1))
    {
        return true;
    }
    /* What create requires of a line box is that it hold its cells' height (outlines may pass
     * it; the segment holds no blank or gap, or it did not move): a box moved with the regions
     * does, as does one that holds every cell of the segment. */
    const litryn_i64 cell_top = e.cell_top + g->y;
    const litryn_i64 cell_bottom = e.cell_bottom + g->y;
    size_t was_page = old->page;
    size_t page = g->page;
    for (size_t r = 0; r <= lines; ++r)
    {
        const litryn_line_box x =
            litryn_page_rows_box(o->data.rows, was_line + r, &was_page, walked);
        const litryn_line_box y = litryn_page_rows_box(v->data.rows, line + r, &page, walked);
        const bool moved = x.left + dx == y.left && x.top + dy == y.top &&
                           x.right + dx == y.right && x.bottom + dy == y.bottom;
        const bool holds =
            !e.placed && (!e.has_cells || (y.top <= cell_top && cell_bottom <= y.bottom));
        if (!(moved || holds) || x.page != old->page || y.page != g->page)
        {
            return false;
        }
    }
    return true;
}

/* The region tree over the inspection's regions, its nodes allocated (2 * leaves): leaf
 * leaves + b holds the union of regions [b * LEAF_REGIONS, (b + 1) * LEAF_REGIONS), which a query
 * tests one by one. */
static void build_tree(litryn_native_inspection *v)
{
    /* Balanced immutable bounding tree over producer order. A pathological
     * overlap can visit every leaf, but page bounds and the query cap still apply. */
    for (size_t b = 0; b < v->leaves; ++b)
    {
        node n = {.region = EMPTY};
        for (size_t k = b * LEAF_REGIONS; k < v->data.region_count && k < (b + 1) * LEAF_REGIONS;
             ++k)
        {
            n = join(n, region_node(v, k));
        }
        v->nodes[v->leaves + b] = n;
    }
    for (size_t i = v->leaves; i > 1;)
    {
        --i;
        v->nodes[i] = join(v->nodes[i * 2], v->nodes[i * 2 + 1]);
    }
}

static litryn_result construct(litryn_native_inspection *v, litryn_inspection_descriptors input,
                               source *src)
{
    const litryn_inspection_descriptors *d = &input;
#define COPY(field, src, count, T) \
    TRY(allocate(v->allocator, src, count, sizeof(T), _Alignof(T), (void **)&(field)))
    COPY(v->data.page_boxes, d->page_boxes, d->pages, litryn_page_box);
    COPY(v->data.texts, d->texts, d->text_count, litryn_inspection_text);
    COPY(v->data.components, d->components, d->component_count, litryn_inspection_component);
    COPY(v->outermost, NULL, d->component_count, size_t);
    /* Coverage serves selection, which the host without hits makes elsewhere too. */
    COPY(v->coverage, NULL, v->limits.without_hits ? 0 : d->contributor_count, association);
    COPY(v->nodes, NULL, v->limits.without_hits ? 0 : 2 * v->leaves, node);
    COPY(v->pages, NULL, d->pages, node);
    COPY(v->line_pages, NULL, d->framed ? 0 : d->lines, size_t);
#undef COPY
    REQUIRE((v->limits.without_hits || v->nodes) && (!d->pages || v->pages) &&
            (d->framed || !d->lines || v->line_pages) && (!d->component_count || v->outermost) &&
            (v->limits.without_hits || !d->contributor_count || v->coverage));
    for (size_t i = 0; i < d->pages; ++i)
    {
        REQUIRE(litryn_page_box_valid(d->page_boxes[i]) &&
                (d->framed || litryn_page_box_same_layout(d->page_boxes[0], d->page_boxes[i])));
        v->pages[i].region = EMPTY;
    }
    if (d->framed)
    {
        TRY(take_rows(v, d));
        REQUIRE(!d->text_count || texts_hold(d, v->data.rows));
    }
    for (size_t i = 0; v->line_pages && i < d->lines; ++i)
    {
        v->line_pages[i] = SIZE_MAX;
    }
    /* The innermost component open, the one round each held as its outermost until all are read. */
    size_t open = SIZE_MAX;
    size_t depth = 0;
    for (size_t i = 0; i < d->component_count; ++i)
    {
        while (open != SIZE_MAX && d->components[open].end == i)
        {
            open = v->outermost[open];
            --depth;
        }
        const litryn_inspection_component c = d->components[i];
        const bool apart = c.parent != open;
        REQUIRE((!apart || (c.parent < i && d->components[c.parent].end <= i)) && c.end > i &&
                c.end <= (open == SIZE_MAX ? d->component_count : d->components[open].end));
        if (++depth > v->limits.depth)
        {
            return LITRYN_ERROR_LIMIT;
        }
        v->apart |= apart;
        v->outermost[i] = open;
        open = i;
    }
    for (size_t i = 0; i < d->component_count; ++i)
    {
        const size_t parent = d->components[i].parent;
        v->outermost[i] = parent == SIZE_MAX ? i : v->outermost[parent];
    }
    size_t at = 0;
    size_t previous_page = 0;
    size_t previous_contributor = 0;
    /* Clusters are numbered in line order, so a page's regions' clusters follow the last page's:
     * the check proved segments, whose regions are not read, keep with the rest. */
    size_t floor = SIZE_MAX; /* The largest cluster of the pages before this region's. */
    size_t highest = SIZE_MAX;
    litryn_line_box box = {0}; /* The last region's line's. */
    size_t box_line = SIZE_MAX;
    for (size_t i = 0; i < d->region_count; ++i)
    {
        if (src->segments)
        {
            while (src->segment_at < src->count &&
                   i >= src->segments[src->segment_at].first_region +
                            src->segments[src->segment_at].region_count)
            {
                ++src->segment_at;
            }
            const size_t k = src->segment_at;
            const litryn_inspection_segment *g = k < src->count ? &src->segments[k] : NULL;
            if (g && g->first_region == i && proved(v, d, src, k, &v->data.box_walks))
            {
                const litryn_inspection_chunk_extent e = g->extent;
                REQUIRE((!i || previous_page <= g->page) && at == g->first_contributor && v->pages);
                /* Clusters follow the pages before and, on one page, its segments before. */
                floor = i ? highest : SIZE_MAX;
                if (e.has_clusters)
                {
                    REQUIRE(floor == SIZE_MAX || g->cluster + e.first_cluster > floor);
                    highest = g->cluster + e.last_cluster;
                }
                previous_page = g->page;
                node *bounds = &v->pages[g->page];
                const node placed = {.left = e.left + g->x,
                                     .top = e.top + g->y,
                                     .right = e.right + g->x,
                                     .bottom = e.bottom + g->y,
                                     .region = (litryn_u32)i};
                if (bounds->region == EMPTY)
                {
                    *bounds = placed;
                }
                else
                {
                    bounds->left = placed.left < bounds->left ? placed.left : bounds->left;
                    bounds->top = placed.top < bounds->top ? placed.top : bounds->top;
                    bounds->right = placed.right > bounds->right ? placed.right : bounds->right;
                    bounds->bottom =
                        placed.bottom > bounds->bottom ? placed.bottom : bounds->bottom;
                }
                for (size_t j = 0; v->coverage && j < g->region_count; ++j)
                {
                    const litryn_inspection_region r = litryn_inspection_segment_region(g, j);
                    for (size_t c = 0; c < r.contributor_count; ++c)
                    {
                        v->coverage[r.first_contributor + c] = (association){
                            .component =
                                g->component +
                                g->contributors[r.first_contributor - g->first_contributor + c],
                            .region = i + j};
                    }
                }
                at += g->contributor_count;
                i += g->region_count - 1;
                continue;
            }
        }
        const litryn_inspection_region r = source_region(d, src, i);
        ++v->data.checked_regions;
        REQUIRE(r.page < d->pages && r.line < d->lines);
        if (!d->framed)
        {
            box = (litryn_line_box){d->page_boxes[r.page].body_left,
                                    d->page_boxes[r.page].body_top,
                                    d->page_boxes[r.page].body_right,
                                    d->page_boxes[r.page].body_bottom,
                                    r.page,
                                    r.line,
                                    SIZE_MAX};
        }
        else if (r.line != box_line)
        {
            size_t box_page = r.page;
            box = litryn_page_rows_box(v->data.rows, r.line, &box_page, &v->data.box_walks);
            box_line = r.line;
        }
        REQUIRE(box.page == r.page);
        /* A blank line, a gap, or an empty turned line's outline. */
        const bool unclustered = r.kind == LITRYN_INSPECTION_BLANK ||
                                 r.kind == LITRYN_INSPECTION_GAP ||
                                 (r.kind == LITRYN_INSPECTION_OUTLINE && r.cluster == SIZE_MAX);
        /* A cell may stand at one place: an object in its line that shows nothing there. */
        REQUIRE((r.kind == LITRYN_INSPECTION_CELL ? r.left <= r.right : r.left < r.right) &&
                r.top < r.bottom && r.page < d->pages && r.line < d->lines &&
                (unclustered
                     ? r.cluster == SIZE_MAX && !r.layout_generated &&
                           (r.kind == LITRYN_INSPECTION_GAP
                                ? r.edit_state == LITRYN_INSPECTION_EDIT_TARGET && !r.ordinary
                                : r.kind == LITRYN_INSPECTION_OUTLINE ||
                                      (r.left == box.left && r.right == box.right))
                     : r.cluster < d->clusters) &&
                r.first_contributor == at && r.contributor_count <= d->contributor_count - at &&
                (r.kind == LITRYN_INSPECTION_CELL || r.kind == LITRYN_INSPECTION_OUTLINE ||
                 r.kind == LITRYN_INSPECTION_BLANK || r.kind == LITRYN_INSPECTION_GAP) &&
                (r.ordinary || r.contributor_count) && (!r.layout_generated || r.ordinary));
        REQUIRE(!d->page_boxes[r.page].blank &&
                (!d->framed || r.kind == LITRYN_INSPECTION_OUTLINE ||
                 (r.top >= box.top && r.bottom <= box.bottom)));
        if (r.kind == LITRYN_INSPECTION_GAP)
        {
            REQUIRE(r.left >= box.left && r.right <= box.right &&
                    (!(d->framed || d->page_boxes[r.page].source_page) ||
                     (r.top >= box.top && r.bottom <= box.bottom)));
        }
        REQUIRE(r.edit_state >= LITRYN_INSPECTION_EDIT_NONE &&
                r.edit_state <= LITRYN_INSPECTION_EDIT_MIXED);
        REQUIRE(r.edit_state == LITRYN_INSPECTION_EDIT_TARGET
                    ? r.edit_target < d->edit_target_count && (!r.ordinary || r.direct_source) &&
                          !r.layout_generated
                    : r.edit_target == 0);
        REQUIRE(!r.direct_source ||
                (r.ordinary && !r.layout_generated && !r.contributor_count &&
                 r.edit_state == LITRYN_INSPECTION_EDIT_TARGET && r.kind != LITRYN_INSPECTION_GAP));
        /* Page-major production order is retained; the index never sorts paint. */
        REQUIRE(!i || previous_page <= r.page);
        if (!i || previous_page < r.page)
        {
            floor = i ? highest : SIZE_MAX;
        }
        if (!unclustered)
        {
            REQUIRE(floor == SIZE_MAX || r.cluster > floor);
            highest = highest == SIZE_MAX || r.cluster > highest ? r.cluster : highest;
        }
        previous_page = r.page;
        /* A line's regions are on one page, a cluster's on one line. */
        bool same = true;
        if (!unclustered)
        {
            TRY(held_check(v->allocator, &v->cluster_lines, r.page, r.cluster, r.line, &same));
        }
        REQUIRE(same);
        if (v->line_pages) /* Framed, its box has said so. */
        {
            REQUIRE(v->line_pages[r.line] == SIZE_MAX || v->line_pages[r.line] == r.page);
            v->line_pages[r.line] = r.page;
        }
        node *bounds = &v->pages[r.page];
        if (bounds->region == EMPTY)
        {
            *bounds = (node){.left = r.left,
                             .top = r.top,
                             .right = r.right,
                             .bottom = r.bottom,
                             .region = (litryn_u32)i};
        }
        else
        {
            if (r.left < bounds->left)
            {
                bounds->left = r.left;
            }
            if (r.top < bounds->top)
            {
                bounds->top = r.top;
            }
            if (r.right > bounds->right)
            {
                bounds->right = r.right;
            }
            if (r.bottom > bounds->bottom)
            {
                bounds->bottom = r.bottom;
            }
        }
        for (size_t j = 0; j < r.contributor_count; ++j, ++at)
        {
            const size_t c = source_contributor(d, src, at);
            REQUIRE(c < d->component_count && (!j || previous_contributor < c));
            previous_contributor = c;
            if (v->coverage)
            {
                v->coverage[at] = (association){.component = c, .region = i};
            }
        }
    }
    REQUIRE(at == d->contributor_count);
    if (v->coverage)
    {
        sort(v->coverage, at);
    }
    /* The validated records, one chunk per page in region order; assembled ones are chunks
     * already (litryn_native_inspection_assemble). */
    size_t segments = 0;
    for (size_t i = 0; !src->segments && i < d->region_count; ++i)
    {
        segments += !i || d->regions[i - 1].page != d->regions[i].page;
    }
    if (!src->segments)
    {
        TRY(allocate(v->allocator, NULL, segments, sizeof(litryn_inspection_segment),
                     _Alignof(litryn_inspection_segment), (void **)&v->segments));
    }
    v->segment_capacity = src->segments ? v->segment_capacity : segments;
    for (size_t i = 0; !src->segments && i < d->region_count;)
    {
        size_t end = i + 1;
        while (end < d->region_count && d->regions[end].page == d->regions[i].page)
        {
            ++end;
        }
        TRY(chunk_make(v->allocator, d->regions, i, end,
                       d->contributors ? d->contributors + d->regions[i].first_contributor : NULL,
                       &v->segments[v->data.segment_count]));
        ++v->data.segment_count;
        i = end;
    }
    if (!v->limits.without_hits)
    {
        build_tree(v);
    }
    v->work.visits = d->component_count + d->region_count + d->contributor_count +
                     (v->limits.without_hits ? 0 : 2 * v->leaves);
    /* Each line's page and each cluster's line serve the checks above only. */
    litryn_deallocate(v->allocator, v->line_pages, (d->framed ? 0 : d->lines) * sizeof(size_t),
                      _Alignof(size_t));
    v->line_pages = NULL;
    held_free(v->allocator, &v->cluster_lines);
    return LITRYN_OK;
}

static litryn_result create_with(litryn_allocator a, const litryn_inspection_descriptors *d,
                                 const litryn_inspection_segment *segments,
                                 const litryn_native_inspection *const *sources, const size_t *from,
                                 size_t segment_count, litryn_inspection_limits limits,
                                 litryn_native_inspection **out)
{
    REQUIRE(
        d && out && litryn_allocator_is_valid(a) && d->identity.frame && d->identity.resources &&
        d->identity.evaluation && d->identity.source && d->identity.revision && limits.records &&
        limits.storage_bytes && limits.depth && limits.query_visits && limits.candidates &&
        limits.coverage && (!d->component_count || d->components) &&
        (segments
             ? !d->regions && !d->contributors && segments_cover(d, segments, segment_count)
             : (!d->region_count || d->regions) && (!d->contributor_count || d->contributors)) &&
        (!d->pages || d->page_boxes) && (!d->text_count || (d->texts && d->framed)) &&
        (d->framed ? (!d->lines || d->line_boxes || d->rows) : !d->line_boxes && !d->rows));
    if (d->edit_target_count > limits.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t storage = sizeof(litryn_native_inspection);
    size_t records = 0;
    size_t leaves = 1;
#define COUNT(n, T) \
    do \
    { \
        if ((n) > limits.records - records || storage > limits.storage_bytes || \
            (n) > (limits.storage_bytes - storage) / sizeof(T)) \
            return LITRYN_ERROR_LIMIT; \
        records += (n); \
        storage += (n) * sizeof(T); \
    } while (0)
    COUNT(d->pages, node);
    COUNT(d->pages, litryn_page_box);
    COUNT(d->framed ? 0 : d->lines, size_t);
    /* Framed, each line's box and each page's lines are records; their bytes are counted when they
     * are taken (take_rows). */
    if (d->framed)
    {
        if (d->lines > limits.records - records || d->pages > limits.records - records - d->lines)
        {
            return LITRYN_ERROR_LIMIT;
        }
        records += d->lines + d->pages;
    }
    COUNT(d->text_count, litryn_inspection_text);
    COUNT(d->component_count, litryn_inspection_component);
    COUNT(d->component_count, size_t);
    COUNT(d->region_count, litryn_inspection_chunk_region);
    COUNT(d->contributor_count, litryn_u32);
    /* Each cluster a record; while regions are checked, a page's clusters' lines (held): at most
     * four slots of two words a cluster and the half as many it grows from, and the first
     * sixteen. */
    if (d->clusters > limits.records - records ||
        d->clusters > (SIZE_MAX / (2 * sizeof(size_t)) - 16) / 6)
    {
        return LITRYN_ERROR_LIMIT;
    }
    records += d->clusters;
    const size_t held_bytes = d->clusters ? (6 * d->clusters + 16) * 2 * sizeof(size_t) : 0;
    if (storage > limits.storage_bytes || held_bytes > limits.storage_bytes - storage)
    {
        return LITRYN_ERROR_LIMIT;
    }
    storage += held_bytes;
    size_t wide = 0;
    for (size_t i = 0; d->regions && i < d->region_count; ++i)
    {
        wide += !narrow(&d->regions[i]);
    }
    /* A wide region's box and the alignment before a chunk's boxes (under 4 bytes, the regions and
     * contributors being 4-byte records): storage, not records. */
    if (storage > limits.storage_bytes ||
        wide > (limits.storage_bytes - storage) / (sizeof(wide_box) + sizeof(litryn_u32)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    storage += wide * (sizeof(wide_box) + sizeof(litryn_u32));
    COUNT(limits.without_hits ? 0 : d->contributor_count, association);
    /* A segment per page, or the segments given (a page in parts, or lines moved onto it):
     * storage, not records. */
    const size_t segment_records = segments && segment_count > d->pages ? segment_count : d->pages;
    if (storage > limits.storage_bytes ||
        segment_records > (limits.storage_bytes - storage) / sizeof(litryn_inspection_segment))
    {
        return LITRYN_ERROR_LIMIT;
    }
    storage += segment_records * sizeof(litryn_inspection_segment);
    while (leaves < (d->region_count + LEAF_REGIONS - 1) / LEAF_REGIONS)
    {
        if (leaves > SIZE_MAX / 4)
        {
            return LITRYN_ERROR_LIMIT;
        }
        leaves *= 2;
    }
    if (d->region_count >= EMPTY || d->pages >= EMPTY)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* A node for every LEAF_REGIONS regions and as many above them (build_tree). */
    COUNT(limits.without_hits ? 0 : 2 * leaves, node);
#undef COUNT
    litryn_native_inspection *v = NULL;
    TRY(litryn_allocate(a, sizeof(*v), _Alignof(litryn_native_inspection), (void **)&v));
    *v = (litryn_native_inspection){.allocator = a,
                                    .data = {.identity = d->identity,
                                             .pages = d->pages,
                                             .lines = d->lines,
                                             .clusters = d->clusters,
                                             .component_count = d->component_count,
                                             .region_count = d->region_count,
                                             .contributor_count = d->contributor_count,
                                             .edit_target_count = d->edit_target_count,
                                             .framed = d->framed,
                                             .text_count = d->text_count},
                                    .limits = limits,
                                    .leaves = leaves,
                                    .work = {.storage_bytes = storage, .records = records}};
    source src = {.segments = segments, .count = segment_count, .sources = sources, .from = from};
    litryn_result s = LITRYN_OK;
    if (segments && segment_count)
    {
        /* Read while validating; referenced only once the inspection exists. */
        v->assembling = true;
        s = allocate(a, segments, segment_count, sizeof(*segments),
                     _Alignof(litryn_inspection_segment), (void **)&v->segments);
        v->segment_capacity = s == LITRYN_OK ? segment_count : 0;
        v->data.segment_count = v->segment_capacity;
    }
    if (s == LITRYN_OK)
    {
        s = construct(v, *d, &src);
    }
    if (s != LITRYN_OK)
    {
        litryn_native_inspection_destroy(v);
        return s;
    }
    for (size_t i = 0; v->assembling && i < v->data.segment_count; ++i)
    {
        ++((litryn_inspection_chunk *)(void *)v->segments[i].chunk)->references;
    }
    v->assembling = false;
    *out = v;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_create(litryn_allocator a,
                                              const litryn_inspection_descriptors *d,
                                              litryn_inspection_limits limits,
                                              litryn_native_inspection **out)
{
    return create_with(a, d, NULL, NULL, NULL, 0, limits, out);
}

litryn_result litryn_native_inspection_assemble(litryn_allocator a,
                                                const litryn_inspection_descriptors *d,
                                                const litryn_inspection_segment *segments,
                                                const litryn_native_inspection *const *sources,
                                                const size_t *from, size_t segment_count,
                                                litryn_inspection_limits limits,
                                                litryn_native_inspection **out)
{
    REQUIRE(d && (segments || !segment_count) && !d->regions && !d->contributors &&
            !sources == !from);
    static const litryn_inspection_segment none = {0};
    return create_with(a, d, segments ? segments : &none, sources, from, segment_count, limits,
                       out);
}

litryn_result litryn_inspection_chunk_build(litryn_allocator a,
                                            const litryn_inspection_region *regions,
                                            size_t region_count, const size_t *contributors,
                                            size_t first_contributor,
                                            litryn_inspection_segment *out)
{
    REQUIRE(litryn_allocator_is_valid(a) && out && regions && region_count &&
            regions[0].first_contributor == first_contributor);
    for (size_t i = 1; i < region_count; ++i)
    {
        REQUIRE(regions[i].page == regions[0].page &&
                regions[i].first_contributor ==
                    (size_t)regions[i - 1].first_contributor + regions[i - 1].contributor_count);
    }
    return chunk_make(a, regions, 0, region_count, contributors, out);
}

void litryn_inspection_chunk_release(const litryn_inspection_chunk *c)
{
    chunk_release(c);
}

litryn_result litryn_inspection_chunk_number(const litryn_inspection_chunk *c,
                                             litryn_record_ids *ids, const litryn_record_kept *kept,
                                             size_t count)
{
    REQUIRE(c && c->references == 1 && !c->number && (kept || !count));
    litryn_inspection_chunk *m = (litryn_inspection_chunk *)(void *)c;
    TRY(litryn_record_ids_take(ids, c->line_count ? c->line_count : 1, &m->number));
    chunk_line *lines = (chunk_line *)(void *)c->lines;
    size_t at = 0;
    for (size_t k = 0; k < c->line_count; ++k)
    {
        lines[k].name = litryn_record_line_name(m->number, k, kept, count, &at, lines[k].first,
                                                lines[k].first + lines[k].count);
    }
    return LITRYN_OK;
}

litryn_u64 litryn_inspection_segment_place(const litryn_inspection_segment *g, size_t *first)
{
    const litryn_inspection_chunk_region *all =
        (const litryn_inspection_chunk_region *)(const void *)((const unsigned char *)g->chunk +
                                                               CHUNK_HEAD);
    *first = (size_t)(g->regions - all);
    return g->chunk->number;
}

litryn_result litryn_native_inspection_prepare(litryn_native_inspection *v)
{
    REQUIRE(v);
    if (!v->limits.without_hits || !v->limits.deferred)
    {
        return v->limits.without_hits ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    const size_t contributors = v->data.contributor_count;
    association *coverage = NULL;
    node *nodes = NULL;
    if (contributors && (contributors > SIZE_MAX / sizeof(*coverage) ||
                         litryn_allocate(v->allocator, contributors * sizeof(*coverage),
                                         _Alignof(association), (void **)&coverage) != LITRYN_OK))
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (v->leaves > SIZE_MAX / 2 / sizeof(*nodes) ||
        litryn_allocate(v->allocator, 2 * v->leaves * sizeof(*nodes), _Alignof(node),
                        (void **)&nodes) != LITRYN_OK)
    {
        litryn_deallocate(v->allocator, coverage, contributors * sizeof(*coverage),
                          _Alignof(association));
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    /* Each contributor in region order, as construction records them, then sorted. */
    size_t at = 0;
    for (size_t k = 0; k < v->data.segment_count; ++k)
    {
        const litryn_inspection_segment *g = &v->segments[k];
        for (size_t j = 0; j < g->region_count; ++j)
        {
            const litryn_inspection_region r = litryn_inspection_segment_region(g, j);
            for (size_t c = 0; c < r.contributor_count && at < contributors; ++c, ++at)
            {
                coverage[at] = (association){
                    .component = g->component +
                                 g->contributors[r.first_contributor - g->first_contributor + c],
                    .region = g->first_region + j};
            }
        }
    }
    if (at != contributors)
    {
        litryn_deallocate(v->allocator, coverage, contributors * sizeof(*coverage),
                          _Alignof(association));
        litryn_deallocate(v->allocator, nodes, 2 * v->leaves * sizeof(*nodes), _Alignof(node));
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    sort(coverage, at);
    v->coverage = coverage;
    v->nodes = nodes;
    v->limits.without_hits = false;
    build_tree(v);
    v->work.visits += 2 * v->leaves;
    v->work.records += contributors + 2 * v->leaves;
    v->work.storage_bytes += contributors * sizeof(*coverage) + 2 * v->leaves * sizeof(*nodes);
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_get(const litryn_native_inspection *v,
                                           litryn_inspection_view *d, litryn_inspection_work *work)
{
    REQUIRE(v && d && work);
    *d = v->data;
    *work = v->work;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_region(const litryn_native_inspection *v, size_t i,
                                              litryn_inspection_region *out)
{
    REQUIRE(v && out && i < v->data.region_count);
    *out = region_at(v, i);
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_contributor(const litryn_native_inspection *v, size_t i,
                                                   size_t *out)
{
    REQUIRE(v && out && i < v->data.contributor_count);
    /* Contributors partition by segment in region order: the last segment starting at or before
     * i holds it, since an empty one starts where the next does. */
    size_t lo = 0;
    size_t hi = v->data.segment_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (v->segments[mid].first_contributor <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_inspection_segment *g = &v->segments[lo];
    REQUIRE(i - g->first_contributor < g->contributor_count);
    *out = g->component + g->contributors[i - g->first_contributor];
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_segment(const litryn_native_inspection *v, size_t k,
                                               litryn_inspection_segment *out)
{
    REQUIRE(v && out && k < v->data.segment_count);
    *out = v->segments[k];
    return LITRYN_OK;
}

litryn_result litryn_inspection_reader_seek(litryn_inspection_reader *r, size_t i, bool contributor)
{
    REQUIRE(r && r->inspection);
    const litryn_native_inspection *v = r->inspection;
    if (!r->bound)
    {
        r->segments = v->segments;
        r->segment_count = v->data.segment_count;
        r->region_count = v->data.region_count;
        r->contributor_count = v->data.contributor_count;
        r->bound = true;
    }
    REQUIRE(i < (contributor ? r->contributor_count : r->region_count));
#define FIRST(g) (contributor ? (g).first_contributor : (g).first_region)
#define COUNT(g) (contributor ? (g).contributor_count : (g).region_count)
    const litryn_inspection_segment *last = contributor ? r->contributors : r->regions;
    /* The next segments first: reading in order crosses one at a time (an empty one starts where
     * the next does). */
    const size_t from = last ? (size_t)(last - r->segments) : 0;
    for (size_t k = from; k < r->segment_count && k < from + 3; ++k)
    {
        if (i >= FIRST(r->segments[k]) && i - FIRST(r->segments[k]) < COUNT(r->segments[k]))
        {
            *(contributor ? &r->contributors : &r->regions) = &r->segments[k];
            return LITRYN_OK;
        }
    }
    size_t lo = 0;
    size_t hi = r->segment_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (FIRST(r->segments[mid]) <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    REQUIRE(i - FIRST(r->segments[lo]) < COUNT(r->segments[lo]));
    *(contributor ? &r->contributors : &r->regions) = &r->segments[lo];
#undef FIRST
#undef COUNT
    return LITRYN_OK;
}

static litryn_result visit(size_t *visits, size_t limit)
{
    if (*visits == limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++*visits;
    return LITRYN_OK;
}

/* Sorted small query sets in caller scratch. Every comparison is charged.
 * Large/pathological candidate sets refuse before publishing any output. */
static litryn_result insert(size_t *values, size_t capacity, size_t *count, size_t value,
                            size_t *visits, size_t limit)
{
    size_t at = 0;
    size_t hi = *count;
    while (at < hi)
    {
        TRY(visit(visits, limit));
        size_t mid = at + (hi - at) / 2;
        if (values[mid] == value)
        {
            return LITRYN_OK;
        }
        if (values[mid] < value)
        {
            at = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (*count == capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t i = *count; i > at; --i)
    {
        TRY(visit(visits, limit));
        values[i] = values[i - 1];
    }
    values[at] = value;
    ++*count;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_hit(const litryn_native_inspection *v,
                                           litryn_inspection_identity id, size_t page, litryn_i64 x,
                                           litryn_i64 y, litryn_inspection_scratch scratch,
                                           size_t *components, size_t capacity,
                                           litryn_inspection_hit *out)
{
    return litryn_native_inspection_frame_hit(v, id, SIZE_MAX, page, x, y, NULL, scratch,
                                              components, capacity, out);
}

/* Whether a region counts for a query that keeps to `words`. */
static bool region_counts(const litryn_inspection_words *words, const litryn_inspection_region *r)
{
    return !words || (r->edit_state == LITRYN_INSPECTION_EDIT_TARGET &&
                      words->hold(words->context, r->edit_target));
}

litryn_result litryn_native_inspection_frame_hit(const litryn_native_inspection *v,
                                                 litryn_inspection_identity id, size_t frame,
                                                 size_t page, litryn_i64 x, litryn_i64 y,
                                                 const litryn_inspection_words *words,
                                                 litryn_inspection_scratch scratch,
                                                 size_t *components, size_t capacity,
                                                 litryn_inspection_hit *out)
{
    REQUIRE(v && out && !v->limits.without_hits && identity(id, v->data.identity) &&
            page < v->data.pages && (!scratch.capacity || scratch.values) &&
            (!capacity || components) && (!capacity || components != scratch.values));
    size_t stack[sizeof(size_t) * 8 + 1];
    size_t depth = 0;
    size_t count = 0;
    size_t visits = 0;
    size_t hint = page;
    bool ordinary = false, matched = false, generated = false;
    size_t first = SIZE_MAX;
    size_t regions = 0;
    size_t edit_target = 0;
    litryn_inspection_edit_state edit_state = LITRYN_INSPECTION_EDIT_NONE;
    stack[depth++] = 1;
    size_t cap = scratch.capacity < v->limits.candidates ? scratch.capacity : v->limits.candidates;
    while (depth)
    {
        TRY(visit(&visits, v->limits.query_visits));
        size_t i = stack[--depth];
        const node n = v->nodes[i];
        if (n.region == EMPTY || page < n.first_page || page > n.last_page || x < n.left ||
            x >= n.right || y < n.top || y >= n.bottom)
        {
            continue;
        }
        if (i < v->leaves)
        {
            stack[depth++] = i * 2 + 1;
            stack[depth++] = i * 2;
            continue;
        }
        for (size_t k = (i - v->leaves) * LEAF_REGIONS;
             k < v->data.region_count && k < (i - v->leaves + 1) * LEAF_REGIONS; ++k)
        {
            TRY(visit(&visits, v->limits.query_visits));
            const litryn_inspection_segment *g = segment_of(v, k);
            const litryn_inspection_region r =
                litryn_inspection_segment_region(g, k - g->first_region);
            if ((size_t)r.page != page || x < r.left || x >= r.right || y < r.top ||
                y >= r.bottom ||
                (frame != SIZE_MAX && v->data.framed &&
                 litryn_page_rows_box(v->data.rows, r.line, &hint, NULL).frame != frame) ||
                !region_counts(words, &r))
            {
                continue;
            }
            matched = true;
            if (first == SIZE_MAX)
            {
                first = k;
            }
            if (!regions)
            {
                edit_state = r.edit_state;
                edit_target = r.edit_target;
            }
            else if (edit_state != r.edit_state || edit_target != r.edit_target)
            {
                edit_state = LITRYN_INSPECTION_EDIT_MIXED;
                edit_target = 0;
            }
            ++regions;
            generated |= r.layout_generated;
            ordinary |= r.ordinary;
            for (size_t j = 0; j < r.contributor_count; ++j)
            {
                TRY(visit(&visits, v->limits.query_visits));
                const size_t at = r.first_contributor - g->first_contributor + j;
                size_t c = v->outermost[g->component + g->contributors[at]];
                TRY(insert(scratch.values, cap, &count, c, &visits, v->limits.query_visits));
            }
        }
    }
    if (count > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_inspection_outcome outcome = !matched                  ? LITRYN_INSPECTION_NONE
                                        : !count                  ? LITRYN_INSPECTION_ORDINARY
                                        : count == 1 && !ordinary ? LITRYN_INSPECTION_UNIQUE
                                                                  : LITRYN_INSPECTION_AMBIGUOUS;
    if (count)
    {
        memcpy(components, scratch.values, count * sizeof(size_t));
    }
    *out = (litryn_inspection_hit){.outcome = outcome,
                                   .ordinary = ordinary,
                                   .count = count,
                                   .visits = visits,
                                   .first_region = first,
                                   .region_count = regions,
                                   .layout_generated = generated,
                                   .edit_state = edit_state,
                                   .edit_target = edit_target};
    return LITRYN_OK;
}

static litryn_i64 clamp_region(litryn_i64 value, litryn_i64 low, litryn_i64 high)
{
    return value < low ? low : value >= high ? high - 1 : value;
}

static litryn_u64 distance(litryn_i64 a, litryn_i64 b)
{
    return a >= b ? (litryn_u64)a - (litryn_u64)b : (litryn_u64)b - (litryn_u64)a;
}

/* The first segment of page `page` or of a later one. */
static size_t page_segment(const litryn_native_inspection *v, size_t page)
{
    size_t lo = 0;
    size_t hi = v->data.segment_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (v->segments[mid].page < page)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* The region nearest to a point so far: whether its column holds the point, how far it is, and its
 * place nearest to it. */
typedef struct nearest_region
{
    litryn_inspection_region region;
    litryn_i64 x, y;
    litryn_u64 across, down;
    bool any, column, ambiguous;
} nearest_region;

static void take_nearer(nearest_region *n, litryn_inspection_region r, bool column, litryn_i64 x,
                        litryn_i64 y)
{
    const litryn_i64 near_x = clamp_region(x, r.left, r.right);
    const litryn_i64 near_y = clamp_region(y, r.top, r.bottom);
    const litryn_u64 across = distance(x, near_x);
    const litryn_u64 down = distance(y, near_y);
    if (!n->any || (column && !n->column) ||
        (column == n->column && (down < n->down || (down == n->down && across < n->across))))
    {
        *n = (nearest_region){.region = r,
                              .x = near_x,
                              .y = near_y,
                              .across = across,
                              .down = down,
                              .any = true,
                              .column = column};
    }
    else if (column == n->column && down == n->down && across == n->across &&
             (r.edit_state != LITRYN_INSPECTION_EDIT_TARGET ||
              n->region.edit_state != r.edit_state || n->region.edit_target != r.edit_target))
    {
        n->ambiguous = true;
    }
}

litryn_result litryn_native_inspection_frame_nearest(const litryn_native_inspection *v,
                                                     litryn_inspection_identity id, size_t frame,
                                                     size_t page, litryn_i64 x, litryn_i64 y,
                                                     const litryn_inspection_words *words,
                                                     litryn_i64 *near_x, litryn_i64 *near_y,
                                                     bool *found, size_t *work)
{
    REQUIRE(v && near_x && near_y && found && work && identity(id, v->data.identity) &&
            page < v->data.pages);
    size_t visits = 0;
    size_t hint = page;
    nearest_region n = {.x = x, .y = y};
    for (size_t k = page_segment(v, page); k < v->data.segment_count && v->segments[k].page == page;
         ++k)
    {
        for (size_t i = 0; i < v->segments[k].region_count; ++i)
        {
            TRY(visit(&visits, v->limits.query_visits));
            const litryn_inspection_region r = litryn_inspection_segment_region(&v->segments[k], i);
            if (r.left >= r.right || r.top >= r.bottom || !region_counts(words, &r))
            {
                continue;
            }
            bool column = false;
            if (v->data.framed)
            {
                const litryn_line_box b = litryn_page_rows_box(v->data.rows, r.line, &hint, NULL);
                if (frame != SIZE_MAX && b.frame != frame)
                {
                    continue;
                }
                column = x >= b.left && x < b.right && y >= b.top && y < b.bottom;
            }
            take_nearer(&n, r, column, x, y);
        }
    }
    *near_x = n.x;
    *near_y = n.y;
    *found = n.any && !n.ambiguous;
    *work = visits;
    return LITRYN_OK;
}

/* The regions components [first, end) contribute to, among the `found` so far. */
static litryn_result covered(const litryn_native_inspection *v, size_t first, size_t end,
                             litryn_inspection_scratch scratch, size_t *found, size_t *visits)
{
    size_t lo = 0;
    size_t hi = v->data.contributor_count;
    while (lo < hi)
    {
        TRY(visit(visits, v->limits.query_visits));
        const size_t mid = lo + (hi - lo) / 2;
        if (v->coverage[mid].component < first)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const size_t cap =
        scratch.capacity < v->limits.coverage ? scratch.capacity : v->limits.coverage;
    for (; lo < v->data.contributor_count && v->coverage[lo].component < end; ++lo)
    {
        TRY(visit(visits, v->limits.query_visits));
        TRY(insert(scratch.values, cap, found, v->coverage[lo].region, visits,
                   v->limits.query_visits));
    }
    return LITRYN_OK;
}

/* Whether component `c` belongs to `of`, by its parents. */
static litryn_result belongs(const litryn_native_inspection *v, size_t c, size_t of, size_t *visits,
                             bool *out)
{
    while (c != SIZE_MAX && c > of)
    {
        TRY(visit(visits, v->limits.query_visits));
        c = v->data.components[c].parent;
    }
    *out = c == of;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_coverage(const litryn_native_inspection *v,
                                                litryn_inspection_identity id, size_t component,
                                                litryn_inspection_scratch scratch, size_t *regions,
                                                size_t capacity, size_t *count, size_t *work)
{
    REQUIRE(v && count && work && !v->limits.without_hits && identity(id, v->data.identity) &&
            component < v->data.component_count && (!scratch.capacity || scratch.values) &&
            (!capacity || regions) && (!capacity || regions != scratch.values));
    size_t visits = 0;
    size_t found = 0;
    size_t end = v->data.components[component].end;
    TRY(covered(v, component, end, scratch, &found, &visits));
    /* Those of its notes' bodies, which stand after it. */
    while (v->apart && end < v->data.component_count)
    {
        const size_t c = end++;
        bool its = false;
        TRY(belongs(v, c, component, &visits, &its));
        if (its)
        {
            end = v->data.components[c].end;
            TRY(covered(v, c, end, scratch, &found, &visits));
        }
    }
    if (found > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (found)
    {
        memcpy(regions, scratch.values, found * sizeof(size_t));
    }
    *count = found;
    *work = visits;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_coordinate(double inches, litryn_i64 *out)
{
    REQUIRE(out);
    double n = inches * 4294967296.0;
    if (!isfinite(n) || n < -9223372036854775808.0 || n >= 9223372036854775808.0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Above 2^52 binary64 is already integral. Avoid rounding beyond int64. */
    litryn_i64 integer = (litryn_i64)n;
    double fraction = n - (double)integer;
    if (fraction >= 0.5)
    {
        ++integer;
    }
    else if (fraction <= -0.5)
    {
        --integer;
    }
    *out = integer;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_page_bounds(const litryn_native_inspection *v,
                                                   litryn_inspection_identity id, size_t page,
                                                   litryn_inspection_region *out, bool *present)
{
    REQUIRE(v && out && present && identity(id, v->data.identity) && page < v->data.pages &&
            page < UINT32_MAX);
    const node n = v->pages[page];
    *out = (litryn_inspection_region){.left = n.left,
                                      .top = n.top,
                                      .right = n.right,
                                      .bottom = n.bottom,
                                      .page = (litryn_u32)page};
    *present = n.region != EMPTY;
    return LITRYN_OK;
}

litryn_result litryn_native_inspection_line_box(const litryn_native_inspection *v, size_t line,
                                                size_t *page, litryn_line_box *out)
{
    REQUIRE(v && page && out && v->data.framed && line < v->data.lines);
    *out = litryn_page_rows_box(v->data.rows, line, page, NULL);
    return LITRYN_OK;
}
