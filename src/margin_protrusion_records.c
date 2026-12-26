#include "margin_protrusion_internal.h"

/* A piece another result holds: this one holds a reference to it. */
static bool foreign(const litryn_margin_protrusion_result *r,
                    const litryn_margin_protrusion_piece *p)
{
    return p->holder != r;
}

static void retain(litryn_margin_protrusion_result *r)
{
    ++r->references;
}

litryn_result litryn_protrusion_open_piece(litryn_margin_protrusion_result *r,
                                           const litryn_margin_protrusion_piece *next)
{
    if (r->pieces.length)
    {
        const litryn_margin_protrusion_piece *last =
            &((const litryn_margin_protrusion_piece *)r->pieces.data)[r->pieces.length - 1];
        bool continues = last->holder == next->holder && last->clusters == next->clusters;
        for (unsigned k = 0; continues && k < LITRYN_MARGIN_PROTRUSION_KINDS; ++k)
        {
            continues = last->move[k] == next->move[k] &&
                        last->at[k] + (r->count[k] - last->start[k]) == next->at[k];
        }
        if (continues)
        {
            return LITRYN_OK;
        }
    }
    litryn_margin_protrusion_piece p = *next;
    for (unsigned k = 0; k < LITRYN_MARGIN_PROTRUSION_KINDS; ++k)
    {
        p.start[k] = r->count[k];
    }
    litryn_result status = litryn_vector_append(&r->pieces, &p, 1);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (foreign(r, &p))
    {
        /* Its holder is the previous result or one that result holds a reference to: alive. */
        retain((litryn_margin_protrusion_result *)p.holder);
    }
    return LITRYN_OK;
}

/* Its own pieces read its arrays, which are final once it is built. */
static void seal(litryn_margin_protrusion_result *r)
{
    litryn_margin_protrusion_piece *p = r->pieces.data;
    for (size_t i = 0; i < r->pieces.length; ++i)
    {
        if (!foreign(r, &p[i]))
        {
            p[i].lines = r->lines.data;
            p[i].adjustments = r->adjustments.data;
        }
    }
}

/* More than this many pieces: the records are copied into the result, which then holds them all. */
#define PIECE_LIMIT 64

static litryn_result flatten(litryn_margin_protrusion_result *r)
{
    litryn_margin_protrusion_view v;
    litryn_result status = litryn_margin_protrusion_get(r, &v);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_vector lines = {0};
    litryn_vector adjustments = {0};
    litryn_result s =
        litryn_vector_init(&lines, r->allocator, sizeof(litryn_margin_protrusion_line),
                           _Alignof(litryn_margin_protrusion_line));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&adjustments, r->allocator,
                               sizeof(litryn_margin_protrusion_adjustment),
                               _Alignof(litryn_margin_protrusion_adjustment));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve_exact(&lines, v.line_count);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve_exact(&adjustments, v.adjustment_count);
    }
    for (size_t i = 0; s == LITRYN_OK && i < v.line_count; ++i)
    {
        const litryn_margin_protrusion_line l = litryn_margin_protrusion_line_at(&v, i);
        s = litryn_vector_append(&lines, &l, 1);
    }
    for (size_t i = 0; s == LITRYN_OK && i < v.adjustment_count; ++i)
    {
        const litryn_margin_protrusion_adjustment a = litryn_margin_protrusion_adjustment_at(&v, i);
        s = litryn_vector_append(&adjustments, &a, 1);
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&adjustments);
        litryn_vector_destroy(&lines);
        return s;
    }
    const litryn_margin_protrusion_piece *p = r->pieces.data;
    for (size_t i = 0; i < r->pieces.length; ++i)
    {
        if (foreign(r, &p[i]))
        {
            litryn_margin_protrusion_destroy((litryn_margin_protrusion_result *)p[i].holder);
        }
    }
    litryn_vector_destroy(&r->lines);
    litryn_vector_destroy(&r->adjustments);
    r->lines = lines;
    r->adjustments = adjustments;
    r->held = v.opportunity_count;
    r->held_aligned = v.aligned_count;
    r->pieces.length = 0;
    const litryn_margin_protrusion_piece all = {
        .lines = lines.data, .adjustments = adjustments.data, .holder = r};
    return litryn_vector_append(&r->pieces, &all, 1);
}

litryn_result litryn_protrusion_seal(litryn_margin_protrusion_result *r)
{
    seal(r);
    return r->pieces.length > PIECE_LIMIT ? flatten(r) : LITRYN_OK;
}

void litryn_margin_protrusion_destroy(litryn_margin_protrusion_result *r)
{
    if (!r || --r->references)
    {
        return;
    }
    const litryn_margin_protrusion_piece *p = r->pieces.data;
    for (size_t i = 0; i < r->pieces.length; ++i)
    {
        if (foreign(r, &p[i]))
        {
            litryn_margin_protrusion_destroy((litryn_margin_protrusion_result *)p[i].holder);
        }
    }
    litryn_vector_destroy(&r->pieces);
    litryn_vector_destroy(&r->adjustments);
    litryn_vector_destroy(&r->lines);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_margin_protrusion_result));
}

litryn_result litryn_margin_protrusion_get(const litryn_margin_protrusion_result *r,
                                           litryn_margin_protrusion_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_margin_protrusion_piece *p = r->pieces.data;
    /* One piece of its own records, numbered as they are: they are the view's arrays. */
    bool flat = !r->pieces.length || (r->pieces.length == 1 && !foreign(r, p));
    for (unsigned k = 0; flat && r->pieces.length && k < LITRYN_MARGIN_PROTRUSION_KINDS; ++k)
    {
        flat = !p->at[k] && !p->move[k];
    }
    *out = (litryn_margin_protrusion_view){
        .result = r,
        .tracking = r->tracking,
        .line_count = r->count[LITRYN_MARGIN_PROTRUSION_LINES],
        .opportunity_count = r->count[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES],
        .adjustment_count = r->count[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS],
        .aligned_count = r->count[LITRYN_MARGIN_PROTRUSION_ALIGNED],
        .pieces = p,
        .piece_count = r->pieces.length,
        .lines = flat ? r->lines.data : NULL,
        .adjustments = flat ? r->adjustments.data : NULL};
    return LITRYN_OK;
}

static bool same_script(litryn_typesetting_script a, litryn_typesetting_script c)
{
    return a.tag[0] == c.tag[0] && a.tag[1] == c.tag[1] && a.tag[2] == c.tag[2] &&
           a.tag[3] == c.tag[3];
}

static bool same_rational(litryn_quantity_rational a, litryn_quantity_rational c)
{
    return a.numerator == c.numerator && a.denominator == c.denominator && a.negative == c.negative;
}

static bool same_key(const litryn_typesetting_key *a, const litryn_typesetting_key *c)
{
    return a->family.offset == c->family.offset && a->family.length == c->family.length &&
           a->language.offset == c->language.offset && a->language.length == c->language.length &&
           same_rational(a->size.absolute, c->size.absolute) &&
           same_rational(a->size.em, c->size.em) && a->weight == c->weight &&
           a->width == c->width && a->style == c->style && litryn_typesetting_same_features(a, c) &&
           litryn_typesetting_same_tracking(a, c) && litryn_typesetting_same_position(a, c) &&
           litryn_typesetting_same_transform(a, c);
}

static bool same_opportunity(const litryn_margin_protrusion_opportunity *x,
                             const litryn_margin_protrusion_opportunity *y)
{
    const litryn_margin_protrusion_geometry *g = &x->geometry;
    const litryn_margin_protrusion_geometry *h = &y->geometry;
    return x->line == y->line && x->cluster == y->cluster && x->display_start == y->display_start &&
           x->display_length == y->display_length && x->enabled == y->enabled &&
           x->amount == y->amount && x->source == y->source && g->side == h->side &&
           g->left_glyph == h->left_glyph && g->right_glyph == h->right_glyph &&
           g->logical_start == h->logical_start && g->logical_length == h->logical_length &&
           g->affinity == h->affinity && same_key(&g->key, &h->key) &&
           g->face.value == h->face.value && same_script(g->script, h->script) &&
           g->shaping_direction == h->shaping_direction &&
           g->final_direction == h->final_direction && g->final_level == h->final_level &&
           g->units_per_em == h->units_per_em && g->design_advance == h->design_advance &&
           g->natural_advance == h->natural_advance && g->scale_numerator == h->scale_numerator &&
           g->scale_denominator == h->scale_denominator &&
           g->expanded_advance == h->expanded_advance && g->origin_mask == h->origin_mask;
}

bool litryn_margin_protrusion_equal(const litryn_margin_protrusion_result *x,
                                    const litryn_margin_protrusion_result *y)
{
    litryn_margin_protrusion_view xv;
    litryn_margin_protrusion_view yv;
    if (!x || !y || litryn_margin_protrusion_get(x, &xv) != LITRYN_OK ||
        litryn_margin_protrusion_get(y, &yv) != LITRYN_OK || xv.line_count != yv.line_count ||
        xv.opportunity_count != yv.opportunity_count ||
        xv.adjustment_count != yv.adjustment_count || xv.aligned_count != yv.aligned_count)
    {
        return false;
    }
    for (size_t i = 0; i < xv.line_count; ++i)
    {
        const litryn_margin_protrusion_line a = litryn_margin_protrusion_line_at(&xv, i);
        const litryn_margin_protrusion_line c = litryn_margin_protrusion_line_at(&yv, i);
        if (a.input_line != c.input_line || a.logical_final_advance != c.logical_final_advance ||
            a.left_protrusion != c.left_protrusion || a.right_protrusion != c.right_protrusion ||
            a.optical_advance != c.optical_advance || a.has_left != c.has_left ||
            a.has_right != c.has_right || a.left_enabled != c.left_enabled ||
            a.right_enabled != c.right_enabled || a.left_source != c.left_source ||
            a.right_source != c.right_source || a.left_cluster != c.left_cluster ||
            a.right_cluster != c.right_cluster || a.first_opportunity != c.first_opportunity ||
            a.opportunity_count != c.opportunity_count ||
            a.first_adjustment != c.first_adjustment || a.adjustment_count != c.adjustment_count ||
            a.first_aligned != c.first_aligned || a.aligned != c.aligned)
        {
            return false;
        }
    }
    for (size_t i = 0; i < xv.opportunity_count; ++i)
    {
        litryn_margin_protrusion_opportunity a;
        litryn_margin_protrusion_opportunity c;
        if (litryn_margin_protrusion_opportunity_at(&xv, i, &a) != LITRYN_OK ||
            litryn_margin_protrusion_opportunity_at(&yv, i, &c) != LITRYN_OK ||
            !same_opportunity(&a, &c))
        {
            return false;
        }
    }
    for (size_t i = 0; i < xv.adjustment_count; ++i)
    {
        const litryn_margin_protrusion_adjustment a =
            litryn_margin_protrusion_adjustment_at(&xv, i);
        const litryn_margin_protrusion_adjustment c =
            litryn_margin_protrusion_adjustment_at(&yv, i);
        if (a.line != c.line || a.opportunity != c.opportunity || a.cluster != c.cluster ||
            a.side != c.side || a.amount != c.amount)
        {
            return false;
        }
    }
    return true;
}
