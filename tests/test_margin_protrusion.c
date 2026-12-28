#include "fixed_line_geometry_fixture.h"
#include "fragment_measure.h"
#include "margin_protrusion.h"

#ifdef LITRYN_TEST_HARFBUZZ
#include "harfbuzz_trace.h"
#include "typesetting_harfbuzz.h"
#endif

static uint64_t suite = UINT64_C(14695981039346656037);

typedef struct policy_state
{
    unsigned invalid;
    bool fail, punctuation, decline_generated;
    size_t calls;
} policy_state;

static litryn_result optical_policy(void *user, const litryn_margin_protrusion_policy_request *q,
                                    litryn_margin_protrusion_limit *out)
{
    policy_state *p = user;
    ++p->calls;
    if (p->fail)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    bool enabled = true;
    if (p->punctuation)
    {
        enabled =
            q->display_length == 1 && (q->display_utf8[0] == '.' || q->display_utf8[0] == '(');
    }
    if (p->decline_generated && (q->geometry.origin_mask & ~LITRYN_FONT_EXPANSION_ORIGINAL))
    {
        enabled = false;
    }
    *out = (litryn_margin_protrusion_limit){
        .enabled = enabled, .amount = enabled ? q->geometry.expanded_advance / 4 : 0};
    if (p->invalid == 1)
    {
        out->amount = -1;
    }
    if (p->invalid == 2)
    {
        out->enabled = false;
        out->amount = 1;
    }
    if (p->invalid == 3)
    {
        out->amount = q->geometry.expanded_advance + 1;
    }
    if (p->invalid == 4)
    {
        out->amount = q->geometry.expanded_advance;
    }
    if (p->invalid == 5)
    {
        out->amount = q->geometry.natural_advance;
    }
    return LITRYN_OK;
}

/* Opportunity i of v, read again from its composition. */
static litryn_margin_protrusion_opportunity opportunity_of(const litryn_margin_protrusion_view *v,
                                                           size_t i)
{
    litryn_margin_protrusion_opportunity o;
    if (litryn_margin_protrusion_opportunity_at(v, i, &o) != LITRYN_OK)
    {
        fprintf(stderr, "opportunity %zu unreadable\n", i);
        abort();
    }
    return o;
}

static uint64_t protrusion_fingerprint(const litryn_margin_protrusion_view *v,
                                       const litryn_margin_protrusion_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
#define PH(x) h = hash(h, (uint64_t)(x))
    PH(v->line_count);
    PH(v->opportunity_count);
    PH(v->adjustment_count);
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_margin_protrusion_line *l = &v->lines[i];
        PH(l->input_line);
        PH(l->logical_final_advance);
        PH(l->optical_advance);
        PH(l->left_protrusion);
        PH(l->right_protrusion);
        PH(l->has_left);
        PH(l->has_right);
        PH(l->has_left ? l->left_cluster : UINT64_MAX);
        PH(l->has_right ? l->right_cluster : UINT64_MAX);
        PH(l->first_opportunity);
        PH(l->opportunity_count);
        PH(l->first_adjustment);
        PH(l->adjustment_count);
    }
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_margin_protrusion_opportunity read = opportunity_of(v, i);
        const litryn_margin_protrusion_opportunity *o = &read;
        const litryn_margin_protrusion_geometry *g = &o->geometry;
        PH(o->line);
        PH(o->cluster);
        PH(o->display_start);
        PH(o->display_length);
        PH(o->enabled);
        PH(o->amount);
        PH(g->side);
        PH(g->logical_start);
        PH(g->logical_length);
        PH(g->affinity);
        PH(g->origin_mask);
        PH(g->key.family.offset);
        PH(g->key.family.length);
        PH(g->key.language.offset);
        PH(g->key.language.length);
        PH(g->key.weight);
        PH(g->key.style);
        PH(g->key.size.absolute.negative);
        PH(g->key.size.absolute.numerator);
        PH(g->key.size.absolute.denominator);
        PH(g->key.size.em.negative);
        PH(g->key.size.em.numerator);
        PH(g->key.size.em.denominator);
        PH(g->face.value);
        for (size_t k = 0; k < 4; ++k)
            PH((unsigned char)g->script.tag[k]);
        PH(g->shaping_direction);
        PH(g->final_direction);
        PH(g->final_level);
        PH(g->units_per_em);
        PH(g->design_advance);
        PH(g->natural_advance);
        PH(g->expanded_advance);
        PH(g->scale_numerator);
        PH(g->scale_denominator);
    }
    for (size_t i = 0; i < v->adjustment_count; ++i)
    {
        const litryn_margin_protrusion_adjustment *a = &v->adjustments[i];
        PH(a->line);
        PH(a->opportunity);
        PH(a->cluster);
        PH(a->side);
        PH(a->amount);
    }
    PH(w->lines);
    PH(w->nonempty_lines);
    PH(w->visual_clusters_examined);
    PH(w->suppression_adjustments_examined);
    PH(w->edge_opportunities);
    PH(w->policy_calls);
    PH(w->enabled_edges);
    PH(w->adjustments);
    PH(w->glyphs_inspected);
    PH(w->mappings_inspected);
    PH(w->suppressed_clusters_skipped);
    PH(w->left_edges);
    PH(w->right_edges);
    PH(w->expansion_adjustments_examined);
#undef PH
    return h;
}

static bool verify(const litryn_line_compose_view *c, const litryn_justification_view *j,
                   const litryn_font_expansion_view *e, const litryn_margin_protrusion_view *v)
{
    CHECK(v->line_count == c->line_count);
    litryn_linebreak_view lb;
    litryn_typesetting_view shape_view;
    CHECK(litryn_linebreak_get(c->linebreak, &lb) == LITRYN_OK);
    CHECK(litryn_typesetting_get(lb.typesetting, &shape_view) == LITRYN_OK);
    size_t aligned = 0;
    for (size_t li = 0; li < c->line_count; ++li)
    {
        const litryn_line_compose_line l_at = litryn_line_compose_line_at(c, li);
        const litryn_line_compose_line *l = &l_at;
        size_t left = SIZE_MAX;
        size_t right = SIZE_MAX;
        for (size_t vi = 0; vi < l->visual_cluster_count; ++vi)
        {
            size_t ci = c->visual_clusters[l->first_visual_cluster + vi].cluster;
            bool suppressed = false;
            for (size_t ai = 0; ai < j->lines[li].adjustment_count; ++ai)
            {
                const litryn_spacing_adjustment *a =
                    &j->adjustments[j->lines[li].first_adjustment + ai];
                suppressed |= a->kind == LITRYN_SPACING_LINE_END_SUPPRESSION && ci >= a->cluster &&
                              ci - a->cluster < a->cluster_count;
            }
            if (!suppressed && litryn_line_compose_cluster_at(c, ci).display_length)
            {
                if (left == SIZE_MAX)
                    left = ci;
                right = ci;
            }
        }
        const litryn_margin_protrusion_line *o = &v->lines[li];
        CHECK(o->first_aligned == aligned);
        const bool rtl =
            (litryn_typesetting_paragraph_at(&shape_view, l->paragraph).base_level & 1u) != 0;
        for (size_t i = 0; i < o->adjustment_count; ++i)
        {
            const litryn_margin_protrusion_adjustment a =
                litryn_margin_protrusion_adjustment_at(v, o->first_adjustment + i);
            aligned += a.amount && (j->lines[li].optical_justify ||
                                    rtl == (a.side == LITRYN_MARGIN_PROTRUSION_RIGHT));
        }
        CHECK(o->first_aligned + o->aligned == aligned);
        CHECK(o->left_cluster == left && o->right_cluster == right);
        CHECK(o->logical_final_advance == e->lines[li].final_advance);
        CHECK(o->optical_advance ==
              o->logical_final_advance - o->left_protrusion - o->right_protrusion);
        CHECK(o->opportunity_count == (left == SIZE_MAX ? 0U : 2U));
    }
    CHECK(v->aligned_count == aligned);
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_margin_protrusion_opportunity read = opportunity_of(v, i);
        const litryn_margin_protrusion_opportunity *o = &read;
        const litryn_line_compose_cluster cl_value = litryn_line_compose_cluster_at(c, o->cluster),
                                          *cl = &cl_value;
        const litryn_line_compose_run *r = &c->runs[cl->run];
        CHECK(o->geometry.shaping_direction == r->shaping_direction &&
              o->geometry.final_direction == r->direction);
        CHECK(o->geometry.final_level == r->level && o->geometry.face.value == r->face.value);
        CHECK(o->geometry.logical_start == cl->logical_start &&
              o->geometry.logical_length == cl->logical_length);
        CHECK(o->display_start == cl->display_start && o->display_length == cl->display_length);
        CHECK(o->geometry.side ==
              (i % 2 ? LITRYN_MARGIN_PROTRUSION_RIGHT : LITRYN_MARGIN_PROTRUSION_LEFT));
        int64_t sum = 0;
        for (size_t g = 0; g < cl->glyph_count; ++g)
            sum += litryn_line_compose_glyph_at(c, cl->first_glyph + g).x_advance;
        CHECK(o->geometry.design_advance == sum);
        litryn_u64 n = 1;
        litryn_u64 d = 1;
        litryn_u64 quotient;
        litryn_u64 remainder;
        for (size_t a = 0; a < e->adjustment_count; ++a)
        {
            const litryn_font_expansion_adjustment *x = &e->adjustments[a];
            if (o->cluster >= x->first_cluster && o->cluster - x->first_cluster < x->cluster_count)
            {
                n = x->scale_numerator;
                d = x->scale_denominator;
            }
        }
        CHECK(o->geometry.scale_numerator == n && o->geometry.scale_denominator == d);
        CHECK(litryn_integer_product_ratio((uint64_t)o->geometry.natural_advance, n, d, &quotient,
                                           &remainder) == LITRYN_OK);
        CHECK(o->geometry.expanded_advance == (int64_t)quotient);
    }
    return true;
}

static bool inspect(const litryn_line_compose_result *composition, int64_t cap, bool expanded,
                    unsigned mode, bool null_policy, uint64_t *fingerprint_out,
                    size_t *attempts_out, litryn_margin_protrusion_work *work)
{
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_get(composition, &cv) == LITRYN_OK);
    litryn_justification_report j;
    litryn_justification_view jv;
    CHECK(justify(composition, cap, &j, &jv));
    litryn_font_expansion_request eq = {.justification = j.result,
                                        .policy = expanded ? expansion_policy : NULL};
    litryn_font_expansion_report er;
    litryn_font_expansion_view ev;
    CHECK(litryn_font_expansion_build(litryn_allocator_system(), &eq, &er) == LITRYN_OK &&
          er.result);
    CHECK(litryn_font_expansion_get(er.result, &ev) == LITRYN_OK);
    uint64_t before = snapshot(&cv, &jv);
    uint64_t ebefore = expansion_snapshot(&ev);
    policy_state p = {.punctuation = mode == 1, .decline_generated = mode == 2};
    litryn_tracking_report tr;
    litryn_tracking_request tq = {.expansion = er.result};
    CHECK(litryn_tracking_build(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    litryn_margin_protrusion_request q = {
        .tracking = tr.result, .policy = null_policy ? NULL : optical_policy, .policy_user = &p};
    test_allocator_state a = {0};
    litryn_margin_protrusion_report r;
    litryn_margin_protrusion_view v;
    CHECK(litryn_margin_protrusion_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_margin_protrusion_get(r.result, &v) == LITRYN_OK && verify(&cv, &jv, &ev, &v));
    CHECK(snapshot(&cv, &jv) == before && expansion_snapshot(&ev) == ebefore);
    CHECK(p.calls == (null_policy ? 0 : v.opportunity_count));
    if (null_policy)
        CHECK(v.adjustment_count == 0);
    uint64_t h = protrusion_fingerprint(&v, &r.work);
    suite = hash(suite, h);
    if (fingerprint_out)
        *fingerprint_out = h;
    if (attempts_out)
        *attempts_out = a.attempts;
    if (work)
        *work = r.work;
    litryn_margin_protrusion_destroy(r.result);
    CHECK(a.live_count == 0);
    litryn_tracking_destroy(tr.result);
    litryn_font_expansion_destroy(er.result);
    litryn_justification_destroy(j.result);
    return true;
}

static bool cases(void)
{
    const char *text[] = {"(text.",
                          ".",
                          "a b c longlonglong",
                          "ab\\space()cd",
                          "אבג.",
                          "אבג abc.",
                          "ab\\newline()cd",
                          "ab\u2028cd",
                          "a­b c d eeeeeeee",
                          "a­",
                          "ab c",
                          "",
                          "a\\strong{b}c.",
                          "ab \\strong{ }cd",
                          "\\format(font-family: \"Other\", font-size: 2em){ab.} cd"};
    for (size_t i = 0; i < sizeof(text) / sizeof(text[0]); ++i)
        for (unsigned variation = 0; variation < 3; ++variation)
        {
            setup s = {0};
            backend b = {.concat = true,
                         .patch_advance = 2,
                         .insertion = i == 8 || i == 9,
                         .policy_kind = i == 8 && variation == 2 ? 4 : 0,
                         .multiple = variation == 1,
                         .zero = i == 10 && variation == 2,
                         .negative = i == 12 && variation == 2,
                         .upem = i == 14 ? 4 : 1,
                         .alternate_faces = true};
            CHECK(prepare(&s, text[i], 0, &b,
                          variation == 2 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
            litryn_line_compose_report c;
            litryn_line_compose_view cv;
            if (i == 2)
                CHECK(planned(&s, &b, 6, variation == 2 ? 43 : 65, &c, &cv));
            else if (i == 3)
                CHECK(planned(&s, &b, 3, 35, &c, &cv));
            else
                CHECK(compose(&s, &b, i == 8 || i == 9 ? 15 : 1000, &c, &cv));
            size_t shapes = b.shapes;
            size_t fonts = b.fonts;
            CHECK(inspect(c.result, i == 3 ? 100 : 2, true, (unsigned)(i % 3), variation == 1, NULL,
                          NULL, NULL));
            CHECK(shapes == b.shapes && fonts == b.fonts);
            litryn_line_compose_destroy(c.result);
            cleanup(&s);
        }
    puts("protrusion matrix: LTR/RTL/mixed, final/forced, SHY, zero/multiple glyphs, spaces, "
         "identities");
    return true;
}

static bool failures(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, ".", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &c, &cv));
    litryn_justification_report j;
    litryn_justification_view jv;
    CHECK(justify(c.result, 0, &j, &jv));
    litryn_font_expansion_request eq = {.justification = j.result};
    litryn_font_expansion_report er;
    CHECK(litryn_font_expansion_build(litryn_allocator_system(), &eq, &er) == LITRYN_OK &&
          er.result);
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    policy_state p = {0};
    litryn_tracking_report tr;
    litryn_tracking_request tq = {.expansion = er.result};
    CHECK(litryn_tracking_build(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    litryn_margin_protrusion_request q = {
        .tracking = tr.result, .policy = optical_policy, .policy_user = &p};
    for (unsigned mode = 1; mode <= 4; ++mode)
    {
        litryn_margin_protrusion_report r;
        p.invalid = mode;
        CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(!r.result && r.outcome == LITRYN_MARGIN_PROTRUSION_INVALID_POLICY);
    }
    p.invalid = 0;
    test_allocator_state a = {0};
    litryn_margin_protrusion_report r;
    litryn_margin_protrusion_report sentinel;
    CHECK(litryn_margin_protrusion_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    size_t attempts = a.attempts;
    litryn_margin_protrusion_destroy(r.result);
    CHECK(!a.live_count);
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (size_t fail = 0; fail < attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail + 1};
        r = sentinel;
        CHECK(litryn_margin_protrusion_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    }
    p.fail = true;
    r = sentinel;
    a = (test_allocator_state){0};
    CHECK(litryn_margin_protrusion_build(test_allocator_make(&a), &q, &r) ==
          LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    p.fail = false;
    CHECK(litryn_margin_protrusion_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    litryn_margin_protrusion_destroy(r.result);
    CHECK(!a.live_count);
    printf("protrusion failure sweep=%zu; source detached; invalid edges/combined; operational "
           "retry\n",
           attempts);
    litryn_tracking_destroy(tr.result);
    litryn_font_expansion_destroy(er.result);
    litryn_justification_destroy(j.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

typedef struct derived
{
    litryn_justification_report j;
    litryn_justification_view jv;
    litryn_font_expansion_report e;
    litryn_font_expansion_view ev;
    litryn_tracking_report t;
    litryn_margin_protrusion_report p;
    litryn_margin_protrusion_view pv;
} derived;

static bool derive(const litryn_line_compose_result *c, int64_t cap, bool expand,
                   policy_state *policy, derived *d)
{
    CHECK(justify(c, cap, &d->j, &d->jv));
    litryn_font_expansion_request eq = {.justification = d->j.result,
                                        .policy = expand ? expansion_policy : NULL};
    CHECK(litryn_font_expansion_build(litryn_allocator_system(), &eq, &d->e) == LITRYN_OK &&
          d->e.result);
    CHECK(litryn_font_expansion_get(d->e.result, &d->ev) == LITRYN_OK);
    litryn_tracking_request tq = {.expansion = d->e.result};
    CHECK(litryn_tracking_build(litryn_allocator_system(), &tq, &d->t) == LITRYN_OK && d->t.result);
    litryn_margin_protrusion_request pq = {
        .tracking = d->t.result, .policy = optical_policy, .policy_user = policy};
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &pq, &d->p) == LITRYN_OK &&
          d->p.result);
    CHECK(litryn_margin_protrusion_get(d->p.result, &d->pv) == LITRYN_OK);
    suite = hash(suite, protrusion_fingerprint(&d->pv, &d->p.work));
    return true;
}

static void release(derived *d)
{
    litryn_margin_protrusion_destroy(d->p.result);
    litryn_tracking_destroy(d->t.result);
    litryn_font_expansion_destroy(d->e.result);
    litryn_justification_destroy(d->j.result);
}

static bool edge_witnesses(void)
{
    const char *texts[] = {"(text.",
                           ".",
                           "אבג.",
                           "אבג abc.",
                           "ab\\space()cd",
                           "a b c longlonglong",
                           "ab­",
                           "a­b c d eeeeeeee",
                           "a­b c d eeeeeeee",
                           "ab c",
                           "ab \\strong{ }cd"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); ++i)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 2,
                     .insertion = i == 7,
                     .policy_kind = i == 6   ? 1
                                    : i == 8 ? 4
                                             : 0,
                     .mark_advance = i == 6 ? 50 : 0,
                     .empty = i == 9,
                     .upem = i == 4 ? 4 : 1};
        CHECK(prepare(&s, texts[i], 0, &b,
                      i >= 2 && i <= 4 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        if (i == 4)
            CHECK(planned(&s, &b, 3, 9, &c, &cv));
        else if (i == 5)
            CHECK(planned(&s, &b, 6, 43, &c, &cv));
        else if (i == 10)
            CHECK(planned(&s, &b, 3, 30, &c, &cv));
        else
            CHECK(compose(&s, &b, i == 6 ? 10 : i == 7 || i == 8 ? 15 : 1000, &c, &cv));
        policy_state p = {.punctuation = i == 0};
        derived d = {0};
        CHECK(derive(c.result, i == 4 ? 0 : 2, true, &p, &d));
        CHECK(verify(&cv, &d.jv, &d.ev, &d.pv));
        const litryn_margin_protrusion_line *l = &d.pv.lines[0];
        if (i == 0)
            CHECK(l->left_cluster == 0 && l->right_cluster == 5 && l->left_protrusion == 2 &&
                  l->right_protrusion == 2 && l->optical_advance == 56);
        if (i == 1)
            CHECK(l->left_cluster == 0 && l->right_cluster == 0 && d.pv.opportunity_count == 2 &&
                  p.calls == 2 && l->optical_advance == 6);
        if (i == 2)
            CHECK(l->left_cluster == 3 && l->right_cluster == 0);
        if (i == 3)
            CHECK(l->left_cluster == 7 && l->right_cluster == 0);
        if (i == 4)
        {
            CHECK(l->left_cluster == 2 && l->right_cluster == 1);
            const litryn_margin_protrusion_opportunity first = opportunity_of(&d.pv, 0);
            const litryn_margin_protrusion_geometry *g = &first.geometry;
            CHECK(cv.display_utf8[first.display_start] == ' ');
            CHECK(g->shaping_direction != g->final_direction && g->natural_advance == 2);
            CHECK(g->scale_numerator == 9 && g->scale_denominator == 8 && g->expanded_advance == 2);
        }
        if (i == 5)
        {
            CHECK(l->right_cluster == 4 && d.p.work.suppressed_clusters_skipped == 1);
            CHECK(opportunity_of(&d.pv, 0).geometry.scale_numerator == 47 &&
                  opportunity_of(&d.pv, 0).geometry.scale_denominator == 50);
            CHECK(opportunity_of(&d.pv, 0).geometry.expanded_advance == 9);
            p.invalid = 5;
            litryn_margin_protrusion_report bad;
            litryn_margin_protrusion_request q = {
                .tracking = d.t.result, .policy = optical_policy, .policy_user = &p};
            CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &q, &bad) ==
                      LITRYN_OK &&
                  !bad.result && bad.outcome == LITRYN_MARGIN_PROTRUSION_INVALID_POLICY);
        }
        if (i == 6)
        {
            CHECK(cv.line_count == 2 && !litryn_line_compose_line_at(&cv, 1).logical_length &&
                  litryn_line_compose_line_at(&cv, 1).display_length == 3);
            CHECK(d.pv.lines[1].has_left && d.pv.lines[1].has_right &&
                  d.pv.lines[1].opportunity_count == 2);
            CHECK(opportunity_of(&d.pv, 2).geometry.origin_mask == LITRYN_FONT_EXPANSION_INSERTION);
            CHECK(opportunity_of(&d.pv, 2).display_length == 3 &&
                  !memcmp(cv.display_utf8 + opportunity_of(&d.pv, 2).display_start, "‐", 3));
        }
        if (i == 7 || i == 8)
        {
            litryn_u32 bit =
                i == 7 ? LITRYN_FONT_EXPANSION_INSERTION : LITRYN_FONT_EXPANSION_REPLACEMENT;
            size_t oi = i == 7 ? 2 : 1;
            CHECK(opportunity_of(&d.pv, oi).geometry.origin_mask & bit);
            CHECK(opportunity_of(&d.pv, oi).enabled);
        }
        if (i == 9)
        {
            CHECK(d.p.work.glyphs_inspected == 0 && p.calls == 2 && !d.pv.adjustment_count);
        }
        if (i == 10)
        {
            CHECK(l->right_cluster == 1 && d.p.work.suppressed_clusters_skipped == 1);
        }
        release(&d);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    puts("protrusion explicit edges: punctuation, RTL/mixed, L1 direction, 47/50 contraction, "
         "terminal insertion, suppression ranges");
    return true;
}

static bool locality_long(void)
{
    const size_t counts[] = {0, 100, 1000};
    uint64_t expected = 0;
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
        CHECK(planned(&s, &b, 9, 88, &c, &cv));
        uint64_t h;
        size_t a;
        litryn_margin_protrusion_work w;
        CHECK(inspect(c.result, 2, true, 1, false, &h, &a, &w));
        if (!n)
        {
            expected = h;
            attempts = a;
        }
        CHECK(h == expected && a == attempts);
        printf(
            "protrusion locality=%zu allocations=%zu policy=%zu visual=%zu fingerprint=%016llx\n",
            counts[n], a, w.policy_calls, w.visual_clusters_examined, (unsigned long long)h);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    char text[8192];
    size_t used = 0;
    for (size_t i = 0; i < 1024; ++i)
    {
        memcpy(text + used, "a ", 2);
        used += 2;
    }
    memcpy(text + used, "אב.", 6);
    used += 5;
    text[used] = 0;
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100000, &c, &cv));
    litryn_margin_protrusion_work w;
    CHECK(inspect(c.result, 2, true, 0, false, NULL, NULL, &w));
    CHECK(w.lines == 1 && w.edge_opportunities == 2 && w.visual_clusters_examined == 2 &&
          w.policy_calls == 2 && w.glyphs_inspected == 2);
    printf("protrusion long clusters=%zu visual=%zu policy=%zu glyphs=%zu mappings=%zu\n",
           cv.cluster_count, w.visual_clusters_examined, w.policy_calls, w.glyphs_inspected,
           w.mappings_inspected);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool corrupted_bounds(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\\strong{b}c long", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 4, 40, &c, &cv));
    policy_state p = {0};
    derived d = {0};
    CHECK(derive(c.result, 0, true, &p, &d));
    CHECK(d.ev.adjustment_count >= 2);
    /* Deliberate corruption of test-owned lower storage, restored immediately.
     * Production never writes these arrays. */
    litryn_font_expansion_adjustment *a = (litryn_font_expansion_adjustment *)d.ev.adjustments;
    litryn_font_expansion_adjustment original = a[1];
    a[1].first_cluster = a[0].first_cluster;
    litryn_margin_protrusion_request q = {
        .tracking = d.t.result, .policy = optical_policy, .policy_user = &p};
    litryn_margin_protrusion_report sentinel;
    litryn_margin_protrusion_report r;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    r = sentinel;
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&r, &sentinel, sizeof(r)));
    a[1] = original;
    original = a[0];
    a[0].scale_numerator = UINT64_MAX;
    a[0].scale_denominator = 1;
    r = sentinel;
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_LIMIT &&
          !memcmp(&r, &sentinel, sizeof(r)));
    a[0] = original;
    a[0].scale_denominator = 0;
    r = sentinel;
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&r, &sentinel, sizeof(r)));
    a[0] = original;
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    /* Valid huge one-cluster line: each independent side fits, but their sum overflows. */
    CHECK(create(&s.f, ".", 0));
    litryn_typography_request tq = request_for(&s.f);
    tq.baseline.font_size.absolute.numerator = UINT64_C(150000000);
    tq.baseline.font_size.absolute.denominator = 1;
    litryn_typography_resolution tr;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    s.typography = tr.result;
    b = (backend){0};
    CHECK(finish(&s, &b, LITRYN_TYPESETTING_LTR));
    CHECK(compose(&s, &b, INT64_MAX, &c, &cv));
    p = (policy_state){0};
    d = (derived){0};
    CHECK(derive(c.result, 0, false, &p, &d));
    p.invalid = 4;
    q.tracking = d.t.result;
    r = sentinel;
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_LIMIT &&
          !memcmp(&r, &sentinel, sizeof(r)));
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("protrusion bounds: overlapping scales, zero denominator, expanded product and combined "
         "allowance overflow");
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
    litryn_typesetting_shaper_glyph copy[8192];
    if (count > 8192)
        return LITRYN_ERROR_LIMIT;
    for (size_t i = 0; i < count; ++i)
    {
        copy[i] = glyphs[i];
        copy[i].cluster_start = 0;
    }
    return s->emit(s->sink, copy, count, upem, capabilities);
}

static litryn_result joined_shape(void *user, const litryn_typesetting_shape_request *q,
                                  litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    joined_sink s = {.emit = emit, .sink = sink};
    return shape(user, q, join_emit, &s, accepted);
}

static bool mixed_origin(void)
{
    setup s = {0};
    backend b = {.concat = true, .insertion = true, .patch_advance = 4};
    CHECK(prepare(&s, "a­b", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_request q = request(&s, &b, 10);
    q.shape = joined_shape;
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &q, &c) == LITRYN_OK && c.result);
    CHECK(litryn_line_compose_get(c.result, &cv) == LITRYN_OK);
    policy_state p = {0};
    derived d = {0};
    CHECK(derive(c.result, 0, false, &p, &d));
    bool mixed = false;
    for (size_t i = 0; i < d.pv.opportunity_count; ++i)
    {
        const litryn_margin_protrusion_opportunity read = opportunity_of(&d.pv, i);
        const litryn_margin_protrusion_opportunity *o = &read;
        if (o->geometry.origin_mask ==
            (LITRYN_FONT_EXPANSION_ORIGINAL | LITRYN_FONT_EXPANSION_INSERTION))
        {
            mixed = true;
            CHECK(o->display_length == 4 && !memcmp(cv.display_utf8 + o->display_start, "‐b", 4));
        }
    }
    CHECK(mixed);
    release(&d);
    CHECK(inspect(c.result, 0, false, 2, false, NULL, NULL, NULL));
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("protrusion mixed-origin cluster: actual inserted mark + original bytes; union mask");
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
    litryn_linebreak_destroy(s.breaks.result);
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
    CHECK(litryn_typesetting_get(s.shaped.result, &s.tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &s.breaks) ==
          LITRYN_OK);
    CHECK(litryn_linebreak_get(s.breaks.result, &s.bv) == LITRYN_OK);
    litryn_line_compose_request cq = {.linebreak = s.breaks.result,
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
    CHECK(inspect(c.result, 2, true, 0, false, NULL, NULL, NULL));
    CHECK(calls == litryn_test_hb_trace.calls && snapshot(&cv, &jv) == before);
    int x;
    int y;
    hb_font_get_scale(font_object, &x, &y);
    CHECK(x == 123 && y == 456);
    printf(
        "HarfBuzz 14.5.0: %u initial shapes; zero protrusion shapes; immutable glyphs/font scale\n",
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
    if (!cases() || !failures() || !edge_witnesses() || !locality_long() || !corrupted_bounds() ||
        !mixed_origin())
        return 1;
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz())
        return 1;
#endif
    printf("margin protrusion fingerprint=%016llx\n", (unsigned long long)suite);
    return 0;
}
