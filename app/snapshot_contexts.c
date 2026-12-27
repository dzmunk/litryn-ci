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

/* Two units of contexts being compared, each from its first, and what was found on the way there
 * from the first units compared. */
typedef struct unit_pair
{
    context_side x, y;
    size_t x_first, y_first;
    /* The contexts passed, up to these; and what an outer number (zero: none) names there. */
    size_t x_at, y_at;
    litryn_typography_number open;
    size_t x_open, y_open;
    /* What stands open at this level or deeper was made in both units, at the same place in each.
     */
    size_t inside;
    /* The last parent before both units compared, and whether its bases were equal. */
    size_t outside;
    bool outside_equal;
} unit_pair;

/* Whether context `a` of x and `b` of y, parents of ones being compared, are the same in what those
 * write: inside the units at the same place, whose bases were compared before (a parent stands
 * before its child), or before them at the same index, with the same bases found from there. */
static bool same_parent(unit_pair *u, size_t a, size_t b)
{
    if (a >= u->x_first)
    {
        return b >= u->y_first && a - u->x_first == b - u->y_first;
    }
    if (a != b || b >= u->y_first)
    {
        return false;
    }
    if (u->outside != a)
    {
        u->outside = a;
        u->outside_equal = context_bases_equal(&u->x, a, &u->y, b);
    }
    return u->outside_equal;
}

/* Whether what `parent` names is the same round the contexts of both next: what was made in the
 * units is, unread, and what was open before them is found once while it stands open. */
static bool same_open(unit_pair *u, litryn_typography_number parent)
{
    if (!parent.held || litryn_typography_number_level(parent) >= u->inside)
    {
        return true;
    }
    if (parent.held != u->open.held)
    {
        u->open = parent;
        u->x_open = litryn_typography_outer(u->x.v->contexts, parent, u->x_at);
        u->y_open = litryn_typography_outer(u->y.v->contexts, parent, u->y_at);
    }
    return same_parent(u, u->x_open, u->y_open);
}

/* `count` contexts of both were passed, the least of their levels `level`. Of ones not `whole`, a
 * run's from its first on, it is not known where what they leave open was made. */
static void passed(unit_pair *u, size_t count, bool whole, size_t level)
{
    u->x_at += count;
    u->y_at += count;
    u->inside = !whole ? SIZE_MAX : level < u->inside ? level : u->inside;
    if (u->open.held && (!whole || level <= litryn_typography_number_level(u->open)))
    {
        u->open.held = 0;
    }
}

/* Whether the contexts [x_first, + count) of x write in their unit the bytes [y_first, + count)
 * of y write in theirs (context_data): the same values and suppliers, a basis inside the unit at
 * the same place in it, any other the same index. A context whose properties record equals the
 * other's writes the same suppliers without walking them when its parent is the other's
 * (same_parent). Contexts both hold by reference (litryn_typography_shared) write the same unread,
 * where the parent open round them is and what encloses the text lies before both units: a story's
 * second unit may begin among it and name it by its place in the unit. */
static bool context_unit_equal(unit_pair *u, size_t x_first, size_t y_first, size_t count)
{
    u->open.held = x_first == u->x_at && y_first == u->y_at ? u->open.held : 0;
    u->x_first = u->x_at = x_first;
    u->y_first = u->y_at = y_first;
    u->inside = SIZE_MAX;
    while (u->x_at - x_first < count)
    {
        const size_t i = u->x_at;
        const size_t j = u->y_at;
        litryn_typography_standing in;
        const size_t shared = litryn_typography_shared(u->x.v->contexts, &u->x.at, i,
                                                       u->y.v->contexts, &u->y.at, j, &in);
        const size_t enclosing = u->x.at.enclosing;
        const bool whole =
            shared && u->x.at.first >= x_first && x_first >= enclosing && y_first >= enclosing;
        if (shared && (i == j || whole) && same_open(u, in.parent))
        {
            /* What else they name lies in the unit, or encloses the text and lies before both. */
            const size_t left = count - (i - x_first);
            passed(u, shared < left ? shared : left, whole, in.level);
            continue;
        }
        const litryn_typography_context *a = context_at(&u->x, i);
        const litryn_typography_context *b = context_at(&u->y, j);
        if (!context_values_equal(u->x.v, a->values, u->y.v, b->values))
        {
            return false;
        }
        const size_t a_parent = litryn_typography_parent(u->x.v->contexts, a, i);
        const size_t b_parent = litryn_typography_parent(u->y.v->contexts, b, j);
        const bool record =
            a->properties == b->properties || same_properties(a->properties, b->properties);
        if (!(record && a_parent < i && b_parent < j && same_parent(u, a_parent, b_parent)) &&
            !context_suppliers_written_equal(&u->x, i, x_first, &u->y, j, y_first))
        {
            return false;
        }
        passed(u, 1, false, 0);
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
    unit_pair pair = {.x = {.v = &x}, .y = {.v = &y}, .outside = SIZE_MAX};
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
                context_unit_equal(&pair, was, first, end - first))
            {
                match[k] = u;
            }
        }
    }
    return LITRYN_OK;
}
