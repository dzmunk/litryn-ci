/* Incoming-prefix certificates and exact-reference differential witnesses. */
typedef struct prefix_policy
{
    backend *backend;
    unsigned kind;
    bool bounded, lie, unavailable, fail_floor;
    size_t certificates, higher_floors;
} prefix_policy;

static void prefix_transform(const litryn_discretionary_intrinsic_request *q, unsigned kind,
                             litryn_line_discretionary_transform *t)
{
    *t = (litryn_line_discretionary_transform){.left = {.logical_start = q->trigger_start,
                                                        .logical_length = q->trigger_length,
                                                        .utf8 = (const unsigned char *)"‐",
                                                        .length = 3},
                                               .right = {.logical_start = q->boundary}};
    if (kind == 1) /* A transformed space must never reach intrinsic spacing. */
    {
        t->right.utf8 = (const unsigned char *)" ";
        t->right.length = 1;
    }
    if (kind == 2 && q->right_run.record) /* A genuine deletion-only kept RIGHT patch. */
        t->right.logical_length =
            q->right_run.logical_start + q->right_run.record->logical_length - q->boundary;
    if (kind == 3)
    {
        t->right.utf8 = (const unsigned char *)"X";
        t->right.length = 1;
        t->right.logical_length = 1;
    }
    if (kind == 5) /* Generated non-space insertion. */
    {
        t->right.utf8 = (const unsigned char *)"X";
        t->right.length = 1;
    }
}

static litryn_result prefix_ordinary(void *user, const litryn_line_discretionary_policy_request *q,
                                     litryn_line_discretionary_transform *t, bool *available)
{
    prefix_policy *p = user;
    ++p->backend->policies;
    p->higher_floors += q->left_transform_floor > q->line_start;
    litryn_discretionary_intrinsic_request value = {.trigger_start = q->trigger_start,
                                                    .trigger_length = q->trigger_length,
                                                    .boundary = q->boundary,
                                                    .right_run = q->right_run};
    prefix_transform(&value, p->kind, t);
    if (p->fail_floor && q->left_transform_floor > q->line_start &&
        q->left_transform_floor > q->left_run.logical_start)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    if (p->kind == 4 && q->left_transform_floor > q->line_start &&
        q->left_transform_floor > q->left_run.logical_start)
    {
        /* Equal advance to the mark: only byte verification can detect the lie. */
        t->left.utf8 = (const unsigned char *)"+";
        t->left.length = 1;
    }
    *available = !(p->unavailable && q->boundary == 16);
    return LITRYN_OK;
}

static litryn_result prefix_intrinsic(void *user, const litryn_discretionary_intrinsic_request *q,
                                      litryn_discretionary_intrinsic_certificate *out)
{
    prefix_policy *p = user;
    ++p->certificates;
    *out = (litryn_discretionary_intrinsic_certificate){
        .kind = LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM,
        .bounded_floor_valid = p->bounded || p->lie};
    prefix_transform(q, p->kind, &out->transform);
    if (p->unavailable && q->boundary == 16)
        out->kind = LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE;
    return LITRYN_OK;
}

static bool prefix_chain(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing p = {.stretch = 20, .shrink = 5};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 85);
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = certify_bounded,
                                                    .discretionary_intrinsic_user = &b};
    litryn_paragraph_interactive_work w;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.compact_prefix_prepared_edges && w.compact_prefix_safe_edges &&
          w.prepared_boundaries == 3);
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                       &r) == LITRYN_OK &&
          r.result);
    CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
    CHECK(v.line_count == 4 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 8 &&
          litryn_paragraph_optimizer_line_at(v.result, 1).selected.consumed_boundary == 16 &&
          litryn_paragraph_optimizer_line_at(v.result, 2).selected.consumed_boundary == 24);
    CHECK(r.interactive.selected_certificate_verifications == 3);
    CHECK(exhaustive(&s, &q, &v));
    printf(
        "prefix A->B->C: safe=%zu prepared=%zu full=%zu preparations=%zu verified=%zu value=%llx\n",
        w.compact_prefix_safe_edges, w.compact_prefix_prepared_edges, w.materializations,
        w.prepared_boundaries, w.selected_certificate_verifications,
        (unsigned long long)value_fingerprint(&v));
    litryn_paragraph_optimizer_destroy(r.result);
    /* The no-prefix certificate alone is independent and insufficient for bounded reuse. */
    options.discretionary_intrinsic = certify_simple;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(!w.compact_prefix_prepared_edges && w.compact_prefix_fallback_floor_certificate &&
          w.prepared_reuse_edges);
    prefix_policy dp = {.backend = &b, .kind = 4};
    q.discretionary_policy = prefix_ordinary;
    q.discretionary_user = &dp;
    options.discretionary_intrinsic = prefix_intrinsic;
    options.discretionary_intrinsic_user = &dp;
    b.mark_advance = 10;
    q.max_inline_advance = 90;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(dp.higher_floors && w.compact_prefix_fallback_floor_certificate &&
          w.prepared_reuse_edges);
    dp.lie = true;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_report sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    r = sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    puts("bounded-floor policy: withheld certificate stays exact; selected equal-width byte lie "
         "fails atomically");
    dp = (prefix_policy){.backend = &b, .bounded = true, .unavailable = true};
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.prepared_unavailable_edges && w.discretionary_certified_unavailable == 1 &&
          w.bounded_floor_certificates == 3);
    dp = (prefix_policy){.backend = &b, .fail_floor = true};
    for (unsigned interactive = 0; interactive < 2; ++interactive)
    {
        a = (test_allocator_state){0};
        r = sentinel;
        litryn_result status =
            interactive ? litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q,
                                                                       &options, &r)
                        : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r);
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && !memcmp(&r, &sentinel, sizeof(r)) &&
              !a.live_count);
    }

    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool prefix_matrix(void)
{
    const char *texts[] = {"aa bb abcdefghijklmnop zz",
                           "aa bb ab­cdefghijklmnop zz",
                           "aa bb abcdefghijklmnop\\newline()zz",
                           "aa bb abcdefghijklmnop\xe2\x80\xa8zz",
                           "aa bb abcdefghijklmnop\xe2\x80\xa8",
                           "aa bb abcdefghijklmnop\\space()zz",
                           "aa bb abcאבגdef zz",
                           "אב גד אבגדהוזחטיכלמנסעפצקרשת אב",
                           "aa bb abcdefgh\\format(font-size: 1.5em){ijkl}mnop zz",
                           "aa bb abcdefghijklmnop zz"};
    size_t safe = 0;
    size_t prepared = 0;
    size_t spaces = 0;
    size_t bidi = 0;
    size_t joins = 0;
    size_t kind = 0;
    for (unsigned ti = 0; ti < 10; ++ti)
        for (unsigned variant = 0; variant < 6; ++variant)
        {
            setup s = {0};
            backend b = {.concat = true,
                         .patch_advance = 10,
                         .mark_advance = 5,
                         .negative = variant == 1,
                         .nonmonotonic = variant == 2,
                         .multiple = variant == 3,
                         .split_faces = variant == 4};
            CHECK(prepare(&s, texts[ti], 0, &b,
                          ti == 7 || ti == 9 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_AUTO));
            language l = {.words = {6, 6, 6},
                          .lengths = {16, 16, 16},
                          .boundaries = {10, 12, 18},
                          .count = 3};
            if (ti == 1)
                l = (language){
                    .words = {6, 6}, .lengths = {18, 18}, .boundaries = {14, 20}, .count = 2};
            if (ti == 6)
                l = (language){
                    .words = {6, 6}, .lengths = {12, 12}, .boundaries = {9, 17}, .count = 2};
            if (ti == 7)
                l = (language){.words = {10, 10, 10},
                               .lengths = {44, 44, 44},
                               .boundaries = {20, 32, 44},
                               .count = 3};
            litryn_hyphenation_result *h;
            CHECK(hyphenate(&s, &l, &h));
            spacing p = {.stretch = 20, .shrink = 5};
            prefix_policy dp = {.backend = &b, .bounded = true, .kind = variant};
            litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 85);
            q.discretionary_policy = prefix_ordinary;
            q.discretionary_user = &dp;
            if (variant == 4)
                dp.bounded = false;
            litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                            .spacing_intrinsic_user = &p,
                                                            .discretionary_intrinsic =
                                                                prefix_intrinsic,
                                                            .discretionary_intrinsic_user = &dp};
            litryn_paragraph_interactive_work w;
            CHECK(prepared_differential(&q, &options, &w));
            safe += w.compact_prefix_safe_edges;
            prepared += w.compact_prefix_prepared_edges;
            spaces += w.compact_prefix_fallback_spacing;
            bidi += w.compact_prefix_fallback_bidi;
            joins += w.compact_prefix_fallback_join;
            kind += w.compact_prefix_fallback_kind;
            if (ti == 0 && variant == 0)
                CHECK(w.compact_prefix_fallback_join);
            /* Text against its paragraph's direction (Hebrew in a left-to-right paragraph, Latin
             * in a right-to-left one): a patch at one embedded level composes as any other. */
            if ((ti == 6 || ti == 9) && variant == 0)
                CHECK(!w.compact_prefix_fallback_bidi && w.compact_prefix_safe_edges);
            if (ti == 9 && variant == 0)
                CHECK(w.compact_prefix_prepared_edges && w.prepared_reuse_edges);
            if (variant == 2)
                CHECK(w.compact_prefix_fallback_spacing || !w.prepared_reuse_edges);
            if (variant == 1)
                CHECK(!w.compact_prefix_safe_edges && !w.compact_prefix_prepared_edges);
            if (ti == 7 && variant == 0)
                CHECK(w.compact_prefix_safe_edges && w.compact_prefix_prepared_edges);
            litryn_hyphenation_destroy(h);
            cleanup(&s);
        }
    CHECK(safe && prepared && spaces && joins);
    /* What a broken word leaves is its break's own, whichever line ended there: that never makes
     * the line after it one the index does not hold. */
    CHECK(!kind);
    printf(
        "prefix matrix safe=%zu prepared=%zu space/empty=%zu bidi=%zu join=%zu exact-origin=%zu\n",
        safe, prepared, spaces, bidi, joins, kind);
    return true;
}

static bool prefix_seeded(void)
{
    uint32_t seed = UINT32_C(0x70726678);
    for (unsigned i = 0; i < 96; ++i)
    {
        seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 10,
                     .mark_advance = 5,
                     .multiple = (seed & 16) != 0,
                     .negative = (seed & 32) != 0,
                     .seed = (seed & 64) ? seed : 0};
        CHECK(prepare(&s, "aa bb abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
        language l = {
            .words = {6, 6, 6}, .lengths = {26, 26, 26}, .boundaries = {10, 16, 26}, .count = 3};
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &l, &h));
        spacing p = {.stretch = seed % 30, .shrink = seed % 10};
        prefix_policy dp = {.backend = &b, .kind = seed % 6, .bounded = (seed & 8) != 0};
        if (dp.kind == 4)
            dp.bounded = false;
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 30 + seed % 130);
        q.discretionary_policy = prefix_ordinary;
        q.discretionary_user = &dp;
        litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = prefix_intrinsic,
                                                        .discretionary_intrinsic_user = &dp};
        CHECK(prepared_differential(&q, &options, NULL));
        if (i < 8)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(optimize(&q, &r, &v));
            CHECK(exhaustive(&s, &q, &v));
            litryn_paragraph_optimizer_destroy(r.result);
        }
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    puts("prefix seeded v1 seed=70726678 cases=96; eight exhaustive path oracles");
    return true;
}

static bool prefix_queries(litryn_font_expansion_policy_fn expansion, void *expansion_user,
                           litryn_font_expansion_intrinsic_policy_fn certificate)
{
    setup s = {0};
    backend backend_state = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language lp = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &backend_state,
                  LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    spacing p = {.stretch = 20, .shrink = 5};
    litryn_paragraph_optimizer_request q = request(&s, h, &backend_state, &p, 85);
    q.expansion_policy = expansion;
    q.expansion_user = expansion_user;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_result storage = {.allocator = test_allocator_make(&a)};
    litryn_optimizer_builder b = {.result = &storage,
                                  .request = &q,
                                  .text = s.tv,
                                  .breaks = s.bv,
                                  .intrinsic = intrinsic,
                                  .intrinsic_user = &p,
                                  .options = {.spacing_intrinsic = intrinsic,
                                              .spacing_intrinsic_user = &p,
                                              .discretionary_intrinsic = certify_bounded,
                                              .discretionary_intrinsic_user = &backend_state,
                                              .expansion_intrinsic = certificate,
                                              .expansion_intrinsic_user = expansion_user}};
    litryn_line_compose_request cq = {.linebreak = q.linebreak,
                                      .max_inline_advance = q.max_inline_advance,
                                      .resolve_font = q.resolve_font,
                                      .font_user = q.font_user,
                                      .shape = q.shape,
                                      .shape_user = q.shape_user,
                                      .policy = q.discretionary_policy,
                                      .policy_user = q.discretionary_user};
    CHECK(litryn_compose_evaluator_create(storage.allocator, &cq, &b.evaluator) == LITRYN_OK);
    CHECK(litryn_optimizer_fast_create(&b) == LITRYN_OK);
    for (size_t paragraph = 0; paragraph < b.text.paragraph_count; ++paragraph)
    {
        CHECK(litryn_optimizer_fast_paragraph(&b, paragraph, true) == LITRYN_OK);
    }
    litryn_line_plan_line line = {.paragraph = 0,
                                  .logical_start = 0,
                                  .visible_end = 8,
                                  .consumed_boundary = 8,
                                  .end = LITRYN_LINEFLOW_SOFT_WRAP,
                                  .source = LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION,
                                  .word_start = 3,
                                  .word_length = 26};
    litryn_compose_preparation first;
    litryn_compose_preparation equal;
    litryn_compose_preparation second;
    CHECK(litryn_compose_prepare(b.evaluator, &line, certify_bounded, &backend_state, &first) ==
              LITRYN_OK &&
          first.boundary);
    CHECK(litryn_compose_prepare(b.evaluator, &line, certify_bounded, &backend_state, &equal) ==
              LITRYN_OK &&
          equal.boundary);
    litryn_compose_prefix *right;
    litryn_compose_prefix *same;
    CHECK(litryn_compose_prepared_prefix(first.boundary, &right) == LITRYN_OK && right);
    CHECK(litryn_compose_prepared_prefix(equal.boundary, &same) == LITRYN_OK && same);
    litryn_compose_prefix_facts facts;
    litryn_compose_prefix_facts other;
    litryn_compose_prefix_get_facts(right, &facts);
    litryn_compose_prefix_get_facts(same, &other);
    CHECK(right != same && litryn_compose_prefix_equal(right, same) && facts.compact &&
          other.compact && facts.logical_start == other.logical_start &&
          facts.logical_end == other.logical_end &&
          facts.natural_advance == other.natural_advance && facts.run_count == other.run_count &&
          facts.cluster_count == other.cluster_count && facts.bidi == other.bidi &&
          facts.spacing == other.spacing);
    line.visible_end = line.consumed_boundary = 16;
    line.source_index = 1;
    CHECK(litryn_compose_prepare(b.evaluator, &line, certify_bounded, &backend_state, &second) ==
              LITRYN_OK &&
          second.boundary);
    litryn_optimizer_candidate prepared = {
        .line = line, .preparation_checked = true, .prepared = second.boundary};
    size_t oi = s.bv.opportunity_count - 1;
    litryn_optimizer_candidate safe = {
        .line = {.source_index = oi,
                 .visible_end =
                     litryn_linebreak_opportunity_at(&s.bv, &(litryn_linebreak_paragraph){0}, oi)
                         .logical_boundary,
                 .consumed_boundary =
                     litryn_linebreak_opportunity_at(&s.bv, &(litryn_linebreak_paragraph){0}, oi)
                         .logical_boundary,
                 .end = LITRYN_LINEFLOW_PARAGRAPH_END},
        .terminal = true};
    if (expansion)
    {
        CHECK(litryn_compose_prepared_measure(b.evaluator, first.boundary) == LITRYN_OK);
        CHECK(litryn_compose_prepared_measure(b.evaluator, equal.boundary) == LITRYN_OK);
        CHECK(litryn_compose_prepared_measure(b.evaluator, second.boundary) == LITRYN_OK);
    }
    size_t attempts = a.attempts;
    size_t shapes = backend_state.shapes;
    size_t fonts = backend_state.fonts;
    size_t policies = backend_state.policies;
    size_t calls = p.calls;
    for (size_t i = 0; i < 10000; ++i)
    {
        litryn_optimizer_evaluated edge = {0};
        CHECK(litryn_optimizer_prefix_facts(&b, i % 2 ? &safe : &prepared, 8, 0,
                                            i % 4 < 2 ? right : same, &edge) == LITRYN_OK &&
              edge.fast && edge.usable);
        litryn_compose_prefix_destroy(edge.composed.prefix);
        CHECK(a.attempts == attempts && backend_state.shapes == shapes &&
              backend_state.fonts == fonts && backend_state.policies == policies &&
              p.calls == calls);
    }
    CHECK(b.report.interactive.compact_prefix_safe_edges == 5000 &&
          b.report.interactive.compact_prefix_prepared_edges == 5000);
    if (expansion)
        printf("expansion-enabled ");
    printf("10000 compact prefix queries: %zu fixed setup allocations; 5000 safe + 5000 prepared; "
           "no shaping/spacing callbacks\n",
           attempts);
    /* A separate exact-produced equal value retains exact-origin eligibility. */
    line.source_index = 0;
    line.visible_end = line.consumed_boundary = 8;
    litryn_compose_evaluation exact;
    CHECK(litryn_compose_evaluate(b.evaluator, &line, NULL, 0, &exact) == LITRYN_OK &&
          exact.prefix);
    CHECK(litryn_compose_prefix_equal(exact.prefix, right));
    litryn_compose_prefix_get_facts(exact.prefix, &other);
    CHECK(other.origin == LITRYN_COMPOSE_PREFIX_EXACT_DISCRETIONARY && !other.compact);
    litryn_optimizer_evaluated rejected = {0};
    CHECK(litryn_optimizer_prefix_facts(&b, &safe, 8, 0, exact.prefix, &rejected) == LITRYN_OK &&
          !rejected.fast);
    litryn_compose_prefix_destroy(exact.prefix);
    litryn_compose_prefix_destroy(right);
    litryn_compose_prefix_destroy(same);
    litryn_compose_prepared_destroy(first.boundary);
    litryn_compose_prepared_destroy(equal.boundary);
    litryn_compose_prepared_destroy(second.boundary);
    litryn_optimizer_fast_destroy(&b);
    litryn_compose_evaluator_destroy(b.evaluator);
    CHECK(!a.live_count && !a.metadata_error);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool prefix_failures(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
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
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 85);
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = certify_bounded,
                                                    .discretionary_intrinsic_user = &b};
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_report sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options, &r) ==
              LITRYN_OK &&
          r.result);
    CHECK(r.interactive.compact_prefix_prepared_edges &&
          r.interactive.selected_certificate_verifications == 3);
    size_t attempts = a.attempts;
    litryn_paragraph_optimizer_destroy(r.result);
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (size_t i = 1; i <= attempts; ++i)
    {
        a = (test_allocator_state){.fail_on_attempt = i};
        r = sentinel;
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options,
                                                           &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    }
    a = (test_allocator_state){0};
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options, &r) ==
              LITRYN_OK &&
          r.result);
    CHECK(a.attempts == attempts && lower_snapshot(&s, h) == before);
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!a.live_count && !a.metadata_error);
    printf("prefix A->B->C allocation sweep=%zu; detached source/CST, immutable lower values, "
           "retry READY\n",
           attempts);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool prefix_unsafe_origin(void)
{
    setup s = {0};
    backend backend_state = {.concat = true, .unsafe_spaces = true, .patch_advance = 10};
    CHECK(prepare(&s, "aa bbbb zz", 0, &backend_state, LITRYN_TYPESETTING_AUTO));
    language l = {0};
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing p = {0};
    litryn_paragraph_optimizer_request q = request(&s, h, &backend_state, &p, 45);
    litryn_paragraph_optimizer_result storage = {.allocator = litryn_allocator_system()};
    litryn_optimizer_builder b = {.result = &storage,
                                  .request = &q,
                                  .text = s.tv,
                                  .breaks = s.bv,
                                  .intrinsic = intrinsic,
                                  .intrinsic_user = &p};
    litryn_line_compose_request cq = {.linebreak = q.linebreak,
                                      .max_inline_advance = q.max_inline_advance,
                                      .resolve_font = q.resolve_font,
                                      .font_user = q.font_user,
                                      .shape = q.shape,
                                      .shape_user = q.shape_user,
                                      .policy = q.discretionary_policy,
                                      .policy_user = q.discretionary_user};
    CHECK(litryn_compose_evaluator_create(storage.allocator, &cq, &b.evaluator) == LITRYN_OK);
    CHECK(litryn_optimizer_fast_create(&b) == LITRYN_OK);
    for (size_t paragraph = 0; paragraph < b.text.paragraph_count; ++paragraph)
    {
        CHECK(litryn_optimizer_fast_paragraph(&b, paragraph, true) == LITRYN_OK);
    }
    CHECK(litryn_linebreak_opportunity_at(&s.bv, &(litryn_linebreak_paragraph){0}, 0).safety ==
          LITRYN_LINEBREAK_REQUIRES_RESHAPE);
    litryn_line_plan_line line = {.source_index = 0,
                                  .visible_end = 3,
                                  .consumed_boundary = 3,
                                  .end = LITRYN_LINEFLOW_SOFT_WRAP};
    litryn_compose_evaluation exact;
    CHECK(litryn_compose_evaluate(b.evaluator, &line, NULL, 0, &exact) == LITRYN_OK &&
          exact.prefix);
    litryn_compose_prefix_facts f;
    litryn_compose_prefix_get_facts(exact.prefix, &f);
    CHECK(f.origin == LITRYN_COMPOSE_PREFIX_RECONSTRUCTION && !f.compact);
    litryn_optimizer_candidate c = {.terminal = true,
                                    .line = {.source_index = s.bv.opportunity_count - 1,
                                             .visible_end = s.text.utf8_length,
                                             .consumed_boundary = s.text.utf8_length,
                                             .end = LITRYN_LINEFLOW_PARAGRAPH_END}};
    litryn_optimizer_evaluated edge = {0};
    CHECK(litryn_optimizer_prefix_facts(&b, &c, 3, 0, exact.prefix, &edge) == LITRYN_OK &&
          !edge.fast);
    CHECK(b.report.interactive.compact_prefix_fallback_kind == 1);
    litryn_compose_prefix_destroy(exact.prefix);
    litryn_optimizer_fast_destroy(&b);
    litryn_compose_evaluator_destroy(b.evaluator);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    puts("unsafe reconstruction prefix stays exact");
    return true;
}

static bool prefix_spacing(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {3, 3}, .lengths = {8, 8}, .boundaries = {6, 9}, .count = 2};
    CHECK(prepare(&s, "aa abcdefgh zz cc dd", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing unused = {0};
    certificate_policy p = {.suppressed_byte = 14,
                            .unsuppressed_byte = SIZE_MAX,
                            .bad_start = 6,
                            .bad_end = 15,
                            .invalid = true};
    prefix_policy dp = {.backend = &b, .bounded = true};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &unused, 85);
    q.spacing_policy = certified_final;
    q.spacing_user = &p;
    q.discretionary_policy = prefix_ordinary;
    q.discretionary_user = &dp;
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = certified_intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = prefix_intrinsic,
                                                    .discretionary_intrinsic_user = &dp};
    litryn_paragraph_interactive_work w;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.compact_prefix_safe_edges && w.uncertified_suppressed_edges && p.bad_calls);
    p.invalid = false;
    dp.kind = 1;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(!w.compact_prefix_safe_edges && !w.compact_prefix_prepared_edges &&
          w.compact_prefix_fallback_spacing && p.generated_calls);
    dp.kind = 0;
    p.unsuppressed_byte = 14;
    CHECK(prepared_differential(&q, &options, &w));
    CHECK(w.uncertified_unsuppressed_edges);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    puts("prefix spacing: uncertified suffix/middle exact; generated RIGHT spaces never reach "
         "intrinsic");
    return true;
}

static bool prefix_metrics(void)
{
    for (unsigned mode = 0; mode < 5; ++mode)
    {
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 10,
                     .mark_advance = 5,
                     .negative = mode == 0,
                     .nonmonotonic = mode == 1,
                     .multiple = mode == 2,
                     .split_faces = mode == 3,
                     .seed = mode == 4 ? UINT32_C(0x7182) : 0};
        language l = {
            .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
        CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &l, &h));
        /* Stretch enough that the hyphenated lines, whose prefixes these edges follow, are
         * within tolerance in every face (seeded advances run wide). */
        spacing p = {.stretch = 80, .shrink = 5};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 85);
        litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_interactive_work w;
        CHECK(prepared_differential(&q, &options, &w));
        CHECK(w.compact_prefix_safe_edges && w.compact_prefix_prepared_edges);
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    puts("compact prefix metrics: negative/backtracking/multiple-glyph/multiple-face/signed seeded "
         "values match exact");
    return true;
}

static bool prefix_suite(void)
{
    CHECK(prefix_metrics());
    CHECK(prefix_spacing());
    CHECK(prefix_queries(NULL, NULL, NULL));
    CHECK(prefix_failures());
    CHECK(prefix_unsafe_origin());
    CHECK(prefix_chain());
    CHECK(prefix_matrix());
    CHECK(prefix_seeded());
    return true;
}
