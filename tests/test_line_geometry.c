#include "changed_glyphs.h"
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
    litryn_quantity_length leading;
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
    *out = (litryn_line_geometry_strut){
        .above_baseline = s->above, .below_baseline = s->below, .leading = s->leading};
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

/* Space after the one paragraph `user` names, as much as it says lines. */
static litryn_result space_after(void *user, const litryn_line_geometry_space_request *q,
                                 litryn_line_geometry_space *out)
{
    const litryn_line_geometry_space_request *of = user;
    *out = (litryn_line_geometry_space){
        .after = q->paragraph == of->paragraph ? (ptrdiff_t)of->line_count : 0};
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
    /* Unadjusted lines live in the expansion snapshot above. */
    h = hash(h, d->tv.line_count);
    h = hash(h, d->tv.overfull_lines);
    if (d->tv.lines)
    {
        S(d->tv, lines, line_count);
    }
    S(d->tv, opportunities, opportunity_count);
    S(d->tv, adjustments, adjustment_count);
    S(d->pv, lines, line_count);
#undef S
    return h;
}

/* What one reader says of every line of a composition, in order. */
typedef struct measured
{
    litryn_line_geometry_line lines[520];
    size_t count;
    litryn_line_geometry_outcome outcome;
    litryn_line_geometry_work work;
} measured;

static litryn_result read_all(const litryn_line_geometry_request *by, measured *out)
{
    *out = (measured){0};
    litryn_line_geometry_request q = *by;
    q.work = &out->work;
    litryn_line_geometry *geometry;
    litryn_line_geometry_reader r;
    litryn_result s = litryn_line_geometry_create(litryn_allocator_system(), &q, &geometry);
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = litryn_line_geometry_read(geometry, &r);
    for (size_t i = 0; s == LITRYN_OK && i < r.composed.line_count; ++i)
    {
        s = i < sizeof(out->lines) / sizeof(*out->lines)
                ? litryn_line_geometry_line_at(&r, i, &out->lines[i])
                : LITRYN_ERROR_LIMIT;
        out->count += s == LITRYN_OK;
    }
    out->outcome = r.outcome;
    litryn_line_geometry_destroy(geometry);
    return s;
}

static litryn_line_geometry_request measured_by(const derived *d, metrics_state *m)
{
    return (litryn_line_geometry_request){.protrusion = d->p.result,
                                          .font_metrics = metrics,
                                          .font_metrics_user = m,
                                          .strut = strut,
                                          .strut_user = m};
}

static uint64_t fingerprint(const measured *v)
{
    uint64_t h = hash(UINT64_C(14695981039346656037), v->count);
    for (size_t i = 0; i < v->count; ++i)
    {
        const litryn_line_geometry_line *l = &v->lines[i];
        const litryn_layout_unit units[] = {
            l->strut_above,    l->strut_below,    l->content_ascent, l->content_descent,
            l->above_baseline, l->below_baseline, l->text_ascent,    l->text_descent};
        for (size_t k = 0; k < sizeof(units) / sizeof(*units); ++k)
        {
            h = hash(h, (uint64_t)units[k]);
        }
    }
    h = hash(h, v->work.metric_calls);
    h = hash(h, v->work.metrics_reused);
    return hash(h, v->work.final_runs_examined);
}

/* Independent per-line oracle deliberately inspects every final run (including
 * repeated L1 identities) and combines maxima, rather than grouping fragments. */
static bool verify(const litryn_line_compose_view *c, const measured *v)
{
    size_t fragments = 0;
    CHECK(v->count == c->line_count && v->work.lines == v->count &&
          v->work.strut_calls == c->paragraph_count && v->work.final_runs_examined == c->run_count);
    for (size_t i = 0; i < v->count; ++i)
    {
        const litryn_line_geometry_line *l = &v->lines[i];
        const litryn_line_compose_line in = litryn_line_compose_line_at(c, i);
        int64_t above = 0;
        int64_t below = 0;
        for (size_t r = in.first_run; r < in.first_run + in.run_count; ++r)
        {
            const litryn_line_compose_run *run = &c->runs[r];
            int64_t size;
            int64_t a;
            int64_t z;
            CHECK(litryn_layout_from_length(run->key.size, &size) == LITRYN_OK);
            CHECK(litryn_layout_scale_advance(run->face.value == 2 ? 2 : 8, size, run->units_per_em,
                                              &a) == LITRYN_OK);
            CHECK(litryn_layout_scale_advance(run->face.value == 2 ? 9 : 3, size, run->units_per_em,
                                              &z) == LITRYN_OK);
            above = a > above ? a : above;
            below = z > below ? z : below;
            fragments += r == in.first_run ||
                         run->measurement_fragment != c->runs[r - 1].measurement_fragment;
        }
        CHECK(l->content_ascent == above && l->content_descent == below &&
              l->text_ascent == above && l->text_descent == below);
        above = above < l->strut_above ? l->strut_above : above;
        below = below < l->strut_below ? l->strut_below : below;
        CHECK(l->above_baseline == above && l->below_baseline == below && above + below > 0);
        metrics_state alone = {0};
        const litryn_line_geometry_measure_request mq = {
            .composition = c,
            .line = i,
            .strut = {.above_baseline = l->strut_above, .below_baseline = l->strut_below},
            .font_metrics = metrics,
            .font_metrics_user = &alone};
        litryn_line_geometry_measurement measurement;
        CHECK(litryn_line_geometry_measure(&mq, &measurement) == LITRYN_OK &&
              measurement.outcome == LITRYN_LINE_GEOMETRY_READY);
        CHECK(!memcmp(&measurement.line, l, sizeof(*l)) && alone.metrics <= in.run_count);
    }
    CHECK(v->work.metric_calls + v->work.metrics_reused == fragments);
    return true;
}

static bool inspect(const litryn_line_compose_result *c, const litryn_line_compose_view *cv,
                    bool adjusted, measured *v)
{
    derived d = {0};
    CHECK(derive(c, adjusted, &d));
    const uint64_t before = lower_snapshot(cv, &d);
    metrics_state m = {.above = 5, .below = 2};
    const litryn_line_geometry_request q = measured_by(&d, &m);
    CHECK(read_all(&q, v) == LITRYN_OK && verify(cv, v));
    CHECK(m.metrics == v->work.metric_calls && m.struts == v->work.strut_calls);
    suite = hash(suite, fingerprint(v));
    CHECK(before == lower_snapshot(cv, &d));
    release(&d);
    return true;
}

static size_t lines_without_runs(const litryn_line_compose_view *c)
{
    size_t count = 0;
    for (size_t i = 0; i < c->line_count; ++i)
    {
        count += !litryn_line_compose_line_at(c, i).run_count;
    }
    return count;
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
        measured v;
        CHECK(inspect(c.result, &cv, true, &v));
        CHECK(b.shapes == shapes);
        CHECK((i != 1 && i != 2) || lines_without_runs(&cv));
        CHECK(i != 11 || (cv.glyph_count == 0 && v.work.metric_calls > 0 &&
                          v.lines[0].content_ascent > v.lines[0].strut_above));
        printf("geometry case=%zu lines=%zu fragments=%zu runs=%zu without=%zu\n", i, v.count,
               v.work.metric_calls + v.work.metrics_reused, v.work.final_runs_examined,
               lines_without_runs(&cv));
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
    litryn_line_geometry_request q = measured_by(&d, &m);
    measured v;
    for (unsigned i = 1; i <= 5; ++i)
    {
        m.invalid = i;
        CHECK(read_all(&q, &v) == LITRYN_ERROR_INVALID_ARGUMENT && !v.count);
        CHECK(v.outcome ==
              (i < 3 ? LITRYN_LINE_GEOMETRY_INVALID_METRICS : LITRYN_LINE_GEOMETRY_INVALID_STRUT));
    }
    for (unsigned i = 0; i < 4; ++i)
    {
        m.fail_metrics = i == 0;
        m.fail_strut = i == 1;
        m.invalid = i == 2 ? 6 : 0;
        m.above = i == 3 ? INT64_MAX : 5;
        CHECK(read_all(&q, &v) == (i < 2 ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_ERROR_LIMIT));
        CHECK(!v.count && v.outcome == LITRYN_LINE_GEOMETRY_READY);
    }
    test_allocator_state a = {.fail_on_attempt = 1};
    litryn_line_geometry *none = NULL;
    CHECK(litryn_line_geometry_create(test_allocator_make(&a), &q, &none) ==
              LITRYN_ERROR_OUT_OF_MEMORY &&
          !none && !a.live_count);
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
            local.typesetting = NULL;
        litryn_line_geometry_measurement out = msentinel;
        litryn_result status = litryn_line_geometry_measure(&mq, &out);
        if (bad >= 1 && bad <= 3)
        {
            CHECK(status == LITRYN_OK &&
                  out.outcome == (bad == 1 ? LITRYN_LINE_GEOMETRY_INVALID_METRICS
                                           : LITRYN_LINE_GEOMETRY_INVALID_STRUT));
            CHECK(mm.metrics == (bad == 1 ? 1 : 0) && !out.line.above_baseline);
        }
        else
        {
            CHECK(status == (bad == 0   ? LITRYN_ERROR_OUT_OF_MEMORY
                             : bad == 4 ? LITRYN_ERROR_LIMIT
                                        : LITRYN_ERROR_INVALID_ARGUMENT));
            CHECK(!memcmp(&out, &msentinel, sizeof(out)));
        }
    }
    m = (metrics_state){.above = 5, .below = 2};
    CHECK(read_all(&q, &v) == LITRYN_OK && v.count == cv.line_count);
    puts("geometry callbacks, scale and strut overflow refused; retry success");
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

static bool locality_long(void)
{
    const size_t counts[] = {0, 100, 1000};
    uint64_t expected = 0;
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
        measured v;
        CHECK(inspect(c.result, &cv, true, &v));
        const uint64_t value = fingerprint(&v);
        expected = n ? expected : value;
        CHECK(value == expected && v.work.strut_calls == 1);
        printf("geometry locality=%zu metrics=%zu fingerprint=%016llx\n", counts[n],
               v.work.metric_calls, (unsigned long long)value);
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
    measured v;
    CHECK(inspect(c.result, &cv, false, &v));
    CHECK(v.count == 513 && v.work.metric_calls + v.work.metrics_reused == 1536 &&
          v.work.final_runs_examined == 1536 && lines_without_runs(&cv) == 1);
    printf("geometry long lines=%zu metrics=%zu runs=%zu struts=%zu\n", v.count,
           v.work.metric_calls, v.work.final_runs_examined, v.work.strut_calls);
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
    litryn_line_geometry_request q = measured_by(&d, &m);
    measured v;
    CHECK(read_all(&q, &v) == LITRYN_OK);
    CHECK(v.work.final_runs_examined > v.work.metric_calls && v.work.metric_calls == 1);
    CHECK(v.lines[0].content_ascent == 2 && v.lines[0].content_descent == 1);
    bool different = false;
    for (size_t i = 0; i < cv.run_count; ++i)
    {
        different |= cv.runs[i].direction != cv.runs[i].shaping_direction;
    }
    CHECK(different);
    suite = hash(suite, fingerprint(&v));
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
        CHECK(read_all(&q, &v) == LITRYN_ERROR_INVALID_ARGUMENT);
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
    CHECK(read_all(&q, &v) == LITRYN_OK);
    CHECK(v.work.metric_calls + v.work.metrics_reused == 1);
    CHECK(!v.lines[0].text_ascent && !v.lines[0].text_descent && v.lines[0].above_baseline == 5 &&
          v.lines[0].below_baseline == 2);
    suite = hash(suite, fingerprint(&v));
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
    litryn_line_geometry_request q = measured_by(&d, &m);
    measured v;
    CHECK(read_all(&q, &v) == LITRYN_OK);
    CHECK(v.lines[0].content_ascent == 8 && v.lines[0].content_descent == 9 &&
          v.lines[0].above_baseline == 8 && v.lines[0].below_baseline == 9);
    CHECK(v.count == 2 && v.lines[1].above_baseline == 8 && v.lines[1].below_baseline == 3);
    bool found = false;
    for (size_t i = 0; i < cv.run_count; ++i)
    {
        found |= cv.runs[i].face.value == 2;
    }
    CHECK(found);
    suite = hash(suite, fingerprint(&v));
    /* y metrics are deliberately unrelated to the typographic box. */
    changed_glyphs changed;
    CHECK(change_glyphs(&cv, &changed));
    for (size_t i = 0; i < cv.glyph_count; ++i)
    {
        litryn_typesetting_glyph *glyph = changed_glyph(&cv, i);
        glyph->y_offset = INT32_MAX;
        glyph->y_advance = INT32_MIN;
    }
    CHECK(read_all(&q, &v) == LITRYN_OK);
    CHECK(v.lines[0].above_baseline == 8 && v.lines[0].below_baseline == 9 &&
          v.lines[1].above_baseline == 8 && v.lines[1].below_baseline == 3);
    m.above = 1;
    m.below = 30;
    CHECK(read_all(&q, &v) == LITRYN_OK);
    CHECK(v.lines[0].above_baseline == 8 && v.lines[0].below_baseline == 30);
    m.above = 40;
    m.below = 1;
    CHECK(read_all(&q, &v) == LITRYN_OK);
    CHECK(v.lines[0].above_baseline == 40 && v.lines[0].below_baseline == 9);
    m.above = 40;
    m.below = 30;
    CHECK(read_all(&q, &v) == LITRYN_OK);
    CHECK(v.lines[0].above_baseline == 40 && v.lines[0].below_baseline == 30 &&
          v.lines[1].above_baseline == 40 && v.lines[1].below_baseline == 30);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("geometry generated fallback: independent maxima 8/9; struts 40/30; y metrics ignored");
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
    CHECK(derive(c.result, true, &d));
    metrics_state m = {.above = 5, .below = 2};
    litryn_line_geometry_request gq = measured_by(&d, &m);
    gq.font_metrics = hb_metrics;
    gq.font_metrics_user = font_object;
    measured v;
    CHECK(read_all(&gq, &v) == LITRYN_OK && v.work.metric_calls > 0);
    CHECK(v.lines[0].text_ascent == 8 && v.lines[0].text_descent == 3 &&
          v.lines[0].above_baseline == 8);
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
    CHECK(test_fill_breaks(&s.shaped, &s.tv));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &c, &cv));
    derived d = {0};
    CHECK(derive(c.result, false, &d));
    metrics_state m = {.above = 1, .below = 1};
    litryn_line_geometry_request q = measured_by(&d, &m);
    measured v;
    CHECK(read_all(&q, &v) == LITRYN_OK);
    /* 4/2 of the first and third, 1/6 of the second. */
    CHECK(cv.run_count == 3 && cv.runs[0].units_per_em == 2 && cv.runs[1].units_per_em == 3);
    CHECK(v.lines[0].above_baseline == 4 && v.lines[0].below_baseline == 6);
    suite = hash(suite, fingerprint(&v));
    litryn_layout_unit size;
    CHECK(litryn_layout_from_length(cv.runs[1].key.size, &size) == LITRYN_OK);
    /* A leading of 13 em is the largest text's, ten of them above the baseline. */
    m.leading = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {13, 1, false}};
    CHECK(read_all(&q, &v) == LITRYN_OK);
    CHECK(v.lines[0].strut_above == 10 * size && v.lines[0].strut_below == 3 * size &&
          v.lines[0].above_baseline == 10 * size && v.lines[0].below_baseline == 6 &&
          v.lines[0].content_ascent == 4);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    /* Explicit HardBreak retains two empty physical lines; empty presentation
     * Content no longer manufactures an empty logical Paragraph. */
    s = (setup){0};
    b = (backend){0};
    CHECK(prepare(&s, "\\newline()", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(compose(&s, &b, 100, &c, &cv));
    CHECK(inspect(c.result, &cv, false, &v));
    CHECK(cv.paragraph_count == 1 && v.count == 2 && lines_without_runs(&cv) == 2 &&
          v.work.metric_calls == 0 && v.work.strut_calls == 1);
    /* So they do beside a leading in em, which no text states. One that is negative, or not in
     * lowest terms, is no strut. */
    for (unsigned k = 0; k < 4; ++k)
    {
        const litryn_line_geometry_measure_request mq = {
            .composition = &cv,
            .line = 1,
            .strut = {.above_baseline = 5,
                      .below_baseline = 2,
                      .leading = {.absolute = {k == 2, 1, k == 2},
                                  .em = {k == 3 ? 26 : 13, k == 3 ? 2 : 1, k == 1}}},
            .font_metrics = metrics,
            .font_metrics_user = &m};
        litryn_line_geometry_measurement out;
        CHECK(litryn_line_geometry_measure(&mq, &out) == LITRYN_OK &&
              out.outcome ==
                  (k ? LITRYN_LINE_GEOMETRY_INVALID_STRUT : LITRYN_LINE_GEOMETRY_READY) &&
              out.line.above_baseline == (k ? 0 : 5) && out.line.below_baseline == (k ? 0 : 2));
    }
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("geometry mixed faces/sizes/UPEM: 4/2 and 1/6 -> baseline 4, extent 10; a leading in em "
         "the largest text's; empty physical lines strut only");
    return true;
}

/* A leading materialized once, 10:3 about the baseline, its em a size's; and a layout length back
 * as an exact one. */
static bool leading_lengths(void)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    const litryn_quantity_length none = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const litryn_quantity_length size = {.absolute = {1, 2, false}, .em = {0, 1, false}};

    const struct
    {
        litryn_quantity_length leading, size;
        litryn_result status;
        litryn_layout_unit height;
    } cases[] = {
        {{.absolute = {1, 1, false}, .em = {0, 1, false}}, none, LITRYN_OK, inch},
        {{.absolute = {0, 1, false}, .em = {3, 2, false}}, size, LITRYN_OK, inch * 3 / 4},
        {{.absolute = {1, 4, false}, .em = {1, 1, false}}, size, LITRYN_OK, inch * 3 / 4},
        {{.absolute = {1, UINT64_C(1) << 40, false}, .em = {0, 1, false}}, none, LITRYN_OK, 0},
        {none, size, LITRYN_ERROR_LIMIT, 7},
        {{.absolute = {1, 1, true}, .em = {0, 1, false}}, none, LITRYN_ERROR_LIMIT, 7},
        {{.absolute = {0, 1, false}, .em = {1, 1, true}}, size, LITRYN_ERROR_LIMIT, 7},
        /* An em of a size itself in em is of no size. */
        {{.absolute = {0, 1, false}, .em = {1, 1, false}},
         {.absolute = {0, 1, false}, .em = {1, 1, false}},
         LITRYN_ERROR_LIMIT,
         7},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        litryn_layout_unit above = 3;
        litryn_layout_unit below = 4;
        CHECK(litryn_layout_leading(cases[i].leading, cases[i].size, &above, &below) ==
              cases[i].status);
        CHECK(above + below == cases[i].height);
        litryn_layout_unit tenth;
        CHECK(cases[i].status != LITRYN_OK ||
              (litryn_layout_scale_ratio(cases[i].height, 10, 13, &tenth) == LITRYN_OK &&
               above == tenth));
    }
    for (litryn_layout_unit value = 0; value < 4 * inch; value += inch / 8 + 3)
    {
        const litryn_quantity_length exact = litryn_layout_length(value);
        litryn_layout_unit back = 0;
        CHECK(litryn_quantity_length_valid(exact) && !exact.em.numerator &&
              (value ? litryn_layout_from_length(exact, &back) == LITRYN_OK && back == value
                     : !exact.absolute.numerator));
    }
    puts("geometry leading: 10:3 about the baseline, an em of its size, rounded once; zero, "
         "negative and sizeless ones refused; layout lengths exact");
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
    litryn_line_geometry_request q = measured_by(&plain, &m);
    measured a;
    measured z;
    CHECK(read_all(&q, &a) == LITRYN_OK);
    q.protrusion = adjusted.p.result;
    CHECK(read_all(&q, &z) == LITRYN_OK);
    CHECK(plain.pv.lines[0].logical_final_advance != adjusted.pv.lines[0].logical_final_advance);
    CHECK(a.count == z.count && !memcmp(a.lines, z.lines, a.count * sizeof(*a.lines)));
    release(&adjusted);
    release(&plain);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("geometry unchanged with nonzero spacing + expansion + tracking + protrusion");
    return true;
}

/* Lines are read in any order: each is as it is read in a row, one read again at once is not
 * measured again, and a paragraph's space is asked where it is read. */
static bool any_order(void)
{
    setup s = {0};
    backend b = {.alternate_faces = true};
    CHECK(prepare(&s, "some \\format(font-size: 2em){words} here\n\nsome\n\nsome words here", 0, &b,
                  LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 65, &c, &cv) && cv.paragraph_count == 3 && cv.line_count > 4);
    derived d = {0};
    CHECK(derive(c.result, false, &d));
    metrics_state m = {.above = 5, .below = 2};
    litryn_line_geometry_request q = measured_by(&d, &m);
    measured v;
    CHECK(read_all(&q, &v) == LITRYN_OK);
    litryn_line_geometry_space_request last = {.paragraph = 2, .line_count = 9};
    litryn_line_geometry_work work = {0};
    q.space = space_after;
    q.space_user = &last;
    q.work = &work;
    litryn_line_geometry *geometry;
    litryn_line_geometry_reader r;
    CHECK(litryn_line_geometry_create(litryn_allocator_system(), &q, &geometry) == LITRYN_OK &&
          litryn_line_geometry_read(geometry, &r) == LITRYN_OK);
    for (size_t i = v.count; i-- > 0;)
    {
        for (unsigned twice = 0; twice < 2; ++twice)
        {
            litryn_line_geometry_line line;
            CHECK(litryn_line_geometry_line_at(&r, i, &line) == LITRYN_OK &&
                  !memcmp(&line, &v.lines[i], sizeof(line)) && work.lines == v.count - i);
        }
    }
    CHECK(work.strut_calls == 3 && !work.space_calls);
    litryn_line_geometry_line beyond;
    litryn_line_geometry_space space;
    CHECK(litryn_line_geometry_line_at(&r, v.count, &beyond) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_line_geometry_space_at(&r, 3, &space) == LITRYN_ERROR_INVALID_ARGUMENT);
    for (size_t p = 0; p < 3; ++p)
    {
        CHECK(litryn_line_geometry_space_at(&r, p, &space) == LITRYN_OK && !space.before &&
              space.after == (p == 2 ? 9 : 0));
    }
    last.line_count = SIZE_MAX; /* A space below zero. */
    CHECK(litryn_line_geometry_space_at(&r, 2, &space) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r.outcome == LITRYN_LINE_GEOMETRY_INVALID_SPACE);
    litryn_line_geometry_destroy(geometry);
    release(&d);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    puts("geometry lines read in any order, one held; spaces asked where read, none below zero");
    return true;
}

int main(void)
{
    if (!cases() || !failures() || !locality_long() || !identities_and_rounding() ||
        !generated_and_dominance() || !mixed_sizes() || !leading_lengths() ||
        !horizontal_independence() || !any_order())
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
    return suite == UINT64_C(0x36ca59d9346f7b70) ? 0 : 1;
}
