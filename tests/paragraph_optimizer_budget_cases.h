/* Search admission is independent of allocator quotas and ordinary work reports. */
static litryn_paragraph_work_budget search_allowance(size_t amount)
{
    litryn_paragraph_work_budget b = {.exhausted = LITRYN_PARAGRAPH_WORK_COUNT};
    for (size_t i = 0; i < LITRYN_PARAGRAPH_WORK_COUNT; ++i)
    {
        b.remaining[i] = amount;
    }
    return b;
}

static litryn_result budget_build(litryn_allocator allocator,
                                  const litryn_paragraph_optimizer_request *q,
                                  const litryn_paragraph_interactive_options *options,
                                  unsigned mode, litryn_paragraph_optimizer_report *out)
{
    return mode ? litryn_paragraph_optimizer_build_interactive(allocator, q,
                                                               mode == 2 ? options : NULL, out)
                : litryn_paragraph_optimizer_build(allocator, q, out);
}

static bool budget_case(const char *text, unsigned transformed)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    if (transformed == 2)
    {
        l = (language){.words = {0, 0}, .lengths = {8, 8}, .boundaries = {3, 5}, .count = 2};
    }
    spacing p = {.stretch = 20, .shrink = 5};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    uint64_t lower = lower_snapshot(&s, h);
    uint64_t expected_value = 0;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 45);
        litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        test_allocator_state a = {0};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(budget_build(test_allocator_make(&a), &q, &options, mode, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        uint64_t expected = fingerprint(&v, &r.work);
        if (!mode)
        {
            expected_value = value_fingerprint(&v);
        }
        CHECK(value_fingerprint(&v) == expected_value);
        litryn_paragraph_optimizer_work work = r.work;
        size_t preparations = r.interactive.discretionary_certificate_calls;
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);

        litryn_paragraph_work_budget budget = search_allowance(SIZE_MAX);
        q.work_budget = &budget;
        a = (test_allocator_state){0};
        CHECK(budget_build(test_allocator_make(&a), &q, &options, mode, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
              fingerprint(&v, &r.work) == expected);
        size_t attempts = a.attempts;
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        CHECK(budget.exhausted == LITRYN_PARAGRAPH_WORK_COUNT);
        size_t used[LITRYN_PARAGRAPH_WORK_COUNT];
        for (size_t i = 0; i < LITRYN_PARAGRAPH_WORK_COUNT; ++i)
        {
            used[i] = SIZE_MAX - budget.remaining[i];
        }
        CHECK(used[LITRYN_PARAGRAPH_WORK_CANDIDATES] == work.candidates);
        CHECK(used[LITRYN_PARAGRAPH_WORK_STATES] == work.states);
        CHECK(used[LITRYN_PARAGRAPH_WORK_EDGES] == work.edges);
        CHECK(used[LITRYN_PARAGRAPH_WORK_MATERIALIZATIONS] ==
              work.materialized_edges + preparations);
        if (mode == 2)
        {
            CHECK(transformed ? preparations > 0 : work.materialized_edges == 0);
        }

        /* Every partial budget, including failures while cached RIGHT patches are
         * alive, must leave the report untouched and release all staging. */
        litryn_paragraph_optimizer_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        for (size_t kind = 0; kind < LITRYN_PARAGRAPH_WORK_COUNT; ++kind)
        {
            for (size_t limit = 0; limit < used[kind]; ++limit)
            {
                budget = search_allowance(SIZE_MAX);
                budget.remaining[kind] = limit;
                a = (test_allocator_state){0};
                r = sentinel;
                CHECK(budget_build(test_allocator_make(&a), &q, &options, mode, &r) ==
                      LITRYN_ERROR_LIMIT);
                CHECK(!memcmp(&r, &sentinel, sizeof(r)));
                CHECK(!a.live_count && !a.metadata_error);
                CHECK(budget.remaining[kind] == 0 && budget.exhausted == kind);
                CHECK(lower_snapshot(&s, h) == lower);
            }
        }
        /* Exact admission boundary succeeds; there is no sentinel/unlimited zero. */
        budget = search_allowance(0);
        memcpy(budget.remaining, used, sizeof(used));
        a = (test_allocator_state){0};
        CHECK(budget_build(test_allocator_make(&a), &q, &options, mode, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
              fingerprint(&v, &r.work) == expected);
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        for (size_t i = 0; i < LITRYN_PARAGRAPH_WORK_COUNT; ++i)
        {
            CHECK(budget.remaining[i] == 0);
        }
        CHECK(budget.exhausted == LITRYN_PARAGRAPH_WORK_COUNT);
        r = sentinel;
        CHECK(budget_build(test_allocator_make(&a), &q, &options, mode, &r) == LITRYN_ERROR_LIMIT);
        CHECK(budget.exhausted == LITRYN_PARAGRAPH_WORK_CANDIDATES);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);

        for (size_t i = 1; i <= attempts; ++i)
        {
            budget = search_allowance(SIZE_MAX);
            a = (test_allocator_state){.fail_on_attempt = i};
            r = sentinel;
            CHECK(budget_build(test_allocator_make(&a), &q, &options, mode, &r) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
            CHECK(budget.exhausted == LITRYN_PARAGRAPH_WORK_COUNT);
        }
        printf("search budget mode=%u transformed=%u candidates=%zu states=%zu edges=%zu "
               "materializations=%zu allocation-sites=%zu\n",
               mode, transformed, used[0], used[1], used[2], used[3], attempts);
    }
    CHECK(lower_snapshot(&s, h) == lower);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool budget_unit_oracle(void)
{
    setup s = {0};
    backend b = {0};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, "abc", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        /* One final opportunity, one root and one destination, one predecessor
         * edge. Interactive original geometry needs no materialization. */
        litryn_paragraph_work_budget budget = {.remaining = {1, 2, 1, mode ? 0 : 1},
                                               .exhausted = LITRYN_PARAGRAPH_WORK_COUNT};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 45);
        q.spacing_policy = NULL;
        q.work_budget = &budget;
        litryn_paragraph_optimizer_report r;
        CHECK(budget_build(litryn_allocator_system(), &q, NULL, mode, &r) == LITRYN_OK && r.result);
        for (size_t i = 0; i < LITRYN_PARAGRAPH_WORK_COUNT; ++i)
        {
            CHECK(!budget.remaining[i]);
        }
        CHECK(budget.exhausted == LITRYN_PARAGRAPH_WORK_COUNT);
        CHECK(!b.fonts && !b.shapes && !b.policies);
        litryn_paragraph_optimizer_destroy(r.result);
    }
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool search_budgets(void)
{
    return budget_unit_oracle() && budget_case("aa bb cc\n\ndd ee ff", 0) &&
           budget_case("ab­cdef­gh ij kl", 1) && budget_case("abcdefgh ij kl", 2);
}
