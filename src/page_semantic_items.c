#include "page_semantic_items.h"
#include <string.h>

static bool starts_past(const litryn_text_itemization_view *v, litryn_page_item_walk *w, size_t i,
                        size_t at)
{
    return litryn_text_item_reaches(litryn_text_place_of_item(&w->at, v->chunks, i), i,
                                    LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST, at);
}

void litryn_page_items_range(const litryn_evaluated_snapshot *s, litryn_page_item_walk *w,
                             size_t low, size_t high, size_t *first, size_t *end)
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
        if (starts_past(v, w, hi, high))
        {
            break;
        }
        below = hi + 1;
        hi = step < v->item_count - hi ? hi + step : v->item_count;
    }
    while (below < hi)
    {
        const size_t mid = below + (hi - below) / 2;
        if (starts_past(v, w, mid, high))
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

unsigned litryn_page_item_ends(const litryn_forward_target *t, size_t start, size_t length)
{
    return (start == t->logical_start ? 1u : 0u) |
           (start + length == t->logical_start + t->logical_length ? 2u : 0u);
}

static bool moved(size_t now, size_t was, litryn_page_item_deltas *d, size_t kind)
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
static bool origin_moved(const litryn_text_supplier *u, size_t now, size_t was,
                         litryn_page_item_deltas *d)
{
    return u->owner.domain == LITRYN_FLOW_AUTHORED || u->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA
               ? moved(now, was, d, 3)
               : now == was;
}

/* Independent cursors per side. A mapping can name a target
 * in another chunk, so finding it must not displace the mapping cursor. */
typedef struct item_reader
{
    const litryn_evaluated_snapshot *view;
    const litryn_forward_targets *targets;
    size_t mapping, target;
    litryn_content_cursor occurrence;
} item_reader;

/* A mapping's text, in its snapshot's bytes. */
typedef struct mapped_text
{
    size_t start, length;
} mapped_text;

/* The target fields read by sem_target, of the targets two mappings of texts `now` and `was` name.
 * Objects carry a whole source origin in the mapping. Marker cells, which have no mapping (NULL),
 * additionally use the gap position. */
static bool target_moved(item_reader *current, item_reader *last, size_t g, size_t h,
                         const mapped_text *now, const mapped_text *was, litryn_page_item_deltas *d)
{
    const bool marker = !now;
    const litryn_forward_targets *t = current->targets;
    const litryn_forward_targets *pt = last->targets;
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
    const litryn_forward_target x = litryn_forward_target_at(t, &current->target, g);
    const litryn_forward_target y = litryn_forward_target_at(pt, &last->target, h);
    if (x.kind != y.kind ||
        !moved(litryn_forward_target_group(t, &current->target, g),
               litryn_forward_target_group(pt, &last->target, h), d, 2) ||
        (!marker && litryn_page_item_ends(&x, now->start, now->length) !=
                        litryn_page_item_ends(&y, was->start, was->length)))
    {
        return false;
    }
    if (marker &&
        (!moved(x.gap_position, y.gap_position, d, 3) ||
         x.marker_origin.length != y.marker_origin.length ||
         (x.marker_origin.length && !moved(x.marker_origin.start, y.marker_origin.start, d, 3))))
    {
        return false;
    }
    if (!marker && x.kind == LITRYN_FORWARD_TARGET_OBJECT &&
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

static bool same_target(item_reader *current, item_reader *last, size_t i, size_t j,
                        mapped_text now, mapped_text was, litryn_page_item_deltas *d)
{
    const size_t g = litryn_forward_mapping_target(current->targets, &current->mapping, i);
    const size_t h = litryn_forward_mapping_target(last->targets, &last->mapping, j);
    return target_moved(current, last, g, h, &now, &was, d);
}

/* An occurrence's placement, and its declaration as sem_forward tells it. */
static litryn_content_placement placement(item_reader *r, size_t occurrence)
{
    const litryn_evaluated_snapshot *v = r->view;
    litryn_content_placement p = litryn_evaluated_placement_at(v, &r->occurrence, occurrence);
    p.forward =
        p.forward >= v->forward_count
            ? 0u
            : litryn_content_forward_at(v->records.chunks, &r->occurrence, p.forward).repeated + 1u;
    return p;
}

static bool occurrence_moved(item_reader *current, item_reader *last, size_t i, size_t j,
                             litryn_page_item_deltas *d)
{
    if (i >= current->view->occurrence_count || j >= last->view->occurrence_count)
    {
        return false;
    }
    const litryn_content_placement u = placement(current, i);
    const litryn_content_placement v = placement(last, j);
    return u.forward == v.forward && moved(u.component, v.component, d, 0);
}

static bool same_supplier(item_reader *current, item_reader *last, const litryn_text_supplier *u,
                          const litryn_text_supplier *v, litryn_page_item_deltas *d)
{
    return u->owner.domain == v->owner.domain &&
           occurrence_moved(current, last, u->owner.occurrence, v->owner.occurrence, d);
}

bool litryn_page_markers_equal(const litryn_evaluated_snapshot *s, const litryn_forward_targets *t,
                               size_t first, const litryn_evaluated_snapshot *ps,
                               const litryn_forward_targets *pt, size_t former, size_t count,
                               litryn_page_item_deltas *d, size_t *compared)
{
    if (first > s->paragraph_count || count > s->paragraph_count - first ||
        former > ps->paragraph_count || count > ps->paragraph_count - former)
    {
        return false;
    }
    item_reader current = {.view = s, .targets = t};
    item_reader previous = {.view = ps, .targets = pt};
    for (size_t offset = 0; offset < count;)
    {
        const size_t i = litryn_evaluated_next_marker(t->view, first + offset, first + count);
        const size_t j = litryn_evaluated_next_marker(pt->view, former + offset, former + count);
        if (i == SIZE_MAX || j == SIZE_MAX || i - first != j - former)
        {
            return false;
        }
        if (i == first + count)
        {
            break;
        }
        ++*compared;
        const litryn_text_paragraph x_at = litryn_text_paragraph_get(&s->records, i);
        const litryn_text_paragraph *x = &x_at;
        const litryn_text_paragraph y_at = litryn_text_paragraph_get(&ps->records, j);
        const litryn_text_paragraph *y = &y_at;
        if (x->record->kind != y->record->kind || x->record->transient != y->record->transient ||
            !occurrence_moved(&current, &previous, x->identity.occurrence, y->identity.occurrence,
                              d) ||
            !target_moved(&current, &previous, litryn_forward_paragraph_target(t, i),
                          litryn_forward_paragraph_target(pt, j), NULL, NULL, d))
        {
            return false;
        }
        offset = i - first + 1;
    }
    return true;
}

/* Whether item i, in place a of its itemization, and the previous item j, in place b of a chunk
 * other than a's, hold equal records moved: kind, suppression, length and place from the line's
 * start (from, pfrom); each mapping's every field, its place from the line's start and its source
 * origin moved by one delta (source); its supplier alike, the same Text (locator); its generated
 * bytes; its target alike. What one held chunk shows by being the same, this shows record by record
 * (an edit in the paragraph's own Text makes it a new chunk). */
static bool same_item_records(item_reader *current, const litryn_text_place *a, size_t i,
                              size_t from, item_reader *last, const litryn_text_place *b, size_t j,
                              size_t pfrom, litryn_page_item_deltas *d)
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
        const litryn_text_supplier us = litryn_text_place_supplier(a, x->supplier);
        const litryn_text_supplier vs = litryn_text_place_supplier(b, y->supplier);
        if (!same_supplier(current, last, &us, &vs, d) ||
            !origin_moved(&us, us.origin_base + x->origin_start, vs.origin_base + y->origin_start,
                          d) ||
            !same_target(current, last, a->mapping + u->first_mapping + m,
                         b->mapping + v->first_mapping + m,
                         (mapped_text){a->logical + x->logical_start, x->logical_length},
                         (mapped_text){b->logical + y->logical_start, y->logical_length}, d))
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
 * group and authority's kind) moved by one delta per kind. The fragment kinds follow from
 * the chunk: its Texts are the same nodes. An item in another chunk than the previous one's, or
 * in the same chunk whose suppliers moved apart (a paragraph around a note's body that changed),
 * is compared record by record (same_item_records), its own suppliers alone. */
bool litryn_page_items_equal(const litryn_evaluated_snapshot *s, const litryn_forward_targets *t,
                             size_t lo, size_t hi, size_t from, const litryn_evaluated_snapshot *ps,
                             const litryn_forward_targets *pt, size_t plo, size_t phi, size_t pfrom,
                             litryn_page_item_deltas *d)
{
    if (hi - lo != phi - plo)
    {
        return false;
    }
    const litryn_text_itemization_view *x = &s->records;
    const litryn_text_itemization_view *y = &ps->records;
    item_reader current = {.view = s, .targets = t};
    item_reader previous = {.view = ps, .targets = pt};
    litryn_text_cursor own[2] = {0};
    litryn_text_cursor *cx = litryn_text_view_cursor(x, &own[0]);
    litryn_text_cursor *cy = litryn_text_view_cursor(y, &own[1]);
    for (size_t i = lo, j = plo; i < hi;)
    {
        const litryn_text_place *a = litryn_text_place_of_item(cx, x->chunks, i);
        const litryn_text_place *b = litryn_text_place_of_item(cy, y->chunks, j);
        const litryn_text_chunk *k = a->chunk;
        if (k != b->chunk)
        {
            if (!same_item_records(&current, a, i, from, &previous, b, j, pfrom, d))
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
        const litryn_page_item_deltas before = *d;
        bool together = true;
        for (size_t q = 0; together && q < k->supplier_count; ++q)
        {
            const litryn_text_supplier u = litryn_text_place_supplier(a, q);
            const litryn_text_supplier v = litryn_text_place_supplier(b, q);
            together = same_supplier(&current, &previous, &u, &v, d) &&
                       origin_moved(&u, u.origin_base, v.origin_base, d);
        }
        /* One record of targets both hold moved whole: its ids, group and objects' origins by one
         * difference each. */
        litryn_forward_shared shared;
        if (together && litryn_forward_chunk_shared(t, a->index, pt, b->index, &shared))
        {
            together = (!shared.targets || moved(shared.target, shared.was_target, d, 1)) &&
                       moved(shared.group, shared.was_group, d, 2) &&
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
                if (!same_item_records(&current, a, i, from, &previous, b, j, pfrom, d))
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
                const litryn_text_mapping_record read = litryn_text_chunk_mapping(k, m);
                if (!same_target(
                        &current, &previous, a->mapping + m, b->mapping + m,
                        (mapped_text){a->logical + read.logical_start, read.logical_length},
                        (mapped_text){b->logical + read.logical_start, read.logical_length}, d))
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
