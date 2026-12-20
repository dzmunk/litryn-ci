#include "native_edit_capture.h"
#include "turn_map.h"
#include "unicode_word.h"
#include "utf8.h"
#include <stdlib.h>
#include <string.h>
#include <utf8proc.h>

/* A turned cell's bend while cells are captured. */
typedef struct bent_cell
{
    size_t cell;
    litryn_native_edit_bend bend;
} bent_cell;

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* Consecutive edges usually fall in the same item and mapping: the item the last search found
 * starts the next one, and the last fragment read is kept. Both only skip work. */
typedef struct boundary_cache
{
    size_t item, chunk; /* The last item found, and a chunk cursor near it. */
    bool fragment;
    litryn_authored_handle text;
    size_t index;
    litryn_authored_text_fragment value;
} boundary_cache;

/* Visits for `count` reads, against the cap. */
/* A line's top in its framed box: a column's first line raised by a first baseline
 * (`first-baseline`) reaches above its column, whose cells stop at its top. */
/* The grapheme boundaries of a line's displayed text [start, end), found once for the line that
 * asks: marks[i] is 1 where one stands at start + i (its start, a line starting at one). A text
 * that does not decode has its every scalar start marked: no cluster joins across it. */
typedef struct grapheme_marks
{
    litryn_vector marks;
    size_t line;
} grapheme_marks;

static litryn_result grapheme_boundary(const litryn_evaluated_snapshot *s, grapheme_marks *g,
                                       size_t line, size_t start, size_t end, size_t at,
                                       size_t *visits, size_t cap, bool *out)
{
    *out = true;
    if (at <= start || at >= end || end > s->text_length)
    {
        return LITRYN_OK;
    }
    if (g->line != line)
    {
        const size_t n = end - start + 1;
        if (n > cap - *visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *visits += n;
        g->marks.length = 0;
        litryn_result r = litryn_vector_reserve(&g->marks, n);
        if (r != LITRYN_OK)
        {
            return r;
        }
        unsigned char *m = g->marks.data;
        memset(m, 0, n);
        utf8proc_int32_t previous = 0, state = 0;
        bool have = false;
        litryn_utf8_decoder decoder = {.valid = true};
        size_t first = 0;
        for (size_t i = 0; i < n - 1; ++i)
        {
            if (decoder.have == 0)
            {
                first = i;
            }
            if (!litryn_utf8_decode_byte(&decoder, s->text[start + i]))
            {
                if (!decoder.valid)
                {
                    decoder = (litryn_utf8_decoder){.valid = true};
                    have = false;
                    state = 0;
                    m[first] = 1;
                    m[i] = 1;
                }
                continue;
            }
            const utf8proc_int32_t scalar = (utf8proc_int32_t)litryn_utf8_decoded_scalar(&decoder);
            m[first] = !have || utf8proc_grapheme_break_stateful(previous, scalar, &state);
            previous = scalar;
            have = true;
        }
        m[n - 1] = 1;
        g->marks.length = n;
        g->line = line;
    }
    *out = ((const unsigned char *)g->marks.data)[at - start] != 0;
    return LITRYN_OK;
}

static int64_t framed_top(const litryn_text_display_view *d, size_t line, int64_t top)
{
    return d->framed && top < litryn_text_display_line_box(d, line).top
               ? litryn_text_display_line_box(d, line).top
               : top;
}

static litryn_result spend(size_t *visits, size_t cap, size_t count)
{
    if (count > cap - *visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *visits += count;
    return LITRYN_OK;
}

/* Query only mappings intersecting this edge's contributing logical unit. Full
 * target admission already validated UTF-8, contiguous clean source and scope. */
static litryn_result boundary(const litryn_evaluated_snapshot *s,
                              const litryn_forward_targets *targets,
                              const litryn_authored_result *authored, size_t target, size_t logical,
                              bool after, size_t *visits, size_t cap, boundary_cache *cache,
                              litryn_native_edit_source *out, bool *found)
{
    bool have = false;
    size_t position = 0;
    size_t at = cache->chunk;
    /* The first item not before this edge, from the last edge's. */
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(
        &s->records, &at, after ? LITRYN_TEXT_ITEM_ENDS_AT_OR_PAST : LITRYN_TEXT_ITEM_ENDS_PAST,
        logical, cache->item, &probes);
    TRY(spend(visits, cap, probes));
    cache->item = lo;
    size_t mapped = at, hint = 0;
    for (size_t i = lo; i < s->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(s, &at, i);
        if (item.logical_start > logical)
        {
            break;
        }
        const litryn_text_item *t = &item;
        for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
        {
            if ((*visits)++ == cap)
            {
                return LITRYN_ERROR_LIMIT;
            }
            const litryn_text_mapping mapping = litryn_text_mapping_at(&s->records, &mapped, j);
            const litryn_text_mapping *m = &mapping;
            if (!m->logical_length || logical < m->logical_start ||
                logical > m->logical_start + m->logical_length ||
                (after && logical == m->logical_start) ||
                (!after && logical == m->logical_start + m->logical_length))
            {
                continue;
            }
            if (litryn_forward_mapping_target(targets, &hint, j) != target)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_forward_target held = litryn_forward_target_at(targets, &hint, target);
            const litryn_forward_target *object = &held;
            if (object->kind == LITRYN_FORWARD_TARGET_OBJECT)
            {
                /* An inline object (LANGUAGE §5), or a field's generated label: its
                 * construct's two ends, nothing inside. */
                const size_t end = object->logical_start + object->logical_length;
                const size_t pos = logical == object->logical_start
                                       ? object->marker_origin.start
                                       : object->marker_origin.start + object->marker_origin.length;
                if (logical != object->logical_start && logical != end)
                {
                    *found = false;
                    return LITRYN_OK;
                }
                if (!have || (after ? pos > position : pos < position))
                {
                    position = pos;
                }
                have = true;
                continue;
            }
            if (!cache->fragment || cache->text.index != m->text.index ||
                cache->index != m->fragment_index)
            {
                TRY(litryn_authored_result_text_fragment(authored, m->text, m->fragment_index,
                                                         &cache->value));
                cache->fragment = true;
                cache->text = m->text;
                cache->index = m->fragment_index;
            }
            const litryn_authored_text_fragment f = cache->value;
            size_t pos;
            if (logical == m->logical_start)
            {
                pos = m->origin.start;
            }
            else if (logical == m->logical_start + m->logical_length)
            {
                pos = m->origin.start + m->origin.length;
            }
            else if ((f.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
                      f.kind == LITRYN_AUTHORED_TEXT_VERBATIM) &&
                     m->logical_length == m->origin.length && (s->text[logical] & 0xc0u) != 0x80u)
            {
                pos = m->origin.start + logical - m->logical_start;
            }
            else
            {
                *found = false;
                return LITRYN_OK;
            }
            if (!have || (after ? pos > position : pos < position))
            {
                position = pos;
            }
            have = true;
        }
    }
    *found = have;
    if (have)
    {
        *out = (litryn_native_edit_source){position, after ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                           : LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    }
    return LITRYN_OK;
}

static litryn_result target_at(const litryn_evaluated_snapshot *s,
                               const litryn_forward_targets *targets, size_t start, size_t length,
                               size_t *visits, size_t limit, size_t *out)
{
    size_t id = SIZE_MAX;
    bool seen = false;
    size_t at = 0;
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(&s->records, &at, LITRYN_TEXT_ITEM_ENDS_PAST, start,
                                              SIZE_MAX, &probes);
    TRY(spend(visits, limit, probes));
    size_t mapped = 0, hint = 0;
    for (size_t i = lo; i < s->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(s, &at, i);
        if (item.logical_start >= start + length)
        {
            break;
        }
        const litryn_text_item *t = &item;
        for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
        {
            if ((*visits)++ == limit)
            {
                return LITRYN_ERROR_LIMIT;
            }
            const litryn_text_mapping mapping = litryn_text_mapping_at(&s->records, &mapped, j);
            const litryn_text_mapping *m = &mapping;
            if (!m->logical_length || m->logical_start >= start + length ||
                m->logical_start + m->logical_length <= start)
            {
                continue;
            }
            size_t value = litryn_forward_mapping_target(targets, &hint, j);
            if (value == SIZE_MAX || (seen && value != id))
            {
                *out = SIZE_MAX;
                return LITRYN_OK;
            }
            id = value;
            seen = true;
        }
    }
    *out = id;
    return LITRYN_OK;
}

/* Only authored hard-break items may bridge a missing paint interval. The
 * following placed cell supplies placement, never a caret for the break itself. */
static litryn_result preceding_break(const litryn_evaluated_snapshot *s, size_t end, size_t *visits,
                                     size_t limit, size_t *start)
{
    size_t cursor = 0;
    size_t probes = 0;
    size_t lo = litryn_text_item_search(&s->records, &cursor, LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST,
                                        end, SIZE_MAX, &probes);
    TRY(spend(visits, limit, probes));
    size_t at = end;
    while (lo)
    {
        if ((*visits)++ == limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_text_item previous = litryn_evaluated_item_at(s, &cursor, --lo);
        const litryn_text_item *item = &previous;
        if (!item->logical_length)
        {
            continue;
        }
        if (item->kind != LITRYN_TEXT_ITEM_HARD_BREAK ||
            item->logical_start + item->logical_length != at)
        {
            break;
        }
        at = item->logical_start;
        break; /* Empty hard lines own separate stops and separate break coverage. */
    }
    *start = at;
    return LITRYN_OK;
}

/* Pair noninteractive break coverage with exactly one following placed cell.
 * Each empty hard line owns its own singleton, so adjacent breaks never overlap. */
static litryn_result append_break(const litryn_evaluated_snapshot *s,
                                  const litryn_forward_targets *targets,
                                  const litryn_native_edit_cell *cell, size_t *visits, size_t limit,
                                  litryn_vector *cells, litryn_vector *sources)
{
    size_t start = cell->start;
    size_t owner = SIZE_MAX;
    const unsigned char *t = s->text;
    const size_t at = cell->start;
    if (at && t[at - 1] == '\n')
    {
        TRY(preceding_break(s, cell->start, visits, limit, &start));
    }
    else if (at >= 3 && t[at - 3] == 0xe2 && t[at - 2] == 0x80 &&
             (t[at - 1] == 0xa8 || t[at - 1] == 0xa9))
    {
        /* A line or paragraph separator the text holds ends its line and shows nothing: the
         * break it makes is bridged as a hard break's, so a range over it is whole. */
        const litryn_native_edit_cell *last =
            cells->length ? (const litryn_native_edit_cell *)cells->data + cells->length - 1 : NULL;
        if (!last || last->start + last->length <= at - 3)
        {
            start = at - 3;
        }
    }
    if (start == cell->start)
    {
        return LITRYN_OK;
    }
    TRY(target_at(s, targets, start, cell->start - start, visits, limit, &owner));
    if (owner != cell->target)
    {
        return LITRYN_OK;
    }
    litryn_native_edit_cell bridge = *cell;
    bridge.cluster = SIZE_MAX;
    bridge.start = start;
    if (cell->start - start >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT; /* Past the cells' 32-bit width. */
    }
    bridge.length = (litryn_u32)(cell->start - start);
    bridge.right = bridge.left;
    bridge.rtl = false;
    bridge.suppressed = true;
    bridge.bent = false; /* It has no stops: a turned line's break is not bent with its text. */
    bridge.kind = LITRYN_NATIVE_EDIT_SOURCE_BREAK;
    const litryn_native_edit_source none[2] = {{SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                                               {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    TRY(litryn_vector_append(cells, &bridge, 1));
    return litryn_vector_append(sources, none, 2);
}

/* One allocation: this header, then the stops. */
struct litryn_native_edit_source_chunk
{
    litryn_allocator allocator;
    size_t references, bytes, count;
};

#define SOURCE_HEAD \
    ((sizeof(litryn_native_edit_source_chunk) + _Alignof(litryn_native_edit_source) - 1) / \
     _Alignof(litryn_native_edit_source) * _Alignof(litryn_native_edit_source))

static void source_chunk_release(const litryn_native_edit_source_chunk *c)
{
    if (c)
    {
        /* Only the count changes after a chunk is built; the stops never do. */
        litryn_native_edit_source_chunk *m = (litryn_native_edit_source_chunk *)(void *)c;
        if (!--m->references)
        {
            litryn_deallocate(m->allocator, m, m->bytes, _Alignof(litryn_native_edit_source_chunk));
        }
    }
}

/* Stops [0, n) as a new chunk with one reference, placed as segment *out (its first left to the
 * caller): positions relative to the smallest, the segment's base. */
static litryn_result source_chunk_make(litryn_allocator a, const litryn_native_edit_source *stops,
                                       size_t n, litryn_native_edit_source_segment *out)
{
    if (n > (SIZE_MAX - SOURCE_HEAD) / sizeof(litryn_native_edit_source))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t bytes = SOURCE_HEAD + n * sizeof(litryn_native_edit_source);
    litryn_native_edit_source_chunk *c = NULL;
    TRY(litryn_allocate(a, bytes, _Alignof(litryn_native_edit_source_chunk), (void **)&c));
    *c = (litryn_native_edit_source_chunk){
        .allocator = a, .references = 1, .bytes = bytes, .count = n};
    litryn_native_edit_source *kept =
        (litryn_native_edit_source *)(void *)((unsigned char *)c + SOURCE_HEAD);
    size_t base = SIZE_MAX;
    for (size_t i = 0; i < n; ++i)
    {
        base = stops[i].position < base ? stops[i].position : base;
    }
    base = base == SIZE_MAX ? 0 : base;
    for (size_t i = 0; i < n; ++i)
    {
        kept[i] = (litryn_native_edit_source){
            stops[i].position == SIZE_MAX ? SIZE_MAX : stops[i].position - base, stops[i].affinity};
    }
    *out = (litryn_native_edit_source_segment){.chunk = c, .stops = kept, .count = n, .base = base};
    return LITRYN_OK;
}

void litryn_native_edit_capture_destroy(litryn_native_edit_capture *v)
{
    if (v)
    {
        litryn_native_edit_destroy(v->geometry);
        const litryn_native_edit_source_segment *g = v->source_segments.data;
        for (size_t k = 0; k < v->source_segments.length; ++k)
        {
            source_chunk_release(g[k].chunk);
        }
        litryn_vector_destroy(&v->source_segments);
        *v = (litryn_native_edit_capture){0};
    }
}

/* Whether two edit captures hold equal cells and stop sources on the pages x's display `d` makes
 * exact (NULL: every page, and as many of each), x holding none on another page: cells run in page
 * order, each with its two stops. */
bool litryn_native_edit_captures_equal(const litryn_native_edit_capture *x,
                                       const litryn_native_edit_capture *y,
                                       const litryn_text_display_view *view)
{
    litryn_native_edit_view a;
    litryn_native_edit_view b;
    if (litryn_native_edit_get(x->geometry, &a) != LITRYN_OK ||
        litryn_native_edit_get(y->geometry, &b) != LITRYN_OK || a.count > b.count ||
        (!view && a.count != b.count) || x->stop_count != 2 * a.count ||
        y->stop_count != 2 * b.count)
    {
        return false;
    }
    /* Each side read through its own segments: a shared chunk is compared like any other. */
    litryn_native_edit_reader xr = {.index = x->geometry};
    litryn_native_edit_reader yr = {.index = y->geometry};
    litryn_native_edit_source_reader xs = {.capture = x};
    litryn_native_edit_source_reader ys = {.capture = y};
    size_t i = 0;
    for (size_t k = 0; k < b.count; ++k)
    {
        litryn_native_edit_cell cx;
        litryn_native_edit_cell cy;
        if (litryn_native_edit_read(&yr, k, &cy) != LITRYN_OK)
        {
            return false;
        }
        if (view && !litryn_text_display_page_exact(view, cy.page))
        {
            continue;
        }
        if (i == a.count || litryn_native_edit_read(&xr, i, &cx) != LITRYN_OK)
        {
            return false;
        }
        const litryn_native_edit_cell *c = &cx;
        const litryn_native_edit_cell *d = &cy;
        if (c->target != d->target || c->page != d->page || c->line != d->line ||
            c->cluster != d->cluster || c->start != d->start || c->length != d->length ||
            c->left != d->left || c->top != d->top || c->right != d->right ||
            c->bottom != d->bottom || c->rtl != d->rtl || c->suppressed != d->suppressed ||
            c->kind != d->kind || c->singleton_right != d->singleton_right ||
            c->continued != d->continued || c->opening != d->opening ||
            c->joined_before != d->joined_before || c->joined_after != d->joined_after ||
            c->navigation_group != d->navigation_group ||
            c->logical_before_word != d->logical_before_word ||
            c->logical_after_word != d->logical_after_word || c->units != d->units)
        {
            return false;
        }
        for (size_t e = 0; e < 2; ++e)
        {
            litryn_native_edit_source p;
            litryn_native_edit_source q;
            if (litryn_native_edit_source_read(&xs, 2 * i + e, &p) != LITRYN_OK ||
                litryn_native_edit_source_read(&ys, 2 * k + e, &q) != LITRYN_OK ||
                p.position != q.position || p.affinity != q.affinity)
            {
                return false;
            }
        }
        ++i;
    }
    if (i != a.count || view || !a.framed)
    {
        return i == a.count && a.framed == b.framed;
    }
    /* And their line boxes, each side read page by page (a taken page chunk like any other). */
    if (!b.framed || a.pages != b.pages || a.lines != b.lines)
    {
        return false;
    }
    size_t xp = 0;
    size_t yp = 0;
    for (size_t l = 0; l < a.lines; ++l)
    {
        litryn_line_box p;
        litryn_line_box q;
        if (litryn_native_edit_line_box(x->geometry, l, &xp, &p) != LITRYN_OK ||
            litryn_native_edit_line_box(y->geometry, l, &yp, &q) != LITRYN_OK ||
            !litryn_line_box_equal(p, q))
        {
            return false;
        }
    }
    return true;
}

/* The capture's stop sources as it makes them: the stops of the lines it builds on a page are
 * staged, then kept as one chunk when the page ends or a placed run follows; a passed page's or
 * moved line's are the parts of its last capture's segments that hold them, placed. */
typedef struct source_builder
{
    litryn_allocator chunks; /* Makes the chunks: the records allocator when valid. */
    litryn_vector staged;    /* litryn_native_edit_source: the line being built's stops. */
    litryn_vector segments;  /* Placed and made segments, in stop order. */
    size_t stops;            /* Stops so far. */
    size_t kept;             /* Segments placed from the last capture's chunks. */
} source_builder;

/* Ends the staged run, if it has stops, as a new chunk's segment. */
static litryn_result source_cut(source_builder *b)
{
    if (!b->staged.length)
    {
        return LITRYN_OK;
    }
    litryn_native_edit_source_segment made;
    TRY(litryn_vector_reserve(&b->segments, b->segments.length + 1));
    TRY(source_chunk_make(b->chunks, b->staged.data, b->staged.length, &made));
    made.first = b->stops;
    TRY(litryn_vector_append(&b->segments, &made, 1)); /* Reserved: cannot fail. */
    b->stops += b->staged.length;
    b->staged.length = 0;
    return LITRYN_OK;
}

/* Whether two allocators are one. */
static bool same_allocator(litryn_allocator x, litryn_allocator y)
{
    return x.user == y.user && x.allocate == y.allocate && x.deallocate == y.deallocate;
}

/* Stops [first, first + count) of the last capture, its positions moved by delta: the parts of
 * its segments that cover the range placed (each chunk referenced once more), when they all are
 * in `share`; else its stops staged. */
static litryn_result source_pass(source_builder *b, const litryn_native_edit_capture *was,
                                 size_t first, size_t count, size_t delta, litryn_allocator share)
{
    TRY(source_cut(b));
    const litryn_native_edit_source_segment *g = was->source_segments.data;
    const size_t n = was->source_segments.length;
    /* The segment holding stop `first`: the last starting at or before it. */
    size_t lo = 0;
    size_t hi = n;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (g[mid].first <= first)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const size_t start = lo ? lo - 1 : 0;
    size_t end = start;
    size_t covered = 0;
    while (litryn_allocator_is_valid(share) && end < n && covered < count &&
           g[end].first <= first + covered && first + covered - g[end].first < g[end].count &&
           same_allocator(g[end].chunk->allocator, share))
    {
        const size_t at = first + covered - g[end].first;
        const size_t part =
            g[end].count - at < count - covered ? g[end].count - at : count - covered;
        covered += part;
        ++end;
    }
    if (covered == count && count)
    {
        TRY(litryn_vector_reserve(&b->segments, b->segments.length + (end - start)));
        covered = 0;
        for (size_t k = start; k < end; ++k)
        {
            const size_t at = first + covered - g[k].first;
            const size_t part =
                g[k].count - at < count - covered ? g[k].count - at : count - covered;
            /* Modular: the base moves by delta, every position it places with it. */
            const litryn_native_edit_source_segment placed = {.chunk = g[k].chunk,
                                                              .stops = g[k].stops + at,
                                                              .first = b->stops,
                                                              .count = part,
                                                              .base = g[k].base + delta};
            TRY(litryn_vector_append(&b->segments, &placed, 1)); /* Reserved. */
            ++((litryn_native_edit_source_chunk *)(void *)g[k].chunk)->references;
            b->stops += part;
            covered += part;
            ++b->kept;
        }
        return LITRYN_OK;
    }
    litryn_native_edit_source_reader r = {.capture = was};
    for (size_t i = 0; i < count; ++i)
    {
        litryn_native_edit_source s;
        TRY(litryn_native_edit_source_read(&r, first + i, &s));
        if (s.position != SIZE_MAX)
        {
            s.position += delta;
        }
        TRY(litryn_vector_append(&b->staged, &s, 1));
    }
    return LITRYN_OK;
}

/* The capture's segments, the last line's cut. On failure every chunk the builder holds is
 * released by source_destroy. */
static litryn_result source_finish(source_builder *b, litryn_native_edit_capture *v)
{
    const litryn_result r = source_cut(b);
    if (r == LITRYN_OK)
    {
        v->source_segments = b->segments;
        v->stop_count = b->stops;
        v->sources_kept = b->kept;
        b->segments = (litryn_vector){0};
    }
    return r;
}

/* Releases what the builder holds (after source_finish, nothing). */
static void source_destroy(source_builder *b)
{
    const litryn_native_edit_source_segment *g = b->segments.data;
    for (size_t k = 0; k < b->segments.length; ++k)
    {
        source_chunk_release(g[k].chunk);
    }
    litryn_vector_destroy(&b->segments);
    litryn_vector_destroy(&b->staged);
}

static size_t cells_in(const litryn_native_edit *index)
{
    litryn_native_edit_view view;
    return litryn_native_edit_get(index, &view) == LITRYN_OK ? view.count : SIZE_MAX;
}

/* Bytes the capture's source chunks and segments hold. */
static size_t source_bytes(const litryn_native_edit_capture *v)
{
    size_t bytes = v->source_segments.capacity * sizeof(litryn_native_edit_source_segment);
    const litryn_native_edit_source_segment *g = v->source_segments.data;
    for (size_t k = 0; k < v->source_segments.length; ++k)
    {
        bytes += SOURCE_HEAD + g[k].count * sizeof(litryn_native_edit_source);
    }
    return bytes;
}

typedef struct word_target
{
    size_t target, first, end, covered;
    bool valid;
} word_target;

/* A cell by its key, its target or its paragraph: sorted, the cells of each key run together. */
typedef struct cell_key
{
    size_t key, cell;
} cell_key;

static int cell_key_order(const void *x, const void *y)
{
    const cell_key *a = x;
    const cell_key *b = y;
    if (a->key != b->key)
    {
        return a->key < b->key ? -1 : 1;
    }
    return a->cell < b->cell ? -1 : a->cell > b->cell;
}

/* The keys in order: cells usually come by target and paragraph already, then they are left. */
static void cell_keys_sort(cell_key *keys, size_t n)
{
    for (size_t i = 1; i < n; ++i)
    {
        if (cell_key_order(&keys[i - 1], &keys[i]) > 0)
        {
            qsort(keys, n, sizeof(*keys), cell_key_order);
            return;
        }
    }
}

/* Whether the word and sentence edges of a capture made with reuse read only the targets its cells
 * hold and the paragraphs holding those, not every target and mapping of the text: the targets name
 * the first each chunk made (chunk i holding paragraph i and the records before it), and the cells
 * are few against the targets and mappings. A capture from nothing reads them all, and so checks
 * this one. */
static bool sparse_edges(const litryn_evaluated_snapshot *s, const litryn_forward_targets *targets,
                         size_t cells)
{
    return s->records.chunk_count && s->records.chunk_count == s->paragraph_count + 1 &&
           targets->chunked && targets->spine->count == s->records.chunk_count &&
           cells < (litryn_forward_target_count(targets) + s->mapping_count) / 4;
}

/* The chunk whose mappings made target `id`: the last whose first target is at or before it. */
static size_t target_chunk(const litryn_forward_targets *targets, size_t id)
{
    size_t lo = 0;
    size_t hi = targets->spine->count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_forward_chunk_first(targets, mid) <= id)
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

/* The first target starting at or after `at`: targets run in the order of the mappings that made
 * them, and those start in logical order. */
static size_t target_from(const litryn_forward_targets *targets, size_t at, size_t *visits)
{
    size_t hint = 0;
    size_t lo = 0;
    size_t hi = litryn_forward_target_count(targets);
    while (lo < hi)
    {
        ++*visits;
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_forward_target_at(targets, &hint, mid).logical_start < at)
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

/* A mapping of target t read into its state: its text must go on from what the target's earlier
 * mappings covered, within the target and the text. */
static void cover(word_target *state, const litryn_forward_target *t, const litryn_text_mapping *m,
                  size_t text_length)
{
    if (!m->logical_length)
    {
        return;
    }
    if (m->logical_start < t->logical_start || m->logical_start > state->covered ||
        m->logical_start > text_length || m->logical_length > text_length - m->logical_start ||
        m->logical_start + m->logical_length > t->logical_start + t->logical_length)
    {
        state->valid = false;
    }
    else if (m->logical_start + m->logical_length > state->covered)
    {
        state->covered = m->logical_start + m->logical_length;
    }
}

/* Temporary buckets index cells by independently captured target. One mapping
 * pass certifies contiguous final coverage; one UTF-8 pass per eligible target.
 * The source-side target owner is never exposed to the detached word query. */
/* A cell's 32-bit index or length (litryn_native_edit_cell): at or past UINT32_MAX it sets *wide,
 * and the capture is refused (LITRYN_ERROR_LIMIT) instead of keeping a truncated cell. */
static litryn_u32 to32(size_t value, bool *wide)
{
    if (value >= UINT32_MAX)
    {
        *wide = true;
        return 0;
    }
    return (litryn_u32)value;
}

/* Classifies the line-feed segments of one valid target text that hold a cell needing its edges
 * (marked 1 at its bytes' edges in mark, relative to the target), into edges at the same offsets,
 * and marks every classified position 2. A segment ends before a line feed, and before a carriage
 * return joined to it, since no word boundary falls inside that pair; edges never depend on text
 * beyond a line feed, so each segment classified alone gives what the whole text gives. */
static litryn_result classify_segments(const unsigned char *text, size_t length,
                                       unsigned char *edges, unsigned char *mark, size_t limit,
                                       litryn_unicode_word_work *work)
{
    size_t start = 0;
    while (start <= length)
    {
        const unsigned char *feed =
            start < length ? memchr(text + start, '\n', length - start) : NULL;
        size_t end = feed ? (size_t)(feed - text) : length;
        if (end > start && text[end - 1] == '\r' && feed)
        {
            --end;
        }
        bool wanted = false;
        for (size_t i = start; i <= end && !wanted; ++i)
        {
            wanted = mark[i] == 1;
        }
        if (wanted)
        {
            litryn_unicode_word_work measured;
            if (work->visits >= limit)
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_unicode_word_classify(text + start, end - start, edges + start,
                                             length + 1 - start, SIZE_MAX, limit - work->visits,
                                             &measured));
            work->bytes += measured.bytes;
            work->scalars += measured.scalars;
            work->boundaries += measured.boundaries;
            work->visits += measured.visits;
            memset(mark + start, 2, end - start + 1);
        }
        if (!feed)
        {
            break;
        }
        start = (size_t)(feed - text) + 1;
    }
    return LITRYN_OK;
}

/* A copied cell's edges changed: its line is compared again (clean), and a line passed on from the
 * last capture is no longer that line's (litryn_inspection_reuse.passed), so its records are
 * written afresh rather than taken by proof. */
static void edges_changed(bool *clean, unsigned char *passed, size_t line)
{
    if (clean)
    {
        clean[line] = false;
    }
    if (passed)
    {
        passed[line] &= (unsigned char)~2u;
    }
}

static litryn_result annotate_words(litryn_allocator allocator,
                                    const litryn_evaluated_snapshot *snapshot,
                                    const litryn_forward_targets *targets, litryn_vector *cells,
                                    const bool *kept_lines, bool *clean, unsigned char *passed,
                                    bool sparse, size_t storage_limit, size_t visit_limit,
                                    litryn_unicode_word_work *out, bool *complete, size_t *read)
{
    *complete = true;
    *read = 0;
    const size_t count = litryn_forward_target_count(targets);
    const size_t n = cells->length;
    size_t hint = 0;
    litryn_native_edit_cell *c = cells->data;
    /* No accessible cells means no word edges, even when source authority has
     * admitted nonempty Text targets. Keep the empty case out of bucket
     * construction: every path below now owns a nonempty ordering array. */
    if (!n)
    {
        *out = (litryn_unicode_word_work){0};
        return LITRYN_OK;
    }
    litryn_unicode_word_work work = {0};
    litryn_result result = LITRYN_OK;
    word_target *states = NULL;
    size_t *order = NULL;
    unsigned char *edges = NULL;
    unsigned char *mark = NULL;
    /* Sparse: the cells by target, so each target they hold is one state; else every target. */
    cell_key *keys = NULL;
    size_t slots = count;
    if (sparse)
    {
        if (n > storage_limit / sizeof(cell_key) || n > visit_limit / 8)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_allocate(allocator, n * sizeof(*keys), _Alignof(cell_key), (void **)&keys));
        for (size_t i = 0; i < n; ++i)
        {
            keys[i] = (cell_key){c[i].target, i};
        }
        cell_keys_sort(keys, n);
        slots = 0;
        for (size_t i = 0; i < n; ++i)
        {
            slots += !i || keys[i].key != keys[i - 1].key;
        }
        work.visits += 2 * n;
    }
    const size_t keyed = keys ? n * sizeof(*keys) : 0;
    size_t largest = 0;
    size_t total = 0;
    for (size_t k = 0, i = 0; k < slots; ++k)
    {
        size_t id = k;
        if (keys)
        {
            id = keys[i].key;
            while (i < n && keys[i].key == id)
            {
                ++i;
            }
        }
        if (work.visits == visit_limit)
        {
            result = LITRYN_ERROR_LIMIT;
            goto done;
        }
        ++work.visits;
        const litryn_forward_target target = litryn_forward_target_at(targets, &hint, id);
        if (target.kind != LITRYN_FORWARD_TARGET_TEXT)
        {
            continue;
        }
        if (target.logical_start > snapshot->text_length ||
            target.logical_length > snapshot->text_length - target.logical_start)
        {
            *out = work;
            *complete = false;
            goto done; /* Invalid classification cannot revoke ordinary editing. */
        }
        total += target.logical_length;
        if (target.logical_length > largest)
        {
            largest = target.logical_length;
        }
    }
    if (!largest)
    {
        *out = work;
        goto done;
    }
    if (slots > (storage_limit - keyed) / sizeof(word_target) ||
        n > (storage_limit - keyed - slots * sizeof(word_target)) / sizeof(size_t))
    {
        result = LITRYN_ERROR_LIMIT;
        goto done;
    }
    const size_t retained = keyed + slots * sizeof(word_target) + n * sizeof(size_t);
    if (largest + 1 > storage_limit - retained || slots > visit_limit / 8 || n > visit_limit / 8 ||
        (!keys && snapshot->mapping_count > visit_limit / 8) || total > visit_limit / 96 ||
        slots > visit_limit / 96 - total)
    {
        result = LITRYN_ERROR_LIMIT;
        goto done;
    }
    result = litryn_allocate(allocator, slots * sizeof(*states), _Alignof(word_target),
                             (void **)&states);
    if (result == LITRYN_OK)
    {
        result = litryn_allocate(allocator, n * sizeof(*order), _Alignof(size_t), (void **)&order);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_allocate(allocator, largest + 1, 1, (void **)&edges);
    }
    /* A cell is copied from the last capture exactly when its page matched one of it. */
    if (result == LITRYN_OK && kept_lines)
    {
        result = litryn_allocate(allocator, largest + 1, 1, (void **)&mark);
    }
    if (result == LITRYN_OK && keys)
    {
        /* Each held target's cells, in cell order. */
        for (size_t i = 0, k = 0; i < n; ++i)
        {
            if (!i || keys[i].key != keys[i - 1].key)
            {
                const litryn_forward_target at =
                    litryn_forward_target_at(targets, &hint, keys[i].key);
                states[k++] = (word_target){.target = keys[i].key,
                                            .first = i,
                                            .end = i,
                                            .covered = at.logical_start,
                                            .valid = at.kind == LITRYN_FORWARD_TARGET_TEXT};
            }
            order[i] = keys[i].cell;
            ++states[k - 1].end;
        }
        /* A target's mappings follow the one that made it, in its chunk (chunk_targets), and
         * start before its end: mappings start in logical order. */
        for (size_t k = 0; k < slots && result == LITRYN_OK; ++k)
        {
            word_target *state = &states[k];
            const litryn_forward_target own =
                litryn_forward_target_at(targets, &hint, state->target);
            const size_t end = own.logical_start + own.logical_length;
            size_t mapped = 0;
            for (size_t i = snapshot->records.chunks[target_chunk(targets, state->target)].mapping;
                 i < snapshot->mapping_count; ++i)
            {
                if (++work.visits >= visit_limit)
                {
                    result = LITRYN_ERROR_LIMIT;
                    break;
                }
                const litryn_text_mapping m =
                    litryn_text_mapping_at(&snapshot->records, &mapped, i);
                if (m.logical_start >= end)
                {
                    break;
                }
                if (litryn_forward_mapping_target(targets, &hint, i) == state->target)
                {
                    cover(state, &own, &m, snapshot->text_length);
                }
            }
        }
    }
    else if (result == LITRYN_OK)
    {
        for (size_t i = 0; i < count; ++i)
        {
            const litryn_forward_target at = litryn_forward_target_at(targets, &hint, i);
            states[i] = (word_target){.target = i,
                                      .covered = at.logical_start,
                                      .valid = at.kind == LITRYN_FORWARD_TARGET_TEXT};
            ++work.visits;
        }
        for (size_t i = 0; i < n; ++i)
        {
            ++states[c[i].target].end;
            ++work.visits;
        }
        size_t cursor = 0;
        for (size_t i = 0; i < count; ++i)
        {
            size_t held = states[i].end;
            states[i].first = cursor;
            states[i].end = cursor;
            cursor += held;
            ++work.visits;
        }
        for (size_t i = 0; i < n; ++i)
        {
            order[states[c[i].target].end++] = i;
            ++work.visits;
        }
        size_t mapped = 0;
        for (size_t i = 0; i < snapshot->mapping_count; ++i)
        {
            ++work.visits;
            size_t id = litryn_forward_mapping_target(targets, &hint, i);
            /* A target with no cell here takes no edges: its mappings go unread. */
            if (id == SIZE_MAX || id >= count || states[id].first == states[id].end)
            {
                continue;
            }
            const litryn_text_mapping mapping =
                litryn_text_mapping_at(&snapshot->records, &mapped, i);
            const litryn_forward_target own = litryn_forward_target_at(targets, &hint, id);
            cover(&states[id], &own, &mapping, snapshot->text_length);
        }
    }
    if (result == LITRYN_OK)
    {
        *read = slots;
        for (size_t k = 0; k < slots && result == LITRYN_OK; ++k)
        {
            ++work.visits;
            const word_target *state = &states[k];
            const size_t id = state->target;
            const litryn_forward_target own = litryn_forward_target_at(targets, &hint, id);
            if (!state->valid || state->first == state->end ||
                state->covered != own.logical_start + own.logical_length)
            {
                /* Only a text target's cells take edges; one skipped leaves them unclassified. */
                *complete &= state->first == state->end || own.kind != LITRYN_FORWARD_TARGET_TEXT;
                continue;
            }
            if (work.visits >= visit_limit)
            {
                result = LITRYN_ERROR_LIMIT;
                break;
            }
            const unsigned char *text = snapshot->text + own.logical_start;
            const size_t length = own.logical_length;
            /* With cells copied from the last capture, which keep their edges, only the segments
             * holding a new cell are classified; the whole target is still checked first, so an
             * invalid one gets no edges, exactly as when classified at once. */
            bool fresh = false;
            for (size_t i = state->first; kept_lines && i < state->end && !fresh; ++i)
            {
                fresh = !kept_lines[c[order[i]].line];
            }
            if (kept_lines)
            {
                if (!fresh)
                {
                    continue;
                }
                if (!litryn_unicode_word_valid(text, length, &work.visits))
                {
                    *complete = false;
                    continue;
                }
                memset(mark, 0, length + 1);
                for (size_t i = state->first; i < state->end; ++i)
                {
                    const litryn_native_edit_cell *cell = &c[order[i]];
                    if (!kept_lines[cell->line] && cell->start >= own.logical_start &&
                        cell->start - own.logical_start <= length &&
                        cell->length <= length - (cell->start - own.logical_start))
                    {
                        mark[cell->start - own.logical_start] = 1;
                        mark[cell->start - own.logical_start + cell->length] = 1;
                    }
                }
                result = classify_segments(text, length, edges, mark, visit_limit, &work);
                if (result != LITRYN_OK)
                {
                    break;
                }
            }
            else
            {
                litryn_unicode_word_work measured;
                result = litryn_unicode_word_classify(text, length, edges, largest + 1, SIZE_MAX,
                                                      visit_limit - work.visits, &measured);
                if (result == LITRYN_ERROR_INVALID_ARGUMENT)
                {
                    result = LITRYN_OK;
                    *complete = false;
                    continue;
                }
                if (result != LITRYN_OK)
                {
                    break;
                }
                work.bytes += measured.bytes;
                work.scalars += measured.scalars;
                work.boundaries += measured.boundaries;
                work.visits += measured.visits;
            }
            for (size_t i = state->first; i < state->end; ++i)
            {
                ++work.visits;
                litryn_native_edit_cell *cell = &c[order[i]];
                if (cell->suppressed || cell->continuation ||
                    cell->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                    cell->start < own.logical_start ||
                    cell->start - own.logical_start > own.logical_length ||
                    cell->length > own.logical_length - (cell->start - own.logical_start))
                {
                    continue;
                }
                size_t before = cell->start - own.logical_start;
                if (kept_lines && (mark[before] != 2 || mark[before + cell->length] != 2))
                {
                    continue; /* Copied, in a segment no new cell touches: its edges stand. */
                }
                /* A grapheme's junction with the next text holds no stop and so no edge. */
                const litryn_native_word_edge edge_before =
                    cell->joined_before ? LITRYN_NATIVE_WORD_NONE
                                        : (litryn_native_word_edge)((edges[before] >> 1) & 3u);
                const litryn_native_word_edge edge_after =
                    cell->joined_after
                        ? LITRYN_NATIVE_WORD_NONE
                        : (litryn_native_word_edge)((edges[before + cell->length] >> 1) & 3u);
                if (cell->logical_before_word != edge_before ||
                    cell->logical_after_word != edge_after)
                {
                    edges_changed(clean, passed, cell->line);
                }
                cell->logical_before_word = edge_before;
                cell->logical_after_word = edge_after;
            }
        }
        if (work.visits > visit_limit)
        {
            result = LITRYN_ERROR_LIMIT;
        }
    }
done:
    litryn_deallocate(allocator, edges, largest + 1, 1);
    litryn_deallocate(allocator, mark, kept_lines ? largest + 1 : 0, 1);
    litryn_deallocate(allocator, order, n * sizeof(*order), _Alignof(size_t));
    litryn_deallocate(allocator, states, slots * sizeof(*states), _Alignof(word_target));
    litryn_deallocate(allocator, keys, keyed, _Alignof(cell_key));
    if (result == LITRYN_OK)
    {
        *out = work;
    }
    return result;
}

/* The paragraph of the snapshot holding a text of `start` and `length`: SIZE_MAX when none does. */
static size_t paragraph_of(const litryn_evaluated_snapshot *snapshot, size_t start, size_t length,
                           size_t *visits)
{
    size_t lo = 0;
    size_t hi = snapshot->paragraph_count;
    while (lo < hi)
    {
        ++*visits;
        const size_t mid = lo + (hi - lo) / 2;
        if (snapshot->paragraphs[mid].logical_start <= start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        return SIZE_MAX;
    }
    const litryn_text_paragraph *p = &snapshot->paragraphs[lo - 1];
    return start - p->logical_start <= p->logical_length &&
                   length <= p->logical_length - (start - p->logical_start)
               ? lo - 1
               : SIZE_MAX;
}

/* A paragraph's text: from its first byte in a text target to past its last, the spaces at either
 * end (which the layout may suppress) left out; low above high when it has none. */
typedef struct paragraph_text
{
    size_t low, high;
} paragraph_text;

static bool blank_byte(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* The text target's part of its paragraph's text. */
static void paragraph_text_add(paragraph_text *p, const litryn_evaluated_snapshot *snapshot,
                               const litryn_forward_target *t)
{
    size_t low = t->logical_start;
    size_t high = t->logical_start + t->logical_length;
    while (low < high && blank_byte(snapshot->text[low]))
    {
        ++low;
    }
    while (high > low && blank_byte(snapshot->text[high - 1]))
    {
        --high;
    }
    if (low < high)
    {
        p->low = low < p->low ? low : p->low;
        p->high = high > p->high ? high : p->high;
    }
}

/* [*low, *high], the targets of the cells made, widened to every text target of the paragraphs from
 * the first holding one of them to the last: a paragraph's edges and sentences are read from all
 * its text, which a note, an object or a span parts into several targets. Sparse (sparse_edges),
 * only the targets starting in those paragraphs are read. */
static litryn_result paragraph_targets(const litryn_evaluated_snapshot *snapshot,
                                       const litryn_forward_targets *targets,
                                       const litryn_native_edit_cell *made, size_t count,
                                       bool sparse, size_t visit_limit, size_t *visits, size_t *low,
                                       size_t *high)
{
    size_t hint = 0;
    size_t first = SIZE_MAX;
    size_t last = 0;
    size_t read = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t target = made[i].target;
        if (target == read || target >= litryn_forward_target_count(targets))
        {
            continue;
        }
        read = target;
        const litryn_forward_target t = litryn_forward_target_at(targets, &hint, target);
        const size_t p = t.kind == LITRYN_FORWARD_TARGET_TEXT
                             ? paragraph_of(snapshot, t.logical_start, t.logical_length, visits)
                             : SIZE_MAX;
        first = p < first ? p : first;
        last = p != SIZE_MAX && p > last ? p : last;
    }
    if (first == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_text_paragraph *from = &snapshot->paragraphs[first];
    const litryn_text_paragraph *to = &snapshot->paragraphs[last];
    const size_t end = to->logical_start + to->logical_length;
    for (size_t i = sparse ? target_from(targets, from->logical_start, visits) : 0;
         i < litryn_forward_target_count(targets) &&
         (!sparse || litryn_forward_target_at(targets, &hint, i).logical_start <= end);
         ++i)
    {
        if (++*visits >= visit_limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_forward_target t = litryn_forward_target_at(targets, &hint, i);
        if (t.kind == LITRYN_FORWARD_TARGET_TEXT && t.logical_start >= from->logical_start &&
            t.logical_start <= end)
        {
            *low = i < *low ? i : *low;
            *high = i > *high ? i : *high;
        }
    }
    return LITRYN_OK;
}

/* Paragraph g's text cells (c[order[from, to)]) take their sentence and paragraph edges, its text
 * lying from text.low to text.high (annotate_units); edges holds at least g's length plus one. */
static litryn_result paragraph_units(const litryn_evaluated_snapshot *snapshot,
                                     const litryn_text_paragraph *g, paragraph_text text,
                                     litryn_native_edit_cell *c, const size_t *order, size_t from,
                                     size_t to, const bool *kept_lines, bool *clean,
                                     unsigned char *passed, unsigned char *edges, size_t capacity,
                                     size_t visit_limit, size_t *work)
{
    bool fresh = !kept_lines;
    size_t low = SIZE_MAX;
    size_t high = 0;
    for (size_t i = from; i < to; ++i)
    {
        ++*work;
        const litryn_native_edit_cell *k = &c[order[i]];
        fresh |= kept_lines && !kept_lines[k->line];
        low = k->start < low ? k->start : low;
        high = k->start + k->length > high ? k->start + k->length : high;
    }
    const bool starts = low <= text.low;
    const bool ends = high >= text.high;
    /* Text without cells, which may have changed, can stand beyond its own sentence edges. */
    fresh |= !starts || !ends;
    for (size_t i = from; i < to && !fresh; ++i)
    {
        ++*work;
        const litryn_native_edit_cell *k = &c[order[i]];
        fresh = ((k->units & LITRYN_NATIVE_PARAGRAPH_BEFORE) != 0) != (starts && k->start == low) ||
                ((k->units & LITRYN_NATIVE_PARAGRAPH_AFTER) != 0) !=
                    (ends && k->start + k->length == high);
    }
    if (from == to || !fresh)
    {
        return LITRYN_OK;
    }
    memset(edges, 0, g->logical_length + 1);
    litryn_unicode_word_work measured = {0};
    if (*work >= visit_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result r =
        litryn_unicode_sentence_classify(snapshot->text + g->logical_start, g->logical_length,
                                         edges, capacity, SIZE_MAX, visit_limit - *work, &measured);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        r = LITRYN_OK; /* Not strict UTF-8: the paragraph's own edges alone. */
    }
    *work += measured.visits;
    for (size_t i = from; r == LITRYN_OK && i < to; ++i)
    {
        ++*work;
        litryn_native_edit_cell *k = &c[order[i]];
        const size_t at = k->start - g->logical_start; /* Its target lies in the paragraph. */
        const unsigned char units =
            (unsigned char)((at <= g->logical_length && !k->joined_before &&
                                     (edges[at] & LITRYN_SENTENCE_BOUNDARY)
                                 ? LITRYN_NATIVE_SENTENCE_BEFORE
                                 : 0) |
                            (at + k->length <= g->logical_length && !k->joined_after &&
                                     (edges[at + k->length] & LITRYN_SENTENCE_BOUNDARY)
                                 ? LITRYN_NATIVE_SENTENCE_AFTER
                                 : 0) |
                            (starts && k->start == low
                                 ? LITRYN_NATIVE_PARAGRAPH_BEFORE | LITRYN_NATIVE_SENTENCE_BEFORE
                                 : 0) |
                            (ends && k->start + k->length == high
                                 ? LITRYN_NATIVE_PARAGRAPH_AFTER | LITRYN_NATIVE_SENTENCE_AFTER
                                 : 0));
        if (k->units != units)
        {
            edges_changed(clean, passed, k->line);
            k->units = units;
        }
    }
    return r == LITRYN_OK && *work > visit_limit ? LITRYN_ERROR_LIMIT : r;
}

/* annotate_units over every target and paragraph of the text. */
static litryn_result whole_units(litryn_allocator allocator,
                                 const litryn_evaluated_snapshot *snapshot,
                                 const litryn_forward_targets *targets, litryn_vector *cells,
                                 const bool *kept_lines, bool *clean, unsigned char *passed,
                                 size_t storage_limit, size_t visit_limit, size_t *visits,
                                 size_t *read)
{
    const size_t count = litryn_forward_target_count(targets);
    const size_t paragraphs = snapshot->paragraph_count;
    size_t hint = 0;
    litryn_native_edit_cell *c = cells->data;
    /* A paragraph's slot in `first` and its text. */
    const size_t slots = 1 + sizeof(paragraph_text) / sizeof(size_t);
    if (count > storage_limit / sizeof(size_t) ||
        paragraphs + 1 > (storage_limit / sizeof(size_t) - count) / slots ||
        cells->length > storage_limit / sizeof(size_t) - count - slots * (paragraphs + 1) ||
        count > visit_limit / 8 || cells->length > visit_limit / 8 || paragraphs > visit_limit / 8)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t *owner = NULL;
    size_t *first = NULL;
    size_t *order = NULL;
    paragraph_text *text = NULL;
    unsigned char *edges = NULL;
    size_t largest = 0;
    size_t work = 0;
    *read = count;
    litryn_result r =
        litryn_allocate(allocator, count * sizeof(size_t), _Alignof(size_t), (void **)&owner);
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(allocator, (paragraphs + 1) * sizeof(size_t), _Alignof(size_t),
                            (void **)&first);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(allocator, cells->length * sizeof(size_t), _Alignof(size_t),
                            (void **)&order);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(allocator, paragraphs * sizeof(*text), _Alignof(paragraph_text),
                            (void **)&text);
    }
    if (r == LITRYN_OK)
    {
        for (size_t p = 0; p < paragraphs; ++p)
        {
            text[p] = (paragraph_text){SIZE_MAX, 0};
        }
        /* Each text target's paragraph; then the cells bucketed by paragraph, in cell order. */
        for (size_t i = 0; i < count; ++i)
        {
            const litryn_forward_target t = litryn_forward_target_at(targets, &hint, i);
            owner[i] = t.kind == LITRYN_FORWARD_TARGET_TEXT
                           ? paragraph_of(snapshot, t.logical_start, t.logical_length, &work)
                           : SIZE_MAX;
            if (owner[i] != SIZE_MAX)
            {
                paragraph_text_add(&text[owner[i]], snapshot, &t);
            }
        }
        memset(first, 0, (paragraphs + 1) * sizeof(size_t));
        for (size_t i = 0; i < cells->length; ++i)
        {
            ++work;
            const size_t p = c[i].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c[i].suppressed &&
                                     !c[i].continuation && c[i].target < count
                                 ? owner[c[i].target]
                                 : SIZE_MAX;
            if (p != SIZE_MAX)
            {
                ++first[p + 1];
            }
            else if (c[i].units)
            {
                edges_changed(clean, passed, c[i].line);
                c[i].units = 0;
            }
        }
        for (size_t p = 0; p < paragraphs; ++p)
        {
            ++work;
            if (first[p + 1] && snapshot->paragraphs[p].logical_length > largest)
            {
                largest = snapshot->paragraphs[p].logical_length;
            }
            first[p + 1] += first[p];
        }
        for (size_t i = 0; i < cells->length; ++i)
        {
            ++work;
            if (c[i].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c[i].suppressed &&
                !c[i].continuation && c[i].target < count && owner[c[i].target] != SIZE_MAX)
            {
                order[first[owner[c[i].target]]++] = i;
            }
        }
        /* first[p] is now paragraph p's end: its start is the one before it. */
        r = largest + 1 > storage_limit -
                              (count + slots * (paragraphs + 1) + cells->length) * sizeof(size_t)
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(allocator, largest + 1, 1, (void **)&edges);
    }
    for (size_t p = 0; r == LITRYN_OK && p < paragraphs; ++p)
    {
        r = paragraph_units(snapshot, &snapshot->paragraphs[p], text[p], c, order,
                            p ? first[p - 1] : 0, first[p], kept_lines, clean, passed, edges,
                            largest + 1, visit_limit, &work);
    }
    litryn_deallocate(allocator, edges, edges ? largest + 1 : 0, 1);
    litryn_deallocate(allocator, text, text ? paragraphs * sizeof(*text) : 0,
                      _Alignof(paragraph_text));
    litryn_deallocate(allocator, order, order ? cells->length * sizeof(size_t) : 0,
                      _Alignof(size_t));
    litryn_deallocate(allocator, first, first ? (paragraphs + 1) * sizeof(size_t) : 0,
                      _Alignof(size_t));
    litryn_deallocate(allocator, owner, owner ? count * sizeof(size_t) : 0, _Alignof(size_t));
    *visits = work;
    return r;
}

/* annotate_units over the paragraphs holding a cell and the targets starting in them alone. */
static litryn_result sparse_units(litryn_allocator allocator,
                                  const litryn_evaluated_snapshot *snapshot,
                                  const litryn_forward_targets *targets, litryn_vector *cells,
                                  const bool *kept_lines, bool *clean, unsigned char *passed,
                                  size_t storage_limit, size_t visit_limit, size_t *visits,
                                  size_t *read)
{
    const size_t count = litryn_forward_target_count(targets);
    const size_t n = cells->length;
    size_t hint = 0;
    litryn_native_edit_cell *c = cells->data;
    if (n > storage_limit / (sizeof(cell_key) + sizeof(size_t)) || n > visit_limit / 8)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t retained = n * (sizeof(cell_key) + sizeof(size_t));
    cell_key *keys = NULL;
    size_t *order = NULL;
    unsigned char *edges = NULL;
    size_t held = 0;
    size_t largest = 0;
    size_t work = 0;
    litryn_result r =
        litryn_allocate(allocator, n * sizeof(*keys), _Alignof(cell_key), (void **)&keys);
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(allocator, n * sizeof(*order), _Alignof(size_t), (void **)&order);
    }
    if (r == LITRYN_OK)
    {
        /* Each text cell keyed by its target's paragraph, as whole_units buckets them. */
        size_t keyed_target = SIZE_MAX;
        size_t keyed_paragraph = SIZE_MAX;
        for (size_t i = 0; i < n; ++i)
        {
            ++work;
            size_t p = SIZE_MAX;
            if (c[i].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c[i].suppressed &&
                !c[i].continuation && c[i].target < count)
            {
                if (c[i].target != keyed_target)
                {
                    const litryn_forward_target k =
                        litryn_forward_target_at(targets, &hint, c[i].target);
                    keyed_target = c[i].target;
                    keyed_paragraph =
                        k.kind == LITRYN_FORWARD_TARGET_TEXT
                            ? paragraph_of(snapshot, k.logical_start, k.logical_length, &work)
                            : SIZE_MAX;
                }
                p = keyed_paragraph;
            }
            if (p != SIZE_MAX)
            {
                keys[held++] = (cell_key){p, i};
            }
            else if (c[i].units)
            {
                edges_changed(clean, passed, c[i].line);
                c[i].units = 0;
            }
        }
        cell_keys_sort(keys, held);
        for (size_t i = 0; i < held; ++i)
        {
            ++work;
            order[i] = keys[i].cell;
            const size_t length = snapshot->paragraphs[keys[i].key].logical_length;
            largest = length > largest ? length : largest;
        }
        r = largest + 1 > storage_limit - retained
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(allocator, largest + 1, 1, (void **)&edges);
    }
    for (size_t i = 0; r == LITRYN_OK && i < held;)
    {
        const size_t p = keys[i].key;
        size_t to = i;
        while (to < held && keys[to].key == p)
        {
            ++to;
        }
        /* The paragraph's text: its text targets, each starting within it (paragraph_of). */
        const litryn_text_paragraph *g = &snapshot->paragraphs[p];
        paragraph_text text = {SIZE_MAX, 0};
        for (size_t k = target_from(targets, g->logical_start, &work);
             k < count && litryn_forward_target_at(targets, &hint, k).logical_start <=
                              g->logical_start + g->logical_length;
             ++k)
        {
            ++work;
            ++*read;
            const litryn_forward_target t = litryn_forward_target_at(targets, &hint, k);
            if (t.kind == LITRYN_FORWARD_TARGET_TEXT &&
                paragraph_of(snapshot, t.logical_start, t.logical_length, &work) == p)
            {
                paragraph_text_add(&text, snapshot, &t);
            }
        }
        r = work >= visit_limit
                ? LITRYN_ERROR_LIMIT
                : paragraph_units(snapshot, g, text, c, order, i, to, kept_lines, clean, passed,
                                  edges, largest + 1, visit_limit, &work);
        i = to;
    }
    litryn_deallocate(allocator, edges, edges ? largest + 1 : 0, 1);
    litryn_deallocate(allocator, order, n * sizeof(*order), _Alignof(size_t));
    litryn_deallocate(allocator, keys, n * sizeof(*keys), _Alignof(cell_key));
    *visits = work;
    return r;
}

/* Each text cell's sentence and paragraph edges (litryn_native_edit_cell.units): the UAX29
 * sentence boundaries of its paragraph's text at its logical start and end, and whether it is
 * its paragraph's first or last text cell, none of the paragraph's text lying before or after it
 * (text past its frames or on a pending page has no cell), where a sentence begins or ends too.
 * With copied cells (kept_lines), only the paragraphs holding a new cell, or whose ends now stand
 * elsewhere, are read again, their every cell taking its edges anew; the others' edges stand. A
 * paragraph whose text is not strict UTF-8 has its paragraph edges alone. Sparse
 * (sparse_edges), only the paragraphs holding a cell and their targets are read; *read counts the
 * targets read. */
static litryn_result annotate_units(litryn_allocator allocator,
                                    const litryn_evaluated_snapshot *snapshot,
                                    const litryn_forward_targets *targets, litryn_vector *cells,
                                    const bool *kept_lines, bool *clean, unsigned char *passed,
                                    bool sparse, size_t storage_limit, size_t visit_limit,
                                    size_t *visits, size_t *read)
{
    *visits = 0;
    *read = 0;
    if (!cells->length || !snapshot->paragraph_count)
    {
        return LITRYN_OK;
    }
    return sparse ? sparse_units(allocator, snapshot, targets, cells, kept_lines, clean, passed,
                                 storage_limit, visit_limit, visits, read)
                  : whole_units(allocator, snapshot, targets, cells, kept_lines, clean, passed,
                                storage_limit, visit_limit, visits, read);
}

/* Where an empty line's caret stands: the origin native layout gave it, so alignment and indent
 * apply as they do to any other line. The line's box still takes the clicks. */
static litryn_i64 blank_caret(const litryn_text_display_view *d,
                              const litryn_glyph_geometry_line *line, size_t id)
{
    const litryn_i64 left =
        d->framed ? litryn_text_display_line_box(d, id).left : d->page_boxes[line->page].body_left;
    const litryn_i64 right = d->framed ? litryn_text_display_line_box(d, id).right
                                       : d->page_boxes[line->page].body_right;
    return line->inline_origin < left    ? left
           : line->inline_origin > right ? right
                                         : line->inline_origin;
}

/* Where the first letter typed after a line's number or label stands: its last cluster's end. */
static litryn_i64 label_end(const litryn_text_display_view *d,
                            const litryn_glyph_geometry_line *line, size_t id)
{
    const litryn_text_display_page_records *shown = &d->record_store[line->page];
    const litryn_text_display_cluster last = litryn_text_display_page_cluster(
        shown, line->first_cluster + line->cluster_count - 1 - shown->first_cluster);
    litryn_glyph_geometry_line ended = *line;
    ended.inline_origin = last.geometry.inline_end;
    return blank_caret(d, &ended, id);
}

/* An empty line's one cell and its sources, upright or bent at a turned line's `end`, where it
 * spans the square the first letter typed goes in rather than its line's box, which is not
 * turned. */
static litryn_result empty_cell(litryn_native_edit_cell cell, const litryn_text_line_end *end,
                                const litryn_native_edit_source edges[2], litryn_vector *cells,
                                litryn_vector *bends, litryn_vector *sources)
{
    if (end)
    {
        const litryn_glyph_turn *turn = &end->turn;
        bent_cell kept = {.cell = cells->length,
                          .bend = {.place = {turn->place[0], turn->place[1]},
                                   .anchor = {turn->anchor[0], turn->anchor[1]}}};
        memcpy(kept.bend.axes, turn->axes, sizeof(kept.bend.axes));
        TRY(litryn_vector_append(bends, &kept, 1));
        cell.bent = true;
        cell.left = end->inline_at;
        cell.right = cell.left + (cell.bottom - cell.top);
    }
    TRY(litryn_vector_append(cells, &cell, 1));
    return litryn_vector_append(sources, edges, 2);
}

/* The one cell of the line an empty paragraph, or an empty body, holds the caret on. */
static litryn_result caret_cell(const litryn_text_display_view *d,
                                const litryn_forward_targets *targets,
                                const litryn_text_paragraph *p, size_t line_id, litryn_i64 left,
                                const litryn_text_line_end *end, bool *too_wide,
                                litryn_vector *cells, litryn_vector *bends, litryn_vector *sources)
{
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(d, line_id);
    const size_t target = litryn_forward_paragraph_target(targets, line.paragraph);
    if (target == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_forward_target held = litryn_forward_target_at(targets, NULL, target);
    const litryn_forward_target *t = &held;
    const litryn_native_edit_cell cell = {
        .target = target,
        .page = to32(line.page, too_wide),
        .line = to32(line_id, too_wide),
        .cluster = SIZE_MAX,
        .start = p->logical_start + p->logical_length,
        .left = left,
        .right = d->framed ? litryn_text_display_line_box(d, line_id).right
                           : d->page_boxes[line.page].body_right,
        .top = framed_top(d, line_id, line.block_start),
        .bottom = line.block_end,
        .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH};
    /* The odd slot is padding, with no source position or authority. */
    const litryn_native_edit_source edges[2] = {
        {t->marker_origin.start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    return empty_cell(cell, end, edges, cells, bends, sources);
}

/* The first region past page p, from *region on: regions are in page order, one inspection
 * segment for each page with regions. A page passed through reads none of its own. */
static litryn_result regions_after(litryn_inspection_reader *r, size_t region_count, size_t p,
                                   size_t *region)
{
    if (*region >= region_count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_inspection_reader_seek(r, *region, false));
    const litryn_inspection_segment *g = r->segments;
    size_t lo = (size_t)(r->regions - g);
    size_t hi = r->segment_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (g[mid].page <= p)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == r->segment_count)
    {
        *region = region_count;
    }
    else if (g[lo].first_region > *region)
    {
        *region = g[lo].first_region;
    }
    return LITRYN_OK;
}

/* The last index's segments of page q, [*first, *end): segments are in line order, so a page's
 * are consecutive. */
static litryn_result page_range(const litryn_native_edit *index, size_t q, size_t *visits,
                                size_t limit, size_t *first, size_t *end)
{
    litryn_native_edit_view v;
    TRY(litryn_native_edit_get(index, &v));
    size_t lo = 0;
    size_t hi = v.segment_count;
    litryn_native_edit_segment g = {0};
    while (lo < hi)
    {
        if ((*visits)++ == limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const size_t mid = lo + (hi - lo) / 2;
        TRY(litryn_native_edit_segment_get(index, mid, &g));
        if (g.page < q)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    size_t k = lo;
    while (k < v.segment_count)
    {
        TRY(litryn_native_edit_segment_get(index, k, &g));
        if (g.page != q)
        {
            break;
        }
        ++k;
    }
    *first = lo;
    *end = k;
    return LITRYN_OK;
}

/* Page p's cells and their stop sources from page q of the last capture, rebased. Their word edges
 * stand when the last capture classified every target (annotate_words classifies again only the
 * segments a new cell shares); otherwise they are cleared and classified with the rest. */
static litryn_result copy_cells(const litryn_text_display_view *d, const litryn_inspection_reuse *u,
                                size_t p, size_t *visits, size_t limit, litryn_vector *cells,
                                source_builder *sources, litryn_allocator share, bool *clean)
{
    const size_t q = u->pages[p];
    litryn_text_display_view o;
    litryn_native_edit_view was_cells;
    TRY(litryn_text_display_get(u->previous_display, &o));
    TRY(litryn_native_edit_get(u->interaction->geometry, &was_cells));
    if (q >= o.page_count || u->interaction->stop_count != 2 * was_cells.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_glyph_geometry_page *now = &d->page_store[p];
    const litryn_glyph_geometry_page *was = &o.page_store[q];
    const litryn_page_semantic_base *nb = &u->bases[p];
    const litryn_page_semantic_base *ob = &u->previous_bases[q];
    size_t first = 0;
    size_t end = 0;
    TRY(page_range(u->interaction->geometry, q, visits, limit, &first, &end));
    for (size_t k = first; k < end; ++k)
    {
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_segment_get(u->interaction->geometry, k, &g));
        /* The stop sources placed, the cells made global and rebased one by one. */
        TRY(source_pass(sources, u->interaction, 2 * g.first_cell, 2 * g.count,
                        nb->source - ob->source, share));
        TRY(litryn_vector_reserve(cells, cells->length + g.count));
        for (size_t i = 0; i < g.count; ++i)
        {
            litryn_native_edit_cell copied = litryn_native_edit_segment_cell(&g, i);
            litryn_native_edit_cell *c = &copied;
            if (c->line < was->first_line || c->line - was->first_line >= now->line_count ||
                (c->cluster != SIZE_MAX && (c->cluster < was->first_cluster ||
                                            c->cluster - was->first_cluster >= now->cluster_count)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            c->target += nb->target - ob->target;
            const size_t line = (size_t)c->line - was->first_line + now->first_line;
            if (p >= UINT32_MAX || line >= UINT32_MAX)
            {
                return LITRYN_ERROR_LIMIT; /* Past the cells' 32-bit width. */
            }
            c->page = (litryn_u32)p;
            c->line = (litryn_u32)line;
            if (c->cluster != SIZE_MAX)
            {
                c->cluster = c->cluster - was->first_cluster + now->first_cluster;
            }
            c->start += nb->logical - ob->logical;
            if (!u->interaction->words_complete)
            {
                c->logical_before_word = c->logical_after_word = LITRYN_NATIVE_WORD_NONE;
            }
            TRY(litryn_vector_append(cells, c, 1));
            /* Its cells are that chunk's, each moved by this page's bases: unless annotation
             * changes an edge, the chunk stands for them (litryn_native_edit_chunk_place). */
            clean[line] = u->interaction->words_complete;
        }
    }
    return LITRYN_OK;
}

/* A line segment passed through: the last capture's chunk, placed by the differences of the two
 * pages' bases, without reading its cells; its stop sources placed. */
typedef struct passed_page
{
    litryn_native_edit_segment placed;
    size_t from;           /* The last index's segment. */
    size_t decoded, count; /* Its cells read into the capture's (for word edges), or count 0. */
} passed_page;

/* A matched page passed through: each of the last capture's segments for page q, placed on page p
 * and appended to `passed`. */
static litryn_result pass_page(const litryn_text_display_view *d, const litryn_inspection_reuse *u,
                               size_t p, size_t *visits, size_t limit, source_builder *sources,
                               litryn_allocator share, litryn_vector *passed)
{
    const size_t q = u->pages[p];
    litryn_text_display_view o;
    litryn_native_edit_view was_cells;
    TRY(litryn_text_display_get(u->previous_display, &o));
    TRY(litryn_native_edit_get(u->interaction->geometry, &was_cells));
    if (q >= o.page_count || u->interaction->stop_count != 2 * was_cells.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_glyph_geometry_page *now = &d->page_store[p];
    const litryn_glyph_geometry_page *was = &o.page_store[q];
    const litryn_page_semantic_base *nb = &u->bases[p];
    const litryn_page_semantic_base *ob = &u->previous_bases[q];
    size_t first = 0;
    size_t end = 0;
    TRY(page_range(u->interaction->geometry, q, visits, limit, &first, &end));
    for (size_t k = first; k < end; ++k)
    {
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_segment_get(u->interaction->geometry, k, &g));
        /* Its lines and clusters must be this page's, as copy_cells requires of each cell. */
        const litryn_native_edit_extent e = g.extent;
        const size_t line = g.line + e.min_line;
        if (line < was->first_line || line - was->first_line >= now->line_count ||
            e.max_line - e.min_line >= now->line_count - (line - was->first_line) ||
            (e.has_clusters &&
             (g.cluster + e.first_cluster < was->first_cluster ||
              g.cluster + e.last_cluster - was->first_cluster >= now->cluster_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_native_edit_segment placed = g;
        placed.page = p;
        placed.target = g.target + nb->target - ob->target;
        placed.line = g.line - was->first_line + now->first_line;
        placed.cluster = e.has_clusters ? g.cluster - was->first_cluster + now->first_cluster : 0;
        placed.start = g.start + nb->logical - ob->logical;
        placed.navigation_group = g.navigation_group + nb->authority - ob->authority;
        TRY(source_pass(sources, u->interaction, 2 * g.first_cell, 2 * g.count,
                        nb->source - ob->source, share));
        const passed_page pass = {.placed = placed, .from = k};
        TRY(litryn_vector_append(passed, &pass, 1));
    }
    return LITRYN_OK;
}

/* The capture's cells as page chunks: a page matched to the last capture keeps that capture's
 * chunk when every cell, placed with this page's bases, equals the one there (word edges
 * included: they are not in the page signature); any other page gets a new chunk. A page's cells
 * stand for its chunk unread (litryn_native_edit_chunk_place) only when each of its lines is
 * clean. */
static litryn_result page_segments(litryn_allocator records, const litryn_inspection_reuse *reuse,
                                   const litryn_native_edit_cell *cells,
                                   const litryn_native_edit_bend *bends, size_t n,
                                   const bool *clean, litryn_vector *segments, litryn_vector *built)
{
    for (size_t i = 0; i < n;)
    {
        size_t end = i + 1;
        bool all_clean = clean && clean[cells[i].line];
        while (end < n && cells[end].page == cells[i].page)
        {
            all_clean = all_clean && clean[cells[end].line];
            ++end;
        }
        const size_t q = reuse ? reuse->pages[cells[i].page] : SIZE_MAX;
        litryn_native_edit_segment g = {0};
        bool shared = false;
        if (q != SIZE_MAX)
        {
            size_t visits = 0;
            size_t first = 0;
            size_t last = 0;
            TRY(page_range(reuse->interaction->geometry, q, &visits, SIZE_MAX, &first, &last));
            litryn_native_edit_segment old = {0};
            if (last == first + 1)
            {
                TRY(litryn_native_edit_segment_get(reuse->interaction->geometry, first, &old));
            }
            shared = last == first + 1 &&
                     (all_clean ? litryn_native_edit_chunk_place(&old, cells + i, end - i, &g)
                                : litryn_native_edit_chunk_matches(&old, cells + i, end - i, &g));
        }
        if (!shared)
        {
            TRY(litryn_native_edit_chunk_build(records, cells + i, bends ? bends + i : NULL,
                                               end - i, &g));
            const litryn_result s = litryn_vector_append(built, &g.chunk, 1);
            if (s != LITRYN_OK)
            {
                litryn_native_edit_chunk_release(g.chunk);
                return s;
            }
        }
        g.first_cell = i;
        TRY(litryn_vector_append(segments, &g, 1));
        i = end;
    }
    return LITRYN_OK;
}

/* Whether each line a passed segment holds is clean. */
static bool segment_clean(const bool *clean, const litryn_native_edit_segment *g)
{
    for (size_t l = g->extent.min_line; l <= g->extent.max_line; ++l)
    {
        if (!clean[g->line + l])
        {
            return false;
        }
    }
    return true;
}

/* The index from new cells [0, flat_end) and passed segments (pages and moved lines' ranges), in
 * line order: a new page's cells (until a passed segment) and a passed segment whose word edges
 * changed get new chunks, any other passed segment its chunk. */
static litryn_result
assemble_passed(litryn_allocator a, litryn_allocator records, const litryn_inspection_reuse *reuse,
                const litryn_native_edit_descriptors *flat, const litryn_native_edit_cell *cells,
                const litryn_native_edit_bend *bends, size_t flat_end, const litryn_vector *passed,
                const bool *clean, const litryn_native_edit_pages_from *pages_from,
                litryn_native_edit_limits limits, litryn_native_edit **out)
{
    litryn_vector segments = {0};
    litryn_vector from = {0};
    litryn_vector built = {0};
    litryn_vector sources = {0};
    litryn_result r = litryn_vector_init(&segments, a, sizeof(litryn_native_edit_segment),
                                         _Alignof(litryn_native_edit_segment));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&sources, a, sizeof(const litryn_native_edit *),
                               _Alignof(const litryn_native_edit *));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&from, a, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&built, a, sizeof(const litryn_native_edit_chunk *),
                               _Alignof(const litryn_native_edit_chunk *));
    }
    const passed_page *pages = passed->data;
    size_t i = 0;
    size_t k = 0;
    size_t at = 0;
    while (r == LITRYN_OK && (i < flat_end || k < passed->length))
    {
        litryn_native_edit_segment g = {0};
        size_t source = SIZE_MAX;
        /* The next passed segment's first line, and the new cells' until it on one page. */
        const size_t next =
            k == passed->length ? SIZE_MAX : pages[k].placed.line + pages[k].placed.extent.min_line;
        const bool take_new = i < flat_end && cells[i].line < next;
        const litryn_native_edit_cell *run = NULL;
        size_t count = 0;
        if (take_new)
        {
            size_t end = i + 1;
            while (end < flat_end && cells[end].page == cells[i].page && cells[end].line < next)
            {
                ++end;
            }
            run = cells + i;
            count = end - i;
            i = end;
        }
        else if (pages[k].count && cells && !segment_clean(clean, &pages[k].placed))
        {
            run = cells + pages[k].decoded;
            count = pages[k].count;
            ++k;
        }
        else
        {
            g = pages[k].placed;
            source = pages[k].from;
            ++k;
        }
        if (run)
        {
            r = litryn_native_edit_chunk_build(records, run, bends ? bends + (run - cells) : NULL,
                                               count, &g);
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&built, &g.chunk, 1);
                if (r != LITRYN_OK)
                {
                    litryn_native_edit_chunk_release(g.chunk);
                }
            }
        }
        g.first_cell = at;
        at += g.count;
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&segments, &g, 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&from, &source, 1);
        }
        if (r == LITRYN_OK)
        {
            const litryn_native_edit *index =
                source == SIZE_MAX ? NULL : reuse->interaction->geometry;
            r = litryn_vector_append(&sources, &index, 1);
        }
    }
    if (r == LITRYN_OK)
    {
        litryn_native_edit_descriptors d = *flat;
        d.cells = NULL;
        d.count = at;
        r = litryn_native_edit_assemble_pages(a, &d, segments.data, sources.data, from.data,
                                              segments.length, pages_from, limits, out);
    }
    const litryn_native_edit_chunk *const *made = built.data;
    for (size_t j = 0; j < built.length; ++j)
    {
        litryn_native_edit_chunk_release(made[j]);
    }
    litryn_vector_destroy(&built);
    litryn_vector_destroy(&sources);
    litryn_vector_destroy(&from);
    litryn_vector_destroy(&segments);
    return r;
}

/* The cells of the last index's segments for the last capture's page matched to page p, as
 * pass_page finds them. */
static litryn_result passed_count(const litryn_inspection_reuse *u, size_t p, size_t *count)
{
    *count = 0;
    size_t visits = 0;
    size_t first = 0;
    size_t end = 0;
    TRY(page_range(u->interaction->geometry, u->pages[p], &visits, SIZE_MAX, &first, &end));
    for (size_t k = first; k < end; ++k)
    {
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_segment_get(u->interaction->geometry, k, &g));
        *count += g.count;
    }
    return LITRYN_OK;
}

static litryn_result pass_line(const litryn_text_display_view *d, const litryn_inspection_reuse *u,
                               size_t li, size_t *visits, size_t limit, litryn_vector *cells,
                               litryn_vector *ranges, source_builder *src, litryn_allocator share,
                               bool *passed);

/* The end of the page line `line` begins when that page gets no cells read from its lines: a
 * pending one, or one the last index's chunk passes (`reuse`; NULL: none passes); else `line`.
 * `page` walks the pages in order with the lines. */
static size_t skipped_end(const litryn_text_display_view *d, const litryn_inspection_reuse *reuse,
                          size_t line, size_t *page)
{
    while (*page < d->page_count &&
           line >= d->page_store[*page].first_line + d->page_store[*page].line_count)
    {
        ++*page;
    }
    if (*page >= d->page_count || line != d->page_store[*page].first_line ||
        !d->page_store[*page].line_count ||
        (litryn_text_display_page_exact(d, *page) && (!reuse || reuse->pages[*page] == SIZE_MAX)))
    {
        return line;
    }
    return line + d->page_store[*page].line_count;
}

litryn_result litryn_native_edit_capture_create(
    litryn_allocator a, litryn_allocator records, const litryn_render_frame *frame,
    const litryn_native_inspection *inspection, const litryn_forward_targets *targets,
    const litryn_native_gap_placements *gaps, const litryn_authored_result *authored,
    const litryn_inspection_reuse *reuse, litryn_native_edit_limits limits,
    litryn_native_edit_capture *out)
{
    size_t near = 0; /* The chunk of the target read last: cells come in text order. */
    if (!out || !targets || !authored || (gaps && gaps->frame != frame) || !limits.stops ||
        !limits.records || !limits.construction_visits ||
        (reuse &&
         (!reuse->pages || !reuse->bases || !reuse->previous_bases || !reuse->previous_display ||
          !reuse->interaction || reuse->display != litryn_render_frame_display(frame))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    litryn_inspection_view in;
    litryn_inspection_work w;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    litryn_text_display_reader d_read = litryn_text_display_read(&d);
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    TRY(litryn_native_inspection_get(inspection, &in, &w));
    litryn_inspection_reader reader = {.inspection = inspection};
    if (targets->view != litryn_render_frame_semantics(frame) ||
        in.identity.frame != d.publication || in.identity.evaluation != s.identity.evaluation ||
        in.identity.resources != d.resource_namespace ||
        in.edit_target_count != litryn_forward_target_count(targets) ||
        in.clusters != d.exact_clusters || in.pages != d.page_count || in.lines != d.exact_lines ||
        in.framed != d.framed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (in.pages > limits.construction_visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; i < in.pages; ++i)
    {
        if (!litryn_page_box_equal(in.page_boxes[i], d.page_boxes[i]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (s.paragraph_count > SIZE_MAX - d.cluster_count ||
        s.paragraph_count > limits.construction_visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (d.cluster_count > limits.construction_visits - s.paragraph_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Matched pages passed through as the last index's chunks, without their cells
     * (litryn_native_edit_assemble_pages): for a host that needs neither movement nor points,
     * when the last capture classified every word edge. Its chunks outlive its released queries. */
    const bool fast = reuse && litryn_allocator_is_valid(records) && limits.without_movement &&
                      limits.without_points && reuse->interaction->words_complete;
    /* The cells are bounded page by page: a passed page's are its chunk's in the last index, of
     * which only the stop sources are copied; every other page's by its clusters and lines below.
     * Reading only the pages built keeps this pass to the edit's pages. */
    size_t cell_bound = 0;
    size_t passed_cells = 0;
    /* A pending page's lines hold no records and get no cells (PUBLISHING "Pending pages"). */
    for (size_t page = 0; page < d.exact_pages; ++page)
    {
        const litryn_glyph_geometry_page *g = &d.page_store[page];
        if (!litryn_text_display_page_exact(&d, page))
        {
            continue;
        }
        if (fast && reuse->pages[page] != SIZE_MAX)
        {
            size_t count = 0;
            TRY(passed_count(reuse, page, &count));
            if (count > SIZE_MAX - passed_cells)
            {
                return LITRYN_ERROR_LIMIT;
            }
            passed_cells += count;
            continue;
        }
        const litryn_text_display_page_records *shown = &d.record_store[page];
        if (g->cluster_count > SIZE_MAX - cell_bound)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cell_bound += g->cluster_count;
        for (size_t i = g->first_cluster; i < g->first_cluster + g->cluster_count; ++i)
        {
            const litryn_text_display_cluster c =
                litryn_text_display_page_cluster(shown, i - shown->first_cluster);
            if (c.logical_start > s.text_length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (!c.geometry.suppressed && !c.geometry.display_empty && c.logical_start &&
                s.text[c.logical_start - 1] == '\n')
            {
                if (cell_bound == SIZE_MAX)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                ++cell_bound;
            }
        }
    }
    if (s.paragraph_count > SIZE_MAX - cell_bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; i < s.paragraph_count; ++i)
    {
        if (s.paragraphs[i].kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY ||
            s.paragraphs[i].transient)
        {
            ++cell_bound;
        }
    }
    if (d.line_count > limits.construction_visits || d.line_count > (SIZE_MAX - cell_bound) / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0, page = 0; i < d.line_count; ++i)
    {
        /* A pending page's lines get no cells, a passed page's are its chunk's, counted above. */
        const size_t end = skipped_end(&d, fast ? reuse : NULL, i, &page);
        if (end != i)
        {
            i = end - 1;
            continue;
        }
        const litryn_glyph_geometry_line line = litryn_text_display_read_line(&d_read, i);
        if (line.paragraph >= s.paragraph_count || line.logical_start > s.text_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph *p = &s.paragraphs[line.paragraph];
        if (p->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && p->logical_length &&
            !line.logical_length && !line.cluster_count)
        {
            ++cell_bound;
            if (line.logical_start && s.text[line.logical_start - 1] == '\n')
            {
                ++cell_bound;
            }
        }
    }
    if (gaps)
    {
        if (gaps->placements.length > SIZE_MAX - cell_bound)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cell_bound += gaps->placements.length;
    }
    if (passed_cells > SIZE_MAX - cell_bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Every cell of the index: built here or passed through. */
    const size_t index_cells = cell_bound + passed_cells;
    if (index_cells > limits.stops / 2 || index_cells > limits.records ||
        index_cells > limits.storage_bytes /
                          (sizeof(litryn_native_edit_cell) + 2 * sizeof(litryn_native_edit_source)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* The cells are reserved exactly at their bound (checked above), so no append below grows
     * them, and the cells the edit index adopts carry no power-of-two slack (about 100 MB at 550
     * pages). The built lines' stop sources are staged, then kept in chunks a line each. */
    litryn_native_edit_capture v = {0};
    litryn_vector cells = {0};
    litryn_vector bends = {0};             /* bent_cell: the turned cells' bends, in cell order. */
    litryn_native_edit_bend *dense = NULL; /* Per cell once any is bent (desc.bends). */
    size_t dense_count = 0;
    source_builder src = {0};
    bool too_wide = false; /* A cell index past its 32-bit width (to32): refused below. */
    TRY(litryn_vector_init(&cells, a, sizeof(litryn_native_edit_cell),
                           _Alignof(litryn_native_edit_cell)));
    litryn_result r = litryn_vector_init(&src.staged, a, sizeof(litryn_native_edit_source),
                                         _Alignof(litryn_native_edit_source));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bends, a, sizeof(bent_cell), _Alignof(bent_cell));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&src.segments, a, sizeof(litryn_native_edit_source_segment),
                               _Alignof(litryn_native_edit_source_segment));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&cells, cell_bound);
    }
    src.chunks = litryn_allocator_is_valid(records) ? records : a;
    /* A matched page's source chunks are referenced only when the records allocator made them:
     * it outlives every capture that may hold them (source_pass checks each chunk's). */
    const litryn_allocator share = records;
    size_t region = 0;
    /* The inline maths broken into pieces being gathered on a line: its line, target and left. */
    size_t piece_line = SIZE_MAX, piece_target = SIZE_MAX;
    litryn_layout_unit piece_left = 0;
    bool piece_opens = false;
    if (s.paragraph_count > limits.construction_visits - in.pages ||
        d.cluster_count > limits.construction_visits - in.pages - s.paragraph_count)
    {
        litryn_vector_destroy(&cells);
        litryn_native_edit_capture_destroy(&v);
        return LITRYN_ERROR_LIMIT;
    }
    size_t visits = s.paragraph_count + in.pages + d.cluster_count;
    boundary_cache cache = {.item = SIZE_MAX};
    if (d.line_count > limits.construction_visits - visits)
    {
        litryn_vector_destroy(&cells);
        litryn_native_edit_capture_destroy(&v);
        return LITRYN_ERROR_LIMIT;
    }
    visits += d.line_count;
    /* Per page: its cells were copied from the last capture's chunk unchanged (copy_cells). */
    /* Per line: its cells were copied from the last capture's chunk unchanged (clean), and they
     * came from the last capture at all (kept: their word edges stand unless annotation finds a
     * new cell in their segment). */
    litryn_vector clean_lines = {0};
    litryn_vector kept_lines = {0};
    grapheme_marks marks = {.line = SIZE_MAX};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&marks.marks, a, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&clean_lines, a, sizeof(bool), _Alignof(bool));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&kept_lines, a, sizeof(bool), _Alignof(bool));
    }
    const size_t line_slots = d.line_count ? d.line_count : 1;
    if (r == LITRYN_OK && reuse)
    {
        r = litryn_vector_reserve_exact(&clean_lines, line_slots);
        if (r == LITRYN_OK)
        {
            r = litryn_vector_reserve_exact(&kept_lines, line_slots);
        }
        if (r == LITRYN_OK)
        {
            memset(clean_lines.data, 0, line_slots * sizeof(bool));
            memset(kept_lines.data, 0, line_slots * sizeof(bool));
            clean_lines.length = kept_lines.length = d.line_count;
            bool *kept = kept_lines.data;
            for (size_t page = 0; page < d.page_count; ++page)
            {
                const size_t first = d.page_store[page].first_line;
                const size_t count = d.page_store[page].line_count;
                if (reuse->pages[page] != SIZE_MAX && first <= d.line_count &&
                    count <= d.line_count - first)
                {
                    memset(kept + first, 1, count * sizeof(bool));
                }
            }
        }
    }
    bool *clean = reuse ? clean_lines.data : NULL;
    const bool moving = reuse && reuse->lines && reuse->interaction && kept_lines.length;
    litryn_vector passed = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&passed, a, sizeof(passed_page), _Alignof(passed_page));
    }
    size_t gap_cursor = 0;
    /* The inspection holds the display's page box chunks: its boxes are the display's. */
    size_t source_page = SIZE_MAX;
    for (size_t line_id = 0; r == LITRYN_OK && line_id < d.exact_lines; ++line_id)
    {
        if (visits++ == limits.construction_visits)
        {
            r = LITRYN_ERROR_LIMIT;
            break;
        }
        const size_t line_cells = cells.length;
        const litryn_glyph_geometry_line physical_value =
            litryn_text_display_read_line(&d_read, line_id);
        const litryn_glyph_geometry_line *physical = &physical_value;
        /* A page's stops are one segment, but for lines placed from the last capture's. */
        if (physical->page != source_page)
        {
            r = source_cut(&src);
            source_page = physical->page;
            if (r != LITRYN_OK)
            {
                break;
            }
        }
        if (!litryn_text_display_page_exact(&d, physical->page))
        {
            /* A pending page between exact ones: no cells, regions or gaps. */
            r = regions_after(&reader, in.region_count, physical->page, &region);
            const size_t end =
                d.page_store[physical->page].first_line + d.page_store[physical->page].line_count;
            while (gaps && gap_cursor < gaps->placements.length &&
                   ((const litryn_native_gap_placement *)gaps->placements.data)[gap_cursor].line <
                       end)
            {
                ++gap_cursor;
            }
            line_id = end - 1;
            continue;
        }
        if (reuse && reuse->pages[physical->page] != SIZE_MAX &&
            line_id == d.page_store[physical->page].first_line)
        {
            if (fast)
            {
                r = pass_page(&d, reuse, physical->page, &visits, limits.construction_visits, &src,
                              share, &passed);
            }
            else
            {
                r = copy_cells(&d, reuse, physical->page, &visits, limits.construction_visits,
                               &cells, &src, share, clean);
            }
            if (r == LITRYN_OK)
            {
                r = regions_after(&reader, in.region_count, physical->page, &region);
            }
            const size_t end = line_id + d.page_store[physical->page].line_count;
            while (gaps && gap_cursor < gaps->placements.length &&
                   ((const litryn_native_gap_placement *)gaps->placements.data)[gap_cursor].line <
                       end)
            {
                ++gap_cursor;
            }
            line_id = end - 1;
            continue;
        }
        /* A line proved moved from the last display passes its cells on. */
        if (moving && reuse->lines[line_id].from != SIZE_MAX)
        {
            bool moved_line = false;
            r = pass_line(&d, reuse, line_id, &visits, limits.construction_visits, &cells,
                          fast ? &passed : NULL, &src, share, &moved_line);
            if (r != LITRYN_OK)
            {
                break;
            }
            if (moved_line)
            {
                ((bool *)kept_lines.data)[line_id] = true;
                ++v.lines_passed;
                if (reuse->passed)
                {
                    reuse->passed[line_id] |= 2u;
                }
                continue;
            }
        }
        if (physical->paragraph >= s.paragraph_count)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        /* A turned line (on a path, in a turned table cell: LANGUAGE "Text on a path") holds its
         * clusters' cells unturned, each bent as its glyphs are (litryn_native_edit_bend), and an
         * empty one its caret's cell bent as a letter typed there would be; it holds no gap cell,
         * which would stand unturned. */
        const bool turned = physical->turned;
        while (turned && gaps && gap_cursor < gaps->placements.length &&
               ((const litryn_native_gap_placement *)gaps->placements.data)[gap_cursor].line ==
                   line_id)
        {
            ++gap_cursor;
        }
        const litryn_text_paragraph *p = &s.paragraphs[physical->paragraph];
        litryn_text_line_end line_end;
        const litryn_text_line_end *turned_end =
            turned && litryn_text_display_line_end(&d, line_id, &line_end) ? &line_end : NULL;
        const bool stands = !turned || turned_end;
        if (stands && p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY)
        {
            r = caret_cell(&d, targets, p, line_id, blank_caret(&d, physical, line_id), turned_end,
                           &too_wide, &cells, &bends, &src.staged);
        }
        if (stands && p->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && p->logical_length &&
            !physical->logical_length && !physical->cluster_count)
        {
            const size_t at = physical->logical_start;
            if (at < p->logical_start || at > p->logical_start + p->logical_length)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            const bool terminal = at == p->logical_start + p->logical_length;
            const size_t origin = terminal ? at - 1 : at;
            size_t target = SIZE_MAX;
            if (origin >= s.text_length || s.text[origin] != '\n')
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            r = target_at(&s, targets, origin, 1, &visits, limits.construction_visits, &target);
            litryn_native_edit_source edges[2] = {{SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                                                  {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
            bool found = false;
            if (r == LITRYN_OK && target != SIZE_MAX)
            {
                r = boundary(&s, targets, authored, target, at, terminal, &visits,
                             limits.construction_visits, &cache, &edges[0], &found);
            }
            if (r == LITRYN_OK && found)
            {
                const litryn_native_edit_cell cell = {
                    .target = target,
                    .page = to32(physical->page, &too_wide),
                    .line = to32(line_id, &too_wide),
                    .cluster = SIZE_MAX,
                    .start = at,
                    .left = blank_caret(&d, physical, line_id),
                    .right = d.framed ? litryn_text_display_read_box(&d_read, line_id, false).right
                                      : d.page_boxes[physical->page].body_right,
                    .top = framed_top(&d, line_id, physical->block_start),
                    .bottom = physical->block_end,
                    .kind = LITRYN_NATIVE_EDIT_HARDLINE};
                r = append_break(&s, targets, &cell, &visits, limits.construction_visits, &cells,
                                 &src.staged);
                r = r == LITRYN_OK
                        ? empty_cell(cell, turned_end, edges, &cells, &bends, &src.staged)
                        : r;
            }
        }
        for (size_t i = physical->first_cluster;
             r == LITRYN_OK && i < physical->first_cluster + physical->cluster_count; ++i)
        {
            if (visits++ == limits.construction_visits)
            {
                r = LITRYN_ERROR_LIMIT;
                break;
            }
            const litryn_text_display_page_records *shown = &d.record_store[physical->page];
            const litryn_text_display_cluster c_value =
                litryn_text_display_page_cluster(shown, i - shown->first_cluster);
            const litryn_text_display_cluster *c = &c_value;
            const litryn_glyph_geometry_cluster *g = &c->geometry;
            litryn_inspection_region at = {0};
            while (region < in.region_count)
            {
                r = litryn_inspection_read_region(&reader, region, &at);
                if (r != LITRYN_OK ||
                    !(at.line < line_id || (at.line == line_id && at.cluster < i)))
                {
                    break;
                }
                if (visits++ == limits.construction_visits)
                {
                    r = LITRYN_ERROR_LIMIT;
                    break;
                }
                ++region;
            }
            if (r != LITRYN_OK)
            {
                break;
            }
            if (!c->logical_length)
            {
                continue;
            }
            /* Authored bytes that show nothing of their own bridge their target's range as a
             * suppressed space does: an untaken soft hyphen (a display-empty cluster, or a
             * zero-width one, which has no region) or a taken one (its region is the generated
             * hyphen). The bridge has no stops and no highlight; adjacency passes over it, so
             * Backspace and Delete beside it take it whole. Any other cluster is admitted by its
             * own region's edit target alone. */
            const bool regioned = region < in.region_count && at.cluster == i;
            litryn_glyph_turn turn = {0};
            const bool bent = turned && litryn_text_display_cluster_turn(shown, c, &turn);
            bool bridge = g->suppressed || g->display_empty ||
                          (regioned ? at.layout_generated : g->inline_start == g->inline_end) ||
                          (turned && !bent);
            /* The space a soft wrap hangs at its line's end shows nothing, but the place after it
             * is that line's end (litryn_native_edit_hanging): a cell of its own, after the
             * line's others, with a stop after it there as well as the next line's start. */
            const size_t hangs_to = c->logical_start + c->logical_length;
            const bool hanging = g->suppressed && !turned && cells.length > line_cells &&
                                 g->inline_start == g->inline_end &&
                                 c->direction != LITRYN_TYPESETTING_RTL &&
                                 hangs_to == physical->logical_start + physical->logical_length &&
                                 hangs_to < p->logical_start + p->logical_length;
            /* An authored character showing nothing that opens its paragraph (a joiner, an
             * untaken soft hyphen) has no stop before it to bridge from: it is a cell of its own,
             * with its two stops, so Delete at the paragraph's start takes it as the grapheme it
             * is (EDITING "Unicode boundaries"). */
            const bool opening_empty = bridge && !g->suppressed &&
                                       !(regioned && at.layout_generated) && !(turned && !bent) &&
                                       c->logical_start == p->logical_start;
            size_t target = SIZE_MAX;
            if (bridge)
            {
                r = target_at(&s, targets, c->logical_start, c->logical_length, &visits,
                              limits.construction_visits, &target);
                if (r != LITRYN_OK)
                {
                    break;
                }
                /* Only a text's own space hangs: one inside inline maths is the formula's. */
                bridge =
                    !opening_empty && !(hanging && target != SIZE_MAX &&
                                        litryn_forward_target_at(targets, &near, target).kind ==
                                            LITRYN_FORWARD_TARGET_TEXT);
            }
            else if (regioned && at.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
            {
                target = at.edit_target;
            }
            if (target == SIZE_MAX)
            {
                continue;
            }
            /* A cluster whose regions are two texts' (piece_regions, inspection_capture.c). */
            bool split = false;
            if (!bridge && regioned && region + 1 < in.region_count)
            {
                litryn_inspection_region beside = {0};
                r = litryn_inspection_read_region(&reader, region + 1, &beside);
                if (r != LITRYN_OK)
                {
                    break;
                }
                split = beside.line == line_id && beside.cluster == i &&
                        beside.edit_state == LITRYN_INSPECTION_EDIT_TARGET &&
                        beside.edit_target != target;
            }
            if (split)
            {
                /* A cluster across texts: a cell per text, each its part of the cluster's box as
                 * its inspection region is (litryn_text_piece_box). A grapheme across texts (a
                 * combining mark opening a span after a base with a precomposed form) has its
                 * pieces joined where no grapheme boundary separates them
                 * (litryn_native_edit_cell.joined_before), so no stop stands inside it and one
                 * stands after it, in the text holding its end; a ligature of two texts' letters
                 * keeps a stop between them. */
                const size_t end = c->logical_start + c->logical_length;
                const bool rtl = c->direction == LITRYN_TYPESETTING_RTL;
                const litryn_i64 left =
                    g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
                const litryn_i64 right =
                    g->inline_start < g->inline_end ? g->inline_end : g->inline_start;
                const size_t kept_cells = cells.length;
                const size_t kept_sources = src.staged.length;
                const size_t kept_bends = bends.length;
                size_t n = 0;
                r = litryn_forward_text_pieces(&s, targets, c->logical_start, end, &visits,
                                               limits.construction_visits, &n);
                bool whole = n >= 2;
                size_t authority = SIZE_MAX;
                bool joined = false; /* The piece before joins this one. */
                for (size_t k = 0, from = c->logical_start; r == LITRYN_OK && whole && k < n; ++k)
                {
                    size_t piece, piece_end;
                    litryn_layout_unit part_left, part_right;
                    r = litryn_forward_text_piece(&s, targets, from, end, &visits,
                                                  limits.construction_visits, &piece, &piece_end);
                    if (r != LITRYN_OK)
                    {
                        break;
                    }
                    const litryn_forward_target held =
                        piece == SIZE_MAX ? (litryn_forward_target){0}
                                          : litryn_forward_target_at(targets, &near, piece);
                    const litryn_forward_target *t = piece == SIZE_MAX ? NULL : &held;
                    whole = t && (authority == SIZE_MAX || t->authority == authority) &&
                            litryn_text_piece_box(left, right, k, n, rtl, &part_left, &part_right);
                    if (!whole)
                    {
                        break;
                    }
                    authority = t->authority;
                    litryn_native_edit_source edges[2];
                    bool first = false, last = false;
                    r = boundary(&s, targets, authored, piece, from, false, &visits,
                                 limits.construction_visits, &cache, &edges[0], &first);
                    if (r == LITRYN_OK)
                    {
                        r = boundary(&s, targets, authored, piece, piece_end, true, &visits,
                                     limits.construction_visits, &cache, &edges[1], &last);
                    }
                    bool apart = true; /* A grapheme boundary after this piece. */
                    if (r == LITRYN_OK && first && last && k + 1 < n)
                    {
                        r = grapheme_boundary(&s, &marks, line_id, physical->logical_start,
                                              physical->logical_start + physical->logical_length,
                                              piece_end, &visits, limits.construction_visits,
                                              &apart);
                    }
                    whole = r == LITRYN_OK && first && last;
                    if (!whole)
                    {
                        break;
                    }
                    /* No stop at a junction inside the grapheme: no source there either. */
                    const litryn_native_edit_source none = {SIZE_MAX,
                                                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
                    edges[0] = joined ? none : edges[0];
                    edges[1] = !apart ? none : edges[1];
                    if (rtl)
                    {
                        const litryn_native_edit_source swap = edges[0];
                        edges[0] = edges[1];
                        edges[1] = swap;
                    }
                    const litryn_native_edit_cell cell = {
                        .target = piece,
                        .page = g->page,
                        .line = g->line,
                        .cluster = i,
                        .start = from,
                        .length = (litryn_u32)(piece_end - from), /* Within its cluster's. */
                        .left = part_left,
                        .right = part_right,
                        .top = framed_top(
                            &d, g->line,
                            litryn_text_display_read_placed(&d_read, g->line)->block_start),
                        .bottom = litryn_text_display_read_placed(&d_read, g->line)->block_end,
                        .rtl = rtl,
                        .bent = bent,
                        .joined_before = joined,
                        .joined_after = !apart,
                        .paragraph_start = from == p->logical_start};
                    joined = !apart;
                    if (!k && from)
                    {
                        r = append_break(&s, targets, &cell, &visits, limits.construction_visits,
                                         &cells, &src.staged);
                    }
                    if (r == LITRYN_OK && bent)
                    {
                        bent_cell kept = {.cell = cells.length,
                                          .bend = {.place = {turn.place[0], turn.place[1]},
                                                   .anchor = {turn.anchor[0], turn.anchor[1]}}};
                        memcpy(kept.bend.axes, turn.axes, sizeof(kept.bend.axes));
                        r = litryn_vector_append(&bends, &kept, 1);
                    }
                    if (r == LITRYN_OK)
                    {
                        r = litryn_vector_append(&cells, &cell, 1);
                    }
                    if (r == LITRYN_OK)
                    {
                        r = litryn_vector_append(&src.staged, edges, 2);
                    }
                    from = piece_end;
                }
                if (r != LITRYN_OK)
                {
                    break;
                }
                if (!whole)
                {
                    /* No piece's cell: the grapheme has no stop, as a cluster with no target. */
                    cells.length = kept_cells;
                    src.staged.length = kept_sources;
                    bends.length = kept_bends;
                }
                continue;
            }
            /* Inline maths with breaks (math_parse.h) is a cluster per piece and per space, one
             * object for editing: on the line where it ends, its clusters there are one cell, the
             * whole object between its two stops; on a line it only starts or continues on, its
             * pieces there are one continuation cell (litryn_native_edit_cell.continuation),
             * which a click and a range's highlight take as the object, so the caret never stops
             * inside it. Its start stop is on the line it starts on: that line's continuation
             * holds it (`opening`) and its own cell has only its end stop (`continued`). Each is
             * read from the line alone: whether its first piece there is the object's first. */
            size_t cell_start = c->logical_start;
            size_t cell_length = c->logical_length;
            litryn_layout_unit cell_left =
                g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
            bool continuation = false, continued = false, opening = false;
            {
                const litryn_forward_target held = litryn_forward_target_at(targets, &near, target);
                const litryn_forward_target *object = &held;
                const size_t object_end = object->logical_start + object->logical_length;
                if (!bridge && object->kind == LITRYN_FORWARD_TARGET_OBJECT &&
                    c->logical_length < object->logical_length)
                {
                    if (piece_line != line_id || piece_target != target)
                    {
                        piece_line = line_id;
                        piece_target = target;
                        piece_left = cell_left;
                        piece_opens = c->logical_start == object->logical_start;
                    }
                    if (c->logical_start + c->logical_length != object_end)
                    {
                        /* Its last shown piece on this line ends the continuation. */
                        bool more = false;
                        if (i + 1 < physical->first_cluster + physical->cluster_count)
                        {
                            const litryn_text_display_cluster next =
                                litryn_text_display_page_cluster(shown,
                                                                 i + 1 - shown->first_cluster);
                            more = next.logical_start == c->logical_start + c->logical_length &&
                                   next.logical_start < object_end && !next.geometry.suppressed &&
                                   !next.geometry.display_empty;
                        }
                        if (more)
                        {
                            continue;
                        }
                        continuation = true;
                    }
                    opening = continuation && piece_opens;
                    continued = !continuation && !piece_opens;
                    cell_start = object->logical_start;
                    cell_length = object->logical_length;
                    cell_left = piece_left;
                    piece_line = SIZE_MAX;
                }
            }
            litryn_native_edit_source edges[2];
            bool first = false, last = false;
            r = boundary(&s, targets, authored, target, cell_start, false, &visits,
                         limits.construction_visits, &cache, &edges[0], &first);
            if (r == LITRYN_OK)
            {
                r = boundary(&s, targets, authored, target, cell_start + cell_length, true, &visits,
                             limits.construction_visits, &cache, &edges[1], &last);
            }
            if (r != LITRYN_OK)
            {
                break;
            }
            if (!first || !last)
            {
                continue;
            }
            bool rtl = c->direction == LITRYN_TYPESETTING_RTL;
            litryn_native_edit_cell cell = {
                .target = target,
                .page = g->page,
                .line = g->line,
                .cluster = i,
                .start = cell_start,
                .length = (litryn_u32)cell_length, /* At most its cluster run's: 32 bits. */
                .left = cell_left,
                .right = g->inline_start > g->inline_end ? g->inline_start : g->inline_end,
                .top = framed_top(&d, g->line,
                                  litryn_text_display_read_placed(&d_read, g->line)->block_start),
                .bottom = litryn_text_display_read_placed(&d_read, g->line)->block_end,
                .rtl = rtl,
                .suppressed = bridge,
                .bent = !bridge && bent,
                .continuation = continuation,
                .continued = continued,
                .opening = opening,
                .paragraph_start = !bridge && cell_start == p->logical_start};
            if (!bridge && c->logical_start)
            {
                r = append_break(&s, targets, &cell, &visits, limits.construction_visits, &cells,
                                 &src.staged);
                if (r != LITRYN_OK)
                {
                    break;
                }
            }
            if (rtl)
            {
                litryn_native_edit_source t = edges[0];
                edges[0] = edges[1];
                edges[1] = t;
            }
            /* A grapheme shaped as several clusters is one caret unit: a cluster starting inside
             * a grapheme (a base's second mark shaped apart from its first, a mark shaped apart
             * from a space, a mark opening a span after its base) keeps its cell, joined to the
             * cell before it (litryn_native_edit_cell.joined_before), so no stop stands between
             * them and Backspace or Delete beside it takes it whole: stops stand at grapheme
             * boundaries only (EDITING "Unicode boundaries"). Across texts, both are texts of one
             * authority; a stop's source lies in its own cell's text. */
            if (!bridge && !continuation && !continued && cells.length > line_cells)
            {
                litryn_native_edit_cell *before =
                    (litryn_native_edit_cell *)cells.data + cells.length - 1;
                const size_t junction = rtl ? cell_start + cell_length : cell_start;
                const bool beside =
                    before->line == cell.line && before->cluster != SIZE_MAX &&
                    before->kind == cell.kind && !before->suppressed && before->bent == cell.bent &&
                    !before->continuation && !before->continued && before->rtl == rtl &&
                    (rtl ? junction == before->start
                         : before->start + before->length == junction) &&
                    (before->target == cell.target ||
                     (litryn_forward_target_at(targets, &near, before->target).kind ==
                          LITRYN_FORWARD_TARGET_TEXT &&
                      litryn_forward_target_at(targets, &near, cell.target).kind ==
                          LITRYN_FORWARD_TARGET_TEXT &&
                      litryn_forward_target_at(targets, &near, before->target).authority ==
                          litryn_forward_target_at(targets, &near, cell.target).authority));
                bool at_boundary = true;
                if (beside)
                {
                    r = grapheme_boundary(&s, &marks, line_id, physical->logical_start,
                                          physical->logical_start + physical->logical_length,
                                          junction, &visits, limits.construction_visits,
                                          &at_boundary);
                    if (r != LITRYN_OK)
                    {
                        break;
                    }
                }
                if (!at_boundary)
                {
                    /* Logically first: the cell before, but in a right-to-left run. */
                    litryn_native_edit_cell *head = rtl ? &cell : before;
                    litryn_native_edit_cell *tail = rtl ? before : &cell;
                    const litryn_native_edit_source none = {SIZE_MAX,
                                                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
                    head->joined_after = true;
                    tail->joined_before = true;
                    head->logical_after_word = tail->logical_before_word = LITRYN_NATIVE_WORD_NONE;
                    /* Each loses its source at the junction: the facing visual edges. */
                    ((litryn_native_edit_source *)src.staged.data)[src.staged.length - 1] = none;
                    edges[0] = none;
                }
            }
            if (cell.bent)
            {
                bent_cell kept = {.cell = cells.length,
                                  .bend = {.place = {turn.place[0], turn.place[1]},
                                           .anchor = {turn.anchor[0], turn.anchor[1]}}};
                memcpy(kept.bend.axes, turn.axes, sizeof(kept.bend.axes));
                r = litryn_vector_append(&bends, &kept, 1);
                if (r != LITRYN_OK)
                {
                    break;
                }
            }
            r = litryn_vector_append(&cells, &cell, 1);
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&src.staged, edges, 2);
            }
        }
        if (r == LITRYN_OK && stands && physical->cluster_count &&
            litryn_text_paragraph_caret_line(p, physical->logical_start, physical->logical_length))
        {
            r = caret_cell(&d, targets, p, line_id, label_end(&d, physical, line_id), turned_end,
                           &too_wide, &cells, &bends, &src.staged);
        }
        while (r == LITRYN_OK && gaps && gap_cursor < gaps->placements.length &&
               ((const litryn_native_gap_placement *)gaps->placements.data)[gap_cursor].line ==
                   line_id)
        {
            if (visits++ == limits.construction_visits)
            {
                r = LITRYN_ERROR_LIMIT;
                break;
            }
            const litryn_native_gap_placement *g =
                &((const litryn_native_gap_placement *)gaps->placements.data)[gap_cursor++];
            const litryn_forward_target held = litryn_forward_target_at(targets, &near, g->target);
            const litryn_forward_target *t = &held;
            litryn_native_edit_cell cell = {.target = g->target,
                                            .page = to32(g->page, &too_wide),
                                            .line = to32(g->line, &too_wide),
                                            .cluster = SIZE_MAX,
                                            .start = g->logical,
                                            .left = g->left,
                                            .right = g->right,
                                            .top = g->top,
                                            .bottom = g->bottom,
                                            .kind = LITRYN_NATIVE_EDIT_VACANT_GAP,
                                            .singleton_right = g->singleton_right};
            litryn_native_edit_source edges[2] = {{SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                                                  {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
            edges[g->singleton_right ? 1 : 0].position = t->gap_position;
            r = litryn_vector_append(&cells, &cell, 1);
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&src.staged, edges, 2);
            }
        }
    }
    if (r == LITRYN_OK)
    {
        litryn_native_edit_cell *captured = cells.data;
        size_t hint = 0;
        for (size_t i = 0; i < cells.length; ++i)
        {
            if (visits++ == limits.construction_visits)
            {
                r = LITRYN_ERROR_LIMIT;
                break;
            }
            if (captured[i].target >= litryn_forward_target_count(targets))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            captured[i].navigation_group =
                litryn_forward_target_at(targets, &hint, captured[i].target).authority;
        }
    }
    /* A passed page holding a target that a new page holds too, or another of that target's
     * paragraph, is read for its word, sentence and paragraph edges: they may change with that
     * text. Cells before flat_end are the new pages'. */
    size_t flat_end = cells.length;
    if (r == LITRYN_OK && fast && passed.length)
    {
        size_t low = SIZE_MAX;
        size_t high = 0;
        const litryn_native_edit_cell *made = cells.data;
        for (size_t i = 0; i < cells.length; ++i)
        {
            low = made[i].target < low ? made[i].target : low;
            high = made[i].target > high ? made[i].target : high;
        }
        r = paragraph_targets(&s, targets, made, cells.length,
                              sparse_edges(&s, targets, cells.length), limits.construction_visits,
                              &visits, &low, &high);
        passed_page *pages = passed.data;
        for (size_t k = 0; r == LITRYN_OK && k < passed.length; ++k)
        {
            const litryn_native_edit_extent e = pages[k].placed.extent;
            if (!cells.length || pages[k].placed.target + e.min_target > high ||
                pages[k].placed.target + e.max_target < low)
            {
                continue;
            }
            pages[k].decoded = cells.length;
            pages[k].count = pages[k].placed.count;
            r = litryn_vector_reserve_exact(&cells, cells.length + pages[k].count);
            for (size_t i = 0; r == LITRYN_OK && i < pages[k].count; ++i)
            {
                litryn_native_edit_cell c = litryn_native_edit_segment_cell(&pages[k].placed, i);
                if (c.target >= litryn_forward_target_count(targets))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                r = litryn_vector_append(&cells, &c, 1);
            }
            for (size_t l = e.min_line; l <= e.max_line; ++l)
            {
                clean[pages[k].placed.line + l] = true;
            }
            /* Its groups must be its targets' authorities, as a new cell's are. */
            const litryn_native_edit_cell *read = (const litryn_native_edit_cell *)cells.data;
            size_t hint = 0;
            for (size_t i = pages[k].decoded; r == LITRYN_OK && i < cells.length; ++i)
            {
                const size_t authority =
                    litryn_forward_target_at(targets, &hint, read[i].target).authority;
                if (read[i].navigation_group != authority)
                {
                    clean[read[i].line] = false;
                    ((litryn_native_edit_cell *)cells.data)[i].navigation_group = authority;
                }
            }
        }
    }
    if (r == LITRYN_OK && too_wide)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (r == LITRYN_OK)
    {
        size_t retained = cells.capacity * sizeof(litryn_native_edit_cell) +
                          src.staged.capacity * sizeof(litryn_native_edit_source);
        if (retained >= limits.storage_bytes || visits >= limits.construction_visits)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        else
        {
            litryn_unicode_word_work word = {0};
            /* Copied cells keep their edges only when the last capture classified them all. */
            const bool *kept = reuse && reuse->interaction && reuse->interaction->words_complete
                                   ? kept_lines.data
                                   : NULL;
            unsigned char *passed_lines = reuse ? reuse->passed : NULL;
            /* With reuse, the targets the cells hold alone; from nothing, every one. */
            const bool sparse = reuse && sparse_edges(&s, targets, cells.length);
            size_t read = 0;
            r = annotate_words(a, &s, targets, &cells, kept, clean, passed_lines, sparse,
                               limits.storage_bytes - retained, limits.construction_visits - visits,
                               &word, &v.words_complete, &read);
            v.edge_targets = read;
            if (r == LITRYN_OK)
            {
                visits += word.visits;
                v.word_bytes = word.bytes;
                v.word_boundaries = word.boundaries;
                v.word_visits = word.visits;
                size_t units = 0;
                r = visits >= limits.construction_visits
                        ? LITRYN_ERROR_LIMIT
                        : annotate_units(a, &s, targets, &cells, kept, clean, passed_lines, sparse,
                                         limits.storage_bytes - retained,
                                         limits.construction_visits - visits, &units, &read);
                visits += units;
                v.edge_targets += read;
            }
        }
    }
    if (r == LITRYN_OK)
    {
        size_t retained = cells.capacity * sizeof(litryn_native_edit_cell) +
                          src.staged.capacity * sizeof(litryn_native_edit_source);
        if (retained >= limits.storage_bytes || visits >= limits.construction_visits)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        else
        {
            limits.storage_bytes -= retained;
            limits.construction_visits -= visits;
            /* The turned cells' bends, a bend per cell (desc.bends). */
            if (bends.length && cells.length)
            {
                r = cells.length > SIZE_MAX / sizeof(*dense)
                        ? LITRYN_ERROR_LIMIT
                        : litryn_allocate(a, cells.length * sizeof(*dense),
                                          _Alignof(litryn_native_edit_bend), (void **)&dense);
                if (r == LITRYN_OK)
                {
                    dense_count = cells.length;
                    memset(dense, 0, dense_count * sizeof(*dense));
                    const bent_cell *kept = bends.data;
                    for (size_t i = 0; r == LITRYN_OK && i < bends.length; ++i)
                    {
                        r = kept[i].cell < dense_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
                        if (r == LITRYN_OK)
                        {
                            dense[kept[i].cell] = kept[i].bend;
                        }
                    }
                }
            }
            /* Framed, each page holds the inspection's page chunk: one per page for both. */
            litryn_native_edit_descriptors desc = {.identity = in.identity,
                                                   .targets = in.edit_target_count,
                                                   .pages = in.pages,
                                                   .lines = in.lines,
                                                   .clusters = in.clusters,
                                                   .cells = cells.data,
                                                   .count = cells.length,
                                                   .page_boxes = in.page_boxes,
                                                   .framed = in.framed,
                                                   .bends = dense,
                                                   .page_lines = in.framed ? in.page_lines : NULL};
            const litryn_native_edit_pages_from pages_from = {.chunks = records};
            /* The index takes the cells rather than copying them; with a records allocator, its
             * chunks are this page by page, a matched page's the last capture's own. */
            if (fast)
            {
                r = r != LITRYN_OK
                        ? r
                        : assemble_passed(a, records, reuse, &desc, cells.data, dense, flat_end,
                                          &passed, clean, &pages_from, limits, &v.geometry);
            }
            else if (r == LITRYN_OK && litryn_allocator_is_valid(records))
            {
                litryn_vector segments = {0};
                litryn_vector built = {0};
                r = litryn_vector_init(&segments, a, sizeof(litryn_native_edit_segment),
                                       _Alignof(litryn_native_edit_segment));
                if (r == LITRYN_OK)
                {
                    r = litryn_vector_init(&built, a, sizeof(const litryn_native_edit_chunk *),
                                           _Alignof(const litryn_native_edit_chunk *));
                }
                if (r == LITRYN_OK)
                {
                    r = page_segments(records, reuse, cells.data, dense, cells.length, clean,
                                      &segments, &built);
                }
                if (r == LITRYN_OK)
                {
                    /* Each segment was built, matched or placed from these cells just now. */
                    r = litryn_native_edit_assemble(a, &desc, cells.capacity, segments.data,
                                                    segments.length, true, &pages_from, limits,
                                                    &v.geometry);
                }
                const litryn_native_edit_chunk *const *made = built.data;
                for (size_t i = 0; i < built.length; ++i)
                {
                    litryn_native_edit_chunk_release(made[i]);
                }
                litryn_vector_destroy(&built);
                litryn_vector_destroy(&segments);
            }
            else if (r == LITRYN_OK)
            {
                r = litryn_native_edit_adopt(a, &desc, cells.capacity, limits, &v.geometry);
            }
            if (r == LITRYN_OK && !fast)
            {
                cells.data = NULL; /* Adopted by the index. */
                cells.length = cells.capacity = 0;
            }
            if (r == LITRYN_OK)
            {
                r = source_finish(&src, &v);
            }
            if (r == LITRYN_OK && v.stop_count != 2 * cells_in(v.geometry))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT; /* Two stops for every cell, in its order. */
            }
            if (r == LITRYN_OK)
            {
                v.visits = visits + litryn_native_edit_construction(v.geometry);
                v.storage_bytes = litryn_native_edit_storage(v.geometry) + source_bytes(&v);
            }
        }
    }
    source_destroy(&src);
    if (dense)
    {
        litryn_deallocate(a, dense, dense_count * sizeof(*dense),
                          _Alignof(litryn_native_edit_bend));
    }
    litryn_vector_destroy(&bends);
    litryn_vector_destroy(&cells);
    litryn_vector_destroy(&marks.marks);
    litryn_vector_destroy(&clean_lines);
    litryn_vector_destroy(&kept_lines);
    litryn_vector_destroy(&passed);
    if (r != LITRYN_OK)
    {
        litryn_native_edit_capture_destroy(&v);
    }
    else
    {
        *out = v;
    }
    return r;
}

/* Page semantic signatures: LEB128, signed values zigzag first, exact. */
/* One line's piece of a page's items part: items [lo, hi) of its run `run`, signed with numbers
 * relative to the piece (its logical start `origin`, and the first of each kind it reads:
 * `base`, those `set` holds), at bytes [offset, offset + length) of the page's signature. The
 * page's bytes give after it the piece's origin and bases relative to the page's. `line`: its
 * line on its page. While a page is signed its numbers are the capture's; in a page chunk the
 * items are relative to their run's first, the origin to the page's logical base and the bases
 * it sets to the page's. */
typedef struct page_piece
{
    size_t offset, length, lo, hi, run, line, origin;
    size_t line_lo, line_hi; /* The items its line's own extent reads, as its move proves them. */
    litryn_page_semantic_base base;
    unsigned set;
} page_piece;

/* A page's semantic signature as a chunk: immutable once built, freed with its last reference,
 * so a later capture of the story whose page reads the same items moved and signs the same rest
 * takes it by reference. Followed by its pieces, one per line in line order, then its `length`
 * bytes: the items part, [0, items_end), then its paragraphs' kinds and gaps. `set`: the kinds
 * whose bases the items part set; `runs`: how many item ranges the page reads. */
typedef struct page_chunk
{
    litryn_allocator allocator;
    size_t references, size;
    size_t length, items_end, lines, runs;
    unsigned set;
} page_chunk;

#define PAGE_HEAD \
    ((sizeof(page_chunk) + _Alignof(page_piece) - 1) / _Alignof(page_piece) * _Alignof(page_piece))

static page_piece *chunk_pieces(const page_chunk *c)
{
    return (page_piece *)(void *)((unsigned char *)(void *)(page_chunk *)c + PAGE_HEAD);
}

static const unsigned char *chunk_bytes(const page_chunk *c)
{
    return (const unsigned char *)(chunk_pieces(c) + c->lines);
}

static void page_chunk_release(const page_chunk *c)
{
    if (c)
    {
        /* Only the count changes after a chunk is built. */
        page_chunk *m = (page_chunk *)(void *)c;
        if (!--m->references)
        {
            litryn_deallocate(m->allocator, m, m->size, _Alignof(page_chunk));
        }
    }
}

/* Per page of litryn_page_semantics.pages: its chunk (NULL: a pending page, whose signature is
 * empty), its first display line and its first run in litryn_page_semantics.runs; its display line
 * chunk's id (zero: none) and its first line's logical start, and whether gaps stand on it. */
typedef struct page_entry
{
    const page_chunk *chunk;
    size_t first_line, run_first;
    litryn_u64 lines;
    size_t logical;
    bool gaps;
} page_entry;

/* A run of a page's items: [lo, hi). */
typedef struct page_run
{
    size_t lo, hi;
} page_run;

/* A page's lines' logical extents, in order (sorting them, and the runs they make). */
typedef struct page_extent
{
    size_t start, end, line;
} page_extent;

/* Sorts n values ascending, bottom-up merges through `scratch` (n values). */
static void sort_sizes(size_t *v, size_t *scratch, size_t n)
{
    for (size_t width = 1; width < n; width *= 2)
    {
        for (size_t lo = 0; lo < n; lo += 2 * width)
        {
            const size_t mid = lo + width < n ? lo + width : n;
            const size_t hi = lo + 2 * width < n ? lo + 2 * width : n;
            size_t i = lo, j = mid, k = lo;
            while (i < mid && j < hi)
            {
                scratch[k++] = v[j] < v[i] ? v[j++] : v[i++];
            }
            while (i < mid)
            {
                scratch[k++] = v[i++];
            }
            while (j < hi)
            {
                scratch[k++] = v[j++];
            }
        }
        memcpy(v, scratch, n * sizeof(*v));
    }
}

/* Whether a sorted list of starts holds one in [low, high). */
static bool starts_within(const size_t *starts, size_t count, size_t low, size_t high)
{
    size_t lo = 0, hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (starts[mid] < low)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < count && starts[lo] < high;
}

typedef struct semantic_writer
{
    litryn_vector *bytes;
    litryn_page_semantic_base base;
    bool component, target, authority, source;
    litryn_result status;
    /* The last fragment read: consecutive mappings usually share it. */
    bool fragment;
    litryn_authored_handle text;
    size_t index;
    litryn_authored_text_fragment_kind kind;
    litryn_result kind_status;
    unsigned char pending[256]; /* Written in runs, not a vector append per number. */
    size_t used;
} semantic_writer;

static void sem_flush(semantic_writer *w)
{
    if (w->status == LITRYN_OK && w->used)
    {
        w->status = litryn_vector_append(w->bytes, w->pending, w->used);
    }
    w->used = 0;
}

static void sem_put(semantic_writer *w, litryn_u64 x)
{
    if (w->used > sizeof(w->pending) - 10)
    {
        sem_flush(w);
    }
    do
    {
        const unsigned char low = (unsigned char)(x & 0x7fu);
        x >>= 7;
        w->pending[w->used++] = (unsigned char)(low | (x ? 0x80u : 0u));
    } while (x);
}

static void sem_signed(semantic_writer *w, litryn_i64 x)
{
    const litryn_u64 u = (litryn_u64)x;
    sem_put(w, (u << 1) ^ (x < 0 ? UINT64_MAX : 0));
}

/* A number relative to the page's base for its kind: the first one the page reads. None is its
 * own value. */
static void sem_relative(semantic_writer *w, size_t value, bool *set, size_t *base)
{
    if (value == SIZE_MAX)
    {
        sem_put(w, 0);
        return;
    }
    if (!*set)
    {
        *set = true;
        *base = value;
    }
    sem_put(w, 1);
    sem_signed(w, (litryn_i64)(value - *base));
}

/* A target as cells read it: its kind and authority, and with sources its marker origin and gap
 * position, which only a persistent empty paragraph's, an inline object's and a gap's cell
 * take. */
static void sem_target(semantic_writer *w, const litryn_forward_targets *targets, size_t id,
                       bool sources)
{
    sem_relative(w, id, &w->target, &w->base.target);
    if (id == SIZE_MAX || id >= litryn_forward_target_count(targets))
    {
        return;
    }
    const litryn_forward_target held = litryn_forward_target_at(targets, NULL, id);
    const litryn_forward_target *t = &held;
    /* Not its extent: only word edges read that, and annotate_words reads each target whole. */
    sem_put(w, (litryn_u64)t->kind);
    sem_relative(w, t->authority, &w->authority, &w->base.authority);
    sem_put(
        w,
        t->authority < targets->authorities.length
            ? (litryn_u64)((const litryn_visual_authority *)targets->authorities.data)[t->authority]
                      .kind +
                  1
            : 0);
    if (sources)
    {
        sem_relative(w, t->gap_position, &w->source, &w->base.source);
        /* A target with no marker origin (a Text's) gives no position: an absolute zero there
         * would make every later origin on the page absolute, an edit before the page changing
         * its signature. */
        sem_relative(w, t->marker_origin.length ? t->marker_origin.start : SIZE_MAX, &w->source,
                     &w->base.source);
        sem_put(w, t->marker_origin.length);
    }
}

static void sem_forward(semantic_writer *w, const litryn_evaluated_snapshot *s, size_t forward)
{
    sem_put(w, forward == SIZE_MAX || forward >= s->forward_count
                   ? 0
                   : (litryn_u64)s->forwards[forward].state + 1);
}

/* The page's items, [lo, hi), and their mappings, relative to the page: the items part. */
static litryn_result sign_items(semantic_writer *w, const litryn_evaluated_snapshot *s,
                                const litryn_forward_targets *targets,
                                const litryn_authored_result *authored, size_t from, size_t lo,
                                size_t hi)
{
    size_t at = 0;
    size_t cursor = 0;
    size_t hint = 0;
    for (size_t i = lo; i < hi; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(s, &at, i);
        const litryn_text_item *t = &item;
        sem_put(w, (litryn_u64)t->kind + 1);
        sem_put(w, (litryn_u64)t->suppression);
        sem_signed(w, (litryn_i64)(t->logical_start - from));
        sem_put(w, t->logical_length);
        sem_put(w, t->mapping_count);
        for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
        {
            const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(s, &cursor, j);
            const litryn_evaluated_mapping *m = &mapping;
            sem_put(w, (litryn_u64)m->source.owner.domain);
            sem_put(w, (litryn_u64)m->source.role);
            sem_signed(w, (litryn_i64)(m->source.logical_start - from));
            sem_put(w, m->source.logical_length);
            sem_put(w, m->source.generated_start);
            sem_put(w, m->source.generated_length);
            /* Only a target's mappings give cells their stops' source positions: an inline
             * object's (a field's generated label among them) its construct's whole origin. */
            litryn_authored_origin origin = m->source.origin;
            const size_t mapped = litryn_forward_mapping_target(targets, &hint, j);
            if (mapped != SIZE_MAX && mapped < litryn_forward_target_count(targets))
            {
                const litryn_forward_target object =
                    litryn_forward_target_at(targets, &hint, mapped);
                origin =
                    object.kind == LITRYN_FORWARD_TARGET_OBJECT ? object.marker_origin : origin;
            }
            sem_relative(w, mapped != SIZE_MAX ? origin.start : SIZE_MAX, &w->source,
                         &w->base.source);
            sem_put(w, mapped != SIZE_MAX ? origin.length : 0);
            if (m->source.logical_length && m->source.owner.domain == LITRYN_FLOW_AUTHORED)
            {
                if (!w->fragment || w->text.index != m->source.text.index ||
                    w->index != m->source.fragment_index)
                {
                    litryn_authored_text_fragment f = {0};
                    w->kind_status = litryn_authored_result_text_fragment(
                        authored, m->source.text, m->source.fragment_index, &f);
                    w->kind = f.kind;
                    w->fragment = true;
                    w->text = m->source.text;
                    w->index = m->source.fragment_index;
                }
                sem_put(w, w->kind_status == LITRYN_OK ? (litryn_u64)w->kind + 1 : 0);
            }
            else
            {
                sem_put(w, 0);
            }
            sem_relative(w, m->component, &w->component, &w->base.component);
            sem_forward(w, s, m->forward);
            sem_target(w, targets, mapped, false);
        }
    }
    sem_put(w, 0);
    return w->status;
}

/* A page's items: the item ending just before `low` (a hard line's break coverage reads it)
 * through the last starting before `high`. */
/* Where a walk forward through a snapshot's items stands (item_range_from): its chunk and the
 * last range's end. */
typedef struct item_walk
{
    size_t at, last;
} item_walk;

static void item_range_from(const litryn_evaluated_snapshot *s, item_walk *w, size_t low,
                            size_t high, size_t *first, size_t *end)
{
    size_t probes = 0;
    /* A range following the last starts at or just before the last's end item. */
    const size_t lo =
        litryn_text_item_search(&s->records, &w->at, LITRYN_TEXT_ITEM_ENDS_PAST, low,
                                w->last != SIZE_MAX && w->last ? w->last - 1 : w->last, &probes);
    *first = lo ? lo - 1 : 0;
    /* The first starting at or past `high`, never before *first. Reaching holds for a suffix of
     * the items, so when *first falls short the answer is past it: a line holds a few items, so
     * they are galloped over from *first, then the last step searched. */
    const litryn_text_itemization_view *v = &s->records;
    size_t below = *first; /* Every item before it falls short, or *end is *first anyway. */
    size_t hi = *first;
    for (size_t step = 1; hi < v->item_count; step *= 2)
    {
        const litryn_text_item t = litryn_text_item_at(v, &w->at, hi);
        if (litryn_text_item_reaches(&t, LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST, high))
        {
            break;
        }
        below = hi + 1;
        hi = step < v->item_count - hi ? hi + step : v->item_count;
    }
    while (below < hi)
    {
        const size_t mid = below + (hi - below) / 2;
        const litryn_text_item t = litryn_text_item_at(v, &w->at, mid);
        if (litryn_text_item_reaches(&t, LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST, high))
        {
            hi = mid;
        }
        else
        {
            below = mid + 1;
        }
    }
    *end = hi;
    w->last = hi;
}

static void item_range(const litryn_evaluated_snapshot *s, size_t low, size_t high, size_t *first,
                       size_t *end)
{
    item_walk w = {.at = 0, .last = SIZE_MAX};
    item_range_from(s, &w, low, high, first, end);
}

enum
{
    SET_COMPONENT = 1,
    SET_TARGET = 2,
    SET_AUTHORITY = 4,
    SET_SOURCE = 8
};

/* How much each kind's values moved between two pages: one delta per kind, or the pages differ. */
typedef struct deltas
{
    bool have[4];
    size_t by[4];
} deltas;

static bool moved(size_t now, size_t was, deltas *d, size_t kind)
{
    if (now == SIZE_MAX || was == SIZE_MAX)
    {
        return now == was;
    }
    if (!d->have[kind])
    {
        d->have[kind] = true;
        d->by[kind] = now - was;
        return true;
    }
    return now - was == d->by[kind];
}

/* Whether a supplier's origin and the previous one's are alike: a source position (authored, or
 * source trivia) moved by the line's one source delta; a generated one, which is no source
 * position and stays 0 wherever the text moves (semantic_flow.h), the same. */
static bool origin_moved(const litryn_text_supplier *u, size_t now, size_t was, deltas *d)
{
    return u->owner.domain == LITRYN_FLOW_AUTHORED || u->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA
               ? moved(now, was, d, 3)
               : now == was;
}

/* Whether mapping target g and the previous one, h, are alike: moved by one delta (edit target),
 * of one kind, their authorities moved by one delta (authority) and of one kind. An inline
 * object's stops are its construct's two ends, so its whole origin moves by the line's source
 * delta with its length kept: a footnote whose body changed shows the same marker, its end moved.
 */
static bool same_target(const litryn_forward_targets *t, const litryn_forward_targets *pt, size_t g,
                        size_t h, deltas *d)
{
    if (!moved(g, h, d, 1))
    {
        return false;
    }
    if (g == SIZE_MAX)
    {
        return true;
    }
    const litryn_visual_authority *ax = t->authorities.data;
    const litryn_visual_authority *ay = pt->authorities.data;
    if (g >= litryn_forward_target_count(t) || h >= litryn_forward_target_count(pt))
    {
        return false;
    }
    const litryn_forward_target x = litryn_forward_target_at(t, NULL, g);
    const litryn_forward_target y = litryn_forward_target_at(pt, NULL, h);
    if (x.kind != y.kind || !moved(x.authority, y.authority, d, 2))
    {
        return false;
    }
    if (x.kind == LITRYN_FORWARD_TARGET_OBJECT &&
        (x.marker_origin.source_entry != y.marker_origin.source_entry ||
         x.marker_origin.length != y.marker_origin.length ||
         !moved(x.marker_origin.start, y.marker_origin.start, d, 3)))
    {
        return false;
    }
    return x.authority == SIZE_MAX ||
           (x.authority < t->authorities.length && y.authority < pt->authorities.length &&
            ax[x.authority].kind == ay[y.authority].kind);
}

/* Whether a supplier and the previous one add alike: domain, forward declaration's state and
 * component moved by one delta (component). */
static bool same_supplier(const litryn_evaluated_snapshot *s, const litryn_text_supplier *u,
                          const litryn_evaluated_snapshot *ps, const litryn_text_supplier *v,
                          deltas *d)
{
    if (u->owner.occurrence >= s->occurrence_count || v->owner.occurrence >= ps->occurrence_count ||
        u->owner.domain != v->owner.domain)
    {
        return false;
    }
    const litryn_evaluated_occurrence *uo = &s->occurrences[u->owner.occurrence];
    const litryn_evaluated_occurrence *vo = &ps->occurrences[v->owner.occurrence];
    const size_t fu = uo->forward < s->forward_count ? s->forwards[uo->forward].state + 1u : 0;
    const size_t fv = vo->forward < ps->forward_count ? ps->forwards[vo->forward].state + 1u : 0;
    return fu == fv && moved(uo->component, vo->component, d, 0);
}

/* Whether item i, in place a of its itemization, and the previous item j, in place b of a chunk
 * other than a's, hold equal records moved: kind, suppression, length and place from the line's
 * start (from, pfrom); each mapping's every field, its place from the line's start and its source
 * origin moved by one delta (source); its supplier alike, the same Text (locator); its generated
 * bytes; its target alike. What one held chunk shows by being the same, this shows record by record
 * (an edit in the paragraph's own Text makes it a new chunk). */
static bool same_item_records(const litryn_evaluated_snapshot *s, const litryn_forward_targets *t,
                              const litryn_text_chunk_place *a, size_t i, size_t from,
                              const litryn_evaluated_snapshot *ps, const litryn_forward_targets *pt,
                              const litryn_text_chunk_place *b, size_t j, size_t pfrom, deltas *d)
{
    const litryn_text_chunk *ka = a->chunk;
    const litryn_text_chunk *kb = b->chunk;
    const litryn_text_item_record ur = litryn_text_chunk_item(ka, i - a->item);
    const litryn_text_item_record vr = litryn_text_chunk_item(kb, j - b->item);
    const litryn_text_item_record *u = &ur;
    const litryn_text_item_record *v = &vr;
    if (u->kind != v->kind || u->suppression != v->suppression ||
        u->logical_length != v->logical_length || u->mapping_count != v->mapping_count ||
        a->logical + u->logical_start - from != b->logical + v->logical_start - pfrom ||
        u->first_mapping + u->mapping_count > ka->mapping_count ||
        v->first_mapping + v->mapping_count > kb->mapping_count)
    {
        return false;
    }
    for (size_t m = 0; m < u->mapping_count; ++m)
    {
        const litryn_text_mapping_record xr = litryn_text_chunk_mapping(ka, u->first_mapping + m);
        const litryn_text_mapping_record yr = litryn_text_chunk_mapping(kb, v->first_mapping + m);
        const litryn_text_mapping_record *x = &xr;
        const litryn_text_mapping_record *y = &yr;
        if (x->supplier >= ka->supplier_count || y->supplier >= kb->supplier_count ||
            x->generated_start != y->generated_start ||
            x->generated_length != y->generated_length || x->fragment_index != y->fragment_index ||
            x->source_entry != y->source_entry || x->origin_occurrence != y->origin_occurrence ||
            x->origin_role != y->origin_role || x->origin_length != y->origin_length ||
            x->logical_length != y->logical_length || x->role != y->role ||
            a->logical + x->logical_start - from != b->logical + y->logical_start - pfrom)
        {
            return false;
        }
        if (x->generated_length && (x->generated_start > ka->byte_count ||
                                    x->generated_length > ka->byte_count - x->generated_start ||
                                    y->generated_start > kb->byte_count ||
                                    y->generated_length > kb->byte_count - y->generated_start ||
                                    memcmp(ka->bytes + x->generated_start,
                                           kb->bytes + y->generated_start, x->generated_length)))
        {
            return false;
        }
        const litryn_text_supplier *us = &s->records.suppliers[a->supplier + x->supplier];
        const litryn_text_supplier *vs = &ps->records.suppliers[b->supplier + y->supplier];
        if (!same_supplier(s, us, ps, vs, d) ||
            !origin_moved(us, us->origin_base + x->origin_start, vs->origin_base + y->origin_start,
                          d) ||
            !same_target(
                t, pt, litryn_forward_mapping_target(t, NULL, a->mapping + u->first_mapping + m),
                litryn_forward_mapping_target(pt, NULL, b->mapping + v->first_mapping + m), d))
        {
            return false;
        }
    }
    return true;
}

/* Whether page p's items part is the previous page's moved: every item it reads lies in a chunk
 * the previous page read at the same place among its items (the same held chunk, so the same
 * records), at the same distance from the page's start, and what each supplier adds (domain,
 * component, forward declaration's state, origin) and each mapping's target (its kind,
 * authority and authority's kind) moved by one delta per kind. The fragment kinds follow from
 * the chunk: its Texts are the same nodes. An item in another chunk than the previous one's, or
 * in the same chunk whose suppliers moved apart (a paragraph around a note's body that changed),
 * is compared record by record (same_item_records), its own suppliers alone. */
static bool same_items(const litryn_evaluated_snapshot *s, const litryn_forward_targets *t,
                       size_t lo, size_t hi, size_t from, const litryn_evaluated_snapshot *ps,
                       const litryn_forward_targets *pt, size_t plo, size_t phi, size_t pfrom,
                       deltas *d)
{
    if (hi - lo != phi - plo)
    {
        return false;
    }
    const litryn_text_itemization_view *x = &s->records;
    const litryn_text_itemization_view *y = &ps->records;
    size_t hx = 0;
    size_t hy = 0;
    size_t cx = 0;
    size_t cy = 0;
    for (size_t i = lo, j = plo; i < hi;)
    {
        const litryn_text_chunk_place *a = &x->chunks[litryn_text_chunk_of_item(x, &cx, i)];
        const litryn_text_chunk_place *b = &y->chunks[litryn_text_chunk_of_item(y, &cy, j)];
        const litryn_text_chunk *k = a->chunk;
        if (k != b->chunk)
        {
            if (!same_item_records(s, t, a, i, from, ps, pt, b, j, pfrom, d))
            {
                return false;
            }
            ++i;
            ++j;
            continue;
        }
        if (i - a->item != j - b->item || a->logical - from != b->logical - pfrom)
        {
            return false;
        }
        const size_t first = i - a->item;
        const size_t last = hi - a->item < k->item_count ? hi - a->item : k->item_count;
        const deltas before = *d;
        bool together = true;
        for (size_t q = 0; together && q < k->supplier_count; ++q)
        {
            const litryn_text_supplier *u = &x->suppliers[a->supplier + q];
            const litryn_text_supplier *v = &y->suppliers[b->supplier + q];
            together =
                same_supplier(s, u, ps, v, d) && origin_moved(u, u->origin_base, v->origin_base, d);
        }
        /* One record of targets both hold moved whole: its ids, authority and objects' origins
         * by one difference each. */
        litryn_forward_shared shared;
        if (together && litryn_forward_chunk_shared(t, cx, pt, cy, &shared))
        {
            together = (!shared.targets || moved(shared.target, shared.was_target, d, 1)) &&
                       moved(shared.authority, shared.authority, d, 2) &&
                       (!shared.objects || moved(shared.source, shared.was_source, d, 3));
            if (together)
            {
                i += last - first;
                j += last - first;
                continue;
            }
        }
        if (!together)
        {
            *d = before;
            for (size_t r = first; r < last; ++r, ++i, ++j)
            {
                if (!same_item_records(s, t, a, i, from, ps, pt, b, j, pfrom, d))
                {
                    return false;
                }
            }
            continue;
        }
        for (size_t r = first; r < last; ++r)
        {
            const litryn_text_item_record record = litryn_text_chunk_item(k, r);
            const litryn_text_item_record *item = &record;
            for (size_t m = item->first_mapping; m < item->first_mapping + item->mapping_count; ++m)
            {
                if (!same_target(t, pt, litryn_forward_mapping_target(t, &hx, a->mapping + m),
                                 litryn_forward_mapping_target(pt, &hy, b->mapping + m), d))
                {
                    return false;
                }
            }
        }
        i += last - first;
        j += last - first;
    }
    return true;
}

/* Whether two lines' block positions differ by one amount, *by. */
static bool block_moved(const litryn_glyph_geometry_line *a, const litryn_glyph_geometry_line *b,
                        litryn_i64 *by)
{
    const litryn_i64 start = (litryn_i64)a->block_start - (litryn_i64)b->block_start;
    *by = start;
    return (litryn_i64)a->baseline - (litryn_i64)b->baseline == start &&
           (litryn_i64)a->block_end - (litryn_i64)b->block_end == start;
}

/* Whether line li's regions start `by` below line ml's: a framed line's top stops at its box's
 * (framed_top), as a column's first line raised by a first baseline does. */
static bool top_moved(const litryn_text_display_view *d, size_t li,
                      const litryn_text_display_view *o, size_t ml, litryn_i64 by)
{
    return framed_top(d, li, (int64_t)litryn_text_display_line_placed(d, li)->block_start) -
               framed_top(o, ml, (int64_t)litryn_text_display_line_placed(o, ml)->block_start) ==
           by;
}

/* Whether line li of d and line ml of o have equal signatures (what their records follow from
 * apart from their positions). */
static bool same_signature(const litryn_text_display_view *d, size_t li,
                           const litryn_text_display_view *o, size_t ml)
{
    if (!d->line_signature_ends || !o->line_signature_ends)
    {
        return false;
    }
    const size_t a = li ? d->line_signature_ends[li - 1] : 0;
    const size_t b = ml ? o->line_signature_ends[ml - 1] : 0;
    const size_t n = d->line_signature_ends[li] - a;
    return n && n == o->line_signature_ends[ml] - b &&
           !memcmp(d->line_signatures + a, o->line_signatures + b, n);
}

/* The proof that line li reads line ml's items moved (from SIZE_MAX: it does not). */
static litryn_line_move
prove_line(const litryn_text_display_view *d, const litryn_evaluated_snapshot *s,
           const litryn_forward_targets *targets, size_t li, const litryn_text_display_view *o,
           const litryn_evaluated_snapshot *ps, const litryn_forward_targets *previous_targets,
           size_t ml, item_walk *walks)
{
    litryn_line_move m = {.from = SIZE_MAX};
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line *line = &line_value;
    const litryn_glyph_geometry_line was_value = litryn_text_display_line_at(o, ml);
    const litryn_glyph_geometry_line *was = &was_value;
    litryn_i64 dy = 0;
    if (!line->cluster_count || line->cluster_count != was->cluster_count ||
        line->logical_length != was->logical_length || !block_moved(line, was, &dy) ||
        !top_moved(d, li, o, ml, dy) || line->paragraph >= s->paragraph_count ||
        was->paragraph >= ps->paragraph_count ||
        s->paragraphs[line->paragraph].kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY ||
        ps->paragraphs[was->paragraph].kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY ||
        s->paragraphs[line->paragraph].transient || ps->paragraphs[was->paragraph].transient)
    {
        return m;
    }
    size_t lo = 0, hi = 0, plo = 0, phi = 0;
    item_range_from(s, &walks[0], line->logical_start, line->logical_start + line->logical_length,
                    &lo, &hi);
    item_range_from(ps, &walks[1], was->logical_start, was->logical_start + was->logical_length,
                    &plo, &phi);
    deltas by = {0};
    if (!same_items(s, targets, lo, hi, line->logical_start, ps, previous_targets, plo, phi,
                    was->logical_start, &by))
    {
        return m;
    }
    return (litryn_line_move){
        .from = ml,
        .lo = lo,
        .hi = hi,
        .was_lo = plo,
        .component = by.by[0],
        .target = by.by[1],
        .authority = by.by[2],
        .source = by.by[3],
        .inline_by = (litryn_i64)line->inline_origin - (litryn_i64)was->inline_origin,
        .block_by = dy,
        .have = (unsigned char)((by.have[0] ? 1u : 0u) | (by.have[1] ? 2u : 0u) |
                                (by.have[2] ? 4u : 0u) | (by.have[3] ? 8u : 0u))};
}

litryn_result litryn_line_moves_create(litryn_allocator a, const litryn_render_frame *frame,
                                       const litryn_forward_targets *targets,
                                       const litryn_native_gap_placements *gaps,
                                       const litryn_render_frame *previous,
                                       const litryn_forward_targets *previous_targets,
                                       litryn_vector *out)
{
    if (!frame || !targets || !previous || !previous_targets || !out ||
        (gaps && gaps->frame != frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_text_display_view o;
    litryn_evaluated_snapshot s;
    litryn_evaluated_snapshot ps;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_text_display_get(litryn_render_frame_display(previous), &o));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(previous), &ps));
    if (targets->view != litryn_render_frame_semantics(frame) ||
        previous_targets->view != litryn_render_frame_semantics(previous) ||
        targets->mapping_count != s.mapping_count ||
        previous_targets->mapping_count != ps.mapping_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector v = {0};
    TRY(litryn_vector_init(&v, a, sizeof(litryn_line_move), _Alignof(litryn_line_move)));
    if (!d.line_matches || !d.line_count)
    {
        *out = v;
        return LITRYN_OK;
    }
    litryn_result r = litryn_vector_reserve_exact(&v, d.line_count);
    const litryn_native_gap_placement *placed = gaps ? gaps->placements.data : NULL;
    size_t gap = 0;
    /* The display names one line of equal signature, which in repeated text may be another
     * paragraph's: then the line at the shift a single edit gives every later line, and the last
     * proved line's, are tried too, each of equal signature. */
    const long long shift = (long long)d.line_count - (long long)o.line_count;
    long long proved = 0;
    bool have_proved = false;
    /* Each snapshot's items, walked forward as lines are proved in order. */
    item_walk walks[2] = {{.at = 0, .last = SIZE_MAX}, {.at = 0, .last = SIZE_MAX}};
    for (size_t li = 0, page = 0; r == LITRYN_OK && li < d.line_count; ++li)
    {
        litryn_line_move m = {.from = SIZE_MAX};
        /* A pending page's lines hold no records to prove: none moved. */
        const size_t pending = skipped_end(&d, NULL, li, &page);
        if (pending != li)
        {
            litryn_line_move *none = (litryn_line_move *)v.data + li; /* Reserved above. */
            for (size_t k = 0; k < pending - li; ++k)
            {
                none[k] = m;
            }
            v.length = pending;
            li = pending - 1;
            continue;
        }
        while (gaps && gap < gaps->placements.length && placed[gap].line < li)
        {
            ++gap;
        }
        const bool gapped = gaps && gap < gaps->placements.length && placed[gap].line == li;
        const size_t candidates[3] = {
            d.line_matches[li],
            (long long)li - shift >= 0 ? (size_t)((long long)li - shift) : SIZE_MAX,
            have_proved && (long long)li + proved >= 0 ? (size_t)((long long)li + proved)
                                                       : SIZE_MAX};
        for (size_t k = 0; !gapped && d.line_matches[li] != SIZE_MAX && k < 3 && m.from == SIZE_MAX;
             ++k)
        {
            const size_t ml = candidates[k];
            /* A pending line holds no records to prove. */
            if (ml >= o.exact_lines || !litryn_text_display_line_exact(&o, ml) ||
                (k && (ml == candidates[0] || (k == 2 && ml == candidates[1]))))
            {
                continue;
            }
            if (k && !same_signature(&d, li, &o, ml))
            {
                continue;
            }
            m = prove_line(&d, &s, targets, li, &o, &ps, previous_targets, ml, walks);
        }
        if (m.from != SIZE_MAX)
        {
            proved = (long long)m.from - (long long)li;
            have_proved = true;
        }
        r = litryn_vector_append(&v, &m, 1);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

litryn_result litryn_line_moves_add_pages(const litryn_render_frame *frame,
                                          const litryn_forward_targets *targets,
                                          const litryn_native_gap_placements *gaps,
                                          const litryn_render_frame *previous,
                                          const litryn_forward_targets *previous_targets,
                                          const size_t *same_pages, litryn_vector *moves)
{
    if (!frame || !targets || !previous || !previous_targets || !same_pages || !moves ||
        (gaps && gaps->frame != frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_text_display_view o;
    litryn_evaluated_snapshot s;
    litryn_evaluated_snapshot ps;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_text_display_get(litryn_render_frame_display(previous), &o));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(previous), &ps));
    if (targets->view != litryn_render_frame_semantics(frame) ||
        previous_targets->view != litryn_render_frame_semantics(previous) ||
        targets->mapping_count != s.mapping_count ||
        previous_targets->mapping_count != ps.mapping_count || moves->length != d.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_gap_placement *placed = gaps ? gaps->placements.data : NULL;
    size_t gap = 0;
    item_walk walks[2] = {{.at = 0, .last = SIZE_MAX}, {.at = 0, .last = SIZE_MAX}};
    for (size_t p = 0; d.matches && p < d.page_count; ++p)
    {
        const size_t q = d.matches[p];
        if (q == SIZE_MAX || same_pages[p] != SIZE_MAX || q >= o.page_count || p >= d.exact_pages ||
            q >= o.exact_pages || d.page_store[p].line_count != o.page_store[q].line_count)
        {
            continue;
        }
        litryn_line_move *m = moves->data;
        for (size_t k = 0; k < d.page_store[p].line_count; ++k)
        {
            const size_t li = d.page_store[p].first_line + k;
            while (gaps && gap < gaps->placements.length && placed[gap].line < li)
            {
                ++gap;
            }
            const bool gapped = gaps && gap < gaps->placements.length && placed[gap].line == li;
            if (!gapped && m[li].from == SIZE_MAX)
            {
                m[li] = prove_line(&d, &s, targets, li, &o, &ps, previous_targets,
                                   o.page_store[q].first_line + k, walks);
            }
        }
    }
    return LITRYN_OK;
}

/* Line li, proved moved from line m.from of the last display (litryn_line_moves_create): its
 * cells are that line's of the last capture, moved by the proof's differences (target), the two
 * lines' (logical start, cluster, line) and their origins', when every one is a text cluster or a
 * source break (no other kind reads only the line). *passed false: nothing appended, the line is
 * built. */
/* Line li, proved moved from line m.from of the last display (litryn_line_move): its cells are
 * that line's of the last index, each moved by the two lines' differences (cluster, line, start,
 * positions) and the proof's (target, authority). With ranges (an index assembled from chunks),
 * they stand as the range of the last index's segment holding them, joined to the range before
 * when it continues it, unread but for their kinds; else they are copied into cells. Its stops'
 * sources move with it; a line it gave no cells passes with none. *passed false: nothing added,
 * the line is built. */
static litryn_result pass_line(const litryn_text_display_view *d, const litryn_inspection_reuse *u,
                               size_t li, size_t *visits, size_t limit, litryn_vector *cells,
                               litryn_vector *ranges, source_builder *src, litryn_allocator share,
                               bool *passed)
{
    *passed = false;
    const litryn_line_move *m = &u->lines[li];
    litryn_text_display_view o;
    TRY(litryn_text_display_get(u->previous_display, &o));
    if (m->from >= o.line_count)
    {
        return m->from == SIZE_MAX ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t ml = m->from;
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line *line = &line_value;
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(&o, ml);
    /* Line ml's cells in the last index: a run of its page's segment, in line order. */
    size_t first = 0;
    size_t end = 0;
    TRY(page_range(u->interaction->geometry, was.page, visits, limit, &first, &end));
    litryn_native_edit_segment g = {0};
    size_t at = 0;
    size_t count = 0;
    size_t from = first;
    unsigned kinds = 0;
    bool ran = false; /* Its count and kinds from the chunk's line table. */
    for (size_t k = first; k < end && !count; ++k)
    {
        from = k;
        TRY(litryn_native_edit_segment_get(u->interaction->geometry, k, &g));
        size_t lo = 0;
        size_t hi = g.count;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (litryn_native_edit_segment_cell(&g, mid).line < ml)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        at = lo;
        size_t stop = 0;
        ran = at < g.count && litryn_native_edit_segment_cell(&g, at).line == ml &&
              litryn_native_edit_segment_line_run(&g, at, &stop, &kinds);
        count = ran ? stop - at : 0;
        while (!ran && at + count < g.count &&
               litryn_native_edit_segment_cell(&g, at + count).line == ml)
        {
            ++count;
        }
    }
    if (!count)
    {
        /* Line ml had no cells in the last index, which built every cell of each exact page's
         * lines in line order (so the search above finds any): no cluster of it had a stop (its
         * regions read-only, as a note's number where its body is collected). Its regions are
         * that line's moved (bit 1) and its clusters, items and targets proved alike, so it has
         * none now either: passed with nothing to add. A line of a page the last index did not
         * build (pending there) is built: it has no regions to move, nor is it matched. */
        *passed = u->passed && (u->passed[li] & 1u) && ml < o.exact_lines;
        return LITRYN_OK;
    }
    if (!(m->have & 2u))
    {
        return LITRYN_OK; /* A line with clusters and no cells is built: nothing to pass. */
    }
    if (*visits > limit || count > limit - *visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *visits += count;
    if (ranges && (m->have & 4u))
    {
        const unsigned passable =
            1u << LITRYN_NATIVE_EDIT_TEXT_CLUSTER | 1u << LITRYN_NATIVE_EDIT_SOURCE_BREAK;
        bool usable = li < UINT32_MAX && line->page < UINT32_MAX && (!ran || !(kinds & ~passable));
        for (size_t i = 0; !ran && i < count && usable; ++i)
        {
            const unsigned char kind = g.cells[at + i].kind;
            usable =
                kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER || kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK;
        }
        if (!usable)
        {
            return LITRYN_OK;
        }
        /* Unsigned wraparound is defined; each number a cell holds lands on its new one. */
        litryn_native_edit_segment moved = litryn_native_edit_segment_range(&g, at, at + count);
        moved.page = line->page;
        moved.target = g.target + m->target;
        moved.line = g.line + (li - ml);
        moved.cluster = g.cluster - was.first_cluster + line->first_cluster;
        moved.start = g.start - was.logical_start + line->logical_start;
        moved.navigation_group = g.navigation_group + m->authority;
        moved.x = g.x + m->inline_by;
        moved.y = g.y + m->block_by;
        TRY(source_pass(src, u->interaction, 2 * (g.first_cell + at), 2 * count,
                        (m->have & 8u) ? m->source : 0, share));
        passed_page *last =
            ranges->length ? (passed_page *)ranges->data + ranges->length - 1 : NULL;
        if (!last || last->from != from || !litryn_native_edit_segment_join(&last->placed, &moved))
        {
            const passed_page pass = {.placed = moved, .from = from};
            TRY(litryn_vector_append(ranges, &pass, 1));
        }
        *passed = true;
        return LITRYN_OK;
    }
    const size_t base = cells->length;
    TRY(litryn_vector_reserve(cells, base + count));
    bool usable = li < UINT32_MAX && line->page < UINT32_MAX;
    for (size_t i = 0; i < count && usable; ++i)
    {
        litryn_native_edit_cell c = litryn_native_edit_segment_cell(&g, at + i);
        usable =
            c.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER || c.kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK;
        c.target += m->target;
        c.page = (litryn_u32)line->page;
        c.line = (litryn_u32)li;
        if (c.cluster != SIZE_MAX)
        {
            c.cluster = c.cluster - was.first_cluster + line->first_cluster;
        }
        c.start = c.start - was.logical_start + line->logical_start;
        c.left += m->inline_by;
        c.right += m->inline_by;
        c.top += m->block_by;
        c.bottom += m->block_by;
        if (!u->interaction->words_complete)
        {
            c.logical_before_word = c.logical_after_word = LITRYN_NATIVE_WORD_NONE;
        }
        TRY(litryn_vector_append(cells, &c, 1)); /* Reserved: cannot fail. */
    }
    if (!usable)
    {
        cells->length = base;
        return LITRYN_OK;
    }
    /* Its stops' sources move with its origins: the line's chunk referenced when it can be. */
    const litryn_result r = source_pass(src, u->interaction, 2 * (g.first_cell + at), 2 * count,
                                        (m->have & 8u) ? m->source : 0, share);
    if (r != LITRYN_OK)
    {
        cells->length = base;
        return r;
    }
    *passed = true;
    return LITRYN_OK;
}

/* Every display line's logical start, sorted, made when first asked for: only a page whose lines'
 * extents leave a gap between them (a page holding its column's footnotes holds the text's lines
 * and the notes' far after them) asks whether another page's line starts there. */
typedef struct line_starts
{
    litryn_allocator allocator;
    const litryn_text_display_view *display;
    size_t *starts; /* Twice the display's lines: the starts, then room to sort them. */
} line_starts;

static void line_starts_destroy(line_starts *l)
{
    if (l->starts)
    {
        litryn_deallocate(l->allocator, l->starts, 2 * l->display->line_count * sizeof(size_t),
                          _Alignof(size_t));
        l->starts = NULL;
    }
}

/* Whether a line of the display starts in [low, high). */
static litryn_result line_starts_within(line_starts *l, size_t low, size_t high, bool *within)
{
    const size_t lines = l->display->line_count;
    if (!l->starts)
    {
        if (lines > SIZE_MAX / (2 * sizeof(size_t)))
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_allocate(l->allocator, 2 * lines * sizeof(size_t), _Alignof(size_t),
                            (void **)&l->starts));
        litryn_text_display_reader read = litryn_text_display_read(l->display);
        bool sorted = true;
        for (size_t k = 0; k < lines; ++k)
        {
            l->starts[k] = litryn_text_display_read_logical_start(&read, k);
            sorted = sorted && (!k || l->starts[k - 1] <= l->starts[k]);
        }
        if (!sorted) /* A page's notes, logically past the text, before the next page's text. */
        {
            sort_sizes(l->starts, l->starts + lines, lines);
        }
    }
    *within = starts_within(l->starts, lines, low, high);
    return LITRYN_OK;
}

/* Where the run of a page's lines starting at sorted extent l ends (*next; its extents' end in
 * *to): lines whose extents no other page's line starts between. */
static litryn_result run_end(line_starts *starts, const page_extent *extents, size_t n, size_t l,
                             size_t *next, size_t *to)
{
    *to = extents[l].end;
    size_t k = l + 1;
    while (k < n)
    {
        bool within = false;
        if (extents[k].start > *to)
        {
            TRY(line_starts_within(starts, *to, extents[k].start, &within));
        }
        if (within)
        {
            break;
        }
        *to = extents[k].end > *to ? extents[k].end : *to;
        ++k;
    }
    *next = k;
    return LITRYN_OK;
}

/* Whether every kind `set` holds a base for moves by a difference d found. */
static bool set_moved(unsigned set, const deltas *d)
{
    const unsigned kinds[4] = {SET_COMPONENT, SET_TARGET, SET_AUTHORITY, SET_SOURCE};
    for (size_t k = 0; k < 4; ++k)
    {
        if ((set & kinds[k]) && !d->have[k])
        {
            return false;
        }
    }
    return true;
}

static unsigned writer_set(const semantic_writer *w)
{
    return (w->component ? SET_COMPONENT : 0u) | (w->target ? SET_TARGET : 0u) |
           (w->authority ? SET_AUTHORITY : 0u) | (w->source ? SET_SOURCE : 0u);
}

/* Piece p's origin and bases after its bytes, relative to the page's (the first piece reading a
 * kind sets the page's base for it). */
static void piece_trailer(semantic_writer *w, const page_piece *p, size_t from)
{
    sem_signed(w, (litryn_i64)(p->origin - from));
    sem_relative(w, (p->set & SET_COMPONENT) ? p->base.component : SIZE_MAX, &w->component,
                 &w->base.component);
    sem_relative(w, (p->set & SET_TARGET) ? p->base.target : SIZE_MAX, &w->target, &w->base.target);
    sem_relative(w, (p->set & SET_AUTHORITY) ? p->base.authority : SIZE_MAX, &w->authority,
                 &w->base.authority);
    sem_relative(w, (p->set & SET_SOURCE) ? p->base.source : SIZE_MAX, &w->source, &w->base.source);
}

/* The last capture's piece of its display line `line`, its numbers made that capture's, and its
 * page's signature bytes; false for none. */
static bool previous_piece(const litryn_page_semantics *v, size_t line, page_piece *out,
                           const unsigned char **bytes)
{
    const page_entry *pages = v->pages.data;
    size_t lo = 0, hi = v->pages.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (pages[mid].first_line <= line)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const page_entry *e = lo ? &pages[lo - 1] : NULL;
    const page_chunk *c = e ? e->chunk : NULL;
    if (!c || line - e->first_line >= c->lines)
    {
        return false;
    }
    const page_piece *r = &chunk_pieces(c)[line - e->first_line];
    const page_run *run = (const page_run *)v->runs.data + e->run_first + r->run;
    const litryn_page_semantic_base *b =
        (const litryn_page_semantic_base *)v->bases.data + (lo - 1);
    *out = *r;
    out->lo += run->lo;
    out->hi += run->lo;
    out->line_lo += run->lo;
    out->line_hi += run->lo;
    out->origin += b->logical;
    out->base.component += (r->set & SET_COMPONENT) ? b->component : 0;
    out->base.target += (r->set & SET_TARGET) ? b->target : 0;
    out->base.authority += (r->set & SET_AUTHORITY) ? b->authority : 0;
    out->base.source += (r->set & SET_SOURCE) ? b->source : 0;
    *bytes = chunk_bytes(c);
    return true;
}

/* The last capture's piece the line's move (litryn_line_move, proved over the line's own items)
 * takes, its items either side proved too, with the move's differences (*by), in *o and its
 * page's bytes; false for none. */
static bool piece_moved(const litryn_evaluated_snapshot *s, const litryn_forward_targets *targets,
                        const litryn_page_semantics_previous *previous, const page_piece *piece,
                        size_t line, size_t *ml, deltas *by, page_piece *o,
                        const unsigned char **bytes)
{
    *ml = SIZE_MAX;
    if (!previous->moves || line >= previous->move_count)
    {
        return false;
    }
    const litryn_line_move *m = &previous->moves[line];
    *ml = m->from;
    if (m->from == SIZE_MAX || !previous_piece(previous->semantics, m->from, o, bytes))
    {
        return false;
    }
    deltas t = {.have = {(m->have & 1u) != 0, (m->have & 2u) != 0, (m->have & 4u) != 0,
                         (m->have & 8u) != 0},
                .by = {m->component, m->target, m->authority, m->source}};
    /* The move proved the line's own items, [line_lo, line_hi), against the last line's, which
     * that line's piece recorded: of the piece only its items outside them need proving. */
    const size_t before = piece->line_lo - piece->lo; /* The piece starts at or before them. */
    const size_t after = piece->hi > piece->line_hi ? piece->hi - piece->line_hi : 0;
    if (piece->line_lo != m->lo || o->line_lo != m->was_lo || piece->lo > piece->line_lo ||
        o->lo > o->line_lo || o->line_lo - o->lo != before ||
        o->hi - o->lo != piece->hi - piece->lo ||
        o->line_hi - o->line_lo != piece->line_hi - piece->line_lo ||
        (before && !same_items(s, targets, piece->lo, piece->line_lo, piece->origin, previous->view,
                               previous->targets, o->lo, o->line_lo, o->origin, &t)) ||
        (after && !same_items(s, targets, piece->line_hi, piece->hi, piece->origin, previous->view,
                              previous->targets, o->line_hi, o->hi, o->origin, &t)) ||
        !set_moved(o->set, &t))
    {
        return false;
    }
    *by = t;
    return true;
}

/* The last capture's piece line `line` may take: its move's (piece_moved), else the display's
 * match for it, else the line at the last taken piece's offset; it reads the same items moved
 * (same_items, *by) and moves every base it sets. In *was, with its page's bytes; false for
 * none. */
static bool piece_taken(const litryn_text_display_view *d, const litryn_evaluated_snapshot *s,
                        const litryn_forward_targets *targets,
                        const litryn_page_semantics_previous *previous, const page_piece *piece,
                        size_t line, long long *offset, bool *have_offset, deltas *by,
                        page_piece *was, const unsigned char **bytes)
{
    if (!previous)
    {
        return false;
    }
    size_t proved = SIZE_MAX;
    if (piece_moved(s, targets, previous, piece, line, &proved, by, was, bytes))
    {
        *offset = (long long)proved - (long long)line;
        *have_offset = true;
        return true;
    }
    const size_t candidates[2] = {d->line_matches ? d->line_matches[line] : SIZE_MAX,
                                  *have_offset && (long long)line + *offset >= 0
                                      ? (size_t)((long long)line + *offset)
                                      : SIZE_MAX};
    for (size_t c = 0; c < 2; ++c)
    {
        const size_t ml = candidates[c];
        page_piece o;
        const unsigned char *ob = NULL;
        if (ml == SIZE_MAX || ml == proved || (c && ml == candidates[0]) ||
            !previous_piece(previous->semantics, ml, &o, &ob))
        {
            continue;
        }
        deltas t = {0};
        if (o.hi - o.lo == piece->hi - piece->lo &&
            same_items(s, targets, piece->lo, piece->hi, piece->origin, previous->view,
                       previous->targets, o.lo, o.hi, o.origin, &t) &&
            set_moved(o.set, &t))
        {
            *by = t;
            *offset = (long long)ml - (long long)line;
            *have_offset = true;
            *was = o;
            *bytes = ob;
            return true;
        }
    }
    return false;
}

/* The items line `line` (its extent e) reads itself: its move's, which proved them, else found. */
static void line_items(const litryn_evaluated_snapshot *s,
                       const litryn_page_semantics_previous *previous, size_t line,
                       const page_extent *e, item_walk *walk, size_t *lo, size_t *hi)
{
    if (previous && previous->moves && line < previous->move_count &&
        previous->moves[line].from != SIZE_MAX)
    {
        *lo = previous->moves[line].lo;
        *hi = previous->moves[line].hi;
        return;
    }
    item_range_from(s, walk, e->start, e->end, lo, hi);
}

/* What signing a capture's pages shares. */
typedef struct page_signer
{
    const litryn_text_display_view *d;
    const litryn_evaluated_snapshot *s;
    const litryn_forward_targets *targets;
    const litryn_native_gap_placements *gaps;
    const litryn_authored_result *authored;
    const litryn_page_semantics_previous *previous; /* NULL: none. */
    line_starts starts;
    page_extent *extents; /* Room for a page's lines' extents, */
    page_piece *pieces;   /* and pieces. */
    /* Chunks are made by `chunks`; the last capture's is taken by reference only when `share`
     * made it, which outlives every capture that may hold it. */
    litryn_allocator chunks, share;
    size_t gap; /* The page's first gap placement or later. */
    litryn_page_semantics *v;
} page_signer;

/* The page's items part, a piece per line in each run (page_piece, at its line in g->pieces): a
 * line the display took from the last display whose piece reads the same items moved takes that
 * piece's bytes, its bases moved by the differences (under verify they are signed as well and
 * must be equal); any other is signed. */
static litryn_result sign_pieces(page_signer *g, semantic_writer *w,
                                 const litryn_glyph_geometry_page *page, size_t from,
                                 const page_run *made)
{
    const litryn_page_semantics_previous *previous = g->previous;
    const page_extent *extents = g->extents;
    long long offset = 0;
    bool have_offset = false;
    item_walk own = {.at = 0, .last = SIZE_MAX};
    size_t run = 0;
    for (size_t l = 0; l < page->line_count; ++run)
    {
        size_t to = 0;
        size_t next = 0;
        TRY(run_end(&g->starts, extents, page->line_count, l, &next, &to));
        sem_put(w, next - l);
        size_t own_lo = 0, own_hi = 0; /* Line l's own items, then each next line's. */
        line_items(g->s, previous, page->first_line + extents[l].line, &extents[l], &own, &own_lo,
                   &own_hi);
        for (size_t k = l; k < next; ++k)
        {
            page_piece piece = {.run = run,
                                .line = extents[k].line,
                                .origin = extents[k].start,
                                .line_lo = own_lo,
                                .line_hi = own_hi};
            /* From its own first item to the next line's: the run's pieces partition its items. */
            piece.lo = k == l ? made[run].lo : own_lo;
            if (k + 1 < next)
            {
                line_items(g->s, previous, page->first_line + extents[k + 1].line, &extents[k + 1],
                           &own, &own_lo, &own_hi);
            }
            piece.hi = k + 1 < next ? own_lo : made[run].hi;
            piece.hi = piece.hi > piece.lo ? piece.hi : piece.lo;
            const size_t line = page->first_line + piece.line;
            deltas by = {0};
            page_piece was = {0};
            const unsigned char *was_bytes = NULL;
            const bool taken = piece_taken(g->d, g->s, g->targets, previous, &piece, line, &offset,
                                           &have_offset, &by, &was, &was_bytes);
            sem_flush(w);
            TRY(w->status);
            piece.offset = w->bytes->length;
            if (taken && !previous->verify)
            {
                TRY(litryn_vector_append(w->bytes, was_bytes + was.offset, was.length));
                piece.set = was.set;
                piece.base = was.base;
                piece.base.component += by.by[0];
                piece.base.target += by.by[1];
                piece.base.authority += by.by[2];
                piece.base.source += by.by[3];
                ++g->v->taken_pieces;
                ++g->v->work.copied;
            }
            else
            {
                semantic_writer p = {.bytes = w->bytes};
                ++g->v->work.made;
                TRY(sign_items(&p, g->s, g->targets, g->authored, piece.origin, piece.lo,
                               piece.hi));
                sem_flush(&p);
                TRY(p.status);
                piece.set = writer_set(&p);
                piece.base = p.base;
                if (taken &&
                    (piece.set != was.set || w->bytes->length - piece.offset != was.length ||
                     memcmp((const unsigned char *)w->bytes->data + piece.offset,
                            was_bytes + was.offset, was.length) ||
                     ((piece.set & SET_COMPONENT) &&
                      piece.base.component != was.base.component + by.by[0]) ||
                     ((piece.set & SET_TARGET) &&
                      piece.base.target != was.base.target + by.by[1]) ||
                     ((piece.set & SET_AUTHORITY) &&
                      piece.base.authority != was.base.authority + by.by[2]) ||
                     ((piece.set & SET_SOURCE) && piece.base.source != was.base.source + by.by[3])))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT; /* Verify: the taken piece differs. */
                }
                g->v->taken_pieces += taken; /* Verify counts what it would take. */
            }
            piece.length = w->bytes->length - piece.offset;
            piece_trailer(w, &piece, from);
            g->pieces[piece.line] = piece;
        }
        l = next;
    }
    return w->status;
}

/* A page's chunk with one reference: bytes `head` then `tail`, its items part [0, items_end); its
 * pieces, one per line, with the capture's numbers made relative to its runs `made` and its bases
 * `base`, or with no runs given already relative. */
static litryn_result chunk_make(litryn_allocator a, const unsigned char *head, size_t head_length,
                                const unsigned char *tail, size_t tail_length, size_t items_end,
                                const page_piece *pieces, size_t lines, size_t runs, unsigned set,
                                const page_run *made, const litryn_page_semantic_base *base,
                                const page_chunk **out)
{
    if (tail_length > SIZE_MAX - head_length ||
        lines > (SIZE_MAX - PAGE_HEAD - head_length - tail_length) / sizeof(page_piece))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t length = head_length + tail_length;
    const size_t size = PAGE_HEAD + lines * sizeof(page_piece) + length;
    page_chunk *c = NULL;
    TRY(litryn_allocate(a, size, _Alignof(page_chunk), (void **)&c));
    *c = (page_chunk){.allocator = a,
                      .references = 1,
                      .size = size,
                      .length = length,
                      .items_end = items_end,
                      .lines = lines,
                      .runs = runs,
                      .set = set};
    page_piece *p = chunk_pieces(c);
    for (size_t k = 0; k < lines; ++k)
    {
        p[k] = pieces[k];
        if (made)
        {
            const size_t first = made[p[k].run].lo;
            p[k].lo -= first;
            p[k].hi -= first;
            p[k].line_lo -= first;
            p[k].line_hi -= first;
            p[k].origin -= base->logical;
            p[k].base.logical = 0;
            p[k].base.component =
                (p[k].set & SET_COMPONENT) ? p[k].base.component - base->component : 0;
            p[k].base.target = (p[k].set & SET_TARGET) ? p[k].base.target - base->target : 0;
            p[k].base.authority =
                (p[k].set & SET_AUTHORITY) ? p[k].base.authority - base->authority : 0;
            p[k].base.source = (p[k].set & SET_SOURCE) ? p[k].base.source - base->source : 0;
        }
    }
    unsigned char *bytes = (unsigned char *)(p + lines);
    if (head_length)
    {
        memcpy(bytes, head, head_length);
    }
    if (tail_length)
    {
        memcpy(bytes + head_length, tail, tail_length);
    }
    *out = c;
    return LITRYN_OK;
}

/* The last capture's page a page takes whole, unread (*was, NULL for none, its bases moved in *base
 * and its runs' items by *items): the page the display matched at the same index, its lines the
 * same line chunk's (the same lines relative to the page), with no gap then or now, and every
 * paragraph of it at least one paragraph before a paragraph-local edit's or, when every later
 * paragraph moved with it, one after them, so its items, its paragraphs' kinds and their targets
 * are that page's moved by the edit's growth. The gaps standing on the page are passed. */
static void whole_page(page_signer *g, size_t p, const page_entry **was,
                       litryn_page_semantic_base *base, size_t *items)
{
    const litryn_text_display_view *d = g->d;
    const litryn_page_semantics_previous *previous = g->previous;
    const litryn_page_semantics_local *local = previous ? previous->local : NULL;
    *was = NULL;
    const litryn_native_gap_placement *placed = g->gaps ? g->gaps->placements.data : NULL;
    const size_t gap_count = g->gaps ? g->gaps->placements.length : 0;
    bool gaps = false;
    for (size_t k = g->gap; k < gap_count && placed[k].page <= p; ++k)
    {
        gaps = gaps || placed[k].page == p;
    }
    const litryn_text_display_page_lines *at = d->page_lines ? &d->page_lines[p] : NULL;
    if (!local || gaps || !at || !at->chunk || !at->chunk->id || !previous->matches ||
        p >= previous->match_count || previous->matches[p] != p ||
        p >= previous->semantics->pages.length || !litryn_allocator_is_valid(g->share))
    {
        return;
    }
    const page_entry *pe = (const page_entry *)previous->semantics->pages.data + p;
    if (!pe->chunk || pe->gaps || pe->lines != at->chunk->id ||
        !same_allocator(pe->chunk->allocator, g->share) ||
        pe->chunk->lines != d->page_store[p].line_count)
    {
        return;
    }
    const size_t low = at->paragraph - at->chunk->paragraph_below;
    const size_t high = at->paragraph + at->chunk->paragraph_above;
    const bool before = high + 1 < local->paragraph;
    const bool after = local->later && low > local->paragraph + local->count;
    if (!before && !after)
    {
        return;
    }
    const litryn_page_semantic_base *pb =
        (const litryn_page_semantic_base *)previous->semantics->bases.data + p;
    const unsigned set = pe->chunk->set;
    *base = (litryn_page_semantic_base){
        .logical = pb->logical - pe->logical + at->logical,
        .component = (set & SET_COMPONENT) ? pb->component : 0,
        .target = (set & SET_TARGET) ? pb->target + (after ? local->targets : 0) : 0,
        .authority = (set & SET_AUTHORITY) ? pb->authority : 0,
        .source = (set & SET_SOURCE) ? pb->source + (after ? local->source : 0) : 0};
    *items = after ? g->s->records.item_count - previous->view->records.item_count : 0;
    *was = pe;
}

/* Page p's signature into w (its bytes, emptied), then its chunk (*out): taken by reference from
 * the last capture's page when its items are that page's moved and the rest signs the same. */
static litryn_result sign_semantics(page_signer *g, semantic_writer *w, size_t p,
                                    const page_chunk **out)
{
    const litryn_text_display_view *d = g->d;
    const litryn_evaluated_snapshot *s = g->s;
    const litryn_page_semantics_previous *previous = g->previous;
    litryn_page_semantics *v = g->v;
    page_extent *extents = g->extents;
    const litryn_glyph_geometry_page *page = &d->page_store[p];
    sem_put(w, page->line_count);
    if (!page->line_count)
    {
        sem_flush(w);
        TRY(w->status);
        return chunk_make(g->chunks, w->bytes->data, w->bytes->length, NULL, 0, w->bytes->length,
                          NULL, 0, 0, 0, NULL, NULL, out);
    }
    /* Its lines' extents in logical order. A page's items are those of its runs: lines whose
     * extents no other page's line starts between (a page holding its column's footnotes holds
     * the text's lines and the notes' far after them, which every page between reads). */
    size_t match = SIZE_MAX;
    if (previous && previous->matches && p < previous->match_count)
    {
        match = previous->matches[p];
    }
    /* With a paragraph-local edit: whether every line is before its paragraphs, or after them. */
    const litryn_page_semantics_local *local = previous ? previous->local : NULL;
    bool before = !!local, after = local && local->later;
    v->work.walked += page->line_count;
    for (size_t l = 0; l < page->line_count; ++l)
    {
        const litryn_glyph_geometry_line line =
            litryn_text_display_line_at(d, page->first_line + l);
        before = before && line.paragraph < local->paragraph;
        after = after && line.paragraph >= local->paragraph + local->count;
        page_extent e = {line.logical_start, line.logical_start + line.logical_length, l};
        size_t at = l;
        while (at > 0 && extents[at - 1].start > e.start)
        {
            extents[at] = extents[at - 1];
            --at;
        }
        extents[at] = e;
    }
    const size_t from = extents[0].start;
    w->base.logical = from;
    sem_put(w, from ? 1u : 0u);
    const size_t run_first = v->runs.length;
    size_t run_count = 0;
    for (size_t l = 0; l < page->line_count; ++run_count)
    {
        size_t to = 0;
        size_t next = 0;
        TRY(run_end(&g->starts, extents, page->line_count, l, &next, &to));
        /* One byte either side: a hard break before the run's first cell, a generated
         * insertion after its last. */
        page_run run;
        item_range(s, extents[l].start ? extents[l].start - 1 : 0, to + 1, &run.lo, &run.hi);
        TRY(litryn_vector_append(&v->runs, &run, 1));
        l = next;
    }
    sem_put(w, run_count);
    const page_run *made = (const page_run *)v->runs.data + run_first;
    /* A page the display matched to one of the last capture's takes its items part from that
     * page's signature when its items are that page's moved (same_items); under verify it is
     * signed and the two compared, bytes and bases. */
    const page_chunk *was = NULL;
    const litryn_page_semantic_base *pb = NULL;
    deltas moved_by = {0};
    bool away = false; /* Away from a paragraph-local edit (litryn_page_semantics_local). */
    if (previous && match < previous->semantics->pages.length)
    {
        const page_entry *pe = (const page_entry *)previous->semantics->pages.data + match;
        pb = (const litryn_page_semantic_base *)previous->semantics->bases.data + match;
        const page_run *was_runs = (const page_run *)previous->semantics->runs.data + pe->run_first;
        bool same = pe->chunk && pe->chunk->lines == page->line_count &&
                    pe->chunk->runs == run_count && (pb->logical != 0) == (from != 0);
        /* A page away from a paragraph-local edit is the last one moved by the edit's
         * differences: nothing but the source and the targets move, and only after the
         * paragraphs. */
        away = same && (before || after) && match == p;
        for (size_t k = 0; away && k < run_count; ++k)
        {
            away = made[k].hi <= local->first_item ||
                   made[k].lo >= local->first_item + local->item_count;
        }
        if (away)
        {
            moved_by =
                (deltas){.have = {true, true, true, true},
                         .by = {0, after ? local->targets : 0, 0, after ? local->source : 0}};
        }
        v->work.compared += same && !away ? page->line_count : 0;
        for (size_t k = 0; same && !away && k < run_count; ++k)
        {
            same = same_items(s, g->targets, made[k].lo, made[k].hi, from, previous->view,
                              previous->targets, was_runs[k].lo, was_runs[k].hi, pb->logical,
                              &moved_by);
        }
        if (same && set_moved(pe->chunk->set, &moved_by))
        {
            was = pe->chunk;
        }
    }
    v->taken += was && away;
    unsigned set = 0;
    if (was && !previous->verify)
    {
        /* Its items part is the chunk's: the rest is signed after it. */
        sem_flush(w);
        TRY(w->status);
        w->bytes->length = 0;
        set = was->set;
        w->component = (set & SET_COMPONENT) != 0;
        w->target = (set & SET_TARGET) != 0;
        w->authority = (set & SET_AUTHORITY) != 0;
        w->source = (set & SET_SOURCE) != 0;
        w->base.component = w->component ? pb->component + moved_by.by[0] : 0;
        w->base.target = w->target ? pb->target + moved_by.by[1] : 0;
        w->base.authority = w->authority ? pb->authority + moved_by.by[2] : 0;
        w->base.source = w->source ? pb->source + moved_by.by[3] : 0;
        ++v->copied;
    }
    else
    {
        /* Verify counts what the page takes: one it would take whole takes no piece. */
        const size_t pieces = v->taken_pieces;
        TRY(sign_pieces(g, w, page, from, made));
        v->taken_pieces = was ? pieces : v->taken_pieces;
        sem_flush(w);
        TRY(w->status);
        set = writer_set(w);
        /* Verify: the chunk's items part would have been these bytes and bases. */
        if (was && (set != was->set || w->bytes->length != was->items_end ||
                    memcmp(w->bytes->data, chunk_bytes(was), was->items_end) ||
                    (w->component && w->base.component != pb->component + moved_by.by[0]) ||
                    (w->target && w->base.target != pb->target + moved_by.by[1]) ||
                    (w->authority && w->base.authority != pb->authority + moved_by.by[2]) ||
                    (w->source && w->base.source != pb->source + moved_by.by[3])))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const size_t items_end = w->bytes->length;
    for (size_t l = page->first_line; l < page->first_line + page->line_count; ++l)
    {
        const size_t par = litryn_text_display_line_paragraph(d, l);
        if (par >= s->paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph *pp = &s->paragraphs[par];
        sem_put(w, (litryn_u64)pp->kind * 2 + pp->transient);
        if ((pp->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || pp->transient) &&
            pp->identity.occurrence < s->occurrence_count)
        {
            const litryn_evaluated_occurrence *o = &s->occurrences[pp->identity.occurrence];
            sem_relative(w, o->component, &w->component, &w->base.component);
            sem_forward(w, s, o->forward);
            sem_target(w, g->targets, litryn_forward_paragraph_target(g->targets, par), true);
        }
    }
    const litryn_native_gap_placement *placed = g->gaps ? g->gaps->placements.data : NULL;
    const size_t gap_count = g->gaps ? g->gaps->placements.length : 0;
    while (g->gap < gap_count && placed[g->gap].page < p)
    {
        ++g->gap;
    }
    for (; g->gap < gap_count && placed[g->gap].page == p; ++g->gap)
    {
        const litryn_native_gap_placement *gp = &placed[g->gap];
        sem_put(w, 1);
        sem_signed(w, (litryn_i64)(gp->line - page->first_line));
        sem_signed(w, (litryn_i64)(gp->logical - from));
        sem_relative(w, gp->component, &w->component, &w->base.component);
        sem_target(w, g->targets, gp->target, true);
        const litryn_i64 box[] = {gp->x, gp->left, gp->right, gp->top, gp->bottom};
        for (size_t k = 0; k < sizeof(box) / sizeof(box[0]); ++k)
        {
            sem_signed(w, box[k]);
        }
        sem_put(w, gp->singleton_right ? 1u : 0u);
    }
    sem_put(w, 0);
    sem_flush(w);
    TRY(w->status);
    if (!was || previous->verify)
    {
        return chunk_make(g->chunks, w->bytes->data, w->bytes->length, NULL, 0, items_end,
                          g->pieces, page->line_count, run_count, set, made, &w->base, out);
    }
    /* The rest signed as the last page's: that page's chunk, when this capture may hold it. */
    const unsigned char *bytes = chunk_bytes(was);
    if (litryn_allocator_is_valid(g->share) && same_allocator(was->allocator, g->share) &&
        w->bytes->length == was->length - was->items_end &&
        !memcmp(w->bytes->data, bytes + was->items_end, w->bytes->length))
    {
        ++((page_chunk *)(void *)was)->references;
        ++v->shared;
        *out = was;
        return LITRYN_OK;
    }
    return chunk_make(g->chunks, bytes, was->items_end, w->bytes->data, w->bytes->length,
                      was->items_end, chunk_pieces(was), was->lines, was->runs, was->set, NULL,
                      NULL, out);
}

void litryn_page_semantics_destroy(litryn_page_semantics *v)
{
    if (v)
    {
        const page_entry *pages = v->pages.data;
        for (size_t p = 0; p < v->pages.length; ++p)
        {
            page_chunk_release(pages[p].chunk);
        }
        litryn_vector_destroy(&v->pages);
        litryn_vector_destroy(&v->bases);
        litryn_vector_destroy(&v->runs);
        *v = (litryn_page_semantics){0};
    }
}

litryn_result litryn_page_semantics_create(litryn_allocator a, litryn_allocator records,
                                           const litryn_render_frame *frame,
                                           const litryn_forward_targets *targets,
                                           const litryn_native_gap_placements *gaps,
                                           const litryn_authored_result *authored,
                                           const litryn_page_semantics_previous *previous,
                                           litryn_page_semantics *out)
{
    if (!frame || !targets || !authored || !out || (gaps && gaps->frame != frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    if (targets->view != litryn_render_frame_semantics(frame) ||
        targets->mapping_count != s.mapping_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (previous && (!previous->semantics || !previous->view || !previous->targets))
    {
        previous = NULL;
    }
    litryn_page_semantics v = {0};
    litryn_vector bytes = {0}; /* The page being signed. */
    litryn_result r = litryn_vector_init(&v.pages, a, sizeof(page_entry), _Alignof(page_entry));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&v.bases, a, sizeof(litryn_page_semantic_base),
                               _Alignof(litryn_page_semantic_base));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&v.runs, a, sizeof(page_run), _Alignof(page_run));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bytes, a, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&v.pages, d.page_count ? d.page_count : 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&v.bases, d.page_count ? d.page_count : 1);
    }
    /* The last capture's runs, and an eighth more, at once: an edit changes them little. */
    if (r == LITRYN_OK && previous)
    {
        const size_t runs = previous->semantics->runs.length;
        r = litryn_vector_reserve_exact(&v.runs, runs + runs / 8);
    }
    size_t most = 0;
    for (size_t p = 0; p < d.page_count; ++p)
    {
        most = d.page_store[p].line_count > most ? d.page_store[p].line_count : most;
    }
    page_signer g = {.d = &d,
                     .s = &s,
                     .targets = targets,
                     .gaps = gaps,
                     .authored = authored,
                     .previous = previous,
                     .starts = {.allocator = a, .display = &d},
                     .chunks = litryn_allocator_is_valid(records) ? records : a,
                     .share = records,
                     .v = &v};
    if (r == LITRYN_OK && most)
    {
        r = most > SIZE_MAX / sizeof(page_piece)
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(a, most * sizeof(page_extent), _Alignof(page_extent),
                                  (void **)&g.extents);
    }
    if (r == LITRYN_OK && most)
    {
        r = litryn_allocate(a, most * sizeof(page_piece), _Alignof(page_piece), (void **)&g.pieces);
    }
    for (size_t p = 0; r == LITRYN_OK && p < d.page_count; ++p)
    {
        bytes.length = 0;
        semantic_writer w = {.bytes = &bytes};
        const litryn_text_display_page_lines *at = d.page_lines ? &d.page_lines[p] : NULL;
        page_entry e = {.first_line = d.page_store[p].first_line,
                        .run_first = v.runs.length,
                        .lines = at && at->chunk ? at->chunk->id : 0,
                        .logical = at ? at->logical : 0};
        const page_entry *whole = NULL;
        litryn_page_semantic_base moved = {0};
        size_t items = 0;
        /* A pending page holds no items (PUBLISHING "Pending pages"). */
        if (litryn_text_display_page_exact(&d, p))
        {
            const size_t gap = g.gap;
            whole_page(&g, p, &whole, &moved, &items);
            if (whole && !previous->verify)
            {
                /* Its chunk by reference, its runs moved: no line read. */
                const page_run *was_runs =
                    (const page_run *)previous->semantics->runs.data + whole->run_first;
                for (size_t k = 0; r == LITRYN_OK && k < whole->chunk->runs; ++k)
                {
                    const page_run run = {was_runs[k].lo + items, was_runs[k].hi + items};
                    r = litryn_vector_append(&v.runs, &run, 1);
                }
                ++((page_chunk *)(void *)whole->chunk)->references;
                e.chunk = whole->chunk;
                w.base = moved;
                ++v.copied;
                ++v.taken;
                ++v.shared;
                ++v.work.copied;
                const litryn_native_gap_placement *placed = gaps ? gaps->placements.data : NULL;
                while (placed && g.gap < gaps->placements.length && placed[g.gap].page <= p)
                {
                    ++g.gap;
                }
            }
            else
            {
                g.gap = gap;
                r = sign_semantics(&g, &w, p, &e.chunk);
                e.gaps = g.gap != gap;
            }
            /* Verify: the page taken whole would have been the one signed. */
            if (r == LITRYN_OK && whole && previous->verify)
            {
                const page_run *was_runs =
                    (const page_run *)previous->semantics->runs.data + whole->run_first;
                const page_run *runs = (const page_run *)v.runs.data + e.run_first;
                bool same =
                    e.chunk && e.chunk->length == whole->chunk->length &&
                    e.chunk->runs == whole->chunk->runs &&
                    v.runs.length - e.run_first == whole->chunk->runs &&
                    !memcmp(chunk_bytes(e.chunk), chunk_bytes(whole->chunk), e.chunk->length) &&
                    !memcmp(&w.base, &moved, sizeof(moved));
                for (size_t k = 0; same && k < whole->chunk->runs; ++k)
                {
                    same = runs[k].lo == was_runs[k].lo + items &&
                           runs[k].hi == was_runs[k].hi + items;
                }
                r = same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v.pages, &e, 1);
        }
        if (r != LITRYN_OK)
        {
            page_chunk_release(e.chunk);
        }
        else
        {
            r = litryn_vector_append(&v.bases, &w.base, 1);
        }
    }
    line_starts_destroy(&g.starts);
    if (g.extents)
    {
        litryn_deallocate(a, g.extents, most * sizeof(page_extent), _Alignof(page_extent));
    }
    if (g.pieces)
    {
        litryn_deallocate(a, g.pieces, most * sizeof(page_piece), _Alignof(page_piece));
    }
    litryn_vector_destroy(&bytes);
    if (r != LITRYN_OK)
    {
        litryn_page_semantics_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

size_t litryn_page_semantics_page_count(const litryn_page_semantics *v)
{
    return v ? v->pages.length : 0;
}

const litryn_page_semantic_base *litryn_page_semantics_bases(const litryn_page_semantics *v)
{
    return v ? v->bases.data : NULL;
}

bool litryn_page_semantics_equal(const litryn_page_semantics *a, size_t p,
                                 const litryn_page_semantics *b, size_t q)
{
    if (!a || !b || p >= a->pages.length || q >= b->pages.length)
    {
        return false;
    }
    const page_chunk *x = ((const page_entry *)a->pages.data)[p].chunk;
    const page_chunk *y = ((const page_entry *)b->pages.data)[q].chunk;
    if (x == y)
    {
        return true;
    }
    const size_t n = x ? x->length : 0;
    return n == (y ? y->length : 0) && (!n || !memcmp(chunk_bytes(x), chunk_bytes(y), n));
}
