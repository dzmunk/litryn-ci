#include "page_semantic_items.h"
#include <string.h>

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
        if (litryn_text_item_reaches(v, &w->at, hi, LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST, high))
        {
            break;
        }
        below = hi + 1;
        hi = step < v->item_count - hi ? hi + step : v->item_count;
    }
    while (below < hi)
    {
        const size_t mid = below + (hi - below) / 2;
        if (litryn_text_item_reaches(v, &w->at, mid, LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST, high))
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

/* Two independent cursors per side. A mapping can name a target
 * in another chunk, so finding it must not displace the mapping cursor. */
typedef struct item_reader
{
    const litryn_forward_targets *targets;
    size_t mapping, target;
} item_reader;

/* Whether mapping target g and the previous one, h, are alike: moved by one delta (edit target),
 * of one kind, their authorities moved by one delta (authority) and of one kind. An inline
 * object's stops are its construct's two ends, so its whole origin moves by the line's source
 * delta with its length kept: a footnote whose body changed shows the same marker, its end moved.
 */
static bool same_target(item_reader *current, item_reader *last, size_t i, size_t j,
                        litryn_page_item_deltas *d)
{
    const litryn_forward_targets *t = current->targets;
    const litryn_forward_targets *pt = last->targets;
    const size_t g = litryn_forward_mapping_target(t, &current->mapping, i);
    const size_t h = litryn_forward_mapping_target(pt, &last->mapping, j);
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
                          litryn_page_item_deltas *d)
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
static bool same_item_records(const litryn_evaluated_snapshot *s, item_reader *current,
                              const litryn_text_chunk_place *a, size_t i, size_t from,
                              const litryn_evaluated_snapshot *ps, item_reader *last,
                              const litryn_text_chunk_place *b, size_t j, size_t pfrom,
                              litryn_page_item_deltas *d)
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
            !same_target(current, last, a->mapping + u->first_mapping + m,
                         b->mapping + v->first_mapping + m, d))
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
    item_reader current = {.targets = t};
    item_reader previous = {.targets = pt};
    size_t cx = 0;
    size_t cy = 0;
    for (size_t i = lo, j = plo; i < hi;)
    {
        const litryn_text_chunk_place *a = &x->chunks[litryn_text_chunk_of_item(x, &cx, i)];
        const litryn_text_chunk_place *b = &y->chunks[litryn_text_chunk_of_item(y, &cy, j)];
        const litryn_text_chunk *k = a->chunk;
        if (k != b->chunk)
        {
            if (!same_item_records(s, &current, a, i, from, ps, &previous, b, j, pfrom, d))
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
                if (!same_item_records(s, &current, a, i, from, ps, &previous, b, j, pfrom, d))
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
                if (!same_target(&current, &previous, a->mapping + m, b->mapping + m, d))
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
