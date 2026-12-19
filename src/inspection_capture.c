#include "inspection_capture.h"
#include "litryn/vector.h"
#include "turn_map.h"
#include <stdint.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* Where the last line found its regions (line_passing): the next line of the last display
 * usually starts where they end. */
typedef struct passing_hint
{
    bool valid;
    size_t line, segment, end;
    litryn_inspection_segment g;
} passing_hint;

typedef struct capture
{
    litryn_allocator allocator;
    litryn_allocator records; /* The chunks' (litryn_inspection_capture_bands). */
    bool share;               /* A matched page references its chunk. */
    litryn_inspection_limits limits;
    /* The regions and contributors of the page being built; earlier pages are chunks. */
    litryn_vector regions, contributors, components, scratch;
    litryn_vector segments; /* litryn_inspection_segment, in page order. */
    /* Per segment, the last capture's inspection and its segment there for a page passed
     * through, else NULL and SIZE_MAX: the inspection checks such a chunk by its extent. */
    litryn_vector sources, from;
    litryn_vector built; /* The chunks this capture made: one reference each, released at end. */
    size_t region_base, contributor_base; /* Records in the segments so far. */
    size_t storage, visits;
    size_t construction; /* This capture's own visit budget: see litryn_inspection_capture_bands. */
    const litryn_forward_targets *targets;
    const litryn_native_gap_placements *gaps;
    const litryn_inspection_band *bands; /* In line order; band_next the next to place. */
    size_t band_count, band_next;
    litryn_inspection_edit_state edit_state;
    size_t edit_target;
    size_t near;   /* The chunk of the target read last (litryn_forward_target_at). */
    size_t item;   /* The last cluster's first item: where the next one's search starts. */
    bool too_wide; /* A region index past its 32-bit width: refused when the capture ends. */
    size_t staged_cluster; /* The largest cluster of the regions staged, SIZE_MAX none. */
    /* Moved lines' regions waiting to become one segment: regions [run_first, run_end) of the
     * last inspection's segment run_source, placed by the differences below on page run_page. */
    bool pending;
    litryn_inspection_segment run_source;
    const litryn_native_inspection *run_inspection; /* run_source's inspection, */
    size_t run_from;                                /* and its number there. */
    size_t run_first, run_end, run_lines, run_page;
    size_t run_line, run_cluster, run_component, run_target;
    litryn_i64 run_x, run_y;
    passing_hint hint; /* line_passing's, for the next moved line. */
    /* The glyph outlines: by draw, or with outline_lines from each line's start (UINT32_MAX for a
     * line that holds none). */
    const litryn_inspection_outline *outlines;
    size_t outline_count;
    const litryn_u32 *outline_lines;
    bool lines_held; /* outline_lines given, even with no line. */
} capture;

/* The outline of draw `draw`, on display line `line`. */
static litryn_result outline_at(const capture *b, const litryn_text_display_view *d, size_t line,
                                size_t draw, litryn_inspection_outline *out)
{
    size_t at = draw;
    if (b->lines_held)
    {
        if (!litryn_text_display_line_exact(d, line) || b->outline_lines[line] == UINT32_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(d, line);
        if (draw < l.first_glyph || draw - l.first_glyph >= l.glyph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        at = b->outline_lines[line] + (draw - l.first_glyph);
    }
    if (at >= b->outline_count || draw >= d->draw_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = b->outlines[at];
    return LITRYN_OK;
}

/* A region's 32-bit index; at or past UINT32_MAX marks the capture for refusal
 * (LITRYN_ERROR_LIMIT) instead of being truncated into a result. */
static litryn_u32 narrow(capture *b, size_t value)
{
    if (value >= UINT32_MAX)
    {
        b->too_wide = true;
        return 0;
    }
    return (litryn_u32)value;
}

static bool direct_source(capture *b, litryn_inspection_edit_state state, size_t target)
{
    if (state != LITRYN_INSPECTION_EDIT_TARGET || !b->targets ||
        target >= litryn_forward_target_count(b->targets))
    {
        return false;
    }
    const litryn_forward_target held = litryn_forward_target_at(b->targets, &b->near, target);
    const litryn_forward_target *t = &held;
    if (t->authority >= b->targets->authorities.length)
    {
        return false;
    }
    const litryn_visual_authority_kind kind =
        ((const litryn_visual_authority *)b->targets->authorities.data)[t->authority].kind;
    return kind == LITRYN_VISUAL_DIRECT_STORY || kind == LITRYN_VISUAL_MARGIN_TEXT;
}

static litryn_result append(capture *b, litryn_vector *v, const void *p, size_t n)
{
    if (n > b->limits.records - v->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t required = v->length + n;
    if (required > v->capacity)
    {
        /* Reserve exact bounded growth; account old and new capacities together. */
        size_t cap = v->capacity ? v->capacity : 8;
        while (cap < required)
        {
            if (cap > SIZE_MAX / 2)
            {
                return LITRYN_ERROR_LIMIT;
            }
            cap *= 2;
        }
        if (b->storage > b->limits.storage_bytes ||
            cap > (b->limits.storage_bytes - b->storage) / v->element_size)
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t old = v->capacity * v->element_size;
        TRY(litryn_vector_reserve(v, cap));
        b->storage += v->capacity * v->element_size - old;
    }
    return litryn_vector_append(v, p, n);
}

/* A region of the page being built, after those staged. */
static litryn_result stage(capture *b, const litryn_inspection_region *r)
{
    if (r->cluster != SIZE_MAX && (b->staged_cluster == SIZE_MAX || r->cluster > b->staged_cluster))
    {
        b->staged_cluster = r->cluster;
    }
    return append(b, &b->regions, r, 1);
}

static litryn_result charge(capture *b)
{
    if (b->visits == b->construction)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++b->visits;
    return LITRYN_OK;
}

/* Whether display cluster i + 1 of a physical line continues inline maths whose clusters end at
 * `end` (math_parse.h) after cluster c, shown on the same line. */
static bool piece_continues(const litryn_text_display_page_records *records,
                            const litryn_glyph_geometry_line *physical, size_t i,
                            const litryn_text_display_cluster *c, size_t end)
{
    if (c->logical_start + c->logical_length == end ||
        i + 1 >= physical->first_cluster + physical->cluster_count)
    {
        return false;
    }
    const litryn_text_display_cluster next =
        litryn_text_display_page_cluster(records, i + 1 - records->first_cluster);
    return next.logical_start == c->logical_start + c->logical_length && next.logical_start < end &&
           !next.geometry.suppressed && !next.geometry.display_empty;
}

/* Inline maths with breaks (math_parse.h) on a line: a cluster of its object target shorter than
 * it opens or continues its piece run there (from *left); the last one shown there (`more`
 * false) takes the run's left, as its one native cell, or its continuation cell on a line it
 * does not end on, does (native_edit_capture.c). */
static bool turned_piece(capture *b, const litryn_text_display_cluster *c, size_t line,
                         int64_t left, bool more, size_t *at_line, size_t *at_target,
                         int64_t *at_left)
{
    if (b->edit_state != LITRYN_INSPECTION_EDIT_TARGET || !b->targets ||
        b->edit_target >= litryn_forward_target_count(b->targets))
    {
        return false;
    }
    const litryn_forward_target held =
        litryn_forward_target_at(b->targets, &b->near, b->edit_target);
    const litryn_forward_target *t = &held;
    if (t->kind != LITRYN_FORWARD_TARGET_OBJECT || c->logical_length >= t->logical_length)
    {
        return false;
    }
    if (*at_line != line || *at_target != b->edit_target)
    {
        *at_line = line;
        *at_target = b->edit_target;
        *at_left = left;
    }
    if (more)
    {
        return false;
    }
    *at_line = SIZE_MAX;
    return true;
}

static litryn_result contributors(capture *b, const litryn_evaluated_snapshot *s, size_t start,
                                  size_t length, bool *ordinary)
{
    b->scratch.length = 0;
    b->edit_state = LITRYN_INSPECTION_EDIT_NONE;
    b->edit_target = 0;
    bool first = true;
    *ordinary = false;
    if (!length)
    {
        *ordinary = true;
        return LITRYN_OK;
    }
    /* Item logical intervals are ordered and nonoverlapping. Binary search
     * bypasses unrelated paragraphs; only intersecting items/maps are visited. */
    size_t end = start + length;
    size_t chunk = 0;
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(&s->records, &chunk, LITRYN_TEXT_ITEM_ENDS_PAST,
                                              start, b->item, &probes);
    b->item = lo;
    while (probes--)
    {
        TRY(charge(b));
    }
    size_t mapped = 0, hint = 0;
    for (size_t i = lo; i < s->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(s, &chunk, i);
        if (item.logical_start >= end)
        {
            break;
        }
        TRY(charge(b));
        const litryn_text_item *t = &item;
        for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
        {
            TRY(charge(b));
            const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(s, &mapped, j);
            const litryn_evaluated_mapping *m = &mapping;
            if (!m->source.logical_length || m->source.logical_start >= end ||
                m->source.logical_start + m->source.logical_length <= start)
            {
                continue;
            }
            litryn_inspection_edit_state edit = LITRYN_INSPECTION_EDIT_NONE;
            size_t target = 0;
            if (m->source.owner.domain == LITRYN_FLOW_AUTHORED && m->component != SIZE_MAX)
            {
                edit = LITRYN_INSPECTION_EDIT_READONLY;
            }
            if (m->forward != SIZE_MAX &&
                s->forwards[m->forward].state == LITRYN_EVALUATED_FORWARD_REPEATED)
            {
                edit = LITRYN_INSPECTION_EDIT_REPEATED;
            }
            const size_t held =
                b->targets ? litryn_forward_mapping_target(b->targets, &hint, j) : SIZE_MAX;
            if (held != SIZE_MAX)
            {
                edit = LITRYN_INSPECTION_EDIT_TARGET;
                target = held;
            }
            if (first)
            {
                b->edit_state = edit;
                b->edit_target = target;
                first = false;
            }
            else if (b->edit_state != edit || b->edit_target != target)
            {
                b->edit_state = LITRYN_INSPECTION_EDIT_MIXED;
                b->edit_target = 0;
            }
            size_t c = m->component;
            if (c == SIZE_MAX)
            {
                *ordinary = true;
                continue;
            }
            size_t at = 0;
            const size_t *values = b->scratch.data;
            while (at < b->scratch.length && values[at] < c)
            {
                TRY(charge(b));
                ++at;
            }
            if (at < b->scratch.length && values[at] == c)
            {
                continue;
            }
            TRY(append(b, &b->scratch, &c, 1));
            size_t *a = b->scratch.data;
            for (size_t k = b->scratch.length - 1; k > at; --k)
            {
                TRY(charge(b));
                a[k] = a[k - 1];
            }
            a[at] = c;
        }
    }
    if (!b->scratch.length && !*ordinary)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

/* The pending run of moved lines' regions placed as its own segment. */
static litryn_inspection_segment run_segment(const capture *b)
{
    litryn_inspection_segment g =
        litryn_inspection_segment_range(&b->run_source, b->run_first, b->run_end);
    g.page = b->run_page;
    g.line = b->run_source.line + b->run_line;
    g.cluster = b->run_source.cluster + b->run_cluster;
    g.component = b->run_source.component + b->run_component;
    g.target = b->run_source.target + b->run_target;
    g.x = b->run_source.x + b->run_x;
    g.y = b->run_source.y + b->run_y;
    return g;
}

/* The pending run, before any later record: a segment referencing the last inspection's chunk
 * when chunks are shared and the run is worth keeping that chunk for (four lines, or a quarter of
 * its chunk's regions), else its regions copied into the page being built. */
static litryn_result emit_run(capture *b)
{
    if (!b->pending)
    {
        return LITRYN_OK;
    }
    b->pending = false;
    litryn_inspection_segment g = run_segment(b);
    if (!g.chunk)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t whole = b->run_source.chunk ? litryn_inspection_chunk_regions(g.chunk) : 0;
    if (b->share && (b->run_lines >= 4 || 4 * g.region_count >= whole) && !b->regions.length)
    {
        (void)narrow(b, (size_t)g.line + g.extent.max_line);
        (void)narrow(b, b->contributor_base + g.contributor_count);
        g.first_region = b->region_base;
        g.first_contributor = b->contributor_base;
        /* A range of that segment, moved: the inspection checks it by its extent and line boxes. */
        TRY(litryn_vector_append(&b->segments, &g, 1));
        TRY(litryn_vector_append(&b->sources, &b->run_inspection, 1));
        TRY(litryn_vector_append(&b->from, &b->run_from, 1));
        b->region_base += g.region_count;
        b->contributor_base += g.contributor_count;
        return LITRYN_OK;
    }
    /* Copied: each region as the placed segment reads it, its contributors numbered anew. */
    g.first_contributor = 0;
    const size_t first = b->contributor_base + b->contributors.length;
    for (size_t k = 0; k < g.contributor_count; ++k)
    {
        const size_t value = g.component + g.contributors[k];
        TRY(append(b, &b->contributors, &value, 1));
    }
    for (size_t i = 0; i < g.region_count; ++i)
    {
        litryn_inspection_region r = litryn_inspection_segment_region(&g, i);
        r.first_contributor = narrow(b, first + r.first_contributor);
        TRY(stage(b, &r));
    }
    return LITRYN_OK;
}

/* The page being built as a chunk: its records leave the capture's vectors. */
static litryn_result flush(capture *b)
{
    if (b->pending && b->regions.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A run waits only behind a flushed page. */
    }
    TRY(emit_run(b));
    if (!b->regions.length)
    {
        return LITRYN_OK;
    }
    if (b->too_wide)
    {
        return LITRYN_ERROR_LIMIT; /* Its numbers did not fit their width: no chunk of them. */
    }
    litryn_inspection_segment g;
    TRY(litryn_inspection_chunk_build(b->records, b->regions.data, b->regions.length,
                                      b->contributors.data, b->contributor_base, &g));
    g.first_region = b->region_base;
    litryn_result s = litryn_vector_append(&b->built, &g.chunk, 1);
    if (s != LITRYN_OK)
    {
        litryn_inspection_chunk_release(g.chunk);
        return s;
    }
    TRY(litryn_vector_append(&b->segments, &g, 1));
    const litryn_native_inspection *none = NULL;
    const size_t nowhere = SIZE_MAX;
    TRY(litryn_vector_append(&b->sources, &none, 1));
    TRY(litryn_vector_append(&b->from, &nowhere, 1));
    b->region_base += b->regions.length;
    b->contributor_base += b->contributors.length;
    b->regions.length = b->contributors.length = 0;
    b->staged_cluster = SIZE_MAX;
    return LITRYN_OK;
}

/* A line's top in its framed box: a column's first line raised by a first baseline
 * (`first-baseline`) reaches above its column, whose regions stop at its top. */
static litryn_i64 boxed_top(const litryn_text_display_view *d, size_t line, litryn_i64 top)
{
    return d->framed && top < litryn_text_display_line_box(d, line).top
               ? litryn_text_display_line_box(d, line).top
               : top;
}

/* A region, dropped when it has no area unless `kept`: an object in its line that shows nothing
 * there (a margin note, litryn_text_object.margin) keeps its cell, its edit authority, at one
 * place; hit tests pass over it (litryn_native_inspection_point). */
static litryn_result region_kept(capture *b, litryn_inspection_region r, bool kept)
{
    TRY(emit_run(b));
    if ((r.left == r.right && !kept) || r.top == r.bottom)
    {
        return LITRYN_OK;
    }
    if (r.left > r.right || r.top > r.bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A page's regions so far become a chunk at the page's end, and at a part's
     * (litryn_inspection_limits.part_regions) before a cluster past every one it holds: regions
     * come in cluster order, and a page's later chunk starts past its earlier chunks' clusters. */
    if (b->regions.length &&
        (((const litryn_inspection_region *)b->regions.data)->page != r.page ||
         (b->regions.length >= (b->limits.part_regions ? b->limits.part_regions : 65536) &&
          r.cluster != SIZE_MAX &&
          (b->staged_cluster == SIZE_MAX || r.cluster > b->staged_cluster))))
    {
        TRY(flush(b));
    }
    r.first_contributor = narrow(b, b->contributor_base + b->contributors.length);
    r.contributor_count = narrow(b, b->scratch.length);
    TRY(append(b, &b->contributors, b->scratch.data, b->scratch.length));
    return stage(b, &r);
}

static litryn_result region(capture *b, litryn_inspection_region r)
{
    return region_kept(b, r, false);
}

/* A grapheme across texts shaped as one cluster (a combining mark opening a span after a base with
 * a precomposed form, EDITING "Unicode boundaries"): a region per text, each its part of the
 * cluster's box (litryn_text_piece_box), turned as the cluster is where `turn` is given, with no
 * glyph outlines, so a point on it is one text's. `whole` is the cluster's region, made from
 * contributors over the whole cluster. *done false (nothing added) where the cluster is no such
 * grapheme. */
static litryn_result piece_regions(capture *b, const litryn_evaluated_snapshot *s,
                                   const litryn_text_display_cluster *c,
                                   litryn_inspection_region whole, const litryn_glyph_turn *turn,
                                   litryn_i64 top, litryn_i64 bottom, bool *done)
{
    *done = false;
    if (b->edit_state != LITRYN_INSPECTION_EDIT_MIXED || !b->targets || whole.layout_generated)
    {
        return LITRYN_OK;
    }
    const size_t start = c->logical_start;
    const size_t end = start + c->logical_length;
    size_t n = 0;
    TRY(litryn_forward_text_pieces(s, b->targets, start, end, &b->visits, b->construction, &n));
    const litryn_glyph_geometry_cluster *g = &c->geometry;
    const litryn_i64 left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
    const litryn_i64 right = g->inline_start < g->inline_end ? g->inline_end : g->inline_start;
    const bool rtl = c->direction == LITRYN_TYPESETTING_RTL;
    litryn_i64 l, r;
    if (n < 2 || !litryn_text_piece_box(left, right, 0, n, rtl, &l, &r))
    {
        return LITRYN_OK;
    }
    size_t at = start;
    for (size_t k = 0; k < n; ++k)
    {
        size_t target, piece_end;
        TRY(litryn_forward_text_piece(s, b->targets, at, end, &b->visits, b->construction, &target,
                                      &piece_end));
        bool ordinary = false;
        TRY(contributors(b, s, at, piece_end - at, &ordinary));
        if (target == SIZE_MAX || b->edit_state != LITRYN_INSPECTION_EDIT_TARGET ||
            b->edit_target != target || !litryn_text_piece_box(left, right, k, n, rtl, &l, &r))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_inspection_region piece = whole;
        piece.ordinary = ordinary;
        piece.direct_source = direct_source(b, b->edit_state, b->edit_target);
        piece.edit_state = b->edit_state;
        piece.edit_target = b->edit_target;
        if (turn)
        {
            int64_t axes[4], box[4];
            memcpy(axes, turn->axes, sizeof(axes));
            TRY(litryn_turn_bounds(axes, turn->place, turn->anchor, l, top, r, bottom, box));
            piece.left = box[0];
            piece.top = box[1];
            piece.right = box[2];
            piece.bottom = box[3];
        }
        else
        {
            piece.left = l;
            piece.right = r;
        }
        TRY(region(b, piece));
        at = piece_end;
    }
    *done = true;
    return LITRYN_OK;
}

/* Charged to the capture when there is one (litryn_inspection_passing_lines has none). */
#define CHARGE(b) \
    if (b) \
    { \
        TRY(charge(b)); \
    }

/* The end of line ml's regions starting at region `at` of g, by the chunk's line table when it
 * keeps one (*run set, *ran true), else by reading their lines. */
static size_t line_end(const litryn_inspection_segment *g, size_t at, size_t ml,
                       litryn_inspection_line_run *run, bool *ran)
{
    *ran = at < g->region_count && litryn_inspection_segment_line(g, at) == ml &&
           litryn_inspection_segment_line_run(g, at, run);
    if (*ran)
    {
        return run->end;
    }
    size_t end = at;
    while (end < g->region_count && litryn_inspection_segment_line(g, end) == ml)
    {
        ++end;
    }
    return end;
}

/* Whether moved line li's regions pass on from the last capture (pass_regions): when they do,
 * the segment holding them and their range there. o and in are the last display and inspection.
 * Optional h: where the last call found its line's, updated. */
static litryn_result line_passing(capture *b, const litryn_text_display_view *d,
                                  const litryn_text_display_view *o,
                                  const litryn_inspection_view *in,
                                  const litryn_inspection_reuse *u, size_t li, passing_hint *h,
                                  litryn_inspection_segment *out, size_t *out_from, size_t *out_at,
                                  size_t *out_end, bool *passes)
{
    *passes = false;
    const litryn_line_move *m = &u->lines[li];
    if (m->from >= o->line_count)
    {
        return m->from == SIZE_MAX ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t ml = m->from;
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line *line = &line_value;
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, ml);
    if (li >= UINT32_MAX || line->page >= UINT32_MAX)
    {
        return LITRYN_OK;
    }
    /* The last capture's segments of line ml's page, then the one holding the line's regions;
     * first where the last line's ended. */
    size_t lo = 0;
    size_t hi = in->segment_count;
    litryn_inspection_segment g = {0};
    size_t at = 0;
    size_t end = 0;
    bool found = false;
    size_t k = 0;
    litryn_inspection_line_run run = {0};
    bool ran = false;
    if (h && h->valid && h->line + 1 == ml && h->end < h->g.region_count &&
        litryn_inspection_segment_line(&h->g, h->end) == ml && h->g.page == was.page)
    {
        g = h->g;
        k = h->segment + 1;
        at = h->end;
        end = line_end(&g, at, ml, &run, &ran);
        found = true;
        lo = hi;
    }
    while (lo < hi)
    {
        CHARGE(b);
        const size_t mid = lo + (hi - lo) / 2;
        TRY(litryn_native_inspection_segment(u->inspection, mid, &g));
        if (g.page < was.page)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (k = found ? k : lo; k < in->segment_count && !found; ++k)
    {
        TRY(litryn_native_inspection_segment(u->inspection, k, &g));
        if (g.page != was.page)
        {
            break;
        }
        at = 0;
        end = g.region_count;
        while (at < end)
        {
            CHARGE(b);
            const size_t mid = at + (end - at) / 2;
            if (litryn_inspection_segment_line(&g, mid) < ml)
            {
                at = mid + 1;
            }
            else
            {
                end = mid;
            }
        }
        end = line_end(&g, at, ml, &run, &ran);
        found = end > at;
    }
    if (h)
    {
        *h = (passing_hint){.valid = found, .line = ml, .segment = k - 1, .end = end, .g = g};
    }
    if (!found)
    {
        return LITRYN_OK;
    }
    if (end == g.region_count && k < in->segment_count)
    {
        /* A line across two parts of its page (litryn_inspection_limits.part_regions) is built. */
        litryn_inspection_segment next;
        TRY(litryn_native_inspection_segment(u->inspection, k, &next));
        if (next.page == was.page && next.region_count &&
            litryn_inspection_segment_line(&next, 0) == ml)
        {
            return LITRYN_OK;
        }
    }
    const unsigned passable =
        1u << (unsigned)LITRYN_INSPECTION_CELL | 1u << (unsigned)LITRYN_INSPECTION_OUTLINE;
    if (ran && ((run.kinds & ~passable) || (run.targets && !(m->have & 2u)) ||
                (run.contributors && !(m->have & 1u))))
    {
        return LITRYN_OK;
    }
    for (size_t i = at; !ran && i < end; ++i)
    {
        CHARGE(b);
        const litryn_inspection_chunk_region *r = &g.regions[i];
        const unsigned kind = r->kind & 7u;
        if ((kind != (unsigned)LITRYN_INSPECTION_CELL &&
             kind != (unsigned)LITRYN_INSPECTION_OUTLINE) ||
            ((unsigned)r->kind >> 3 == (unsigned)LITRYN_INSPECTION_EDIT_TARGET &&
             !(m->have & 2u)) ||
            (r->contributor_count && !(m->have & 1u)))
        {
            return LITRYN_OK;
        }
    }
    *out = g;
    *out_from = k - 1;
    *out_at = at;
    *out_end = end;
    *passes = true;
    return LITRYN_OK;
}

/* Line li, proved moved from line m.from of the last display (litryn_line_move): its regions are
 * that line's of the last capture, each moved by the two lines' differences (cluster, line,
 * positions) and the proof's (edit target, contributor components), when every one is a cell or
 * a glyph outline (the other kinds read the page's body or a gap). They join the pending run when
 * they follow it in the same chunk moved by the same differences, else start one (emit_run).
 * *passed false: nothing added, the line is built. */
static litryn_result pass_regions(capture *b, const litryn_text_display_view *d,
                                  const litryn_inspection_reuse *u, size_t li, bool *passed)
{
    *passed = false;
    const litryn_line_move *m = &u->lines[li];
    litryn_text_display_view o;
    litryn_inspection_view in;
    litryn_inspection_work work;
    TRY(litryn_text_display_get(u->previous_display, &o));
    TRY(litryn_native_inspection_get(u->inspection, &in, &work));
    litryn_inspection_segment g = {0};
    size_t from = 0;
    size_t at = 0;
    size_t end = 0;
    bool passes = false;
    TRY(line_passing(b, d, &o, &in, u, li, &b->hint, &g, &from, &at, &end, &passes));
    if (!passes)
    {
        return LITRYN_OK;
    }
    const size_t ml = m->from;
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(&o, ml);
    const size_t dl = li - ml;
    const size_t dc = line.first_cluster - was.first_cluster;
    const size_t component = (m->have & 1u) ? m->component : 0;
    const size_t target = (m->have & 2u) ? m->target : 0;
    if (b->pending && b->run_source.chunk == g.chunk && b->run_source.regions == g.regions &&
        b->run_end == at && b->run_page == line.page && b->run_line == dl && b->run_cluster == dc &&
        b->run_component == component && b->run_target == target && b->run_x == m->inline_by &&
        b->run_y == m->block_by)
    {
        b->run_end = end;
        ++b->run_lines;
        *passed = true;
        return LITRYN_OK;
    }
    TRY(flush(b)); /* The page so far and any other run, in order before this one. */
    b->pending = true;
    b->run_source = g;
    b->run_inspection = u->inspection;
    b->run_from = from;
    b->run_first = at;
    b->run_end = end;
    b->run_lines = 1;
    b->run_page = line.page;
    b->run_line = dl;
    b->run_cluster = dc;
    b->run_component = component;
    b->run_target = target;
    b->run_x = m->inline_by;
    b->run_y = m->block_by;
    *passed = true;
    return LITRYN_OK;
}

/* Segment g (segment `from` of the last inspection) placed on page p: every number moved by the
 * differences of the two pages' first lines and clusters and the given component and target
 * differences. Shared when chunks are (its chunk referenced, unread), else copied into a chunk of
 * this capture. Its extent is checked against the two pages it maps between, as each region would
 * be. */
static litryn_result pass_segment(capture *b, const litryn_inspection_reuse *u,
                                  const litryn_inspection_segment *g, size_t from, size_t p,
                                  const litryn_glyph_geometry_page *was,
                                  const litryn_glyph_geometry_page *now, size_t components,
                                  size_t targets)
{
    const litryn_inspection_chunk_extent e = g->extent;
    if (b->share)
    {
        TRY(charge(b));
        const size_t line = g->line + e.min_line;
        if (line < was->first_line || line - was->first_line >= now->line_count ||
            (size_t)e.max_line - e.min_line >= now->line_count - (line - was->first_line) ||
            (e.has_clusters &&
             (g->cluster + e.first_cluster < was->first_cluster ||
              g->cluster + e.last_cluster - was->first_cluster >= now->cluster_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        (void)narrow(b, (size_t)g->line + e.max_line - was->first_line + now->first_line);
        (void)narrow(b, b->contributor_base + b->contributors.length + g->contributor_count);
    }
    for (size_t i = 0; !b->share && i < g->region_count; ++i)
    {
        TRY(charge(b));
        const litryn_inspection_region r = litryn_inspection_segment_region(g, i);
        if (r.line < was->first_line || r.line - was->first_line >= now->line_count ||
            (r.cluster != SIZE_MAX && (r.cluster < was->first_cluster ||
                                       r.cluster - was->first_cluster >= now->cluster_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The numbers the shared region now stands for keep the regions' 32-bit width. */
        (void)narrow(b, (size_t)r.line - was->first_line + now->first_line);
        (void)narrow(b, (size_t)r.first_contributor - g->first_contributor + b->contributor_base +
                            b->contributors.length + r.contributor_count);
    }
    TRY(flush(b));
    if (!b->share)
    {
        /* No allocator outlives both captures: the page's records again, rebased, in a chunk of
         * this capture. */
        for (size_t k = 0; k < g->contributor_count; ++k)
        {
            const size_t value = g->component + g->contributors[k] + components;
            TRY(append(b, &b->contributors, &value, 1));
        }
        for (size_t i = 0; i < g->region_count; ++i)
        {
            litryn_inspection_region r = litryn_inspection_segment_region(g, i);
            r.page = narrow(b, p);
            r.line = narrow(b, (size_t)r.line - was->first_line + now->first_line);
            if (r.cluster != SIZE_MAX)
            {
                r.cluster = r.cluster - was->first_cluster + now->first_cluster;
            }
            if (r.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
            {
                r.edit_target += targets;
            }
            r.first_contributor =
                narrow(b, (size_t)r.first_contributor - g->first_contributor + b->contributor_base);
            TRY(stage(b, &r));
        }
        return flush(b);
    }
    litryn_inspection_segment shared = *g;
    shared.page = p;
    shared.first_region = b->region_base;
    shared.first_contributor = b->contributor_base;
    /* Unsigned wraparound is defined; a base no record uses (no cluster on the page, say) may
     * wrap, every base a record uses lands on that record's new number. */
    shared.line = g->line - was->first_line + now->first_line;
    shared.cluster = g->cluster - was->first_cluster + now->first_cluster;
    shared.component = g->component + components;
    shared.target = g->target + targets;
    (void)narrow(b, p);
    TRY(litryn_vector_append(&b->segments, &shared, 1));
    TRY(litryn_vector_append(&b->sources, &u->inspection, 1));
    TRY(litryn_vector_append(&b->from, &from, 1));
    b->region_base += g->region_count;
    b->contributor_base += g->contributor_count;
    return LITRYN_OK;
}

/* Page p's regions from page q of the last capture: equal display records and semantics, so
 * equal regions once each number is moved by the difference of the two pages' bases. Each of
 * page q's segments (one, or several where lines moved onto it) passes on. */
static litryn_result copy_regions(capture *b, const litryn_text_display_view *d,
                                  const litryn_inspection_reuse *u, size_t p)
{
    const size_t q = u->pages[p];
    litryn_text_display_view o;
    litryn_inspection_view in;
    litryn_inspection_work work;
    TRY(litryn_text_display_get(u->previous_display, &o));
    TRY(litryn_native_inspection_get(u->inspection, &in, &work));
    if (q >= o.page_count || q >= in.pages)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t components = u->bases[p].component - u->previous_bases[q].component;
    const size_t targets = u->bases[p].target - u->previous_bases[q].target;
    /* Page q's first segment, if it has regions: segments are in page order. */
    const litryn_glyph_geometry_page was = litryn_text_display_page_at(&o, q);
    const litryn_glyph_geometry_page now = litryn_text_display_page_at(d, p);
    size_t lo = 0;
    size_t hi = in.segment_count;
    litryn_inspection_segment g = {0};
    while (lo < hi)
    {
        TRY(charge(b));
        const size_t mid = lo + (hi - lo) / 2;
        TRY(litryn_native_inspection_segment(u->inspection, mid, &g));
        if (g.page < q)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (size_t k = lo; k < in.segment_count; ++k)
    {
        TRY(litryn_native_inspection_segment(u->inspection, k, &g));
        if (g.page != q)
        {
            break;
        }
        TRY(pass_segment(b, u, &g, k, p, &was, &now, components, targets));
    }
    return LITRYN_OK;
}

/* The bands on lines before `end` not yet placed: each after its line's other regions (cells are
 * read in cluster order, a band read as no cluster), blank, across its line's column, read-only
 * and generated paint. */
static litryn_result place_bands(capture *b, const litryn_text_display_view *d, size_t end)
{
    for (; b->band_next < b->band_count && b->bands[b->band_next].line < end; ++b->band_next)
    {
        const litryn_inspection_band *band = &b->bands[b->band_next];
        if (!d->framed || band->line >= d->line_count || band->top >= band->bottom ||
            band->top < litryn_text_display_line_box(d, band->line).top ||
            band->bottom > litryn_text_display_line_box(d, band->line).bottom)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        b->scratch.length = 0;
        TRY(region(b, (litryn_inspection_region){
                          .left = litryn_text_display_line_box(d, band->line).left,
                          .right = litryn_text_display_line_box(d, band->line).right,
                          .top = band->top,
                          .bottom = band->bottom,
                          .page = narrow(b, litryn_text_display_line_page(d, band->line)),
                          .line = narrow(b, band->line),
                          .cluster = SIZE_MAX,
                          .kind = LITRYN_INSPECTION_BLANK,
                          .ordinary = true,
                          .edit_state = LITRYN_INSPECTION_EDIT_REPEATED}));
        if (b->band_next + 1 < b->band_count && b->bands[b->band_next + 1].line < band->line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Bands in line order. */
        }
    }
    return LITRYN_OK;
}

/* The whole line box of an empty paragraph, or of the number or label an empty body's caret stands
 * after (litryn_text_paragraph.transient): its line's one blank region, after its clusters'. With a
 * turned line's `end`, an outline: the square the first letter typed goes in, turned as that
 * letter is. */
static litryn_result caret_region(capture *b, const litryn_text_display_view *d,
                                  const litryn_evaluated_snapshot *s, size_t line_id,
                                  const litryn_text_line_end *end)
{
    const litryn_glyph_geometry_line physical = litryn_text_display_line_at(d, line_id);
    const litryn_text_paragraph *p = &s->paragraphs[physical.paragraph];
    if (p->identity.occurrence >= s->occurrence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_evaluated_occurrence *o = &s->occurrences[p->identity.occurrence];
    b->scratch.length = 0;
    if (o->component != SIZE_MAX)
    {
        TRY(append(b, &b->scratch, &o->component, 1));
    }
    size_t target =
        b->targets ? litryn_forward_paragraph_target(b->targets, physical.paragraph) : SIZE_MAX;
    litryn_inspection_edit_state state =
        o->component == SIZE_MAX ? LITRYN_INSPECTION_EDIT_NONE : LITRYN_INSPECTION_EDIT_READONLY;
    if (o->forward != SIZE_MAX &&
        s->forwards[o->forward].state == LITRYN_EVALUATED_FORWARD_REPEATED)
    {
        state = LITRYN_INSPECTION_EDIT_REPEATED;
    }
    if (target != SIZE_MAX)
    {
        state = LITRYN_INSPECTION_EDIT_TARGET;
    }
    litryn_inspection_region r = {.left = (d->framed ? litryn_text_display_line_box(d, line_id).left
                                                     : d->page_boxes[physical.page].body_left),
                                  .right =
                                      (d->framed ? litryn_text_display_line_box(d, line_id).right
                                                 : d->page_boxes[physical.page].body_right),
                                  .top = boxed_top(d, line_id, physical.block_start),
                                  .bottom = physical.block_end,
                                  .page = narrow(b, physical.page),
                                  .line = narrow(b, line_id),
                                  .cluster = SIZE_MAX,
                                  .kind = LITRYN_INSPECTION_BLANK,
                                  .ordinary = o->component == SIZE_MAX,
                                  .direct_source = direct_source(b, state, target),
                                  .edit_state = state,
                                  .edit_target = target == SIZE_MAX ? 0 : target};
    if (end)
    {
        int64_t box[4];
        TRY(litryn_turn_bounds(end->turn.axes, end->turn.place, end->turn.anchor, end->inline_at,
                               r.top, end->inline_at + (r.bottom - r.top), r.bottom, box));
        r.left = box[0];
        r.top = box[1];
        r.right = box[2];
        r.bottom = box[3];
        r.kind = LITRYN_INSPECTION_OUTLINE;
    }
    return region(b, r);
}

/* Page p's display lines [first, first + count) as the display holds their boxes, when their box
 * orders are the chunk's plus the page's base (always, unless ranking gave each line its own). */
static bool display_boxes(const litryn_text_display_view *d, size_t p, size_t first, size_t count,
                          litryn_page_lines *e)
{
    const litryn_text_display_page_lines *at = &d->page_lines[p];
    const litryn_page_line_boxes *chunk = at->chunk ? at->chunk->box_chunk : NULL;
    if (!chunk || at->first_line != first || litryn_page_line_boxes_count(chunk) != count)
    {
        return false;
    }
    const litryn_line_box *boxes = litryn_page_line_boxes_at(chunk);
    for (size_t i = 0; d->ranked_orders && i < count; ++i)
    {
        if (d->ranked_orders[first + i] != boxes[i].order + at->order)
        {
            return false;
        }
    }
    *e = (litryn_page_lines){
        .chunk = chunk, .boxes = boxes, .first_line = first, .count = count, .order = at->order};
    litryn_page_line_boxes_hold(chunk);
    return true;
}

/* Each page's exact lines' boxes, one reference each the caller's: the display's page box chunk,
 * which the display made with the page's lines; a chunk of their boxes only where ranking gave
 * each line its own order. */
static litryn_result page_line_boxes(capture *b, const litryn_text_display_view *d,
                                     litryn_text_display_reader *read, litryn_page_lines *out)
{
    if (!out)
    {
        return LITRYN_OK;
    }
    const litryn_allocator a = litryn_allocator_is_valid(b->records) ? b->records : b->allocator;
    litryn_vector scratch = {0};
    TRY(litryn_vector_init(&scratch, b->allocator, sizeof(litryn_line_box),
                           _Alignof(litryn_line_box)));
    litryn_result r = LITRYN_OK;
    for (size_t p = 0; r == LITRYN_OK && p < d->page_count; ++p)
    {
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(d, p);
        const size_t first = page.first_line;
        const size_t end = first + page.line_count;
        const size_t count =
            first >= d->exact_lines ? 0 : (end < d->exact_lines ? end : d->exact_lines) - first;
        out[p] = (litryn_page_lines){.first_line = first < d->exact_lines ? first : d->exact_lines};
        if (!count || display_boxes(d, p, first, count, &out[p]))
        {
            continue;
        }
        scratch.length = 0;
        r = litryn_vector_reserve(&scratch, count);
        litryn_line_box *boxes = scratch.data;
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            boxes[i] = litryn_text_display_read_box(read, first + i, false);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_page_line_boxes_make(a, boxes, count, &out[p]);
            out[p].first_line = first;
        }
    }
    litryn_vector_destroy(&scratch);
    return r;
}

static litryn_result build(capture *b, const litryn_text_display_view *d,
                           const litryn_evaluated_snapshot *s, const litryn_inspection_reuse *reuse,
                           litryn_native_inspection **out)
{
    litryn_text_display_reader d_read = litryn_text_display_read(d);
    for (size_t i = 0; i < s->component_count; ++i)
    {
        litryn_inspection_component c = {s->components[i].parent, s->components[i].end};
        TRY(append(b, &b->components, &c, 1));
    }
    size_t gap_cursor = 0;
    /* A pending page's lines hold no records and get no regions (PUBLISHING "Pending pages"). */
    for (size_t line_id = 0; line_id < d->exact_lines; ++line_id)
    {
        TRY(charge(b));
        TRY(place_bands(b, d, line_id));
        const litryn_glyph_geometry_line physical_value =
            litryn_text_display_read_line(&d_read, line_id);
        const litryn_glyph_geometry_line *physical = &physical_value;
        if (!litryn_text_display_line_exact(d, line_id))
        {
            /* Pending: no regions, its gaps' included. */
            while (
                b->gaps && gap_cursor < b->gaps->placements.length &&
                ((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor].line <=
                    line_id)
            {
                ++gap_cursor;
            }
            continue;
        }
        /* A page holding a band is built: the last capture's need not have it. */
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(d, physical->page);
        const bool banded = b->band_next < b->band_count &&
                            b->bands[b->band_next].line < page.first_line + page.line_count;
        if (reuse && reuse->pages[physical->page] != SIZE_MAX && line_id == page.first_line &&
            !banded)
        {
            TRY(copy_regions(b, d, reuse, physical->page));
            const size_t end = line_id + page.line_count;
            while (
                b->gaps && gap_cursor < b->gaps->placements.length &&
                ((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor].line <
                    end)
            {
                ++gap_cursor;
            }
            line_id = end - 1;
            continue;
        }
        /* A line proved moved from the last display passes its regions on. */
        if (reuse && reuse->lines && reuse->lines[line_id].from != SIZE_MAX)
        {
            bool passed = false;
            TRY(pass_regions(b, d, reuse, line_id, &passed));
            if (passed)
            {
                if (reuse->passed)
                {
                    reuse->passed[line_id] |= 1u;
                }
                continue;
            }
        }
        if (reuse && reuse->made_lines)
        {
            ++*reuse->made_lines;
        }
        if (physical->turned)
        {
            /* A line on a path or in a turned table cell: its regions
             * are outlines, each cluster's first its unturned cell turned with its glyphs
             * (litryn_glyph_turn) and bounded outward by a unit past its four corners, then its
             * glyphs' turned outlines, all with the contributors and edit target an upright
             * cell's would have (an outline, as a turned cell is no part of its line's unturned
             * box), then its empty body's caret (caret_region). A cluster with no glyph has no
             * turn and no region; a line with none holds a blank region granting nothing, so every
             * line has a region. */
            size_t regions = 0;
            while (
                b->gaps && gap_cursor < b->gaps->placements.length &&
                ((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor].line ==
                    line_id)
            {
                ++gap_cursor;
            }
            size_t turned_line = SIZE_MAX, turned_target = SIZE_MAX;
            int64_t turned_left = 0;
            for (size_t i = physical->first_cluster;
                 i < physical->first_cluster + physical->cluster_count; ++i)
            {
                TRY(charge(b));
                const litryn_text_display_page_records *records =
                    litryn_text_display_records_at(d, physical->page);
                const litryn_text_display_cluster c =
                    litryn_text_display_page_cluster(records, i - records->first_cluster);
                const litryn_glyph_geometry_cluster *g = &c.geometry;
                litryn_glyph_turn turn;
                if (g->suppressed || g->display_empty ||
                    !litryn_text_display_cluster_turn(records, &c, &turn))
                {
                    continue;
                }
                bool ordinary = false, generated = false;
                for (size_t j = c.first_mapping; j < c.first_mapping + c.mapping_count; ++j)
                {
                    generated |= litryn_text_display_mapping(d, j).origin !=
                                 LITRYN_LINE_DISCRETIONARY_ORIGINAL;
                }
                if (generated)
                {
                    b->scratch.length = 0;
                    b->edit_state = LITRYN_INSPECTION_EDIT_NONE;
                    b->edit_target = 0;
                    ordinary = true;
                }
                else
                {
                    TRY(contributors(b, s, c.logical_start, c.logical_length, &ordinary));
                }
                int64_t axes[4], box[4];
                memcpy(axes, turn.axes, sizeof(axes));
                /* Inline maths with breaks: as unturned below, its last piece on the line its one
                 * cell's outline, from its first piece there (native_edit_capture.c). */
                int64_t left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
                int64_t right = g->inline_start < g->inline_end ? g->inline_end : g->inline_start;
                const bool edited = b->edit_state == LITRYN_INSPECTION_EDIT_TARGET && b->targets &&
                                    b->edit_target < litryn_forward_target_count(b->targets);
                const litryn_forward_target held =
                    edited ? litryn_forward_target_at(b->targets, &b->near, b->edit_target)
                           : (litryn_forward_target){0};
                const litryn_forward_target *object = edited ? &held : NULL;
                const bool more =
                    object && piece_continues(records, physical, i, &c,
                                              object->logical_start + object->logical_length);
                bool pieces = false;
                TRY(piece_regions(b, s, &c,
                                  (litryn_inspection_region){
                                      .page = g->page,
                                      .line = g->line,
                                      .cluster = i,
                                      .kind = LITRYN_INSPECTION_OUTLINE,
                                      .ordinary = ordinary,
                                      .layout_generated = generated,
                                  },
                                  &turn, physical->block_start, physical->block_end, &pieces));
                if (pieces)
                {
                    ++regions;
                    continue;
                }
                const bool merged = turned_piece(b, &c, g->line, left, more, &turned_line,
                                                 &turned_target, &turned_left);
                TRY(litryn_turn_bounds(axes, turn.place, turn.anchor,
                                       merged ? turned_left : g->inline_start,
                                       physical->block_start, merged ? right : g->inline_end,
                                       physical->block_end, box));
                litryn_inspection_region r = {.left = box[0],
                                              .right = box[2],
                                              .top = box[1],
                                              .bottom = box[3],
                                              .page = g->page,
                                              .line = g->line,
                                              .cluster = i,
                                              .kind = LITRYN_INSPECTION_OUTLINE,
                                              .ordinary = ordinary,
                                              .layout_generated = generated,
                                              .direct_source =
                                                  direct_source(b, b->edit_state, b->edit_target),
                                              .edit_state = b->edit_state,
                                              .edit_target = b->edit_target};
                TRY(region(b, r));
                ++regions;
                for (size_t j = g->first_glyph; j < g->first_glyph + g->glyph_count; ++j)
                {
                    TRY(charge(b));
                    litryn_inspection_outline o;
                    TRY(outline_at(b, d, line_id, j, &o));
                    if (o.empty)
                    {
                        continue;
                    }
                    r.left = o.left;
                    r.top = o.top;
                    r.right = o.right;
                    r.bottom = o.bottom;
                    TRY(region(b, r));
                }
            }
            const litryn_text_paragraph *p = physical->paragraph < s->paragraph_count
                                                 ? &s->paragraphs[physical->paragraph]
                                                 : NULL;
            litryn_text_line_end end;
            if (p &&
                (p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY ||
                 litryn_text_paragraph_caret_line(p, physical->logical_start,
                                                  physical->logical_length)) &&
                litryn_text_display_line_end(d, line_id, &end))
            {
                TRY(caret_region(b, d, s, line_id, &end));
                ++regions;
            }
            if (!regions)
            {
                /* One unit high across its box, at its own top within the box: a turned cell's
                 * line box is its column, whose upright text a blank region over it would hide. */
                const litryn_line_box box = litryn_text_display_read_box(&d_read, line_id, false);
                const litryn_i64 top = physical->block_start < box.top ? box.top
                                       : physical->block_start >= box.bottom
                                           ? box.bottom - 1
                                           : physical->block_start;
                b->scratch.length = 0;
                TRY(region(b,
                           (litryn_inspection_region){.left = box.left,
                                                      .right = box.right,
                                                      .top = top,
                                                      .bottom = top + 1,
                                                      .page = narrow(b, physical->page),
                                                      .line = narrow(b, line_id),
                                                      .cluster = SIZE_MAX,
                                                      .kind = LITRYN_INSPECTION_BLANK,
                                                      .ordinary = true,
                                                      .edit_state = LITRYN_INSPECTION_EDIT_NONE}));
            }
            continue;
        }
        if (physical->paragraph >= s->paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph *p = &s->paragraphs[physical->paragraph];
        /* A free anchor occupies no text space. A blank hit region for it would
         * obscure the first writing line at precisely the same height. */
        if (p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY &&
            !(p->object && p->edge == LITRYN_TEXT_EDGE_FREE))
        {
            if (physical->cluster_count || physical->glyph_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(caret_region(b, d, s, line_id, NULL));
        }
        /* An empty composed hard line has a real native line box but no glyph.
         * Its adjoining break supplies provenance; geometry alone grants nothing. */
        if (p->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && !physical->logical_length &&
            !physical->cluster_count && p->logical_length)
        {
            size_t at = physical->logical_start;
            if (at < p->logical_start || at > p->logical_start + p->logical_length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t origin = at < p->logical_start + p->logical_length ? at : at - 1;
            if (origin >= s->text_length || s->text[origin] != '\n')
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            bool ordinary;
            TRY(contributors(b, s, origin, 1, &ordinary));
            litryn_inspection_region r = {
                .left = d->framed ? litryn_text_display_read_box(&d_read, line_id, false).left
                                  : d->page_boxes[physical->page].body_left,
                .right = d->framed ? litryn_text_display_read_box(&d_read, line_id, false).right
                                   : d->page_boxes[physical->page].body_right,
                .top = boxed_top(d, line_id, physical->block_start),
                .bottom = physical->block_end,
                .page = narrow(b, physical->page),
                .line = narrow(b, line_id),
                .cluster = SIZE_MAX,
                .kind = LITRYN_INSPECTION_BLANK,
                .ordinary = ordinary,
                .direct_source = direct_source(b, b->edit_state, b->edit_target),
                .edit_state = b->edit_state,
                .edit_target = b->edit_target};
            TRY(region(b, r));
        }
        /* The inline maths broken into pieces being gathered on this line: its target and left. */
        size_t piece_line = SIZE_MAX, piece_target = SIZE_MAX;
        int64_t piece_left = 0;
        for (size_t i = physical->first_cluster;
             i < physical->first_cluster + physical->cluster_count; ++i)
        {
            TRY(charge(b));
            const litryn_text_display_page_records *records =
                litryn_text_display_records_at(d, physical->page);
            const litryn_text_display_cluster c_value =
                litryn_text_display_page_cluster(records, i - records->first_cluster);
            const litryn_text_display_cluster *c = &c_value;
            const litryn_glyph_geometry_cluster *g = &c->geometry;
            if (g->suppressed || g->display_empty)
            {
                continue;
            }
            const litryn_glyph_geometry_line line_value =
                litryn_text_display_read_line(&d_read, g->line);
            const litryn_glyph_geometry_line *line = &line_value;
            bool ordinary = false, generated = false;
            for (size_t j = c->first_mapping; j < c->first_mapping + c->mapping_count; ++j)
            {
                generated |=
                    litryn_text_display_mapping(d, j).origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL;
            }
            if (generated)
            {
                b->scratch.length = 0;
                b->edit_state = LITRYN_INSPECTION_EDIT_NONE;
                b->edit_target = 0;
                ordinary = true;
            }
            else
            {
                TRY(contributors(b, s, c->logical_start, c->logical_length, &ordinary));
            }
            litryn_inspection_region r = {
                .left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end,
                .right = g->inline_start < g->inline_end ? g->inline_end : g->inline_start,
                .top = boxed_top(d, g->line, line->block_start),
                .bottom = line->block_end,
                .page = g->page,
                .line = g->line,
                .cluster = i,
                .kind = LITRYN_INSPECTION_CELL,
                .ordinary = ordinary,
                .layout_generated = generated,
                .direct_source = direct_source(b, b->edit_state, b->edit_target),
                .edit_state = b->edit_state,
                .edit_target = b->edit_target};
            bool pieces = false;
            TRY(piece_regions(b, s, c, r, NULL, r.top, r.bottom, &pieces));
            if (pieces)
            {
                continue;
            }
            /* Inline maths with breaks (math_parse.h): its clusters on each line are one cell
             * from the first of them there, its own cell where it ends and a continuation cell
             * on an earlier line (native_edit_capture.c), and so is its region. */
            bool whole_object = false;
            if (b->edit_state == LITRYN_INSPECTION_EDIT_TARGET && b->targets &&
                b->edit_target < litryn_forward_target_count(b->targets))
            {
                const litryn_forward_target held =
                    litryn_forward_target_at(b->targets, &b->near, b->edit_target);
                const litryn_forward_target *t = &held;
                whole_object = t->kind == LITRYN_FORWARD_TARGET_OBJECT &&
                               c->logical_start == t->logical_start &&
                               c->logical_length == t->logical_length;
                if (t->kind == LITRYN_FORWARD_TARGET_OBJECT &&
                    c->logical_length < t->logical_length)
                {
                    if (piece_line != g->line || piece_target != b->edit_target)
                    {
                        piece_line = g->line;
                        piece_target = b->edit_target;
                        piece_left = r.left;
                    }
                    if (!piece_continues(records, physical, i, c,
                                         t->logical_start + t->logical_length))
                    {
                        r.left = piece_left;
                        piece_line = SIZE_MAX;
                    }
                }
            }
            TRY(region_kept(b, r, whole_object));
            r.left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
            for (size_t j = g->first_glyph; j < g->first_glyph + g->glyph_count; ++j)
            {
                TRY(charge(b));
                litryn_inspection_outline o;
                TRY(outline_at(b, d, g->line, j, &o));
                if (o.empty)
                {
                    continue;
                }
                r.left = o.left;
                r.top = o.top;
                r.right = o.right;
                r.bottom = o.bottom;
                r.kind = LITRYN_INSPECTION_OUTLINE;
                TRY(region(b, r));
            }
        }
        if (physical->cluster_count &&
            litryn_text_paragraph_caret_line(p, physical->logical_start, physical->logical_length))
        {
            TRY(caret_region(b, d, s, line_id, NULL));
        }
        while (b->gaps && gap_cursor < b->gaps->placements.length &&
               ((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor].line ==
                   line_id)
        {
            TRY(charge(b));
            const litryn_native_gap_placement *g =
                &((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor++];
            if (g->left == g->right)
            {
                continue;
            }
            b->scratch.length = 0;
            TRY(append(b, &b->scratch, &g->component, 1));
            litryn_inspection_region r = {.left = g->left,
                                          .right = g->right,
                                          .top = g->top,
                                          .bottom = g->bottom,
                                          .page = narrow(b, g->page),
                                          .line = narrow(b, g->line),
                                          .cluster = SIZE_MAX,
                                          .kind = LITRYN_INSPECTION_GAP,
                                          .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                                          .edit_target = g->target};
            TRY(region(b, r));
        }
    }
    TRY(place_bands(b, d, d->exact_lines));
    for (size_t k = b->band_next; k < b->band_count; ++k)
    {
        if (d->exact_lines == d->line_count || b->bands[k].line >= d->line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A band on no line. */
        }
    }
    TRY(flush(b));
    /* The exact lines' boxes page by page, which the inspection holds (and the editing index
     * with it): a page matched to one of the last capture takes its chunk where its boxes are
     * those but for their bases. */
    litryn_page_lines *lines = NULL;
    const size_t line_pages = d->framed ? d->page_count : 0;
    if (line_pages)
    {
        if (line_pages > SIZE_MAX / sizeof(litryn_page_lines))
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_allocate(b->allocator, line_pages * sizeof(litryn_page_lines),
                            _Alignof(litryn_page_lines), (void **)&lines));
        memset(lines, 0, line_pages * sizeof(litryn_page_lines));
    }
    litryn_result made = page_line_boxes(b, d, &d_read, lines);
    litryn_inspection_descriptors q = {
        .identity = {d->publication, d->resource_namespace, s->identity.evaluation,
                     s->identity.source_id.value, s->identity.revision, s->identity.source_length},
        .pages = d->page_count,
        .page_boxes = d->page_boxes,
        .framed = d->framed,
        .page_lines = lines,
        /* A pending page's lines are left out (PUBLISHING "Pending pages"). */
        .lines = d->exact_lines,
        .clusters = d->exact_clusters,
        .components = b->components.data,
        .component_count = b->components.length,
        .region_count = b->region_base,
        .contributor_count = b->contributor_base,
        .edit_target_count = b->targets ? litryn_forward_target_count(b->targets) : 0};
    litryn_inspection_limits limits = b->limits;
    made = made == LITRYN_OK && (b->storage >= limits.storage_bytes || b->too_wide)
               ? LITRYN_ERROR_LIMIT
               : made;
    limits.storage_bytes -= made == LITRYN_OK ? b->storage : 0;
    /* The inspection references the page chunks, the last capture's shared ones among them; the
     * capture's own references go when it ends. */
    made = made == LITRYN_OK ? litryn_native_inspection_assemble(b->allocator, &q, b->segments.data,
                                                                 b->sources.data, b->from.data,
                                                                 b->segments.length, limits, out)
                             : made;
    for (size_t p = 0; p < line_pages; ++p)
    {
        litryn_page_line_boxes_drop(lines[p].chunk);
    }
    litryn_deallocate(b->allocator, lines, line_pages * sizeof(litryn_page_lines),
                      _Alignof(litryn_page_lines));
    return made;
}

litryn_result litryn_inspection_passing_lines(const litryn_inspection_reuse *u, bool *passes,
                                              size_t line_count)
{
    if (!u || !u->display || !passes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    TRY(litryn_text_display_get(u->display, &d));
    if (line_count != d.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memset(passes, 0, line_count * sizeof(bool));
    if (!u->lines || !u->previous_display || !u->inspection)
    {
        return LITRYN_OK;
    }
    litryn_text_display_view o;
    litryn_inspection_view in;
    litryn_inspection_work work;
    TRY(litryn_text_display_get(u->previous_display, &o));
    TRY(litryn_native_inspection_get(u->inspection, &in, &work));
    passing_hint hint = {0};
    for (size_t li = 0; li < d.exact_lines; ++li)
    {
        litryn_inspection_segment g;
        size_t from;
        size_t at;
        size_t end;
        if (u->lines[li].from != SIZE_MAX && litryn_text_display_line_exact(&d, li))
        {
            TRY(line_passing(NULL, &d, &o, &in, u, li, &hint, &g, &from, &at, &end, &passes[li]));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_inspection_capture_bands(
    litryn_allocator a, litryn_allocator records, const litryn_render_frame *frame,
    const litryn_inspection_outline *outlines, size_t count, const litryn_vector *outline_lines,
    const litryn_forward_targets *targets, const litryn_native_gap_placements *gaps,
    const litryn_inspection_reuse *reuse, const litryn_inspection_band *bands, size_t band_count,
    litryn_inspection_limits limits, litryn_native_inspection **out, size_t *capture_visits)
{
    if (!out || !frame || (!outlines && count) || !limits.records || !limits.storage_bytes ||
        !limits.query_visits || (band_count && !bands))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    if ((reuse &&
         (!reuse->pages || !reuse->bases || !reuse->previous_bases || !reuse->previous_display ||
          !reuse->inspection || reuse->display != litryn_render_frame_display(frame))) ||
        (gaps && (!targets || gaps->frame != frame)) ||
        (outline_lines ? count > d.draw_count || outline_lines->length != d.exact_lines ||
                             outline_lines->element_size != sizeof(litryn_u32)
                       : count != d.draw_count) ||
        (targets && (targets->view != litryn_render_frame_semantics(frame) ||
                     targets->mapping_count != s.mapping_count)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool share = litryn_allocator_is_valid(records);
    capture b = {.allocator = a,
                 .records = share ? records : a,
                 .share = share,
                 .limits = limits,
                 .targets = targets,
                 .gaps = gaps,
                 .bands = bands,
                 .band_count = band_count,
                 .staged_cluster = SIZE_MAX,
                 .outlines = outlines,
                 .outline_count = count,
                 .outline_lines = outline_lines ? outline_lines->data : NULL,
                 .lines_held = outline_lines != NULL};
    /* Building visits each cluster, draw, mapping and component a bounded number of times, so its
     * budget grows with them (DEVELOPMENT "No artificial limits"); one query's bound alone would
     * refuse a large story. */
    size_t inputs = 1;
    const size_t counts[] = {d.cluster_count, d.draw_count, s.mapping_count, s.component_count};
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i)
    {
        inputs = counts[i] > SIZE_MAX - inputs ? SIZE_MAX : inputs + counts[i];
    }
    const size_t scaled = inputs > SIZE_MAX / 64 ? SIZE_MAX : inputs * 64;
    b.construction = scaled > limits.query_visits ? scaled : limits.query_visits;
    TRY(litryn_vector_init(&b.regions, a, sizeof(litryn_inspection_region),
                           _Alignof(litryn_inspection_region)));
    TRY(litryn_vector_init(&b.contributors, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b.components, a, sizeof(litryn_inspection_component),
                           _Alignof(litryn_inspection_component)));
    TRY(litryn_vector_init(&b.scratch, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b.segments, a, sizeof(litryn_inspection_segment),
                           _Alignof(litryn_inspection_segment)));
    TRY(litryn_vector_init(&b.built, a, sizeof(const litryn_inspection_chunk *),
                           _Alignof(const litryn_inspection_chunk *)));
    TRY(litryn_vector_init(&b.sources, a, sizeof(const litryn_native_inspection *),
                           _Alignof(const litryn_native_inspection *)));
    TRY(litryn_vector_init(&b.from, a, sizeof(size_t), _Alignof(size_t)));
    const litryn_result status = build(&b, &d, &s, reuse, out);
    const litryn_inspection_chunk *const *built = b.built.data;
    for (size_t i = 0; i < b.built.length; ++i)
    {
        litryn_inspection_chunk_release(built[i]);
    }
    litryn_vector_destroy(&b.built);
    litryn_vector_destroy(&b.segments);
    litryn_vector_destroy(&b.sources);
    litryn_vector_destroy(&b.from);
    litryn_vector_destroy(&b.regions);
    litryn_vector_destroy(&b.contributors);
    litryn_vector_destroy(&b.components);
    litryn_vector_destroy(&b.scratch);
    if (status == LITRYN_OK && capture_visits)
    {
        *capture_visits = b.visits;
    }
    return status;
}
