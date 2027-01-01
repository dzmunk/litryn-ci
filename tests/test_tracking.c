#include "fixed_line_geometry_fixture.h"
#include "fragment_measure.h"
#include "tracking.h"
#ifdef LITRYN_TEST_MARGIN_PROTRUSION
#include "margin_protrusion.h"
#endif
#ifdef LITRYN_TEST_HARFBUZZ
#include "harfbuzz_trace.h"
#include "typesetting_harfbuzz.h"
#endif

static uint64_t suite = UINT64_C(14695981039346656037);

typedef struct tracking_policy
{
    size_t calls;
    int64_t stretch, shrink;
    unsigned invalid;
    bool fail, ratio;
} tracking_policy;

static litryn_result capacity(void *user, const litryn_tracking_policy_request *q,
                              litryn_tracking_capacity *out)
{
    tracking_policy *p = user;
    if (!q->typesetting || !q->left.display_length || !q->right.display_length)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    ++p->calls;
    if (p->fail)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    int64_t v = q->left.display_utf8[0] == 'a' ? 1 : q->left.display_utf8[0] == 'b' ? 2 : 5;
    *out = (litryn_tracking_capacity){.adjustable = true,
                                      .stretch = p->ratio ? v : p->stretch,
                                      .shrink = p->ratio ? v : p->shrink};
    if (p->invalid == 1)
        out->stretch = -1;
    if (p->invalid == 2)
        out->shrink = -1;
    if (p->invalid == 3)
    {
        out->adjustable = false;
        out->stretch = 1;
    }
    return LITRYN_OK;
}

static litryn_result limits(void *user, const litryn_font_expansion_policy_request *q,
                            litryn_font_expansion_limit *out)
{
    (void)q;
    uint32_t ppm = *(uint32_t *)user;
    *out = (litryn_font_expansion_limit){.adjustable = true, .stretch_ppm = ppm, .shrink_ppm = ppm};
    return LITRYN_OK;
}

typedef struct derived
{
    litryn_justification_report j;
    litryn_justification_view jv;
    litryn_font_expansion_report e;
    litryn_font_expansion_view ev;
    litryn_tracking_report t;
    litryn_tracking_view tv;
    test_allocator_state allocator;
} derived;

static litryn_tracking_line line_at(const litryn_tracking_view *v, size_t i)
{
    litryn_tracking_reader r = {.view = v};
    return litryn_tracking_line_at(&r, i);
}

/* A cluster as the view's policy was told it; all zero where that fails. */
static litryn_tracking_cluster told(const litryn_tracking_view *v, size_t cluster)
{
    litryn_font_expansion_view e;
    litryn_justification_view j;
    litryn_line_compose_view c;
    litryn_tracking_work work = {0};
    litryn_tracking_cluster out;
    return litryn_font_expansion_get(v->expansion, &e) == LITRYN_OK &&
                   litryn_justification_get(e.justification, &j) == LITRYN_OK &&
                   litryn_line_compose_get(j.composition, &c) == LITRYN_OK &&
                   litryn_tracking_describe(&c, cluster, &out, &work) == LITRYN_OK
               ? out
               : (litryn_tracking_cluster){0};
}

/* The same of the left and of the right one of pair i. */
static litryn_tracking_cluster left_of(const litryn_tracking_view *v, size_t i)
{
    return told(v, v->opportunities[i].left_cluster);
}

static litryn_tracking_cluster right_of(const litryn_tracking_view *v, size_t i)
{
    return told(v, v->opportunities[i].right_cluster);
}

static uint64_t cluster_hash(uint64_t h, const litryn_tracking_cluster *c)
{
#define TH(x) h = hash(h, (uint64_t)(x))
    h = bytes(h, c->display_utf8, c->display_length);
    TH(c->display_length);
    TH(c->logical_start);
    TH(c->logical_length);
    TH(c->affinity);
    TH(c->origin_mask);
    TH(c->key.family.offset);
    TH(c->key.family.length);
    TH(c->key.language.offset);
    TH(c->key.language.length);
    TH(c->key.weight);
    TH(c->key.style);
    TH(c->key.size.absolute.negative);
    TH(c->key.size.absolute.numerator);
    TH(c->key.size.absolute.denominator);
    TH(c->key.size.em.negative);
    TH(c->key.size.em.numerator);
    TH(c->key.size.em.denominator);
    TH(c->face.value);
    h = bytes(h, c->script.tag, 4);
    TH(c->shaping_direction);
    TH(c->final_direction);
    TH(c->final_level);
    TH(c->units_per_em);
    TH(c->design_advance);
    TH(c->natural_advance);
#undef TH
    return h;
}

static uint64_t fingerprint(const litryn_tracking_view *v, const litryn_tracking_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
#define TH(x) h = hash(h, (uint64_t)(x))
    TH(v->line_count);
    TH(v->opportunity_count);
    TH(v->adjustment_count);
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_tracking_line l_read = line_at(v, i);
        const litryn_tracking_line *l = &l_read;
        TH(l->input_line);
        TH(l->first_opportunity);
        TH(l->opportunity_count);
        TH(l->first_adjustment);
        TH(l->adjustment_count);
        TH(l->expansion_final_advance);
        TH(l->requested_residual);
        TH(l->total_stretch);
        TH(l->total_shrink);
        TH(l->applied_tracking);
        TH(l->final_advance);
        TH(l->residual);
        TH(l->tracked);
        TH(l->underfull);
        TH(l->overfull);
    }
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_tracking_opportunity *o = &v->opportunities[i];
        TH(o->line);
        TH(o->left_cluster);
        TH(o->right_cluster);
        TH(o->adjustable);
        TH(o->stretch);
        TH(o->shrink);
        const litryn_tracking_cluster left = left_of(v, i);
        const litryn_tracking_cluster right = right_of(v, i);
        h = cluster_hash(h, &left);
        h = cluster_hash(h, &right);
    }
    for (size_t i = 0; i < v->adjustment_count; ++i)
    {
        const litryn_tracking_adjustment *a = &v->adjustments[i];
        TH(a->line);
        TH(a->opportunity);
        TH(a->left_cluster);
        TH(a->right_cluster);
        TH(a->advance_delta);
    }
    TH(w->lines);
    TH(w->eligible_lines);
    TH(w->visual_clusters_examined);
    TH(w->suppression_adjustments_examined);
    TH(w->suppressed_clusters_skipped);
    TH(w->opportunities);
    TH(w->policy_calls);
    TH(w->adjustable_opportunities);
    TH(w->stretch_lines);
    TH(w->shrink_lines);
    TH(w->adjustments);
    TH(w->tracked_boundaries);
    TH(w->glyphs_inspected);
    TH(w->mappings_inspected);
    TH(w->peak_opportunities);
#undef TH
    return h;
}

/* Independent raw lower-view check. Scans are intentionally simple in this oracle. */
static bool suppressed(const litryn_justification_view *j, size_t ci)
{
    for (size_t i = 0; i < j->adjustment_count; ++i)
    {
        const litryn_spacing_adjustment *a = &j->adjustments[i];
        if (a->kind == LITRYN_SPACING_LINE_END_SUPPRESSION && ci >= a->cluster &&
            ci - a->cluster < a->cluster_count)
            return true;
    }
    return false;
}

static bool descriptor(const litryn_line_compose_view *c, size_t ci,
                       const litryn_tracking_cluster *d)
{
    const litryn_line_compose_cluster cl_value = litryn_line_compose_cluster_at(c, ci),
                                      *cl = &cl_value;
    const litryn_line_compose_run *r = &c->runs[cl->run];
    CHECK(d->display_length == cl->display_length &&
          !memcmp(d->display_utf8, c->display_utf8 + cl->display_start, cl->display_length));
    CHECK(d->logical_start == cl->logical_start && d->logical_length == cl->logical_length &&
          d->affinity == cl->affinity);
    CHECK(d->face.value == r->face.value && d->units_per_em == r->units_per_em &&
          d->shaping_direction == r->shaping_direction && d->final_direction == r->direction &&
          d->final_level == r->level && !memcmp(d->script.tag, r->script.tag, 4));
    CHECK(d->key.family.offset == r->key.family.offset &&
          d->key.family.length == r->key.family.length &&
          d->key.size.absolute.numerator == r->key.size.absolute.numerator &&
          d->key.size.absolute.denominator == r->key.size.absolute.denominator);
    int64_t sum = 0;
    for (size_t i = 0; i < cl->glyph_count; ++i)
        sum += litryn_line_compose_glyph_at(c, cl->first_glyph + i).x_advance;
    CHECK(sum == d->design_advance);
    litryn_fragment_measurement m;
    CHECK(litryn_fragment_measure(c, r, ci, 1, 1, &m) == LITRYN_OK);
    CHECK(d->natural_advance == m.advance);
    unsigned mask = 0;
    for (size_t i = 0; i < cl->mapping_count; ++i)
    {
        const litryn_line_compose_mapping *map = &c->mappings[cl->first_mapping + i];
        if (map->display_length && map->display_start < cl->display_start + cl->display_length &&
            map->display_start + map->display_length > cl->display_start)
            mask |= 1u << map->origin;
    }
    CHECK(mask == d->origin_mask);
    return true;
}

/* Without a policy no capacity is nonzero, so no pair is published. */
static bool verify(const litryn_line_compose_view *c, const derived *d, bool policy)
{
    const litryn_tracking_view *v = &d->tv;
    CHECK(v->line_count == c->line_count);
    size_t overfull = 0;
    if (!policy)
    {
        CHECK(v->untracked && !v->lines && !d->t.work.lines && d->allocator.attempts == 1);
    }
    size_t oi = 0;
    for (size_t li = 0; li < c->line_count; ++li)
    {
        const litryn_line_compose_line l_at = litryn_line_compose_line_at(c, li);
        const litryn_line_compose_line *l = &l_at;
        const litryn_tracking_line t_read = line_at(v, li);
        const litryn_tracking_line *t = &t_read;
        CHECK(t->first_opportunity == oi);
        CHECK(t->input_line == li &&
              t->overfull == (t->final_advance > d->jv.lines[li].target_advance));
        overfull += t->overfull;
        if (policy && l->end == LITRYN_LINEFLOW_SOFT_WRAP)
            for (size_t i = 1; i < l->visual_cluster_count; ++i)
            {
                size_t a = litryn_line_compose_visual_at(c, l->first_visual_cluster + i - 1);
                size_t b = litryn_line_compose_visual_at(c, l->first_visual_cluster + i);
                const litryn_line_compose_cluster ca = litryn_line_compose_cluster_at(c, a);
                const litryn_line_compose_cluster cb = litryn_line_compose_cluster_at(c, b);
                if (suppressed(&d->jv, a) || suppressed(&d->jv, b) || !ca.display_length ||
                    !cb.display_length || c->runs[ca.run].level != c->runs[cb.run].level)
                    continue;
                CHECK(oi < v->opportunity_count);
                const litryn_tracking_opportunity *o = &v->opportunities[oi];
                const litryn_tracking_cluster left = left_of(v, oi);
                const litryn_tracking_cluster right = right_of(v, oi++);
                CHECK(o->line == li && o->left_cluster == a && o->right_cluster == b);
                CHECK(descriptor(c, a, &left) && descriptor(c, b, &right));
            }
        CHECK(t->opportunity_count == oi - t->first_opportunity);
        int64_t stretch = 0;
        int64_t shrink = 0;
        int64_t delta = 0;
        for (size_t i = t->first_opportunity; i < oi; ++i)
        {
            stretch += v->opportunities[i].stretch;
            shrink += v->opportunities[i].shrink;
        }
        CHECK(stretch == t->total_stretch && shrink == t->total_shrink);
        for (size_t i = 0; i < t->adjustment_count; ++i)
        {
            const litryn_tracking_adjustment *a = &v->adjustments[t->first_adjustment + i];
            CHECK(a->advance_delta != 0 && a->line == li && a->opportunity < oi);
            const litryn_tracking_opportunity *o = &v->opportunities[a->opportunity];
            CHECK(a->left_cluster == o->left_cluster && a->right_cluster == o->right_cluster);
            CHECK(a->advance_delta <= o->stretch && -a->advance_delta <= o->shrink);
            delta += a->advance_delta;
        }
        CHECK(t->applied_tracking == delta &&
              t->expansion_final_advance == d->ev.lines[li].final_advance);
        CHECK(t->final_advance == d->ev.lines[li].final_advance + delta);
        if (l->end != LITRYN_LINEFLOW_SOFT_WRAP)
            CHECK(!t->opportunity_count && !t->adjustment_count && !t->residual && !delta);
        else
        {
            CHECK(t->residual == d->jv.lines[li].target_advance - t->final_advance);
            int64_t wanted = d->ev.lines[li].residual;
            int64_t available = wanted < 0 ? shrink : stretch;
            int64_t magnitude = wanted < 0 ? -wanted : wanted;
            CHECK((delta < 0 ? -delta : delta) == (magnitude < available ? magnitude : available));
        }
    }
    CHECK(oi == v->opportunity_count && v->overfull_lines == overfull);
    return true;
}

static bool derive(const litryn_line_compose_result *c, int64_t spaces_cap, uint32_t ppm,
                   tracking_policy *p, derived *d)
{
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_get(c, &cv) == LITRYN_OK);
    CHECK(justify(c, spaces_cap, &d->j, &d->jv));
    litryn_font_expansion_request eq = {.justification = d->j.result,
                                        .policy = ppm == 500000 ? expansion_policy
                                                  : ppm         ? limits
                                                                : NULL,
                                        .policy_user = &ppm};
    CHECK(litryn_font_expansion_build(litryn_allocator_system(), &eq, &d->e) == LITRYN_OK &&
          d->e.result);
    CHECK(litryn_font_expansion_get(d->e.result, &d->ev) == LITRYN_OK);
    uint64_t before = snapshot(&cv, &d->jv);
    uint64_t ebefore = expansion_snapshot(&d->ev);
    litryn_tracking_request tq = {
        .expansion = d->e.result, .policy = p ? capacity : NULL, .policy_user = p};
    CHECK(litryn_tracking_build(test_allocator_make(&d->allocator), &tq, &d->t) == LITRYN_OK &&
          d->t.result);
    CHECK(litryn_tracking_get(d->t.result, &d->tv) == LITRYN_OK && verify(&cv, d, p != NULL));
    CHECK(snapshot(&cv, &d->jv) == before && expansion_snapshot(&d->ev) == ebefore);
    CHECK(!p || p->calls == d->tv.opportunity_count);
    suite = hash(suite, fingerprint(&d->tv, &d->t.work));
    return true;
}

static void release(derived *d)
{
    litryn_tracking_destroy(d->t.result);
    litryn_font_expansion_destroy(d->e.result);
    litryn_justification_destroy(d->j.result);
}

static bool arithmetic(void)
{
    const int64_t measures[] = {45, 35, 55, 25, 40};
    for (size_t i = 0; i < 5; ++i)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, "abcd long", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 5, measures[i], &c, &cv));
        tracking_policy p = {.ratio = true};
        derived d = {0};
        CHECK(derive(c.result, 0, 0, &p, &d));
        const litryn_tracking_line l_read = line_at(&d.tv, 0);
        const litryn_tracking_line *l = &l_read;
        CHECK(l->opportunity_count == 3 && l->total_stretch == 8 && l->total_shrink == 8);
        const int64_t applied[] = {5, -5, 8, -8, 0};
        CHECK(l->applied_tracking == applied[i]);
        if (i < 2)
        {
            CHECK(l->adjustment_count == 2);
            CHECK(d.tv.adjustments[0].advance_delta == (i ? -1 : 1));
            CHECK(d.tv.adjustments[1].advance_delta == (i ? -4 : 4));
        }
        if (i == 2 || i == 3)
            CHECK(l->residual == (i == 2 ? 7 : -7));
        release(&d);
        CHECK(!d.allocator.live_count);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    for (unsigned shrink = 0; shrink < 2; ++shrink)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, "a b c long", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 6, shrink ? 35 : 65, &c, &cv));
        tracking_policy p = {.stretch = 2, .shrink = 2};
        derived d = {0};
        CHECK(derive(c.result, 2, 100000, &p, &d));
        CHECK(d.jv.lines[0].applied_adjustment == (shrink ? -4 : 4));
        CHECK(d.ev.lines[0].applied_expansion == (shrink ? -5 : 5));
        CHECK(line_at(&d.tv, 0).requested_residual == (shrink ? -6 : 6));
        CHECK(line_at(&d.tv, 0).applied_tracking == (shrink ? -6 : 6) &&
              !line_at(&d.tv, 0).residual);
        CHECK(right_of(&d.tv, 0).display_utf8[0] == ' ');
        CHECK(right_of(&d.tv, 0).natural_advance == 10);
        release(&d);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, "ab long", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 3, mode ? 25 : 1, &c, &cv));
        derived d = {0};
        tracking_policy p = {.stretch = 100, .shrink = 100};
        CHECK(derive(c.result, 0, mode ? 500000 : 0, &p, &d));
        CHECK(line_at(&d.tv, 0).applied_tracking == (mode ? 0 : -19));
        CHECK(line_at(&d.tv, 0).final_advance == (mode ? 25 : 1));
        CHECK(mode ? !d.tv.adjustment_count : d.tv.adjustment_count == 1);
        release(&d);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    /* One-sided ranges, as letter-spacing (min: 0%, max: …) or (min: …, max: 0%) write them: a
     * closed side takes nothing and leaves the whole demand as residual. */
    for (unsigned side = 0; side < 4; ++side)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, "abcd long", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        const bool shrinking = side & 1;
        CHECK(planned(&s, &b, 5, shrinking ? 35 : 45, &c, &cv));
        tracking_policy p = {.stretch = side < 2 ? 0 : 2, .shrink = side < 2 ? 2 : 0};
        derived d = {0};
        CHECK(derive(c.result, 0, 0, &p, &d));
        const litryn_tracking_line l_read = line_at(&d.tv, 0);
        const litryn_tracking_line *l = &l_read;
        const bool open = side == 1 || side == 2;
        CHECK(l->opportunity_count == 3 && l->total_stretch == (side < 2 ? 0 : 6) &&
              l->total_shrink == (side < 2 ? 6 : 0));
        CHECK(l->applied_tracking == (open ? (shrinking ? -5 : 5) : 0));
        CHECK(l->residual == (open ? 0 : shrinking ? -5 : 5));
        release(&d);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    puts("tracking arithmetic: 1:2:5 cumulative floors, stretch/shrink, one-sided ranges, "
         "residuals; space then expansion then tracking");
    return true;
}

static bool matrix(void)
{
    const char *texts[] = {"a long",
                           "ab long",
                           "ab\\space()cd long",
                           "a b c long",
                           "אבג. long",
                           "אבג abc. long",
                           "ab\\newline()cd",
                           "ab\u2028cd",
                           "",
                           "ab­",
                           "a­b c d eeeeeeee",
                           "ab \\strong{ }cd",
                           "a\\strong{b}c long",
                           "ab\\format(font-family: \"Other\", font-size: 2em){אב} long"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); ++i)
        for (unsigned variation = 0; variation < 4; ++variation)
        {
            setup s = {0};
            backend b = {.concat = true,
                         .patch_advance = 2,
                         .multiple = variation == 1,
                         .empty = variation == 2 && i < 2,
                         .negative = variation == 2 && i == 12,
                         .upem = i == 13 ? 4 : 1,
                         .alternate_faces = true,
                         .insertion = i == 10,
                         .policy_kind = i == 9                      ? 1
                                        : i == 10 && variation == 2 ? 4
                                                                    : 0,
                         .mark_advance = i == 9 ? 50 : 0};
            CHECK(prepare(&s, i == 1 && variation == 2 ? "a\\strong{b} long" : texts[i], 0, &b,
                          variation == 3 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
            litryn_line_compose_report c;
            litryn_line_compose_view cv;
            if (i == 0 || i == 1)
                CHECK(planned(&s, &b, i + 2, 35, &c, &cv));
            else if (i == 2)
                CHECK(planned(&s, &b, 3, 35, &c, &cv));
            else if (i == 3)
                CHECK(planned(&s, &b, 6, 43, &c, &cv));
            else if (i == 4 || i == 5)
                CHECK(planned(&s, &b, i == 4 ? 8 : 12, 85, &c, &cv));
            else if (i == 11)
                CHECK(planned(&s, &b, 3, 35, &c, &cv));
            else
                CHECK(compose(&s, &b, i == 9 ? 10 : i == 10 ? 15 : 60, &c, &cv));
            size_t shapes = b.shapes;
            size_t fonts = b.fonts;
            tracking_policy p = {.stretch = 3, .shrink = 3};
            derived d = {0};
            CHECK(derive(c.result, 2, variation == 1 ? 500000 : 100000, variation ? &p : NULL, &d));
            CHECK(b.shapes == shapes && b.fonts == fonts);
            if (i < 2)
            {
                CHECK(line_at(&d.tv, 0).opportunity_count == (variation ? i : 0));
                if (i == 1 && variation == 2)
                {
                    CHECK(!left_of(&d.tv, 0).natural_advance &&
                          !right_of(&d.tv, 0).natural_advance);
                    CHECK(line_at(&d.tv, 0).applied_tracking == 3);
                }
            }
            if (i == 4 && variation == 3)
                CHECK(d.tv.opportunities[0].left_cluster == 3 &&
                      d.tv.opportunities[0].right_cluster == 2);
            if (i == 9)
                CHECK(cv.line_count == 2 && !litryn_line_compose_line_at(&cv, 1).logical_length &&
                      !line_at(&d.tv, 1).opportunity_count);
            release(&d);
            CHECK(!d.allocator.live_count);
            litryn_line_compose_destroy(c.result);
            cleanup(&s);
        }
    puts("tracking matrix: spaces/suppression, LTR/RTL/mixed, L1, generated/replacement, "
         "zero/multiple/signed glyphs, identities, forced/final");
    return true;
}

static bool failures(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a b c long", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 6, 65, &c, &cv));
    derived d = {0};
    tracking_policy p = {.stretch = 2, .shrink = 3};
    CHECK(derive(c.result, 2, 100000, &p, &d));
    litryn_tracking_destroy(d.t.result);
    d.t.result = NULL;
    CHECK(!d.allocator.live_count);
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_tracking_request q = {.expansion = d.e.result, .policy = capacity, .policy_user = &p};
    litryn_tracking_report r;
    litryn_tracking_report sentinel;
    for (unsigned mode = 1; mode <= 3; ++mode)
    {
        p.invalid = mode;
        CHECK(litryn_tracking_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(!r.result && r.outcome == LITRYN_TRACKING_INVALID_POLICY && !r.line &&
              !r.opportunity);
    }
    p.invalid = 0;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    size_t attempts = d.allocator.attempts;
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state a = {.fail_on_attempt = fail};
        r = sentinel;
        CHECK(litryn_tracking_build(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    }
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        p.fail = mode == 0;
        p.stretch = mode == 1 ? INT64_MAX : 2;
        p.shrink = mode == 2 ? INT64_MAX : 3;
        r = sentinel;
        test_allocator_state a = {0};
        CHECK(litryn_tracking_build(test_allocator_make(&a), &q, &r) ==
              (mode ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_OUT_OF_MEMORY));
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    }
    p = (tracking_policy){.stretch = 2, .shrink = 3};
    CHECK(litryn_tracking_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    litryn_tracking_destroy(r.result);
    printf("tracking failure sweep=%zu; invalid policy, operational error, stretch/shrink total "
           "overflow; detached source; retry\n",
           attempts);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

#ifdef LITRYN_TEST_MARGIN_PROTRUSION
/* The natural advances of the edges the policy was asked about, in turn: a line's left one, then
 * its right one. */
typedef struct edges_asked
{
    size_t count;
    litryn_layout_unit natural[64];
} edges_asked;

static litryn_result optical(void *user, const litryn_margin_protrusion_policy_request *q,
                             litryn_margin_protrusion_limit *out)
{
    edges_asked *asked = user;
    if (asked->count == sizeof(asked->natural) / sizeof(asked->natural[0]))
        return LITRYN_ERROR_LIMIT;
    asked->natural[asked->count++] = q->geometry.natural_advance;
    *out = (litryn_margin_protrusion_limit){.enabled = true,
                                            .amount = q->geometry.expanded_advance ? 1 : 0};
    return LITRYN_OK;
}

static bool protrusion(const derived *d, uint64_t *hash_out)
{
    uint64_t before = fingerprint(&d->tv, &d->t.work);
    edges_asked asked = {0};
    litryn_margin_protrusion_request q = {
        .tracking = d->t.result, .policy = optical, .policy_user = &asked};
    litryn_margin_protrusion_report r;
    litryn_margin_protrusion_view v;
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.result);
    CHECK(litryn_margin_protrusion_get(r.result, &v) == LITRYN_OK);
    uint64_t h = 0;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        CHECK(v.lines[i].logical_final_advance == line_at(&d->tv, i).final_advance);
        CHECK(v.lines[i].optical_advance == line_at(&d->tv, i).final_advance -
                                                v.lines[i].left_protrusion -
                                                v.lines[i].right_protrusion);
        h = hash(h, (uint64_t)v.lines[i].logical_final_advance);
        h = hash(h, (uint64_t)v.lines[i].optical_advance);
        h = hash(h, v.lines[i].left_cluster);
        h = hash(h, v.lines[i].right_cluster);
    }
    size_t at = 0;
    for (size_t i = 0; i < v.line_count; ++i)
        for (unsigned side = 0; side < 2 && v.lines[i].left_cluster != SIZE_MAX; ++side, ++at)
        {
            const size_t cluster = side ? v.lines[i].right_cluster : v.lines[i].left_cluster;
            for (size_t k = 0; k < d->tv.opportunity_count; ++k)
            {
                const litryn_tracking_opportunity *t = &d->tv.opportunities[k];
                if (cluster == t->left_cluster || cluster == t->right_cluster)
                    CHECK(asked.natural[at] == told(&d->tv, cluster).natural_advance);
            }
        }
    CHECK(at == asked.count && v.lines[v.line_count - 1].left_cluster != SIZE_MAX);
    CHECK(!line_at(&d->tv, v.line_count - 1).opportunity_count);
    litryn_margin_protrusion_destroy(r.result);
    CHECK(before == fingerprint(&d->tv, &d->t.work));
    if (hash_out)
        *hash_out = h;
    return true;
}
#endif

static bool locality_long(void)
{
    const size_t counts[] = {0, 100, 1000};
    uint64_t expected = 0;
    uint64_t optical_expected = 0;
    size_t attempts = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < counts[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        const char *target = "(target. next";
        memcpy(text + used, target, strlen(target));
        used += strlen(target);
        for (size_t i = 0; i < counts[n]; ++i)
        {
            memcpy(text + used, "\n\nother", 7);
            used += 7;
        }
        text[used] = 0;
        setup s = {0};
        CHECK(create(&s.f, text, 0));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = counts[n]};
        tq.path = &path;
        tq.path_length = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        backend b = {0};
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 9, 100, &c, &cv));
        derived d = {0};
        tracking_policy p = {.stretch = 3, .shrink = 3};
        litryn_syntax_tree_destroy(s.f.syntax);
        s.f.syntax = NULL;
        litryn_token_stream_destroy(s.f.tokens);
        s.f.tokens = NULL;
        litryn_source_destroy(s.f.source);
        s.f.source = NULL;
        CHECK(derive(c.result, 2, 100000, &p, &d));
        CHECK(line_at(&d.tv, 0).applied_tracking == 12);
        uint64_t h = fingerprint(&d.tv, &d.t.work);
        uint64_t ph = 0;
#ifdef LITRYN_TEST_MARGIN_PROTRUSION
        CHECK(protrusion(&d, &ph));
#endif
        if (!n)
        {
            expected = h;
            optical_expected = ph;
            attempts = d.allocator.attempts;
        }
        CHECK(h == expected && ph == optical_expected && attempts == d.allocator.attempts);
        printf("tracking locality=%zu allocations=%zu pairs=%zu policy=%zu fingerprint=%016llx "
               "optical=%016llx\n",
               counts[n], attempts, d.tv.opportunity_count, p.calls, (unsigned long long)h,
               (unsigned long long)ph);
        release(&d);
        CHECK(!d.allocator.live_count);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    char text[4096];
    memset(text, 'a', 2048);
    memcpy(text + 2048, " long", 6);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 2049, 23000, &c, &cv));
    derived d = {0};
    tracking_policy p = {.stretch = 2, .shrink = 2};
    CHECK(derive(c.result, 0, 10000, &p, &d));
    CHECK(line_at(&d.tv, 0).opportunity_count == 2047 && p.calls == 2047);
    CHECK(d.t.work.visual_clusters_examined == 2049 && d.t.work.suppressed_clusters_skipped == 1);
    CHECK(d.t.work.glyphs_inspected == 2048 && d.t.work.mappings_inspected == 2048);
    printf("tracking long effective=2048 visual=%zu pairs=%zu policy=%zu glyphs=%zu mappings=%zu "
           "allocations=%zu\n",
           d.t.work.visual_clusters_examined, d.tv.opportunity_count, p.calls,
           d.t.work.glyphs_inspected, d.t.work.mappings_inspected, d.allocator.attempts);
    release(&d);
    CHECK(!d.allocator.live_count);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool suppression_barrier(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "ab long", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 3, 30, &c, &cv));
    derived d = {0};
    tracking_policy p = {.stretch = 2, .shrink = 2};
    CHECK(derive(c.result, 0, 0, &p, &d));
    CHECK(d.t.work.suppressed_clusters_skipped == 1 && d.tv.opportunity_count == 1);
    litryn_tracking_destroy(d.t.result);
    d.t.result = NULL;
    /* A synthetic published visual-order authority places suppression between the
     * two retained clusters. Tracking must not invent a bridge across the gap. */
    litryn_line_compose_visual_cluster shown[8];
    CHECK(!cv.visual_clusters && cv.piece_count == 1 && cv.visual_cluster_count > 2 &&
          cv.visual_cluster_count <= sizeof(shown) / sizeof(*shown));
    for (size_t i = 0; i < cv.visual_cluster_count; ++i)
    {
        shown[i].cluster = (litryn_u32)(i == 1 ? 2 : i == 2 ? 1 : i);
    }
    litryn_line_compose_piece *piece = (litryn_line_compose_piece *)cv.pieces;
    piece->visual = shown;
    p.calls = 0;
    litryn_tracking_request q = {.expansion = d.e.result, .policy = capacity, .policy_user = &p};
    CHECK(litryn_tracking_build(litryn_allocator_system(), &q, &d.t) == LITRYN_OK && d.t.result);
    CHECK(litryn_tracking_get(d.t.result, &d.tv) == LITRYN_OK && verify(&cv, &d, true));
    CHECK(!d.tv.opportunity_count && !p.calls);
    suite = hash(suite, fingerprint(&d.tv, &d.t.work));
    piece->visual = NULL;
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("tracking suppression: suffix excluded; interior visual suppression breaks "
         "adjacency");
    return true;
}

typedef struct joined_sink
{
    litryn_typesetting_emit_fn emit;
    void *sink;
} joined_sink;

static litryn_result join_emit(void *user, const litryn_typesetting_shaper_glyph *glyphs,
                               size_t count, litryn_u32 upem, litryn_u32 capabilities)
{
    joined_sink *s = user;
    litryn_typesetting_shaper_glyph *copy = NULL;
    if (count > 8192)
        return LITRYN_ERROR_LIMIT;
    if (count &&
        litryn_allocate(litryn_allocator_system(), count * sizeof(*copy),
                        _Alignof(litryn_typesetting_shaper_glyph), (void **)&copy) != LITRYN_OK)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    for (size_t i = 0; i < count; ++i)
    {
        copy[i] = glyphs[i];
        if (i < 2)
            copy[i].cluster_start = 0;
    }
    const litryn_result r = s->emit(s->sink, copy, count, upem, capabilities);
    if (copy)
        litryn_deallocate(litryn_allocator_system(), copy, count * sizeof(*copy),
                          _Alignof(litryn_typesetting_shaper_glyph));
    return r;
}

static litryn_result joined_shape(void *user, const litryn_typesetting_shape_request *q,
                                  litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    joined_sink s = {.emit = emit, .sink = sink};
    return shape(user, q, join_emit, &s, accepted);
}

static bool provenance(void)
{
    bool insertion = false, replacement = false, mixed = false;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .insertion = true,
                     .patch_advance = 4,
                     .policy_kind = mode == 1 ? 4 : 0};
        CHECK(prepare(&s, "x a­b c d e longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_request q = request(&s, &b, 35);
        if (mode == 2)
            q.shape = joined_shape;
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        litryn_linebreak_opportunity broken;
        CHECK(litryn_linebreak_at(&s.tv, 0, 5, &broken) &&
              litryn_linebreak_at(&s.tv, 0, 9, &broken));
        litryn_line_plan_line lines[3] = {
            {.visible_end = 5, .consumed_boundary = 5, .end = LITRYN_LINEFLOW_SOFT_WRAP},
            {.logical_start = 5,
             .visible_end = 9,
             .consumed_boundary = 9,
             .end = LITRYN_LINEFLOW_SOFT_WRAP},
            {.logical_start = 9,
             .visible_end = s.text.utf8_length,
             .consumed_boundary = s.text.utf8_length,
             .end = LITRYN_LINEFLOW_PARAGRAPH_END}};
        litryn_line_plan plan = {.typesetting = s.shaped.result, .lines = lines, .line_count = 3};
        litryn_result status =
            litryn_line_compose_build_plan(litryn_allocator_system(), &q, &plan, &c);
        CHECK(status == LITRYN_OK && c.result);
        CHECK(litryn_line_compose_get(c.result, &cv) == LITRYN_OK);
        derived d = {0};
        tracking_policy p = {.stretch = 1, .shrink = 1};
        CHECK(derive(c.result, 0, 100000, &p, &d));
        for (size_t i = 0; i < d.tv.opportunity_count; ++i)
            for (unsigned side = 0; side < 2; ++side)
            {
                const litryn_tracking_cluster read = side ? right_of(&d.tv, i) : left_of(&d.tv, i);
                const litryn_tracking_cluster *cl = &read;
                if (mode == 0 && (cl->origin_mask & LITRYN_FONT_EXPANSION_INSERTION))
                {
                    insertion = true;
                    CHECK(cl->display_length == 3 && !memcmp(cl->display_utf8, "‐", 3));
                }
                if (mode == 1 && (cl->origin_mask & LITRYN_FONT_EXPANSION_REPLACEMENT))
                    replacement = true;
                if (mode == 2 && cl->origin_mask == (LITRYN_FONT_EXPANSION_ORIGINAL |
                                                     LITRYN_FONT_EXPANSION_INSERTION))
                {
                    mixed = true;
                    CHECK(cl->display_length >= 4 && !memcmp(cl->display_utf8, "‐b", 4));
                }
            }
        release(&d);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    CHECK(insertion && replacement && mixed);
    puts(
        "tracking provenance: actual inserted/replacement bytes, mixed ORIGINAL|INSERTION cluster");
    return true;
}

static bool visual_witnesses(void)
{
    const char *text[] = {"ab\\space()\\space()cd long", "אבג abc. long"};
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        setup s = {0};
        backend b = {.upem = 4};
        CHECK(prepare(&s, text[mode], 0, &b, LITRYN_TYPESETTING_RTL));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, mode ? 12 : 4, 30, &c, &cv));
        derived d = {0};
        tracking_policy p = {.stretch = 2, .shrink = 2};
        CHECK(derive(c.result, 2, 100000, &p, &d));
        if (!mode)
        {
            /* The two spaces that end the line stand at its left, at the paragraph's level (L1),
             * and part from the letters. */
            CHECK(d.tv.opportunity_count == 2);
            CHECK(d.tv.opportunities[0].left_cluster == 3 &&
                  d.tv.opportunities[0].right_cluster == 2);
            CHECK(d.tv.opportunities[1].left_cluster == 0 &&
                  d.tv.opportunities[1].right_cluster == 1);
            CHECK(left_of(&d.tv, 0).display_utf8[0] == ' ');
            CHECK(left_of(&d.tv, 0).shaping_direction != left_of(&d.tv, 0).final_direction);
        }
        else
        {
            /* Three pairs in the Hebrew word and the space after it, three in the Latin word, and
             * none where the two meet. */
            size_t reversed = 0;
            for (size_t i = 0; i < d.tv.opportunity_count; ++i)
            {
                const litryn_tracking_cluster left = left_of(&d.tv, i);
                const litryn_tracking_cluster right = right_of(&d.tv, i);
                CHECK(left.final_level == right.final_level);
                CHECK((left.logical_start > right.logical_start) == (left.final_level & 1));
                reversed += left.final_level & 1;
            }
            CHECK(d.tv.opportunity_count == 6 && reversed == 3);
        }
        release(&d);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, "a\\space()b long", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        CHECK(planned(&s, &b, 4, 40, &c, &cv));
        derived d = {0};
        tracking_policy p = {.stretch = 3, .shrink = 3};
        CHECK(derive(c.result, 2, 0, &p, &d));
        CHECK(line_at(&d.tv, 0).opportunity_count == 2);
        CHECK(right_of(&d.tv, 0).display_utf8[0] == ' ' &&
              left_of(&d.tv, 1).display_utf8[0] == ' ');
        CHECK(d.jv.lines[0].applied_adjustment == 2 && line_at(&d.tv, 0).applied_tracking == 6 &&
              line_at(&d.tv, 0).final_advance == 38 && line_at(&d.tv, 0).residual == 2);
        CHECK(right_of(&d.tv, 0).natural_advance == 10);
        release(&d);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    puts(
        "tracking visual authority: RTL explicit-space/L1 shaping identity, neighbors of one level "
        "in its order, none across a change of level");
    return true;
}

static litryn_result varied_shape(void *user, const litryn_typesetting_shape_request *q,
                                  litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    backend *b = user;
    b->upem = q->face.value == 2 ? 4 : 1;
    return shape(b, q, emit, sink, accepted);
}

static bool identities(void)
{
    setup s = {0};
    backend b = {.alternate_faces = true};
    CHECK(create(&s.f, "a\\format(font-family: \"Other\", font-size: 2em){αβ} long", 0));
    CHECK(resolve(&s.f, &s.typography));
    CHECK(itemize(&s.f, s.typography, &s.input, &s.text));
    litryn_typesetting_request q = {.itemization = s.input.result,
                                    .resolve_font = font,
                                    .font_user = &b,
                                    .shape = varied_shape,
                                    .shape_user = &b,
                                    .direction = LITRYN_TYPESETTING_LTR};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &s.shaped) == LITRYN_OK &&
          s.shaped.result);
    CHECK(test_fill_breaks(&s.shaped, &s.tv));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 6, 30, &c, &cv));
    derived d = {0};
    tracking_policy p = {.stretch = 2, .shrink = 2};
    CHECK(derive(c.result, 0, 100000, &p, &d));
    bool found = false;
    for (size_t i = 0; i < d.tv.opportunity_count; ++i)
    {
        const litryn_tracking_cluster left = left_of(&d.tv, i);
        const litryn_tracking_cluster right = right_of(&d.tv, i);
        if (left.face.value != right.face.value)
        {
            found = true;
            CHECK(left.units_per_em != right.units_per_em);
            CHECK(left.key.size.absolute.numerator != right.key.size.absolute.numerator ||
                  left.key.size.absolute.denominator != right.key.size.absolute.denominator);
            CHECK(memcmp(left.script.tag, right.script.tag, 4));
        }
    }
    CHECK(found);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("tracking identities: cross-script/font/size/UPEM physical pair");
    return true;
}

#ifdef LITRYN_TEST_HARFBUZZ
static litryn_result hb_resolve(void *user, const litryn_typesetting_font_request *q,
                                litryn_typesetting_font *out)
{
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}, .token = user};
    return LITRYN_OK;
}

static hb_bool_t hb_nominal(hb_font_t *font_object, void *data, hb_codepoint_t cp,
                            hb_codepoint_t *glyph, void *user)
{
    (void)font_object;
    (void)data;
    (void)user;
    *glyph = cp;
    return true;
}

static hb_position_t hb_advance(hb_font_t *font_object, void *data, hb_codepoint_t glyph,
                                void *user)
{
    (void)data;
    (void)glyph;
    (void)user;
    int x;
    int y;
    hb_font_get_scale(font_object, &x, &y);
    return x * 10;
}

static bool harfbuzz(void)
{
    CHECK(!strcmp(hb_version_string(), "14.5.0"));
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1);
    hb_font_t *font_object = hb_font_create(face);
    hb_font_set_scale(font_object, 123, 456);
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, hb_nominal, NULL, NULL);
    hb_font_funcs_set_glyph_h_advance_func(funcs, hb_advance, NULL, NULL);
    hb_font_set_funcs(font_object, funcs, NULL, NULL);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a b c longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_typesetting_destroy(s.shaped.result);
    litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system()};
    litryn_typesetting_request q = {.itemization = s.input.result,
                                    .resolve_font = hb_resolve,
                                    .font_user = font_object,
                                    .shape = litryn_typesetting_harfbuzz_shape,
                                    .shape_user = &ctx,
                                    .direction = LITRYN_TYPESETTING_LTR};
    litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &s.shaped) == LITRYN_OK &&
          s.shaped.result);
    CHECK(test_fill_breaks(&s.shaped, &s.tv));
    litryn_line_compose_request cq = {.typesetting = s.shaped.result,
                                      .max_inline_advance = 65,
                                      .resolve_font = hb_resolve,
                                      .font_user = font_object,
                                      .shape = litryn_typesetting_harfbuzz_shape,
                                      .shape_user = &ctx};
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &cq, &c) == LITRYN_OK && c.result);
    CHECK(litryn_line_compose_get(c.result, &cv) == LITRYN_OK);
    litryn_justification_report j;
    litryn_justification_view jv;
    CHECK(justify(c.result, 2, &j, &jv));
    uint64_t before = snapshot(&cv, &jv);
    unsigned calls = litryn_test_hb_trace.calls;
    CHECK(calls > 0);
    derived d = {0};
    tracking_policy p = {.stretch = 3, .shrink = 3};
    CHECK(derive(c.result, 2, 10000, &p, &d));
    CHECK(d.tv.opportunity_count > 0 && d.tv.adjustment_count > 0);
#ifdef LITRYN_TEST_MARGIN_PROTRUSION
    CHECK(protrusion(&d, NULL));
#endif
    release(&d);
    CHECK(calls == litryn_test_hb_trace.calls && snapshot(&cv, &jv) == before);
    int x;
    int y;
    hb_font_get_scale(font_object, &x, &y);
    CHECK(x == 123 && y == 456);
    printf("HarfBuzz 14.5.0: %u initial shapes; zero tracking/protrusion shapes; immutable "
           "glyphs/font scale\n",
           calls);
    litryn_justification_destroy(j.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    hb_font_funcs_destroy(funcs);
    hb_font_destroy(font_object);
    hb_face_destroy(face);
    return true;
}
#endif

int main(void)
{
    if (!arithmetic() || !matrix() || !failures() || !locality_long() || !suppression_barrier() ||
        !provenance() || !visual_witnesses() || !identities())
        return 1;
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz())
        return 1;
#endif
    printf("tracking fingerprint %016llx\n", (unsigned long long)suite);
    return 0;
}
