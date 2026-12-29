#include "native_edit_capture.h"
#include "cluster_parts.h"
#include "native_edit_regions.h"
#include "native_edit_sources.h"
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
        litryn_native_edit_sources_release(&v->source_segments);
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
 * hold and the paragraphs holding those, not every target and mapping of the text: the cells are
 * few against the targets and mappings. A capture from nothing reads them all, and so checks this
 * one. */
static bool sparse_edges(const litryn_evaluated_snapshot *s, const litryn_forward_targets *targets,
                         size_t cells)
{
    return cells < (litryn_forward_target_count(targets) + s->mapping_count) / 4;
}

/* Whether t is a text of the snapshot's: any other target has no word edge. */
static bool has_text(const litryn_evaluated_snapshot *s, const litryn_forward_target *t)
{
    return t->kind == LITRYN_FORWARD_TARGET_TEXT && t->logical_start <= s->text_length &&
           t->logical_length <= s->text_length - t->logical_start;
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

/* A kept cell's edges changed: its line's records are made again. */
static void edges_changed(bool *clean, size_t line)
{
    if (clean)
    {
        clean[line] = false;
    }
}

/* The word edges of the cells order[first, end), of one target whose text gives none: its mappings
 * leave out a part of it, or it is not strict UTF-8. */
static void words_none(litryn_native_edit_cell *c, const size_t *order, size_t first, size_t end,
                       bool *clean)
{
    for (size_t i = first; i < end; ++i)
    {
        litryn_native_edit_cell *k = &c[order[i]];
        if (k->logical_before_word || k->logical_after_word)
        {
            k->logical_before_word = k->logical_after_word = LITRYN_NATIVE_WORD_NONE;
            edges_changed(clean, k->line);
        }
    }
}

/* Marks (1, relative to the target `own`) the ends of its cells order[first, end) whose edges are
 * to be read: the new ones, and the kept ones on a line without a word edge, which the last
 * capture's text may have given none (words_none). */
static void mark_unread(const litryn_native_edit_cell *c, const size_t *order, size_t first,
                        size_t end, const bool *kept_lines, const litryn_forward_target *own,
                        unsigned char *mark)
{
    for (size_t i = first; i < end;)
    {
        const size_t line = c[order[i]].line;
        bool known = false;
        size_t past = i;
        for (; past < end && c[order[past]].line == line; ++past)
        {
            known |= c[order[past]].logical_before_word || c[order[past]].logical_after_word;
        }
        for (; i < past; ++i)
        {
            const litryn_native_edit_cell *cell = &c[order[i]];
            if (!(known && kept_lines[line]) && cell->start >= own->logical_start &&
                cell->start - own->logical_start <= own->logical_length &&
                cell->length <= own->logical_length - (cell->start - own->logical_start))
            {
                mark[cell->start - own->logical_start] = 1;
                mark[cell->start - own->logical_start + cell->length] = 1;
            }
        }
    }
}

static litryn_result annotate_words(litryn_allocator allocator,
                                    const litryn_evaluated_snapshot *snapshot,
                                    const litryn_forward_targets *targets, litryn_vector *cells,
                                    const bool *kept_lines, bool *clean, bool sparse,
                                    size_t storage_limit, size_t visit_limit,
                                    litryn_unicode_word_work *out, size_t *read)
{
    *read = 0;
    const size_t count = litryn_forward_target_count(targets);
    const size_t n = cells->length;
    litryn_forward_cursor hint = {0};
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
        if (!has_text(snapshot, &target))
        {
            continue;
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
    if (!snapshot->records.chunks)
    {
        result = LITRYN_ERROR_INVALID_ARGUMENT;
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
                                            .valid = has_text(snapshot, &at)};
            }
            order[i] = keys[i].cell;
            ++states[k - 1].end;
        }
        /* A target's mappings are its paragraph's, and start before its end: they start in logical
         * order. One without text takes no edges, and a gap stands in no paragraph. */
        litryn_text_cursor mapped = {0};
        for (size_t k = 0; k < slots && result == LITRYN_OK; ++k)
        {
            word_target *state = &states[k];
            if (!state->valid)
            {
                continue;
            }
            const litryn_forward_target own =
                litryn_forward_target_at(targets, &hint, state->target);
            const size_t end = own.logical_start + own.logical_length;
            const litryn_text_place *place =
                litryn_text_place_at(&mapped, snapshot->records.chunks, own.paragraph);
            const size_t past = place->mapping + place->chunk->mapping_count;
            for (size_t i = place->mapping; i < past; ++i)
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
            states[i] = (word_target){
                .target = i, .covered = at.logical_start, .valid = has_text(snapshot, &at)};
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
        litryn_text_cursor mapped = {0};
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
        litryn_text_cursor texts = {0};
        for (size_t k = 0; k < slots && result == LITRYN_OK; ++k)
        {
            ++work.visits;
            const word_target *state = &states[k];
            const size_t id = state->target;
            const litryn_forward_target own = litryn_forward_target_at(targets, &hint, id);
            if (!state->valid || state->first == state->end ||
                state->covered != own.logical_start + own.logical_length)
            {
                words_none(c, order, state->first, state->end, clean);
                continue;
            }
            if (work.visits >= visit_limit)
            {
                result = LITRYN_ERROR_LIMIT;
                break;
            }
            const size_t length = own.logical_length;
            const unsigned char *text =
                litryn_text_bytes_at(&snapshot->records, &texts, own.logical_start, length);
            if (!text)
            {
                words_none(c, order, state->first, state->end, clean); /* No one paragraph's. */
                continue;
            }
            /* The last capture's cells keep their edges: only the segments holding a new cell are
             * classified, the whole text checked first. */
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
                    words_none(c, order, state->first, state->end, clean);
                    continue;
                }
                memset(mark, 0, length + 1);
                mark_unread(c, order, state->first, state->end, kept_lines, &own, mark);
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
                    words_none(c, order, state->first, state->end, clean);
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
                    continue; /* Kept, in a segment no new cell touches: its edges stand. */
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
                    edges_changed(clean, cell->line);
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
    ++*visits;
    const size_t i = litryn_text_paragraph_holding(&snapshot->records, start, false);
    if (i == SIZE_MAX)
    {
        return SIZE_MAX;
    }
    const litryn_text_paragraph p = litryn_text_paragraph_get(&snapshot->records, i);
    return length <= p.logical_length - (start - p.logical_start) ? i : SIZE_MAX;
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
    litryn_text_cursor at = {0};
    while (low < high && blank_byte(litryn_text_byte_at(&snapshot->records, &at, low)))
    {
        ++low;
    }
    while (high > low && blank_byte(litryn_text_byte_at(&snapshot->records, &at, high - 1)))
    {
        --high;
    }
    if (low < high)
    {
        p->low = low < p->low ? low : p->low;
        p->high = high > p->high ? high : p->high;
    }
}

/* Paragraphs, or targets, by their numbers. */
typedef struct number_range
{
    size_t first, last;
} number_range;

/* A line of paragraph p is made: p joins the range before, where it is of it or follows it. */
static litryn_result paragraph_made(litryn_vector *ranges, size_t p)
{
    number_range *const last =
        ranges->length ? (number_range *)ranges->data + ranges->length - 1 : NULL;
    if (last && p >= last->first && p <= last->last + 1)
    {
        last->last = p > last->last ? p : last->last;
        return LITRYN_OK;
    }
    const number_range one = {p, p};
    return litryn_vector_append(ranges, &one, 1);
}

static int number_range_order(const void *x, const void *y)
{
    const number_range *const a = x;
    const number_range *const b = y;
    return a->first < b->first ? -1 : a->first > b->first;
}

/* Ranges of paragraphs as those of their targets, in order and apart: a note, an object or a span
 * parts a paragraph's text into several, and one that holds nothing to edit has none. */
static void paragraph_targets(const litryn_forward_targets *targets, litryn_vector *ranges)
{
    number_range *const r = ranges->data;
    if (!ranges->length)
    {
        return;
    }
    qsort(r, ranges->length, sizeof(*r), number_range_order);
    size_t kept = 0;
    for (size_t i = 0; i < ranges->length; ++i)
    {
        const size_t first = litryn_forward_chunk_first(targets, r[i].first);
        const size_t past = litryn_forward_chunk_first(targets, r[i].last + 1);
        if (first == past)
        {
            continue;
        }
        if (kept && first <= r[kept - 1].last + 1)
        {
            r[kept - 1].last = past - 1 > r[kept - 1].last ? past - 1 : r[kept - 1].last;
            continue;
        }
        r[kept++] = (number_range){first, past - 1};
    }
    ranges->length = kept;
}

/* Whether a segment holds a cell of a target in one of the ranges, which are in order. */
static bool segment_in(const litryn_native_edit_segment *g, const litryn_vector *ranges)
{
    const number_range *const r = ranges->data;
    const size_t low = g->target + g->extent.min_target;
    const size_t high = g->target + g->extent.max_target;
    size_t at = 0;
    size_t past = ranges->length;
    while (at < past)
    {
        const size_t mid = at + (past - at) / 2;
        if (r[mid].last < low)
        {
            at = mid + 1;
        }
        else
        {
            past = mid;
        }
    }
    for (; at < ranges->length && r[at].first <= high; ++at)
    {
        if (litryn_native_edit_segment_holds(g, r[at].first, r[at].last))
        {
            return true;
        }
    }
    return false;
}

/* Paragraph g's text cells (c[order[from, to)]) take their sentence and paragraph edges, its text
 * lying from text.low to text.high (annotate_units); edges holds at least g's length plus one. */
static litryn_result paragraph_units(const litryn_evaluated_snapshot *snapshot,
                                     const litryn_text_paragraph *g, paragraph_text text,
                                     litryn_native_edit_cell *c, const size_t *order, size_t from,
                                     size_t to, const bool *kept_lines, bool *clean,
                                     unsigned char *edges, size_t capacity, size_t visit_limit,
                                     size_t *work)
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
    litryn_text_cursor at_text = {0};
    const unsigned char *read =
        litryn_text_bytes_at(&snapshot->records, &at_text, g->logical_start, g->logical_length);
    if (!read)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = litryn_unicode_sentence_classify(read, g->logical_length, edges, capacity,
                                                       SIZE_MAX, visit_limit - *work, &measured);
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
            edges_changed(clean, k->line);
            k->units = units;
        }
    }
    return r == LITRYN_OK && *work > visit_limit ? LITRYN_ERROR_LIMIT : r;
}

/* annotate_units over every target and paragraph of the text. */
static litryn_result whole_units(litryn_allocator allocator,
                                 const litryn_evaluated_snapshot *snapshot,
                                 const litryn_forward_targets *targets, litryn_vector *cells,
                                 const bool *kept_lines, bool *clean, size_t storage_limit,
                                 size_t visit_limit, size_t *visits, size_t *read)
{
    const size_t count = litryn_forward_target_count(targets);
    const size_t paragraphs = snapshot->paragraph_count;
    litryn_forward_cursor hint = {0};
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
                edges_changed(clean, c[i].line);
                c[i].units = 0;
            }
        }
        litryn_text_cursor placed = {0};
        for (size_t p = 0; p < paragraphs; ++p)
        {
            ++work;
            if (first[p + 1])
            {
                const size_t length =
                    litryn_text_paragraph_at(&snapshot->records, &placed, p).logical_length;
                largest = length > largest ? length : largest;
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
    litryn_text_cursor placed = {0};
    for (size_t p = 0; r == LITRYN_OK && p < paragraphs; ++p)
    {
        const litryn_text_paragraph g = litryn_text_paragraph_at(&snapshot->records, &placed, p);
        r = paragraph_units(snapshot, &g, text[p], c, order, p ? first[p - 1] : 0, first[p],
                            kept_lines, clean, edges, largest + 1, visit_limit, &work);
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
                                  const bool *kept_lines, bool *clean, size_t storage_limit,
                                  size_t visit_limit, size_t *visits, size_t *read)
{
    const size_t count = litryn_forward_target_count(targets);
    const size_t n = cells->length;
    litryn_forward_cursor hint = {0};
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
                edges_changed(clean, c[i].line);
                c[i].units = 0;
            }
        }
        cell_keys_sort(keys, held);
        litryn_text_cursor placed = {0};
        for (size_t i = 0; i < held; ++i)
        {
            ++work;
            order[i] = keys[i].cell;
            const size_t length =
                litryn_text_paragraph_at(&snapshot->records, &placed, keys[i].key).logical_length;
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
        /* The paragraph's text: its text targets, each made and lying within it (paragraph_of). */
        const litryn_text_paragraph g_at = litryn_text_paragraph_get(&snapshot->records, p);
        const litryn_text_paragraph *g = &g_at;
        paragraph_text text = {SIZE_MAX, 0};
        const size_t past = litryn_forward_chunk_first(targets, p + 1);
        for (size_t k = litryn_forward_chunk_first(targets, p); k < past; ++k)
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
        r = work >= visit_limit ? LITRYN_ERROR_LIMIT
                                : paragraph_units(snapshot, g, text, c, order, i, to, kept_lines,
                                                  clean, edges, largest + 1, visit_limit, &work);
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
 * With kept cells (kept_lines), only the paragraphs holding a new cell, or whose ends now stand
 * elsewhere, are read again, their every cell taking its edges anew; the others' edges stand. A
 * paragraph whose text is not strict UTF-8 has its paragraph edges alone. Sparse
 * (sparse_edges), only the paragraphs holding a cell and their targets are read; *read counts the
 * targets read. */
static litryn_result annotate_units(litryn_allocator allocator,
                                    const litryn_evaluated_snapshot *snapshot,
                                    const litryn_forward_targets *targets, litryn_vector *cells,
                                    const bool *kept_lines, bool *clean, bool sparse,
                                    size_t storage_limit, size_t visit_limit, size_t *visits,
                                    size_t *read)
{
    *visits = 0;
    *read = 0;
    if (!cells->length || !snapshot->paragraph_count)
    {
        return LITRYN_OK;
    }
    return sparse ? sparse_units(allocator, snapshot, targets, cells, kept_lines, clean,
                                 storage_limit, visit_limit, visits, read)
                  : whole_units(allocator, snapshot, targets, cells, kept_lines, clean,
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
 * without reading its cells; its stop sources placed. */
typedef struct passed_page
{
    litryn_native_edit_segment placed;
    size_t from;           /* The last index's segment. */
    size_t decoded, count; /* Its cells read into the capture's (for word edges), or count 0. */
} passed_page;

/* Page p of run `run` passed through: each of the last capture's segments for it, moved and
 * appended to `passed`. */
static litryn_result pass_page(const litryn_text_display_view *d, const litryn_inspection_reuse *u,
                               const litryn_page_run *run, size_t p, size_t *visits, size_t limit,
                               litryn_native_source_builder *sources, litryn_allocator share,
                               litryn_vector *passed)
{
    litryn_text_display_view o;
    litryn_native_edit_view was_cells;
    TRY(litryn_text_display_get(u->previous_display, &o));
    TRY(litryn_native_edit_get(u->interaction->geometry, &was_cells));
    if (p >= o.page_count || u->interaction->stop_count != 2 * was_cells.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_glyph_geometry_page now_page = litryn_text_display_page_at(d, p);
    const litryn_glyph_geometry_page *now = &now_page;
    const litryn_glyph_geometry_page was_page = litryn_text_display_page_at(&o, p);
    const litryn_glyph_geometry_page *was = &was_page;
    size_t first = 0;
    size_t end = 0;
    TRY(litryn_native_edit_page_range(u->interaction->geometry, p, visits, limit, &first, &end));
    for (size_t k = first; k < end; ++k)
    {
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_segment_get(u->interaction->geometry, k, &g));
        /* Its lines and clusters must be this page's. */
        const litryn_native_edit_extent e = g.extent;
        const size_t line = g.line + e.min_line;
        const litryn_text_move *move = litryn_page_run_move(run, &o, p, line);
        if (!move || line < was->first_line || line - was->first_line >= now->line_count ||
            e.max_line - e.min_line >= now->line_count - (line - was->first_line) ||
            (e.has_clusters &&
             (g.cluster + e.first_cluster < was->first_cluster ||
              g.cluster + e.last_cluster - was->first_cluster >= now->cluster_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_native_edit_segment placed = g;
        placed.target = g.target + move->by[LITRYN_MOVE_TARGET];
        placed.line = g.line - was->first_line + now->first_line;
        placed.cluster = e.has_clusters ? g.cluster - was->first_cluster + now->first_cluster : 0;
        placed.start = g.start + move->by[LITRYN_MOVE_LOGICAL];
        placed.navigation_group = g.navigation_group + move->by[LITRYN_MOVE_GROUP];
        TRY(litryn_native_source_pass(sources, u->interaction, 2 * g.first_cell, 2 * g.count,
                                      move->by[LITRYN_MOVE_SOURCE], share));
        const passed_page pass = {.placed = placed, .from = k};
        TRY(litryn_vector_append(passed, &pass, 1));
    }
    return LITRYN_OK;
}

/* The `count` cells at `cells` as a chunk of this capture, one of `built`: its lines are new, or
 * keep the names of `kept` (of litryn_record_kept; NULL: none does). */
static litryn_result segment_build(litryn_record_store records,
                                   const litryn_native_edit_cell *cells,
                                   const litryn_native_edit_bend *bends, size_t count,
                                   const litryn_vector *kept, litryn_vector *built,
                                   litryn_native_edit_segment *out)
{
    TRY(litryn_native_edit_chunk_build(records.allocator, cells, bends, count, out));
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
    for (size_t l = g->extent.min_line; l <= g->extent.max_line; ++l)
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
    litryn_native_edit_line_measure line;
    for (size_t at = 0; litryn_native_edit_segment_line_measure(g, at, &line); at = line.end)
    {
        if (clean[g->line + g->cells[at].line])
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
 * its chunk. The index answers movement and points where the limits have them built. */
static litryn_result
assemble(litryn_allocator a, litryn_record_store records, const litryn_inspection_reuse *reuse,
         const litryn_native_edit_descriptors *flat, const litryn_native_edit_cell *cells,
         const litryn_native_edit_bend *bends, size_t flat_end, const litryn_vector *passed,
         const bool *clean, litryn_native_edit_limits limits, litryn_native_edit **out)
{
    litryn_vector segments = {0};
    litryn_vector from = {0};
    litryn_vector built = {0};
    litryn_vector sources = {0};
    litryn_vector kept = {0};
    litryn_result r = litryn_vector_init(&segments, a, sizeof(litryn_native_edit_segment),
                                         _Alignof(litryn_native_edit_segment));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&kept, a, sizeof(litryn_record_kept), _Alignof(litryn_record_kept));
    }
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
        else if (pages[k].count && cells && !segment_clean(clean, &pages[k].placed))
        {
            run = cells + pages[k].decoded;
            count = pages[k].count;
            r = clean_names(clean, &pages[k].placed, &kept);
            ++k;
        }
        else
        {
            g = pages[k].placed;
            source = pages[k].from;
            ++k;
        }
        if (r == LITRYN_OK && run)
        {
            r = segment_build(records, run, bends ? bends + (run - cells) : NULL, count, &kept,
                              &built, &g);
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
        d.bends = NULL;
        d.count = at;
        litryn_native_edit_limits bare = limits;
        bare.without_movement = bare.without_points = true;
        r = litryn_native_edit_assemble_pages(a, &d, segments.data, sources.data, from.data,
                                              segments.length, bare, out);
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
    litryn_vector_destroy(&sources);
    litryn_vector_destroy(&from);
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&segments);
    return r;
}

/* The lines taken out of a text that is another around them (litryn_page_moves.reread) take their
 * edges as those made here do, whose paragraphs `remade` tells: they are not kept. */
static litryn_result edges_reread(const litryn_vector *lines, litryn_vector *remade,
                                  bool *kept_lines)
{
    const litryn_reread *const r = lines->data;
    for (size_t i = 0; i < lines->length; ++i)
    {
        memset(kept_lines + r[i].first, 0, (r[i].end - r[i].first) * sizeof(bool));
        TRY(paragraph_made(remade, r[i].paragraph));
    }
    return LITRYN_OK;
}

/* The passed segments holding a target in one of the ranges are read, their cells after the new
 * ones: their word, sentence and paragraph edges may change with the lines made. */
static litryn_result read_passed(const litryn_forward_targets *targets, const litryn_vector *ranges,
                                 litryn_vector *passed, litryn_vector *cells, bool *clean)
{
    passed_page *const pages = passed->data;
    for (size_t k = 0; k < passed->length; ++k)
    {
        const litryn_native_edit_segment *const g = &pages[k].placed;
        if (!segment_in(g, ranges))
        {
            continue;
        }
        pages[k].decoded = cells->length;
        pages[k].count = g->count;
        TRY(litryn_vector_reserve(cells, cells->length + g->count));
        for (size_t l = g->extent.min_line; l <= g->extent.max_line; ++l)
        {
            clean[g->line + l] = true;
        }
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
            TRY(litryn_vector_append(cells, &c, 1));
        }
    }
    return LITRYN_OK;
}

static litryn_result pass_line(const litryn_text_display_view *d, const litryn_inspection_reuse *u,
                               size_t li, const litryn_line_move *m, size_t *visits, size_t limit,
                               litryn_vector *ranges, litryn_native_source_builder *src,
                               litryn_allocator share, bool *passed);

litryn_result litryn_native_edit_capture_create(
    litryn_allocator a, litryn_record_store records, const litryn_render_frame *frame,
    const litryn_native_inspection *inspection, const litryn_forward_targets *targets,
    const litryn_native_gap_placements *gaps, const litryn_authored_result *authored,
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
    size_t break_clusters = 0;
    size_t cell_bound = 0;
    TRY(litryn_native_edit_cell_bound(a, &d, &s, targets, gaps, reuse, limits, &cell_bound,
                                      &break_clusters));
    /* The cells made here are reserved at their bound (checked above), so no append below grows
     * them but for the word edges of passed ones (read_passed). The built lines' stop sources are
     * staged, then kept in chunks a line each. */
    litryn_native_edit_capture v = {.reserved_cells = cell_bound, .break_clusters = break_clusters};
    litryn_vector cells = {0};
    litryn_vector bends = {0};             /* bent_cell: the turned cells' bends, in cell order. */
    litryn_native_edit_bend *dense = NULL; /* Per cell once any is bent (desc.bends). */
    size_t dense_count = 0;
    litryn_native_source_builder src = {0};
    bool too_wide = false; /* A cell index past its 32-bit width (to32): refused below. */
    TRY(litryn_vector_init(&cells, a, sizeof(litryn_native_edit_cell),
                           _Alignof(litryn_native_edit_cell)));
    litryn_result r = litryn_native_source_init(&src, a, records.allocator);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bends, a, sizeof(bent_cell), _Alignof(bent_cell));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&cells, cell_bound);
    }
    /* A matched page's source chunks are referenced only when the records allocator made them:
     * it outlives every capture that may hold them (litryn_native_source_pass checks each chunk's).
     */
    const litryn_allocator share = records.allocator;
    /* The inline maths broken into pieces being gathered on a line: its line, target and left. */
    size_t piece_line = SIZE_MAX;
    size_t piece_target = SIZE_MAX;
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
    litryn_vector remade = {0}; /* number_range: the paragraphs whose lines are made here. */
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&passed, a, sizeof(passed_page), _Alignof(passed_page));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&remade, a, sizeof(number_range), _Alignof(number_range));
    }
    size_t gap_cursor = 0;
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
                                 .sources = &src.staged};
    /* The inspection holds the display's page box chunks: its boxes are the display's. */
    size_t source_page = SIZE_MAX;
    unsigned source_flow = 0;
    for (size_t line_id = 0; r == LITRYN_OK && line_id < d.exact_lines; ++line_id)
    {
        if (visits++ == limits.construction_visits)
        {
            r = LITRYN_ERROR_LIMIT;
            break;
        }
        const size_t on = litryn_text_display_reader_page(&d_read, line_id);
        if (!litryn_text_display_page_exact(&d, on))
        {
            /* A pending page between exact ones: no cells, regions or gaps. */
            r = litryn_native_edit_regions_after(&regions, on);
            const size_t end = litryn_text_display_page_at(&d, on).first_line +
                               litryn_text_display_page_at(&d, on).line_count;
            while (gaps && gap_cursor < gaps->placements.length &&
                   ((const litryn_native_gap_placement *)gaps->placements.data)[gap_cursor].line <
                       end)
            {
                ++gap_cursor;
            }
            line_id = end - 1;
            continue;
        }
        const size_t line_cells = cells.length;
        const litryn_glyph_geometry_line physical_value =
            litryn_text_display_read_line(&d_read, line_id);
        const litryn_glyph_geometry_line *physical = &physical_value;
        /* The stops of a page's lines of one flow are one segment, but for lines placed from the
         * last capture's. */
        if (physical->page != source_page || physical->flow != source_flow)
        {
            r = litryn_native_source_cut(&src);
            source_page = physical->page;
            source_flow = physical->flow;
            if (r != LITRYN_OK)
            {
                break;
            }
        }
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(&d, physical->page);
        const litryn_page_run *run = NULL;
        if (reuse && line_id == page.first_line)
        {
            run = litryn_page_moves_run(reuse->moves, &runs_at, physical->page);
            moved = run ? NULL : litryn_page_moves_lines(reuse->moves, &alone_at, physical->page);
        }
        if (run)
        {
            r = pass_page(&d, reuse, run, physical->page, &visits, limits.construction_visits, &src,
                          share, &passed);
            if (r == LITRYN_OK)
            {
                r = litryn_native_edit_regions_after(&regions, physical->page);
            }
            const size_t end = line_id + page.line_count;
            memset((bool *)kept_lines.data + line_id, 1, page.line_count * sizeof(bool));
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
        const litryn_line_move *m = moved ? &moved[line_id - page.first_line] : NULL;
        if (m && m->from != SIZE_MAX)
        {
            bool moved_line = false;
            r = pass_line(&d, reuse, line_id, m, &visits, limits.construction_visits, &passed, &src,
                          share, &moved_line);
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
        r = physical->paragraph < s.paragraph_count ? paragraph_made(&remade, physical->paragraph)
                                                    : LITRYN_ERROR_INVALID_ARGUMENT;
        if (r != LITRYN_OK)
        {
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
                           &too_wide, &cells, &bends, &src.staged);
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
                                 &cache, &cells, &src.staged);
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
            const size_t own_source = src.staged.length;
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
    if (r == LITRYN_OK && reuse && passed.length)
    {
        r = edges_reread(&reuse->moves->reread, &remade, kept_lines.data);
        paragraph_targets(targets, &remade);
        r = r == LITRYN_OK ? read_passed(targets, &remade, &passed, &cells, clean) : r;
        v.read_cells = cells.length - flat_end;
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
            const bool *kept = reuse ? kept_lines.data : NULL;
            /* With reuse, the targets the cells hold alone; from nothing, every one. */
            const bool sparse = reuse && sparse_edges(&s, targets, cells.length);
            size_t read = 0;
            r = annotate_words(a, &s, targets, &cells, kept, clean, sparse,
                               limits.storage_bytes - retained, limits.construction_visits - visits,
                               &word, &read);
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
                        : annotate_units(a, &s, targets, &cells, kept, clean, sparse,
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
                                                   .rows = in.rows};
            /* Without a records allocator its chunks are its own. */
            const litryn_record_store chunks = {
                litryn_allocator_is_valid(records.allocator) ? records.allocator : a, records.ids};
            r = r != LITRYN_OK ? r
                               : assemble(a, chunks, reuse, &desc, cells.data, dense, flat_end,
                                          &passed, clean, limits, &v.geometry);
            if (r == LITRYN_OK)
            {
                r = litryn_native_source_finish(&src, &v);
            }
            if (r == LITRYN_OK && v.stop_count != 2 * cells_in(v.geometry))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT; /* Two stops for every cell, in its order. */
            }
            if (r == LITRYN_OK)
            {
                v.visits = visits + litryn_native_edit_construction(v.geometry);
                v.storage_bytes += litryn_native_edit_storage(v.geometry);
            }
        }
    }
    litryn_native_source_destroy(&src);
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
    litryn_vector_destroy(&remade);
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
 * positions) and the proof's (target, group). They stand as the range of the last index's segment
 * holding them, joined to the range before when it continues it, unread but for their kinds. Its
 * stops' sources move with it; a line it gave no cells passes with none. *passed false: nothing
 * added, the line is built. */
static litryn_result pass_line(const litryn_text_display_view *d, const litryn_inspection_reuse *u,
                               size_t li, const litryn_line_move *m, size_t *visits, size_t limit,
                               litryn_vector *ranges, litryn_native_source_builder *src,
                               litryn_allocator share, bool *passed)
{
    *passed = false;
    litryn_text_display_view o;
    TRY(litryn_text_display_get(u->previous_display, &o));
    if (m->from >= o.exact_lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t ml = m->from;
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line *line = &line_value;
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(&o, ml);
    /* Line ml's cells in the last index: a run of its page's segment, in line order. */
    size_t first = 0;
    size_t end = 0;
    TRY(litryn_native_edit_page_range(u->interaction->geometry, was.page, visits, limit, &first,
                                      &end));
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
    const unsigned passable =
        1u << LITRYN_NATIVE_EDIT_TEXT_CLUSTER | 1u << LITRYN_NATIVE_EDIT_SOURCE_BREAK;
    bool usable = li < UINT32_MAX && line->page < UINT32_MAX && (!ran || !(kinds & ~passable));
    for (size_t i = 0; !ran && i < count && usable; ++i)
    {
        const unsigned char kind = g.cells[at + i].kind;
        usable = kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER || kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK;
    }
    if (!usable)
    {
        return LITRYN_OK;
    }
    /* Unsigned wraparound is defined; each number a cell holds lands on its new one. */
    litryn_native_edit_segment moved = litryn_native_edit_segment_range(&g, at, at + count);
    moved.page = line->page;
    moved.target = g.target + m->move.by[LITRYN_MOVE_TARGET];
    moved.line = g.line + (li - ml);
    moved.cluster = g.cluster - was.first_cluster + line->first_cluster;
    moved.start = g.start + m->move.by[LITRYN_MOVE_LOGICAL];
    moved.navigation_group = g.navigation_group + m->move.by[LITRYN_MOVE_GROUP];
    moved.x = g.x + m->inline_by;
    moved.y = g.y + m->block_by;
    TRY(litryn_native_source_pass(src, u->interaction, 2 * (g.first_cell + at), 2 * count,
                                  m->move.by[LITRYN_MOVE_SOURCE], share));
    passed_page *last = ranges->length ? (passed_page *)ranges->data + ranges->length - 1 : NULL;
    if (!last || last->from != from || !litryn_native_edit_segment_join(&last->placed, &moved))
    {
        const passed_page pass = {.placed = moved, .from = from};
        TRY(litryn_vector_append(ranges, &pass, 1));
    }
    *passed = true;
    return LITRYN_OK;
}
