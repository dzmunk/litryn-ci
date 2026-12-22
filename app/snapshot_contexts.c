/* Compare the context units written from evaluated snapshots. */
#include "evaluated_html.h"
#include "snapshot_chunks.h"
#include <stdint.h>
#include <string.h>

/* Whether context i of x writes what context j of y does: every value contexts_data writes. */
static bool context_values_equal(const litryn_evaluated_snapshot *x, size_t i,
                                 const litryn_evaluated_snapshot *y, size_t j)
{
    const litryn_typography_values *a = x->contexts[i].values;
    const litryn_typography_values *b = y->contexts[j].values;
    const litryn_quantity_rational p = a->font_size.absolute;
    const litryn_quantity_rational q = b->font_size.absolute;
    return p.numerator == q.numerator && p.denominator == q.denominator &&
           p.negative == q.negative && a->font_size.em.numerator == b->font_size.em.numerator &&
           a->font_family.length == b->font_family.length &&
           a->language.length == b->language.length &&
           (a->weight == LITRYN_TYPOGRAPHY_BOLD) == (b->weight == LITRYN_TYPOGRAPHY_BOLD) &&
           (a->style == LITRYN_TYPOGRAPHY_ITALIC) == (b->style == LITRYN_TYPOGRAPHY_ITALIC) &&
           ((a->decoration ^ b->decoration) & LITRYN_TYPOGRAPHY_STRIKE) == 0 &&
           (!a->font_family.length ||
            !memcmp(x->context_text + a->font_family.offset,
                    y->context_text + b->font_family.offset, a->font_family.length)) &&
           (!a->language.length ||
            !memcmp(x->context_text + a->language.offset, y->context_text + b->language.offset,
                    a->language.length));
}

/* Whether two contexts' properties have the same provenance, field by field: a provenance's
 * padding is never written, so its bytes may differ where every field is equal. */
static bool same_provenance(const litryn_typography_provenance *a,
                            const litryn_typography_provenance *b)
{
    return litryn_flow_owner_same(a->owner, b->owner) && a->property_index == b->property_index &&
           a->route == b->route && a->rank == b->rank && a->contribution == b->contribution &&
           a->parent_basis == b->parent_basis && a->baseline_origin == b->baseline_origin &&
           litryn_authored_handle_equal(a->supplier, b->supplier) &&
           litryn_authored_handle_equal(a->value, b->value) &&
           litryn_authored_handle_equal(a->configuration, b->configuration) &&
           litryn_authored_handle_equal(a->style_binding, b->style_binding) &&
           litryn_authored_handle_equal(a->style_value, b->style_value) &&
           a->has_origin == b->has_origin && litryn_authored_origin_same(a->origin, b->origin);
}

static bool same_properties(const litryn_typography_provenance *a,
                            const litryn_typography_provenance *b)
{
    bool same = true;
    for (size_t k = 0; same && k < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++k)
    {
        same = same_provenance(&a[k], &b[k]);
    }
    return same;
}

/* Whether context i of x and context j of y write the same suppliers in units from x_first and
 * y_first: each basis inside its unit at the same place there, any other the same index. */
static bool context_suppliers_written_equal(const litryn_evaluated_snapshot *x, size_t i,
                                            size_t x_first, const litryn_evaluated_snapshot *y,
                                            size_t j, size_t y_first)
{
    for (size_t k = 0; k < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++k)
    {
        const litryn_typography_provenance *s = &x->contexts[i].properties[k];
        const litryn_typography_provenance *u = &y->contexts[j].properties[k];
        const size_t from = litryn_typography_basis(x->contexts, x->context_count, i,
                                                    (litryn_typography_property)k);
        const size_t to = litryn_typography_basis(y->contexts, y->context_count, j,
                                                  (litryn_typography_property)k);
        const bool in_x = from != SIZE_MAX && from >= x_first;
        const bool in_y = to != SIZE_MAX && to >= y_first;
        if (s->owner.domain != u->owner.domain || s->rank != u->rank ||
            s->contribution != u->contribution || in_x != in_y ||
            (in_x ? from - x_first != to - y_first : from != to))
        {
            return false;
        }
    }
    return true;
}

/* Whether every property's basis found from context a of x is the one found from b of y. */
static bool context_bases_equal(const litryn_evaluated_snapshot *x, size_t a,
                                const litryn_evaluated_snapshot *y, size_t b)
{
    for (size_t k = 0; k < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++k)
    {
        if (litryn_typography_basis(x->contexts, x->context_count, a,
                                    (litryn_typography_property)k) !=
            litryn_typography_basis(y->contexts, y->context_count, b,
                                    (litryn_typography_property)k))
        {
            return false;
        }
    }
    return true;
}

/* Whether the contexts [x_first, + count) of x write in their unit the bytes [y_first, + count)
 * of y write in theirs (context_data): the same values and suppliers, a basis inside the unit at
 * the same place in it, any other the same index. A context whose properties record equals the
 * other's writes the same suppliers without walking them when its parent is the other's: inside
 * the unit at the same place, whose bases were compared before it (a parent stands before its
 * child), or outside at the same index, with the same bases found from there, compared once for
 * the parents of a run of contexts. */
static bool context_unit_equal(const litryn_evaluated_snapshot *x, size_t x_first,
                               const litryn_evaluated_snapshot *y, size_t y_first, size_t count)
{
    size_t outside = SIZE_MAX; /* The last outside parent compared, and whether it was equal. */
    bool outside_equal = false;
    for (size_t t = 0; t < count; ++t)
    {
        const size_t i = x_first + t;
        const size_t j = y_first + t;
        if (!context_values_equal(x, i, y, j))
        {
            return false;
        }
        const litryn_typography_context *a = &x->contexts[i];
        const litryn_typography_context *b = &y->contexts[j];
        const bool record =
            a->properties == b->properties || same_properties(a->properties, b->properties);
        if (record && a->parent < i && b->parent < j)
        {
            const bool in_x = a->parent >= x_first;
            if (in_x && b->parent >= y_first && a->parent - x_first == b->parent - y_first)
            {
                continue;
            }
            if (!in_x && a->parent == b->parent && b->parent < y_first)
            {
                if (outside != a->parent)
                {
                    outside = a->parent;
                    outside_equal = context_bases_equal(x, a->parent, y, b->parent);
                }
                if (outside_equal)
                {
                    continue;
                }
            }
        }
        if (!context_suppliers_written_equal(x, i, x_first, y, j, y_first))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_snapshot_context_firsts(const litryn_evaluated_view *view,
                                             litryn_vector *firsts)
{
    litryn_evaluated_snapshot v;
    if (!view || !firsts || litryn_evaluated_get(view, &v) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_snapshot_context_starts(&v, NULL, firsts);
}

litryn_result litryn_snapshot_context_units_match(const litryn_evaluated_view *last,
                                                  const size_t *last_firsts, size_t last_count,
                                                  const litryn_evaluated_view *now,
                                                  const size_t *now_firsts, size_t now_count,
                                                  size_t *match)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || (now_count && (!now_firsts || !match)) || (last_count && !last_firsts) ||
        litryn_evaluated_get(last, &x) != LITRYN_OK || litryn_evaluated_get(now, &y) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; k < now_count; ++k)
    {
        match[k] = SIZE_MAX;
        const size_t first = now_firsts[k];
        const size_t end = k + 1 < now_count ? now_firsts[k + 1] : y.context_count;
        if (first > end || end > y.context_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The same unit, then the one as far from the end. */
        const size_t tries[2] = {k, now_count - k <= last_count ? last_count - (now_count - k)
                                                                : SIZE_MAX};
        for (size_t c = 0; c < 2 && match[k] == SIZE_MAX; ++c)
        {
            const size_t u = tries[c];
            if (u >= last_count || (c && u == k))
            {
                continue;
            }
            const size_t was = last_firsts[u];
            const size_t was_end = u + 1 < last_count ? last_firsts[u + 1] : x.context_count;
            if (was <= was_end && was_end <= x.context_count && was_end - was == end - first &&
                context_unit_equal(&x, was, &y, first, end - first))
            {
                match[k] = u;
            }
        }
    }
    return LITRYN_OK;
}
