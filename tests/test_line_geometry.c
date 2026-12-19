#include "fixed_line_geometry_fixture.h"
#include "line_geometry.h"
#ifdef LITRYN_TEST_HARFBUZZ
#include "harfbuzz_trace.h"
#include "typesetting_harfbuzz.h"
#endif
static uint64_t suite = UINT64_C(14695981039346656037);

typedef struct metrics_state
{
    size_t metrics, struts;
    unsigned invalid;
    bool fail_metrics, fail_strut;
    int64_t above, below;
} metrics_state;

static litryn_result metrics(void *user, const litryn_line_geometry_font_metrics_request *q,
                             litryn_line_geometry_font_metrics *out)
{
    metrics_state *s = user;
    ++s->metrics;
    if (s->fail_metrics)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    *out = (litryn_line_geometry_font_metrics){.ascent = q->face.value == 2 ? 2 : 8,
                                               .descent = q->face.value == 2 ? 9 : 3};
    if (s->invalid == 1)
    {
        out->ascent = -1;
    }
    if (s->invalid == 2)
    {
        out->descent = -1;
    }
    if (s->invalid == 6)
    {
        out->ascent = INT64_MAX;
    }
    return LITRYN_OK;
}

static litryn_result strut(void *user, const litryn_line_geometry_strut_request *q,
                           litryn_line_geometry_strut *out)
{
    metrics_state *s = user;
    (void)q;
    ++s->struts;
    if (s->fail_strut)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    *out = (litryn_line_geometry_strut){.above_baseline = s->above, .below_baseline = s->below};
    if (s->invalid == 3)
    {
        out->above_baseline = -1;
    }
    if (s->invalid == 4)
    {
        out->below_baseline = -1;
    }
    if (s->invalid == 5)
    {
        *out = (litryn_line_geometry_strut){0};
    }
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
    litryn_margin_protrusion_report p;
    litryn_margin_protrusion_view pv;
} derived;

static litryn_result track(void *user, const litryn_tracking_policy_request *q,
                           litryn_tracking_capacity *out)
{
    (void)user;
    (void)q;
    *out = (litryn_tracking_capacity){.adjustable = true, .stretch = 2, .shrink = 2};
    return LITRYN_OK;
}

static litryn_result optical(void *user, const litryn_margin_protrusion_policy_request *q,
                             litryn_margin_protrusion_limit *out)
{
    (void)user;
    *out = (litryn_margin_protrusion_limit){.enabled = true,
                                            .amount = q->geometry.expanded_advance / 8};
    return LITRYN_OK;
}

static bool derive(const litryn_line_compose_result *c, bool adjusted, derived *d)
{
    CHECK(justify(c, adjusted ? 2 : 0, &d->j, &d->jv));
    litryn_font_expansion_request e = {.justification = d->j.result,
                                       .policy = adjusted ? expansion_policy : NULL};
    CHECK(litryn_font_expansion_build(litryn_allocator_system(), &e, &d->e) == LITRYN_OK &&
          d->e.result);
    CHECK(litryn_font_expansion_get(d->e.result, &d->ev) == LITRYN_OK);
    litryn_tracking_request t = {.expansion = d->e.result, .policy = adjusted ? track : NULL};
    CHECK(litryn_tracking_build(litryn_allocator_system(), &t, &d->t) == LITRYN_OK && d->t.result);
    CHECK(litryn_tracking_get(d->t.result, &d->tv) == LITRYN_OK);
    litryn_margin_protrusion_request p = {.tracking = d->t.result,
                                          .policy = adjusted ? optical : NULL};
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &p, &d->p) == LITRYN_OK &&
          d->p.result);
    CHECK(litryn_margin_protrusion_get(d->p.result, &d->pv) == LITRYN_OK);
    return true;
}

static void release(derived *d)
{
    litryn_margin_protrusion_destroy(d->p.result);
    litryn_tracking_destroy(d->t.result);
    litryn_font_expansion_destroy(d->e.result);
    litryn_justification_destroy(d->j.result);
}

static uint64_t lower_snapshot(const litryn_line_compose_view *c, const derived *d)
{
    uint64_t h = hash(snapshot(c, &d->jv), expansion_snapshot(&d->ev));
#define S(v, field, count) h = bytes(h, (v).field, (v).count * sizeof(*(v).field))
    S(d->tv, lines, line_count);
    S(d->tv, opportunities, opportunity_count);
    S(d->tv, adjustments, adjustment_count);
    S(d->pv, lines, line_count);
    S(d->pv, adjustments, adjustment_count);
#undef S
    return h;
}

/* The composition's first run of line `line` in measurement fragment `fragment`: what its
 * fragment's face, key, script and direction are. */
static const litryn_line_compose_run *fragment_run(const litryn_line_geometry_view *v, size_t line,
                                                   size_t fragment)
{
    litryn_margin_protrusion_view p;
    litryn_tracking_view t;
    litryn_font_expansion_view e;
    litryn_justification_view j;
    litryn_line_compose_view c;
    if (litryn_margin_protrusion_get(v->protrusion, &p) != LITRYN_OK ||
        litryn_tracking_get(p.tracking, &t) != LITRYN_OK ||
        litryn_font_expansion_get(t.expansion, &e) != LITRYN_OK ||
        litryn_justification_get(e.justification, &j) != LITRYN_OK ||
        litryn_line_compose_get(j.composition, &c) != LITRYN_OK || line >= c.line_count)
    {
        return NULL;
    }
    for (size_t r = litryn_line_compose_line_at(&c, line).first_run;
         r < litryn_line_compose_line_at(&c, line).first_run +
                 litryn_line_compose_line_at(&c, line).run_count;
         ++r)
    {
        const litryn_line_compose_run_ref ref = litryn_line_compose_run_at(&c, r);
        if (ref.measurement_fragment == fragment)
        {
            return ref.record;
        }
    }
    return NULL;
}

static uint64_t fingerprint(const litryn_line_geometry_view *v, const litryn_line_geometry_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
#define H(x) h = hash(h, (uint64_t)(x))
    H(v->paragraph_count);
    H(v->line_count);
    H(v->fragment_count);
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_line_geometry_paragraph *p = &v->paragraphs[i];
        H(p->input_paragraph);
        H(p->first_line);
        H(p->line_count);
        H(p->block_extent);
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_line_geometry_line *l = &v->lines[i];
        H(l->input_line);
        H(l->paragraph);
        H(l->logical_inline_advance);
        H(l->optical_inline_advance);
        H(l->left_protrusion);
        H(l->right_protrusion);
        H(l->strut_above);
        H(l->strut_below);
        H(l->content_ascent);
        H(l->content_descent);
        H(l->above_baseline);
        H(l->below_baseline);
        H(l->block_start);
        H(l->baseline);
        H(l->block_end);
        H(l->first_fragment);
        H(l->fragment_count);
    }
    for (size_t i = 0; i < v->fragment_count; ++i)
    {
        const litryn_line_geometry_fragment *f = &v->fragments[i];
        H(f->line);
        H(f->measurement_fragment);
        /* Its run's identity, which the composition holds for it. */
        const litryn_line_compose_run *r = fragment_run(v, f->line, f->measurement_fragment);
        if (!r)
        {
            return 0;
        }
        H(r->key.family.offset);
        H(r->key.family.length);
        H(r->key.language.offset);
        H(r->key.language.length);
        H(r->key.weight);
        H(r->key.style);
        H(r->key.size.absolute.negative);
        H(r->key.size.absolute.numerator);
        H(r->key.size.absolute.denominator);
        H(r->key.size.em.negative);
        H(r->key.size.em.numerator);
        H(r->key.size.em.denominator);
        H(r->face.value);
        for (size_t k = 0; k < 4; ++k)
        {
            H((unsigned char)r->script.tag[k]);
        }
        H(r->shaping_direction);
        H(r->units_per_em);
        H(f->design_ascent);
        H(f->design_descent);
        H(f->ascent);
        H(f->descent);
    }
    H(w->paragraphs);
    H(w->lines);
    H(w->strut_calls);
    H(w->metric_calls);
    H(w->metrics_reused);
    H(w->measurement_fragments);
    H(w->final_runs_examined);
    H(w->empty_lines);
    H(w->display_only_lines);
    H(w->strut_dominant_lines);
    H(w->content_ascent_dominant);
    H(w->content_descent_dominant);
    H(w->peak_fragments_per_line);
#undef H
    return h;
}

/* Independent per-line oracle deliberately inspects every final run (including
 * repeated L1 identities) and combines maxima, rather than grouping fragments. */
static bool verify(const litryn_line_compose_view *c, const derived *d,
                   const litryn_line_geometry_view *v, const litryn_line_geometry_work *w)
{
    CHECK(v->protrusion == d->p.result && v->line_count == c->line_count &&
          v->paragraph_count == c->paragraph_count);
    CHECK(w->metric_calls + w->metrics_reused == v->fragment_count &&
          w->strut_calls == v->paragraph_count && w->final_runs_examined == c->run_count);
    for (size_t p = 0; p < v->paragraph_count; ++p)
    {
        const litryn_line_geometry_paragraph *gp = &v->paragraphs[p];
        int64_t cursor = 0;
        for (size_t i = gp->first_line; i < gp->first_line + gp->line_count; ++i)
        {
            const litryn_line_geometry_line *l = &v->lines[i];
            int64_t above = 0;
            int64_t below = 0;
            for (size_t r = litryn_line_compose_line_at(c, i).first_run;
                 r < litryn_line_compose_line_at(c, i).first_run +
                         litryn_line_compose_line_at(c, i).run_count;
                 ++r)
            {
                const litryn_line_compose_run *run = &c->runs[r];
                int64_t size;
                int64_t a;
                int64_t z;
                CHECK(litryn_layout_from_length(run->key.size, &size) == LITRYN_OK);
                CHECK(litryn_layout_scale_advance(run->face.value == 2 ? 2 : 8, size,
                                                  run->units_per_em, &a) == LITRYN_OK);
                CHECK(litryn_layout_scale_advance(run->face.value == 2 ? 9 : 3, size,
                                                  run->units_per_em, &z) == LITRYN_OK);
                if (a > above)
                {
                    above = a;
                }
                if (z > below)
                {
                    below = z;
                }
            }
            CHECK(l->content_ascent == above && l->content_descent == below);
            if (above < l->strut_above)
            {
                above = l->strut_above;
            }
            if (below < l->strut_below)
            {
                below = l->strut_below;
            }
            CHECK(l->above_baseline == above && l->below_baseline == below);
            metrics_state measured_metrics = {0};
            litryn_line_geometry_measure_request mq = {
                .composition = c,
                .line = i,
                .strut = {.above_baseline = l->strut_above, .below_baseline = l->strut_below},
                .font_metrics = metrics,
                .font_metrics_user = &measured_metrics};
            litryn_line_geometry_measurement measurement;
            CHECK(litryn_line_geometry_measure(&mq, &measurement) == LITRYN_OK &&
                  measurement.outcome == LITRYN_LINE_GEOMETRY_READY);
            CHECK(measurement.line.above_baseline == above &&
                  measurement.line.below_baseline == below && measurement.line.block_start == 0 &&
                  measurement.line.baseline == above &&
                  measurement.line.block_end == above + below && measurement.line.input_line == i &&
                  measurement.line.fragment_count == l->fragment_count &&
                  measurement.work.metric_calls + measurement.work.metrics_reused ==
                      l->fragment_count &&
                  measured_metrics.metrics == measurement.work.metric_calls &&
                  !measurement.work.strut_calls);
            CHECK(l->block_start == cursor && l->baseline == cursor + above &&
                  l->block_end == cursor + above + below);
            CHECK(l->block_end > l->block_start);
            CHECK(l->logical_inline_advance == d->pv.lines[i].logical_final_advance &&
                  l->optical_inline_advance == d->pv.lines[i].optical_advance);
            cursor = l->block_end;
        }
        CHECK(cursor == gp->block_extent);
    }
    return true;
}

static bool inspect(const litryn_line_compose_result *c, const litryn_line_compose_view *cv,
                    bool adjusted, uint64_t *value, size_t *allocations,
                    litryn_line_geometry_work *work)
{
    derived d = {0};
    CHECK(derive(c, adjusted, &d));
    uint64_t before = lower_snapshot(cv, &d);
    metrics_state m = {.above = 5, .below = 2};
    litryn_line_geometry_request q = {.protrusion = d.p.result,
                                      .font_metrics = metrics,
                                      .font_metrics_user = &m,
                                      .strut = strut,
                                      .strut_user = &m};
    test_allocator_state a = {0};
    litryn_line_geometry_report r;
    litryn_line_geometry_view v;
    CHECK(litryn_line_geometry_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK);
    CHECK(verify(cv, &d, &v, &r.work));
    CHECK(m.metrics == r.work.metric_calls && m.struts == r.work.strut_calls);
    uint64_t h = fingerprint(&v, &r.work);
    suite = hash(suite, h);
    if (value)
    {
        *value = h;
    }
    if (allocations)
    {
        *allocations = a.attempts;
    }
    if (work)
    {
        *work = r.work;
    }
    litryn_line_geometry_destroy(r.result);
    CHECK(!a.live_count && before == lower_snapshot(cv, &d));
    release(&d);
    return true;
}

static bool cases(void)
{
    const char *texts[] = {"a b c longlonglong",
                           "\\newline()",
                           "\\newline()\\newline()",
                           "ab\\newline()\\newline()cd\\newline()",
                           "a\u2028b",
                           "אבג abc def",
                           "אבג דהו",
                           "a b \\format(font-family: \"Other\", font-size: 2em){c d} e",
                           "ab­",
                           "a­b c d eeeeeeee",
                           "a­b c d eeeeeeee",
                           "ab cd",
                           "a\n\nb\n\n\\newline()"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .alternate_faces = true,
                     .patch_advance = 2,
                     .insertion = i == 9,
                     .policy_kind = i == 8    ? 1U
                                    : i == 10 ? 4U
                                              : 0U,
                     .mark_advance = i == 8 ? 50 : 0,
                     .empty = i == 11};
        CHECK(prepare(&s, texts[i], 0, &b,
                      i == 5 || i == 6 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view cv;
        if (i == 0)
        {
            CHECK(planned(&s, &b, 6, 63, &c, &cv));
        }
        else
        {
            CHECK(compose(&s, &b, i == 8 ? 10 : i == 9 || i == 10 ? 15 : 75, &c, &cv));
        }
        litryn_syntax_tree_destroy(s.f.syntax);
        s.f.syntax = NULL;
        litryn_token_stream_destroy(s.f.tokens);
        s.f.tokens = NULL;
        litryn_source_destroy(s.f.source);
        s.f.source = NULL;
        size_t shapes = b.shapes;
        litryn_line_geometry_work w;
        CHECK(inspect(c.result, &cv, true, NULL, NULL, &w));
        CHECK(b.shapes == shapes);
        if (i == 1 || i == 2)
        {
            CHECK(w.empty_lines > 0);
        }
        if (i == 8)
        {
            CHECK(w.display_only_lines > 0);
        }
        if (i == 11)
        {
            CHECK(cv.glyph_count == 0 && w.metric_calls > 0 && w.content_ascent_dominant > 0);
        }
        printf("geometry case=%zu paragraphs=%zu lines=%zu fragments=%zu runs=%zu empty=%zu "
               "display-only=%zu\n",
               i, w.paragraphs, w.lines, w.measurement_fragments, w.final_runs_examined,
               w.empty_lines, w.display_only_lines);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    return true;
}

static bool failures(void)
{
    setup s = {0};
    backend b = {.alternate_faces = true};
    CHECK(
        prepare(&s, "a \\format(font-size: 2em){b} c\\newline()d", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &c, &cv));
    derived d = {0};
    CHECK(derive(c.result, false, &d));
    metrics_state m = {.above = 5, .below = 2};
    litryn_line_geometry_request q = {.protrusion = d.p.result,
                                      .font_metrics = metrics,
                                      .font_metrics_user = &m,
                                      .strut = strut,
                                      .strut_user = &m};
    litryn_line_geometry_report r;
    litryn_line_geometry_report sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (unsigned i = 1; i <= 5; ++i)
    {
        m.invalid = i;
        CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              !r.result);
        CHECK(r.outcome ==
              (i < 3 ? LITRYN_LINE_GEOMETRY_INVALID_METRICS : LITRYN_LINE_GEOMETRY_INVALID_STRUT));
        CHECK(r.paragraph == 0 && (i >= 3 || r.line == 0));
    }
    m.invalid = 0;
    test_allocator_state a = {0};
    CHECK(litryn_line_geometry_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    size_t attempts = a.attempts;
    litryn_line_geometry_destroy(r.result);
    CHECK(!a.live_count);
    for (size_t i = 1; i <= attempts; ++i)
    {
        a = (test_allocator_state){.fail_on_attempt = i};
        r = sentinel;
        CHECK(litryn_line_geometry_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!a.live_count && !memcmp(&r, &sentinel, sizeof(r)));
    }
    for (unsigned i = 0; i < 5; ++i)
    {
        m.fail_metrics = i == 0;
        m.fail_strut = i == 1;
        m.invalid = i == 2 ? 6 : 0;
        m.above = i == 4 ? INT64_MAX / 2 : i == 3 ? INT64_MAX : 5;
        m.below = i == 4 ? 0 : 2;
        a = (test_allocator_state){0};
        r = sentinel;
        CHECK(litryn_line_geometry_build(test_allocator_make(&a), &q, &r) ==
              (i < 2 ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_ERROR_LIMIT));
        CHECK(!a.live_count && !memcmp(&r, &sentinel, sizeof(r)));
    }
    litryn_line_geometry_measurement msentinel;
    memset(&msentinel, 0x5a, sizeof(msentinel));
    for (unsigned bad = 0; bad < 10; ++bad)
    {
        metrics_state mm = {.fail_metrics = bad == 0, .invalid = bad == 1 ? 1 : 0};
        litryn_line_compose_view local = cv;
        litryn_line_geometry_measure_request mq = {
            .composition = &local,
            .line = 0,
            .strut = {.above_baseline = 5, .below_baseline = 2},
            .font_metrics = metrics,
            .font_metrics_user = &mm};
        if (bad == 2)
            mq.strut.above_baseline = -1;
        if (bad == 3)
            mq.strut = (litryn_line_geometry_strut){0};
        if (bad == 4)
            mq.strut.above_baseline = INT64_MAX;
        if (bad == 5)
            mq.line = local.line_count;
        if (bad == 6)
            mq.font_metrics = NULL;
        if (bad == 7)
        {
            /* Neither its runs as one array nor pieces to read them through. */
            local.runs = NULL;
            local.pieces = NULL;
            local.piece_count = 0;
        }
        if (bad == 8)
            local.run_count = 0;
        if (bad == 9)
            local.linebreak = NULL;
        litryn_line_geometry_measurement measured = msentinel;
        litryn_result status = litryn_line_geometry_measure(&mq, &measured);
        if (bad >= 1 && bad <= 3)
        {
            CHECK(status == LITRYN_OK &&
                  measured.outcome == (bad == 1 ? LITRYN_LINE_GEOMETRY_INVALID_METRICS
                                                : LITRYN_LINE_GEOMETRY_INVALID_STRUT));
            CHECK(mm.metrics == (bad == 1 ? 1 : 0) && !measured.line.block_end);
        }
        else
        {
            CHECK(status == (bad == 0   ? LITRYN_ERROR_OUT_OF_MEMORY
                             : bad == 4 ? LITRYN_ERROR_LIMIT
                                        : LITRYN_ERROR_INVALID_ARGUMENT));
            CHECK(!memcmp(&measured, &msentinel, sizeof(measured)));
        }
    }
    m = (metrics_state){.above = 5, .below = 2};
    CHECK(litryn_line_geometry_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    litryn_line_geometry_destroy(r.result);
    CHECK(!a.live_count);
    printf("geometry allocation sweep=%zu; callbacks/scale/strut/cursor overflow atomic; retry "
           "success\n",
           attempts);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool locality_long(void)
{
    const size_t counts[] = {0, 100, 1000};
    uint64_t expected = 0;
    size_t expected_alloc = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < counts[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        const char *target = "a b c\\newline()d e";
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
        CHECK(compose(&s, &b, 40, &c, &cv));
        uint64_t value;
        size_t allocations;
        litryn_line_geometry_work w;
        CHECK(inspect(c.result, &cv, true, &value, &allocations, &w));
        if (!n)
        {
            expected = value;
            expected_alloc = allocations;
        }
        CHECK(value == expected && allocations == expected_alloc && w.strut_calls == 1);
        printf("geometry locality=%zu allocations=%zu metrics=%zu fingerprint=%016llx\n", counts[n],
               allocations, w.metric_calls, (unsigned long long)value);
        litryn_line_compose_destroy(c.result);
        cleanup(&s);
    }
    char text[50000];
    size_t used = 0;
    for (size_t i = 0; i < 512; ++i)
    {
        const char *part = "a \\format(font-size: 2em){b} c\\newline()";
        memcpy(text + used, part, strlen(part));
        used += strlen(part);
    }
    text[used] = 0;
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 1000, &c, &cv));
    litryn_line_geometry_work w;
    size_t allocations;
    CHECK(inspect(c.result, &cv, false, NULL, &allocations, &w));
    CHECK(w.lines == 513 && w.metric_calls + w.metrics_reused == 1536 &&
          w.final_runs_examined == 1536 && w.empty_lines == 1);
    printf("geometry long lines=%zu fragments=%zu runs=%zu struts=%zu allocations=%zu\n", w.lines,
           w.metric_calls, w.final_runs_examined, w.strut_calls, allocations);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool identities_and_rounding(void)
{
    setup s = {0};
    backend b = {.upem = 4};
    CHECK(prepare(&s, "ab\\space()cd", 0, &b, LITRYN_TYPESETTING_RTL));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 3, 9, &c, &cv));
    derived d = {0};
    CHECK(derive(c.result, true, &d));
    metrics_state m = {.above = 5, .below = 2};
    litryn_line_geometry_request q = {.protrusion = d.p.result,
                                      .font_metrics = metrics,
                                      .font_metrics_user = &m,
                                      .strut = strut,
                                      .strut_user = &m};
    litryn_line_geometry_report r;
    litryn_line_geometry_view v;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK);
    CHECK(r.work.final_runs_examined > r.work.metric_calls && v.lines[0].fragment_count == 1);
    CHECK(v.fragments[0].ascent == 2 && v.fragments[0].descent == 1);
    bool different = false;
    for (size_t i = 0; i < cv.run_count; ++i)
    {
        different |= cv.runs[i].direction != cv.runs[i].shaping_direction;
    }
    CHECK(different);
    suite = hash(suite, fingerprint(&v, &r.work));
    litryn_line_geometry_destroy(r.result);
    /* Test-only lower corruption: reject inconsistent L1 identity, never publish. */
    litryn_line_compose_run *runs = (litryn_line_compose_run *)cv.runs;
    CHECK(runs[0].measurement_fragment == runs[1].measurement_fragment);
    litryn_line_compose_run saved = runs[1];
    for (unsigned bad = 0; bad < 6; ++bad)
    {
        runs[1] = saved;
        if (bad == 0)
        {
            ++runs[1].face.value;
        }
        if (bad == 1)
        {
            ++runs[1].units_per_em;
        }
        if (bad == 2)
        {
            runs[1].shaping_direction = LITRYN_TYPESETTING_RTL;
        }
        if (bad == 3)
        {
            ++runs[1].key.size.absolute.numerator;
        }
        if (bad == 4)
        {
            runs[1].script.tag[0] = '?';
        }
        if (bad == 5)
        {
            ++runs[1].capabilities;
        }
        litryn_line_geometry_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        r = sentinel;
        CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)));
    }
    runs[1] = saved;
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    int64_t x;
    int64_t y;
    CHECK(litryn_layout_scale_design(1, 1, 2, &x) == LITRYN_OK && x == 0);
    CHECK(litryn_layout_scale_design(3, 1, 2, &x) == LITRYN_OK && x == 2);
    CHECK(litryn_layout_scale_design(-3, 1, 2, &x) == LITRYN_OK && x == -2);
    CHECK(litryn_layout_scale_design(INT64_MIN, 1, 1, &x) == LITRYN_OK && x == INT64_MIN);
    for (int64_t a = -25; a <= 25; ++a)
    {
        CHECK(litryn_layout_scale_design(a, 7, 3, &x) == LITRYN_OK &&
              litryn_layout_scale_advance(a, 7, 3, &y) == LITRYN_OK && x == y);
    }
    /* A genuinely positive semantic size materializes to zero. */
    s = (setup){0};
    CHECK(create(&s.f, "abc", 0));
    litryn_typography_request tq = request_for(&s.f);
    tq.baseline.font_size.absolute.denominator = UINT64_MAX;
    litryn_typography_resolution tr;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    s.typography = tr.result;
    b = (backend){0};
    CHECK(finish(&s, &b, LITRYN_TYPESETTING_LTR));
    CHECK(compose(&s, &b, 100, &c, &cv));
    CHECK(derive(c.result, false, &d));
    q.protrusion = d.p.result;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK && v.fragment_count == 1);
    CHECK(v.fragments[0].ascent == 0 && v.fragments[0].descent == 0 && v.lines[0].block_end == 7);
    suite = hash(suite, fingerprint(&v, &r.work));
    litryn_line_geometry_destroy(r.result);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("geometry L1 one fragment/query, invariant refusal, ties-even, positive size rounded to "
         "zero");
    return true;
}

static litryn_result fallback_font(void *user, const litryn_typesetting_font_request *q,
                                   litryn_typesetting_font *out)
{
    litryn_result r = font(user, q, out);
    if (r == LITRYN_OK && q->domain == LITRYN_TYPESETTING_DISPLAY && q->scalar_count &&
        q->display_scalars[0].value == 0x2010)
    {
        out->face.value = 2;
    }
    return r;
}

static bool generated_and_dominance(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 2};
    CHECK(prepare(&s, "ab­cd", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_request cq = request(&s, &b, 15);
    cq.resolve_font = fallback_font;
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &cq, &c) == LITRYN_OK && c.result);
    CHECK(litryn_line_compose_get(c.result, &cv) == LITRYN_OK);
    derived d = {0};
    CHECK(derive(c.result, false, &d));
    metrics_state m = {.above = 1, .below = 1};
    litryn_line_geometry_request q = {.protrusion = d.p.result,
                                      .font_metrics = metrics,
                                      .font_metrics_user = &m,
                                      .strut = strut,
                                      .strut_user = &m};
    litryn_line_geometry_report r;
    litryn_line_geometry_view v;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK);
    CHECK(v.lines[0].content_ascent == 8 && v.lines[0].content_descent == 9 &&
          v.lines[0].baseline == 8 && v.lines[0].block_end == 17);
    CHECK(v.lines[1].baseline == 25 && v.paragraphs[0].block_extent == 28);
    bool found = false;
    for (size_t i = 0; i < v.fragment_count; ++i)
    {
        const litryn_line_compose_run *run =
            fragment_run(&v, v.fragments[i].line, v.fragments[i].measurement_fragment);
        found |= run && run->face.value == 2;
    }
    CHECK(found);
    suite = hash(suite, fingerprint(&v, &r.work));
    litryn_line_geometry_destroy(r.result);
    /* y metrics are deliberately unrelated to the typographic box. */
    for (size_t i = 0; i < cv.glyph_count; ++i)
    {
        litryn_typesetting_glyph *glyph =
            (litryn_typesetting_glyph *)litryn_line_compose_glyphs(&cv, i);
        glyph->y_offset = INT32_MAX;
        glyph->y_advance = INT32_MIN;
    }
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK &&
          v.paragraphs[0].block_extent == 28);
    litryn_line_geometry_destroy(r.result);
    m.above = 1;
    m.below = 30;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK && v.lines[0].above_baseline == 8 &&
          v.lines[0].below_baseline == 30 && r.work.content_descent_dominant == 0);
    litryn_line_geometry_destroy(r.result);
    m.above = 40;
    m.below = 1;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK && v.lines[0].above_baseline == 40 &&
          v.lines[0].below_baseline == 9 && r.work.content_ascent_dominant == 0);
    litryn_line_geometry_destroy(r.result);
    m.above = 40;
    m.below = 30;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK &&
          r.work.strut_dominant_lines == v.line_count && v.lines[0].baseline == 40 &&
          v.lines[1].baseline == 110);
    litryn_line_geometry_destroy(r.result);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("geometry generated fallback: independent maxima 8/9, baselines 8/25, extent 28; strut "
         "baselines 40/110; y metrics ignored");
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

static hb_bool_t hb_extents(hb_font_t *font_object, void *data, hb_font_extents_t *out, void *user)
{
    (void)font_object;
    (void)data;
    (void)user;
    *out = (hb_font_extents_t){.ascender = 8, .descender = -3};
    return true;
}

static litryn_result hb_metrics(void *user, const litryn_line_geometry_font_metrics_request *q,
                                litryn_line_geometry_font_metrics *out)
{
    (void)q;
    hb_font_extents_t extents;
    if (!hb_font_get_h_extents(user, &extents))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* This test caller's font callbacks return design units directly. A real host
     * normalizes its font scale and signed backend descender before this boundary. */
    *out = (litryn_line_geometry_font_metrics){extents.ascender, -(int64_t)extents.descender};
    return LITRYN_OK;
}

static bool harfbuzz_metrics(void)
{
    CHECK(!strcmp(hb_version_string(), "14.5.0"));
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1);
    hb_font_t *font_object = hb_font_create(face);
    hb_font_set_scale(font_object, 123, 456);
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, hb_nominal, NULL, NULL);
    hb_font_funcs_set_glyph_h_advance_func(funcs, hb_advance, NULL, NULL);
    hb_font_funcs_set_font_h_extents_func(funcs, hb_extents, NULL, NULL);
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
    derived d = {0};
    CHECK(derive(c.result, true, &d));
    metrics_state m = {.above = 5, .below = 2};
    litryn_line_geometry_request gq = {.protrusion = d.p.result,
                                       .font_metrics = hb_metrics,
                                       .font_metrics_user = font_object,
                                       .strut = strut,
                                       .strut_user = &m};
    litryn_line_geometry_report gr;
    litryn_line_geometry_view gv;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &gq, &gr) == LITRYN_OK &&
          gr.result);
    CHECK(litryn_line_geometry_get(gr.result, &gv) == LITRYN_OK && gv.fragment_count > 0);
    CHECK(gv.fragments[0].design_ascent == 8 && gv.fragments[0].design_descent == 3 &&
          gv.lines[0].above_baseline == 8);
    litryn_line_geometry_destroy(gr.result);
    release(&d);
    CHECK(calls == litryn_test_hb_trace.calls && snapshot(&cv, &jv) == before);
    int x;
    int y;
    hb_font_get_scale(font_object, &x, &y);
    CHECK(x == 123 && y == 456);
    printf("HarfBuzz 14.5.0: %u initial shapes; zero line-geometry shapes; immutable glyphs/font "
           "scale\n",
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
static litryn_result different_upem_shape(void *user, const litryn_typesetting_shape_request *q,
                                          litryn_typesetting_emit_fn emit, void *sink,
                                          bool *accepted)
{
    backend *b = user;
    b->upem = q->face.value == 2 ? 3 : 2;
    return shape(user, q, emit, sink, accepted);
}

static bool mixed_sizes(void)
{
    setup s = {0};
    backend b = {.alternate_faces = true};
    CHECK(create(&s.f, "a \\format(font-family: \"Other\", font-size: 2em){b} c", 0));
    CHECK(resolve(&s.f, &s.typography));
    CHECK(itemize(&s.f, s.typography, &s.input, &s.text));
    litryn_typesetting_request tq = {.itemization = s.input.result,
                                     .resolve_font = font,
                                     .font_user = &b,
                                     .shape = different_upem_shape,
                                     .shape_user = &b,
                                     .direction = LITRYN_TYPESETTING_LTR};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &tq, &s.shaped) == LITRYN_OK &&
          s.shaped.result);
    CHECK(litryn_typesetting_get(s.shaped.result, &s.tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &s.breaks) ==
          LITRYN_OK);
    CHECK(litryn_linebreak_get(s.breaks.result, &s.bv) == LITRYN_OK);
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &c, &cv));
    derived d = {0};
    CHECK(derive(c.result, false, &d));
    metrics_state m = {.above = 1, .below = 1};
    litryn_line_geometry_request q = {.protrusion = d.p.result,
                                      .font_metrics = metrics,
                                      .font_metrics_user = &m,
                                      .strut = strut,
                                      .strut_user = &m};
    litryn_line_geometry_report r;
    litryn_line_geometry_view v;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_line_geometry_get(r.result, &v) == LITRYN_OK);
    const litryn_line_compose_run *first =
        fragment_run(&v, v.fragments[0].line, v.fragments[0].measurement_fragment);
    const litryn_line_compose_run *second =
        fragment_run(&v, v.fragments[1].line, v.fragments[1].measurement_fragment);
    CHECK(v.fragment_count == 3 && first && first->units_per_em == 2 && second &&
          second->units_per_em == 3);
    CHECK(v.fragments[0].ascent == 4 && v.fragments[0].descent == 2 && v.fragments[1].ascent == 1 &&
          v.fragments[1].descent == 6);
    CHECK(v.lines[0].above_baseline == 4 && v.lines[0].below_baseline == 6 &&
          v.lines[0].block_end == 10);
    suite = hash(suite, fingerprint(&v, &r.work));
    litryn_line_geometry_destroy(r.result);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    /* Explicit HardBreak retains two empty physical lines; empty presentation
     * Content no longer manufactures an empty logical Paragraph. */
    s = (setup){0};
    b = (backend){0};
    CHECK(prepare(&s, "\\newline()", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(compose(&s, &b, 100, &c, &cv));
    litryn_line_geometry_work w;
    CHECK(inspect(c.result, &cv, false, NULL, NULL, &w));
    CHECK(w.paragraphs == 1 && w.lines == 2 && w.empty_lines == 2 && w.metric_calls == 0 &&
          w.strut_calls == 1);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("geometry mixed faces/sizes/UPEM: 4/2 and 1/6 -> baseline 4, extent 10; empty physical "
         "lines "
         "strut only");
    return true;
}

static bool horizontal_independence(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a b c longlonglong", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 6, 90, &c, &cv));
    derived plain = {0};
    derived adjusted = {0};
    CHECK(derive(c.result, false, &plain));
    CHECK(derive(c.result, true, &adjusted));
    CHECK(adjusted.jv.lines[0].applied_adjustment != 0 &&
          adjusted.ev.lines[0].applied_expansion != 0 &&
          adjusted.tv.lines[0].applied_tracking != 0);
    CHECK(adjusted.pv.lines[0].left_protrusion > 0);
    metrics_state m = {.above = 5, .below = 2};
    litryn_line_geometry_request q = {.protrusion = plain.p.result,
                                      .font_metrics = metrics,
                                      .font_metrics_user = &m,
                                      .strut = strut,
                                      .strut_user = &m};
    litryn_line_geometry_report a;
    litryn_line_geometry_report z;
    litryn_line_geometry_view av;
    litryn_line_geometry_view zv;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &a) == LITRYN_OK && a.result);
    q.protrusion = adjusted.p.result;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &q, &z) == LITRYN_OK && z.result);
    CHECK(litryn_line_geometry_get(a.result, &av) == LITRYN_OK &&
          litryn_line_geometry_get(z.result, &zv) == LITRYN_OK);
    CHECK(av.lines[0].logical_inline_advance != zv.lines[0].logical_inline_advance);
    for (size_t i = 0; i < av.line_count; ++i)
    {
        CHECK(av.lines[i].content_ascent == zv.lines[i].content_ascent &&
              av.lines[i].content_descent == zv.lines[i].content_descent);
        CHECK(av.lines[i].block_start == zv.lines[i].block_start &&
              av.lines[i].baseline == zv.lines[i].baseline &&
              av.lines[i].block_end == zv.lines[i].block_end);
    }
    litryn_line_geometry_destroy(z.result);
    litryn_line_geometry_destroy(a.result);
    release(&adjusted);
    release(&plain);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("geometry unchanged with nonzero spacing + expansion + tracking + protrusion");
    return true;
}

/* A view of segments as a result keeping some of another's holds them: each read numbered as the
 * view numbers it, in order, backwards and at random, past empty paragraphs and lines without
 * fragments. */
static bool segments_read(void)
{
    /* Records as two builds numbered them: an old one's paragraph 5 (lines 9-10, fragments 20-22)
     * and a new one's paragraphs 0-1 (an empty one, then lines 0-1 with fragment 0 on line 1). */
    const litryn_line_geometry_paragraph old_paragraph = {
        .input_paragraph = 6, .first_line = 9, .line_count = 2, .block_extent = 30};
    const litryn_line_geometry_line old_lines[2] = {{.input_line = 9,
                                                     .paragraph = 5,
                                                     .block_end = 12,
                                                     .first_fragment = 20,
                                                     .fragment_count = 2},
                                                    {.input_line = 10,
                                                     .paragraph = 5,
                                                     .block_start = 12,
                                                     .first_fragment = 22,
                                                     .fragment_count = 1}};
    const litryn_line_geometry_fragment old_fragments[3] = {
        {.line = 9, .measurement_fragment = 40, .ascent = 1},
        {.line = 9, .measurement_fragment = 41, .ascent = 2},
        {.line = 10, .measurement_fragment = 43, .ascent = 3}};
    const litryn_line_geometry_paragraph new_paragraphs[2] = {
        {.input_paragraph = 0}, {.input_paragraph = 1, .first_line = 0, .line_count = 2}};
    const litryn_line_geometry_line new_lines[2] = {
        {.input_line = 0, .paragraph = 1, .first_fragment = 0},
        {.input_line = 1, .paragraph = 1, .first_fragment = 0, .fragment_count = 1}};
    const litryn_line_geometry_fragment new_fragments[1] = {
        {.line = 1, .measurement_fragment = 0, .ascent = 4}};
    const litryn_line_geometry_strut struts[2] = {{.above_baseline = 7}, {.above_baseline = 8}};
    /* The view: the old paragraph first, moved to lines 0-1 and fragments 0-2; then the new ones
     * at lines 2-3 and fragment 3; then the old one again at lines 4-5, fragments 4-6. */
    const litryn_line_geometry_segment g[4] = {{.paragraph = &old_paragraph,
                                                .strut = &struts[0],
                                                .lines = old_lines,
                                                .fragments = old_fragments,
                                                .line_count = 2,
                                                .fragment_count = 3,
                                                .first_line = 0,
                                                .first_fragment = 0,
                                                .line_delta = (size_t)0 - 9,
                                                .paragraph_delta = (size_t)0 - 5,
                                                .input_delta = (size_t)0 - 5,
                                                .fragment_delta = (size_t)0 - 20,
                                                .measurement_delta = (size_t)0 - 40},
                                               {.paragraph = &new_paragraphs[0],
                                                .strut = &struts[1],
                                                .lines = new_lines,
                                                .fragments = new_fragments,
                                                .first_line = 2,
                                                .first_fragment = 3,
                                                .line_delta = 2,
                                                .paragraph_delta = 1,
                                                .input_delta = 1,
                                                .fragment_delta = 3,
                                                .measurement_delta = 3},
                                               {.paragraph = &new_paragraphs[1],
                                                .strut = &struts[1],
                                                .lines = new_lines,
                                                .fragments = new_fragments,
                                                .line_count = 2,
                                                .fragment_count = 1,
                                                .first_line = 2,
                                                .first_fragment = 3,
                                                .line_delta = 2,
                                                .paragraph_delta = 1,
                                                .input_delta = 1,
                                                .fragment_delta = 3,
                                                .measurement_delta = 3},
                                               {.paragraph = &old_paragraph,
                                                .strut = &struts[0],
                                                .lines = old_lines,
                                                .fragments = old_fragments,
                                                .line_count = 2,
                                                .fragment_count = 3,
                                                .first_line = 4,
                                                .first_fragment = 4,
                                                .line_delta = (size_t)4 - 9,
                                                .paragraph_delta = (size_t)3 - 5,
                                                .input_delta = (size_t)3 - 5,
                                                .fragment_delta = (size_t)4 - 20,
                                                .measurement_delta = (size_t)4 - 40}};
    const litryn_line_geometry_view v = {
        .paragraph_count = 4, .line_count = 6, .fragment_count = 7, .segments = g};
    static const size_t line_paragraph[6] = {0, 0, 2, 2, 3, 3};
    static const size_t line_first[6] = {0, 2, 3, 3, 4, 6};
    static const size_t line_fragments[6] = {2, 1, 0, 1, 2, 1};
    static const size_t fragment_line[7] = {0, 0, 1, 3, 4, 4, 5};
    static const size_t fragment_measurement[7] = {0, 1, 3, 3, 4, 5, 7};
    static const litryn_layout_unit fragment_ascent[7] = {1, 2, 3, 4, 1, 2, 3};
    static const size_t orders[3][7] = {
        {0, 1, 2, 3, 4, 5, 6}, {6, 5, 4, 3, 2, 1, 0}, {3, 0, 5, 1, 6, 2, 4}};
    for (size_t o = 0; o < 3; ++o)
    {
        litryn_line_geometry_reader r = {.view = &v};
        for (size_t k = 0; k < 7; ++k)
        {
            const size_t i = orders[o][k];
            if (i < 6)
            {
                const litryn_line_geometry_line l = litryn_line_geometry_line_at(&r, i);
                CHECK(l.input_line == i && l.paragraph == line_paragraph[i] &&
                      l.first_fragment == line_first[i] && l.fragment_count == line_fragments[i]);
            }
            const litryn_line_geometry_fragment f = litryn_line_geometry_fragment_at(&r, i);
            CHECK(f.line == fragment_line[i] && f.measurement_fragment == fragment_measurement[i] &&
                  f.ascent == fragment_ascent[i]);
        }
    }
    static const size_t paragraph_first[4] = {0, 2, 2, 4};
    static const size_t paragraph_input[4] = {1, 1, 2, 4};
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_line_geometry_paragraph p = litryn_line_geometry_paragraph_at(&v, i);
        CHECK(p.first_line == paragraph_first[i] && p.input_paragraph == paragraph_input[i] &&
              p.line_count == g[i].line_count &&
              litryn_line_geometry_strut_at(&v, i).above_baseline == (i == 0 || i == 3 ? 7 : 8));
    }
    puts("PASS line geometry segments read in any order, numbered by their differences");
    return true;
}

int main(void)
{
    if (!segments_read() || !cases() || !failures() || !locality_long() ||
        !identities_and_rounding() || !generated_and_dominance() || !mixed_sizes() ||
        !horizontal_independence())
    {
        return 1;
    }
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz_metrics())
    {
        return 1;
    }
#endif
    printf("line geometry fingerprint=%016llx\n", (unsigned long long)suite);
    return suite == UINT64_C(0xaf9f5d5ed3d4db58) ? 0 : 1;
}
