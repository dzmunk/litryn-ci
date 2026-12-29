/* Certified-boundary differential/failure witnesses; exact search is unchanged. */
typedef struct boundary_policy
{
    backend *backend;
    unsigned kind;
    bool uncertified, lie, fail;
    size_t certificates;
} boundary_policy;

static void boundary_transform(unsigned kind, size_t start, size_t length, size_t boundary,
                               size_t line_start, litryn_line_discretionary_transform *t,
                               bool *available)
{
    *available = kind != 6;
    *t = (litryn_line_discretionary_transform){.left = {.logical_start = start,
                                                        .logical_length = length,
                                                        .utf8 = (const unsigned char *)"‐",
                                                        .length = 3},
                                               .right = {.logical_start = boundary}};
    if (kind == 1)
        t->left.length = 0;
    if (kind == 2)
        t->left =
            (litryn_line_discretionary_replacement){start, length, (const unsigned char *)" ", 1};
    if (kind == 3)
    {
        t->right.utf8 = (const unsigned char *)"X";
        t->right.length = 1;
    }
    if (kind == 4 && !line_start)
    {
        t->left.utf8 = (const unsigned char *)"+";
        t->left.length = 1;
    }
    if (kind == 5 && start)
    {
        --t->left.logical_start;
        ++t->left.logical_length;
        t->left.utf8 = (const unsigned char *)"B‐";
        t->left.length = 4;
        t->right.utf8 = (const unsigned char *)"C";
        t->right.length = 1;
        t->right.logical_length = 1;
    }
    if (kind == 8)
        t->left.utf8 = NULL;
    if (kind == 7)
    {
        t->left.utf8 = (const unsigned char *)"\xff";
        t->left.length = 1;
    }
}

static litryn_result boundary_ordinary(void *user,
                                       const litryn_line_discretionary_policy_request *q,
                                       litryn_line_discretionary_transform *t, bool *available)
{
    boundary_policy *p = user;
    ++p->backend->policies;
    boundary_transform(p->kind, q->trigger_start, q->trigger_length, q->boundary, q->line_start, t,
                       available);
    return LITRYN_OK;
}

static litryn_result boundary_intrinsic(void *user, const litryn_discretionary_intrinsic_request *q,
                                        litryn_discretionary_intrinsic_certificate *out)
{
    boundary_policy *p = user;
    ++p->certificates;
    if (p->fail)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out = (litryn_discretionary_intrinsic_certificate){0};
    if (p->uncertified || (p->kind == 4 && !p->lie))
        return LITRYN_OK;
    bool available;
    boundary_transform(p->lie ? 0 : p->kind, q->trigger_start, q->trigger_length, q->boundary, 0,
                       &out->transform, &available);
    out->kind = available ? LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM
                          : LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE;
    return LITRYN_OK;
}

static bool prepared_matrix(void)
{
    size_t reuse = 0;
    size_t prefix = 0;
    size_t bot = 0;
    size_t empty = 0;
    size_t spaces = 0;
    size_t unavailable = 0;
    size_t refused = 0;
    size_t verified = 0;
    for (unsigned authored = 0; authored < 2; ++authored)
        for (unsigned kind = 0; kind < 9; ++kind)
        {
            setup s = {0};
            backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
            language l = {.words = {6, 6}, .lengths = {8, 8}, .boundaries = {8, 10}, .count = 2};
            CHECK(prepare(&s, authored ? "aa bb ab­cdefgh zz" : "aa bb abcdefgh zz", 0, &b,
                          LITRYN_TYPESETTING_AUTO));
            if (authored)
                l = (language){.words = {6}, .lengths = {10}, .boundaries = {12}, .count = 1};
            litryn_hyphenation_result *h;
            CHECK(hyphenate(&s, &l, &h));
            spacing p = {.stretch = 20, .shrink = 5};
            boundary_policy policy_data = {.backend = &b, .kind = kind};
            litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 75);
            q.discretionary_policy = boundary_ordinary;
            q.discretionary_user = &policy_data;
            litryn_paragraph_interactive_options options = {
                .spacing_intrinsic = intrinsic,
                .spacing_intrinsic_user = &p,
                .discretionary_intrinsic = boundary_intrinsic,
                .discretionary_intrinsic_user = &policy_data};
            for (int64_t width = 35; width < 130; width += 15)
            {
                q.max_inline_advance = width;
                litryn_paragraph_interactive_work w;
                CHECK(prepared_differential(&q, &options, &w));
                CHECK(w.discretionary_certificate_calls == 2);
                reuse += w.prepared_reuse_edges;
                prefix += w.prepared_fallback_prefix;
                bot += w.prepared_fallback_start;
                empty += w.prepared_fallback_empty;
                spaces += w.prepared_fallback_spacing;
                unavailable += w.prepared_unavailable_edges;
                refused += w.prepared_boundary_refusals;
                verified += w.selected_certificate_verifications;
                if (kind == 4)
                    CHECK(!w.prepared_reuse_edges && w.discretionary_uncertified == 2);
                if (kind == 2)
                    CHECK(!w.prepared_reuse_edges && w.prepared_fallback_spacing);
                if (kind == 1)
                    CHECK(!w.prepared_reuse_edges && w.prepared_fallback_empty);
                if (kind == 6)
                    CHECK(!w.prepared_boundaries && w.discretionary_certified_unavailable == 2);
            }
            litryn_hyphenation_destroy(h);
            cleanup(&s);
        }
    CHECK(reuse && prefix && empty && spaces && unavailable && refused && verified);
    printf("prepared matrix reuse=%zu prefix=%zu start=%zu empty=%zu spacing=%zu unavailable=%zu "
           "refused=%zu verified=%zu\n",
           reuse, prefix, bot, empty, spaces, unavailable, refused, verified);
    return true;
}

static bool prepared_lie(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 10};
    language l = {.words = {6}, .lengths = {8}, .boundaries = {10}, .count = 1};
    CHECK(prepare(&s, "aa bb abcdefgh zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing p = {.stretch = 20, .shrink = 5};
    boundary_policy policy_data = {.backend = &b, .kind = 4, .lie = true};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 75);
    q.discretionary_policy = boundary_ordinary;
    q.discretionary_user = &policy_data;
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = boundary_intrinsic,
                                                    .discretionary_intrinsic_user = &policy_data};
    /* Both marks have identical advance: aggregate replay checks cannot detect this lie. */
    bool caught = false;
    for (int64_t width = 35; width <= 110; width += 5)
    {
        q.max_inline_advance = width;
        test_allocator_state a = {0};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        r = sentinel;
        litryn_result status =
            litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options, &r);
        if (status == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            CHECK(!memcmp(&r, &sentinel, sizeof(r)));
            caught = true;
        }
        else
        {
            CHECK(status == LITRYN_OK);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        CHECK(!a.live_count && !a.metadata_error);
    }
    CHECK(caught);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    puts("selected line-dependent certificate lie: atomic mismatch detected");
    return true;
}

static bool prepared_seeded(void)
{
    uint32_t seed = UINT32_C(0x70726570);
    for (unsigned i = 0; i < 96; ++i)
    {
        seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 10,
                     .mark_advance = 5,
                     .negative = (seed & 16) != 0,
                     .multiple = (seed & 32) != 0};
        bool shy = (seed & 64) != 0;
        language l = {.words = {6}, .lengths = {8}, .boundaries = {10}, .count = 1};
        CHECK(prepare(&s, shy ? "aa bb ab­cdefgh zz" : "aa bb abcdefgh zz", 0, &b,
                      (seed & 128) ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_AUTO));
        if (shy)
        {
            l.lengths[0] = 10;
            l.boundaries[0] = 12;
        }
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &l, &h));
        spacing p = {.stretch = (int64_t)(seed % 30), .shrink = (int64_t)(seed % 6)};
        boundary_policy policy_data = {
            .backend = &b, .kind = seed % 8, .uncertified = (seed & 8) != 0};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 25 + seed % 130);
        q.discretionary_policy = boundary_ordinary;
        q.discretionary_user = &policy_data;
        litryn_paragraph_interactive_options options = {
            .spacing_intrinsic = intrinsic,
            .spacing_intrinsic_user = &p,
            .discretionary_intrinsic = boundary_intrinsic,
            .discretionary_intrinsic_user = &policy_data};
        CHECK(prepared_differential(&q, &options, NULL));
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    puts("prepared seeded v1 seed=70726570 cases=96");
    return true;
}

static litryn_result bot_shape(void *user, const litryn_typesetting_shape_request *q,
                               litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    backend *b = user;
    int64_t previous = b->patch_advance;
    if (q->beginning)
        b->patch_advance = 30;
    litryn_result status = shape(user, q, emit, sink, accepted);
    b->patch_advance = previous;
    return status;
}

static litryn_result refusing_nonbot_shape(void *user, const litryn_typesetting_shape_request *q,
                                           litryn_typesetting_emit_fn emit, void *sink,
                                           bool *accepted)
{
    if (q->ending && !q->beginning)
    {
        *accepted = false;
        return LITRYN_OK;
    }
    return bot_shape(user, q, emit, sink, accepted);
}

static bool prepared_bot_and_identity(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {6}, .lengths = {8}, .boundaries = {7}, .count = 1};
    CHECK(prepare(&s, "aa bb abcdefgh zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing p = {.stretch = 20, .shrink = 5};
    /* A measure whose first pass composes (every line within tolerance). */
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 80);
    q.shape = bot_shape;
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = certify_simple,
                                                    .discretionary_intrinsic_user = &b};
    litryn_paragraph_interactive_work w;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.prepared_boundaries == 1 && w.prepared_reuse_edges == 2 &&
          w.prepared_fallback_start == 1);
    q.shape = refusing_nonbot_shape;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.prepared_boundary_refusals == 1 && !w.prepared_reuse_edges);
    litryn_line_compose_request cq = {.linebreak = q.linebreak,
                                      .max_inline_advance = q.max_inline_advance,
                                      .resolve_font = q.resolve_font,
                                      .font_user = q.font_user,
                                      .shape = bot_shape,
                                      .shape_user = &b,
                                      .policy = policy,
                                      .policy_user = &b};
    litryn_compose_evaluator *e;
    CHECK(litryn_compose_evaluator_create(litryn_allocator_system(), &cq, &e) == LITRYN_OK);
    litryn_line_plan_line line = {.paragraph = 0,
                                  .logical_start = 0,
                                  .visible_end = 7,
                                  .consumed_boundary = 7,
                                  .end = LITRYN_LINEFLOW_SOFT_WRAP,
                                  .source = LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION,
                                  .word_start = 6,
                                  .word_length = 8};
    litryn_compose_preparation a;
    litryn_compose_preparation z;
    litryn_compose_preparation different;
    CHECK(litryn_compose_prepare(e, &line, certify_simple, &b, &a) == LITRYN_OK && a.boundary);
    CHECK(litryn_compose_prepare(e, &line, certify_simple, &b, &z) == LITRYN_OK && z.boundary);
    litryn_compose_prepared_facts f;
    litryn_compose_prepared_get(a.boundary, &f);
    CHECK(f.left_start == 6 && f.certified);
    litryn_compose_prefix *p1;
    litryn_compose_prefix *p2;
    litryn_compose_prefix *p3;
    litryn_compose_prefix *p4;
    CHECK(litryn_compose_prepared_prefix(a.boundary, &p1) == LITRYN_OK);
    CHECK(litryn_compose_prepared_prefix(a.boundary, &p2) == LITRYN_OK);
    CHECK(litryn_compose_prepared_prefix(z.boundary, &p3) == LITRYN_OK);
    CHECK(p1 == p2 && p1 != p3 && litryn_compose_prefix_equal(p1, p2) &&
          litryn_compose_prefix_equal(p1, p3));
    b.multiple = true;
    CHECK(litryn_compose_prepare(e, &line, certify_simple, &b, &different) == LITRYN_OK &&
          different.boundary);
    CHECK(litryn_compose_prepared_prefix(different.boundary, &p4) == LITRYN_OK);
    CHECK(!litryn_compose_prefix_equal(p1, p4));
    /* Cache can die before retained state references; no pointer-based equality. */
    litryn_compose_prepared_destroy(a.boundary);
    litryn_compose_prepared_destroy(z.boundary);
    litryn_compose_prepared_destroy(different.boundary);
    CHECK(litryn_compose_prefix_equal(p1, p3));
    litryn_compose_prefix_destroy(p1);
    litryn_compose_prefix_destroy(p2);
    litryn_compose_prefix_destroy(p3);
    litryn_compose_prefix_destroy(p4);
    litryn_compose_evaluator_destroy(e);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    puts("prepared BOT: 2 reuses, 1 equal-start exact edge; refusal remains local; "
         "shared/value-equal/different prefixes checked");
    return true;
}

static bool prepared_failures(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {6, 6}, .lengths = {8, 8}, .boundaries = {8, 10}, .count = 2};
    CHECK(prepare(&s, "aa bb abcdefgh zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    uint64_t before = lower_snapshot(&s, h);
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    spacing p = {.stretch = 20, .shrink = 5};
    boundary_policy policy_data = {.backend = &b};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 75);
    q.discretionary_policy = boundary_ordinary;
    q.discretionary_user = &policy_data;
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = boundary_intrinsic,
                                                    .discretionary_intrinsic_user = &policy_data};
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_report sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options, &r) ==
              LITRYN_OK &&
          r.result);
    CHECK(r.interactive.prepared_reuse_edges && r.interactive.selected_certificate_verifications);
    size_t attempts = a.attempts;
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!a.live_count);
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (size_t i = 1; i <= attempts; ++i)
    {
        a = (test_allocator_state){.fail_on_attempt = i};
        r = sentinel;
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options,
                                                           &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    }
    for (unsigned failure = 0; failure < 3; ++failure)
    {
        a = (test_allocator_state){0};
        r = sentinel;
        policy_data.fail = failure == 0;
        b.failure = failure == 1 ? 1 : failure == 2 ? 4 : 0;
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options,
                                                           &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    }
    b.failure = 0;
    policy_data.fail = false;
    a = (test_allocator_state){0};
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options, &r) ==
              LITRYN_OK &&
          r.result);
    CHECK(a.attempts == attempts);
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!a.live_count);
    printf(
        "prepared allocation sweep=%zu; certificate/resolver/shaper errors atomic; retry READY\n",
        attempts);
    CHECK(before == lower_snapshot(&s, h));
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

#ifdef LITRYN_TEST_LIANG
static bool prepared_real_locality(bool bounded)
{
    const size_t unrelated[] = {0, 100, 1000};
    uint64_t expected = 0;
    uint64_t expected_work = 0;
    size_t attempts = 0;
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
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_liang_context context = {.allocator = litryn_allocator_system(),
                                                    .registry = test_hyphenation()};
        litryn_hyphenation_request hq = {.linebreak = s.breaks.result,
                                         .provider = litryn_hyphenation_liang_provide,
                                         .provider_user = &context};
        litryn_hyphenation_report hr;
        CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &hr) == LITRYN_OK &&
              hr.result);
        spacing p = {.stretch = 20, .shrink = 5};
        litryn_paragraph_optimizer_request q = request(&s, hr.result, &b, &p, 95);
        litryn_paragraph_interactive_options options = {
            .spacing_intrinsic = intrinsic,
            .spacing_intrinsic_user = &p,
            .discretionary_intrinsic = bounded ? certify_bounded : certify_simple,
            .discretionary_intrinsic_user = &b};
        CHECK(prepared_differential(&q, &options, NULL));
        test_allocator_state allocator = {0};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&allocator), &q,
                                                           &options, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        uint64_t value = value_fingerprint(&v);
        uint64_t work = fast_work_fingerprint(&r.interactive);
        if (!n)
        {
            expected = value;
            expected_work = work;
            attempts = allocator.attempts;
        }
        CHECK(value == expected && work == expected_work && attempts == allocator.attempts &&
              r.interactive.prepared_reuse_edges);
        CHECK(!bounded ||
              (r.interactive.compact_prefix_prepared_edges && r.interactive.prepared_prefix_facts));
        printf(
            "prepared locality bounded=%u unrelated=%zu allocations=%zu preparations=%zu reuse=%zu "
            "policy=%zu shaper=%zu prefix_safe=%zu prefix_prepared=%zu facts=%zu value=%llx "
            "work=%llx\n",
            bounded, unrelated[n], attempts, r.interactive.prepared_boundaries,
            r.interactive.prepared_reuse_edges, r.interactive.ordinary_discretionary_search_calls,
            r.interactive.search_shaper_calls, r.interactive.compact_prefix_safe_edges,
            r.interactive.compact_prefix_prepared_edges, r.interactive.prepared_prefix_facts,
            (unsigned long long)value, (unsigned long long)work);
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!allocator.live_count);
        litryn_hyphenation_destroy(hr.result);
        cleanup(&s);
    }
    return true;
}
#endif

static bool prepared_spacing_contract(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {6}, .lengths = {8}, .boundaries = {10}, .count = 1};
    CHECK(prepare(&s, "aa bb abcdefgh zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing unused = {0};
    certificate_policy sp = {.suppressed_byte = 2, .unsuppressed_byte = SIZE_MAX};
    boundary_policy dp = {.backend = &b};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &unused, 75);
    q.spacing_policy = certified_final;
    q.spacing_user = &sp;
    q.discretionary_policy = boundary_ordinary;
    q.discretionary_user = &dp;
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = certified_intrinsic,
                                                    .spacing_intrinsic_user = &sp,
                                                    .discretionary_intrinsic = boundary_intrinsic,
                                                    .discretionary_intrinsic_user = &dp};
    litryn_paragraph_interactive_work w;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.prepared_reuse_edges && w.uncertified_suppressed_edges);
    dp.kind = 2;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.prepared_fallback_spacing && !w.prepared_reuse_edges && sp.generated_calls);
    dp.kind = 0;
    q.spacing_policy = NULL;
    options.spacing_intrinsic = NULL;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.prepared_reuse_edges && !w.intrinsic_calls);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    puts("prepared middle needs only unsuppressed certificates; generated LEFT spaces remain "
         "ordinary-policy exact");
    return true;
}

/* Unsafe original concatenation widens the automatic LEFT patch back over an original
 * space. With spacing alone (no tracking, fitting or reconstruction certificate),
 * that space borrows its original certificate after exact request identity, so
 * the prepared fact replaces per-start materialization with identical selection. */
static bool prepared_original_space(void)
{
    size_t reuse = 0;
    size_t visits = 0;
    for (unsigned kind = 0; kind < 3; kind += 2)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 10,
                     .mark_advance = 5,
                     .concat_unsafe_start = 6,
                     .concat_unsafe_end = 10};
        language l = {.words = {6}, .lengths = {8}, .boundaries = {10}, .count = 1};
        CHECK(prepare(&s, "aa bb abcdefgh zz", 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &l, &h));
        spacing p = {.stretch = 20, .shrink = 5};
        boundary_policy dp = {.backend = &b, .kind = kind};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 75);
        q.discretionary_policy = boundary_ordinary;
        q.discretionary_user = &dp;
        litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic =
                                                            boundary_intrinsic,
                                                        .discretionary_intrinsic_user = &dp};
        for (int64_t width = 35; width < 130; width += 15)
        {
            q.max_inline_advance = width;
            litryn_paragraph_interactive_work w;
            CHECK(prepared_differential(&q, &options, &w));
            CHECK(!w.tracking_cluster_queries && !w.reconstruction_preparations);
            if (kind == 2)
            {
                /* A generated LEFT space has no original identity to borrow. */
                CHECK(!w.prepared_reuse_edges);
                continue;
            }
            CHECK(!w.prepared_fallback_spacing && !w.compact_prefix_fallback_spacing);
            reuse += w.prepared_reuse_edges;
            visits += w.patch_space_visits;
        }
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    CHECK(reuse && visits);
    printf("prepared LEFT original spaces reuse=%zu patch-space visits=%zu\n", reuse, visits);
    return true;
}

typedef struct borrowed_certificate
{
    backend *backend;
    unsigned char bytes[3];
    bool overwritten;
} borrowed_certificate;

static litryn_result borrowed_intrinsic(void *user, const litryn_discretionary_intrinsic_request *q,
                                        litryn_discretionary_intrinsic_certificate *out)
{
    borrowed_certificate *p = user;
    litryn_result status = certify_simple(p->backend, q, out);
    memcpy(p->bytes, "‐", 3);
    out->transform.left.utf8 = p->bytes;
    return status;
}

static litryn_result overwrite_certificate_font(void *user,
                                                const litryn_typesetting_font_request *q,
                                                litryn_typesetting_font *out)
{
    borrowed_certificate *p = user;
    memset(p->bytes, 0xff, sizeof(p->bytes));
    p->overwritten = true;
    return font(p->backend, q, out);
}

static bool prepared_borrowed_bytes(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {6, 6}, .lengths = {8, 8}, .boundaries = {8, 10}, .count = 2};
    CHECK(prepare(&s, "aa bb abcdefgh zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing p = {.stretch = 20, .shrink = 5};
    borrowed_certificate bytes = {.backend = &b};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 75);
    q.resolve_font = overwrite_certificate_font;
    q.font_user = &bytes;
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = borrowed_intrinsic,
                                                    .discretionary_intrinsic_user = &bytes};
    litryn_paragraph_interactive_work w;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(bytes.overwritten && w.prepared_reuse_edges && w.selected_certificate_verifications);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    puts("certificate bytes copied before resolver overwrites borrowed storage");
    return true;
}

static bool prepared_suite(void)
{
    CHECK(prepared_matrix());
    CHECK(prepared_lie());
    CHECK(prepared_seeded());
    CHECK(prepared_bot_and_identity());
    CHECK(prepared_failures());
    CHECK(prepared_spacing_contract());
    CHECK(prepared_original_space());
    CHECK(prepared_borrowed_bytes());
#ifdef LITRYN_TEST_LIANG
    CHECK(prepared_real_locality(false));
    CHECK(prepared_real_locality(true));
#endif
    return true;
}
