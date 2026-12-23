/* Compare the context units written from evaluated snapshots. */
#include "evaluated_html.h"
#include "snapshot_chunks.h"
#include <stdint.h>
#include <string.h>

/* Whether a context of x with values `a` writes what one of y with values `b` does: every value
 * contexts_data writes. */
static bool context_values_equal(const litryn_evaluated_snapshot *x,
                                 const litryn_typography_values *a,
                                 const litryn_evaluated_snapshot *y,
                                 const litryn_typography_values *b)
{
    const litryn_quantity_rational p = a->font_size.absolute;
    const litryn_quantity_rational q = b->font_size.absolute;
    return p.numerator == q.numerator && p.denominator == q.denominator &&
           p.negative == q.negative && a->font_size.em.numerator == b->font_size.em.numerator &&
           a->font_family.length == b->font_family.length &&
           a->language.length == b->language.length &&
           (a->weight == LITRYN_TYPOGRAPHY_BOLD) == (b->weight == LITRYN_TYPOGRAPHY_BOLD) &&
           (a->style == LITRYN_TYPOGRAPHY_ITALIC) == (b->style == LITRYN_TYPOGRAPHY_ITALIC) &&
           ((a->decoration ^ b->decoration) & LITRYN_TYPOGRAPHY_STRIKE) == 0 &&
           !memcmp(litryn_evaluated_text(x, a->font_family),
                   litryn_evaluated_text(y, b->font_family), a->font_family.length) &&
           !memcmp(litryn_evaluated_text(x, a->language), litryn_evaluated_text(y, b->language),
                   a->language.length);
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

/* A story's contexts as they are read in order. */
typedef struct context_side
{
    const litryn_evaluated_snapshot *v;
    litryn_typography_cursor at;
} context_side;

static const litryn_typography_context *context_at(context_side *x, size_t i)
{
    return litryn_typography_context_in(x->v->contexts, &x->at, i);
}

/* Whether context i of x and context j of y write the same suppliers in units from x_first and
 * y_first: each basis inside its unit at the same place there, any other the same index. */
static bool context_suppliers_written_equal(context_side *x, size_t i, size_t x_first,
                                            context_side *y, size_t j, size_t y_first)
{
    const litryn_typography_provenance *s = context_at(x, i)->properties;
    const litryn_typography_provenance *u = context_at(y, j)->properties;
    size_t of_x[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    size_t of_y[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    litryn_typography_bases(x->v->contexts, &x->at, i, of_x);
    litryn_typography_bases(y->v->contexts, &y->at, j, of_y);
    for (size_t k = 0; k < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++k)
    {
        const size_t from = of_x[k];
        const size_t to = of_y[k];
        const bool in_x = from != SIZE_MAX && from >= x_first;
        const bool in_y = to != SIZE_MAX && to >= y_first;
        if (s[k].owner.domain != u[k].owner.domain || s[k].rank != u[k].rank ||
            s[k].contribution != u[k].contribution || in_x != in_y ||
            (in_x ? from - x_first != to - y_first : from != to))
        {
            return false;
        }
    }
    return true;
}

/* Whether every property's basis found from context a of x is the one found from b of y. */
static bool context_bases_equal(context_side *x, size_t a, context_side *y, size_t b)
{
    size_t of_x[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    size_t of_y[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    litryn_typography_bases(x->v->contexts, &x->at, a, of_x);
    litryn_typography_bases(y->v->contexts, &y->at, b, of_y);
    return !memcmp(of_x, of_y, sizeof(of_x));
}

/* Whether the contexts [x_first, + count) of x write in their unit the bytes [y_first, + count)
 * of y write in theirs (context_data): the same values and suppliers, a basis inside the unit at
 * the same place in it, any other the same index. A context whose properties record equals the
 * other's writes the same suppliers without walking them when its parent is the other's: inside
 * the unit at the same place, whose bases were compared before it (a parent stands before its
 * child), or outside at the same index, with the same bases found from there, compared once for
 * the parents of a run of contexts. Contexts both hold by reference (litryn_typography_shared)
 * write the same unread, where what encloses the text lies before both units: a story's second unit
 * may begin among it and name it by its place in the unit. */
static bool context_unit_equal(context_side *x, size_t x_first, context_side *y, size_t y_first,
                               size_t count)
{
    size_t outside = SIZE_MAX; /* The last outside parent compared, and whether it was equal. */
    bool outside_equal = false;
    for (size_t t = 0; t < count; ++t)
    {
        const size_t i = x_first + t;
        const size_t j = y_first + t;
        const size_t shared =
            litryn_typography_shared(x->v->contexts, &x->at, i, y->v->contexts, &y->at, j);
        const size_t enclosing = x->at.enclosing;
        if (shared &&
            (i == j || (x->at.first >= x_first && x_first >= enclosing && y_first >= enclosing)))
        {
            /* What they name lies in the unit, or encloses the text and lies before both. */
            t += (shared < count - t ? shared : count - t) - 1;
            continue;
        }
        const litryn_typography_context *a = context_at(x, i);
        const litryn_typography_context *b = context_at(y, j);
        if (!context_values_equal(x->v, a->values, y->v, b->values))
        {
            return false;
        }
        const size_t a_parent = litryn_typography_parent(a, i);
        const size_t b_parent = litryn_typography_parent(b, j);
        const bool record =
            a->properties == b->properties || same_properties(a->properties, b->properties);
        if (record && a_parent < i && b_parent < j)
        {
            const bool in_x = a_parent >= x_first;
            if (in_x && b_parent >= y_first && a_parent - x_first == b_parent - y_first)
            {
                continue;
            }
            if (!in_x && a_parent == b_parent && b_parent < y_first)
            {
                if (outside != a_parent)
                {
                    outside = a_parent;
                    outside_equal = context_bases_equal(x, a_parent, y, b_parent);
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
    context_side was_side = {.v = &x};
    context_side now_side = {.v = &y};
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
                context_unit_equal(&was_side, was, &now_side, first, end - first))
            {
                match[k] = u;
            }
        }
    }
    return LITRYN_OK;
}
