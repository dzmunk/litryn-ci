#include "native_gap.h"

/* Final edges are sorted once. Component evidence comes from the item partition
 * and all mapping pieces covering the adjacent unit, including overlapping pieces
 * of collapsed whitespace. No per-forward scan of clusters or mappings. */
typedef struct edge
{
    size_t logical, component, last_component, page, line, end, group;
    litryn_i64 x;
    bool blocked;
} edge;

typedef struct extent
{
    litryn_i64 left, right;
    bool occupied;
} extent;

#define TRY(x) \
    do \
    { \
        litryn_result r_ = (x); \
        if (r_ != LITRYN_OK) \
            return r_; \
    } while (0)

static litryn_result visit(litryn_native_gap_placements *v, litryn_native_gap_limits l)
{
    if (v->visits == l.visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++v->visits;
    return LITRYN_OK;
}

static bool edge_less(edge a, edge b)
{
    return a.logical < b.logical || (a.logical == b.logical && a.component < b.component);
}

static bool place_less(litryn_native_gap_placement a, litryn_native_gap_placement b)
{
    return a.line < b.line || (a.line == b.line && a.target < b.target);
}

/* Project-owned in-place heapsorts; every bounded heap step is charged, no libc allocation. */
#define SORT(name, type, less) \
    static litryn_result name(type a[], size_t n, litryn_native_gap_placements *v, \
                              litryn_native_gap_limits l) \
    { \
        for (size_t step = n / 2; step > 0; --step) \
        { \
            size_t root = step - 1; \
            while (root < n / 2) \
            { \
                size_t child = 2 * root + 1; \
                TRY(visit(v, l)); \
                if (child + 1 < n && less(a[child], a[child + 1])) \
                { \
                    ++child; \
                } \
                if (!less(a[root], a[child])) \
                { \
                    break; \
                } \
                type t = a[root]; \
                a[root] = a[child]; \
                a[child] = t; \
                root = child; \
            } \
        } \
        for (size_t end = n; end > 1;) \
        { \
            --end; \
            type t = a[0]; \
            a[0] = a[end]; \
            a[end] = t; \
            size_t root = 0; \
            while (root < end / 2) \
            { \
                size_t child = 2 * root + 1; \
                TRY(visit(v, l)); \
                if (child + 1 < end && less(a[child], a[child + 1])) \
                { \
                    ++child; \
                } \
                if (!less(a[root], a[child])) \
                { \
                    break; \
                } \
                t = a[root]; \
                a[root] = a[child]; \
                a[child] = t; \
                root = child; \
            } \
        } \
        return LITRYN_OK; \
    }
SORT(sort_edges, edge, edge_less)
SORT(sort_places, litryn_native_gap_placement, place_less)

static litryn_result reserve(litryn_vector *a, size_t n, litryn_native_gap_placements *v,
                             litryn_native_gap_limits l)
{
    if (n > l.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t cap = n ? 1 : 0;
    while (cap < n)
    {
        if (cap > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cap *= 2;
    }
    if (cap > (l.storage_bytes - v->storage_bytes) / a->element_size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_reserve(a, n));
    v->storage_bytes += a->capacity * a->element_size;
    return LITRYN_OK;
}

/* An edge has the components on its two sides, the lesser and the greater. A target's component
 * must be the call of both (belongs); an ordinary supplier makes this edge ineligible, without
 * invalidating the frame. */
static litryn_result edge_components(const litryn_evaluated_snapshot *s, size_t unit,
                                     litryn_native_gap_placements *v, litryn_native_gap_limits l,
                                     size_t *first, size_t *last)
{
    litryn_text_cursor at = {0};
    litryn_evaluated_mapping_cursor mapped = {0};
    *first = SIZE_MAX;
    *last = 0;
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(&s->records, &at, LITRYN_TEXT_ITEM_ENDS_PAST, unit,
                                              SIZE_MAX, &probes);
    while (probes--)
    {
        TRY(visit(v, l));
    }
    const litryn_text_item found =
        lo == s->item_count ? (litryn_text_item){0} : litryn_evaluated_item_at(s, &at, lo);
    if (lo == s->item_count || found.logical_start > unit)
    {
        *last = SIZE_MAX;
        return LITRYN_OK;
    }
    const litryn_text_item *item = &found;
    for (size_t j = item->first_mapping; j < item->first_mapping + item->mapping_count; ++j)
    {
        TRY(visit(v, l));
        const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(s, &mapped, j);
        const litryn_evaluated_mapping *m = &mapping;
        const size_t component = m->placed.component;
        if (unit < m->source.logical_start ||
            unit - m->source.logical_start >= m->source.logical_length)
        {
            continue;
        }
        if (component < *first)
        {
            *first = component;
        }
        if (component > *last)
        {
            *last = component;
        }
    }
    return LITRYN_OK;
}

/* Whether component `c` is `of` or belongs to it (litryn_content_component.parent). */
static bool belongs(const litryn_evaluated_snapshot *s, size_t c, size_t of)
{
    litryn_content_cursor at = {0};
    while (c != SIZE_MAX && c > of)
    {
        c = litryn_content_component_at(s->records.chunks, &at, c).parent;
    }
    return c == of;
}

/* The edges of cluster `c` of an exact page, and its line's extent with it. */
static litryn_result cluster_edges(const litryn_text_display_view *d,
                                   const litryn_evaluated_snapshot *s,
                                   const litryn_text_display_cluster *c, litryn_native_gap_limits l,
                                   litryn_native_gap_placements *v, litryn_vector *ev,
                                   extent *lines)
{
    const litryn_glyph_geometry_cluster *g = &c->geometry;
    if (g->line >= d->line_count || g->page >= d->page_count ||
        litryn_text_display_line_page(d, g->line) != g->page ||
        c->logical_length > SIZE_MAX - c->logical_start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (g->suppressed || !c->logical_length || g->display_empty)
    {
        return LITRYN_OK;
    }
    litryn_i64 left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
    litryn_i64 right = g->inline_start > g->inline_end ? g->inline_start : g->inline_end;
    extent *box = &lines[g->line];
    if (!box->occupied || left < box->left)
    {
        box->left = left;
    }
    if (!box->occupied || right > box->right)
    {
        box->right = right;
    }
    box->occupied = true;
    bool original = true;
    for (size_t j = c->first_mapping; j < c->first_mapping + c->mapping_count; ++j)
    {
        TRY(visit(v, l));
        original &= litryn_text_display_mapping(d, j).origin == LITRYN_LINE_DISCRETIONARY_ORIGINAL;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        size_t pos = c->logical_start + (side ? c->logical_length : 0);
        size_t component = SIZE_MAX;
        size_t last_component = SIZE_MAX;
        if (original)
        {
            TRY(edge_components(s, side ? pos - 1 : pos, v, l, &component, &last_component));
        }
        bool right_edge = (side != 0) != (c->direction == LITRYN_TYPESETTING_RTL);
        edge e = {.logical = pos,
                  .component = component,
                  .last_component = last_component,
                  .page = g->page,
                  .line = g->line,
                  .end = side ? 0 : c->logical_start + c->logical_length,
                  .x = right_edge ? right : left};
        TRY(litryn_vector_append(ev, &e, 1));
    }
    return LITRYN_OK;
}

/* Whether the text goes on at `at`, the start of line `line` or, `after`, its end, on another line:
 * the first before or after it that holds text ends or begins there, and is placed. A wrapped line
 * does not show the space it ends with. That line's page may be pending: its text alone tells. */
static bool goes_on(const litryn_text_display_view *d, const litryn_evaluated_snapshot *s,
                    size_t line, size_t at, bool after)
{
    size_t k = litryn_text_display_line_composition_line(d, line);
    while (after ? k + 1 < d->composition->line_count : k > 0)
    {
        k = after ? k + 1 : k - 1;
        const litryn_line_compose_line l = litryn_line_compose_line_at(d->composition, k);
        if (!l.logical_length && l.logical_start == at)
        {
            continue;
        }
        if (at != l.logical_start + (after ? 0 : l.logical_length) ||
            litryn_text_display_source_line(d, k) == SIZE_MAX)
        {
            return false;
        }
        if (after || l.end != LITRYN_LINEFLOW_SOFT_WRAP)
        {
            return true;
        }
        litryn_text_cursor c = {0};
        size_t probes = 0;
        const size_t i = litryn_text_item_search(&s->records, &c, LITRYN_TEXT_ITEM_ENDS_PAST,
                                                 at - 1, SIZE_MAX, &probes);
        return i == s->item_count ||
               litryn_evaluated_item_at(s, &c, i).kind != LITRYN_TEXT_ITEM_ORDINARY_SPACE;
    }
    return false;
}

static litryn_result build(const litryn_text_display_view *d, const litryn_evaluated_snapshot *s,
                           const litryn_forward_targets *targets, litryn_native_gap_limits l,
                           litryn_native_gap_placements *v, litryn_vector *ev, litryn_vector *lv)
{
    if (targets->gaps.length > l.gaps || d->cluster_count > SIZE_MAX / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(reserve(ev, 2 * d->cluster_count, v, l));
    TRY(reserve(lv, d->line_count, v, l));
    TRY(reserve(&v->placements, targets->gaps.length, v, l));
    for (size_t i = 0; i < d->line_count; ++i)
    {
        TRY(visit(v, l));
        extent e = {0};
        TRY(litryn_vector_append(lv, &e, 1));
    }
    /* A pending page's clusters are numbered, but it holds no records of them. */
    for (size_t p = 0; p < d->exact_pages; ++p)
    {
        const litryn_text_display_page_records *shown = litryn_text_display_records_at(d, p);
        for (size_t k = 0; k < shown->cluster_count; ++k)
        {
            TRY(visit(v, l));
            const litryn_text_display_cluster c = litryn_text_display_page_cluster(shown, k);
            TRY(cluster_edges(d, s, &c, l, v, ev, lv->data));
        }
    }
    edge *edges = ev->data;
    TRY(sort_edges(edges, ev->length, v, l));
    size_t maximum_end = 0;
    for (size_t i = 0; i < ev->length;)
    {
        size_t end = i + 1;
        size_t next_end = maximum_end;
        bool blocked = maximum_end > edges[i].logical;
        while (end < ev->length && edges[end].logical == edges[i].logical)
        {
            ++end;
        }
        for (size_t j = i; j < end; ++j)
        {
            TRY(visit(v, l));
            edges[j].group = i;
            if (edges[j].component < edges[i].component)
            {
                edges[i].component = edges[j].component;
            }
            if (edges[j].last_component > edges[i].last_component)
            {
                edges[i].last_component = edges[j].last_component;
            }
            blocked |= edges[j].page != edges[i].page || edges[j].line != edges[i].line ||
                       edges[j].x != edges[i].x;
            if (edges[j].end > next_end)
            {
                next_end = edges[j].end;
            }
        }
        edges[i].blocked = blocked;
        maximum_end = next_end;
        i = end;
    }
    litryn_content_cursor declared = {0};
    const litryn_forward_target *gaps = targets->gaps.data;
    for (size_t i = 0; i < targets->gaps.length; ++i)
    {
        TRY(visit(v, l));
        const litryn_forward_target *t = &gaps[i];
        if (t->authority >= targets->authorities.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_visual_authority *authority =
            &((const litryn_visual_authority *)targets->authorities.data)[t->authority];
        if (authority->kind != LITRYN_VISUAL_FORWARD_INPUT ||
            authority->scope.forward >= s->forward_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t component =
            litryn_content_forward_at(s->records.chunks, &declared, authority->scope.forward)
                .component;
        if (component >= s->component_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t lo = 0;
        size_t hi = ev->length;
        edge key = {.logical = t->logical_start, .component = 0};
        while (lo < hi)
        {
            TRY(visit(v, l));
            size_t mid = lo + (hi - lo) / 2;
            if (edge_less(edges[mid], key))
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo == ev->length || edges[lo].logical != t->logical_start ||
            !belongs(s, edges[lo].component, component) ||
            !belongs(s, edges[lo].last_component, component))
        {
            continue;
        }
        const edge *e = &edges[edges[lo].group];
        if (e->blocked)
        {
            continue;
        }
        const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(d, e->line);
        const litryn_glyph_geometry_line *line = &line_value;
        if ((e->logical == line->logical_start && goes_on(d, s, e->line, e->logical, false)) ||
            (e->logical == line->logical_start + line->logical_length &&
             goes_on(d, s, e->line, e->logical, true)))
        {
            continue;
        }
        const extent *box = &((const extent *)lv->data)[e->line];
        const litryn_page_box *page = &d->page_boxes[e->page];
        const litryn_line_box bounds =
            d->framed ? litryn_text_display_line_box(d, e->line)
                      : (litryn_line_box){page->body_left,   page->body_top, page->body_right,
                                          page->body_bottom, e->page,        e->line,
                                          SIZE_MAX};
        if (e->x < bounds.left || e->x > bounds.right ||
            ((d->framed || page->source_page) &&
             (line->baseline < bounds.top || line->block_end > bounds.bottom)))
        {
            continue;
        }
        litryn_native_gap_placement p = {
            .target = targets->row_targets + i,
            .component = component,
            .page = e->page,
            .line = e->line,
            .logical = t->logical_start,
            .x = e->x,
            .left = e->x,
            .right = e->x,
            /* A first line raised by a first baseline stops
             * at its box's top. */
            .top = line->block_start < bounds.top && d->framed ? bounds.top : line->block_start,
            .bottom = line->block_end};
        if (box->occupied && e->x == box->right && e->x < bounds.right)
        {
            p.right = bounds.right;
        }
        else if (box->occupied && e->x == box->left && e->x > bounds.left)
        {
            p.left = bounds.left;
            p.singleton_right = true;
        }
        TRY(litryn_vector_append(&v->placements, &p, 1));
    }
    return sort_places(v->placements.data, v->placements.length, v, l);
}

void litryn_native_gap_destroy(litryn_native_gap_placements *v)
{
    if (v)
    {
        litryn_vector_destroy(&v->placements);
        *v = (litryn_native_gap_placements){0};
    }
}

litryn_result litryn_native_gap_create(litryn_allocator a, const litryn_render_frame *frame,
                                       const litryn_forward_targets *targets,
                                       litryn_native_gap_limits l,
                                       litryn_native_gap_placements *out)
{
    if (!frame || !targets || !out || !l.gaps || !l.records || !l.storage_bytes || !l.visits ||
        targets->view != litryn_render_frame_semantics(frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    litryn_native_gap_placements v = {.frame = frame};
    litryn_vector edges = {0};
    litryn_vector lines = {0};
    TRY(litryn_vector_init(&v.placements, a, sizeof(litryn_native_gap_placement),
                           _Alignof(litryn_native_gap_placement)));
    TRY(litryn_vector_init(&edges, a, sizeof(edge), _Alignof(edge)));
    TRY(litryn_vector_init(&lines, a, sizeof(extent), _Alignof(extent)));
    litryn_result r =
        targets->gaps.length ? build(&d, &s, targets, l, &v, &edges, &lines) : LITRYN_OK;
    litryn_vector_destroy(&edges);
    litryn_vector_destroy(&lines);
    if (r == LITRYN_OK)
    {
        *out = v;
    }
    else
    {
        litryn_native_gap_destroy(&v);
    }
    return r;
}
