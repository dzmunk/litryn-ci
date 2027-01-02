/* Off-page diagnostics for the layers that can appear on each kind of paper. */
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <string.h>

/* A page's output box in layout units: its paper out to its bleed or its slug by edge, whichever
 * is farther, as left, top, right and bottom; false when it is past what units hold. */
static bool output_box(const litryn_publishing_page *p, int64_t box[4])
{
    int64_t edge[4];
    for (size_t k = 0; k < 4; ++k)
    {
        int64_t bleed;
        int64_t slug;
        if (litryn_publish_signed_units(p->paper->bleed[k], &bleed) != LITRYN_OK ||
            litryn_publish_signed_units(p->paper->slug[k], &slug) != LITRYN_OK)
        {
            return false;
        }
        edge[k] = bleed > slug ? bleed : slug;
    }
    int64_t width;
    int64_t height;
    if (litryn_publish_signed_units(p->paper->width, &width) != LITRYN_OK ||
        litryn_publish_signed_units(p->paper->height, &height) != LITRYN_OK ||
        width > INT64_MAX - edge[1] || height > INT64_MAX - edge[2])
    {
        return false;
    }
    box[0] = -edge[3];
    box[1] = -edge[0];
    box[2] = width + edge[1];
    box[3] = height + edge[2];
    return true;
}

/* Whether two pages have the same paper, bleed and slug, as they are written. */
static bool same_output_box(const litryn_publishing_page *a, const litryn_publishing_page *b)
{
    bool same = litryn_quantity_length_same(a->paper->width, b->paper->width) &&
                litryn_quantity_length_same(a->paper->height, b->paper->height);
    for (size_t i = 0; same && i < sizeof(a->paper->bleed) / sizeof(*a->paper->bleed); ++i)
    {
        same = litryn_quantity_length_same(a->paper->bleed[i], b->paper->bleed[i]) &&
               litryn_quantity_length_same(a->paper->slug[i], b->paper->slug[i]);
    }
    return same;
}

static litryn_result placement(const litryn_publishing *m, const litryn_publishing_node *n,
                               const litryn_publishing_placement **out)
{
    *out = NULL;
    if (n->kind == LITRYN_PUBLISHING_NODE_INSTANCE && n->object != SIZE_MAX)
    {
        if (!m->placements.data || n->object >= m->placements.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = (const litryn_publishing_placement *)m->placements.data + n->object;
    }
    return LITRYN_OK;
}

/* Whether node `at`, its coordinates' parent mapped to the page by `map`, may stand on the page's
 * output box: a leaf's box through every map meets it, and a group, a use or a decoration when
 * something it holds does. What has no exact box here (an `area:`, a shaped frame, a box not yet
 * measured, an empty group) counts as on it, so no warning guesses. */
static litryn_result may_stand_on(collector *c, size_t at, const litryn_affine *map,
                                  const int64_t page[4], bool *on)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_node *n = nodes + at;
    *on = true;
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    if (n->kind == LITRYN_PUBLISHING_NODE_GROUP)
    {
        bool any = n->end == at + 1;
        for (size_t k = at + 1; k < n->end && !any; k = nodes[k].end)
        {
            TRY(may_stand_on(c, k, map, page, &any));
        }
        *on = any;
        return LITRYN_OK;
    }
    if (n->kind == LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        const litryn_publishing_placement *use = NULL;
        TRY(placement(m, n, &use));
        if (!use)
        {
            return LITRYN_OK;
        }
        litryn_affine inner;
        if (use->artwork == SIZE_MAX ||
            litryn_affine_multiply(map, &n->content, &inner) != LITRYN_OK)
        {
            return LITRYN_OK;
        }
        const litryn_publishing_owner *artwork =
            (const litryn_publishing_owner *)m->owners.data + use->artwork;
        bool any = artwork->first == artwork->end;
        for (size_t k = artwork->first; k < artwork->end && !any; k = nodes[k].end)
        {
            TRY(may_stand_on(c, k, &inner, page, &any));
        }
        *on = any;
        return LITRYN_OK;
    }
    litryn_quantity_length at_xy[2];
    litryn_quantity_length size[2];
    int64_t reach = 0;
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    exact_box extent = {0};
    if (n->kind == LITRYN_PUBLISHING_NODE_FRAME)
    {
        const litryn_publishing_frame *f =
            (const litryn_publishing_frame *)m->frames.data + n->object;
        if (f->area || f->shaped || litryn_publishing_fit_provisional(&f->fit))
        {
            return LITRYN_OK;
        }
        memcpy(at_xy, f->lengths + LITRYN_PUBLISHING_X, sizeof(at_xy));
        memcpy(size, f->lengths + LITRYN_PUBLISHING_WIDTH, sizeof(size));
    }
    else if (n->kind == LITRYN_PUBLISHING_NODE_TEXT)
    {
        const litryn_publishing_furniture *f =
            (const litryn_publishing_furniture *)m->furniture.data + n->object;
        if (f->area || f->outline.shaped)
        {
            return LITRYN_OK;
        }
        memcpy(at_xy, f->lengths, sizeof(at_xy));
        memcpy(size, f->lengths + 2, sizeof(size));
    }
    else
    {
        if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            const litryn_publishing_graphic *g =
                (const litryn_publishing_graphic *)m->graphics.data + n->object;
            if (g->area || ((g->paints & LITRYN_PUBLISHING_STROKED) &&
                            !litryn_publish_stroke_reach(m, g, &reach)))
            {
                return LITRYN_OK;
            }
        }
        TRY(litryn_publish_leaf_extent(c, nodes, at, &extent));
        if (!extent.any)
        {
            return LITRYN_OK;
        }
    }
    for (size_t q = 0; q < 4; ++q)
    {
        int64_t v[2];
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const bool far = q >> axis & 1u;
            int64_t extra = 0;
            if (extent.any)
            {
                const litryn_quantity edge = far ? extent.hi[axis] : extent.lo[axis];
                if (litryn_publish_signed_units(edge.as.length, &v[axis]) != LITRYN_OK)
                {
                    return LITRYN_OK;
                }
                extra = far ? reach : -reach;
            }
            else if (litryn_publish_signed_units(at_xy[axis], &v[axis]) != LITRYN_OK ||
                     (far && litryn_publish_signed_units(size[axis], &extra) != LITRYN_OK))
            {
                return LITRYN_OK;
            }
            if (extra > 0 ? v[axis] > INT64_MAX - extra : v[axis] < INT64_MIN - extra)
            {
                return LITRYN_OK;
            }
            v[axis] += extra;
        }
        litryn_affine whole;
        int64_t x;
        int64_t y;
        if (litryn_affine_multiply(map, &n->world, &whole) != LITRYN_OK ||
            litryn_affine_apply(&whole, v[0], v[1], &x, &y) != LITRYN_OK)
        {
            return LITRYN_OK;
        }
        box[0] = x < box[0] ? x : box[0];
        box[1] = y < box[1] ? y : box[1];
        box[2] = x > box[2] ? x : box[2];
        box[3] = y > box[3] ? y : box[3];
    }
    *on = box[0] <= page[2] && box[2] >= page[0] && box[1] <= page[3] && box[3] >= page[1];
    return LITRYN_OK;
}

static litryn_result page_warnings(collector *c, size_t at, size_t *read)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_layer *rows = m->layers.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_affine identity = litryn_affine_identity();
    litryn_result s = LITRYN_OK;
    const litryn_publishing_page_view page_place = litryn_publishing_page_at(m, at);
    const litryn_publishing_page *page = page_place.definition;
    c->report.work.walked = litryn_stage_sum(c->report.work.walked, page_place.layer_count);
    for (size_t i = 0; s == LITRYN_OK && i < page_place.layer_count; ++i)
    {
        const litryn_publishing_layer *row = rows + page_place.first_layer + i;
        if (row->non_printing || row->depth || row->node >= m->nodes.length)
        {
            continue;
        }
        size_t *last = read + row->node;
        if (*last && *last - 1 != at &&
            same_output_box(litryn_publishing_page_definition_at(m, *last - 1), page))
        {
            continue;
        }
        *last = at + 1;
        int64_t box[4];
        if (!output_box(page, box))
        {
            continue;
        }
        const litryn_publishing_node *n = nodes + row->node;
        const litryn_publishing_placement *use = NULL;
        TRY(placement(m, n, &use));
        if (use && use->spread)
        {
            continue;
        }
        bool on = true;
        if (!use || use->use)
        {
            s = may_stand_on(c, row->node, &identity, box, &on);
            s = s == LITRYN_OK && !on
                    ? litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_OFF_PAGE, n->whole)
                    : s;
            continue;
        }
        if (use->artwork == SIZE_MAX)
        {
            continue;
        }
        const litryn_publishing_owner *artwork =
            (const litryn_publishing_owner *)m->owners.data + use->artwork;
        for (size_t k = artwork->first; s == LITRYN_OK && k < artwork->end; k = nodes[k].end)
        {
            if (row->part != LITRYN_PUBLISHING_LAYER_DEFAULT &&
                layer_of(m, nodes[k].layer) != row->part)
            {
                continue;
            }
            s = may_stand_on(c, k, &identity, box, &on);
            s = s == LITRYN_OK && !on
                    ? litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_OFF_PAGE, nodes[k].whole)
                    : s;
        }
    }
    return s;
}

/* What stands wholly off a page it is on (4005), once at each object: a page's own top-level
 * objects, and each of a decoration artwork's, which another paper can leave below or beside the
 * page. Nothing on a non-printing layer, which may hold notes beside the page, and nothing of a
 * spread's own, which may stand on its other page. `read` holds, for each node, the last page it
 * was read on, plus one: a page of the same output box says the same. */
litryn_result litryn_publish_off_page_warnings(collector *c)
{
    const litryn_publishing *m = c->model;
    if (!m->layers.length || !m->nodes.length)
    {
        return LITRYN_OK;
    }
    litryn_vector read;
    TRY(litryn_vector_init(&read, m->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result s = litryn_vector_reserve(&read, m->nodes.length);
    if (s == LITRYN_OK)
    {
        memset(read.data, 0, m->nodes.length * sizeof(size_t));
        read.length = m->nodes.length;
    }
    /* Within one paint run, the same side has the same output box
     * and top-level objects. One warning per source location suffices. */
    const litryn_publishing_page *pages = m->pages.data;
    const litryn_publishing_layer_run *extra = m->layer_runs.data;
    for (size_t i = 0; s == LITRYN_OK && i < m->pages.length; i += pages[i].run.period)
    {
        const litryn_publishing_page_run *r = &pages[i].run;
        for (size_t k = 0; s == LITRYN_OK && k <= r->further_count; ++k)
        {
            const litryn_publishing_layer_run *span = k ? extra + r->further + (k - 1) : &r->layers;
            const size_t count = c->derive && c->derive->verify ? span->count
                                 : span->count < r->period      ? span->count
                                                                : r->period;
            for (size_t n = 0; s == LITRYN_OK && n < count; ++n)
            {
                s = page_warnings(c, span->first + n, read.data);
            }
        }
    }
    litryn_vector_destroy(&read);
    return s;
}
