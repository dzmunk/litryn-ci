#include "native_edit_capture.h"
#include "cluster_parts.h"
#include "native_edit_regions.h"
#include "turn_map.h"
#include "unicode_word.h"
#include <stdlib.h>
#include <string.h>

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

/* Consecutive edges usually fall in the same item, mapping and target: the item the last search
 * found starts the next one, the last target's place is where the next one is looked for, and the
 * last fragment read is kept. All only skip work. */
typedef struct boundary_cache
{
    size_t item;                /* The last item found, */
    litryn_text_cursor chunk;   /* and a cursor near it. */
    litryn_forward_cursor near; /* Where the last target is. */
    bool fragment;
    litryn_authored_handle text;
    size_t index;
    litryn_authored_text_fragment value;
} boundary_cache;

/* Visits for `count` reads, against the cap. */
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
    litryn_text_cursor at = cache->chunk;
    /* The first item not before this edge, from the last edge's. */
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(
        &s->records, &at, after ? LITRYN_TEXT_ITEM_ENDS_AT_OR_PAST : LITRYN_TEXT_ITEM_ENDS_PAST,
        logical, cache->item, &probes);
    TRY(spend(visits, cap, probes));
    cache->item = lo;
    cache->chunk = at;
    litryn_text_cursor mapped = at;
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
            if (litryn_forward_mapping_target(targets, &cache->near, j) != target)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_forward_target held =
                litryn_forward_target_at(targets, &cache->near, target);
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
                     m->logical_length == m->origin.length &&
                     (litryn_text_byte_at(&s->records, &mapped, logical) & 0xc0u) != 0x80u)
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
                               size_t *visits, size_t limit, boundary_cache *cache, size_t *out)
{
    size_t id = SIZE_MAX;
    bool seen = false;
    litryn_text_cursor at = cache->chunk;
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(&s->records, &at, LITRYN_TEXT_ITEM_ENDS_PAST, start,
                                              cache->item, &probes);
    TRY(spend(visits, limit, probes));
    cache->item = lo;
    cache->chunk = at;
    litryn_text_cursor mapped = at;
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
            size_t value = litryn_forward_mapping_target(targets, &cache->near, j);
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

/* Pair noninteractive break coverage with exactly one following placed cell: the forced break that
 * ends where the cell starts is a cell too, with that one's place and no stops, so that a range
 * over it is whole. Each empty hard line owns its own singleton, so adjacent breaks never overlap.
 * `held` is the capture's place in the text. */
static litryn_result append_break(const litryn_evaluated_snapshot *s, litryn_text_cursor *held,
                                  const litryn_forward_targets *targets,
                                  const litryn_native_edit_cell *cell, size_t *visits, size_t limit,
                                  boundary_cache *cache, litryn_vector *cells,
                                  litryn_vector *sources)
{
    size_t owner = SIZE_MAX;
    if (!litryn_text_break_before(&s->records, held, cell->start))
    {
        return LITRYN_OK;
    }
    TRY(target_at(s, targets, cell->start - 1, 1, visits, limit, cache, &owner));
    if (owner != cell->target)
    {
        return LITRYN_OK;
    }
    litryn_native_edit_cell bridge = *cell;
    bridge.cluster = SIZE_MAX;
    bridge.start = cell->start - 1;
    bridge.length = 1;
    bridge.right = bridge.left;
    bridge.rtl = false;
    bridge.suppressed = true;
    bridge.bent = false; /* It has no stops: a turned line's break is not bent with its text. */
    bridge.joined_before = bridge.joined_after = false;
    bridge.kind = LITRYN_NATIVE_EDIT_SOURCE_BREAK;
    const litryn_native_edit_source none[2] = {{SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                                               {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    TRY(litryn_vector_append(cells, &bridge, 1));
    return litryn_vector_append(sources, none, 2);
}

/* What the cells of a line's clusters are read from and kept in. */
typedef struct cell_capture
{
    const litryn_evaluated_snapshot *s;
    const litryn_forward_targets *targets;
    const litryn_authored_result *authored;
    size_t *visits;
    size_t limit;
    boundary_cache *cache;
    litryn_text_cursor *text_at;
    litryn_vector *cells, *bends, *sources;
} cell_capture;

/* The source of a cell's stop at its left edge, or at its right one. */
static litryn_result edge_source(const cell_capture *w, const litryn_native_edit_cell *c,
                                 bool right, litryn_native_edit_source *out, bool *found)
{
    const bool end = right != c->rtl;
    return boundary(w->s, w->targets, w->authored, c->target, c->start + (end ? c->length : 0), end,
                    w->visits, w->limit, w->cache, out, found);
}

/* The cell of part `i` of a cluster whose one cell would be `whole`, or `whole` where it is not
 * cut. */
static litryn_native_edit_cell part_cell(const litryn_native_edit_cell *whole,
                                         const litryn_cluster_part *parts, size_t count, size_t i)
{
    litryn_native_edit_cell c = *whole;
    if (count > 1)
    {
        const litryn_cluster_part *p = &parts[i];
        c.target = p->target;
        c.start = p->start;
        c.length = (litryn_u32)(p->end - p->start); /* Within its cluster's. */
        c.left = p->left;
        c.right = p->right;
        c.suppressed = p->empty;
        c.bent = whole->bent && !p->empty;
        c.paragraph_start = whole->paragraph_start && !i && !p->empty;
        c.joined_before = i && parts[i - 1].joined && !p->empty;
        c.joined_after = p->joined && !p->empty;
    }
    return c;
}

/* Whether the pieces of one grapheme may stand in two texts: texts of one authority. */
static bool one_authority(const cell_capture *w, size_t a, size_t b)
{
    const litryn_forward_target x = litryn_forward_target_at(w->targets, &w->cache->near, a);
    const litryn_forward_target y = litryn_forward_target_at(w->targets, &w->cache->near, b);
    return a == b ||
           (x.kind == LITRYN_FORWARD_TARGET_TEXT && y.kind == x.kind && x.authority == y.authority);
}

/* `next`, the cell at c's right, as one with it: no place in the source stands between them. */
static void cell_grow(litryn_native_edit_cell *c, const litryn_native_edit_cell *next)
{
    c->start = c->rtl ? next->start : c->start;
    c->length += next->length;
    c->right = next->right;
    c->suppressed = c->suppressed && next->suppressed;
    c->bent = c->bent || next->bent;
    c->paragraph_start = c->paragraph_start || next->paragraph_start;
    c->joined_before = c->rtl ? next->joined_before : c->joined_before;
    c->joined_after = c->rtl ? c->joined_after : next->joined_after;
}

/* The cells of a cluster, from left to right: `whole`, or one for each part it is cut into
 * (litryn_cluster_cut), so a stop stands between a ligature's letters. Two parts of one text with
 * no place in the source between them are one cell. The pieces of a grapheme across texts are
 * joined (litryn_native_edit_cell.joined_before): no stop stands inside it and one stands after
 * it, in the text holding its end. Nothing where the source has no place at one of the cluster's
 * ends or at a border between two of its texts, or a grapheme is of texts of two authorities. */
static litryn_result cluster_cells(const cell_capture *w, const litryn_native_edit_cell *whole,
                                   const litryn_cluster_part *parts, size_t count,
                                   const litryn_native_edit_bend *bend)
{
    static const litryn_native_edit_source none = {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    const size_t kept_cells = w->cells->length;
    const size_t kept_sources = w->sources->length;
    const size_t kept_bends = w->bends->length;
    const bool rtl = whole->rtl;
    litryn_native_edit_cell cell = part_cell(whole, parts, count, rtl ? count - 1 : 0);
    litryn_native_edit_source edges[2];
    bool found = false;
    TRY(edge_source(w, &cell, false, &edges[0], &found));
    for (size_t k = 1; found && k <= count; ++k)
    {
        litryn_native_edit_cell next = {0};
        litryn_native_edit_source after = none;
        TRY(edge_source(w, &cell, true, &edges[1], &found));
        if (k < count)
        {
            bool beside = false;
            next = part_cell(whole, parts, count, rtl ? count - 1 - k : k);
            TRY(edge_source(w, &next, false, &after, &beside));
            found = found && beside;
            if (!found && next.target == cell.target)
            {
                cell_grow(&cell, &next);
                found = true;
                continue;
            }
            if (rtl ? cell.joined_before : cell.joined_after)
            {
                found = found && one_authority(w, cell.target, next.target);
                edges[1] = after = none;
            }
        }
        if (!found)
        {
            break;
        }
        if (cell.start == whole->start && !cell.suppressed && cell.start)
        {
            TRY(append_break(w->s, w->text_at, w->targets, &cell, w->visits, w->limit, w->cache,
                             w->cells, w->sources));
        }
        if (cell.bent)
        {
            const bent_cell turned = {.cell = w->cells->length, .bend = *bend};
            TRY(litryn_vector_append(w->bends, &turned, 1));
        }
        TRY(litryn_vector_append(w->cells, &cell, 1));
        TRY(litryn_vector_append(w->sources, edges, 2));
        cell = next;
        edges[0] = after;
    }
    if (!found)
    {
        w->cells->length = kept_cells;
        w->sources->length = kept_sources;
        w->bends->length = kept_bends;
    }
    return LITRYN_OK;
}

/* A grapheme shaped as several clusters is one caret unit: a cluster starting inside a grapheme (a
 * base's second mark shaped apart from its first, a mark shaped apart from a space, a mark opening
 * a span after its base) keeps its cell, joined to the cell before it
 * (litryn_native_edit_cell.joined_before), so no stop stands between them and Backspace or Delete
 * beside it takes it whole: stops stand at grapheme boundaries only (EDITING "Unicode
 * boundaries"). Across texts, both are texts of one authority; a stop's source lies in its own
 * cell's text. `at` is the cluster's first cell, `source` its left edge's, `box` its line. */
static litryn_result join_cells(const cell_capture *w, litryn_cluster_cuts *cuts,
                                const litryn_cluster_box *box, size_t at, size_t source)
{
    litryn_native_edit_cell *const cell = (litryn_native_edit_cell *)w->cells->data + at;
    litryn_native_edit_cell *const before = cell - 1;
    const bool rtl = cell->rtl;
    const size_t junction = rtl ? cell->start + cell->length : cell->start;
    if (cell->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER || cell->suppressed || cell->continuation ||
        cell->continued || before->line != cell->line || before->cluster == SIZE_MAX ||
        before->kind != cell->kind || before->suppressed || before->bent != cell->bent ||
        before->continuation || before->continued || before->rtl != rtl ||
        (rtl ? before->start : before->start + before->length) != junction ||
        !one_authority(w, before->target, cell->target))
    {
        return LITRYN_OK;
    }
    bool apart = true;
    TRY(litryn_cluster_boundary(cuts, box, junction, w->visits, w->limit, &apart));
    if (!apart)
    {
        /* Logically first: the cell before, but in a right-to-left run. Each loses its source at
         * the junction: the facing edges. */
        (rtl ? cell : before)->joined_after = true;
        (rtl ? before : cell)->joined_before = true;
        litryn_native_edit_source *const facing =
            (litryn_native_edit_source *)w->sources->data + source;
        facing[-1] = facing[0] =
            (litryn_native_edit_source){SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    }
    return LITRYN_OK;
}

void litryn_native_edit_capture_destroy(litryn_native_edit_capture *v)
{
    if (v)
    {
        litryn_native_edit_destroy(v->geometry);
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

static size_t cells_in(const litryn_native_edit *index)
{
    litryn_native_edit_view view;
    return litryn_native_edit_get(index, &view) == LITRYN_OK ? view.count : SIZE_MAX;
}

/* Cells [first, end), one after another, of one target or one paragraph, `key`. */
typedef struct cell_run
{
    size_t key, first, end;
} cell_run;

static int cell_run_order(const void *x, const void *y)
{
    const cell_run *a = x;
    const cell_run *b = y;
    if (a->key != b->key)
    {
        return a->key < b->key ? -1 : 1;
    }
    return a->first < b->first ? -1 : a->first > b->first;
}

/* Cell `cell`, past the cells of every run before, is of `key`. */
static litryn_result cell_run_add(litryn_vector *runs, size_t key, size_t cell)
{
    cell_run *last = runs->length ? (cell_run *)runs->data + runs->length - 1 : NULL;
    if (last && last->key == key && last->end == cell)
    {
        ++last->end;
        return LITRYN_OK;
    }
    const cell_run one = {key, cell, cell + 1};
    return litryn_vector_append(runs, &one, 1);
}

/* The cells of one key: its runs, and the cell a walk over them is at. */
typedef struct cell_group
{
    const cell_run *run, *end;
    size_t at;
} cell_group;

/* The cells of the key of run `first`, whose runs end before run *end. */
static cell_group cell_group_at(const litryn_vector *runs, size_t first, size_t *end)
{
    const cell_run *r = runs->data;
    *end = first;
    while (*end < runs->length && r[*end].key == r[first].key)
    {
        ++*end;
    }
    return (cell_group){.run = r + first, .end = r + *end, .at = r[first].first};
}

/* The walk's next cell, SIZE_MAX past the last. */
static size_t cell_next(cell_group *g)
{
    if (g->run < g->end && g->at == g->run->end)
    {
        ++g->run;
        g->at = g->run < g->end ? g->run->first : 0;
    }
    return g->run < g->end ? g->at++ : SIZE_MAX;
}

/* Whether t is a text of the snapshot's, all of it its own: any other target has no word edge. */
static bool has_text(const litryn_evaluated_snapshot *s, const litryn_forward_target *t)
{
    return t->kind == LITRYN_FORWARD_TARGET_TEXT && !t->parted &&
           t->logical_start <= s->text_length &&
           t->logical_length <= s->text_length - t->logical_start;
}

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

/* Offsets [from, to] of a text, and where the bytes of their edges are in a reader. */
typedef struct edge_stretch
{
    size_t from, to, at;
} edge_stretch;

/* The word edges, or the sentence edges, of the cells of one text after another: the stretches of
 * the text read last, in order and apart, the first of them that ends no earlier than the offset
 * asked for last, and a byte of edges for each of their offsets. */
typedef struct edge_reader
{
    bool sentences;
    litryn_vector stretches, edges;
    size_t near;
    size_t storage_limit, visit_limit;
    litryn_unicode_word_work work;
} edge_reader;

static litryn_result edges_open(edge_reader *r, litryn_allocator allocator, bool sentences,
                                size_t storage_limit, size_t visit_limit)
{
    *r = (edge_reader){
        .sentences = sentences, .storage_limit = storage_limit, .visit_limit = visit_limit};
    TRY(litryn_vector_init(&r->stretches, allocator, sizeof(edge_stretch), _Alignof(edge_stretch)));
    return litryn_vector_init(&r->edges, allocator, 1, 1);
}

static void edges_close(edge_reader *r)
{
    litryn_vector_destroy(&r->stretches);
    litryn_vector_destroy(&r->edges);
}

/* Asks for the edges at offsets [from, to] of a text and for all that change with the text there.
 */
static litryn_result edges_ask(edge_reader *r, const unsigned char *text, size_t length,
                               size_t from, size_t to)
{
    (r->sentences ? litryn_unicode_sentence_around
                  : litryn_unicode_word_around)(text, length, &from, &to, &r->work);
    edge_stretch *last =
        r->stretches.length ? (edge_stretch *)r->stretches.data + r->stretches.length - 1 : NULL;
    if (last && from >= last->from && from <= last->to)
    {
        last->to = to > last->to ? to : last->to;
        return LITRYN_OK;
    }
    const edge_stretch one = {from, to, 0};
    return litryn_vector_append(&r->stretches, &one, 1);
}

static int edge_stretch_order(const void *x, const void *y)
{
    const edge_stretch *a = x;
    const edge_stretch *b = y;
    return a->from < b->from ? -1 : a->from > b->from;
}

/* The stretches in order and apart: a text shown again on another page is asked for again. */
static void edges_order(litryn_vector *stretches)
{
    edge_stretch *s = stretches->data;
    size_t kept = 0;
    for (size_t i = 1; i < stretches->length; ++i)
    {
        if (s[i].from < s[i - 1].from)
        {
            qsort(s, stretches->length, sizeof(*s), edge_stretch_order);
            break;
        }
    }
    for (size_t i = 0; i < stretches->length; ++i)
    {
        if (kept && s[i].from <= s[kept - 1].to)
        {
            s[kept - 1].to = s[i].to > s[kept - 1].to ? s[i].to : s[kept - 1].to;
            continue;
        }
        s[kept++] = s[i];
    }
    stretches->length = kept;
}

/* Whether a cell shows a part of the text of `length` bytes from `start`. */
static bool shows(const litryn_native_edit_cell *k, size_t start, size_t length)
{
    return !k->suppressed && !k->continuation && k->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
           k->start >= start && k->start - start <= length &&
           k->length <= length - (k->start - start);
}

/* Reads the edges of a group of cells of the text of `length` bytes from `start`, asked for by each
 * stretch of it their lines show together. */
static litryn_result edges_read(edge_reader *r, const unsigned char *text, size_t start,
                                size_t length, const litryn_native_edit_cell *c, cell_group cells)
{
    size_t from = SIZE_MAX;
    size_t to = 0;
    r->stretches.length = r->near = 0;
    for (size_t i = cell_next(&cells); i != SIZE_MAX;)
    {
        const size_t line = c[i].line;
        size_t low = SIZE_MAX;
        size_t high = 0;
        for (; i != SIZE_MAX && c[i].line == line; i = cell_next(&cells))
        {
            if (shows(&c[i], start, length))
            {
                const size_t at = c[i].start - start;
                low = at < low ? at : low;
                high = at + c[i].length > high ? at + c[i].length : high;
            }
        }
        if (low > high)
        {
            continue;
        }
        if (from <= to && low != to)
        {
            TRY(edges_ask(r, text, length, from, to));
            from = SIZE_MAX;
        }
        from = low < from ? low : from;
        to = high;
    }
    TRY(from <= to ? edges_ask(r, text, length, from, to) : LITRYN_OK);
    edges_order(&r->stretches);
    edge_stretch *s = r->stretches.data;
    size_t count = 0;
    for (size_t i = 0; i < r->stretches.length; ++i)
    {
        s[i].at = count;
        count += s[i].to - s[i].from + 1;
    }
    if (count > r->storage_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_reserve(&r->edges, count));
    for (size_t i = 0; i < r->stretches.length; ++i)
    {
        TRY((r->sentences ? litryn_unicode_sentence_classify : litryn_unicode_word_classify)(
            text, length, s[i].from, s[i].to, (unsigned char *)r->edges.data + s[i].at,
            r->visit_limit, &r->work));
    }
    return LITRYN_OK;
}

/* What was read of the edge at offset `at` of the text, an end of a cell it was read for. */
static unsigned edge_at(edge_reader *r, size_t at)
{
    const edge_stretch *s = r->stretches.data;
    size_t i = r->near;
    while (i < r->stretches.length && s[i].to < at)
    {
        ++i;
    }
    while (i && s[i - 1].to >= at)
    {
        --i;
    }
    r->near = i;
    return i < r->stretches.length && s[i].from <= at
               ? ((const unsigned char *)r->edges.data)[s[i].at + (at - s[i].from)]
               : 0;
}

/* A cell's word edge at offset `at`: a grapheme's junction with the next text holds no stop and so
 * no edge. */
static litryn_native_word_edge word_edge(edge_reader *r, size_t at, bool joined)
{
    return joined ? LITRYN_NATIVE_WORD_NONE : (litryn_native_word_edge)((edge_at(r, at) >> 1) & 3u);
}

/* The same for a sentence edge, one bit of a cell's units. */
static unsigned sentence_edge(edge_reader *r, size_t at, unsigned bit, bool joined)
{
    return !joined && (edge_at(r, at) & LITRYN_SENTENCE_BOUNDARY) ? bit : 0;
}

/* A kept cell's edges changed: its line's records are made again. */
static void edges_changed(bool *clean, size_t line)
{
    if (clean)
    {
        clean[line] = false;
    }
}

/* The word edges of a group of cells whose target gives no text. */
static void words_none(litryn_native_edit_cell *c, cell_group cells, bool *clean)
{
    for (size_t i = cell_next(&cells); i != SIZE_MAX; i = cell_next(&cells))
    {
        if (c[i].logical_before_word || c[i].logical_after_word)
        {
            c[i].logical_before_word = c[i].logical_after_word = LITRYN_NATIVE_WORD_NONE;
            edges_changed(clean, c[i].line);
        }
    }
}

/* The paragraph read last. */
typedef struct paragraph_reader
{
    const litryn_evaluated_snapshot *snapshot;
    const litryn_forward_targets *targets;
    litryn_forward_cursor hint;
    litryn_text_cursor at;
    size_t index; /* SIZE_MAX for none. */
    litryn_text_paragraph paragraph;
    const unsigned char *bytes; /* Its text, held here where it lies in more than one chunk. */
    litryn_vector held;
    size_t visits;
} paragraph_reader;

/* What the edges of a capture's cells are read from and kept in. */
typedef struct edge_capture
{
    const litryn_evaluated_snapshot *snapshot;
    const litryn_forward_targets *targets;
    paragraph_reader *text;
    litryn_native_edit_cell *cells;
    size_t count;
    bool *clean;        /* NULL without a last capture. */
    litryn_vector runs; /* cell_run. */
    edge_reader reader;
    size_t read; /* The targets and paragraphs whose text was read. */
} edge_capture;

/* The runs made, now in order with those of a key together, as they usually come, and charged to
 * the storage left. */
static litryn_result cell_runs_ready(edge_capture *w)
{
    cell_run *r = w->runs.data;
    const size_t n = w->runs.length;
    if (n > w->reader.storage_limit / sizeof(*r))
    {
        return LITRYN_ERROR_LIMIT;
    }
    w->reader.storage_limit -= n * sizeof(*r);
    for (size_t i = 1; i < n; ++i)
    {
        if (cell_run_order(&r[i - 1], &r[i]) > 0)
        {
            qsort(r, n, sizeof(*r), cell_run_order);
            break;
        }
    }
    return LITRYN_OK;
}

/* The word edges of the cells, by the target each is of. The source-side target owner is never
 * exposed to the detached word query. */
static litryn_result annotate_words(edge_capture *w)
{
    litryn_native_edit_cell *c = w->cells;
    for (size_t i = 0; i < w->count; ++i)
    {
        TRY(cell_run_add(&w->runs, c[i].target, i));
    }
    TRY(cell_runs_ready(w));
    litryn_forward_cursor hint = {0};
    litryn_text_cursor texts = {0};
    size_t end;
    for (size_t first = 0; first < w->runs.length; first = end)
    {
        cell_group cells = cell_group_at(&w->runs, first, &end);
        const litryn_forward_target own =
            litryn_forward_target_at(w->targets, &hint, cells.run->key);
        const size_t start = own.logical_start;
        const size_t length = own.logical_length;
        const unsigned char *text =
            has_text(w->snapshot, &own)
                ? litryn_text_bytes_at(&w->snapshot->records, &texts, start, length)
                : NULL;
        ++w->read;
        ++w->reader.work.visits;
        if (!text)
        {
            words_none(c, cells, w->clean); /* Or no one paragraph's. */
            continue;
        }
        TRY(edges_read(&w->reader, text, start, length, c, cells));
        for (size_t i = cell_next(&cells); i != SIZE_MAX; i = cell_next(&cells))
        {
            litryn_native_edit_cell *cell = &c[i];
            if (!shows(cell, start, length))
            {
                continue;
            }
            const size_t at = cell->start - start;
            const litryn_native_word_edge edge_before =
                word_edge(&w->reader, at, cell->joined_before);
            const litryn_native_word_edge edge_after =
                word_edge(&w->reader, at + cell->length, cell->joined_after);
            if (cell->logical_before_word != edge_before || cell->logical_after_word != edge_after)
            {
                edges_changed(w->clean, cell->line);
            }
            cell->logical_before_word = edge_before;
            cell->logical_after_word = edge_after;
        }
    }
    return LITRYN_OK;
}

/* The paragraph of the snapshot holding a text of `start` and `length`: SIZE_MAX when none does. */
static size_t paragraph_of(const litryn_evaluated_snapshot *snapshot, size_t start, size_t length,
                           size_t *visits)
{
    ++*visits;
    const size_t i = litryn_text_paragraph_holding(&snapshot->records, start, false);
    if (i == SIZE_MAX)
    {
        return SIZE_MAX;
    }
    const litryn_text_paragraph p = litryn_text_paragraph_get(&snapshot->records, i);
    return length <= p.logical_length - (start - p.logical_start) ? i : SIZE_MAX;
}

static bool blank_byte(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Reads paragraph p. */
static litryn_result paragraph_read(paragraph_reader *r, size_t p)
{
    if (r->index == p)
    {
        return LITRYN_OK;
    }
    r->index = SIZE_MAX;
    r->paragraph = litryn_text_paragraph_get(&r->snapshot->records, p);
    TRY(litryn_text_sequence_read(r->snapshot->records.chunks, &r->at, r->paragraph.logical_start,
                                  r->paragraph.logical_length, &r->held, &r->bytes));
    if (!r->bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r->index = p;
    return LITRYN_OK;
}

/* Whether mapping i shows words of a text of the paragraph read. */
static bool shows_text(paragraph_reader *r, size_t i)
{
    const size_t id = litryn_forward_mapping_target(r->targets, &r->hint, i);
    ++r->visits;
    if (id == SIZE_MAX)
    {
        return false;
    }
    const litryn_forward_target t = litryn_forward_target_at(r->targets, &r->hint, id);
    return t.kind == LITRYN_FORWARD_TARGET_TEXT &&
           paragraph_of(r->snapshot, t.logical_start, t.logical_length, &r->visits) == r->index;
}

/* From offset `from` of the paragraph read over the blanks there, which the layout may suppress,
 * and all else that is no words of a text: to its next byte of one, or back (`back`) to where the
 * one before ends. The paragraph's end, or its start, where there is none. */
static size_t text_from(paragraph_reader *r, size_t from, bool back)
{
    const litryn_text_itemization_view *const records = &r->snapshot->records;
    const size_t start = r->paragraph.logical_start;
    const size_t length = r->paragraph.logical_length;
    const size_t end = r->paragraph.first_mapping + r->paragraph.mapping_count;
    size_t at = from;
    while (back ? at > 0 : at < length)
    {
        const size_t byte = back ? at - 1 : at;
        if (blank_byte(r->bytes[byte]))
        {
            at = back ? byte : byte + 1;
            continue;
        }
        const size_t item = litryn_text_item_search(records, &r->at, LITRYN_TEXT_ITEM_ENDS_PAST,
                                                    start + byte, SIZE_MAX, &r->visits);
        size_t i = item < records->item_count
                       ? litryn_text_item_at(records, &r->at, item).first_mapping
                       : end;
        litryn_text_mapping m = {0};
        for (; i < end; ++i)
        {
            m = litryn_text_mapping_at(records, &r->at, i);
            if (m.logical_start + m.logical_length > start + byte)
            {
                break;
            }
        }
        if (i >= end || m.logical_start > start + byte)
        {
            at = back ? byte : byte + 1; /* Nothing shows it. */
            continue;
        }
        if (shows_text(r, i))
        {
            break;
        }
        at = back ? m.logical_start - start : m.logical_start + m.logical_length - start;
    }
    return at;
}

/* The text cells of paragraph p take their sentence and paragraph edges (annotate_units). */
static litryn_result paragraph_units(edge_capture *w, size_t p, cell_group cells)
{
    litryn_native_edit_cell *c = w->cells;
    TRY(paragraph_read(w->text, p));
    const litryn_text_paragraph *const g = &w->text->paragraph;
    const size_t begins = g->logical_start + text_from(w->text, 0, false);
    const size_t ends = g->logical_start + text_from(w->text, g->logical_length, true);
    TRY(edges_read(&w->reader, w->text->bytes, g->logical_start, g->logical_length, c, cells));
    size_t low = SIZE_MAX;
    size_t high = 0;
    cell_group ranged = cells;
    for (size_t i = cell_next(&ranged); i != SIZE_MAX; i = cell_next(&ranged))
    {
        low = c[i].start < low ? c[i].start : low;
        high = c[i].start + c[i].length > high ? c[i].start + c[i].length : high;
    }
    for (size_t i = cell_next(&cells); i != SIZE_MAX; i = cell_next(&cells))
    {
        litryn_native_edit_cell *k = &c[i];
        const size_t at = k->start - g->logical_start; /* Its target lies in the paragraph. */
        const bool first = low <= begins && k->start == low;
        const bool last = high >= ends && k->start + k->length == high;
        const unsigned before =
            first ? LITRYN_NATIVE_PARAGRAPH_BEFORE | LITRYN_NATIVE_SENTENCE_BEFORE
                  : sentence_edge(&w->reader, at, LITRYN_NATIVE_SENTENCE_BEFORE, k->joined_before);
        const unsigned after = last ? LITRYN_NATIVE_PARAGRAPH_AFTER | LITRYN_NATIVE_SENTENCE_AFTER
                                    : sentence_edge(&w->reader, at + k->length,
                                                    LITRYN_NATIVE_SENTENCE_AFTER, k->joined_after);
        if (k->units != (before | after))
        {
            edges_changed(w->clean, k->line);
            k->units = (unsigned char)(before | after);
        }
    }
    return LITRYN_OK;
}

/* Each text cell's sentence and paragraph edges (litryn_native_edit_cell.units): the UAX29
 * sentence boundaries of its paragraph's text at its logical start and end, and whether it is
 * its paragraph's first or last text cell, none of the paragraph's text lying before or after it
 * (text past its frames or on a pending page has no cell), where a sentence begins or ends too. */
static litryn_result annotate_units(edge_capture *w)
{
    litryn_native_edit_cell *c = w->cells;
    const size_t targets = litryn_forward_target_count(w->targets);
    litryn_forward_cursor hint = {0};
    size_t target = SIZE_MAX; /* The last cell's, and the paragraph its text stands in. */
    size_t paragraph = SIZE_MAX;
    for (size_t i = 0; i < w->count; ++i)
    {
        size_t p = SIZE_MAX;
        if (c[i].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !c[i].suppressed &&
            !c[i].continuation && c[i].target < targets)
        {
            if (c[i].target != target)
            {
                target = c[i].target;
                const litryn_forward_target t = litryn_forward_target_at(w->targets, &hint, target);
                paragraph = t.kind == LITRYN_FORWARD_TARGET_TEXT
                                ? paragraph_of(w->snapshot, t.logical_start, t.logical_length,
                                               &w->reader.work.visits)
                                : SIZE_MAX;
            }
            p = paragraph;
        }
        if (p != SIZE_MAX)
        {
            TRY(cell_run_add(&w->runs, p, i));
        }
        else if (c[i].units)
        {
            edges_changed(w->clean, c[i].line);
            c[i].units = 0;
        }
    }
    TRY(cell_runs_ready(w));
    size_t end;
    for (size_t first = 0; first < w->runs.length; first = end)
    {
        const cell_group cells = cell_group_at(&w->runs, first, &end);
        ++w->read;
        TRY(paragraph_units(w, cells.run->key, cells));
    }
    w->reader.work.visits += w->text->visits;
    w->text->visits = 0;
    return LITRYN_OK;
}

/* The word edges of the cells, or their sentence and paragraph edges (`units`). */
static litryn_result annotate(edge_capture *w, litryn_allocator allocator, bool units,
                              size_t storage_limit, size_t visit_limit)
{
    litryn_result r = edges_open(&w->reader, allocator, units, storage_limit, visit_limit);
    r = r == LITRYN_OK
            ? litryn_vector_init(&w->runs, allocator, sizeof(cell_run), _Alignof(cell_run))
            : r;
    w->reader.work.visits = w->count;
    w->read = 0;
    r = r != LITRYN_OK            ? r
        : w->count >= visit_limit ? LITRYN_ERROR_LIMIT
        : units                   ? annotate_units(w)
                                  : annotate_words(w);
    edges_close(&w->reader);
    litryn_vector_destroy(&w->runs);
    return r == LITRYN_OK && w->reader.work.visits >= visit_limit ? LITRYN_ERROR_LIMIT : r;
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
    const litryn_text_display_page_records *shown = litryn_text_display_records_at(d, line->page);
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
    litryn_forward_cursor near = {0};
    const size_t target = litryn_forward_paragraph_target(targets, &near, line.paragraph);
    if (target == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_forward_target held = litryn_forward_target_at(targets, &near, target);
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
        .top = litryn_inspection_line_top(d, line_id, line.block_start),
        .bottom = line.block_end,
        .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH};
    /* The odd slot is padding, with no source position or authority. */
    const litryn_native_edit_source edges[2] = {
        {t->marker_origin.start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    return empty_cell(cell, end, edges, cells, bends, sources);
}

/* A segment passed through: the last capture's chunk placed by how far its page or line moved,
 * without reading its cells or their stops' sources. */
typedef struct passed_page
{
    litryn_native_edit_segment placed;
    size_t from;           /* The last index's segment. */
    size_t decoded, count; /* Its cells read into the capture's (read_lines), or count 0. */
} passed_page;

/* The last capture's, whose segments pages and lines pass through. */
typedef struct last_capture
{
    const litryn_text_display_view *display;
    const litryn_native_edit *index;
    size_t near; /* Where the segments of the page passed next may begin. */
} last_capture;

/* The last index's segments of page p, [*first, *end), counted in the visits. */
static litryn_result last_segments(last_capture *o, size_t p, size_t *visits, size_t limit,
                                   size_t *end)
{
    size_t read = 0;
    litryn_native_edit_page_segments(o->index, p, &o->near, end, &read);
    return spend(visits, limit, read);
}

/* Page p of run `run` passed through: each of the last capture's segments for it, moved and
 * appended to `passed`. */
static litryn_result pass_page(const litryn_text_display_view *d, last_capture *o,
                               const litryn_page_run *run, size_t p, size_t *visits, size_t limit,
                               litryn_vector *passed)
{
    if (p >= o->display->page_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_glyph_geometry_page now = litryn_text_display_page_at(d, p);
    const litryn_glyph_geometry_page was = litryn_text_display_page_at(o->display, p);
    size_t count = 0;
    const litryn_native_edit_segment *const segments =
        litryn_native_edit_segments(o->index, &count);
    size_t end = 0;
    TRY(last_segments(o, p, visits, limit, &end));
    for (size_t k = o->near; k < end; ++k)
    {
        const litryn_native_edit_segment *const g = &segments[k];
        litryn_native_edit_extent room;
        /* Its lines and clusters must be this page's. */
        const litryn_native_edit_extent *const e = litryn_native_edit_segment_extent(g, &room);
        const size_t line = g->line + e->min_line;
        const litryn_text_move *move = litryn_page_run_move(run, o->display, p, line);
        if (!move || line < was.first_line || line - was.first_line >= now.line_count ||
            e->max_line - e->min_line >= now.line_count - (line - was.first_line) ||
            (e->has_clusters &&
             (g->cluster + e->first_cluster < was.first_cluster ||
              g->cluster + e->last_cluster - was.first_cluster >= now.cluster_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        passed_page pass = {.placed = *g, .from = k};
        pass.placed.target += move->by[LITRYN_MOVE_TARGET];
        pass.placed.line += now.first_line - was.first_line;
        pass.placed.cluster =
            e->has_clusters ? g->cluster - was.first_cluster + now.first_cluster : 0;
        pass.placed.start += move->by[LITRYN_MOVE_LOGICAL];
        pass.placed.navigation_group += move->by[LITRYN_MOVE_GROUP];
        pass.placed.source += move->by[LITRYN_MOVE_SOURCE];
        TRY(litryn_vector_append(passed, &pass, 1));
    }
    o->near = end;
    return LITRYN_OK;
}

/* The `count` cells at `cells` as a chunk of this capture, one of `built`: its lines are new, or
 * keep the names of `kept` (of litryn_record_kept; NULL: none does). */
static litryn_result segment_build(litryn_record_store records,
                                   const litryn_native_edit_cell *cells,
                                   const litryn_native_edit_bend *bends,
                                   const litryn_native_edit_source *sources, size_t count,
                                   const litryn_vector *kept, litryn_vector *built,
                                   litryn_native_edit_segment *out)
{
    TRY(litryn_native_edit_chunk_build(records.allocator, cells, bends, sources, count, out));
    litryn_result r = litryn_native_edit_chunk_number(
        out->chunk, records.ids, kept ? kept->data : NULL, kept ? kept->length : 0);
    r = r == LITRYN_OK ? litryn_vector_append(built, &out->chunk, 1) : r;
    if (r != LITRYN_OK)
    {
        litryn_native_edit_chunk_release(out->chunk);
    }
    return r;
}

/* Whether each line a passed segment holds is clean. */
static bool segment_clean(const bool *clean, const litryn_native_edit_segment *g)
{
    litryn_native_edit_extent room;
    const litryn_native_edit_extent *const e = litryn_native_edit_segment_extent(g, &room);
    for (size_t l = e->min_line; l <= e->max_line; ++l)
    {
        if (!clean[g->line + l])
        {
            return false;
        }
    }
    return true;
}

/* The clean lines of a passed segment, which is built again: they keep their names, in `kept`. */
static litryn_result clean_names(const bool *clean, const litryn_native_edit_segment *g,
                                 litryn_vector *kept)
{
    kept->length = 0;
    const litryn_native_edit_chunk_cell *const cells = litryn_native_edit_segment_cells(g);
    litryn_native_edit_line_measure line;
    for (size_t at = 0; litryn_native_edit_segment_line_measure(g, at, &line); at = line.end)
    {
        if (clean[g->line + cells[at].line])
        {
            const litryn_record_kept same = {at, line.end, line.name};
            TRY(litryn_vector_append(kept, &same, 1));
        }
    }
    return LITRYN_OK;
}

/* The index from new cells [0, flat_end) and passed segments (pages and moved lines' ranges), in
 * line order: a new page's cells (as litryn_native_edit_chunk_end cuts them, until a passed
 * segment) and a passed segment whose word edges changed get new chunks, any other passed segment
 * its chunk, in one with the segment before it where that goes on there. The index answers movement
 * and points where the limits have them built. `last`: the last capture's index. */
static litryn_result assemble(litryn_allocator a, litryn_record_store records,
                              const litryn_native_edit *last,
                              const litryn_native_edit_descriptors *flat, size_t flat_end,
                              const litryn_vector *passed, const bool *clean,
                              litryn_native_edit_limits limits, litryn_native_edit **out)
{
    const litryn_native_edit_cell *const cells = flat->cells;
    const litryn_native_edit_bend *const bends = flat->bends;
    litryn_vector parts = {0};
    litryn_vector built = {0};
    litryn_vector kept = {0};
    litryn_result r = litryn_vector_init(&parts, a, sizeof(litryn_native_edit_part),
                                         _Alignof(litryn_native_edit_part));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&kept, a, sizeof(litryn_record_kept), _Alignof(litryn_record_kept));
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
        litryn_native_edit_part g = {.from = SIZE_MAX};
        /* The next passed segment's first line, and the new cells' until it on one page. */
        const passed_page *const segment = k < passed->length ? &pages[k] : NULL;
        const litryn_native_edit_segment *const then = segment ? &segment->placed : NULL;
        const size_t next =
            then ? then->line + litryn_native_edit_segment_cells(then)->line : SIZE_MAX;
        const bool take_new = i < flat_end && cells[i].line < next;
        const litryn_native_edit_cell *run = NULL;
        size_t count = 0;
        kept.length = 0;
        if (take_new)
        {
            const size_t stop = litryn_native_edit_chunk_end(flat->rows, cells, i, flat_end);
            size_t end = i + 1;
            while (end < stop && cells[end].line < next)
            {
                ++end;
            }
            run = cells + i;
            count = end - i;
            i = end;
        }
        else if (segment)
        {
            if (segment->count && cells && !segment_clean(clean, then))
            {
                run = cells + segment->decoded;
                count = segment->count;
                r = clean_names(clean, then, &kept);
            }
            else
            {
                g = (litryn_native_edit_part){*then, last, segment->from};
            }
            ++k;
        }
        if (r == LITRYN_OK && run)
        {
            const size_t at_cell = (size_t)(run - cells);
            r = segment_build(records, run, bends ? bends + at_cell : NULL,
                              flat->sources + 2 * at_cell, count, &kept, &built, &g.segment);
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        litryn_native_edit_part *const before =
            parts.length ? (litryn_native_edit_part *)parts.data + parts.length - 1 : NULL;
        if (g.source && before && before->source && before->from == g.from &&
            litryn_native_edit_segment_join(&before->segment, &g.segment))
        {
            at += g.segment.count;
            continue;
        }
        g.segment.first_cell = at;
        at += g.segment.count;
        r = litryn_vector_append(&parts, &g, 1);
    }
    if (r == LITRYN_OK)
    {
        litryn_native_edit_descriptors d = *flat;
        d.cells = NULL;
        d.bends = NULL;
        d.sources = NULL;
        d.count = at;
        litryn_native_edit_limits bare = limits;
        bare.without_movement = bare.without_points = true;
        r = litryn_native_edit_assemble_pages(a, last ? &records : NULL, &d, parts.data,
                                              parts.length, bare, out);
        r = r == LITRYN_OK
                ? litryn_native_edit_prepare(*out, !limits.without_points, !limits.without_movement)
                : r;
    }
    const litryn_native_edit_chunk *const *made = built.data;
    for (size_t j = 0; j < built.length; ++j)
    {
        litryn_native_edit_chunk_release(made[j]);
    }
    litryn_vector_destroy(&built);
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&parts);
    return r;
}

/* The cells of a passed segment and their stops' sources, after those there: a line of it is clean
 * until one is another. */
static litryn_result read_cells(const litryn_forward_targets *targets,
                                const litryn_native_edit_segment *g, litryn_vector *cells,
                                litryn_vector *sources, bool *clean)
{
    TRY(litryn_vector_reserve(cells, cells->length + g->count));
    TRY(litryn_vector_reserve(sources, sources->length + 2 * g->count));
    litryn_forward_cursor hint = {0};
    for (size_t i = 0; i < g->count; ++i)
    {
        litryn_native_edit_cell c = litryn_native_edit_segment_cell(g, i);
        if (c.target >= litryn_forward_target_count(targets))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* It must be of its target's group, as a new cell is. */
        const size_t group = litryn_forward_target_group(targets, &hint, c.target);
        if (c.navigation_group != group)
        {
            clean[c.line] = false;
            c.navigation_group = group;
        }
        const litryn_native_edit_source edges[2] = {litryn_native_edit_segment_source(g, i, false),
                                                    litryn_native_edit_segment_source(g, i, true)};
        TRY(litryn_vector_append(cells, &c, 1));
        TRY(litryn_vector_append(sources, edges, 2));
    }
    return LITRYN_OK;
}

/* Which lines of the last capture's are read again. The edges of a line's cells follow from the
 * text it shows and from what stands near it, and two lines that go on from one another as they
 * did (went_on) stand beside the same: so only what the edges read from any other place between two
 * lines, or from where no line is shown, is asked for again (read_from). */
typedef struct line_reader
{
    const litryn_text_display_view *display;
    litryn_text_display_reader at;
    const litryn_page_moves *moves;
    size_t run_at, alone_at; /* Where the moves are read. */
    const bool *kept;        /* The lines whose cells are the last capture's, */
    bool *clean;             /* those of them to be read, as long as they are unchanged, */
    litryn_vector lines;     /* and these again (size_t), each once. */
    paragraph_reader *text;
    litryn_unicode_word_work work;
} line_reader;

/* The line shown that the text goes on in after line `line`, or (`back`) the one it goes on from:
 * SIZE_MAX for none. */
static size_t line_beside(line_reader *r, size_t line, bool back)
{
    const litryn_text_display_view *const d = r->display;
    const size_t composed = litryn_text_display_read_composition_line(&r->at, line);
    if (back && !composed)
    {
        return SIZE_MAX;
    }
    const size_t next = back ? composed - 1 : composed + 1;
    size_t beside = back ? line - 1 : line + 1;
    if (beside >= d->line_count ||
        litryn_text_display_read_composition_line(&r->at, beside) != next)
    {
        beside = litryn_text_display_source_line(d, next);
    }
    return beside < d->line_count && litryn_text_display_line_exact(d, beside) ? beside : SIZE_MAX;
}

/* By how much kept line `line` moved since the last capture. */
static const litryn_text_move *line_moved(line_reader *r, size_t line)
{
    const size_t page = litryn_text_display_reader_page(&r->at, line);
    const litryn_page_run *run = litryn_page_moves_run(r->moves, &r->run_at, page);
    return run ? &run->flow[litryn_text_display_page_flow(r->display, page, line)]
               : &litryn_page_moves_lines(r->moves, &r->alone_at, page)[line - r->at.first].move;
}

/* Whether lines a and b, which go on from one another, did so in the last capture's: both are its
 * lines, moved by one amount. */
static bool went_on(line_reader *r, size_t a, size_t b)
{
    if (!r->kept[a] || !r->kept[b])
    {
        return false;
    }
    const litryn_text_move *const x = line_moved(r, a);
    const litryn_text_move *const y = line_moved(r, b);
    return x->by[LITRYN_MOVE_LOGICAL] == y->by[LITRYN_MOVE_LOGICAL] &&
           x->by[LITRYN_MOVE_TARGET] == y->by[LITRYN_MOVE_TARGET];
}

/* The text past the end of kept line `line`, or (`before`) before its start, may be another: the
 * line is read again, and on from there each as far as that tells an edge. A paragraph's first
 * cell, or its last, is told by all of its cells up to its first word: of the lines that show
 * blanks there all are read or none. */
static litryn_result read_from(line_reader *r, size_t line, bool before)
{
    litryn_glyph_geometry_line l = litryn_text_display_read_line(&r->at, line);
    const size_t p = l.paragraph;
    if (p >= r->text->snapshot->paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_text_paragraph_get(&r->text->snapshot->records, p).logical_length)
    {
        return LITRYN_OK;
    }
    TRY(paragraph_read(r->text, p));
    const size_t start = r->text->paragraph.logical_start;
    const size_t length = r->text->paragraph.logical_length;
    const size_t from = l.logical_start - start + (before ? 0 : l.logical_length);
    if (l.logical_start < start || from > length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t words[2] = {from, from};
    size_t sentences[2] = {from, from};
    litryn_unicode_word_around(r->text->bytes, length, &words[0], &words[1], &r->work);
    litryn_unicode_sentence_around(r->text->bytes, length, &sentences[0], &sentences[1], &r->work);
    size_t to = before ? (words[1] > sentences[1] ? words[1] : sentences[1])
                       : (words[0] < sentences[0] ? words[0] : sentences[0]);
    to = text_from(r->text, to, !before);
    for (;;)
    {
        if (!r->clean[line])
        {
            r->clean[line] = true;
            TRY(litryn_vector_append(&r->lines, &line, 1));
        }
        const size_t edge = l.logical_start - start + (before ? l.logical_length : 0);
        const size_t all = before ? length : 0;
        to = text_from(r->text, edge, !before) == all ? all : to;
        line = (before ? to < edge : to > edge) ? SIZE_MAX : line_beside(r, line, !before);
        if (line == SIZE_MAX || !r->kept[line])
        {
            return LITRYN_OK;
        }
        l = litryn_text_display_read_line(&r->at, line);
        if (l.paragraph != p)
        {
            return LITRYN_OK;
        }
    }
}

/* The text before kept line `line` (`before`), or past its end: the same where the line there is
 * the one that was, and where the line begins its paragraph, or ends it, as it did in the last
 * capture's too. */
static litryn_result read_beside(line_reader *r, size_t line, bool before)
{
    const size_t beside = line_beside(r, line, before);
    if (beside != SIZE_MAX && went_on(r, line, beside))
    {
        return LITRYN_OK;
    }
    const litryn_glyph_geometry_line l = litryn_text_display_read_line(&r->at, line);
    const litryn_text_paragraph p =
        litryn_text_paragraph_get(&r->text->snapshot->records, l.paragraph);
    const bool apart =
        before ? l.logical_start == p.logical_start
               : l.logical_start + l.logical_length == p.logical_start + p.logical_length;
    return apart ? LITRYN_OK : read_from(r, line, before);
}

/* Lines `first` to `last`, each of which goes on from the one before as it did. */
static litryn_result read_round(line_reader *r, size_t first, size_t last)
{
    TRY(read_beside(r, first, true));
    return read_beside(r, last, false);
}

static int number_order(const void *x, const void *y)
{
    const size_t a = *(const size_t *)x;
    const size_t b = *(const size_t *)y;
    return a < b ? -1 : a > b;
}

/* The lines that are to be read again, in order. */
static litryn_result lines_again(line_reader *r)
{
    const litryn_text_display_view *const d = r->display;
    for (size_t p = litryn_text_display_next_exact(d, 0); p < d->page_count;
         p = litryn_text_display_next_exact(d, p + 1))
    {
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(d, p);
        const litryn_text_display_line_chunk *const c = d->page_lines[p].chunk;
        if (page.line_count && c->in_order && litryn_page_moves_run(r->moves, &r->run_at, p))
        {
            for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
            {
                size_t first = 0;
                size_t last = page.line_count - 1;
                for (; first < page.line_count && c->lines[first].flow != f; ++first)
                {
                }
                for (; last > first && c->lines[last].flow != f; --last)
                {
                }
                TRY(first < page.line_count
                        ? read_round(r, page.first_line + first, page.first_line + last)
                        : LITRYN_OK);
            }
            continue;
        }
        for (size_t line = page.first_line; line < page.first_line + page.line_count; ++line)
        {
            TRY(r->kept[line] ? read_round(r, line, line) : LITRYN_OK);
        }
    }
    if (r->lines.length)
    {
        qsort(r->lines.data, r->lines.length, sizeof(size_t), number_order);
    }
    return LITRYN_OK;
}

/* What the passed segments are read into: those of `lines`, in order. */
typedef struct passed_reader
{
    const litryn_forward_targets *targets;
    const litryn_vector *lines;
    litryn_vector *cells, *sources;
    bool *clean;
    litryn_vector parts; /* passed_page. */
} passed_reader;

/* Cells [at, end) of a passed segment, whole lines, as one of its own. */
static litryn_result pass_part(passed_reader *r, const passed_page *page, size_t at, size_t end,
                               bool read)
{
    passed_page part = {.placed = litryn_native_edit_segment_range(&page->placed, at, end),
                        .from = page->from,
                        .decoded = r->cells->length};
    if (read)
    {
        part.count = part.placed.count;
        TRY(read_cells(r->targets, &part.placed, r->cells, r->sources, r->clean));
    }
    return litryn_vector_append(&r->parts, &part, 1);
}

/* A passed segment parted where its lines to be read begin and end. */
static litryn_result read_lines(passed_reader *r, const passed_page *page)
{
    const litryn_native_edit_segment *const g = &page->placed;
    const size_t *const lines = r->lines->data;
    litryn_native_edit_extent room;
    const litryn_native_edit_extent *const e = litryn_native_edit_segment_extent(g, &room);
    const size_t last = g->line + e->max_line;
    size_t i = 0;
    for (size_t past = r->lines->length; i < past;)
    {
        const size_t mid = i + (past - i) / 2;
        const bool under = lines[mid] < g->line + e->min_line;
        i = under ? mid + 1 : i;
        past = under ? past : mid;
    }
    size_t from = 0;
    while (i < r->lines->length && lines[i] <= last)
    {
        const size_t at = litryn_native_edit_segment_before(g, from, lines[i]);
        while (++i < r->lines->length && lines[i] <= last && lines[i] == lines[i - 1] + 1)
        {
        }
        const size_t end = litryn_native_edit_segment_before(g, at, lines[i - 1] + 1);
        if (at < end)
        {
            TRY(from < at ? pass_part(r, page, from, at, false) : LITRYN_OK);
            TRY(pass_part(r, page, at, end, true));
            from = end;
        }
    }
    return !from             ? litryn_vector_append(&r->parts, page, 1)
           : from < g->count ? pass_part(r, page, from, g->count, false)
                             : LITRYN_OK;
}

static litryn_result read_passed(const litryn_forward_targets *targets, const litryn_vector *lines,
                                 litryn_vector *passed, litryn_vector *cells,
                                 litryn_vector *sources, bool *clean)
{
    passed_reader reader = {
        .targets = targets, .lines = lines, .cells = cells, .sources = sources, .clean = clean};
    litryn_result r = litryn_vector_init(&reader.parts, passed->allocator, sizeof(passed_page),
                                         _Alignof(passed_page));
    for (size_t k = 0; r == LITRYN_OK && k < passed->length; ++k)
    {
        r = read_lines(&reader, (const passed_page *)passed->data + k);
    }
    if (r == LITRYN_OK)
    {
        const litryn_vector was = *passed;
        *passed = reader.parts;
        reader.parts = was;
    }
    litryn_vector_destroy(&reader.parts);
    return r;
}

static litryn_result pass_line(const litryn_text_display_view *d, last_capture *o, size_t li,
                               const litryn_line_move *m, size_t *visits, size_t limit,
                               litryn_vector *ranges, bool *passed);

litryn_result litryn_native_edit_capture_create(
    litryn_allocator a, litryn_record_store records, const litryn_render_frame *frame,
    const litryn_native_inspection *inspection, const litryn_forward_targets *targets,
    litryn_native_gaps *gaps, const litryn_authored_result *authored,
    const litryn_inspection_reuse *reuse, litryn_native_edit_limits limits,
    litryn_native_edit_capture *out)
{
    litryn_forward_cursor near = {0}; /* Where the last target read is: cells come in text order. */
    if (!out || !targets || !authored || (gaps && gaps->frame != frame) || !limits.stops ||
        !limits.records || !limits.construction_visits ||
        (reuse && (!litryn_allocator_is_valid(records.allocator) || !reuse->moves ||
                   !reuse->previous_display || !reuse->interaction ||
                   reuse->display != litryn_render_frame_display(frame))))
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
    litryn_text_near paragraph = {0};
    s.records.near = &paragraph; /* Its lines read their paragraphs in order. */
    TRY(litryn_native_inspection_get(inspection, &in, &w));
    litryn_native_edit_regions regions = {.reader = {.inspection = inspection},
                                          .count = in.region_count};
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
    litryn_native_edit_capture v = {0};
    litryn_text_display_view last_display = {0};
    last_capture last = {.display = &last_display};
    if (reuse)
    {
        TRY(litryn_text_display_get(reuse->previous_display, &last_display));
        last.index = reuse->interaction->geometry;
    }
    /* The cells of the lines made here, and their stops' sources beside them, two for each. */
    litryn_vector cells = {0};
    litryn_vector bends = {0};             /* bent_cell: the turned cells' bends, in cell order. */
    litryn_native_edit_bend *dense = NULL; /* Per cell once any is bent (desc.bends). */
    size_t dense_count = 0;
    litryn_vector sources = {0};
    bool too_wide = false; /* A cell index past its 32-bit width (to32): refused below. */
    TRY(litryn_vector_init(&cells, a, sizeof(litryn_native_edit_cell),
                           _Alignof(litryn_native_edit_cell)));
    litryn_result r = litryn_vector_init(&sources, a, sizeof(litryn_native_edit_source),
                                         _Alignof(litryn_native_edit_source));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bends, a, sizeof(bent_cell), _Alignof(bent_cell));
    }
    /* The inline maths broken into pieces being gathered on a line: its line, target and left. */
    size_t piece_line = SIZE_MAX;
    size_t piece_target = SIZE_MAX;
    litryn_layout_unit piece_left = 0;
    bool piece_opens = false;
    if (s.paragraph_count > limits.construction_visits - in.pages ||
        d.cluster_count > limits.construction_visits - in.pages - s.paragraph_count)
    {
        litryn_vector_destroy(&sources);
        litryn_vector_destroy(&cells);
        litryn_native_edit_capture_destroy(&v);
        return LITRYN_ERROR_LIMIT;
    }
    size_t visits = s.paragraph_count + in.pages + d.cluster_count;
    boundary_cache cache = {.item = SIZE_MAX};
    if (d.line_count > limits.construction_visits - visits)
    {
        litryn_vector_destroy(&sources);
        litryn_vector_destroy(&cells);
        litryn_native_edit_capture_destroy(&v);
        return LITRYN_ERROR_LIMIT;
    }
    visits += d.line_count;
    /* Per line: its cells are the last capture's (kept: their word edges stand unless annotation
     * finds a new cell in their segment), and, once read, unchanged (clean). */
    litryn_vector clean_lines = {0};
    litryn_vector kept_lines = {0};
    litryn_cluster_cuts cuts = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_cluster_cuts_init(&cuts, a, &s, targets);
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
        }
    }
    bool *clean = reuse ? clean_lines.data : NULL;
    size_t runs_at = 0;
    size_t alone_at = 0;
    const litryn_line_move *moved = NULL; /* Of the lines of the page read. */
    litryn_vector passed = {0};
    paragraph_reader text = {.snapshot = &s, .targets = targets, .index = SIZE_MAX};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&passed, a, sizeof(passed_page), _Alignof(passed_page));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&text.held, a, 1, 1);
    }
    litryn_text_cursor text_at = {0}; /* The bytes before a cell. */
    const cell_capture writer = {.s = &s,
                                 .targets = targets,
                                 .authored = authored,
                                 .visits = &visits,
                                 .limit = limits.construction_visits,
                                 .cache = &cache,
                                 .text_at = &text_at,
                                 .cells = &cells,
                                 .bends = &bends,
                                 .sources = &sources};
    /* The inspection holds the display's page box chunks: its boxes are the display's. */
    for (size_t line_id = 0; r == LITRYN_OK && line_id < d.exact_lines; ++line_id)
    {
        if (visits++ == limits.construction_visits)
        {
            r = LITRYN_ERROR_LIMIT;
            break;
        }
        if (cells.length > limits.stops / 2 || cells.length > limits.records)
        {
            r = LITRYN_ERROR_LIMIT; /* As the index would refuse them. */
            break;
        }
        const size_t on = litryn_text_display_reader_page(&d_read, line_id);
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(&d, on);
        if (!litryn_text_display_page_exact(&d, on))
        {
            /* A pending page between exact ones: no cells, regions or gaps. */
            r = litryn_native_edit_regions_after(&regions, on);
            line_id = page.first_line + page.line_count - 1;
            continue;
        }
        const litryn_page_run *run = NULL;
        if (reuse && line_id == page.first_line)
        {
            run = litryn_page_moves_run(reuse->moves, &runs_at, on);
            moved = run ? NULL : litryn_page_moves_lines(reuse->moves, &alone_at, on);
        }
        if (run)
        {
            r = pass_page(&d, &last, run, on, &visits, limits.construction_visits, &passed);
            r = r == LITRYN_OK ? litryn_native_edit_regions_after(&regions, on) : r;
            memset((bool *)kept_lines.data + line_id, 1, page.line_count * sizeof(bool));
            line_id += page.line_count - 1;
            continue;
        }
        const size_t line_cells = cells.length;
        const litryn_glyph_geometry_line physical_value =
            litryn_text_display_read_line(&d_read, line_id);
        const litryn_glyph_geometry_line *physical = &physical_value;
        /* A line proved moved from the last display passes its cells on. */
        const litryn_line_move *m = moved ? &moved[line_id - page.first_line] : NULL;
        if (m && m->from != SIZE_MAX)
        {
            bool moved_line = false;
            r = pass_line(&d, &last, line_id, m, &visits, limits.construction_visits, &passed,
                          &moved_line);
            if (r != LITRYN_OK)
            {
                break;
            }
            if (moved_line)
            {
                ((bool *)kept_lines.data)[line_id] = true;
                ++v.lines_passed;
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
        const litryn_text_paragraph p_at =
            litryn_text_paragraph_get(&s.records, physical->paragraph);
        const litryn_text_paragraph *p = &p_at;
        litryn_text_line_end line_end;
        const litryn_text_line_end *turned_end =
            turned && litryn_text_display_line_end(&d, line_id, &line_end) ? &line_end : NULL;
        const bool stands = !turned || turned_end;
        if (stands && p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY)
        {
            r = caret_cell(&d, targets, p, line_id, blank_caret(&d, physical, line_id), turned_end,
                           &too_wide, &cells, &bends, &sources);
        }
        if (stands && p->record->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY &&
            p->logical_length && !physical->logical_length && !physical->cluster_count)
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
            if (litryn_text_byte_at(&s.records, &text_at, origin) != '\n')
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            r = target_at(&s, targets, origin, 1, &visits, limits.construction_visits, &cache,
                          &target);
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
                    .top = litryn_inspection_line_top(&d, line_id, physical->block_start),
                    .bottom = physical->block_end,
                    .kind = LITRYN_NATIVE_EDIT_HARDLINE};
                r = append_break(&s, &text_at, targets, &cell, &visits, limits.construction_visits,
                                 &cache, &cells, &sources);
                r = r == LITRYN_OK ? empty_cell(cell, turned_end, edges, &cells, &bends, &sources)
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
            const litryn_text_display_page_records *shown =
                litryn_text_display_records_at(&d, physical->page);
            const litryn_text_display_cluster c_value =
                litryn_inspection_cluster(&d, shown, physical, i);
            const litryn_text_display_cluster *c = &c_value;
            const litryn_glyph_geometry_cluster *g = &c->geometry;
            r = litryn_native_edit_regions_seek(&regions, line_id, i, &visits,
                                                limits.construction_visits);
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
            const litryn_inspection_binding *at = &regions.first;
            const bool regioned = regions.have_first && at->cluster == i;
            litryn_glyph_turn turn = {0};
            const bool bent = turned && litryn_text_display_cluster_turn(shown, c, &turn);
            bool bridge = g->suppressed || g->display_empty ||
                          (regioned ? at->layout_generated : g->inline_start == g->inline_end) ||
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
            /* An authored character showing nothing of its own that opens its paragraph or the line
             * a break starts (a joiner, a soft hyphen) has no stop before it to bridge from: it is
             * a cell of its own, with its two stops, so Delete there takes it as the grapheme it is
             * (EDITING "Unicode boundaries"). A tab a soft wrap follows is one too, for it takes no
             * room there. */
            const bool own_cell =
                bridge && !g->suppressed && !(turned && !bent) &&
                (c->logical_start == p->logical_start ||
                 litryn_text_byte_at(&s.records, &text_at, c->logical_start - 1) == '\n' ||
                 (!(regioned && at->layout_generated) &&
                  litryn_text_byte_at(&s.records, &text_at, c->logical_start) == '\t'));
            size_t target = SIZE_MAX;
            if (bridge)
            {
                r = target_at(&s, targets, c->logical_start, c->logical_length, &visits,
                              limits.construction_visits, &cache, &target);
                if (r != LITRYN_OK)
                {
                    break;
                }
                /* Only a text's own space hangs: one inside inline maths is the formula's. */
                bridge = !own_cell && !(hanging && target != SIZE_MAX &&
                                        litryn_forward_target_at(targets, &near, target).kind ==
                                            LITRYN_FORWARD_TARGET_TEXT);
            }
            else if (regioned && at->edit_state == LITRYN_INSPECTION_EDIT_TARGET)
            {
                target = at->edit_target;
            }
            if (target == SIZE_MAX)
            {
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
            const bool rtl = c->direction == LITRYN_TYPESETTING_RTL;
            const litryn_native_edit_cell cell = {
                .target = target,
                .page = g->page,
                .line = g->line,
                .cluster = i,
                .start = cell_start,
                .length = (litryn_u32)cell_length, /* At most its cluster run's: 32 bits. */
                .left = cell_left,
                .right = g->inline_start > g->inline_end ? g->inline_start : g->inline_end,
                .top = litryn_inspection_line_top(
                    &d, g->line, litryn_text_display_read_placed(&d_read, g->line)->block_start),
                .bottom = litryn_text_display_read_placed(&d_read, g->line)->block_end,
                .rtl = rtl,
                .suppressed = bridge,
                .bent = !bridge && bent,
                .continuation = continuation,
                .continued = continued,
                .opening = opening,
                .paragraph_start = !bridge && cell_start == p->logical_start};
            const litryn_cluster_box box = {.line = line_id,
                                            .line_start = physical->logical_start,
                                            .line_end =
                                                physical->logical_start + physical->logical_length,
                                            .start = cell.start,
                                            .end = cell.start + cell.length,
                                            .left = cell.left,
                                            .right = cell.right,
                                            .rtl = rtl};
            litryn_native_edit_bend bend = {.place = {turn.place[0], turn.place[1]},
                                            .anchor = {turn.anchor[0], turn.anchor[1]}};
            memcpy(bend.axes, turn.axes, sizeof(bend.axes));
            const size_t own = cells.length;
            const size_t own_source = sources.length;
            size_t count = 1;
            r = bridge
                    ? LITRYN_OK
                    : litryn_cluster_cut(&cuts, &box, &visits, limits.construction_visits, &count);
            r = r == LITRYN_OK ? cluster_cells(&writer, &cell, cuts.parts.data, count, &bend) : r;
            if (r == LITRYN_OK && own > line_cells && cells.length > own)
            {
                r = join_cells(&writer, &cuts, &box, own, own_source);
            }
        }
        if (r == LITRYN_OK && stands && physical->cluster_count &&
            litryn_text_paragraph_caret_line(p, physical->logical_start, physical->logical_length))
        {
            r = caret_cell(&d, targets, p, line_id, label_end(&d, physical, line_id), turned_end,
                           &too_wide, &cells, &bends, &sources);
        }
        const bool gapped = r == LITRYN_OK && gaps && !turned;
        if (gapped)
        {
            litryn_native_gaps_line(gaps, line_id);
        }
        for (litryn_native_gap_placement g;
             r == LITRYN_OK && gapped && litryn_native_gaps_next(gaps, &g);)
        {
            if (visits++ == limits.construction_visits)
            {
                r = LITRYN_ERROR_LIMIT;
                break;
            }
            const litryn_forward_target t = litryn_forward_target_at(targets, &near, g.target);
            litryn_native_edit_cell cell = {.target = g.target,
                                            .page = to32(g.page, &too_wide),
                                            .line = to32(g.line, &too_wide),
                                            .cluster = SIZE_MAX,
                                            .start = g.logical,
                                            .left = g.left,
                                            .right = g.right,
                                            .top = g.top,
                                            .bottom = g.bottom,
                                            .kind = LITRYN_NATIVE_EDIT_VACANT_GAP,
                                            .singleton_right = g.singleton_right};
            litryn_native_edit_source edges[2] = {{SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                                                  {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
            edges[g.singleton_right ? 1 : 0].position = t.gap_position;
            r = litryn_vector_append(&cells, &cell, 1);
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&sources, edges, 2);
            }
        }
    }
    if (r == LITRYN_OK)
    {
        litryn_native_edit_cell *captured = cells.data;
        litryn_forward_cursor hint = {0};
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
                litryn_forward_target_group(targets, &hint, captured[i].target);
        }
    }
    /* The cells before flat_end are the lines' made here. */
    const size_t flat_end = cells.length;
    v.made_cells = flat_end;
    if (r == LITRYN_OK && reuse && passed.length)
    {
        line_reader again = {.display = &d,
                             .at = litryn_text_display_read(&d),
                             .moves = reuse->moves,
                             .kept = kept_lines.data,
                             .clean = clean,
                             .text = &text};
        r = litryn_vector_init(&again.lines, a, sizeof(size_t), _Alignof(size_t));
        r = r == LITRYN_OK ? lines_again(&again) : r;
        r = r == LITRYN_OK ? read_passed(targets, &again.lines, &passed, &cells, &sources, clean)
                           : r;
        litryn_vector_destroy(&again.lines);
        v.read_cells = cells.length - flat_end;
        v.edge_visits = again.work.visits + text.visits;
        visits += v.edge_visits;
        text.visits = 0;
    }
    if (r == LITRYN_OK && too_wide)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (r == LITRYN_OK)
    {
        size_t retained = cells.capacity * sizeof(litryn_native_edit_cell) +
                          sources.capacity * sizeof(litryn_native_edit_source);
        if (retained >= limits.storage_bytes || visits >= limits.construction_visits)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        else
        {
            edge_capture edges = {.snapshot = &s,
                                  .targets = targets,
                                  .text = &text,
                                  .cells = cells.data,
                                  .count = cells.length,
                                  .clean = clean};
            for (unsigned units = 0; r == LITRYN_OK && units < 2; ++units)
            {
                r = annotate(&edges, a, units, limits.storage_bytes - retained,
                             limits.construction_visits - visits);
                const litryn_unicode_word_work work = edges.reader.work;
                visits += work.visits;
                v.edge_targets += edges.read;
                v.edge_visits += work.visits;
                if (!units)
                {
                    v.word_bytes = work.bytes;
                    v.word_boundaries = work.boundaries;
                    v.word_visits = work.visits;
                }
            }
        }
    }
    if (r == LITRYN_OK)
    {
        size_t retained = cells.capacity * sizeof(litryn_native_edit_cell) +
                          sources.capacity * sizeof(litryn_native_edit_source);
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
            /* Framed, it holds the inspection's rows. */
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
                                                   .sources = sources.data,
                                                   .rows = in.rows};
            /* Without a records allocator its chunks are its own. */
            const litryn_record_store chunks = {
                litryn_allocator_is_valid(records.allocator) ? records.allocator : a, records.ids};
            if (r == LITRYN_OK && sources.length != 2 * cells.length)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT; /* Two stops for every cell, in its order. */
            }
            r = r != LITRYN_OK ? r
                               : assemble(a, chunks, last.index, &desc, flat_end, &passed, clean,
                                          limits, &v.geometry);
            if (r == LITRYN_OK)
            {
                v.stop_count = 2 * cells_in(v.geometry);
                v.visits = visits + litryn_native_edit_construction(v.geometry);
                v.storage_bytes = litryn_native_edit_storage(v.geometry);
            }
        }
    }
    litryn_vector_destroy(&sources);
    if (dense)
    {
        litryn_deallocate(a, dense, dense_count * sizeof(*dense),
                          _Alignof(litryn_native_edit_bend));
    }
    litryn_vector_destroy(&bends);
    litryn_vector_destroy(&cells);
    litryn_cluster_cuts_destroy(&cuts);
    litryn_vector_destroy(&clean_lines);
    litryn_vector_destroy(&kept_lines);
    litryn_vector_destroy(&passed);
    litryn_vector_destroy(&text.held);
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

/* Line li, proved moved from line m->from of the last display (litryn_line_move): its cells are
 * that line's of the last index, each moved by the two lines' differences (cluster, line, start,
 * positions) and the proof's (target, group, source). They stand as the range of the last index's
 * segment holding them, joined to the range before when it continues it, unread but for their
 * kinds; a line it gave no cells passes with none. *passed false: nothing added, the line is built.
 */
static litryn_result pass_line(const litryn_text_display_view *d, last_capture *o, size_t li,
                               const litryn_line_move *m, size_t *visits, size_t limit,
                               litryn_vector *ranges, bool *passed)
{
    *passed = false;
    if (m->from >= o->display->exact_lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t ml = m->from;
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line *line = &line_value;
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o->display, ml);
    /* Line ml's cells in the last index: a run of its page's segment, in line order. */
    size_t held = 0;
    const litryn_native_edit_segment *const segments = litryn_native_edit_segments(o->index, &held);
    size_t end = 0;
    TRY(last_segments(o, was.page, visits, limit, &end));
    size_t from = o->near;
    size_t at = 0;
    size_t stop = 0;
    unsigned kinds = 0;
    for (; from < end; ++from)
    {
        const litryn_native_edit_segment *const g = &segments[from];
        at = litryn_native_edit_segment_before(g, 0, ml);
        if (at < g->count && g->line + litryn_native_edit_segment_cells(g)[at].line == ml)
        {
            if (!litryn_native_edit_segment_line_run(g, at, &stop, &kinds))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
    }
    const size_t count = stop - (stop ? at : 0);
    if (!count)
    {
        /* Line ml had no cells in the last index, which built every cell of each exact page's
         * lines in line order (so the search above finds any): no cluster of it had a stop (its
         * regions read-only, as a note's number where its body is collected). Its regions are
         * that line's moved (litryn_line_move.segment) and its clusters, items and targets proved
         * alike, so it has none now either: passed with nothing to add. */
        *passed = m->segment != SIZE_MAX;
        return LITRYN_OK;
    }
    if (!(m->move.known & 1u << LITRYN_MOVE_TARGET))
    {
        return LITRYN_OK; /* Its cells have a target, which none of the items proved has. */
    }
    if (*visits > limit || count > limit - *visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *visits += count;
    const unsigned passable = 1u << LITRYN_NATIVE_EDIT_TEXT_CLUSTER |
                              1u << LITRYN_NATIVE_EDIT_SOURCE_BREAK |
                              1u << LITRYN_NATIVE_EDIT_VACANT_GAP;
    if (li >= UINT32_MAX || line->page >= UINT32_MAX || (kinds & ~passable))
    {
        return LITRYN_OK;
    }
    /* Unsigned wraparound is defined; each number a cell holds lands on its new one. */
    litryn_native_edit_segment moved =
        litryn_native_edit_segment_range(&segments[from], at, at + count);
    moved.page = line->page;
    moved.target += m->move.by[LITRYN_MOVE_TARGET];
    moved.line += li - ml;
    moved.cluster += line->first_cluster - was.first_cluster;
    moved.start += m->move.by[LITRYN_MOVE_LOGICAL];
    moved.navigation_group += m->move.by[LITRYN_MOVE_GROUP];
    moved.x += m->inline_by;
    moved.y += m->block_by;
    moved.source += m->move.by[LITRYN_MOVE_SOURCE];
    passed_page *last = ranges->length ? (passed_page *)ranges->data + ranges->length - 1 : NULL;
    if (!last || last->from != from || !litryn_native_edit_segment_join(&last->placed, &moved))
    {
        const passed_page pass = {.placed = moved, .from = from};
        TRY(litryn_vector_append(ranges, &pass, 1));
    }
    *passed = true;
    return LITRYN_OK;
}
