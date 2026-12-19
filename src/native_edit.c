#include "native_edit.h"
#include "turn_map.h"
#include <stdint.h>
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

/* Cell, stop, line, page and group ordinals inside the query index. 32 bits is a representation
 * width (DEVELOPMENT "No artificial limits"): it halves the index, and create refuses a story whose
 * stops (two per cell), lines, pages or groups it cannot number. */
typedef uint32_t ordinal;
#define ORDINAL_MAX UINT32_MAX

/* Cells per leaf of the point index: a query tests a leaf's cells one by one. */
#define LEAF_CELLS 16u

typedef struct box
{
    litryn_i64 left, top, right, bottom;
    ordinal first_page, last_page;
} box;

typedef struct visual_line
{
    ordinal first, end, target;
} visual_line;

typedef struct group_line
{
    ordinal first, end, group, physical_line;
} group_line;

/* A stop in a visual order; its line is the one whose range holds its position (line_at). */
typedef struct placement
{
    ordinal stop;
} placement;

/* A word edge: its stop, and the positions of its target's word index holding the last word start
 * at or before it and the first word end at or after it (ORDINAL_MAX: none). Word edges are at
 * most stops, which create numbers in ordinals. */
typedef struct word_candidate
{
    ordinal previous_start, next_end, stop;
} word_candidate;

struct litryn_native_edit
{
    litryn_allocator allocator;
    litryn_native_edit_view data;
    litryn_native_edit_segment *segments; /* data.segment_count, in cell order. */
    size_t segment_capacity;
    /* Framed: each page's lines, its boxes in its page chunk. */
    litryn_page_lines *page_lines;
    size_t cell_storage; /* The chunks, page chunks and segments, counted in storage. */
    litryn_native_edit_limits limits;
    size_t leaves, storage, construction;
    box *tree;
    ordinal *order;
    size_t *targets;
    size_t *range_order; /* Cell IDs followed by per-group prefix maximum ends. */
    placement *visual;
    ordinal *positions;
    visual_line *lines;
    size_t visual_count, line_count, navigation_storage;
    placement *group_visual;
    ordinal *group_positions;
    group_line *group_lines;
    size_t group_line_count;
    /* data.lines + 1 counts: held[k] is how many view orders below k hold a cell, so a move
     * crosses lines that hold none (a list item's marker line) as if adjacent. */
    ordinal *held;
    word_candidate *words;
    size_t *word_targets;
    size_t word_count, word_storage;
    bool released;        /* Queries released: descriptors and stops only. */
    bool segments_proved; /* Assembly: the caller proved its segments (no comparison). */
    bool movement;        /* The arrow and word movement indexes were built. */
    size_t word_cells;    /* Word edges the cells hold: the word index's size once built. */
};

/* A target's first cell in a chunk, both relative to it (chunk_make). */
typedef struct target_run
{
    litryn_u32 target, first;
} target_run;

/* One allocation: this header, then the cells, then the target runs. The header also holds what
 * assembling an index from the chunk without reading its cells needs (litryn_native_edit_
 * assemble_pages): its cells' extent and whether they are in both orders, with each target's
 * first cell when they are. */
/* One line's cells in a chunk, [first, first + count), their extent (range_extent) and the kinds
 * they hold (bit 1 << kind). */
typedef struct chunk_line
{
    size_t first, count;
    litryn_native_edit_extent extent;
    unsigned kinds;
    /* The bounds of all its cells and their smallest cluster (has_cluster: some has one). */
    litryn_i64 left, top, right, bottom;
    litryn_u32 min_cluster;
    bool has_cluster;
} chunk_line;

struct litryn_native_edit_chunk
{
    litryn_allocator allocator;
    size_t references, bytes, count, target_runs;
    bool ordered;
    litryn_native_edit_extent extent;
    /* Its lines in cell order when each line's cells follow the last's (line_count 0 otherwise):
     * a range of whole lines takes its extent from them. */
    const chunk_line *lines;
    size_t line_count;
    /* Its cells' bands (litryn_native_edit_segment.bands, own). */
    const litryn_native_edit_band *bands;
    const litryn_native_edit_own_band *own;
    size_t band_count, own_count;
};

#define CHUNK_HEAD \
    ((sizeof(litryn_native_edit_chunk) + _Alignof(litryn_native_edit_chunk_cell) - 1) / \
     _Alignof(litryn_native_edit_chunk_cell) * _Alignof(litryn_native_edit_chunk_cell))

static void chunk_release(const litryn_native_edit_chunk *c)
{
    if (c)
    {
        /* Only the count changes after a chunk is built; the cells never do. */
        litryn_native_edit_chunk *m = (litryn_native_edit_chunk *)(void *)c;
        if (!--m->references)
        {
            litryn_deallocate(m->allocator, m, m->bytes, _Alignof(litryn_native_edit_chunk));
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

/* Cells [first, end), all on one page, as one chunk; the segment's bases are their smallest
 * values. */
/* The segment bases of cells [first, end): their smallest values. */
static litryn_native_edit_segment segment_bases(const litryn_native_edit_cell *in, size_t first,
                                                size_t end)
{
    size_t target = SIZE_MAX;
    size_t line = SIZE_MAX;
    size_t cluster = SIZE_MAX;
    size_t start = SIZE_MAX;
    size_t group = SIZE_MAX;
    for (size_t i = first; i < end; ++i)
    {
        target = in[i].target < target ? in[i].target : target;
        line = in[i].line < line ? in[i].line : line;
        cluster = in[i].cluster < cluster ? in[i].cluster : cluster;
        start = in[i].start < start ? in[i].start : start;
        group = in[i].navigation_group < group ? in[i].navigation_group : group;
    }
    return (litryn_native_edit_segment){.count = end - first,
                                        .page = in[first].page,
                                        .first_cell = first,
                                        .target = target,
                                        .line = line,
                                        .cluster = cluster == SIZE_MAX ? 0 : cluster,
                                        .start = start,
                                        .navigation_group = group};
}

static bool cells_in_order(const litryn_native_edit_cell *c, size_t n);

/* The bytes from a chunk's start to its bends (after its cells and runs), and whether any of cells
 * [first, end) is bent. */
static size_t bends_at(size_t count, size_t runs)
{
    const size_t at =
        CHUNK_HEAD + count * sizeof(litryn_native_edit_chunk_cell) + runs * sizeof(target_run);
    const size_t align = _Alignof(litryn_native_edit_bend);
    return (at + align - 1) / align * align;
}

static bool any_bent(const litryn_native_edit_cell *in, size_t first, size_t end)
{
    for (size_t i = first; i < end; ++i)
    {
        if (in[i].bent)
        {
            return true;
        }
    }
    return false;
}

static const litryn_native_edit_chunk_cell *chunk_cells(const litryn_native_edit_chunk *c)
{
    return (const litryn_native_edit_chunk_cell *)(const void *)((const unsigned char *)c +
                                                                 CHUNK_HEAD);
}

static const target_run *chunk_runs(const litryn_native_edit_chunk *c)
{
    return (const target_run *)(const void *)(chunk_cells(c) + c->count);
}

/* Chunk c's cell w's band, as litryn_native_edit_segment_band reads it. */
static litryn_native_edit_band chunk_band(const litryn_native_edit_chunk *c,
                                          const litryn_native_edit_chunk_cell *w)
{
    const litryn_native_edit_segment s = {.cells = w,
                                          .bands = c->bands,
                                          .own = c->own,
                                          .own_count = c->own_count,
                                          .chunk_first = (size_t)(w - chunk_cells(c))};
    return litryn_native_edit_segment_band(&s, 0);
}

/* The extent of chunk c's cells [cells, cells + n), its runs' cells (c's target runs, written). */
static litryn_native_edit_extent range_extent(const litryn_native_edit_chunk *c,
                                              const litryn_native_edit_chunk_cell *cells, size_t n)
{
    litryn_native_edit_extent e = {.min_line = SIZE_MAX,
                                   .min_target = SIZE_MAX,
                                   .min_group = SIZE_MAX,
                                   .min_start = SIZE_MAX,
                                   .ordered = c->ordered};
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_native_edit_chunk_cell *w = &cells[i];
        e.words += (w->logical_before_word != 0) + (size_t)(w->logical_after_word != 0);
        e.blanks +=
            w->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH || w->kind == LITRYN_NATIVE_EDIT_HARDLINE;
        e.gaps += w->kind == LITRYN_NATIVE_EDIT_VACANT_GAP;
        e.bent += (w->flags & 8u) != 0;
        e.min_line = w->line < e.min_line ? w->line : e.min_line;
        e.max_line = w->line > e.max_line ? w->line : e.max_line;
        e.min_target = w->target < e.min_target ? w->target : e.min_target;
        e.max_target = w->target > e.max_target ? w->target : e.max_target;
        e.min_group = w->navigation_group < e.min_group ? w->navigation_group : e.min_group;
        e.max_group = w->navigation_group > e.max_group ? w->navigation_group : e.max_group;
        e.min_start = w->start < e.min_start ? w->start : e.min_start;
        if (w->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && w->cluster != UINT32_MAX)
        {
            e.first_cluster = e.has_clusters ? e.first_cluster : w->cluster;
            e.last_cluster = w->cluster;
            e.has_clusters = true;
        }
        if (!(w->flags & (2u | 8u)))
        {
            const litryn_native_edit_band band = chunk_band(c, w);
            e.top = !e.has_box || band.top < e.top ? band.top : e.top;
            e.bottom = !e.has_box || band.bottom > e.bottom ? band.bottom : e.bottom;
            e.has_box = true;
        }
    }
    if (n && c->ordered)
    {
        /* The run holding the first cell, then each starting before the last. */
        const target_run *runs = chunk_runs(c);
        const size_t at = (size_t)(cells - chunk_cells(c));
        size_t lo = 0;
        size_t hi = c->target_runs;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (runs[mid].first <= at)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        e.first_run = lo;
        size_t end = lo + 1;
        while (end < c->target_runs && runs[end].first < at + n)
        {
            ++end;
        }
        e.runs = end - lo;
    }
    return e;
}

static litryn_result chunk_make(litryn_allocator a, const litryn_native_edit_cell *in,
                                const litryn_native_edit_bend *bends, size_t first, size_t end,
                                litryn_native_edit_segment *out)
{
    REQUIRE(first < end);
    const bool bent = any_bent(in, first, end);
    if (bent && !bends)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = segment_bases(in, first, end);
    if (out->count > (SIZE_MAX - CHUNK_HEAD) / sizeof(litryn_native_edit_chunk_cell))
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Target runs: one per distinct target, in order when the cells are. */
    const bool ordered = cells_in_order(in + first, end - first);
    size_t runs = 0;
    for (size_t i = first; ordered && i < end; ++i)
    {
        runs += i == first || in[i].target != in[i - 1].target;
    }
    if (runs > (SIZE_MAX - CHUNK_HEAD - out->count * sizeof(litryn_native_edit_chunk_cell)) /
                   sizeof(target_run))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t bytes =
        CHUNK_HEAD + out->count * sizeof(litryn_native_edit_chunk_cell) + runs * sizeof(target_run);
    if (bent)
    {
        /* A page holding a turned line keeps a bend per cell. */
        const size_t at = bends_at(out->count, runs);
        if (at < bytes || out->count > (SIZE_MAX - at) / sizeof(litryn_native_edit_bend))
        {
            return LITRYN_ERROR_LIMIT;
        }
        bytes = at + out->count * sizeof(litryn_native_edit_bend);
    }
    /* A band for each line its cells name, the first of its cells' there; the cells whose own
     * differ keep theirs apart. */
    size_t last_line = 0;
    for (size_t i = first; i < end; ++i)
    {
        last_line = in[i].line - out->line > last_line ? in[i].line - out->line : last_line;
    }
    if (last_line >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT; /* Past the chunk's 32-bit width. */
    }
    const size_t band_count = last_line + 1;
    const size_t bands_at = (bytes + _Alignof(litryn_native_edit_band) - 1) /
                            _Alignof(litryn_native_edit_band) * _Alignof(litryn_native_edit_band);
    if (bands_at < bytes || band_count > (SIZE_MAX - bands_at) / sizeof(litryn_native_edit_band))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t band_bytes = band_count * sizeof(litryn_native_edit_band);
    litryn_native_edit_band *found = NULL;
    unsigned char *named = NULL;
    TRY(litryn_allocate(a, band_bytes, _Alignof(litryn_native_edit_band), (void **)&found));
    const litryn_result marked =
        litryn_allocate(a, band_count, _Alignof(unsigned char), (void **)&named);
    if (marked != LITRYN_OK)
    {
        litryn_deallocate(a, found, band_bytes, _Alignof(litryn_native_edit_band));
        return marked;
    }
    memset(named, 0, band_count);
    size_t own_count = 0;
    for (size_t i = first; i < end; ++i)
    {
        const size_t l = in[i].line - out->line;
        if (!named[l])
        {
            named[l] = true;
            found[l] = (litryn_native_edit_band){in[i].top, in[i].bottom};
        }
        own_count += in[i].top != found[l].top || in[i].bottom != found[l].bottom;
    }
    litryn_deallocate(a, named, band_count, _Alignof(unsigned char));
    const size_t own_at = bands_at + band_bytes;
    if (own_count > (SIZE_MAX - own_at) / sizeof(litryn_native_edit_own_band))
    {
        litryn_deallocate(a, found, band_bytes, _Alignof(litryn_native_edit_band));
        return LITRYN_ERROR_LIMIT;
    }
    bytes = own_at + own_count * sizeof(litryn_native_edit_own_band);
    /* Its lines' runs of cells, a table after the rest when there are several. */
    size_t line_runs = 0;
    for (size_t i = first; i < end; ++i)
    {
        line_runs += i == first || in[i].line != in[i - 1].line;
    }
    line_runs = line_runs > 1 ? line_runs : 0;
    const size_t table =
        (bytes + _Alignof(chunk_line) - 1) / _Alignof(chunk_line) * _Alignof(chunk_line);
    litryn_native_edit_chunk *c = NULL;
    litryn_result made = table < bytes || line_runs > (SIZE_MAX - table) / sizeof(chunk_line)
                             ? LITRYN_ERROR_LIMIT
                             : LITRYN_OK;
    bytes = line_runs ? table + line_runs * sizeof(chunk_line) : bytes;
    made = made == LITRYN_OK
               ? litryn_allocate(a, bytes, _Alignof(litryn_native_edit_chunk), (void **)&c)
               : made;
    if (made != LITRYN_OK)
    {
        litryn_deallocate(a, found, band_bytes, _Alignof(litryn_native_edit_band));
        return made;
    }
    *c = (litryn_native_edit_chunk){.allocator = a,
                                    .references = 1,
                                    .bytes = bytes,
                                    .count = out->count,
                                    .target_runs = runs,
                                    .ordered = ordered};
    litryn_native_edit_chunk_cell *cells =
        (litryn_native_edit_chunk_cell *)(void *)((unsigned char *)c + CHUNK_HEAD);
    out->chunk = c;
    out->cells = cells;
    litryn_native_edit_bend *kept =
        bent ? (litryn_native_edit_bend *)(void *)((unsigned char *)c + bends_at(out->count, runs))
             : NULL;
    out->bends = kept;
    litryn_native_edit_band *bands =
        (litryn_native_edit_band *)(void *)((unsigned char *)c + bands_at);
    litryn_native_edit_own_band *own =
        (litryn_native_edit_own_band *)(void *)((unsigned char *)c + own_at);
    memcpy(bands, found, band_bytes);
    litryn_deallocate(a, found, band_bytes, _Alignof(litryn_native_edit_band));
    c->bands = out->bands = bands;
    c->own = out->own = own_count ? own : NULL;
    c->band_count = band_count;
    c->own_count = out->own_count = own_count;
    out->chunk_first = 0;
    size_t owned = 0;
    litryn_result s = LITRYN_OK;
    for (size_t i = first; s == LITRYN_OK && i < end; ++i)
    {
        const litryn_native_edit_cell *k = &in[i];
        litryn_native_edit_chunk_cell *w = &cells[i - first];
        const litryn_native_edit_band *line_band = &bands[k->line - out->line];
        const bool apart = k->top != line_band->top || k->bottom != line_band->bottom;
        if (apart)
        {
            own[owned++] = (litryn_native_edit_own_band){{k->top, k->bottom}, i - first};
        }
        *w = (litryn_native_edit_chunk_cell){
            .left = k->left,
            .right = k->right,
            .cluster = UINT32_MAX,
            .length = k->length,
            .kind = (unsigned char)k->kind,
            .flags = (litryn_u16)((k->rtl ? 1u : 0u) | (k->suppressed ? 2u : 0u) |
                                  (k->singleton_right ? 4u : 0u) | (k->bent ? 8u : 0u) |
                                  (k->continuation ? 16u : 0u) | (k->continued ? 32u : 0u) |
                                  (k->opening ? 64u : 0u) | (k->joined_before ? 128u : 0u) |
                                  (k->joined_after ? 256u : 0u) | ((k->units & 15u) << 9) |
                                  (apart ? LITRYN_NATIVE_EDIT_OWN_BAND : 0u) |
                                  (k->paragraph_start ? 16384u : 0u)),
            .logical_before_word = (unsigned char)k->logical_before_word,
            .logical_after_word = (unsigned char)k->logical_after_word};
        if (kept)
        {
            kept[i - first] = k->bent ? bends[i] : (litryn_native_edit_bend){0};
        }
        s = relative(k->target, out->target, &w->target);
        if (s == LITRYN_OK)
        {
            s = relative(k->line, out->line, &w->line);
        }
        if (s == LITRYN_OK && k->cluster != SIZE_MAX)
        {
            s = relative(k->cluster, out->cluster, &w->cluster);
        }
        if (s == LITRYN_OK)
        {
            s = relative(k->start, out->start, &w->start);
        }
        if (s == LITRYN_OK)
        {
            s = relative(k->navigation_group, out->navigation_group, &w->navigation_group);
        }
    }
    target_run *directory = (target_run *)(void *)(cells + out->count);
    size_t run = 0;
    for (size_t i = first; s == LITRYN_OK && ordered && i < end; ++i)
    {
        if (i == first || in[i].target != in[i - 1].target)
        {
            directory[run++] = (target_run){cells[i - first].target, (litryn_u32)(i - first)};
        }
    }
    if (s != LITRYN_OK)
    {
        chunk_release(c);
        *out = (litryn_native_edit_segment){0};
        return s;
    }
    c->extent = range_extent(c, cells, out->count);
    out->extent = c->extent;
    if (line_runs)
    {
        chunk_line *lines = (chunk_line *)(void *)((unsigned char *)c + table);
        size_t k = 0;
        for (size_t i = 0; i < out->count; ++k)
        {
            size_t e = i + 1;
            while (e < out->count && cells[e].line == cells[i].line)
            {
                ++e;
            }
            lines[k] = (chunk_line){
                .first = i, .count = e - i, .extent = range_extent(c, cells + i, e - i)};
            chunk_line *l = &lines[k];
            const litryn_native_edit_band first_band = chunk_band(c, &cells[i]);
            l->left = cells[i].left;
            l->top = first_band.top;
            l->right = cells[i].right;
            l->bottom = first_band.bottom;
            l->min_cluster = UINT32_MAX;
            for (size_t j = i; j < e; ++j)
            {
                const litryn_native_edit_chunk_cell *w = &cells[j];
                const litryn_native_edit_band band = chunk_band(c, w);
                l->kinds |= 1u << (w->kind & 31u);
                l->left = w->left < l->left ? w->left : l->left;
                l->top = band.top < l->top ? band.top : l->top;
                l->right = w->right > l->right ? w->right : l->right;
                l->bottom = band.bottom > l->bottom ? band.bottom : l->bottom;
                if (w->cluster != UINT32_MAX)
                {
                    l->min_cluster = w->cluster < l->min_cluster ? w->cluster : l->min_cluster;
                    l->has_cluster = true;
                }
            }
            i = e;
        }
        c->lines = lines;
        c->line_count = k;
    }
    return LITRYN_OK;
}

/* The segment holding cell i (one exists: i < data.count). */
static const litryn_native_edit_segment *segment_of(const litryn_native_edit *v, size_t i)
{
    size_t lo = 0;
    size_t hi = v->data.segment_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (v->segments[mid].first_cell <= i)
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

static litryn_native_edit_cell cell_at(const litryn_native_edit *v, size_t i)
{
    const litryn_native_edit_segment *g = segment_of(v, i);
    return litryn_native_edit_segment_cell(g, i - g->first_cell);
}

/* Target t's first position in the target order, or the next target's with a cell where t has
 * none (data.count past the last): the table's when the index keeps one, else found in the
 * segments, whose cells are then in target order. */
static size_t target_first(const litryn_native_edit *v, size_t t)
{
    if (v->targets)
    {
        return v->targets[t];
    }
    /* The first segment reaching target t, then its first cell of target t or later. */
    size_t lo = 0;
    size_t hi = v->data.segment_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_native_edit_segment *g = &v->segments[mid];
        if (g->target + g->extent.max_target < t)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == v->data.segment_count)
    {
        return v->data.count;
    }
    const litryn_native_edit_segment *g = &v->segments[lo];
    size_t a = 0;
    size_t b = g->count;
    while (a < b)
    {
        const size_t mid = a + (b - a) / 2;
        if (g->target + g->cells[mid].target < t)
        {
            a = mid + 1;
        }
        else
        {
            b = mid;
        }
    }
    return g->first_cell + a;
}

/* The cell at position i of the target order, of the range order, and the largest end of the
 * range order's cells up to i in its group. The orders can both be the identity
 * (cells_in_order), or share one permutation of whole segments (segment_order). */
static size_t order_at(const litryn_native_edit *v, size_t i)
{
    return v->order ? v->order[i] : i;
}

static size_t range_at(const litryn_native_edit *v, size_t i)
{
    return v->range_order ? v->range_order[i] : order_at(v, i);
}

static size_t range_end(const litryn_native_edit *v, size_t i)
{
    if (v->range_order)
    {
        return v->range_order[v->data.count + i];
    }
    const litryn_native_edit_cell c = cell_at(v, range_at(v, i));
    return c.start + c.length;
}

/* The line of the target (line_at) or navigation group (group_line_at) visual order holding
 * position `at`: the last whose range starts at or before it. */
static size_t line_at(const litryn_native_edit *v, size_t at)
{
    size_t lo = 0;
    size_t hi = v->line_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (v->lines[mid].first <= at)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

static size_t group_line_at(const litryn_native_edit *v, size_t at)
{
    size_t lo = 0;
    size_t hi = v->group_line_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (v->group_lines[mid].first <= at)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

static bool cells_equal(const litryn_native_edit_cell *x, const litryn_native_edit_cell *y)
{
    return x->target == y->target && x->cluster == y->cluster && x->start == y->start &&
           x->navigation_group == y->navigation_group && x->left == y->left && x->top == y->top &&
           x->right == y->right && x->bottom == y->bottom && x->page == y->page &&
           x->line == y->line && x->length == y->length && x->kind == y->kind &&
           x->logical_before_word == y->logical_before_word &&
           x->logical_after_word == y->logical_after_word && x->units == y->units &&
           x->rtl == y->rtl && x->suppressed == y->suppressed &&
           x->singleton_right == y->singleton_right && x->bent == y->bent &&
           x->continuation == y->continuation && x->continued == y->continued &&
           x->opening == y->opening && x->joined_before == y->joined_before &&
           x->joined_after == y->joined_after && x->paragraph_start == y->paragraph_start;
}

static bool bends_equal(const litryn_native_edit_bend *x, const litryn_native_edit_bend *y)
{
    for (size_t k = 0; k < 4; ++k)
    {
        if (x->axes[k] != y->axes[k] ||
            (k < 2 && (x->place[k] != y->place[k] || x->anchor[k] != y->anchor[k])))
        {
            return false;
        }
    }
    return true;
}

/* Whether segment g stands for cells[first, first + g->count) exactly. */
static bool segment_equals(const litryn_native_edit_segment *g,
                           const litryn_native_edit_cell *cells,
                           const litryn_native_edit_bend *bends)
{
    for (size_t i = 0; i < g->count; ++i)
    {
        const litryn_native_edit_cell c = litryn_native_edit_segment_cell(g, i);
        if (!cells_equal(&c, &cells[g->first_cell + i]) ||
            (c.bent &&
             (!g->bends || !bends || !bends_equal(&g->bends[i], &bends[g->first_cell + i]))))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_native_edit_chunk_build(litryn_allocator a,
                                             const litryn_native_edit_cell *cells,
                                             const litryn_native_edit_bend *bends, size_t count,
                                             litryn_native_edit_segment *out)
{
    REQUIRE(litryn_allocator_is_valid(a) && cells && count && out);
    for (size_t i = 1; i < count; ++i)
    {
        REQUIRE(cells[i].page == cells[0].page);
    }
    return chunk_make(a, cells, bends, 0, count, out);
}

static void extent_join(litryn_native_edit_extent *x, const litryn_native_edit_extent *y);

/* The entry of c's line table starting at cell `first`, or line_count. */
static size_t line_starting(const litryn_native_edit_chunk *c, size_t first)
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

/* The extent of chunk cells [first, end) when they are whole lines of its line table: false
 * otherwise. */
static bool lines_extent(const litryn_native_edit_chunk *c, size_t first, size_t end,
                         litryn_native_edit_extent *out)
{
    if (!c->line_count || first >= end)
    {
        return false;
    }
    size_t k = line_starting(c, first);
    if (k == c->line_count)
    {
        return false;
    }
    litryn_native_edit_extent e = c->lines[k].extent;
    size_t at = first + c->lines[k].count;
    for (++k; at < end; ++k)
    {
        if (k == c->line_count || c->lines[k].first != at)
        {
            return false;
        }
        extent_join(&e, &c->lines[k].extent);
        at += c->lines[k].count;
    }
    if (at != end)
    {
        return false;
    }
    *out = e;
    return true;
}

bool litryn_native_edit_segment_line_measure(const litryn_native_edit_segment *g, size_t at,
                                             litryn_native_edit_line_measure *out)
{
    const litryn_native_edit_chunk *c = g->chunk;
    if (!c || !c->line_count || at >= g->count)
    {
        return false;
    }
    const size_t base = (size_t)(g->cells - chunk_cells(c));
    const size_t k = line_starting(c, base + at);
    if (k == c->line_count || c->lines[k].count > g->count - at)
    {
        return false;
    }
    const chunk_line *l = &c->lines[k];
    *out = (litryn_native_edit_line_measure){.end = at + l->count,
                                             .bends = l->extent.bent,
                                             .left = l->left + g->x,
                                             .top = l->top + g->y,
                                             .right = l->right + g->x,
                                             .bottom = l->bottom + g->y,
                                             .min_cluster = g->cluster + l->min_cluster,
                                             .min_target = g->target + l->extent.min_target,
                                             .min_group = g->navigation_group + l->extent.min_group,
                                             .min_start = g->start + l->extent.min_start,
                                             .has_cluster = l->has_cluster};
    return true;
}

bool litryn_native_edit_segment_line_run(const litryn_native_edit_segment *g, size_t at,
                                         size_t *end, unsigned *kinds)
{
    const litryn_native_edit_chunk *c = g->chunk;
    if (!c || !c->line_count || at >= g->count)
    {
        return false;
    }
    const size_t base = (size_t)(g->cells - chunk_cells(c));
    const size_t k = line_starting(c, base + at);
    if (k == c->line_count || c->lines[k].count > g->count - at)
    {
        return false;
    }
    *end = at + c->lines[k].count;
    *kinds = c->lines[k].kinds;
    return true;
}

litryn_native_edit_segment litryn_native_edit_segment_range(const litryn_native_edit_segment *g,
                                                            size_t first, size_t end)
{
    if (!g || !g->chunk || first >= end || end > g->count)
    {
        return (litryn_native_edit_segment){0};
    }
    litryn_native_edit_segment r = *g;
    r.cells = g->cells + first;
    r.chunk_first = g->chunk_first + first;
    r.bends = g->bends ? g->bends + first : NULL;
    r.count = end - first;
    /* Whole lines take their extent from the chunk's line table. */
    const size_t base = (size_t)(g->cells - chunk_cells(g->chunk));
    if (!lines_extent(g->chunk, base + first, base + end, &r.extent))
    {
        r.extent = range_extent(g->chunk, r.cells, r.count);
    }
    return r;
}

bool litryn_native_edit_segment_join(litryn_native_edit_segment *a,
                                     const litryn_native_edit_segment *b)
{
    if (!a || !b || !a->chunk || a->chunk != b->chunk || b->cells != a->cells + a->count ||
        (a->bends ? b->bends != a->bends + a->count : b->bends != NULL) || a->page != b->page ||
        a->target != b->target || a->line != b->line || a->cluster != b->cluster ||
        a->start != b->start || a->navigation_group != b->navigation_group || a->x != b->x ||
        a->y != b->y)
    {
        return false;
    }
    extent_join(&a->extent, &b->extent);
    a->count += b->count;
    return true;
}

/* Extent y, of the cells following x's in their chunk, joined to x. */
static void extent_join(litryn_native_edit_extent *x, const litryn_native_edit_extent *yp)
{
    const litryn_native_edit_extent y = *yp;
#define LEAST(f) x->f = y.f < x->f ? y.f : x->f
#define MOST(f) x->f = y.f > x->f ? y.f : x->f
    LEAST(min_line);
    MOST(max_line);
    LEAST(min_target);
    MOST(max_target);
    LEAST(min_group);
    MOST(max_group);
    LEAST(min_start);
#undef LEAST
#undef MOST
    x->first_cluster = x->has_clusters ? x->first_cluster : y.first_cluster;
    x->last_cluster = y.has_clusters ? y.last_cluster : x->last_cluster;
    x->has_clusters = x->has_clusters || y.has_clusters;
    x->top = !x->has_box || (y.has_box && y.top < x->top) ? y.top : x->top;
    x->bottom = !x->has_box || (y.has_box && y.bottom > x->bottom) ? y.bottom : x->bottom;
    x->has_box = x->has_box || y.has_box;
    x->words += y.words;
    x->blanks += y.blanks;
    x->gaps += y.gaps;
    x->bent += y.bent;
    if (x->ordered)
    {
        const size_t end = y.first_run + y.runs;
        x->runs = end > x->first_run + x->runs ? end - x->first_run : x->runs;
    }
}

/* Segment g placed with the bases these cells give: their smallest numbers less g's smallest
 * relative ones (zero for a whole chunk), its offsets g's. */
static litryn_native_edit_segment placed_on(const litryn_native_edit_segment *g,
                                            const litryn_native_edit_cell *cells, size_t count)
{
    const litryn_native_edit_extent e = g->extent;
    litryn_native_edit_segment placed = segment_bases(cells, 0, count);
    placed.line -= e.min_line;
    placed.target -= e.min_target;
    placed.navigation_group -= e.min_group;
    placed.start -= e.min_start;
    placed.cluster = e.has_clusters ? placed.cluster - e.first_cluster : 0;
    placed.chunk = g->chunk;
    placed.cells = g->cells;
    placed.bends = g->bends;
    placed.bands = g->bands;
    placed.own = g->own;
    placed.own_count = g->own_count;
    placed.chunk_first = g->chunk_first;
    placed.x = g->x;
    placed.y = g->y;
    placed.extent = e;
    return placed;
}

bool litryn_native_edit_chunk_place(const litryn_native_edit_segment *g,
                                    const litryn_native_edit_cell *cells, size_t count,
                                    litryn_native_edit_segment *out)
{
    if (!g || !g->chunk || !cells || !out || g->count != count || !count)
    {
        return false;
    }
    for (size_t i = 1; i < count; ++i)
    {
        if (cells[i].page != cells[0].page)
        {
            return false;
        }
    }
    *out = placed_on(g, cells, count);
    return true;
}

bool litryn_native_edit_chunk_matches(const litryn_native_edit_segment *g,
                                      const litryn_native_edit_cell *cells, size_t count,
                                      litryn_native_edit_segment *out)
{
    if (!g || !g->chunk || !cells || !out || g->count != count || !count)
    {
        return false;
    }
    for (size_t i = 1; i < count; ++i)
    {
        if (cells[i].page != cells[0].page)
        {
            return false;
        }
    }
    /* A turned line is built again each time (unsigned): its chunk is never matched. */
    if (any_bent(cells, 0, count) || g->bends)
    {
        return false;
    }
    const litryn_native_edit_segment placed = placed_on(g, cells, count);
    if (!segment_equals(&placed, cells, NULL))
    {
        return false;
    }
    *out = placed;
    return true;
}

void litryn_native_edit_chunk_release(const litryn_native_edit_chunk *c)
{
    chunk_release(c);
}

/* Given segments standing for the validated cells, in order: referenced, not built. */
static litryn_result install(litryn_native_edit *v, const litryn_native_edit_cell *cells,
                             const litryn_native_edit_bend *bends, size_t n,
                             const litryn_native_edit_segment *segments, size_t count)
{
    size_t at = 0;
    size_t bytes = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_native_edit_segment *g = &segments[k];
        if (!g->chunk || !g->count || g->first_cell != at || g->count > n - at ||
            g->count > SIZE_MAX / sizeof(litryn_native_edit_chunk_cell) ||
            (!v->segments_proved && (!cells || !segment_equals(g, cells, bends))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; cells && i < g->count; ++i)
        {
            if (cells[at + i].page != g->page)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        at += g->count;
        const size_t chunk = CHUNK_HEAD + g->count * sizeof(litryn_native_edit_chunk_cell) +
                             (g->bends ? g->count * sizeof(litryn_native_edit_bend) : 0);
        bytes = chunk > SIZE_MAX - bytes ? SIZE_MAX : bytes + chunk;
    }
    if (at != n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > SIZE_MAX / sizeof(litryn_native_edit_segment) ||
        bytes > SIZE_MAX - count * sizeof(litryn_native_edit_segment))
    {
        return LITRYN_ERROR_LIMIT;
    }
    bytes += count * sizeof(litryn_native_edit_segment);
    if (v->storage > v->limits.storage_bytes || bytes > v->limits.storage_bytes - v->storage)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count)
    {
        TRY(litryn_allocate(v->allocator, count * sizeof(litryn_native_edit_segment),
                            _Alignof(litryn_native_edit_segment), (void **)&v->segments));
        memcpy(v->segments, segments, count * sizeof(litryn_native_edit_segment));
    }
    for (size_t k = 0; k < count; ++k)
    {
        ++((litryn_native_edit_chunk *)(void *)segments[k].chunk)->references;
        v->data.bent += segments[k].extent.bent;
    }
    v->segment_capacity = v->data.segment_count = count;
    v->storage += bytes;
    v->cell_storage += bytes;
    return LITRYN_OK;
}

/* The validated cells as chunks, one per run of consecutive cells on one page. */
static litryn_result pack(litryn_native_edit *v, const litryn_native_edit_cell *cells,
                          const litryn_native_edit_bend *bends, size_t n)
{
    size_t segments = 0;
    for (size_t i = 0; i < n; ++i)
    {
        segments += !i || cells[i - 1].page != cells[i].page;
    }
    if (v->storage > v->limits.storage_bytes ||
        segments > (v->limits.storage_bytes - v->storage) / sizeof(litryn_native_edit_segment))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (segments)
    {
        TRY(litryn_allocate(v->allocator, segments * sizeof(litryn_native_edit_segment),
                            _Alignof(litryn_native_edit_segment), (void **)&v->segments));
        memset(v->segments, 0, segments * sizeof(litryn_native_edit_segment));
    }
    v->segment_capacity = segments;
    v->storage += segments * sizeof(litryn_native_edit_segment);
    v->cell_storage += segments * sizeof(litryn_native_edit_segment);
    for (size_t i = 0; i < n;)
    {
        size_t end = i + 1;
        while (end < n && cells[end].page == cells[i].page)
        {
            ++end;
        }
        const size_t bytes =
            CHUNK_HEAD + (end - i) * sizeof(litryn_native_edit_chunk_cell) +
            (any_bent(cells, i, end) ? (end - i) * sizeof(litryn_native_edit_bend) : 0);
        if (v->storage > v->limits.storage_bytes || bytes > v->limits.storage_bytes - v->storage)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(chunk_make(v->allocator, cells, bends, i, end, &v->segments[v->data.segment_count]));
        v->data.bent += v->segments[v->data.segment_count].extent.bent;
        ++v->data.segment_count;
        v->storage += bytes;
        v->cell_storage += bytes;
        i = end;
    }
    return LITRYN_OK;
}

static bool identity(litryn_inspection_identity a, litryn_inspection_identity b)
{
    return a.frame == b.frame && a.resources == b.resources && a.evaluation == b.evaluation &&
           a.source == b.source && a.revision == b.revision && a.source_length == b.source_length;
}

static bool less(const litryn_native_edit_cell *c, size_t a, size_t b)
{
    if (c[a].target == c[b].target && c[a].start == c[b].start &&
        (c[a].length == 0) != (c[b].length == 0))
    {
        return c[a].length == 0;
    }
    /* A broken formula's pieces on its earlier lines follow its own cell. */
    if (c[a].target == c[b].target && c[a].start == c[b].start &&
        c[a].continuation != c[b].continuation)
    {
        return !c[a].continuation;
    }
    return c[a].target < c[b].target ||
           (c[a].target == c[b].target &&
            (c[a].start < c[b].start || (c[a].start == c[b].start && a < b)));
}

static bool range_less(const litryn_native_edit_cell *c, size_t a, size_t b)
{
    if (c[a].navigation_group != c[b].navigation_group)
    {
        return c[a].navigation_group < c[b].navigation_group;
    }
    if (c[a].start != c[b].start)
    {
        return c[a].start < c[b].start;
    }
    if ((c[a].length == 0) != (c[b].length == 0))
    {
        return c[a].length == 0;
    }
    if (c[a].line != c[b].line)
    {
        return c[a].line < c[b].line;
    }
    return a < b;
}

/* Cells already in both orders (and, in each group, in order of their ends too): the orders are
 * the identity and are not stored (a host that needs neither movement nor points). */
static bool cells_in_order(const litryn_native_edit_cell *c, size_t n)
{
    for (size_t i = 1; i < n; ++i)
    {
        if (!less(c, i - 1, i) || !range_less(c, i - 1, i) ||
            (c[i].navigation_group == c[i - 1].navigation_group &&
             c[i].start + c[i].length < c[i - 1].start + c[i - 1].length))
        {
            return false;
        }
    }
    return true;
}

typedef bool (*before_fn)(const void *context, const void *x, const void *y);

static size_t run_end(const unsigned char *p, size_t i, size_t n, size_t width, before_fn before,
                      const void *context)
{
    size_t j = i + 1;
    while (j < n && !before(context, p + j * width, p + (j - 1) * width))
    {
        ++j;
    }
    return j;
}

/* Whether run x's head comes before run y's. */
static bool head_before(const unsigned char *src, const size_t *at, size_t width, before_fn before,
                        const void *context, size_t x, size_t y)
{
    return before(context, src + at[x] * width, src + at[y] * width);
}

static void heap_down(const unsigned char *src, const size_t *at, size_t width, before_fn before,
                      const void *context, size_t *heap, size_t count, size_t i)
{
    for (;;)
    {
        size_t least = i;
        const size_t l = 2 * i + 1;
        const size_t r = l + 1;
        if (l < count && head_before(src, at, width, before, context, heap[l], heap[least]))
        {
            least = l;
        }
        if (r < count && head_before(src, at, width, before, context, heap[r], heap[least]))
        {
            least = r;
        }
        if (least == i)
        {
            return;
        }
        const size_t t = heap[i];
        heap[i] = heap[least];
        heap[least] = t;
        i = least;
    }
}

/* Stable natural merge sort. Every order here is total (each ends in an index tie-break), so
 * any correct sort gives the one sorted arrangement; this one merges the runs capture already
 * emits, so nearly ordered input costs about one pass instead of a heapsort. The runs merge at
 * once, by their heads: the least run gives every element before the next least head as one
 * block, found by galloping, so runs that interleave in a few long blocks (a page holding
 * footnotes emits its text and then its notes, every page's of each in order) cost a copy and a
 * few comparisons per block rather than a pass per doubling. */
static litryn_result run_sort(litryn_allocator a, void *base, size_t n, size_t width, size_t align,
                              before_fn before, const void *context)
{
    unsigned char *src = base;
    size_t runs = 0;
    for (size_t i = 0; i < n; i = run_end(src, i, n, width, before, context))
    {
        ++runs;
    }
    if (runs <= 1)
    {
        return LITRYN_OK;
    }
    if (runs > SIZE_MAX / (3 * sizeof(size_t)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    size_t *at = NULL; /* Per run its next element, its end, and the heap of runs by head. */
    TRY(litryn_allocate(a, n * width, align, &memory));
    const litryn_result s =
        litryn_allocate(a, 3 * runs * sizeof(size_t), _Alignof(size_t), (void **)&at);
    if (s != LITRYN_OK)
    {
        litryn_deallocate(a, memory, n * width, align);
        return s;
    }
    size_t *end = at + runs;
    size_t *heap = end + runs;
    size_t k = 0;
    for (size_t i = 0; i < n; ++k)
    {
        at[k] = i;
        i = end[k] = run_end(src, i, n, width, before, context);
        heap[k] = k;
    }
    for (size_t i = runs / 2; i-- > 0;)
    {
        heap_down(src, at, width, before, context, heap, runs, i);
    }
    unsigned char *dst = memory;
    size_t o = 0;
    size_t count = runs;
    while (count)
    {
        const size_t x = heap[0];
        size_t to = end[x];
        if (count > 1)
        {
            /* The next least head: run x's elements before it go now. */
            size_t y = heap[1];
            if (count > 2 && head_before(src, at, width, before, context, heap[2], y))
            {
                y = heap[2];
            }
            const unsigned char *next = src + at[y] * width;
            size_t lo = at[x] + 1; /* Its head is before next. */
            size_t step = 1;
            size_t hi = lo;
            while (hi < end[x] && before(context, src + hi * width, next))
            {
                lo = hi + 1;
                hi = step < end[x] - hi ? hi + step : end[x];
                step *= 2;
            }
            /* The first in [lo, hi) not before next (hi when none is). */
            while (lo < hi)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (before(context, src + mid * width, next))
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            to = lo;
        }
        memcpy(dst + o * width, src + at[x] * width, (to - at[x]) * width);
        o += to - at[x];
        at[x] = to;
        if (at[x] == end[x])
        {
            heap[0] = heap[--count];
        }
        heap_down(src, at, width, before, context, heap, count, 0);
    }
    memcpy(base, dst, n * width);
    litryn_deallocate(a, at, 3 * runs * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(a, memory, n * width, align);
    return LITRYN_OK;
}

typedef struct cell_order
{
    const litryn_native_edit_cell *cells;
    bool range;
} cell_order;

static bool cell_before(const void *context, const void *x, const void *y)
{
    const cell_order *o = context;
    const size_t a = *(const ordinal *)x;
    const size_t b = *(const ordinal *)y;
    return less(o->cells, a, b);
}

static bool range_before(const void *context, const void *x, const void *y)
{
    const cell_order *o = context;
    const size_t a = *(const size_t *)x;
    const size_t b = *(const size_t *)y;
    return range_less(o->cells, a, b);
}

/* Both orders are lexicographic over each cell's own key with the index as the final
 * tie-break. The target order holds ordinals; the range order holds size_t, as its second half
 * holds source offsets. */
static litryn_result cell_sort(litryn_allocator a, const litryn_native_edit_cell *c, ordinal *order,
                               size_t n)
{
    const cell_order o = {c, false};
    return run_sort(a, order, n, sizeof(*order), _Alignof(ordinal), cell_before, &o);
}

static litryn_result range_sort(litryn_allocator a, const litryn_native_edit_cell *c, size_t *order,
                                size_t n)
{
    const cell_order o = {c, true};
    return run_sort(a, order, n, sizeof(*order), _Alignof(size_t), range_before, &o);
}

/* Lines use native reading order (paint order in uniform prose); within each
 * line coordinate order is physical. Equal coordinates retain final producer
 * cell order and then left/right edge order. Opaque IDs are never renumbered. */
/* Line `line`'s box in framed descriptors: their own, or from their page lines, sought from page
 * *hint (litryn_page_lines_find's, as is `walked`). */
static litryn_line_box desc_box(const litryn_native_edit_descriptors *d, size_t line, size_t *hint,
                                size_t *walked)
{
    if (d->line_boxes)
    {
        return d->line_boxes[line];
    }
    const litryn_page_lines *e =
        litryn_page_lines_find(d->page_lines, d->pages, line, hint, walked);
    return litryn_page_lines_box(e, *hint, line - e->first_line);
}

/* Line `line`'s reading order, `page` the page of a cell on it. */
static size_t reading_order(const litryn_native_edit_descriptors *d, size_t line, size_t page)
{
    return d->framed ? desc_box(d, line, &page, NULL).order : line;
}

/* Line `line`'s page entry of a framed index (one exists: line < data.lines), from page *hint
 * when it or a later page near it holds the line; *hint is set to its page. */
static const litryn_page_lines *line_entry(const litryn_native_edit *v, size_t line, size_t *hint)
{
    return litryn_page_lines_find(v->page_lines, v->data.pages, line, hint, NULL);
}

/* Line `line`'s box in a framed index. */
static litryn_line_box box_at(const litryn_native_edit *v, size_t line, size_t *hint)
{
    const litryn_page_lines *e = line_entry(v, line, hint);
    return litryn_page_lines_box(e, *hint, line - e->first_line);
}

static size_t view_order(const litryn_native_edit *v, size_t line)
{
    size_t hint = 0;
    return v->data.framed ? box_at(v, line, &hint).order : line;
}

static bool visual_less(const litryn_native_edit_descriptors *d, size_t a, size_t b, bool group)
{
    const litryn_native_edit_cell *c = d->cells;
    const litryn_native_edit_cell *x = &c[a / 2];
    const litryn_native_edit_cell *y = &c[b / 2];
    size_t ax_group = group ? x->navigation_group : x->target;
    size_t bx_group = group ? y->navigation_group : y->target;
    if (ax_group != bx_group)
    {
        return ax_group < bx_group;
    }
    if (x->line != y->line)
    {
        return reading_order(d, x->line, x->page) < reading_order(d, y->line, y->page);
    }
    litryn_i64 ax = a % 2 ? x->right : x->left;
    litryn_i64 bx = b % 2 ? y->right : y->left;
    if (ax != bx)
    {
        return ax < bx;
    }
    if (group && a / 2 != b / 2)
    {
        return a / 2 < b / 2;
    }
    if (!group && x->cluster != y->cluster)
    {
        return x->cluster < y->cluster;
    }
    if (a / 2 != b / 2)
    {
        return a / 2 < b / 2;
    }
    return a % 2 < b % 2;
}

typedef struct visual_order
{
    const litryn_native_edit_descriptors *d;
    bool group;
} visual_order;

static bool visual_before(const void *context, const void *x, const void *y)
{
    const visual_order *o = context;
    return visual_less(o->d, ((const placement *)x)->stop, ((const placement *)y)->stop, o->group);
}

/* Capture emits stops in reading order, so the input is usually already in order or close to
 * it. The order is total: equal coordinates keep producer cell order, then edge order. */
static litryn_result visual_sort(litryn_allocator a, const litryn_native_edit_descriptors *d,
                                 placement *p, size_t n, bool group)
{
    const visual_order o = {d, group};
    return run_sort(a, p, n, sizeof(*p), _Alignof(placement), visual_before, &o);
}

static litryn_result allocate(litryn_native_edit *v, size_t n, size_t width, size_t align, void **p)
{
    if (!n)
    {
        *p = NULL;
        return LITRYN_OK;
    }
    if (v->storage > v->limits.storage_bytes || n > (v->limits.storage_bytes - v->storage) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(v->allocator, n * width, align, p));
    v->storage += n * width;
    return LITRYN_OK;
}

/* Frees the point index, and the movement indexes, each as built: none is left. */
static void points_free(litryn_native_edit *v)
{
    if (v->tree)
    {
        litryn_deallocate(v->allocator, v->tree, 2 * v->leaves * sizeof(box), _Alignof(box));
        v->storage -= 2 * v->leaves * sizeof(box);
    }
    v->tree = NULL;
}

static void movement_free(litryn_native_edit *v)
{
    /* The movement arrays exist only when built (litryn_native_edit_limits.without_movement). */
    const size_t moving = v->movement ? v->data.count : 0;
    litryn_deallocate(v->allocator, v->visual, 2 * moving * sizeof(placement), _Alignof(placement));
    litryn_deallocate(v->allocator, v->positions, 2 * moving * sizeof(ordinal), _Alignof(ordinal));
    litryn_deallocate(v->allocator, v->lines, v->line_count * sizeof(visual_line),
                      _Alignof(visual_line));
    litryn_deallocate(v->allocator, v->group_visual, 2 * moving * sizeof(placement),
                      _Alignof(placement));
    litryn_deallocate(v->allocator, v->group_positions, 2 * moving * sizeof(ordinal),
                      _Alignof(ordinal));
    litryn_deallocate(v->allocator, v->group_lines, v->group_line_count * sizeof(group_line),
                      _Alignof(group_line));
    litryn_deallocate(v->allocator, v->held, (moving ? v->data.lines + 1 : 0) * sizeof(ordinal),
                      _Alignof(ordinal));
    litryn_deallocate(v->allocator, v->words, v->word_count * sizeof(word_candidate),
                      _Alignof(word_candidate));
    litryn_deallocate(v->allocator, v->word_targets,
                      (v->word_count ? v->data.targets + 1 : 0) * sizeof(size_t), _Alignof(size_t));
    v->storage -= v->navigation_storage + v->word_storage;
    v->navigation_storage = v->word_storage = 0;
    v->positions = v->group_positions = NULL;
    v->visual = v->group_visual = NULL;
    v->lines = NULL;
    v->group_lines = NULL;
    v->held = NULL;
    v->words = NULL;
    v->word_targets = NULL;
    v->word_count = v->visual_count = v->line_count = v->group_line_count = 0;
    v->movement = false;
}

/* Frees the query index: everything but the descriptors' cells and boxes and the owner. */
static void queries_free(litryn_native_edit *v)
{
    points_free(v);
    movement_free(v);
    litryn_deallocate(v->allocator, v->order, v->data.count * sizeof(ordinal), _Alignof(ordinal));
    litryn_deallocate(v->allocator, v->range_order, 2 * v->data.count * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(v->allocator, v->targets, (v->data.targets + 1) * sizeof(size_t),
                      _Alignof(size_t));
    v->order = NULL;
    v->range_order = v->targets = NULL;
}

void litryn_native_edit_destroy(litryn_native_edit *v)
{
    if (!v)
    {
        return;
    }
    for (size_t i = 0; v->page_lines && i < v->data.pages; ++i)
    {
        litryn_page_line_boxes_drop(v->page_lines[i].chunk);
    }
    litryn_deallocate(v->allocator, v->page_lines,
                      (v->page_lines ? v->data.pages : 0) * sizeof(litryn_page_lines),
                      _Alignof(litryn_page_lines));
    litryn_deallocate(v->allocator, (void *)v->data.page_boxes,
                      v->data.pages * sizeof(litryn_page_box), _Alignof(litryn_page_box));
    for (size_t i = 0; i < v->data.segment_count; ++i)
    {
        chunk_release(v->segments[i].chunk);
    }
    litryn_deallocate(v->allocator, v->segments,
                      v->segment_capacity * sizeof(litryn_native_edit_segment),
                      _Alignof(litryn_native_edit_segment));
    queries_free(v);
    litryn_deallocate(v->allocator, v, sizeof(*v), _Alignof(litryn_native_edit));
}

bool litryn_native_edit_queries_released(const litryn_native_edit *v)
{
    return v && v->released;
}

void litryn_native_edit_release_queries(litryn_native_edit *v)
{
    if (!v || v->released)
    {
        return;
    }
    queries_free(v);
    v->storage = sizeof(*v) + v->cell_storage + v->data.pages * sizeof(litryn_page_box);
    v->navigation_storage = v->word_storage = 0;
    v->released = true;
}

/* Construction succeeded: the cells go into chunks, and an adopted array is freed. */
static litryn_result finish(litryn_native_edit *v, const litryn_native_edit_descriptors *d,
                            const size_t *adopt, const litryn_native_edit_segment *segments,
                            size_t segment_count, litryn_native_edit **out)
{
    const litryn_result s = segments
                                ? install(v, d->cells, d->bends, d->count, segments, segment_count)
                                : pack(v, d->cells, d->bends, d->count);
    if (s != LITRYN_OK)
    {
        litryn_native_edit_destroy(v);
        return s;
    }
    if (adopt && *adopt)
    {
        litryn_deallocate(v->allocator, (void *)d->cells, *adopt * sizeof(litryn_native_edit_cell),
                          _Alignof(litryn_native_edit_cell));
    }
    *out = v;
    return LITRYN_OK;
}

/* Whether `b` is the piece after `a` of one stretch across texts: on one line, in another text,
 * starting where a ends. A cluster across texts is such pieces, sharing the cluster. */
static bool next_piece(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    return a->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
           b->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !a->suppressed && !b->suppressed &&
           a->target != b->target && a->page == b->page && a->line == b->line && a->rtl == b->rtl &&
           a->bent == b->bent && a->start + a->length == b->start;
}

/* Whether `b` continues the grapheme `a` holds (litryn_native_edit_cell.joined_after): the two
 * pieces of one grapheme on one line, in one text or two of one navigation group, b's start
 * where a ends. */
static bool joined_pair(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    return a->joined_after && b->joined_before && a->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
           b->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !a->suppressed && !b->suppressed &&
           a->page == b->page && a->line == b->line && a->rtl == b->rtl && a->bent == b->bent &&
           a->navigation_group == b->navigation_group && a->start + a->length == b->start;
}

/* Running facts of the cells checked so far (check_cell). */
typedef struct check_state
{
    size_t words, blanks, gaps, last_cluster;
    size_t box_walks; /* litryn_native_edit_view.box_walks */
} check_state;

/* One cell of the descriptors, with the next on its page (NULL: none) and the one before it in
 * the index (NULL: none): every requirement the index places on a cell. */
static litryn_result check_cell(const litryn_native_edit_descriptors *d,
                                const litryn_native_edit_limits *lim,
                                const litryn_native_edit_cell *c,
                                const litryn_native_edit_cell *next,
                                const litryn_native_edit_cell *previous, check_state *k)
{
    const litryn_native_edit_limits l = *lim;
    REQUIRE(c->navigation_group != SIZE_MAX && c->target < d->targets && c->page < d->pages &&
            c->line < d->lines && c->start <= SIZE_MAX - c->length && c->left <= c->right &&
            c->top < c->bottom);
    REQUIRE(!d->page_boxes[c->page].blank);
    size_t box_page = c->page;
    const litryn_line_box bounds = d->framed ? desc_box(d, c->line, &box_page, &k->box_walks)
                                             : (litryn_line_box){d->page_boxes[c->page].body_left,
                                                                 d->page_boxes[c->page].body_top,
                                                                 d->page_boxes[c->page].body_right,
                                                                 d->page_boxes[c->page].body_bottom,
                                                                 c->page,
                                                                 c->line,
                                                                 SIZE_MAX};
    /* A cell standing nowhere on its page is not held to its line's box: a turned cell, which its
     * bend places, and a suppressed one, which has no stop or paint (on a turned line its
     * unturned extent may lie outside: a quarter-turned table cell's lines stack past its row). */
    REQUIRE(bounds.page == c->page && (!d->framed || c->bent || c->suppressed ||
                                       (c->top >= bounds.top && c->bottom <= bounds.bottom)));
    REQUIRE((unsigned)c->logical_before_word <= LITRYN_NATIVE_WORD_BOTH &&
            (unsigned)c->logical_after_word <= LITRYN_NATIVE_WORD_BOTH);
    if (c->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER || c->suppressed)
    {
        /* An empty turned line's caret cell is bent (native_edit_capture). */
        REQUIRE(!c->logical_before_word && !c->logical_after_word &&
                (!c->bent || ((c->kind == LITRYN_NATIVE_EDIT_HARDLINE ||
                               c->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH) &&
                              !c->suppressed)));
    }
    REQUIRE(!c->continuation ||
            (c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c->suppressed && !c->rtl &&
             !c->logical_before_word && !c->logical_after_word && !c->continued));
    REQUIRE(!c->opening || c->continuation);
    /* A broken formula's own cell whose start stop its opening continuation holds has no word
     * edge on that side (only a Text target's cells take edges). */
    REQUIRE(!c->continued || (c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c->suppressed &&
                              !c->rtl && !c->logical_before_word));
    k->words += (c->logical_before_word != 0) + (size_t)(c->logical_after_word != 0);
    if (c->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH || c->kind == LITRYN_NATIVE_EDIT_HARDLINE)
    {
        REQUIRE(c->cluster == SIZE_MAX && !c->length && !c->rtl && !c->suppressed &&
                (c->bent ? c->left < c->right
                         : c->left >= bounds.left && c->left <= bounds.right &&
                               c->right == bounds.right) &&
                !c->singleton_right);
        if (k->blanks == l.blank_cells || k->blanks + k->gaps == l.singleton_stops)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++k->blanks;
    }
    else if (c->kind == LITRYN_NATIVE_EDIT_VACANT_GAP)
    {
        REQUIRE(c->cluster == SIZE_MAX && !c->length && !c->rtl && !c->suppressed);
        REQUIRE(c->left >= bounds.left && c->right <= bounds.right &&
                (!(d->framed || d->page_boxes[c->page].source_page) ||
                 (c->top >= bounds.top && c->bottom <= bounds.bottom)));
        REQUIRE(c->left == c->right ||
                (c->singleton_right ? c->left == bounds.left : c->right == bounds.right));
        if (k->gaps == l.gap_cells || k->blanks + k->gaps == l.singleton_stops)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++k->gaps;
    }
    else if (c->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK)
    {
        REQUIRE(c->cluster == SIZE_MAX && c->length && c->suppressed && !c->rtl &&
                !c->singleton_right && c->left == c->right && next);
        REQUIRE((next->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                 next->kind == LITRYN_NATIVE_EDIT_HARDLINE) &&
                !next->suppressed && next->target == c->target &&
                next->navigation_group == c->navigation_group && next->page == c->page &&
                next->line == c->line && next->start == c->start + c->length &&
                next->left == c->left && next->top == c->top && next->bottom == c->bottom);
    }
    else
    {
        /* Clusters increase strictly, but for the pieces of a cluster across texts (a grapheme
         * across texts shaped as one cluster), which share it, one after another. */
        REQUIRE(!c->singleton_right && c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                c->cluster < d->clusters && c->length &&
                (k->last_cluster == SIZE_MAX || c->cluster > k->last_cluster ||
                 (c->cluster == k->last_cluster && previous && previous->cluster == c->cluster &&
                  next_piece(previous, c))));
        k->last_cluster = c->cluster;
    }
    /* A grapheme's pieces (litryn_native_edit_cell.joined_before): each joined side faces its
     * partner beside it in the cells' order, with no stop or word edge there. */
    if (c->joined_before || c->joined_after)
    {
        REQUIRE(c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c->suppressed && !c->continuation &&
                !c->continued && !c->opening);
        REQUIRE(!c->joined_before || !c->logical_before_word);
        REQUIRE(!c->joined_after || !c->logical_after_word);
        REQUIRE(!c->joined_before || (previous && joined_pair(previous, c)) ||
                (next && joined_pair(next, c)));
        REQUIRE(!c->joined_after || (previous && joined_pair(c, previous)) ||
                (next && joined_pair(c, next)));
    }
    if (previous)
    {
        REQUIRE(c->page >= previous->page && c->line >= previous->line);
        if (c->line == previous->line)
        {
            REQUIRE(c->page == previous->page && c->top == previous->top &&
                    c->bottom == previous->bottom);
        }
    }
    return LITRYN_OK;
}

/* The descriptors' counts against the limits and the representation, and their page and line
 * boxes; *construction receives the visits the index's construction is charged. */
/* The descriptors' counts against the limits, and with every_line each line box (else the boxes
 * of the pages that take no chunk are checked as their chunks are made: make_pages). */
static litryn_result check_descriptors(const litryn_native_edit_descriptors *d,
                                       const litryn_native_edit_limits *lim, bool every_line,
                                       size_t *out)
{
    const litryn_native_edit_limits l = *lim;
    if (d->targets > l.targets || d->targets == SIZE_MAX || d->count > l.stops / 2 ||
        d->count > l.records || d->pages > l.records ||
        sizeof(litryn_native_edit) > l.storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* The index numbers stops, lines, pages and groups in an ordinal (see its type). */
    if (d->count >= ORDINAL_MAX / 2 || d->pages >= ORDINAL_MAX || d->lines >= ORDINAL_MAX ||
        d->targets >= ORDINAL_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Reserve a conservative bound before even validating records: heapsort
     * needs at most two comparisons per level/element plus heap construction;
     * linear validation, tree fill and target indexes fit the remaining terms. */
    size_t logarithm = 0;
    for (size_t n = d->count; n > 1; n = n / 2 + n % 2)
    {
        ++logarithm;
    }
    size_t per_record = 28 * logarithm + 72;
    if (l.construction_visits < 3 || d->targets > l.construction_visits - 3 ||
        d->count > (l.construction_visits - 3 - d->targets) / per_record)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t construction = 3 + d->targets + d->count * per_record;
    if (d->pages > l.construction_visits - construction ||
        d->pages > l.storage_bytes / sizeof(litryn_page_box))
    {
        return LITRYN_ERROR_LIMIT;
    }
    construction += d->pages;
    if (d->framed)
    {
        if (d->lines > l.records / 2 || d->lines > (l.construction_visits - construction) / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        construction += d->lines * 2;
        /* Given page lines, before any of their boxes is read: each page's entry from the line the
         * pages before it end at, its boxes its chunk's whole count (none on a blank page), so
         * every line is in exactly one entry and no read leaves its chunk. */
        size_t held = 0;
        for (size_t p = 0; d->page_lines && p < d->pages; ++p)
        {
            const litryn_page_lines *e = &d->page_lines[p];
            REQUIRE(e->first_line == held && e->count <= d->lines - held &&
                    (e->count ? e->chunk && !d->page_boxes[p].blank &&
                                    litryn_page_line_boxes_count(e->chunk) == e->count &&
                                    e->boxes == litryn_page_line_boxes_at(e->chunk)
                              : !e->chunk));
            held += e->count;
        }
        REQUIRE(!d->page_lines || held == d->lines);
        for (size_t i = 0; every_line && d->line_boxes && i < d->lines; ++i)
        {
            const litryn_line_box b = d->line_boxes[i];
            REQUIRE(b.left < b.right && b.top < b.bottom && b.page < d->pages &&
                    b.order < d->lines && !d->page_boxes[b.page].blank &&
                    (!i || b.page >= d->line_boxes[i - 1].page));
        }
        for (size_t p = 0; every_line && d->page_lines && p < d->pages; ++p)
        {
            const litryn_page_lines *e = &d->page_lines[p];
            for (size_t i = 0; i < e->count; ++i)
            {
                const litryn_line_box b = litryn_page_lines_box(e, p, i);
                REQUIRE(b.left < b.right && b.top < b.bottom && b.order < d->lines);
            }
        }
    }
    for (size_t i = 0; i < d->pages; ++i)
    {
        REQUIRE(litryn_page_box_valid(d->page_boxes[i]) &&
                (d->framed || litryn_page_box_same_layout(d->page_boxes[0], d->page_boxes[i])));
    }
    *out = construction;
    return LITRYN_OK;
}

/* Page p's lines from line `line` as a chunk of their own: the next boxes on page p, each checked
 * (page_count, the number of them). */
static litryn_result make_page(litryn_native_edit *v, const litryn_native_edit_descriptors *d,
                               litryn_allocator a, size_t p, size_t line, litryn_page_lines *e,
                               size_t *count)
{
    size_t n = 0;
    while (line + n < d->lines && d->line_boxes[line + n].page == p)
    {
        const litryn_line_box b = d->line_boxes[line + n];
        REQUIRE(b.left < b.right && b.top < b.bottom && b.order < d->lines);
        ++n;
    }
    *e = (litryn_page_lines){.first_line = line};
    *count = n;
    if (!n)
    {
        return LITRYN_OK;
    }
    REQUIRE(!d->page_boxes[p].blank);
    const size_t bytes = litryn_page_line_boxes_bytes(n);
    if (v->storage > v->limits.storage_bytes || bytes > v->limits.storage_bytes - v->storage)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_page_line_boxes_make(a, d->line_boxes + line, n, e));
    e->first_line = line;
    v->storage += bytes;
    v->cell_storage += bytes;
    return LITRYN_OK;
}

/* Page p's lines as the descriptors give them (their page_lines): the entry's
 * chunk held, the entry checked by check_descriptors (its boxes when every line is). */
static litryn_result hold_page(litryn_native_edit *v, const litryn_native_edit_descriptors *d,
                               size_t p, litryn_page_lines *e, size_t *count)
{
    const litryn_page_lines *g = &d->page_lines[p];
    const size_t n = g->count;
    *e = *g;
    *count = n;
    if (!n)
    {
        return LITRYN_OK;
    }
    const size_t bytes = litryn_page_line_boxes_bytes(n);
    if (v->storage > v->limits.storage_bytes || bytes > v->limits.storage_bytes - v->storage)
    {
        *e = (litryn_page_lines){0};
        return LITRYN_ERROR_LIMIT;
    }
    litryn_page_line_boxes_hold(g->chunk);
    v->storage += bytes;
    v->cell_storage += bytes;
    return LITRYN_OK;
}

/* Whether the descriptors' line boxes' orders are their lines' reading order, each line one. */
static litryn_result check_orders(litryn_allocator a, const litryn_native_edit_descriptors *d)
{
    if (!d->framed || !d->lines)
    {
        return LITRYN_OK;
    }
    size_t *scratch = NULL;
    TRY(litryn_allocate(a, d->lines * sizeof(size_t), _Alignof(size_t), (void **)&scratch));
    bool valid = true;
    if (d->line_boxes)
    {
        valid = litryn_line_boxes_valid(d->line_boxes, d->lines, d->page_boxes, d->pages, scratch);
    }
    else
    {
        /* Each order once: the boxes themselves were checked (check_descriptors). */
        for (size_t i = 0; i < d->lines; ++i)
        {
            scratch[i] = SIZE_MAX;
        }
        for (size_t p = 0; valid && p < d->pages; ++p)
        {
            const litryn_page_lines *e = &d->page_lines[p];
            for (size_t i = 0; valid && i < e->count; ++i)
            {
                const size_t order = litryn_page_lines_box(e, p, i).order;
                valid = order < d->lines && scratch[order] == SIZE_MAX;
                if (valid)
                {
                    scratch[order] = e->first_line + i;
                }
            }
        }
    }
    litryn_deallocate(a, scratch, d->lines * sizeof(size_t), _Alignof(size_t));
    return valid ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The descriptors' page boxes, copied into the index, and its pages' lines: each page holds the
 * chunk the descriptors' page_lines give it (hold_page); without them each page gets a chunk of
 * its boxes, each checked, made by f->chunks when valid. */
static litryn_result make_pages(litryn_native_edit *v, const litryn_native_edit_descriptors *d,
                                const litryn_native_edit_pages_from *f)
{
    TRY(allocate(v, d->pages, sizeof(litryn_page_box), _Alignof(litryn_page_box),
                 (void **)&v->data.page_boxes));
    if (d->pages)
    {
        memcpy((void *)v->data.page_boxes, d->page_boxes, d->pages * sizeof(litryn_page_box));
    }
    if (!d->framed || !d->pages)
    {
        return LITRYN_OK;
    }
    TRY(allocate(v, d->pages, sizeof(litryn_page_lines), _Alignof(litryn_page_lines),
                 (void **)&v->page_lines));
    memset(v->page_lines, 0, d->pages * sizeof(litryn_page_lines));
    v->data.page_lines = v->page_lines;
    v->cell_storage += d->pages * sizeof(litryn_page_lines);
    const bool chunked = f && litryn_allocator_is_valid(f->chunks);
    const litryn_allocator made_by = chunked ? f->chunks : v->allocator;
    size_t line = 0;
    for (size_t p = 0; p < d->pages; ++p)
    {
        litryn_page_lines *e = &v->page_lines[p];
        size_t n = 0;
        if (d->page_lines)
        {
            TRY(hold_page(v, d, p, e, &n));
        }
        else
        {
            TRY(make_page(v, d, made_by, p, line, e, &n));
        }
        line += n;
    }
    REQUIRE(line == d->lines);
    return LITRYN_OK;
}

/* Where cell c takes the clicks: its box, an empty line's whole box from its origin (its line's
 * box, NULL unframed), a turned cell's turned bounds (tested exactly by bent_side). */
static litryn_result cell_hit(const litryn_line_box *line, const litryn_page_box *page_boxes,
                              const litryn_native_edit_cell *c, const litryn_native_edit_bend *bend,
                              box *out)
{
    /* An empty line's caret stands at its origin; all of its box takes the clicks. */
    const bool blank =
        c->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH || c->kind == LITRYN_NATIVE_EDIT_HARDLINE;
    const litryn_i64 hit_left = !blank ? c->left
                                : line ? line->left
                                       : page_boxes[c->page].body_left;
    *out = (box){hit_left, c->top, c->right, c->bottom, (ordinal)c->page, (ordinal)c->page};
    if (c->bent)
    {
        REQUIRE(bend);
        int64_t q[4];
        TRY(litryn_turn_bounds(bend->axes, bend->place, bend->anchor, c->left, c->top, c->right,
                               c->bottom, q));
        out->left = q[0];
        out->top = q[1];
        out->right = q[2];
        out->bottom = q[3];
    }
    return LITRYN_OK;
}

/* The union of b and r, which follows it in cell order (an empty box: first_page ORDINAL_MAX). */
static box join(box b, box r)
{
    if (b.first_page == ORDINAL_MAX)
    {
        return r;
    }
    if (r.first_page != ORDINAL_MAX)
    {
        b.left = r.left < b.left ? r.left : b.left;
        b.top = r.top < b.top ? r.top : b.top;
        b.right = r.right > b.right ? r.right : b.right;
        b.bottom = r.bottom > b.bottom ? r.bottom : b.bottom;
        b.last_page = r.last_page > b.last_page ? r.last_page : b.last_page;
        b.first_page = r.first_page < b.first_page ? r.first_page : b.first_page;
    }
    return b;
}

/* Whether point (x, y) of `page` falls outside b. */
static bool misses(const box *b, size_t page, litryn_i64 x, litryn_i64 y)
{
    return b->first_page == ORDINAL_MAX || page < b->first_page || page > b->last_page ||
           x < b->left || (x >= b->right && b->left != b->right) || x > b->right || y < b->top ||
           y >= b->bottom;
}

/* The point index over the cells (litryn_native_edit_limits.without_points): a tree whose leaves
 * each hold the hit boxes' union of LEAF_CELLS consecutive cells, which a query tests one by one
 * (cell_hit). */
static litryn_result build_points(litryn_native_edit *v, const litryn_native_edit_descriptors *d)
{
    TRY(allocate(v, 2 * v->leaves, sizeof(box), _Alignof(box), (void **)&v->tree));
    for (size_t i = 0; i < v->leaves; ++i)
    {
        box b = {.first_page = ORDINAL_MAX};
        for (size_t k = i * LEAF_CELLS; k < d->count && k < (i + 1) * LEAF_CELLS; ++k)
        {
            box r;
            size_t page = d->cells[k].page;
            const litryn_line_box line =
                d->framed ? desc_box(d, d->cells[k].line, &page, &v->data.box_walks)
                          : (litryn_line_box){0};
            TRY(cell_hit(d->framed ? &line : NULL, d->page_boxes, &d->cells[k],
                         d->cells[k].bent && d->bends ? &d->bends[k] : NULL, &r));
            b = join(b, r);
        }
        v->tree[v->leaves + i] = b;
    }
    for (size_t i = v->leaves; i > 1; --i)
    {
        size_t n = i - 1;
        v->tree[n] = join(v->tree[n * 2], v->tree[n * 2 + 1]);
    }
    return LITRYN_OK;
}

/* Whether position i of a visual order begins a line: a target's (visual_line_starts) or a
 * navigation group's (group_line_starts) stops on one physical line. */
static bool visual_line_starts(const litryn_native_edit_descriptors *d, const placement *p,
                               size_t i)
{
    const litryn_native_edit_cell *c = &d->cells[p[i].stop / 2];
    const litryn_native_edit_cell *b = i ? &d->cells[p[i - 1].stop / 2] : NULL;
    return !b || c->target != b->target || c->line != b->line;
}

static bool group_line_starts(const litryn_native_edit_descriptors *d, const placement *p, size_t i)
{
    const litryn_native_edit_cell *c = &d->cells[p[i].stop / 2];
    const litryn_native_edit_cell *b = i ? &d->cells[p[i - 1].stop / 2] : NULL;
    return !b || c->navigation_group != b->navigation_group || c->line != b->line;
}

/* The arrow and word movement indexes over the cells (litryn_native_edit_limits.
 * without_movement), after the target order: on success v->movement. A refusal leaves what it
 * allocated for the owner to free. */
static litryn_result build_movement(litryn_native_edit *v, const litryn_native_edit_descriptors *d)
{
    const litryn_allocator a = v->allocator;
    v->movement = true;
    const size_t stops = 2 * d->count; /* Checked by check_descriptors. */
    if (!stops)
    {
        return LITRYN_OK;
    }
    const size_t navigation_start = v->storage;
    TRY(allocate(v, stops, sizeof(placement), _Alignof(placement), (void **)&v->visual));
    TRY(allocate(v, stops, sizeof(ordinal), _Alignof(ordinal), (void **)&v->positions));
    TRY(allocate(v, stops, sizeof(placement), _Alignof(placement), (void **)&v->group_visual));
    TRY(allocate(v, stops, sizeof(ordinal), _Alignof(ordinal), (void **)&v->group_positions));
    TRY(allocate(v, d->lines + 1, sizeof(ordinal), _Alignof(ordinal), (void **)&v->held));
    v->navigation_storage = v->storage - navigation_start;
    if (v->held)
    {
        memset(v->held, 0, (d->lines + 1) * sizeof(ordinal));
        for (size_t i = 0; i < d->count; ++i)
        {
            const size_t order = reading_order(d, d->cells[i].line, d->cells[i].page);
            if (order < d->lines)
            {
                v->held[order + 1] = 1;
            }
        }
        for (size_t k = 0; k < d->lines; ++k)
        {
            v->held[k + 1] = (ordinal)(v->held[k + 1] + v->held[k]);
        }
    }
    const size_t word_storage_start = v->storage;
    const size_t word_count = v->word_cells;
    v->word_count = word_count;
    if (word_count)
    {
        REQUIRE(d->targets < SIZE_MAX);
        TRY(allocate(v, word_count, sizeof(word_candidate), _Alignof(word_candidate),
                     (void **)&v->words));
        TRY(allocate(v, d->targets + 1, sizeof(size_t), _Alignof(size_t),
                     (void **)&v->word_targets));
    }
    v->word_storage = v->storage - word_storage_start;
    /* Reuse the independently validated target/logical cell order. Nonoverlap
     * makes its logical before/after edges sorted without another heapsort. */
    if (v->word_count)
    {
        size_t cursor = 0;
        size_t end = target_first(v, 0);
        for (size_t target = 0; target < d->targets; ++target)
        {
            v->word_targets[target] = cursor;
            ordinal previous = ORDINAL_MAX;
            const size_t first = end;
            end = target_first(v, target + 1);
            for (size_t i = first; i < end; ++i)
            {
                size_t cell = order_at(v, i);
                const litryn_native_edit_cell *c = &d->cells[cell];
                for (unsigned edge = 0; edge < 2; ++edge)
                {
                    unsigned flags = edge ? c->logical_after_word : c->logical_before_word;
                    if (!flags)
                    {
                        continue;
                    }
                    if (flags & LITRYN_NATIVE_WORD_START)
                    {
                        previous = (ordinal)cursor;
                    }
                    v->words[cursor++] =
                        (word_candidate){.previous_start = previous,
                                         .next_end = ORDINAL_MAX,
                                         .stop = (ordinal)(cell * 2 + ((edge != 0) != c->rtl))};
                }
            }
            ordinal next = ORDINAL_MAX;
            for (size_t i = cursor; i > v->word_targets[target];)
            {
                --i;
                size_t stop = v->words[i].stop;
                const litryn_native_edit_cell *c = &d->cells[stop / 2];
                unsigned flags =
                    ((stop % 2 != 0) != c->rtl) ? c->logical_after_word : c->logical_before_word;
                if (flags & LITRYN_NATIVE_WORD_END)
                {
                    next = (ordinal)i;
                }
                v->words[i].next_end = next;
            }
        }
        v->word_targets[d->targets] = cursor;
    }

    for (size_t i = 0; i < stops; ++i)
    {
        v->positions[i] = ORDINAL_MAX;
        if (litryn_native_edit_has_stop(&d->cells[i / 2], i % 2 != 0))
        {
            v->visual[v->visual_count++].stop = (ordinal)i;
        }
    }
    TRY(visual_sort(a, d, v->visual, v->visual_count, false));
    size_t lines = 0;
    for (size_t i = 0; i < v->visual_count; ++i)
    {
        lines += visual_line_starts(d, v->visual, i);
    }
    TRY(allocate(v, lines, sizeof(visual_line), _Alignof(visual_line), (void **)&v->lines));
    v->line_count = lines;
    v->navigation_storage += lines * sizeof(visual_line);
    for (size_t i = 0, k = 0; i < v->visual_count; ++i)
    {
        size_t stop = v->visual[i].stop;
        if (visual_line_starts(d, v->visual, i))
        {
            v->lines[k++] = (visual_line){.first = (ordinal)i,
                                          .end = (ordinal)i,
                                          .target = (ordinal)d->cells[stop / 2].target};
        }
        v->lines[k - 1].end = (ordinal)(i + 1);
        v->positions[stop] = (ordinal)i;
    }
    /* Separate group index: source permission was proved by capture. This index
     * changes movement eligibility only, never target/range membership. */
    for (size_t i = 0; i < stops; ++i)
    {
        v->group_positions[i] = ORDINAL_MAX;
    }
    for (size_t i = 0; i < v->visual_count; ++i)
    {
        v->group_visual[i].stop = v->visual[i].stop;
    }
    TRY(visual_sort(a, d, v->group_visual, v->visual_count, true));
    size_t group_lines = 0;
    for (size_t i = 0; i < v->visual_count; ++i)
    {
        group_lines += group_line_starts(d, v->group_visual, i);
    }
    TRY(allocate(v, group_lines, sizeof(group_line), _Alignof(group_line),
                 (void **)&v->group_lines));
    v->group_line_count = group_lines;
    v->navigation_storage += group_lines * sizeof(group_line);
    for (size_t i = 0, k = 0; i < v->visual_count; ++i)
    {
        size_t stop = v->group_visual[i].stop;
        const litryn_native_edit_cell *c = &d->cells[stop / 2];
        if (group_line_starts(d, v->group_visual, i))
        {
            v->group_lines[k++] = (group_line){.first = (ordinal)i,
                                               .end = (ordinal)i,
                                               .group = (ordinal)c->navigation_group,
                                               .physical_line = (ordinal)c->line};
        }
        v->group_lines[k - 1].end = (ordinal)(i + 1);
        v->group_positions[stop] = (ordinal)i;
    }
    return LITRYN_OK;
}

static litryn_result create_with(litryn_allocator a, const litryn_native_edit_descriptors *d,
                                 const size_t *adopt, const litryn_native_edit_segment *segments,
                                 size_t segment_count, bool proved,
                                 const litryn_native_edit_pages_from *f,
                                 litryn_native_edit_limits l, litryn_native_edit **out)
{
    REQUIRE(d && out && litryn_allocator_is_valid(a) && (!d->count || d->cells) &&
            (!d->pages || d->page_boxes) &&
            (d->framed ? (!d->lines || !d->line_boxes != !d->page_lines)
                       : !d->line_boxes && !d->page_lines) &&
            d->identity.frame && d->identity.resources && d->identity.evaluation &&
            d->identity.source && d->identity.revision && l.targets && l.stops && l.records &&
            l.blank_cells && l.gap_cells && l.singleton_stops && l.storage_bytes && l.visits &&
            l.regions && l.construction_visits);
    size_t construction = 0;
    TRY(check_descriptors(d, &l, true, &construction));
    check_state k = {.last_cluster = SIZE_MAX};
    for (size_t i = 0; i < d->count; ++i)
    {
        TRY(check_cell(d, &l, &d->cells[i], i + 1 < d->count ? &d->cells[i + 1] : NULL,
                       i ? &d->cells[i - 1] : NULL, &k));
    }
    const size_t word_count = k.words;
    /* Validated groups, numbered in an ordinal like the rest of the index. */
    for (size_t i = 0; i < d->count; ++i)
    {
        if (d->cells[i].navigation_group >= ORDINAL_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    if (word_count)
    {
        if (d->targets + 1 > l.construction_visits - construction ||
            word_count > (l.construction_visits - construction - d->targets - 1) / 6)
        {
            return LITRYN_ERROR_LIMIT;
        }
        construction += d->targets + 1 + 6 * word_count;
    }
    litryn_native_edit *v = NULL;
    TRY(litryn_allocate(a, sizeof(*v), _Alignof(litryn_native_edit), (void **)&v));
    *v = (litryn_native_edit){.allocator = a,
                              .limits = l,
                              .data = {.identity = d->identity,
                                       .targets = d->targets,
                                       .pages = d->pages,
                                       .lines = d->lines,
                                       .clusters = d->clusters,
                                       .count = d->count,
                                       .framed = d->framed,
                                       .blanks = k.blanks,
                                       .gaps = k.gaps,
                                       .checked_cells = d->count,
                                       .box_walks = k.box_walks},
                              .storage = sizeof(*v),
                              .leaves = 1,
                              .construction = construction,
                              .word_cells = word_count,
                              .segments_proved = proved};
    while (v->leaves < (d->count + LEAF_CELLS - 1) / LEAF_CELLS)
    {
        if (v->leaves > SIZE_MAX / 4)
        {
            litryn_native_edit_destroy(v);
            return LITRYN_ERROR_LIMIT;
        }
        v->leaves *= 2;
    }
    /* The cells are read from the caller's array during construction and packed into chunks at
     * its end; an adopted array is freed only then, so a refusal leaves it with the caller. */
    litryn_result s = LITRYN_OK;
    /* Without movement and points, cells already in order need no stored orders. */
    const bool identity =
        l.without_points && l.without_movement && cells_in_order(d->cells, d->count);
    if (s == LITRYN_OK && !identity)
    {
        s = allocate(v, d->count, sizeof(ordinal), _Alignof(ordinal), (void **)&v->order);
    }
    if (s == LITRYN_OK)
    {
        s = allocate(v, d->targets + 1, sizeof(size_t), _Alignof(size_t), (void **)&v->targets);
    }
    if (s == LITRYN_OK && !identity)
    {
        s = allocate(v, 2 * d->count, sizeof(size_t), _Alignof(size_t), (void **)&v->range_order);
    }
    if (s != LITRYN_OK)
    {
        litryn_native_edit_destroy(v);
        return s;
    }
    s = make_pages(v, d, f);
    if (s == LITRYN_OK)
    {
        s = check_orders(a, d);
    }
    if (s != LITRYN_OK)
    {
        litryn_native_edit_destroy(v);
        return s;
    }
    for (size_t i = 0; v->order && i < d->count; ++i)
    {
        v->order[i] = (ordinal)i;
    }
    s = identity ? LITRYN_OK : cell_sort(a, d->cells, v->order, d->count);
    if (s != LITRYN_OK)
    {
        litryn_native_edit_destroy(v);
        return s;
    }
    for (size_t i = 0; !identity && i < d->count; ++i)
    {
        v->range_order[i] = i;
    }
    s = identity ? LITRYN_OK : range_sort(a, d->cells, v->range_order, d->count);
    if (s != LITRYN_OK)
    {
        litryn_native_edit_destroy(v);
        return s;
    }
    size_t maximum = 0;
    for (size_t i = 0; !identity && i < d->count; ++i)
    {
        const litryn_native_edit_cell *c = &d->cells[v->range_order[i]];
        if (!i || c->navigation_group != d->cells[v->range_order[i - 1]].navigation_group)
        {
            maximum = 0;
        }
        if (c->start + c->length > maximum)
        {
            maximum = c->start + c->length;
        }
        v->range_order[d->count + i] = maximum;
    }
    size_t at = 0;
    for (size_t t = 0; t <= d->targets; ++t)
    {
        v->targets[t] = at;
        /* The last cell that is no broken formula's continuation (litryn_native_edit_cell). */
        size_t own = SIZE_MAX;
        while (at < d->count && d->cells[order_at(v, at)].target == t)
        {
            const litryn_native_edit_cell *c = &d->cells[order_at(v, at)];
            if (c->continuation)
            {
                /* It stands for its formula's own cell, which follows it when captured (a page
                 * or a capture may hold its earlier pieces alone); it is in no order of its own. */
                ++at;
                continue;
            }
            if (own != SIZE_MAX)
            {
                const litryn_native_edit_cell *p = &d->cells[own];
                if ((c->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                     c->kind != LITRYN_NATIVE_EDIT_SOURCE_BREAK &&
                     c->kind != LITRYN_NATIVE_EDIT_HARDLINE) ||
                    (p->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                     p->kind != LITRYN_NATIVE_EDIT_SOURCE_BREAK &&
                     p->kind != LITRYN_NATIVE_EDIT_HARDLINE) ||
                    c->start < p->start + p->length || c->navigation_group != p->navigation_group)
                {
                    litryn_native_edit_destroy(v);
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            own = order_at(v, at);
            ++at;
        }
    }
    s = l.without_points ? LITRYN_OK : build_points(v, d);
    if (s == LITRYN_OK && !l.without_movement)
    {
        s = build_movement(v, d);
    }
    if (s != LITRYN_OK)
    {
        litryn_native_edit_destroy(v);
        return s;
    }
    return finish(v, d, adopt, segments, segment_count, out);
}

/* The segments' bends as one array, a bend per cell (NULL when no segment has any), for the
 * builders reading cells flat (prepare, assemble_flat). */
static litryn_result gather_bends(litryn_allocator a, const litryn_native_edit_segment *segments,
                                  size_t count, size_t cells, litryn_native_edit_bend **out)
{
    *out = NULL;
    bool any = false;
    for (size_t k = 0; k < count; ++k)
    {
        any |= segments[k].bends != NULL;
    }
    if (!any || !cells)
    {
        return LITRYN_OK;
    }
    if (cells > SIZE_MAX / sizeof(litryn_native_edit_bend))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_native_edit_bend *b = NULL;
    TRY(litryn_allocate(a, cells * sizeof(*b), _Alignof(litryn_native_edit_bend), (void **)&b));
    size_t at = 0;
    for (size_t k = 0; k < count; ++k)
    {
        for (size_t i = 0; i < segments[k].count && at < cells; ++i)
        {
            b[at++] = segments[k].bends ? segments[k].bends[i] : (litryn_native_edit_bend){0};
        }
    }
    *out = b;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_prepare(litryn_native_edit *v, bool points, bool movement)
{
    REQUIRE(v && !v->released);
    points = points && !v->tree;
    movement = movement && !v->movement;
    if (!points && !movement)
    {
        return LITRYN_OK;
    }
    /* The builders read cells as construction did: the chunks' cells, made global, in order. */
    const size_t count = v->data.count;
    litryn_native_edit_cell *cells = NULL;
    if (count)
    {
        TRY(litryn_allocate(v->allocator, count * sizeof(*cells), _Alignof(litryn_native_edit_cell),
                            (void **)&cells));
    }
    size_t at = 0;
    for (size_t k = 0; k < v->data.segment_count; ++k)
    {
        const litryn_native_edit_segment *g = &v->segments[k];
        for (size_t i = 0; i < g->count && at < count; ++i)
        {
            cells[at++] = litryn_native_edit_segment_cell(g, i);
        }
    }
    litryn_result s = at == count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    litryn_native_edit_bend *bends = NULL;
    if (s == LITRYN_OK)
    {
        s = gather_bends(v->allocator, v->segments, v->data.segment_count, count, &bends);
    }
    const litryn_native_edit_descriptors d = {.identity = v->data.identity,
                                              .targets = v->data.targets,
                                              .pages = v->data.pages,
                                              .lines = v->data.lines,
                                              .clusters = v->data.clusters,
                                              .cells = cells,
                                              .count = count,
                                              .page_boxes = v->data.page_boxes,
                                              .framed = v->data.framed,
                                              .bends = bends,
                                              .page_lines = v->data.framed ? v->page_lines : NULL};
    if (s == LITRYN_OK && points)
    {
        s = build_points(v, &d);
        if (s != LITRYN_OK)
        {
            points_free(v);
        }
    }
    if (s == LITRYN_OK && movement)
    {
        const size_t storage = v->storage;
        s = build_movement(v, &d);
        if (s != LITRYN_OK)
        {
            movement_free(v);
            v->storage = storage;
        }
    }
    if (bends)
    {
        litryn_deallocate(v->allocator, bends, count * sizeof(*bends),
                          _Alignof(litryn_native_edit_bend));
    }
    litryn_deallocate(v->allocator, cells, count * sizeof(*cells),
                      _Alignof(litryn_native_edit_cell));
    return s;
}

litryn_result litryn_native_edit_create(litryn_allocator a, const litryn_native_edit_descriptors *d,
                                        litryn_native_edit_limits l, litryn_native_edit **out)
{
    return create_with(a, d, NULL, NULL, 0, false, NULL, l, out);
}

litryn_result litryn_native_edit_adopt(litryn_allocator a, const litryn_native_edit_descriptors *d,
                                       size_t cell_capacity, litryn_native_edit_limits l,
                                       litryn_native_edit **out)
{
    REQUIRE(d && cell_capacity >= d->count && (!cell_capacity || d->cells));
    return create_with(a, d, &cell_capacity, NULL, 0, false, NULL, l, out);
}

/* Whether cell a, numbered before cell b, comes before it in the target order and in the range
 * order, with ends increasing in a group: less and range_less with a's number the smaller. */
static bool pair_in_order(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    /* A broken formula's continuations and its own cell, at one start, are put in order by
     * sorting (less): read the general way. */
    if (a->target == b->target && a->start == b->start && (a->continuation || b->continuation))
    {
        return false;
    }
    const bool by_target =
        a->target == b->target && a->start == b->start && (a->length == 0) != (b->length == 0)
            ? a->length == 0
            : a->target < b->target || (a->target == b->target && a->start <= b->start);
    bool by_range = true;
    if (a->navigation_group != b->navigation_group)
    {
        by_range = a->navigation_group < b->navigation_group;
    }
    else if (a->start != b->start)
    {
        by_range = a->start < b->start;
    }
    else if ((a->length == 0) != (b->length == 0))
    {
        by_range = a->length == 0;
    }
    else if (a->line != b->line)
    {
        by_range = a->line < b->line;
    }
    return by_target && by_range &&
           (a->navigation_group != b->navigation_group ||
            b->start + b->length >= a->start + a->length);
}

/* Consecutive cells of one target in the target order: what create_with requires of them. */
static bool pair_in_target(const litryn_native_edit_cell *p, const litryn_native_edit_cell *c)
{
    const bool pk = p->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                    p->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK ||
                    p->kind == LITRYN_NATIVE_EDIT_HARDLINE;
    const bool ck = c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                    c->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK ||
                    c->kind == LITRYN_NATIVE_EDIT_HARDLINE;
    return pk && ck && c->start >= p->start + p->length &&
           c->navigation_group == p->navigation_group;
}

/* Every segment's cells read into one array, for assembly the general way. */
static litryn_result assemble_flat(litryn_allocator a, const litryn_native_edit_descriptors *d,
                                   const litryn_native_edit_segment *segments, size_t count,
                                   const litryn_native_edit_pages_from *f,
                                   litryn_native_edit_limits l, litryn_native_edit **out)
{
    litryn_native_edit_cell *cells = NULL;
    if (d->count > SIZE_MAX / sizeof(*cells))
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(a, (d->count ? d->count : 1) * sizeof(*cells),
                        _Alignof(litryn_native_edit_cell), (void **)&cells));
    size_t at = 0;
    for (size_t k = 0; k < count && at <= d->count; ++k)
    {
        for (size_t i = 0; i < segments[k].count && at < d->count; ++i)
        {
            cells[at++] = litryn_native_edit_segment_cell(&segments[k], i);
        }
    }
    litryn_result s = LITRYN_ERROR_INVALID_ARGUMENT;
    litryn_native_edit_bend *bends = NULL;
    if (at == d->count)
    {
        s = gather_bends(a, segments, count, d->count, &bends);
    }
    if (s == LITRYN_OK)
    {
        litryn_native_edit_descriptors flat = *d;
        flat.cells = cells;
        flat.bends = bends;
        s = create_with(a, &flat, NULL, segments, count, true, f, l, out);
    }
    if (bends)
    {
        litryn_deallocate(a, bends, d->count * sizeof(*bends), _Alignof(litryn_native_edit_bend));
    }
    litryn_deallocate(a, cells, (d->count ? d->count : 1) * sizeof(*cells),
                      _Alignof(litryn_native_edit_cell));
    return s;
}

/* A page interleaves its body with running text. Their segments may already be in both
 * orders internally, with the body's next segment continuing the last one's target.
 * Sort the segments by first target, keeping paint order on a tie. */
static bool segment_before(const void *context, const void *x, const void *y)
{
    const litryn_native_edit_segment *segments = context;
    const size_t a = *(const size_t *)x;
    const size_t b = *(const size_t *)y;
    const size_t first = segments[a].target + segments[a].cells->target;
    const size_t second = segments[b].target + segments[b].cells->target;
    return first < second || (first == second && a < b);
}

/* Check the new seams. Only disjoint targets AND groups can pass one another:
 * ties still use the original cell numbers, each target's first cell is still
 * its first in paint order, and ends are still increasing within each group. */
/* Each target's first cell in segment g, where no earlier segment gave one: its run's first, or
 * the segment's first for the run holding it. */
static void segment_targets(litryn_native_edit *v, const litryn_native_edit_segment *g)
{
    const litryn_native_edit_chunk *ch = g->chunk;
    const litryn_native_edit_extent e = g->extent;
    if (e.ordered)
    {
        const target_run *runs = chunk_runs(ch);
        const size_t offset = (size_t)(g->cells - chunk_cells(ch));
        for (size_t r = e.first_run; r < e.first_run + e.runs && r < ch->target_runs; ++r)
        {
            const size_t t = g->target + runs[r].target;
            if (v->targets[t] == SIZE_MAX)
            {
                v->targets[t] =
                    g->first_cell + (runs[r].first > offset ? runs[r].first - offset : 0);
            }
        }
        return;
    }
    for (size_t i = 0; i < g->count; ++i)
    {
        const size_t t = g->target + g->cells[i].target;
        if (v->targets[t] == SIZE_MAX)
        {
            v->targets[t] = g->first_cell + i;
        }
    }
}

static litryn_result segment_order(litryn_native_edit *v,
                                   const litryn_native_edit_segment *segments, const size_t *order,
                                   size_t count, bool *ordered)
{
    litryn_native_edit_cell last = {0};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_segment *s = &segments[order[i]];
        const litryn_native_edit_cell first = litryn_native_edit_segment_cell(s, 0);
        if (i && (!pair_in_order(&last, &first) ||
                  (order[i - 1] > order[i] && (last.target == first.target ||
                                               last.navigation_group == first.navigation_group)) ||
                  (last.target == first.target && !pair_in_target(&last, &first))))
        {
            *ordered = false;
            return LITRYN_OK;
        }
        last = litryn_native_edit_segment_cell(s, s->count - 1);
    }
    REQUIRE(v->data.count);
    TRY(allocate(v, v->data.count, sizeof(ordinal), _Alignof(ordinal), (void **)&v->order));
    size_t at = 0;
    size_t assigned = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_segment *s = &segments[order[i]];
        const size_t first = s->target + s->cells[0].target;
        const size_t end = s->target + s->cells[s->count - 1].target + 1;
        /* Move each first position once. A target shared across a seam was
         * assigned by the first segment holding it. */
        for (size_t t = first > assigned ? first : assigned; t < end; ++t)
        {
            if (v->targets[t] != SIZE_MAX)
            {
                v->targets[t] = at + (v->targets[t] - s->first_cell);
            }
        }
        assigned = end;
        for (size_t k = 0; k < s->count; ++k)
        {
            v->order[at++] = (ordinal)(s->first_cell + k);
        }
    }
    return LITRYN_OK;
}

static litryn_result arrange_segments(litryn_native_edit *v,
                                      const litryn_native_edit_segment *segments, size_t count,
                                      bool *ordered)
{
    size_t *order = NULL;
    if (count > SIZE_MAX / sizeof(*order))
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(v->allocator, count * sizeof(*order), _Alignof(size_t), (void **)&order));
    for (size_t i = 0; i < count; ++i)
    {
        order[i] = i;
    }
    litryn_result r = run_sort(v->allocator, order, count, sizeof(*order), _Alignof(size_t),
                               segment_before, segments);
    if (r == LITRYN_OK)
    {
        r = segment_order(v, segments, order, count, ordered);
    }
    litryn_deallocate(v->allocator, order, count * sizeof(*order), _Alignof(size_t));
    return r;
}

litryn_result
litryn_native_edit_assemble_pages(litryn_allocator a, const litryn_native_edit_descriptors *d,
                                  const litryn_native_edit_segment *segments,
                                  const litryn_native_edit *const *sources, const size_t *from,
                                  size_t segment_count, const litryn_native_edit_pages_from *f,
                                  litryn_native_edit_limits l, litryn_native_edit **out)
{
    REQUIRE(d && out && litryn_allocator_is_valid(a) && (segments || !segment_count) &&
            (from || !segment_count) && (sources || !segment_count) &&
            (!d->pages || d->page_boxes) &&
            (d->framed ? (!d->lines || !d->line_boxes != !d->page_lines)
                       : !d->line_boxes && !d->page_lines) &&
            d->identity.frame && d->identity.resources && d->identity.evaluation &&
            d->identity.source && d->identity.revision && l.without_movement && l.without_points &&
            l.targets && l.stops && l.records && l.blank_cells && l.gap_cells &&
            l.singleton_stops && l.storage_bytes && l.visits && l.regions && l.construction_visits);
    size_t construction = 0;
    TRY(check_descriptors(d, &l, false, &construction));
    litryn_native_edit *v = NULL;
    TRY(litryn_allocate(a, sizeof(*v), _Alignof(litryn_native_edit), (void **)&v));
    *v = (litryn_native_edit){.allocator = a,
                              .limits = l,
                              .data = {.identity = d->identity,
                                       .targets = d->targets,
                                       .pages = d->pages,
                                       .lines = d->lines,
                                       .clusters = d->clusters,
                                       .count = d->count,
                                       .framed = d->framed},
                              .storage = sizeof(*v),
                              .leaves = 1,
                              .construction = construction,
                              .segments_proved = true};
    /* The point tree's size, as create sizes it, for litryn_native_edit_prepare. */
    while (v->leaves < (d->count + LEAF_CELLS - 1) / LEAF_CELLS)
    {
        if (v->leaves > SIZE_MAX / 4)
        {
            litryn_native_edit_destroy(v);
            return LITRYN_ERROR_LIMIT;
        }
        v->leaves *= 2;
    }
    litryn_result s = make_pages(v, d, f);
    litryn_native_edit_cell *fresh = NULL; /* A new segment's cells, read to be checked. */
    size_t fresh_capacity = 0;
    check_state k = {.last_cluster = SIZE_MAX};
    litryn_native_edit_cell last = {0};
    bool ordered = true;
    bool interleaved = false;
    size_t at = 0;
    for (size_t g = 0; s == LITRYN_OK && ordered && g < segment_count; ++g)
    {
        const litryn_native_edit_segment *seg = &segments[g];
        const litryn_native_edit_chunk *ch = seg->chunk;
        if (!ch || !seg->count || seg->first_cell != at || seg->count > d->count - at ||
            seg->cells < chunk_cells(ch) || seg->count > ch->count ||
            (size_t)(seg->cells - chunk_cells(ch)) > ch->count - seg->count ||
            seg->page >= d->pages || (g && seg->page < segments[g - 1].page))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const litryn_native_edit_cell first = litryn_native_edit_segment_cell(seg, 0);
        const litryn_native_edit *previous = sources[g];
        if (from[g] != SIZE_MAX && previous)
        {
            /* Checked when its index was made, on the same page box and line boxes: this
             * segment is that one or a range of it (its cells within the old segment's). */
            const litryn_native_edit_segment *old =
                from[g] < previous->data.segment_count ? &previous->segments[from[g]] : NULL;
            const litryn_native_edit_extent e = seg->extent;
            /* Each sum is a number a cell holds; the smallest and largest are checked. */
            const size_t line = seg->line + e.min_line;
            const size_t lines = e.max_line - e.min_line;
            const size_t was_line = old ? old->line + e.min_line : 0;
            const litryn_i64 dx = old ? seg->x - old->x : 0;
            const litryn_i64 dy = old ? seg->y - old->y : 0;
            bool same =
                old && old->chunk == ch && seg->cells >= old->cells && seg->count <= old->count &&
                (size_t)(seg->cells - old->cells) <= old->count - seg->count &&
                litryn_page_box_equal(previous->data.page_boxes[old->page],
                                      d->page_boxes[seg->page]) &&
                previous->data.framed == d->framed && e.min_line <= e.max_line &&
                e.min_target <= e.max_target && e.min_group <= e.max_group &&
                seg->target + e.min_target < d->targets &&
                e.max_target - e.min_target < d->targets - (seg->target + e.min_target) &&
                line < d->lines && lines < d->lines - line &&
                (!e.has_clusters || (seg->cluster + e.first_cluster < d->clusters &&
                                     e.last_cluster - e.first_cluster <
                                         d->clusters - (seg->cluster + e.first_cluster))) &&
                seg->navigation_group + e.min_group < ORDINAL_MAX &&
                e.max_group - e.min_group < ORDINAL_MAX - (seg->navigation_group + e.min_group) &&
                !d->page_boxes[seg->page].blank && e.ordered &&
                (!e.blanks && !e.gaps && !e.bent ? true : !dx && !dy);
            /* What check_cell requires of a line box is that it hold its standing cells' height
             * (a blank, gap or bent cell reads more of it: those segments stay in place): a box
             * moved with the cells does, as does one that holds every cell of the segment. A page
             * that took its chunk from the old segment's page holds its boxes, its segments placed
             * alike (make_pages). */
            const bool taken =
                same && d->framed && previous->page_lines && v->page_lines[seg->page].chunk &&
                v->page_lines[seg->page].chunk == previous->page_lines[old->page].chunk;
            size_t hint = old ? old->page : 0;
            size_t now = seg->page;
            for (size_t r = 0; same && d->framed && !taken && r <= lines; ++r)
            {
                same = was_line + r < previous->data.lines && previous->data.framed;
                const litryn_line_box x =
                    same ? box_at(previous, was_line + r, &hint) : (litryn_line_box){0};
                const litryn_line_box y = desc_box(d, line + r, &now, &v->data.box_walks);
                const bool moved = x.left + dx == y.left && x.top + dy == y.top &&
                                   x.right + dx == y.right && x.bottom + dy == y.bottom;
                const bool holds =
                    !e.blanks && !e.gaps && !e.bent &&
                    (!e.has_box || (y.top <= e.top + seg->y && e.bottom + seg->y <= y.bottom));
                same = same && (moved || holds) && x.page == old->page && y.page == seg->page;
            }
            if (!same)
            {
                ordered = false; /* Read and checked the general way. */
                break;
            }
            if (k.blanks > l.blank_cells - e.blanks || k.gaps > l.gap_cells - e.gaps ||
                k.blanks + e.blanks + k.gaps + e.gaps > l.singleton_stops)
            {
                s = LITRYN_ERROR_LIMIT;
                break;
            }
            k.blanks += e.blanks;
            k.gaps += e.gaps;
            k.words += e.words;
            if (e.has_clusters)
            {
                if (k.last_cluster != SIZE_MAX && seg->cluster + e.first_cluster <= k.last_cluster)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                k.last_cluster = seg->cluster + e.last_cluster;
            }
            if (at)
            {
                /* The seam: what check_cell requires of a cell after the one before it. */
                if (first.page < last.page || first.line < last.line ||
                    (first.line == last.line && (first.page != last.page || first.top != last.top ||
                                                 first.bottom != last.bottom)))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
            }
        }
        else
        {
            if (seg->count > fresh_capacity)
            {
                litryn_deallocate(a, fresh, fresh_capacity * sizeof(*fresh),
                                  _Alignof(litryn_native_edit_cell));
                fresh = NULL;
                fresh_capacity = 0;
                s = seg->count > SIZE_MAX / sizeof(*fresh)
                        ? LITRYN_ERROR_LIMIT
                        : litryn_allocate(a, seg->count * sizeof(*fresh),
                                          _Alignof(litryn_native_edit_cell), (void **)&fresh);
                if (s != LITRYN_OK)
                {
                    break;
                }
                fresh_capacity = seg->count;
            }
            for (size_t i = 0; i < seg->count; ++i)
            {
                fresh[i] = litryn_native_edit_segment_cell(seg, i);
            }
            for (size_t i = 0; s == LITRYN_OK && i < seg->count; ++i)
            {
                if (fresh[i].page != seg->page || fresh[i].navigation_group >= ORDINAL_MAX)
                {
                    s = fresh[i].page != seg->page ? LITRYN_ERROR_INVALID_ARGUMENT
                                                   : LITRYN_ERROR_LIMIT;
                    break;
                }
                ++v->data.checked_cells;
                s = check_cell(d, &l, &fresh[i], i + 1 < seg->count ? &fresh[i + 1] : NULL,
                               i    ? &fresh[i - 1]
                               : at ? &last
                                    : NULL,
                               &k);
                if (s == LITRYN_OK && i && !pair_in_order(&fresh[i - 1], &fresh[i]))
                {
                    ordered = false;
                }
                /* In order, consecutive cells are consecutive in the target order. */
                if (s == LITRYN_OK && ordered && i && fresh[i].target == fresh[i - 1].target &&
                    !pair_in_target(&fresh[i - 1], &fresh[i]))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
        if (s == LITRYN_OK && at)
        {
            /* Across the seam, both orders and a target's consecutive cells. */
            if (!pair_in_order(&last, &first))
            {
                interleaved = true;
            }
            else if (ordered && first.target == last.target && !pair_in_target(&last, &first))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        last = litryn_native_edit_segment_cell(seg, seg->count - 1);
        at += seg->count;
    }
    litryn_deallocate(a, fresh, fresh_capacity * sizeof(*fresh), _Alignof(litryn_native_edit_cell));
    if (s == LITRYN_OK && ordered && at != d->count)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* In order, a target's first cell is found in the segments (target_first); in one
     * permutation of them, kept in a table. */
    if (s == LITRYN_OK && ordered && interleaved)
    {
        s = allocate(v, d->targets + 1, sizeof(size_t), _Alignof(size_t), (void **)&v->targets);
        for (size_t t = 0; s == LITRYN_OK && t <= d->targets; ++t)
        {
            v->targets[t] = SIZE_MAX;
        }
        for (size_t g = 0; s == LITRYN_OK && g < segment_count; ++g)
        {
            segment_targets(v, &segments[g]);
        }
    }
    if (s == LITRYN_OK && ordered && interleaved)
    {
        s = arrange_segments(v, segments, segment_count, &ordered);
    }
    if (s != LITRYN_OK || !ordered)
    {
        litryn_native_edit_destroy(v);
        return s != LITRYN_OK ? s : assemble_flat(a, d, segments, segment_count, f, l, out);
    }
    /* The word edges the cells hold, the word index's size once built, charged as create
     * charges them. */
    if (k.words)
    {
        if (d->targets + 1 > l.construction_visits - v->construction ||
            k.words > (l.construction_visits - v->construction - d->targets - 1) / 6)
        {
            litryn_native_edit_destroy(v);
            return LITRYN_ERROR_LIMIT;
        }
        v->construction += d->targets + 1 + 6 * k.words;
    }
    v->word_cells = k.words;
    v->data.blanks = k.blanks;
    v->data.gaps = k.gaps;
    v->data.box_walks += k.box_walks;
    /* A target with no cell starts where the next target with one does. */
    if (v->targets)
    {
        v->targets[d->targets] = d->count;
        for (size_t t = d->targets; t-- > 0;)
        {
            if (v->targets[t] == SIZE_MAX)
            {
                v->targets[t] = v->targets[t + 1];
            }
        }
    }
    s = install(v, NULL, NULL, d->count, segments, segment_count);
    if (s != LITRYN_OK)
    {
        litryn_native_edit_destroy(v);
        return s;
    }
    *out = v;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_assemble(
    litryn_allocator a, const litryn_native_edit_descriptors *d, size_t cell_capacity,
    const litryn_native_edit_segment *segments, size_t segment_count, bool proved,
    const litryn_native_edit_pages_from *f, litryn_native_edit_limits l, litryn_native_edit **out)
{
    REQUIRE(d && cell_capacity >= d->count && (!cell_capacity || d->cells) &&
            (segments || !segment_count));
    static const litryn_native_edit_segment none = {0};
    return create_with(a, d, &cell_capacity, segments ? segments : &none, segment_count, proved, f,
                       l, out);
}

size_t litryn_native_edit_storage(const litryn_native_edit *v)
{
    return v ? v->storage : 0;
}

size_t litryn_native_edit_construction(const litryn_native_edit *v)
{
    return v ? v->construction : 0;
}

litryn_result litryn_native_edit_get(const litryn_native_edit *v, litryn_native_edit_view *out)
{
    REQUIRE(v && out);
    *out = v->data;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_line_box(const litryn_native_edit *v, size_t line, size_t *page,
                                          litryn_line_box *out)
{
    REQUIRE(v && page && out && v->data.framed && line < v->data.lines);
    *out = box_at(v, line, page);
    return LITRYN_OK;
}

litryn_result litryn_native_edit_read_cell(const litryn_native_edit *v, size_t i,
                                           litryn_native_edit_cell *out)
{
    REQUIRE(v && out && i < v->data.count);
    *out = cell_at(v, i);
    return LITRYN_OK;
}

litryn_result litryn_native_edit_segment_get(const litryn_native_edit *v, size_t k,
                                             litryn_native_edit_segment *out)
{
    REQUIRE(v && out && k < v->data.segment_count);
    *out = v->segments[k];
    return LITRYN_OK;
}

void litryn_native_edit_page_cells(const litryn_native_edit *v, size_t page, size_t *first,
                                   size_t *count, size_t *visited)
{
    const size_t n = v ? v->data.segment_count : 0;
    size_t lo = 0, hi = n, read = 0;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        ++read;
        if (v->segments[mid].page < page)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    *first = lo < n ? v->segments[lo].first_cell : 0;
    *count = 0;
    for (size_t k = lo; k < n && v->segments[k].page == page; ++k)
    {
        ++read;
        *count += v->segments[k].count;
    }
    if (visited)
    {
        *visited += read;
    }
}

litryn_result litryn_native_edit_reader_seek(litryn_native_edit_reader *r, size_t i)
{
    REQUIRE(r && r->index);
    const litryn_native_edit *v = r->index;
    if (!r->bound)
    {
        r->segments = v->segments;
        r->segment_count = v->data.segment_count;
        r->count = v->data.count;
        r->bound = true;
    }
    REQUIRE(i < r->count);
    /* Reading in order crosses into the next segment; anything else searches. */
    const size_t next = r->current ? (size_t)(r->current - r->segments) + 1 : 0;
    if (next < r->segment_count && i >= r->segments[next].first_cell &&
        i - r->segments[next].first_cell < r->segments[next].count)
    {
        r->current = &r->segments[next];
        return LITRYN_OK;
    }
    r->current = segment_of(v, i);
    return LITRYN_OK;
}

litryn_result litryn_native_edit_stop_get(const litryn_native_edit *v,
                                          litryn_inspection_identity id, size_t stop,
                                          litryn_native_edit_stop *out)
{
    REQUIRE(v && out && identity(v->data.identity, id) && stop / 2 < v->data.count);
    const litryn_native_edit_cell c_cell = cell_at(v, stop / 2);
    const litryn_native_edit_cell *c = &c_cell;
    REQUIRE(litryn_native_edit_has_stop(c, stop % 2 != 0));
    bool right = (stop % 2) != 0,
         after = c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && right != c->rtl;
    *out = (litryn_native_edit_stop){.target = c->target,
                                     .page = c->page,
                                     .line = c->line,
                                     .cluster = c->cluster,
                                     .logical = c->start + (after ? c->length : 0),
                                     .id = stop,
                                     .x = right ? c->right : c->left,
                                     .top = c->top,
                                     .bottom = c->bottom,
                                     .after = after};
    return LITRYN_OK;
}

/* The bend of cell i, which is bent. */
static const litryn_native_edit_bend *bend_at(const litryn_native_edit *v, size_t i)
{
    const litryn_native_edit_segment *g = segment_of(v, i);
    return g->bends ? &g->bends[i - g->first_cell] : NULL;
}

litryn_result litryn_native_edit_bend_get(const litryn_native_edit *v, size_t cell,
                                          litryn_native_edit_bend *out)
{
    REQUIRE(v && out && cell < v->data.count);
    const litryn_native_edit_cell c = cell_at(v, cell);
    const litryn_native_edit_bend *e = c.bent ? bend_at(v, cell) : NULL;
    REQUIRE(e);
    *out = *e;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_stop_ends(const litryn_native_edit *v,
                                           litryn_inspection_identity id, size_t stop,
                                           litryn_i64 out[4])
{
    litryn_native_edit_stop t;
    TRY(litryn_native_edit_stop_get(v, id, stop, &t));
    REQUIRE(out);
    const litryn_native_edit_cell c = cell_at(v, stop / 2);
    if (!c.bent)
    {
        out[0] = out[2] = t.x;
        out[1] = t.top;
        out[3] = t.bottom;
        return LITRYN_OK;
    }
    const litryn_native_edit_bend *e = bend_at(v, stop / 2);
    REQUIRE(e);
    int64_t a[2];
    int64_t b[2];
    TRY(litryn_turn_point(e->axes, e->place, e->anchor, t.x, t.top, a));
    TRY(litryn_turn_point(e->axes, e->place, e->anchor, t.x, t.bottom, b));
    out[0] = a[0];
    out[1] = a[1];
    out[2] = b[0];
    out[3] = b[1];
    return LITRYN_OK;
}

litryn_result litryn_native_edit_cell_corners(const litryn_native_edit *v, size_t cell,
                                              litryn_i64 out[8])
{
    REQUIRE(v && out && cell < v->data.count);
    const litryn_native_edit_cell c = cell_at(v, cell);
    const litryn_i64 xs[4] = {c.left, c.right, c.right, c.left};
    const litryn_i64 ys[4] = {c.top, c.top, c.bottom, c.bottom};
    const litryn_native_edit_bend *e = c.bent ? bend_at(v, cell) : NULL;
    REQUIRE(!c.bent || e);
    for (size_t k = 0; k < 4; ++k)
    {
        int64_t at[2] = {xs[k], ys[k]};
        if (e)
        {
            TRY(litryn_turn_point(e->axes, e->place, e->anchor, xs[k], ys[k], at));
        }
        out[2 * k] = at[0];
        out[2 * k + 1] = at[1];
    }
    return LITRYN_OK;
}

/* The sign of x1 y2 - y1 x2, exactly (each magnitude below 2^63). */
static int cross_sign(int64_t x1, int64_t y1, int64_t x2, int64_t y2)
{
    /* Each product as sign and a 128-bit magnitude (high, low), compared. */
    uint64_t h[2];
    uint64_t l[2];
    int sg[2];
    const int64_t f[2][2] = {{x1, y2}, {y1, x2}};
    for (size_t k = 0; k < 2; ++k)
    {
        const uint64_t a = f[k][0] < 0 ? 0 - (uint64_t)f[k][0] : (uint64_t)f[k][0];
        const uint64_t b = f[k][1] < 0 ? 0 - (uint64_t)f[k][1] : (uint64_t)f[k][1];
        const uint64_t a0 = a & 0xFFFFFFFFu;
        const uint64_t a1 = a >> 32;
        const uint64_t b0 = b & 0xFFFFFFFFu;
        const uint64_t b1 = b >> 32;
        const uint64_t p00 = a0 * b0;
        const uint64_t p01 = a0 * b1;
        const uint64_t p10 = a1 * b0;
        const uint64_t p11 = a1 * b1;
        const uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
        l[k] = (p00 & 0xFFFFFFFFu) | (mid << 32);
        h[k] = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
        sg[k] = (!a || !b) ? 0 : ((f[k][0] < 0) != (f[k][1] < 0) ? -1 : 1);
    }
    /* Signed comparison of p0 = sg0 m0 against p1 = sg1 m1. */
    const int order = h[0] != h[1]   ? (h[0] > h[1] ? 1 : -1)
                      : l[0] != l[1] ? (l[0] > l[1] ? 1 : -1)
                                     : 0;
    if (sg[0] != sg[1])
    {
        return sg[0] > sg[1] ? 1 : -1;
    }
    return sg[0] * order;
}

/* Where (x, y) falls in a bent cell (c with bend e): -1 outside its turned quadrilateral, else 0
 * nearer its left edge, 1 nearer its right and 2 midway (its sides compared through the turned
 * inline axis, exactly). Corners and edges are inside. */
static litryn_result bent_side(const litryn_native_edit_cell *c, const litryn_native_edit_bend *e,
                               int64_t x, int64_t y, int *out)
{
    int64_t q[4][2];
    const int64_t xs[4] = {c->left, c->right, c->right, c->left};
    const int64_t ys[4] = {c->top, c->top, c->bottom, c->bottom};
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(litryn_turn_point(e->axes, e->place, e->anchor, xs[k], ys[k], q[k]));
    }
    /* Differences of page points (each within the representation's range by a margin). */
    int positive = 0;
    int negative = 0;
    for (size_t k = 0; k < 4; ++k)
    {
        const int64_t *p = q[k];
        const int64_t *n = q[(k + 1) % 4];
        const int side = cross_sign(n[0] - p[0], n[1] - p[1], x - p[0], y - p[1]);
        positive += side > 0;
        negative += side < 0;
    }
    if ((positive && negative) || (!positive && !negative))
    {
        *out = -1; /* Outside, or a quadrilateral of no area. */
        return LITRYN_OK;
    }
    /* Distance to the left edge (q0 to q3) against the right (q1 to q2), along the same block
     * axis: |cross(v, p - q0)| against |cross(v, p - q1)|, with v = q3 - q0. */
    const int64_t vx = q[3][0] - q[0][0];
    const int64_t vy = q[3][1] - q[0][1];
    const int64_t lx = x - q[0][0];
    const int64_t ly = y - q[0][1];
    const int64_t rx = x - q[1][0];
    const int64_t ry = y - q[1][1];
    /* Inside, the two crosses have opposite signs or one is zero; their sum's sign tells which is
     * larger in magnitude: cross(v, l) + cross(v, r) = cross(v, l + r). */
    const int left = cross_sign(vx, vy, lx, ly);
    const int sum = cross_sign(vx, vy, lx + rx, ly + ry);
    /* sign(sum) == sign(left): the left distance is larger (nearer the right edge). */
    *out = !sum ? 2 : left && sum == left ? 1 : 0;
    return LITRYN_OK;
}

static size_t successor(size_t n)
{
    while (n > 1 && (n & 1))
    {
        n /= 2;
    }
    return n == 1 ? 0 : n + 1;
}

/* The continuation holding a broken formula's start stop (litryn_native_edit_cell.opening), among
 * the cells after its own one at position `at` in the target order (they follow it there): *out
 * SIZE_MAX when it is not held. */
static litryn_result opening_after(const litryn_native_edit *v, size_t at, size_t *out,
                                   size_t *visits)
{
    const litryn_native_edit_cell own = cell_at(v, order_at(v, at));
    *out = SIZE_MAX;
    const size_t end = target_first(v, own.target + 1);
    for (size_t i = at + 1; i < end; ++i)
    {
        if (*visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++*visits;
        const litryn_native_edit_cell m = cell_at(v, order_at(v, i));
        if (m.start != own.start || !m.continuation)
        {
            break;
        }
        if (m.opening)
        {
            *out = order_at(v, i);
            break;
        }
    }
    return LITRYN_OK;
}

/* The far piece of the grapheme cell i holds (litryn_native_edit_cell.joined_after): from piece to
 * piece, beside each other in the cells' order, its last (`after`) or its first. */
static litryn_result grapheme_end(const litryn_native_edit *v, size_t i, bool after, size_t *out,
                                  size_t *visits)
{
    litryn_native_edit_cell c = cell_at(v, i);
    while (after ? c.joined_after : c.joined_before)
    {
        size_t found = SIZE_MAX;
        for (int d = -1; d <= 1; d += 2)
        {
            if (*visits == v->limits.visits)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++*visits;
            if ((d < 0 && !i) || (d > 0 && i + 1 >= v->data.count))
            {
                continue;
            }
            const litryn_native_edit_cell n = cell_at(v, d < 0 ? i - 1 : i + 1);
            if (after ? joined_pair(&c, &n) : joined_pair(&n, &c))
            {
                found = d < 0 ? i - 1 : i + 1;
                c = n;
                break;
            }
        }
        REQUIRE(found != SIZE_MAX); /* The index's cells were checked to pair. */
        i = found;
    }
    *out = i;
    return LITRYN_OK;
}

/* The cell a broken formula's continuation stands for: its own, the first of its target in target
 * order at its start (litryn_native_edit_cell.continuation); *out SIZE_MAX when none is held.
 * *opening receives the cell holding its start stop: its own when it is no `continued` one, else
 * its opening continuation (SIZE_MAX when not held). */
static litryn_result continued_cell(const litryn_native_edit *v, const litryn_native_edit_cell *c,
                                    size_t *out, size_t *opening, size_t *visits)
{
    size_t first = target_first(v, c->target);
    size_t end = target_first(v, c->target + 1);
    while (first < end)
    {
        if (*visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++*visits;
        const size_t mid = first + (end - first) / 2;
        const litryn_native_edit_cell m = cell_at(v, order_at(v, mid));
        if (m.start < c->start)
        {
            first = mid + 1;
        }
        else
        {
            end = mid;
        }
    }
    /* Past any empty cell at its start; SIZE_MAX when its own cell is not held here. */
    *out = SIZE_MAX;
    *opening = SIZE_MAX;
    const size_t past = target_first(v, c->target + 1);
    for (; first < past; ++first)
    {
        if (*visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++*visits;
        const size_t own = order_at(v, first);
        const litryn_native_edit_cell m = cell_at(v, own);
        if (m.start != c->start)
        {
            break;
        }
        if (m.length)
        {
            if (!m.continuation && m.length == c->length && !m.suppressed)
            {
                *out = own;
                *opening = own;
                if (m.continued)
                {
                    TRY(opening_after(v, first, opening, visits));
                }
            }
            break;
        }
    }
    return LITRYN_OK;
}

/* Cell i under point (x, y), its own hit box found to hold it (litryn_native_edit_frame_point):
 * what it adds to h. */
static litryn_result point_cell(const litryn_native_edit *v, litryn_inspection_identity id,
                                size_t target, size_t frame, size_t i, litryn_i64 x, litryn_i64 y,
                                litryn_native_edit_hit *h)
{
    const litryn_native_edit_cell c_cell = cell_at(v, i);
    const litryn_native_edit_cell *c = &c_cell;
    /* A point in a frame's local coordinates says nothing of another frame's cells: their
     * local boxes may coincide with this frame's though the two paint apart. */
    size_t hint = c->page;
    if (frame != SIZE_MAX && v->data.framed && box_at(v, c->line, &hint).frame != frame)
    {
        return LITRYN_OK;
    }
    /* A turned cell holds the points inside it turned, and its nearer edge is read along its
     * turned inline axis (bent_side). */
    int side = -1;
    if (c->bent)
    {
        const litryn_native_edit_bend *e = bend_at(v, i);
        REQUIRE(e);
        TRY(bent_side(c, e, x, y, &side));
        if (side < 0)
        {
            return LITRYN_OK;
        }
    }
    /* The space a soft wrap hangs has no width to point at: the letter before it, or the place
     * past the line's end (litryn_native_edit_past_line_end), answers there. */
    bool hangs;
    TRY(litryn_native_edit_hanging(v, i, &hangs));
    if (hangs)
    {
        return LITRYN_OK;
    }
    if (c->target == target && !c->suppressed &&
        !(c->kind == LITRYN_NATIVE_EDIT_VACANT_GAP && c->left == c->right))
    {
        /* A grapheme across texts (litryn_native_edit_cell.joined_before) is one unit: a
         * point on any piece lands at the nearer edge of the whole, its first piece's start
         * or its last's end; turned, at its piece's one stop. */
        const bool joined = c->joined_before || c->joined_after;
        size_t first_piece = i;
        size_t last_piece = i;
        litryn_i64 unit_left = c->left;
        litryn_i64 unit_right = c->right;
        if (joined && !c->bent)
        {
            TRY(grapheme_end(v, i, false, &first_piece, &h->visits));
            TRY(grapheme_end(v, i, true, &last_piece, &h->visits));
            const litryn_native_edit_cell f = cell_at(v, first_piece);
            const litryn_native_edit_cell l = cell_at(v, last_piece);
            unit_left = c->rtl ? l.left : f.left;
            unit_right = c->rtl ? f.right : l.right;
        }
        litryn_u64 left = c->bent ? (side == 1 ? 1u : 0u) : (litryn_u64)x - (litryn_u64)unit_left;
        litryn_u64 right = c->bent ? (side == 0 ? 1u : 0u) : (litryn_u64)unit_right - (litryn_u64)x;
        if (left == right && c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !(joined && c->bent))
        {
            h->outcome = LITRYN_NATIVE_EDIT_AMBIGUOUS;
        }
        else
        {
            /* A broken formula's pieces on an earlier line land before or after the whole
             * formula, as a point on its own cell would: after at its own cell's end stop,
             * before at its start stop, which its opening continuation holds. */
            const bool after_side = c->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER ? c->singleton_right
                                    : joined && c->bent ? litryn_native_edit_has_stop(c, true)
                                                        : left > right;
            size_t own = i;
            size_t start_holder = i;
            if (c->continuation || c->continued)
            {
                TRY(continued_cell(v, c, &own, &start_holder, &h->visits));
            }
            else if (joined && !c->bent)
            {
                /* The visual right edge is the last piece's end, or right to left the
                 * first's start. */
                own = c->rtl ? first_piece : last_piece;
                start_holder = c->rtl ? last_piece : first_piece;
            }
            const size_t holder = after_side ? own : start_holder;
            if (own == SIZE_MAX || holder == SIZE_MAX)
            {
                return LITRYN_OK; /* Its formula's stop is not held: no place to land. */
            }
            litryn_native_edit_stop stop;
            TRY(litryn_native_edit_stop_get(v, id, 2 * holder + (after_side ? 1u : 0u), &stop));
            if (h->outcome == LITRYN_NATIVE_EDIT_NONE)
            {
                h->outcome = LITRYN_NATIVE_EDIT_CARET;
                h->stop = stop;
            }
            else if (h->outcome == LITRYN_NATIVE_EDIT_CARET && c->bent &&
                     h->stop.line == stop.line && h->stop.logical == stop.logical)
            {
                /* Turned cells overlap inside a bend: two edges of one boundary there are
                 * one place, taken after (its earlier cluster's end). */
                h->stop = h->stop.after ? h->stop : stop;
            }
            else if (h->outcome == LITRYN_NATIVE_EDIT_CARET &&
                     (h->stop.logical != stop.logical || h->stop.after != stop.after ||
                      h->stop.line != stop.line || h->stop.x != stop.x))
            {
                h->outcome = LITRYN_NATIVE_EDIT_AMBIGUOUS;
            }
        }
    }
    if (!c->suppressed && c->target != target &&
        !(c->kind == LITRYN_NATIVE_EDIT_VACANT_GAP && c->left == c->right))
    {
        h->outcome = LITRYN_NATIVE_EDIT_AMBIGUOUS;
    }
    return LITRYN_OK;
}

litryn_result litryn_native_edit_frame_point(const litryn_native_edit *v,
                                             litryn_inspection_identity id, size_t target,
                                             size_t frame, size_t page, litryn_i64 x, litryn_i64 y,
                                             litryn_native_edit_hit *out)
{
    REQUIRE(v && !v->released && v->tree);
    REQUIRE(v && out && identity(id, v->data.identity) && target < v->data.targets &&
            page < v->data.pages);
    litryn_native_edit_hit h = {0};
    size_t n = 1;
    while (n)
    {
        if (h.visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++h.visits;
        if (misses(&v->tree[n], page, x, y))
        {
            n = successor(n);
            continue;
        }
        if (n < v->leaves)
        {
            n *= 2;
            continue;
        }
        for (size_t i = (n - v->leaves) * LEAF_CELLS;
             i < v->data.count && i < (n - v->leaves + 1) * LEAF_CELLS; ++i)
        {
            if (h.visits == v->limits.visits)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++h.visits;
            const litryn_native_edit_cell c = cell_at(v, i);
            size_t hint = c.page;
            const litryn_line_box line =
                v->data.framed ? box_at(v, c.line, &hint) : (litryn_line_box){0};
            box hit;
            TRY(cell_hit(v->data.framed ? &line : NULL, v->data.page_boxes, &c,
                         c.bent ? bend_at(v, i) : NULL, &hit));
            if (!misses(&hit, page, x, y))
            {
                TRY(point_cell(v, id, target, frame, i, x, y, &h));
            }
        }
        n = successor(n);
    }
    if (h.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        h.stop = (litryn_native_edit_stop){0};
    }
    *out = h;
    return LITRYN_OK;
}

/* Whether two stops of one group are the two edges of one position, where neighbouring Texts of a
 * paragraph meet (plain text and a format). A paragraph's end and the next one's start, or two
 * table cells', share their logical offset too, yet each is a caret place of its own. */
static bool one_position(const litryn_native_edit *v, const litryn_native_edit_stop *a,
                         const litryn_native_edit_stop *b)
{
    if (a->logical != b->logical || a->after == b->after)
    {
        return false;
    }
    const litryn_native_edit_cell start = cell_at(v, (a->after ? b : a)->id / 2);
    return !start.paragraph_start &&
           start.navigation_group == cell_at(v, (a->after ? a : b)->id / 2).navigation_group;
}

/* Detached group geometry only. Source ownership and Unicode seams are reacquired
 * by the mutation coordinator. Prefix maxima retain overlapping/tied records. */
static litryn_result cross_range(const litryn_native_edit *v, litryn_native_edit_stop a,
                                 litryn_native_edit_stop b, litryn_inspection_scratch scratch,
                                 size_t *out, size_t capacity, size_t *count, size_t *work)
{
    const litryn_native_edit_cell ac_cell = cell_at(v, a.id / 2);
    const litryn_native_edit_cell *ac = &ac_cell;
    const litryn_native_edit_cell bc_cell = cell_at(v, b.id / 2);
    const litryn_native_edit_cell *bc = &bc_cell;
    REQUIRE(ac->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
            bc->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !ac->suppressed && !bc->suppressed &&
            ac->navigation_group == bc->navigation_group && !one_position(v, &a, &b) &&
            (a.logical != b.logical || a.after != b.after));
    /* From one paragraph's end to the next one's start, at one offset: no cell between. */
    if (a.logical > b.logical || (a.logical == b.logical && b.after))
    {
        litryn_native_edit_stop t = a;
        a = b;
        b = t;
    }
    const size_t group = ac->navigation_group;
    const size_t lo = a.logical;
    const size_t hi = b.logical;
    size_t low = 0;
    size_t high = v->data.count;
    size_t visits = 0;
    size_t n = 0;
    const bool count_only = !out && !capacity;
    while (low < high)
    {
        if (visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++visits;
        size_t mid = low + (high - low) / 2;
        const litryn_native_edit_cell c_cell = cell_at(v, range_at(v, mid));
        const litryn_native_edit_cell *c = &c_cell;
        if (c->navigation_group < group || (c->navigation_group == group && range_end(v, mid) < lo))
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    for (size_t i = low; i < v->data.count; ++i)
    {
        if (visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++visits;
        size_t index = range_at(v, i);
        const litryn_native_edit_cell c_cell = cell_at(v, index);
        const litryn_native_edit_cell *c = &c_cell;
        if (c->navigation_group != group || c->start > hi)
        {
            break;
        }
        if (c->kind == LITRYN_NATIVE_EDIT_VACANT_GAP)
        {
            continue;
        }
        if (c->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH)
        {
            if (c->start < lo ||
                (c->start == lo && view_order(v, c->line) <= view_order(v, a.line)) ||
                (c->start == hi && view_order(v, c->line) >= view_order(v, b.line)))
            {
                continue;
            }
        }
        else
        {
            if (c->start + c->length <= lo || c->start >= hi)
            {
                continue;
            }
            REQUIRE(c->start >= lo && c->start + c->length <= hi);
            if (c->suppressed)
            {
                continue;
            }
        }
        if (n == v->limits.regions || (!count_only && (n == capacity || n == scratch.capacity)))
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (!count_only)
        {
            scratch.values[n] = index;
        }
        ++n;
    }
    if (n && !count_only)
    {
        memcpy(out, scratch.values, n * sizeof(size_t));
    }
    *count = n;
    *work = visits;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_range(const litryn_native_edit *v, litryn_inspection_identity id,
                                       size_t anchor, size_t focus,
                                       litryn_inspection_scratch scratch, size_t *out,
                                       size_t capacity, size_t *count, size_t *work)
{
    REQUIRE(v && !v->released);
    REQUIRE(v && count && work && (!capacity || out) && (!scratch.capacity || scratch.values) &&
            (!capacity || out != scratch.values));
    litryn_native_edit_stop a;
    litryn_native_edit_stop b;
    TRY(litryn_native_edit_stop_get(v, id, anchor, &a));
    TRY(litryn_native_edit_stop_get(v, id, focus, &b));
    if (a.target != b.target)
    {
        return cross_range(v, a, b, scratch, out, capacity, count, work);
    }
    size_t lo = a.logical < b.logical ? a.logical : b.logical;
    size_t hi = a.logical > b.logical ? a.logical : b.logical;
    bool count_only = out == NULL && capacity == 0;
    size_t n = 0;
    size_t visits = 0;
    size_t covered = lo;
    size_t first = target_first(v, a.target);
    size_t end = target_first(v, a.target + 1);
    while (first < end && lo < hi)
    {
        if (visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++visits;
        size_t mid = first + (end - first) / 2;
        const litryn_native_edit_cell c_cell = cell_at(v, order_at(v, mid));
        const litryn_native_edit_cell *c = &c_cell;
        if (c->start + c->length <= lo)
        {
            first = mid + 1;
        }
        else
        {
            end = mid;
        }
    }
    const size_t past = target_first(v, a.target + 1);
    for (size_t i = first; i < past && lo < hi; ++i)
    {
        if (visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++visits;
        size_t index = order_at(v, i);
        const litryn_native_edit_cell c_cell = cell_at(v, index);
        const litryn_native_edit_cell *c = &c_cell;
        if (c->start + c->length <= lo)
        {
            continue;
        }
        if (c->continuation)
        {
            /* A broken formula's pieces on an earlier line: painted with the formula, which the
             * cell before it in this order covered. */
            if (n == v->limits.regions || (!count_only && (n == scratch.capacity || n == capacity)))
            {
                return LITRYN_ERROR_LIMIT;
            }
            if (!count_only)
            {
                scratch.values[n] = index;
            }
            ++n;
            continue;
        }
        if (covered >= hi)
        {
            break;
        }
        REQUIRE(c->start == covered && c->start + c->length <= hi);
        covered = c->start + c->length;
        if (c->suppressed)
        {
            continue;
        }
        if (n == v->limits.regions || (!count_only && (n == scratch.capacity || n == capacity)))
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (!count_only)
        {
            scratch.values[n] = index;
        }
        ++n;
        covered = c->start + c->length;
    }
    REQUIRE(covered == hi);
    if (n && !count_only)
    {
        memcpy(out, scratch.values, n * sizeof(size_t));
    }
    *count = n;
    *work = visits;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_clamp(const litryn_native_edit *v, litryn_inspection_identity id,
                                       size_t anchor, size_t focus, litryn_native_edit_hit *out)
{
    REQUIRE(v && !v->released && out);
    litryn_native_edit_stop a;
    litryn_native_edit_stop f;
    TRY(litryn_native_edit_stop_get(v, id, anchor, &a));
    TRY(litryn_native_edit_stop_get(v, id, focus, &f));
    const litryn_native_edit_cell ac = cell_at(v, anchor / 2);
    const litryn_native_edit_cell fc = cell_at(v, focus / 2);
    *out = (litryn_native_edit_hit){.outcome = LITRYN_NATIVE_EDIT_CARET, .stop = f};
    if (ac.navigation_group == fc.navigation_group)
    {
        return LITRYN_OK;
    }
    /* The anchor's story's end toward the focus: its last text stop when the focus's story comes
     * after it, its first when before. */
    const size_t group = ac.navigation_group;
    const bool end = fc.navigation_group > group;
    size_t low = 0;
    size_t high = v->data.count;
    size_t visits = 0;
    while (low < high)
    {
        if (visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++visits;
        const size_t mid = low + (high - low) / 2;
        if (cell_at(v, range_at(v, mid)).navigation_group < group)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    bool found = false;
    litryn_native_edit_stop best = {0};
    for (size_t i = low; i < v->data.count; ++i)
    {
        if (visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++visits;
        const size_t index = range_at(v, i);
        const litryn_native_edit_cell c = cell_at(v, index);
        if (c.navigation_group != group)
        {
            break;
        }
        if (c.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER || c.suppressed || c.continuation)
        {
            continue;
        }
        for (int right = 0; right < 2; ++right)
        {
            litryn_native_edit_stop stop;
            if (!litryn_native_edit_has_stop(&c, right != 0) ||
                litryn_native_edit_stop_get(v, id, index * 2 + (size_t)right, &stop) != LITRYN_OK)
            {
                continue;
            }
            const bool better =
                !found || (end ? stop.logical > best.logical ||
                                     (stop.logical == best.logical && stop.after && !best.after)
                               : stop.logical < best.logical ||
                                     (stop.logical == best.logical && !stop.after && best.after));
            if (better)
            {
                best = stop;
                found = true;
            }
        }
    }
    out->stop = found ? best : a;
    out->visits = visits;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_adjacent(const litryn_native_edit *v,
                                          litryn_inspection_identity id, size_t stop, bool next,
                                          litryn_native_edit_hit *out)
{
    REQUIRE(v && !v->released);
    REQUIRE(v && out);
    litryn_native_edit_stop a;
    TRY(litryn_native_edit_stop_get(v, id, stop, &a));
    litryn_native_edit_hit h = {0};
    /* An empty line's hard-line cell holds a stop of its text too: Backspace there deletes the
     * break before it, as at a line's first cluster (LANGUAGE "Tables"), and Delete the break
     * after it, as at a line's last; never to its own stop: an empty first line finds nothing
     * before it, an empty last line nothing after it. */
    const litryn_native_edit_cell_kind kind = cell_at(v, stop / 2).kind;
    const bool empty_line = kind == LITRYN_NATIVE_EDIT_HARDLINE;
    if (kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !empty_line)
    {
        *out = h;
        return LITRYN_OK;
    }
    size_t lo = target_first(v, a.target);
    size_t hi = target_first(v, a.target + 1);
    while (lo < hi)
    {
        if (h.visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++h.visits;
        size_t mid = lo + (hi - lo) / 2;
        const litryn_native_edit_cell c_cell = cell_at(v, order_at(v, mid));
        const litryn_native_edit_cell *c = &c_cell;
        size_t boundary = c->start + (next ? 0 : c->length);
        if (boundary < a.logical)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    size_t cursor = a.logical;
    bool skipped = false;
    const size_t floor = target_first(v, a.target);
    const size_t past = target_first(v, a.target + 1);
    while (lo >= floor && lo < past)
    {
        if (h.visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++h.visits;
        size_t i = order_at(v, lo);
        const litryn_native_edit_cell c_cell = cell_at(v, i);
        const litryn_native_edit_cell *c = &c_cell;
        if (c->start + (next ? 0 : c->length) != cursor)
        {
            break;
        }
        if (c->continuation)
        {
            break; /* A broken formula whose own cell is not held: no stop beside it. */
        }
        if (!c->suppressed && !(empty_line && i == stop / 2))
        {
            bool after = skipped ? !next : next;
            /* An empty line's hard-line cell, met past its break, has its one stop. */
            const size_t side = c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER
                                    ? ((after != c->rtl) ? 1u : 0u)
                                    : (c->singleton_right ? 1u : 0u);
            size_t holder = i;
            size_t holder_side = side;
            if (after ? c->joined_after : c->joined_before)
            {
                /* A grapheme across texts is one unit: past it, to its far piece's stop. */
                TRY(grapheme_end(v, i, after, &holder, &h.visits));
                holder_side = (after != cell_at(v, holder).rtl) ? 1u : 0u;
            }
            else if (!litryn_native_edit_has_stop(c, side != 0))
            {
                /* A broken formula's start stop is its opening continuation's. */
                TRY(opening_after(v, lo, &holder, &h.visits));
                if (holder == SIZE_MAX)
                {
                    break;
                }
                holder_side = 0;
            }
            TRY(litryn_native_edit_stop_get(v, id, 2 * holder + holder_side, &h.stop));
            h.outcome = LITRYN_NATIVE_EDIT_CARET;
            break;
        }
        skipped = true;
        cursor = c->start + (next ? c->length : 0);
        if (next)
        {
            ++lo;
        }
        else if (lo)
        {
            --lo;
        }
        else
        {
            break;
        }
    }
    *out = h;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_beside(const litryn_native_edit *v, litryn_inspection_identity id,
                                        size_t stop, bool next, litryn_native_edit_hit *out)
{
    REQUIRE(v && !v->released);
    REQUIRE(v && out);
    litryn_native_edit_stop a;
    TRY(litryn_native_edit_stop_get(v, id, stop, &a));
    litryn_native_edit_hit h = {0};
    const size_t t = a.target;
    if (next ? t + 1 < v->data.targets : t != 0)
    {
        if (h.visits == v->limits.visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++h.visits;
        const size_t u = next ? t + 1 : t - 1;
        const size_t u_first = target_first(v, u);
        const size_t u_end = target_first(v, u + 1);
        if (u_first != u_end)
        {
            /* Its first cell in logical order, or its last. */
            const size_t i = order_at(v, next ? u_first : u_end - 1);
            const litryn_native_edit_cell c = cell_at(v, i);
            const size_t side = (!next != c.rtl) ? 1u : 0u;
            if (c.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c.suppressed && !c.continuation &&
                (next ? c.start : c.start + c.length) == a.logical &&
                litryn_native_edit_has_stop(&c, side != 0))
            {
                TRY(litryn_native_edit_stop_get(v, id, 2 * i + side, &h.stop));
                h.outcome = LITRYN_NATIVE_EDIT_CARET;
            }
        }
    }
    *out = h;
    return LITRYN_OK;
}

size_t litryn_native_edit_navigation_storage(const litryn_native_edit *v)
{
    return v ? v->navigation_storage : 0;
}

size_t litryn_native_edit_navigation_records(const litryn_native_edit *v)
{
    return v ? 2 * v->visual_count : 0;
}

static litryn_result visit(const litryn_native_edit *v, litryn_native_edit_hit *h)
{
    if (h->visits == v->limits.visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++h->visits;
    return LITRYN_OK;
}

static litryn_u64 distance(litryn_i64 a, litryn_i64 b)
{
    return a < b ? (litryn_u64)b - (litryn_u64)a : (litryn_u64)a - (litryn_u64)b;
}

/* Touching cell edges name one logical boundary with two affinities. Movement
 * treats them as one caret position: a horizontal step never stops twice at
 * one logical boundary (including both sides of a soft wrap), and a co-located
 * pair is represented by its logical-end (AFTER_PREVIOUS) placement. */
static bool same_boundary(const litryn_native_edit_stop *a, const litryn_native_edit_stop *b)
{
    return a->target == b->target && a->logical == b->logical && a->after != b->after;
}

static bool co_located(const litryn_native_edit_stop *a, const litryn_native_edit_stop *b)
{
    return same_boundary(a, b) && a->line == b->line && a->x == b->x;
}

/* Whether place `a` comes before `b` where a point or a vertical step finds the two equally near
 * (EDITING "Keyboard navigation"): on one line the left one, and of those at one x the line's end,
 * after the space a soft wrap hangs there (litryn_native_edit_hanging), then the first in the
 * text, its `after` member. Of two lines' places neither does: the first found stays. */
static litryn_result place_before(const litryn_native_edit *v, const litryn_native_edit_stop *a,
                                  const litryn_native_edit_stop *b, bool *out)
{
    *out = false;
    if (a->line != b->line)
    {
        return LITRYN_OK;
    }
    if (a->x != b->x)
    {
        *out = a->x < b->x;
        return LITRYN_OK;
    }
    bool a_hangs, b_hangs;
    TRY(litryn_native_edit_hanging(v, a->id / 2, &a_hangs));
    TRY(litryn_native_edit_hanging(v, b->id / 2, &b_hangs));
    a_hangs = a_hangs && a->after;
    b_hangs = b_hangs && b->after;
    *out = a_hangs != b_hangs         ? a_hangs
           : a->logical != b->logical ? a->logical < b->logical
                                      : a->after && !b->after;
    return LITRYN_OK;
}

/* Whether a stop's line is set in a band of its own height: a split paragraph's lane holding one
 * line there (LANGUAGE §4), whose line box is its lanes' band, exactly its line's extent; a line
 * beside a wrap has its column's whole height (litryn_publishing_flow_line), taller than itself. */
static bool band_line(const litryn_native_edit *v, const litryn_native_edit_stop *s)
{
    if (!v->data.framed || s->line >= v->data.lines)
    {
        return false;
    }
    size_t hint = s->page;
    const litryn_line_box line = box_at(v, s->line, &hint);
    return line.top >= s->top && line.bottom <= s->bottom;
}

/* Whether a line [b_first, b_end) continues the line [a_first, a_end) in a row (text on both sides
 * of a wrap), each a range of `stops` (the group's or a target's visual
 * order): it shares the band [top, bottom) on `page` (its first placement's), and both lines are
 * one Text at their ends (a table's cells, side by side, are Texts of their own; a paragraph's
 * next one starts below its rows). Lanes of one line each share a band too, yet each is a line of
 * its own in reading order (EDITING "Keyboard navigation"): a line in a band of its own height
 * continues no row. */
static litryn_result continues_row(const litryn_native_edit *v, litryn_inspection_identity id,
                                   const placement *stops, size_t a_first, size_t a_end,
                                   size_t b_first, size_t b_end, size_t page, litryn_i64 top,
                                   litryn_i64 bottom, bool *out)
{
    *out = false;
    if (a_first >= a_end || b_first >= b_end)
    {
        return LITRYN_OK;
    }
    litryn_native_edit_stop s;
    litryn_native_edit_stop a0;
    litryn_native_edit_stop a1;
    litryn_native_edit_stop b1;
    TRY(litryn_native_edit_stop_get(v, id, stops[b_first].stop, &s));
    if (s.page != page || !(s.top < bottom && top < s.bottom))
    {
        return LITRYN_OK;
    }
    TRY(litryn_native_edit_stop_get(v, id, stops[a_first].stop, &a0));
    TRY(litryn_native_edit_stop_get(v, id, stops[a_end - 1].stop, &a1));
    TRY(litryn_native_edit_stop_get(v, id, stops[b_end - 1].stop, &b1));
    *out = s.target == a0.target && s.target == a1.target && s.target == b1.target &&
           !band_line(v, &a0) && !band_line(v, &s);
    return LITRYN_OK;
}

/* continues_row between two group lines. */
static litryn_result group_row(const litryn_native_edit *v, litryn_inspection_identity id,
                               size_t line, size_t later, size_t page, litryn_i64 top,
                               litryn_i64 bottom, bool *out)
{
    const group_line *a = &v->group_lines[line];
    const group_line *b = &v->group_lines[later];
    return continues_row(v, id, v->group_visual, a->first, a->end, b->first, b->end, page, top,
                         bottom, out);
}

static litryn_result move_same_target(const litryn_native_edit *v, litryn_inspection_identity id,
                                      size_t stop, litryn_native_edit_direction direction,
                                      litryn_i64 preferred_x, litryn_native_edit_hit *out)
{
    REQUIRE(v && out && direction >= LITRYN_NATIVE_EDIT_LEFT &&
            direction <= LITRYN_NATIVE_EDIT_DOWN);
    litryn_native_edit_stop current;
    TRY(litryn_native_edit_stop_get(v, id, stop, &current));
    litryn_native_edit_hit h = {.visits = out->visits};
    TRY(visit(v, &h));
    size_t at = v->positions[stop];
    size_t line = line_at(v, at);
    bool next = direction == LITRYN_NATIVE_EDIT_RIGHT || direction == LITRYN_NATIVE_EDIT_DOWN;
    if (direction == LITRYN_NATIVE_EDIT_LEFT || direction == LITRYN_NATIVE_EDIT_RIGHT)
    {
        if ((!next && at == 0) || (next && at + 1 == v->visual_count))
        {
            *out = h;
            return LITRYN_OK;
        }
        size_t destination = next ? at + 1 : at - 1;
        TRY(visit(v, &h));
        litryn_native_edit_stop candidate;
        TRY(litryn_native_edit_stop_get(v, id, v->visual[destination].stop, &candidate));
        if (same_boundary(&current, &candidate))
        {
            /* The other affinity of the current boundary is not a new position. */
            if ((!next && destination == 0) || (next && destination + 1 == v->visual_count))
            {
                *out = h;
                return LITRYN_OK;
            }
            destination = next ? destination + 1 : destination - 1;
            TRY(visit(v, &h));
            TRY(litryn_native_edit_stop_get(v, id, v->visual[destination].stop, &candidate));
        }
        if (candidate.target == current.target)
        {
            /* Producer order still distinguishes co-located edges; the step lands
             * on the pair's logical-end member. Every successful step strictly
             * changes rank in the travel direction: no invisible cycle. */
            if (!candidate.after &&
                ((!next && destination != 0) || (next && destination + 1 < v->visual_count)))
            {
                litryn_native_edit_stop partner;
                TRY(visit(v, &h));
                TRY(litryn_native_edit_stop_get(
                    v, id, v->visual[next ? destination + 1 : destination - 1].stop, &partner));
                if (co_located(&candidate, &partner))
                {
                    candidate = partner;
                }
            }
            /* Right onto a soft line end (a wrap, or a word hyphenated there) stands downstream,
             * at the next line's start, where typing appears, as Word's caret does; only End
             * gives the line end's own place (litryn_native_edit_line_edge). Left onto it from
             * the next line stands there too, so the boundary shows once. */
            else if (next && candidate.after && destination + 1 < v->visual_count &&
                     destination + 1 == v->lines[line_at(v, destination)].end)
            {
                litryn_native_edit_stop downstream;
                TRY(visit(v, &h));
                TRY(litryn_native_edit_stop_get(v, id, v->visual[destination + 1].stop,
                                                &downstream));
                if (same_boundary(&candidate, &downstream) && downstream.line != candidate.line)
                {
                    candidate = downstream;
                }
            }
            h.outcome = LITRYN_NATIVE_EDIT_CARET;
            h.stop = candidate;
        }
    }
    else
    {
        /* Past the current row's other stretches (text on both sides). */
        for (;;)
        {
            if ((!next && line == 0) || (next && line + 1 == v->line_count))
            {
                *out = h;
                return LITRYN_OK;
            }
            const size_t step = next ? line + 1 : line - 1;
            bool shared;
            TRY(continues_row(v, id, v->visual, v->lines[line].first, v->lines[line].end,
                              v->lines[step].first, v->lines[step].end, current.page, current.top,
                              current.bottom, &shared));
            if (!shared || v->lines[step].target != current.target)
            {
                break;
            }
            TRY(visit(v, &h));
            line = step;
        }
        const visual_line *dest = &v->lines[next ? line + 1 : line - 1];
        TRY(visit(v, &h));
        if (dest->target != current.target)
        {
            *out = h;
            return LITRYN_OK;
        }
        size_t lo = dest->first;
        size_t hi = dest->end;
        while (lo < hi)
        {
            TRY(visit(v, &h));
            size_t mid = lo + (hi - lo) / 2;
            litryn_native_edit_stop s;
            TRY(litryn_native_edit_stop_get(v, id, v->visual[mid].stop, &s));
            if (s.x < preferred_x)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        /* At most two coordinate groups can be nearest. Inspect all records
         * in both groups, including differing affinities. Unsigned subtraction
         * represents the full signed-coordinate distance without overflow. */
        litryn_u64 best = UINT64_MAX;
        bool have = false;
        for (unsigned side = 0; side < 2; ++side)
        {
            size_t cursor = lo;
            while (side ? cursor > dest->first : cursor < dest->end)
            {
                size_t index = side ? --cursor : cursor++;
                TRY(visit(v, &h));
                litryn_native_edit_stop s;
                TRY(litryn_native_edit_stop_get(v, id, v->visual[index].stop, &s));
                litryn_u64 delta = distance(s.x, preferred_x);
                if (have && delta > best)
                {
                    break;
                }
                if (!have || delta < best)
                {
                    have = true;
                    best = delta;
                    h.stop = s;
                    h.outcome = LITRYN_NATIVE_EDIT_CARET;
                }
                else
                {
                    bool before;
                    TRY(place_before(v, &s, &h.stop, &before));
                    h.stop = before ? s : h.stop;
                }
            }
        }
    }
    if (h.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        h.stop = (litryn_native_edit_stop){0};
    }
    *out = h;
    return LITRYN_OK;
}

/* Cross fallback runs only after the original target-local result is NONE.
 * Same-target CARET/AMBIGUOUS answers and their work counts are untouched. */
static bool cross_eligible(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    return a->navigation_group == b->navigation_group && a->target != b->target &&
           a->kind != LITRYN_NATIVE_EDIT_VACANT_GAP && b->kind != LITRYN_NATIVE_EDIT_VACANT_GAP &&
           (a->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH ||
            b->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH ||
            (a->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
             b->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER));
}

/* Whether view order `to` is the next line after `from` (before it, `next` false) that holds
 * a cell: lines between that hold none, a list item's marker line, are crossed. */
static bool lines_adjacent(const litryn_native_edit *v, size_t from, size_t to, bool next)
{
    const size_t lo = next ? from : to;
    const size_t hi = next ? to : from;
    if (hi <= lo)
    {
        return false;
    }
    if (hi == lo + 1)
    {
        return true;
    }
    return v->held && hi <= v->data.lines && v->held[hi] == v->held[lo + 1];
}

/* Nearest placement on the reading-order-adjacent row of the current group.
 * own_target also admits the current target's placements on that row. A row is
 * one line, or, beside a text wrap with text on both sides,
 * the consecutive lines of its stretches, whose bands overlap: a vertical step
 * passes the current row's other stretches and takes the nearest placement in
 * any stretch of the next row. Ordinary text, where adjacent lines never share a
 * band, visits exactly what it did. */
static litryn_result group_vertical(const litryn_native_edit *v, litryn_inspection_identity id,
                                    size_t stop, bool next, litryn_i64 preferred_x, bool own_target,
                                    litryn_native_edit_hit *out)
{
    litryn_native_edit_hit h = *out;
    const litryn_native_edit_cell current_cell = cell_at(v, stop / 2);
    const litryn_native_edit_cell *current = &current_cell;
    size_t line = group_line_at(v, v->group_positions[stop]);
    litryn_native_edit_stop here;
    TRY(litryn_native_edit_stop_get(v, id, stop, &here));
    /* Past the current row's other stretches. */
    size_t from = view_order(v, current->line);
    for (;;)
    {
        if (next ? line + 1 >= v->group_line_count : !line)
        {
            *out = h;
            return LITRYN_OK;
        }
        const size_t step = next ? line + 1 : line - 1;
        bool shared;
        TRY(group_row(v, id, line, step, here.page, here.top, here.bottom, &shared));
        if (!shared || v->group_lines[step].group != current->navigation_group)
        {
            break;
        }
        TRY(visit(v, &h));
        const size_t to = view_order(v, v->group_lines[step].physical_line);
        if (next ? to != from + 1 : !from || to != from - 1)
        {
            *out = h;
            return LITRYN_OK;
        }
        from = to;
        line = step;
    }
    TRY(visit(v, &h));
    const size_t first = next ? line + 1 : line - 1;
    const size_t to = view_order(v, v->group_lines[first].physical_line);
    bool adjacent = lines_adjacent(v, from, to, next);
    if (!adjacent || v->group_lines[first].group != current->navigation_group)
    {
        *out = h;
        return LITRYN_OK;
    }
    /* The row's band: its first line's. */
    litryn_native_edit_stop row_band = {0};
    if (v->group_lines[first].first < v->group_lines[first].end)
    {
        TRY(litryn_native_edit_stop_get(v, id, v->group_visual[v->group_lines[first].first].stop,
                                        &row_band));
    }
    litryn_u64 best = UINT64_MAX;
    bool have = false;
    for (size_t row = first;;)
    {
        const group_line *dest = &v->group_lines[row];
        size_t lo = dest->first;
        size_t hi = dest->end;
        while (lo < hi)
        {
            TRY(visit(v, &h));
            size_t mid = lo + (hi - lo) / 2;
            litryn_native_edit_stop s;
            TRY(litryn_native_edit_stop_get(v, id, v->group_visual[mid].stop, &s));
            if (s.x < preferred_x)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        /* Visit outward from the preferred column until both sides exceed
         * the best eligible distance. Ineligible stops never mask a tie. */
        for (unsigned side = 0; side < 2; ++side)
        {
            size_t cursor = lo;
            while (side ? cursor > dest->first : cursor < dest->end)
            {
                TRY(visit(v, &h));
                size_t i = side ? --cursor : cursor++;
                size_t candidate = v->group_visual[i].stop;
                litryn_native_edit_stop s;
                TRY(litryn_native_edit_stop_get(v, id, candidate, &s));
                litryn_u64 delta = distance(s.x, preferred_x);
                if (have && delta > best)
                {
                    break;
                }
                const litryn_native_edit_cell c_cell = cell_at(v, candidate / 2);
                const litryn_native_edit_cell *c = &c_cell;
                if (!(own_target && c->target == current->target) && !cross_eligible(current, c))
                {
                    continue;
                }
                if (!have || delta < best)
                {
                    have = true;
                    best = delta;
                    h.stop = s;
                    h.outcome = LITRYN_NATIVE_EDIT_CARET;
                }
                else if (delta == best)
                {
                    bool before;
                    TRY(place_before(v, &s, &h.stop, &before));
                    h.stop = before ? s : h.stop;
                }
            }
        }
        /* The row's next stretch, a line on from it sharing its band. */
        const size_t further = next ? row + 1 : row - 1;
        if (next ? further >= v->group_line_count : !row)
        {
            break;
        }
        bool shared;
        TRY(group_row(v, id, row, further, row_band.page, row_band.top, row_band.bottom, &shared));
        const size_t at = view_order(v, v->group_lines[row].physical_line);
        const size_t beyond = view_order(v, v->group_lines[further].physical_line);
        if (!shared || v->group_lines[further].group != current->navigation_group ||
            (next ? beyond != at + 1 : !at || beyond != at - 1))
        {
            break;
        }
        TRY(visit(v, &h));
        row = further;
    }
    *out = h;
    return LITRYN_OK;
}

/* Right onto a soft line end stands at the next line's start (move_same_target) though another
 * Text starts that line: h's stop, the last placement of its line, becomes the next one's first. */
static litryn_result downstream(const litryn_native_edit *v, litryn_inspection_identity id,
                                litryn_native_edit_hit *h)
{
    const size_t at = v->group_positions[h->stop.id];
    if (!h->stop.after || at == ORDINAL_MAX || at + 1 >= v->visual_count ||
        at + 1 != v->group_lines[group_line_at(v, at)].end ||
        cell_at(v, h->stop.id / 2).kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
    {
        return LITRYN_OK;
    }
    TRY(visit(v, h));
    litryn_native_edit_stop next;
    TRY(litryn_native_edit_stop_get(v, id, v->group_visual[at + 1].stop, &next));
    const litryn_native_edit_cell from = cell_at(v, h->stop.id / 2);
    const litryn_native_edit_cell to = cell_at(v, next.id / 2);
    if (next.line != h->stop.line && from.navigation_group == to.navigation_group &&
        to.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && one_position(v, &h->stop, &next))
    {
        h->stop = next;
    }
    return LITRYN_OK;
}

litryn_result litryn_native_edit_move(const litryn_native_edit *v, litryn_inspection_identity id,
                                      size_t stop, litryn_native_edit_direction direction,
                                      litryn_i64 preferred_x, litryn_native_edit_hit *out)
{
    REQUIRE(out && v && !v->released && v->movement);
    litryn_native_edit_hit h = {0};
    litryn_native_edit_stop origin;
    TRY(litryn_native_edit_stop_get(v, id, stop, &origin));
    const litryn_native_edit_cell current_cell = cell_at(v, stop / 2);
    const litryn_native_edit_cell *current = &current_cell;
    if (direction >= LITRYN_NATIVE_EDIT_UP && current->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
    {
        /* A Text caret moves to the nearest placement on the physically adjacent
         * line of its group, whichever Text owns it; target-local continuation
         * (for example a frame on the next page) remains the fallback. */
        TRY(group_vertical(v, id, stop, direction == LITRYN_NATIVE_EDIT_DOWN, preferred_x, true,
                           &h));
        if (h.outcome != LITRYN_NATIVE_EDIT_NONE)
        {
            if (h.outcome != LITRYN_NATIVE_EDIT_CARET)
            {
                h.stop = (litryn_native_edit_stop){0};
            }
            *out = h;
            return LITRYN_OK;
        }
    }
    TRY(move_same_target(v, id, stop, direction, preferred_x, &h));
    if (h.outcome != LITRYN_NATIVE_EDIT_NONE || current->kind == LITRYN_NATIVE_EDIT_VACANT_GAP)
    {
        if (h.outcome == LITRYN_NATIVE_EDIT_CARET && direction == LITRYN_NATIVE_EDIT_RIGHT)
        {
            TRY(downstream(v, id, &h));
        }
        *out = h;
        return LITRYN_OK;
    }
    TRY(visit(v, &h));
    size_t at = v->group_positions[stop];
    bool next = direction == LITRYN_NATIVE_EDIT_RIGHT || direction == LITRYN_NATIVE_EDIT_DOWN;
    if (direction < LITRYN_NATIVE_EDIT_UP)
    {
        if ((!next && at) || (next && at + 1 < v->visual_count))
        {
            TRY(visit(v, &h));
            size_t dest = v->group_visual[next ? at + 1 : at - 1].stop;
            const litryn_native_edit_cell candidate_cell = cell_at(v, dest / 2);
            const litryn_native_edit_cell *candidate = &candidate_cell;
            const size_t from = view_order(v, current->line);
            const size_t to = view_order(v, candidate->line);
            bool adjacent = to == from || lines_adjacent(v, from, to, next);
            if (adjacent && cross_eligible(current, candidate))
            {
                litryn_native_edit_stop s;
                TRY(litryn_native_edit_stop_get(v, id, dest, &s));
                bool found = true;
                if (candidate->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                    current->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                    one_position(v, &origin, &s))
                {
                    /* The neighboring Text's edge at this boundary is not a new
                     * position; step to its next placement in that same Text. */
                    found = next ? at + 2 < v->visual_count : at >= 2;
                    if (found)
                    {
                        TRY(visit(v, &h));
                        const size_t beyond = v->group_visual[next ? at + 2 : at - 2].stop;
                        const litryn_native_edit_cell b_cell = cell_at(v, beyond / 2);
                        const litryn_native_edit_cell *b = &b_cell;
                        const size_t reached = view_order(v, b->line);
                        /* Past a broken formula's start its end, and past its end its start,
                         * on whatever lines they stand. */
                        found = b->target == candidate->target &&
                                (reached == to ||
                                 (next ? reached == to + 1 : to && reached == to - 1) ||
                                 (next ? candidate->opening : b->opening));
                        if (found)
                        {
                            TRY(litryn_native_edit_stop_get(v, id, beyond, &s));
                        }
                    }
                }
                if (found)
                {
                    h.stop = s;
                    h.outcome = LITRYN_NATIVE_EDIT_CARET;
                    if (next)
                    {
                        TRY(downstream(v, id, &h));
                    }
                }
            }
        }
    }
    else
    {
        TRY(group_vertical(v, id, stop, next, preferred_x, false, &h));
    }
    if (h.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        h.stop = (litryn_native_edit_stop){0};
    }
    *out = h;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_hanging(const litryn_native_edit *v, size_t cell, bool *out)
{
    REQUIRE(v && out && cell < v->data.count);
    const litryn_native_edit_cell c = cell_at(v, cell);
    *out = c.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c.suppressed && !c.rtl && !c.bent &&
           c.left == c.right && cell > 0 && cell_at(v, cell - 1).line == c.line &&
           (cell + 1 == v->data.count || cell_at(v, cell + 1).line != c.line);
    return LITRYN_OK;
}

litryn_result litryn_native_edit_past_line_end(const litryn_native_edit *v,
                                               litryn_inspection_identity id, size_t stop,
                                               litryn_native_edit_hit *out)
{
    REQUIRE(v && out);
    litryn_native_edit_hit h = {.outcome = LITRYN_NATIVE_EDIT_CARET};
    TRY(litryn_native_edit_stop_get(v, id, stop, &h.stop));
    /* Only source that shows nothing may stand between the line's last letter and the space. */
    for (size_t i = stop / 2 + 1; stop % 2 && i < v->data.count; ++i)
    {
        TRY(visit(v, &h));
        const litryn_native_edit_cell c = cell_at(v, i);
        bool hangs;
        TRY(litryn_native_edit_hanging(v, i, &hangs));
        if (hangs && c.line == h.stop.line)
        {
            litryn_native_edit_stop end;
            TRY(litryn_native_edit_stop_get(v, id, 2 * i + 1, &end));
            bool before;
            TRY(place_before(v, &end, &h.stop, &before));
            h.stop = before ? end : h.stop;
        }
        if (hangs || c.line != h.stop.line || !c.suppressed)
        {
            break;
        }
    }
    *out = h;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_line_edge(const litryn_native_edit *v,
                                           litryn_inspection_identity id, size_t stop, bool end,
                                           litryn_native_edit_hit *out)
{
    REQUIRE(out && v && !v->released && v->movement);
    litryn_native_edit_stop origin;
    TRY(litryn_native_edit_stop_get(v, id, stop, &origin));
    REQUIRE(v->positions[stop] != ORDINAL_MAX);
    litryn_native_edit_hit h = {0};
    /* The physical line within the stop's navigation group (the group index's line record): its
     * Text's placements and those of an inline picture or maths set in it, whose targets are
     * their own. A stretch beside a wrap and a turned cell's line are physical lines of their
     * own. */
    const group_line *line = &v->group_lines[group_line_at(v, v->group_positions[stop])];
    for (size_t i = line->first; i < line->end; ++i)
    {
        TRY(visit(v, &h));
        litryn_native_edit_stop s;
        TRY(litryn_native_edit_stop_get(v, id, v->group_visual[i].stop, &s));
        /* Farther in the travel direction, or as far with the preferred affinity; on a full tie
         * Home keeps the visually first and End takes the visually last. */
        const bool better =
            h.outcome == LITRYN_NATIVE_EDIT_NONE ||
            (end ? s.logical > h.stop.logical : s.logical < h.stop.logical) ||
            (s.logical == h.stop.logical && (s.after != h.stop.after ? s.after == end : end));
        if (better)
        {
            h.outcome = LITRYN_NATIVE_EDIT_CARET;
            h.stop = s;
        }
    }
    *out = h;
    return LITRYN_OK;
}

size_t litryn_native_edit_word_storage(const litryn_native_edit *v)
{
    return v ? v->word_storage : 0;
}

size_t litryn_native_edit_word_records(const litryn_native_edit *v)
{
    return v ? v->word_count : 0;
}

/* The word edge next to STOP in its own Text (litryn_native_edit_word_move), NONE when it has
 * none there. */
static litryn_result word_in_text(const litryn_native_edit *v, litryn_inspection_identity id,
                                  size_t stop, litryn_native_edit_word_direction direction,
                                  litryn_native_edit_hit *out)
{
    litryn_native_edit_stop from;
    TRY(litryn_native_edit_stop_get(v, id, stop, &from));
    litryn_native_edit_hit h = {0};
    TRY(visit(v, &h));
    if (!v->word_count || cell_at(v, stop / 2).kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
    {
        *out = h;
        return LITRYN_OK;
    }
    bool forward = direction == LITRYN_NATIVE_EDIT_WORD_FORWARD;
    size_t first = v->word_targets[from.target];
    size_t end = v->word_targets[from.target + 1];
    size_t lo = first;
    size_t hi = end;
    while (lo < hi)
    {
        TRY(visit(v, &h));
        size_t mid = lo + (hi - lo) / 2;
        litryn_native_edit_stop candidate;
        TRY(litryn_native_edit_stop_get(v, id, v->words[mid].stop, &candidate));
        if (candidate.logical < from.logical || (forward && candidate.logical == from.logical))
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    size_t chosen = forward ? (lo < end ? v->words[lo].next_end : ORDINAL_MAX)
                            : (lo > first ? v->words[lo - 1].previous_start : ORDINAL_MAX);
    if (chosen == ORDINAL_MAX)
    {
        *out = h;
        return LITRYN_OK;
    }
    litryn_native_edit_stop reference;
    TRY(litryn_native_edit_stop_get(v, id, v->words[chosen].stop, &reference));
    /* Visit the entire tied boundary, in both directions. Prefer the required
     * source-side affinity without discarding genuine wrap/bidi placements. */
    bool preferred = false;
    for (unsigned side = 0; side < 2; ++side)
    {
        size_t at = chosen;
        while (side ? at > first : at < end)
        {
            size_t i = side ? --at : at++;
            TRY(visit(v, &h));
            litryn_native_edit_stop candidate;
            TRY(litryn_native_edit_stop_get(v, id, v->words[i].stop, &candidate));
            if (candidate.logical != reference.logical)
            {
                break;
            }
            const litryn_native_edit_cell c_cell = cell_at(v, candidate.id / 2);
            const litryn_native_edit_cell *c = &c_cell;
            unsigned flags = candidate.after ? c->logical_after_word : c->logical_before_word;
            if (!(flags & (forward ? LITRYN_NATIVE_WORD_END : LITRYN_NATIVE_WORD_START)))
            {
                continue;
            }
            bool exact = candidate.after == forward;
            if (preferred && !exact)
            {
                continue;
            }
            if (h.outcome == LITRYN_NATIVE_EDIT_NONE || (exact && !preferred))
            {
                preferred = exact;
                h.stop = candidate;
                h.outcome = LITRYN_NATIVE_EDIT_CARET;
            }
            else if (candidate.page != h.stop.page || candidate.line != h.stop.line ||
                     candidate.x != h.stop.x || candidate.after != h.stop.after)
            {
                h.outcome = LITRYN_NATIVE_EDIT_AMBIGUOUS;
            }
        }
    }
    if (h.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        h.stop = (litryn_native_edit_stop){0};
    }
    *out = h;
    return LITRYN_OK;
}

/* Whether cell c bounds a unit of `unit` at its logical start (`end` false) or end. A word is
 * bounded at any word edge, a sentence at a sentence or paragraph edge, a paragraph at its own. */
static bool unit_edge(const litryn_native_edit_cell *c, litryn_native_edit_unit unit, bool end)
{
    if (unit == LITRYN_NATIVE_EDIT_UNIT_WORD)
    {
        return (end ? c->logical_after_word : c->logical_before_word) != LITRYN_NATIVE_WORD_NONE;
    }
    const unsigned paragraph = end ? LITRYN_NATIVE_PARAGRAPH_AFTER : LITRYN_NATIVE_PARAGRAPH_BEFORE;
    const unsigned sentence = end ? LITRYN_NATIVE_SENTENCE_AFTER : LITRYN_NATIVE_SENTENCE_BEFORE;
    return (c->units &
            (unit == LITRYN_NATIVE_EDIT_UNIT_SENTENCE ? paragraph | sentence : paragraph)) != 0;
}

/* Whether the walk over a unit passes cell c: text clusters take part, a suppressed source
 * interval and a broken formula's continuation are stepped over, and anything else (a picture's
 * or an empty line's cell) ends a word but not a sentence or a paragraph. */
static int unit_cell(const litryn_native_edit_cell *c, litryn_native_edit_unit unit)
{
    if (c->suppressed || c->continuation)
    {
        return 0; /* Stepped over. */
    }
    if (c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
    {
        return 1;
    }
    return unit == LITRYN_NATIVE_EDIT_UNIT_WORD ? -1 : 0;
}

/* From position `at` of the target order (the cell of the stop), the position of the unit's
 * first (`forward` false) or last text cell. A word keeps to its target; a sentence or paragraph
 * goes on into the targets beside it until an edge: its own, or the facing edge of the cell
 * beyond (a paragraph's last cell before the next paragraph's first). */
static litryn_result unit_walk(const litryn_native_edit *v, size_t at, size_t target,
                               litryn_native_edit_unit unit, bool forward,
                               litryn_native_edit_hit *h, size_t *out)
{
    const size_t first = unit == LITRYN_NATIVE_EDIT_UNIT_WORD ? target_first(v, target) : 0;
    const size_t end =
        unit == LITRYN_NATIVE_EDIT_UNIT_WORD ? target_first(v, target + 1) : v->data.count;
    size_t last = at;
    for (;;)
    {
        TRY(visit(v, h));
        const litryn_native_edit_cell c = cell_at(v, order_at(v, last));
        if (unit_edge(&c, unit, forward))
        {
            break;
        }
        /* The next cell the unit could take, past those stepped over. */
        size_t next = last;
        int kind = 0;
        litryn_native_edit_cell n = {0};
        while (!kind)
        {
            if (forward ? next + 1 >= end : next <= first)
            {
                kind = -1;
                break;
            }
            next = forward ? next + 1 : next - 1;
            TRY(visit(v, h));
            n = cell_at(v, order_at(v, next));
            kind = unit_cell(&n, unit);
        }
        if (kind < 0 || n.start < (forward ? c.start + c.length : 0) ||
            (!forward && n.start + n.length > c.start) || unit_edge(&n, unit, !forward))
        {
            break; /* The unit ends at this cell's own edge. */
        }
        last = next;
    }
    *out = last;
    return LITRYN_OK;
}

/* The position of cell `index` (own) in the target order: the first of its target at its start,
 * then on to the cell itself among those starting there. */
static litryn_result order_position(const litryn_native_edit *v, size_t index,
                                    const litryn_native_edit_cell *own, litryn_native_edit_hit *h,
                                    size_t *out)
{
    size_t lo = target_first(v, own->target);
    size_t hi = target_first(v, own->target + 1);
    while (lo < hi)
    {
        TRY(visit(v, h));
        const size_t mid = lo + (hi - lo) / 2;
        if (cell_at(v, order_at(v, mid)).start < own->start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const size_t past = target_first(v, own->target + 1);
    while (lo < past && order_at(v, lo) != index)
    {
        TRY(visit(v, h));
        ++lo;
    }
    REQUIRE(lo < past); /* Every cell is in the target order. */
    *out = lo;
    return LITRYN_OK;
}

/* The logical start (`end` false) or end stop of the text cell at position `at` of the target
 * order: the left stop of a left-to-right cell's start, the right of a right-to-left one. A cell
 * without it (a grapheme's later piece) answers NONE. */
static litryn_result unit_stop(const litryn_native_edit *v, litryn_inspection_identity id,
                               size_t at, bool end, litryn_native_edit_hit *out)
{
    const size_t index = order_at(v, at);
    const litryn_native_edit_cell c = cell_at(v, index);
    const bool right = end != c.rtl;
    out->outcome = LITRYN_NATIVE_EDIT_NONE;
    out->stop = (litryn_native_edit_stop){0};
    if (litryn_native_edit_has_stop(&c, right))
    {
        TRY(litryn_native_edit_stop_get(v, id, 2 * index + (right ? 1 : 0), &out->stop));
        out->outcome = LITRYN_NATIVE_EDIT_CARET;
    }
    return LITRYN_OK;
}

litryn_result litryn_native_edit_unit_range(const litryn_native_edit *v,
                                            litryn_inspection_identity id, size_t stop,
                                            litryn_native_edit_unit unit,
                                            litryn_native_edit_hit *start,
                                            litryn_native_edit_hit *end)
{
    REQUIRE(v && !v->released && start && end && start != end &&
            (unit == LITRYN_NATIVE_EDIT_UNIT_WORD || unit == LITRYN_NATIVE_EDIT_UNIT_SENTENCE ||
             unit == LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH));
    litryn_native_edit_stop from;
    TRY(litryn_native_edit_stop_get(v, id, stop, &from));
    litryn_native_edit_hit h = {0};
    const litryn_native_edit_cell own = cell_at(v, stop / 2);
    *start = *end = (litryn_native_edit_hit){0};
    if (own.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER || own.continuation || own.suppressed)
    {
        start->visits = end->visits = 1;
        return LITRYN_OK;
    }
    size_t at;
    TRY(order_position(v, stop / 2, &own, &h, &at));
    size_t first;
    size_t last;
    TRY(unit_walk(v, at, own.target, unit, false, &h, &first));
    TRY(unit_walk(v, at, own.target, unit, true, &h, &last));
    TRY(unit_stop(v, id, first, false, start));
    TRY(unit_stop(v, id, last, true, end));
    if (start->outcome != LITRYN_NATIVE_EDIT_CARET || end->outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        *start = *end = (litryn_native_edit_hit){0};
    }
    start->visits = end->visits = h.visits;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_unit_step(const litryn_native_edit *v,
                                           litryn_inspection_identity id, size_t stop,
                                           litryn_native_edit_unit unit, bool forward,
                                           litryn_native_edit_hit *out)
{
    REQUIRE(v && !v->released && out &&
            (unit == LITRYN_NATIVE_EDIT_UNIT_WORD || unit == LITRYN_NATIVE_EDIT_UNIT_SENTENCE ||
             unit == LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH));
    litryn_native_edit_stop from;
    TRY(litryn_native_edit_stop_get(v, id, stop, &from));
    litryn_native_edit_hit h = {0};
    const litryn_native_edit_cell own = cell_at(v, stop / 2);
    *out = (litryn_native_edit_hit){.visits = 1};
    if (own.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER || own.continuation || own.suppressed)
    {
        return LITRYN_OK;
    }
    size_t at;
    TRY(order_position(v, stop / 2, &own, &h, &at));
    size_t first;
    TRY(unit_walk(v, at, own.target, unit, false, &h, &first));
    litryn_native_edit_hit start;
    TRY(unit_stop(v, id, first, false, &start));
    if (!forward && start.outcome == LITRYN_NATIVE_EDIT_CARET && start.stop.logical != from.logical)
    {
        start.visits = h.visits;
        *out = start;
        return LITRYN_OK;
    }
    /* The unit beside: past this unit's last text cell, or before its first. */
    size_t edge = first;
    if (forward)
    {
        TRY(unit_walk(v, at, own.target, unit, true, &h, &edge));
    }
    const size_t bound =
        unit == LITRYN_NATIVE_EDIT_UNIT_WORD ? target_first(v, own.target + 1) : v->data.count;
    const size_t floor = unit == LITRYN_NATIVE_EDIT_UNIT_WORD ? target_first(v, own.target) : 0;
    for (;;)
    {
        if (forward ? edge + 1 >= bound : edge <= floor)
        {
            out->visits = h.visits;
            return LITRYN_OK;
        }
        edge = forward ? edge + 1 : edge - 1;
        TRY(visit(v, &h));
        const litryn_native_edit_cell c = cell_at(v, order_at(v, edge));
        if (unit_cell(&c, unit) > 0)
        {
            break;
        }
    }
    if (!forward)
    {
        TRY(unit_walk(v, edge, cell_at(v, order_at(v, edge)).target, unit, false, &h, &edge));
    }
    TRY(unit_stop(v, id, edge, false, out));
    out->visits = h.visits;
    return LITRYN_OK;
}

/* A nested query's visits, within the whole query's limit. */
static litryn_result spend(const litryn_native_edit *v, litryn_native_edit_hit *h, size_t visits)
{
    if (visits > v->limits.visits - h->visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    h->visits += visits;
    return LITRYN_OK;
}

/* The place next to STOP, the edge of its Text, in reading order, whichever way its line reads: on
 * its own line the object beside it, else the near end of the next (previous) line of its group.
 * NONE where the group ends there. */
static litryn_result place_beyond(const litryn_native_edit *v, litryn_inspection_identity id,
                                  size_t stop, bool forward, litryn_native_edit_hit *out)
{
    litryn_native_edit_stop from;
    TRY(litryn_native_edit_stop_get(v, id, stop, &from));
    const litryn_native_edit_cell own = cell_at(v, stop / 2);
    litryn_native_edit_hit h;
    TRY(litryn_native_edit_line_edge(v, id, stop, forward, &h));
    const size_t line = group_line_at(v, v->group_positions[stop]);
    if (h.stop.logical != from.logical)
    {
        const size_t visits = h.visits;
        TRY(litryn_native_edit_move(
            v, id, stop, forward != own.rtl ? LITRYN_NATIVE_EDIT_RIGHT : LITRYN_NATIVE_EDIT_LEFT, 0,
            &h));
        TRY(spend(v, &h, visits));
        if (h.outcome == LITRYN_NATIVE_EDIT_CARET &&
            (forward ? h.stop.logical < from.logical : h.stop.logical > from.logical))
        {
            h = (litryn_native_edit_hit){.visits = h.visits};
        }
    }
    else
    {
        const size_t visits = h.visits;
        h = (litryn_native_edit_hit){.visits = visits};
        if (own.kind != LITRYN_NATIVE_EDIT_VACANT_GAP &&
            (forward ? line + 1 < v->group_line_count : line != 0))
        {
            const size_t beyond = forward ? line + 1 : line - 1;
            litryn_native_edit_hit near;
            TRY(litryn_native_edit_line_edge(
                v, id, v->group_visual[v->group_lines[beyond].first].stop, !forward, &near));
            TRY(spend(v, &h, near.visits));
            const litryn_native_edit_cell to = cell_at(v, near.stop.id / 2);
            if (cross_eligible(&own, &to) &&
                lines_adjacent(v, view_order(v, own.line), view_order(v, to.line), forward))
            {
                h.outcome = LITRYN_NATIVE_EDIT_CARET;
                h.stop = near.stop;
            }
        }
    }
    *out = h;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_word_move(const litryn_native_edit *v,
                                           litryn_inspection_identity id, size_t stop,
                                           litryn_native_edit_word_direction direction,
                                           litryn_native_edit_hit *out)
{
    REQUIRE(v && !v->released && v->movement && out &&
            (direction == LITRYN_NATIVE_EDIT_WORD_BACKWARD ||
             direction == LITRYN_NATIVE_EDIT_WORD_FORWARD));
    const bool forward = direction == LITRYN_NATIVE_EDIT_WORD_FORWARD;
    litryn_native_edit_stop from;
    TRY(litryn_native_edit_stop_get(v, id, stop, &from));
    litryn_native_edit_hit h = {0};
    size_t logical = from.logical; /* Where the paragraph's text was entered. */
    for (;;)
    {
        TRY(visit(v, &h));
        litryn_native_edit_hit found;
        TRY(word_in_text(v, id, from.id, direction, &found));
        TRY(spend(v, &h, found.visits));
        if (found.outcome != LITRYN_NATIVE_EDIT_NONE)
        {
            found.visits = h.visits;
            *out = found;
            return LITRYN_OK;
        }
        /* The Text's edge, and the paragraph's next Text from the same position. */
        if (cell_at(v, from.id / 2).kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
        {
            TRY(litryn_native_edit_target_edge(v, id, from.target, forward, &found));
            TRY(spend(v, &h, found.visits));
            if (found.outcome == LITRYN_NATIVE_EDIT_CARET)
            {
                from = found.stop;
            }
            TRY(litryn_native_edit_beside(v, id, from.id, forward, &found));
            TRY(spend(v, &h, found.visits));
            if (found.outcome == LITRYN_NATIVE_EDIT_CARET && one_position(v, &from, &found.stop))
            {
                from = found.stop;
                continue;
            }
        }
        if (from.logical != logical)
        {
            break; /* Past the last word (before the first): the paragraph's own edge. */
        }
        const litryn_native_edit_cell edge = cell_at(v, from.id / 2);
        TRY(place_beyond(v, id, from.id, forward, &found));
        TRY(spend(v, &h, found.visits));
        if (found.outcome != LITRYN_NATIVE_EDIT_CARET ||
            cell_at(v, found.stop.id / 2).kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
        {
            found.visits = h.visits;
            *out = found;
            return LITRYN_OK;
        }
        /* Past a Text without places, or on from an object, the paragraph goes on; over its edge,
         * forward the next one's start is the place, and back the last word of the one before. */
        const bool crossed =
            forward ? cell_at(v, found.stop.id / 2).paragraph_start
                    : edge.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER || edge.paragraph_start;
        if (crossed && forward)
        {
            found.visits = h.visits;
            *out = found;
            return LITRYN_OK;
        }
        from = found.stop;
        if (crossed)
        {
            logical = from.logical;
        }
    }
    *out = (litryn_native_edit_hit){
        .outcome = LITRYN_NATIVE_EDIT_CARET, .stop = from, .visits = h.visits};
    return LITRYN_OK;
}

litryn_result litryn_native_edit_target_edge(const litryn_native_edit *v,
                                             litryn_inspection_identity id, size_t target, bool end,
                                             litryn_native_edit_hit *out)
{
    REQUIRE(v && !v->released && out && identity(v->data.identity, id) && target < v->data.targets);
    litryn_native_edit_hit h = {0};
    *out = h;
    const size_t first = target_first(v, target);
    const size_t last = target_first(v, target + 1);
    for (size_t i = 0; i < last - first; ++i)
    {
        TRY(visit(v, &h));
        const size_t at = end ? last - 1 - i : first + i;
        const litryn_native_edit_cell c = cell_at(v, order_at(v, at));
        if (unit_cell(&c, LITRYN_NATIVE_EDIT_UNIT_WORD) > 0)
        {
            TRY(unit_stop(v, id, at, end, out));
            break;
        }
    }
    out->visits = h.visits;
    return LITRYN_OK;
}

/* Takes into `out` a stop of cell `index` at the logical position: the wanted side's, else the
 * first found. A place carried between exact pages must match both its page and its side. */
static litryn_result place_of_cell(const litryn_native_edit *v, litryn_inspection_identity id,
                                   size_t index, size_t logical, bool after, const size_t *page,
                                   litryn_native_edit_hit *out)
{
    const litryn_native_edit_cell c = cell_at(v, index);
    if (page && c.page != *page)
    {
        return LITRYN_OK;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        litryn_native_edit_stop stop;
        if (!litryn_native_edit_has_stop(&c, side != 0))
        {
            continue;
        }
        TRY(litryn_native_edit_stop_get(v, id, 2 * index + side, &stop));
        if (stop.logical == logical && (!page || stop.after == after) &&
            (out->outcome != LITRYN_NATIVE_EDIT_CARET ||
             (stop.after == after && out->stop.after != after)))
        {
            out->outcome = LITRYN_NATIVE_EDIT_CARET;
            out->stop = stop;
        }
    }
    return LITRYN_OK;
}

static litryn_result find_place(const litryn_native_edit *v, litryn_inspection_identity id,
                                size_t target, size_t logical, bool after, const size_t *page,
                                litryn_native_edit_hit *out)
{
    REQUIRE(v && !v->released && out && identity(v->data.identity, id) && target < v->data.targets);
    litryn_native_edit_hit h = {0};
    *out = h;
    const size_t first = target_first(v, target);
    const size_t last = target_first(v, target + 1);
    size_t lo = first;
    size_t hi = last;
    while (lo < hi)
    {
        TRY(visit(v, &h));
        const size_t mid = lo + (hi - lo) / 2;
        if (cell_at(v, order_at(v, mid)).start < logical)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    /* The cells starting there, then those before that end there. */
    for (size_t at = lo; at < last && cell_at(v, order_at(v, at)).start == logical; ++at)
    {
        TRY(visit(v, &h));
        TRY(place_of_cell(v, id, order_at(v, at), logical, after, page, out));
    }
    for (size_t at = lo; at-- > first;)
    {
        TRY(visit(v, &h));
        const litryn_native_edit_cell c = cell_at(v, order_at(v, at));
        if (c.start + c.length < logical)
        {
            break;
        }
        TRY(place_of_cell(v, id, order_at(v, at), logical, after, page, out));
    }
    out->visits = h.visits;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_target_place(const litryn_native_edit *v,
                                              litryn_inspection_identity id, size_t target,
                                              size_t logical, bool after,
                                              litryn_native_edit_hit *out)
{
    return find_place(v, id, target, logical, after, NULL, out);
}

litryn_result litryn_native_edit_stop_find(const litryn_native_edit *v,
                                           litryn_inspection_identity id, size_t target,
                                           size_t logical, bool after, size_t page,
                                           litryn_native_edit_hit *out)
{
    return find_place(v, id, target, logical, after, &page, out);
}
