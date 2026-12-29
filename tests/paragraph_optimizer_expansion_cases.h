#define HASH(value) h = hash_value(h, (uint64_t)(value))

/* Expansion-aware differential and independent complete-path witnesses. */
typedef struct expansion_policy
{
    litryn_u32 stretch, shrink;
    bool width_dependent, decline_generated, widen_generated, fail, invalid, lie;
    size_t calls, certificates, generated;
} expansion_policy;

static litryn_result expand_policy(void *user, const litryn_font_expansion_policy_request *q,
                                   litryn_font_expansion_limit *out)
{
    expansion_policy *p = user;
    ++p->calls;
    p->generated += q->origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL;
    if (p->fail)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out = (litryn_font_expansion_limit){
        .adjustable = true, .stretch_ppm = p->stretch, .shrink_ppm = p->shrink};
    if (p->invalid && q->base_advance == 70)
        out->shrink_ppm = 1000000;
    if (p->width_dependent && q->base_advance < 70)
        out->stretch_ppm /= 2;
    if (p->decline_generated && q->origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL)
        *out = (litryn_font_expansion_limit){0};
    if (p->widen_generated && q->origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL)
        out->stretch_ppm = 900000;
    return LITRYN_OK;
}

static litryn_result expand_intrinsic(void *user, const litryn_font_expansion_intrinsic_request *q,
                                      litryn_font_expansion_intrinsic_certificate *out)
{
    expansion_policy *p = user;
    ++p->certificates;
    if (q->origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    *out = (litryn_font_expansion_intrinsic_certificate){0};
    if (!p->width_dependent && !p->invalid && !p->fail)
        *out = (litryn_font_expansion_intrinsic_certificate){
            .certified = true,
            .limit = {.adjustable = true,
                      .stretch_ppm = p->stretch + (p->lie ? 1 : 0),
                      .shrink_ppm = p->shrink}};
    return LITRYN_OK;
}

static uint64_t expansion_fingerprint(const litryn_paragraph_optimizer_view *v)
{
    uint64_t h = value_fingerprint(v);
    HASH(v->expansion_line_count);
    if (v->expansion)
    {
        litryn_line_compose_view cv;
        if (litryn_line_compose_get(v->composition, &cv) != LITRYN_OK)
            return 0;
        for (size_t i = 0; i < cv.run_count; ++i)
            HASH(litryn_line_compose_run_at(&cv, i).record->shaping_direction);
    }
    for (size_t i = 0; i < v->expansion_line_count; ++i)
    {
        const litryn_paragraph_expansion_line score =
            litryn_paragraph_optimizer_expansion_at(v->result, i);
        const litryn_paragraph_expansion_line *x = &score;
        HASH(x->line);
        HASH(x->stretch);
        HASH(x->shrink);
        HASH(x->applied);
        HASH(x->post_residual);
        HASH(x->badness);
        HASH(x->demerits);
    }
    if (v->expansion)
    {
        litryn_font_expansion_view x;
        if (litryn_font_expansion_get(v->expansion, &x) != LITRYN_OK)
            return 0;
        HASH(x.opportunity_count);
        HASH(x.adjustment_count);
        for (size_t i = 0; i < x.line_count; ++i)
        {
            const litryn_font_expansion_line *r = &x.lines[i];
            HASH(r->input_line);
            HASH(r->first_opportunity);
            HASH(r->opportunity_count);
            HASH(r->first_adjustment);
            HASH(r->adjustment_count);
            HASH(r->justified_advance);
            HASH(r->requested_residual);
            HASH(r->total_stretch);
            HASH(r->total_shrink);
            HASH(r->applied_expansion);
            HASH(r->final_advance);
            HASH(r->residual);
            HASH(r->expanded);
            HASH(r->underfull);
            HASH(r->overfull);
        }
        for (size_t i = 0; i < x.opportunity_count; ++i)
        {
            const litryn_font_expansion_opportunity *o = &x.opportunities[i];
            HASH(o->line);
            HASH(o->measurement_fragment);
            HASH(o->first_cluster);
            HASH(o->cluster_count);
            HASH(o->face.value);
            HASH(o->shaping_direction);
            HASH(o->units_per_em);
            HASH(o->design_advance);
            HASH(o->base_advance);
            HASH(o->origin_mask);
            HASH(o->adjustable);
            HASH(o->stretch_ppm);
            HASH(o->shrink_ppm);
            HASH(o->stretch);
            HASH(o->shrink);
        }
        for (size_t i = 0; i < x.adjustment_count; ++i)
        {
            const litryn_font_expansion_adjustment *a = &x.adjustments[i];
            HASH(a->line);
            HASH(a->opportunity);
            HASH(a->measurement_fragment);
            HASH(a->first_cluster);
            HASH(a->cluster_count);
            HASH(a->base_advance);
            HASH(a->advance_delta);
            HASH(a->scale_numerator);
            HASH(a->scale_denominator);
        }
    }
    return h;
}

static uint64_t expansion_suite_hash = UINT64_C(1469598103934665603);

static bool expansion_compare(setup *s, litryn_paragraph_optimizer_request *q,
                              litryn_paragraph_interactive_options *options, bool oracle,
                              litryn_paragraph_interactive_work *work)
{
    litryn_paragraph_optimizer_report a;
    litryn_paragraph_optimizer_report z;
    litryn_paragraph_optimizer_view av;
    litryn_paragraph_optimizer_view zv;
    CHECK(optimize(q, &a, &av));
    litryn_paragraph_optimizer_request verified = *q;
    verified.reuse_verify = true;
    litryn_result status = litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(),
                                                                        &verified, options, &z);
    if (status != LITRYN_OK)
        fprintf(stderr, "expansion interactive status=%d\n", status);
    CHECK(status == LITRYN_OK && z.result);
    CHECK(litryn_paragraph_optimizer_get(z.result, &zv) == LITRYN_OK);
    CHECK(expansion_fingerprint(&av) == expansion_fingerprint(&zv));
    size_t searched = 0;
    for (size_t i = 0; i < zv.line_count; ++i)
    {
        searched +=
            litryn_paragraph_optimizer_line_at(zv.result, i).fast_selection && q->expansion_policy;
    }
    CHECK(z.interactive.expansion_selected_lines == searched);
    if (oracle)
        CHECK(exhaustive(s, q, &zv));
    if (work)
        *work = z.interactive;
    expansion_suite_hash = hash_value(expansion_suite_hash, expansion_fingerprint(&zv));
    expansion_suite_hash = hash_value(expansion_suite_hash, fast_work_fingerprint(&z.interactive));
    expansion_suite_hash =
        hash_value(expansion_suite_hash, z.interactive.expansion_fragment_queries);
    expansion_suite_hash = hash_value(expansion_suite_hash, z.interactive.expansion_patch_queries);
    expansion_suite_hash =
        hash_value(expansion_suite_hash, z.interactive.expansion_intrinsic_calls);
    expansion_suite_hash = hash_value(expansion_suite_hash, z.interactive.expansion_policy_calls);
    litryn_paragraph_optimizer_destroy(a.result);
    litryn_paragraph_optimizer_destroy(z.result);
    return true;
}

static bool expansion_matrix(void)
{
    const char *texts[] = {"aaa bbb ccc ddd",
                           "a b c b d",
                           "ab\\space()cd ef gh",
                           "ab  cd ef gh",
                           "aa bb\\newline()cc dd",
                           "ab cd ef gh",
                           "אב גד הו זח",
                           "ab אב cd ef",
                           "ab\\format(font-size: 1.5em){ cd} ef gh",
                           "ab­cd ef gh"};
    size_t cases = 0;
    for (size_t ti = 0; ti < 10; ++ti)
        for (unsigned metric = 0; metric < 4; ++metric)
            for (unsigned mode = 0; mode < 3; ++mode)
            {
                setup s = {0};
                backend b = {.concat = true,
                             .patch_advance = 10,
                             .mark_advance = 5,
                             .upem = metric ? 7 : 1,
                             .negative = metric == 1,
                             .nonmonotonic = metric == 2,
                             .multiple = metric == 3,
                             .split_faces = ti == 1};
                CHECK(prepare(&s, texts[ti], 0, &b,
                              ti == 5 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_AUTO));
                language lp = {0};
                litryn_hyphenation_result *h;
                CHECK(hyphenate(&s, &lp, &h));
                spacing p = {.stretch = mode == 0 ? 0 : 3, .shrink = mode == 0 ? 0 : 1};
                expansion_policy e = {
                    .stretch = 300000, .shrink = 150000, .width_dependent = mode == 2};
                litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, metric ? 8 : 85);
                q.expansion_policy = expand_policy;
                q.expansion_user = &e;
                q.scoring.font_expansion_badness_demerits = mode * 7;
                litryn_paragraph_interactive_options o = {
                    .spacing_intrinsic = intrinsic,
                    .spacing_intrinsic_user = &p,
                    .discretionary_intrinsic = certify_bounded,
                    .discretionary_intrinsic_user = &b,
                    .expansion_intrinsic = mode == 1 ? expand_intrinsic : NULL,
                    .expansion_intrinsic_user = &e};
                CHECK(expansion_compare(&s, &q, &o, ti < 2, NULL));
                ++cases;
                litryn_hyphenation_destroy(h);
                cleanup(&s);
            }
    printf("expansion differential matrix=%zu; explicit "
           "spaces/suffix/L1/RTL/signed/SHY/width-dependent\n",
           cases);
    return true;
}

/* One-sided glyph scaling, as glyph-scaling (min: 98%, max: 100%) and (min: 100%, max: 102%)
 * write it: the exact search, the interactive search and the exhaustive oracle agree. */
static bool expansion_one_sided(void)
{
    const char *texts[] = {"aaa bbb ccc ddd", "a b c b d", "ab cd ef gh", "ab\\space()cd ef gh"};
    size_t cases = 0;
    for (size_t ti = 0; ti < 4; ++ti)
        for (unsigned side = 0; side < 2; ++side)
            for (unsigned measure = 0; measure < 3; ++measure)
            {
                setup s = {0};
                backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5, .upem = 1};
                CHECK(prepare(&s, texts[ti], 0, &b, LITRYN_TYPESETTING_AUTO));
                language lp = {0};
                litryn_hyphenation_result *h;
                CHECK(hyphenate(&s, &lp, &h));
                spacing p = {.stretch = 3, .shrink = 1};
                const int64_t measures[] = {60, 85, 110};
                litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, measures[measure]);
                expansion_policy e = {.stretch = side ? 0 : 20000, .shrink = side ? 20000 : 0};
                q.expansion_policy = expand_policy;
                q.expansion_user = &e;
                q.scoring.font_expansion_badness_demerits = 7;
                litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                          .spacing_intrinsic_user = &p,
                                                          .discretionary_intrinsic =
                                                              certify_bounded,
                                                          .discretionary_intrinsic_user = &b,
                                                          .expansion_intrinsic = expand_intrinsic,
                                                          .expansion_intrinsic_user = &e};
                CHECK(expansion_compare(&s, &q, &o, ti < 2, NULL));
                ++cases;
                litryn_hyphenation_destroy(h);
                cleanup(&s);
            }
    printf("expansion one-sided ranges=%zu\n", cases);
    return true;
}

static bool expansion_chain(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    language lp = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    spacing p = {.stretch = 20, .shrink = 5};
    expansion_policy e = {.stretch = 20000, .shrink = 20000};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 86);
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &b,
                                              .expansion_intrinsic = expand_intrinsic,
                                              .expansion_intrinsic_user = &e};
    litryn_paragraph_interactive_work w;
    CHECK(expansion_compare(&s, &q, &o, true, &w));
    CHECK(w.compact_prefix_prepared_edges && !w.materializations && w.expansion_patch_queries);
    printf("expansion A->B->C full=%zu prefix=%zu patch_queries=%zu fragments=%zu intrinsic=%zu\n",
           w.materializations, w.compact_prefix_prepared_edges, w.expansion_patch_queries,
           w.expansion_fragment_queries, w.expansion_intrinsic_calls);
    e.decline_generated = true;
    CHECK(expansion_compare(&s, &q, &o, true, NULL));
    CHECK(e.generated);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool expansion_work(size_t words, bool liang, bool reference)
{
#ifndef LITRYN_TEST_LIANG
    if (liang)
        return true;
#endif
    char text[16384];
    size_t used = 0;
    const char *word = liang ? "hyphenation" : "aaa";
    for (size_t i = 0; i < words; ++i)
    {
        if (i)
            text[used++] = ' ';
        memcpy(text + used, word, strlen(word));
        used += strlen(word);
    }
    text[used] = 0;
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    litryn_hyphenation_result *h;
    language lp = {0};
#ifdef LITRYN_TEST_LIANG
    if (liang)
    {
        CHECK(real_setup(&s, &b, text, "en-us", &h));
    }
    else
#endif
    {
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &lp, &h));
    }
    spacing p = {.stretch = 20, .shrink = 5};
    expansion_policy e = {.stretch = 20000, .shrink = 20000};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 150);
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &b,
                                              .expansion_intrinsic = expand_intrinsic,
                                              .expansion_intrinsic_user = &e};
    bench_allocator alloc = {0};
    litryn_paragraph_optimizer_report r;
    CHECK(litryn_paragraph_optimizer_build_interactive(
              (litryn_allocator){&alloc, bench_allocate, bench_deallocate}, &q, &o, &r) ==
              LITRYN_OK &&
          r.result);
    CHECK(!r.work.materialized_edges && r.interactive.intrinsic_calls == words - 1);
    CHECK(r.interactive.expansion_intrinsic_calls == s.tv.run_count);
    if (liang)
        CHECK(r.work.candidates == words * 3);
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
    if (reference)
    {
        litryn_paragraph_optimizer_report exact;
        litryn_paragraph_optimizer_view rv;
        CHECK(optimize(&q, &exact, &rv));
        CHECK(expansion_fingerprint(&rv) == expansion_fingerprint(&v));
        litryn_paragraph_optimizer_destroy(exact.result);
    }
    printf("expansion work words=%zu liang=%u candidates=%zu full=%zu fragment_queries=%zu "
           "patch_queries=%zu intrinsic=%zu policy=%zu allocations=%zu value=%016llx\n",
           words, liang, r.work.candidates, r.work.materialized_edges,
           r.interactive.expansion_fragment_queries, r.interactive.expansion_patch_queries,
           r.interactive.expansion_intrinsic_calls, r.interactive.expansion_policy_calls,
           alloc.attempts, (unsigned long long)expansion_fingerprint(&v));
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!alloc.live_count);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool expansion_choice(void)
{
    setup s = {0};
    backend b = {0};
    language lp = {0};
    CHECK(prepare(&s, "aaa bbbb cc ddd e", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    spacing p = {.stretch = 5, .shrink = 5};
    expansion_policy e = {.stretch = 200000, .shrink = 100000};
    /* Glyph scaling's capacity counts in the fit: the same lines cost less with it, and its
     * demerits charge the scaling each line takes first (every line within tolerance). */
    for (int64_t measure = 100; measure <= 100; ++measure)
    {
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, measure);
        printf("choice measure=%lld", (long long)measure);
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            q.expansion_policy = mode ? expand_policy : NULL;
            q.expansion_user = &e;
            q.scoring.font_expansion_badness_demerits = mode == 2 ? 1000000 : 0;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(optimize(&q, &r, &v));
            CHECK(exhaustive(&s, &q, &v));
            CHECK(v.line_count == 2 &&
                  litryn_paragraph_optimizer_paragraph_at(v.result, 0).pass == 1 &&
                  !litryn_paragraph_optimizer_paragraph_at(v.result, 0).beyond_tolerance &&
                  litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 12);
            CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits ==
                  (mode == 0   ? 12200
                   : mode == 1 ? 500
                               : 75000500));
            litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                      .spacing_intrinsic_user = &p,
                                                      .expansion_intrinsic = expand_intrinsic,
                                                      .expansion_intrinsic_user = &e};
            CHECK(expansion_compare(&s, &q, &o, false, NULL));
            printf(
                " mode%u=%zu/%zu/%llu", mode,
                litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary,
                v.line_count,
                (unsigned long long)litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        puts("");
    }
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool expansion_arithmetic(void)
{
    struct
    {
        int64_t required, space, expansion, used, residual;
        unsigned bad, fitness, expansion_bad;
    } cases[] = {/* Glyph scaling takes the adjustment first, and the fit counts every capacity. */
                 {10, 20, 100, 10, 0, 0, 1, 0},
                 {10, 5, 5, 5, 0, 100, 2, 100},
                 {10, 3, 2, 2, 5, 800, 3, 100},
                 {10, 0, 10, 10, 0, 100, 2, 100},
                 {10, 5, 0, 0, 5, 800, 3, 0},
                 /* Saturated with no capacity: 10000 and 90000 per target its demand leaves,
                  * 10 of 50. */
                 {10, 0, 0, 0, 10, 28000, 3, 0},
                 {10, INT64_MAX, INT64_MAX, 10, 0, 0, 1, 0},
                 /* Combined fit capacity exceeds INT64_MAX but fits u64. */
                 {10, 1, INT64_MAX, 10, 0, 0, 1, 0}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        for (unsigned shrink = 0; shrink < 2; ++shrink)
        {
            litryn_paragraph_optimizer_request q = {
                .max_inline_advance = 50,
                .expansion_policy = expand_policy,
                .scoring = {.line_penalty = 10, .font_expansion_badness_demerits = 7}};
            litryn_optimizer_builder b = {.request = &q};
            litryn_optimizer_candidate c = {0};
            litryn_optimizer_state next = {.fitness = LITRYN_PARAGRAPH_DECENT};
            litryn_justification_line f = {
                .effective_natural_advance = 50 + (shrink ? cases[i].required : -cases[i].required),
                .total_stretch = cases[i].space,
                .total_shrink = cases[i].space};
            litryn_line_compose_line line = {.end = LITRYN_LINEFLOW_SOFT_WRAP, .display_length = 1};
            litryn_paragraph_expansion_line e = {.stretch = cases[i].expansion,
                                                 .shrink = cases[i].expansion};
            CHECK(litryn_optimizer_score_line(&b, &c, &f, &line, &e, NULL, &next, 0) == LITRYN_OK);
            CHECK(next.records[0].badness == cases[i].bad);
            CHECK((unsigned)next.records[0].fitness ==
                  (shrink && cases[i].fitness != 1 ? 0 : cases[i].fitness));
            CHECK(next.expansion_records[0].applied == (shrink ? -cases[i].used : cases[i].used));
            CHECK(next.expansion_records[0].post_residual ==
                  (shrink ? -cases[i].residual : cases[i].residual));
            CHECK(next.expansion_records[0].badness == cases[i].expansion_bad);
            CHECK(next.expansion_records[0].demerits == cases[i].expansion_bad * 7);
            if (cases[i].expansion_bad)
            {
                q.scoring.font_expansion_badness_demerits = UINT64_MAX;
                next = (litryn_optimizer_state){.fitness = LITRYN_PARAGRAPH_DECENT};
                CHECK(litryn_optimizer_score_line(&b, &c, &f, &line, &e, NULL, &next, 0) ==
                      LITRYN_ERROR_LIMIT);
            }
        }
    puts("expansion arithmetic: scaling first, stretch/shrink, exhaustion, zero, near-limit, "
         "demerit "
         "overflow");
    return true;
}

static litryn_result expansion_bad_certificate(void *user,
                                               const litryn_font_expansion_intrinsic_request *q,
                                               litryn_font_expansion_intrinsic_certificate *out)
{
    (void)q;
    if (*(unsigned *)user == 0)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out = (litryn_font_expansion_intrinsic_certificate){
        .certified = true, .limit = {.adjustable = true, .shrink_ppm = 1000000}};
    return LITRYN_OK;
}

static bool expansion_failures(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    language lp = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    spacing p = {.stretch = 20, .shrink = 5};
    expansion_policy e = {.stretch = 20000, .shrink = 20000};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 86);
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &b,
                                              .expansion_intrinsic = expand_intrinsic,
                                              .expansion_intrinsic_user = &e};
    uint64_t before = lower_snapshot(&s, h);
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_paragraph_optimizer_report sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (unsigned fast = 0; fast < 2; ++fast)
    {
        test_allocator_state a = {0};
        litryn_paragraph_optimizer_report r;
        CHECK((fast ? litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o,
                                                                   &r)
                    : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r)) ==
                  LITRYN_OK &&
              r.result);
        size_t attempts = a.attempts;
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count);
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            a = (test_allocator_state){.fail_on_attempt = fail};
            r = sentinel;
            CHECK((fast ? litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q,
                                                                       &o, &r)
                        : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r)) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        }
        e.fail = true;
        a = (test_allocator_state){0};
        r = sentinel;
        CHECK((fast ? litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o,
                                                                   &r)
                    : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r)) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
        e.fail = false;
        printf("expansion allocation sweep fast=%u attempts=%zu; source detached; callback error "
               "atomic\n",
               fast, attempts);
    }
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        test_allocator_state allocator = {0};
        litryn_paragraph_optimizer_report report = sentinel;
        o.expansion_intrinsic = expansion_bad_certificate;
        o.expansion_intrinsic_user = &mode;
        litryn_result status = litryn_paragraph_optimizer_build_interactive(
            test_allocator_make(&allocator), &q, &o, &report);
        if (!mode)
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY &&
                  !memcmp(&report, &sentinel, sizeof(report)));
        else
            CHECK(status == LITRYN_OK && !report.result &&
                  report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY);
        CHECK(!allocator.live_count && !allocator.metadata_error);
    }
    o.expansion_intrinsic = expand_intrinsic;
    o.expansion_intrinsic_user = &e;
    litryn_paragraph_optimizer_report r = sentinel;
    CHECK(before == lower_snapshot(&s, h));
    CHECK(expansion_compare(&s, &q, &o, false, NULL));
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    s = (setup){0};
    b = (backend){0};
    lp = (language){0};
    CHECK(prepare(&s, "aaa bbb ccc ddd", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &lp, &h));
    q = request(&s, h, &b, &p, 75);
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    /* Unpatched lines read their runs' certificates (a run joined by a patch asks the policy,
     * PARAGRAPH_OPTIMIZATION "Measurement groups"). One ppm difference rounds to the same
     * aggregate at this scale; individual selected limit verification must still detect the
     * dishonest certificate. */
    q.reuse_verify = true;
    e.lie = true;
    test_allocator_state a = {0};
    r = sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &o, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    e.lie = false;
    e.invalid = true;
    CHECK(expansion_compare(&s, &q, &o, false, NULL));
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
              LITRYN_OK &&
          r.result);
    CHECK(r.work.refused_edges > 0 && r.work.materialized_edges == 0);
    puts("expansion invalid candidate limits refused; alternate READY; same-capacity ppm lie "
         "detected");
    litryn_paragraph_optimizer_destroy(r.result);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool expansion_seeded(void)
{
    for (unsigned seed = 0; seed < 48; ++seed)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 10,
                     .mark_advance = 5,
                     .seed = UINT32_C(0x45315000) + seed};
        CHECK(prepare(&s, seed & 1 ? "aa abcdefghijklmnop zz" : "aa ab­cdefghijklmnop zz", 0, &b,
                      LITRYN_TYPESETTING_AUTO));
        language lp = {.words = {3, 3},
                       .lengths = {seed & 1 ? 16 : 18, seed & 1 ? 16 : 18},
                       .boundaries = {seed & 1 ? 8 : 10, seed & 1 ? 14 : 16},
                       .count = 2};
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &lp, &h));
        spacing p = {.stretch = (int64_t)(seed % 9), .shrink = (int64_t)(seed % 3)};
        expansion_policy e = {.stretch = 40000 * (seed % 9),
                              .shrink = 20000 * (seed % 7),
                              .width_dependent = seed % 3 == 0};
        prefix_policy dp = {.backend = &b, .kind = seed % 6, .bounded = (seed & 8) != 0};
        if (dp.kind == 4)
            dp.bounded = false;
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 60 + seed);
        q.discretionary_policy = prefix_ordinary;
        q.discretionary_user = &dp;
        q.expansion_policy = expand_policy;
        q.expansion_user = &e;
        q.scoring.font_expansion_badness_demerits = seed % 5;
        q.scoring.double_discretionary_demerits = 70;
        q.scoring.adjacent_fitness_demerits = 40;
        q.scoring.automatic_hyphenation_penalty = 3;
        q.scoring.authored_discretionary_penalty = 2;
        litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .discretionary_intrinsic = prefix_intrinsic,
                                                  .discretionary_intrinsic_user = &dp,
                                                  .expansion_intrinsic = expand_intrinsic,
                                                  .expansion_intrinsic_user = &e};
        CHECK(expansion_compare(&s, &q, &o, seed < 8, NULL));
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    puts("expansion seeded v1 seed=0x45315000 cases=48; prefixes/origins/spacing/penalties");
    return true;
}

static bool expansion_real(void)
{
#ifdef LITRYN_TEST_LIANG
    const char *texts[] = {"hyphenation international associate words",
                           "HYPHENATION hy­phenation as­so­ciate words",
                           "københavn ØNSKER danske ÅRSTIDER"};
    for (size_t i = 0; i < 3; ++i)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        litryn_hyphenation_result *h;
        CHECK(real_setup(&s, &b, texts[i], i == 2 ? "da" : "en-us", &h));
        spacing p = {.stretch = 5, .shrink = 2};
        expansion_policy e = {.stretch = 100000, .shrink = 100000};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 115);
        q.expansion_policy = expand_policy;
        q.expansion_user = &e;
        litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .discretionary_intrinsic = certify_bounded,
                                                  .discretionary_intrinsic_user = &b,
                                                  .expansion_intrinsic = expand_intrinsic,
                                                  .expansion_intrinsic_user = &e};
        CHECK(expansion_compare(&s, &q, &o, false, NULL));
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    uint64_t expected = 0;
    uint64_t expected_work = 0;
    size_t attempts = 0;
    size_t calls = 0;
    const size_t unrelated[] = {0, 100, 1000};
    for (size_t n = 0; n < 3; ++n)
    {
        char source[16000];
        size_t at = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(source + at, "x\n\n", 3);
            at += 3;
        }
        const char *target = "aa bb hy­phenation international associate zz";
        memcpy(source + at, target, strlen(target));
        at += strlen(target);
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(source + at, "\n\nx", 3);
            at += 3;
        }
        source[at] = 0;
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        CHECK(create(&s.f, source, 0));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = unrelated[n]};
        tq.path = &path;
        tq.path_length = 1;
        tq.baseline.language = "en-us";
        tq.baseline.language_length = 5;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_liang_context lc = {.allocator = litryn_allocator_system(),
                                               .registry = test_hyphenation()};
        litryn_hyphenation_request hq = {.linebreak = s.breaks.result,
                                         .provider = litryn_hyphenation_liang_provide,
                                         .provider_user = &lc};
        litryn_hyphenation_report hr;
        CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &hr) == LITRYN_OK &&
              hr.result);
        spacing p = {.stretch = 20, .shrink = 5};
        expansion_policy e = {.stretch = 20000, .shrink = 20000};
        litryn_paragraph_optimizer_request q = request(&s, hr.result, &b, &p, 95);
        q.expansion_policy = expand_policy;
        q.expansion_user = &e;
        litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .discretionary_intrinsic = certify_bounded,
                                                  .discretionary_intrinsic_user = &b,
                                                  .expansion_intrinsic = expand_intrinsic,
                                                  .expansion_intrinsic_user = &e};
        test_allocator_state alloc = {0};
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&alloc), &q, &o,
                                                           &r) == LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        uint64_t value = expansion_fingerprint(&v);
        uint64_t work = fast_work_fingerprint(&r.interactive);
        work = hash_value(work, r.interactive.expansion_fragment_queries);
        work = hash_value(work, r.interactive.expansion_patch_queries);
        work = hash_value(work, r.interactive.expansion_intrinsic_calls);
        work = hash_value(work, r.interactive.expansion_policy_calls);
        if (!n)
        {
            expected = value;
            expected_work = work;
            attempts = alloc.attempts;
            calls = e.calls + e.certificates;
        }
        CHECK(expected == value && expected_work == work && attempts == alloc.attempts &&
              calls == e.calls + e.certificates);
        printf("expansion locality unrelated=%zu allocations=%zu callbacks=%zu value=%016llx "
               "work=%016llx\n",
               unrelated[n], attempts, calls, (unsigned long long)value, (unsigned long long)work);
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!alloc.live_count);
        litryn_hyphenation_destroy(hr.result);
        cleanup(&s);
    }
#endif
    return true;
}

static bool expansion_l1(void)
{
    setup s = {0};
    backend b = {.upem = 4};
    language lp = {0};
    CHECK(prepare(&s, "ab\\space()cd", 0, &b, LITRYN_TYPESETTING_RTL));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    spacing unused = {0};
    expansion_policy e = {.stretch = 500000, .shrink = 500000};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &unused, 9);
    q.spacing_policy = NULL;
    q.expansion_policy = expand_policy;
    q.expansion_user = &e;
    litryn_paragraph_interactive_options o = {.expansion_intrinsic = expand_intrinsic,
                                              .expansion_intrinsic_user = &e};
    CHECK(expansion_compare(&s, &q, &o, true, NULL));
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v));
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_get(v.composition, &cv) == LITRYN_OK);
    CHECK(litryn_line_compose_line_at(&cv, 0).run_count == 2 &&
          cv.runs[0].direction != cv.runs[1].direction);
    CHECK(cv.runs[0].shaping_direction == cv.runs[1].shaping_direction);
    litryn_font_expansion_view ev;
    CHECK(litryn_font_expansion_get(v.expansion, &ev) == LITRYN_OK);
    CHECK(ev.lines[0].opportunity_count == 1 && ev.opportunities[0].base_advance == 8);
    CHECK(ev.opportunities[0].design_advance == 30 &&
          ev.opportunities[0].shaping_direction == cv.runs[0].shaping_direction);
    CHECK(ev.adjustments[0].scale_numerator == 9 && ev.adjustments[0].scale_denominator == 8);
    puts("expansion L1: two final directions, one shaped identity/slice, base=8 design=30 "
         "scale=9/8");
    litryn_paragraph_optimizer_destroy(r.result);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool expansion_aware_suite(void)
{
    expansion_policy query_policy = {.stretch = 20000, .shrink = 20000};
    CHECK(prefix_queries(expand_policy, &query_policy, expand_intrinsic));
    CHECK(expansion_l1());
    CHECK(expansion_real());
    CHECK(expansion_arithmetic());
    CHECK(expansion_failures());
    CHECK(expansion_seeded());
    CHECK(expansion_choice());
    CHECK(expansion_matrix());
    CHECK(expansion_one_sided());
    CHECK(expansion_chain());
    printf("expansion-aware suite fingerprint=%016llx\n", (unsigned long long)expansion_suite_hash);
    return true;
}

#undef HASH
