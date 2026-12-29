/* Test-only differential fixtures sharing the reference test's fake callbacks and
 * canonical value fingerprint; no production implementation is included here. */
static uint64_t value_fingerprint(const litryn_paragraph_optimizer_view *v)
{
    return fingerprint_fields(v, false, &(litryn_paragraph_optimizer_work){0});
}

static litryn_result intrinsic(void *user, const litryn_spacing_intrinsic_request *q,
                               litryn_spacing_intrinsic_certificate *out)
{
    (void)q;
    *out = (litryn_spacing_intrinsic_certificate){.unsuppressed_valid = true,
                                                  .suppressed_valid = true};
    return capacity(user, &(litryn_spacing_policy_request){0}, &out->capacity);
}

static litryn_result certify_simple(void *user, const litryn_discretionary_intrinsic_request *q,
                                    litryn_discretionary_intrinsic_certificate *out)
{
    backend *b = user;
    if (b->policy_kind || b->failure)
    {
        *out = (litryn_discretionary_intrinsic_certificate){0};
        return LITRYN_OK;
    }
    *out = (litryn_discretionary_intrinsic_certificate){
        .kind = LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM,
        .transform = {.left = {.logical_start = q->trigger_start,
                               .logical_length = q->trigger_length,
                               .utf8 = (const unsigned char *)"‐",
                               .length = 3},
                      .right = {.logical_start = q->boundary}}};
    return LITRYN_OK;
}

static litryn_result certify_bounded(void *user, const litryn_discretionary_intrinsic_request *q,
                                     litryn_discretionary_intrinsic_certificate *out)
{
    litryn_result status = certify_simple(user, q, out);
    out->bounded_floor_valid = out->kind != LITRYN_DISCRETIONARY_UNCERTIFIED;
    return status;
}

static uint64_t fast_work_fingerprint(const litryn_paragraph_interactive_work *w)
{
    uint64_t h = UINT64_C(1469598103934665603);
    h = hash_value(h, w->paragraphs);
    h = hash_value(h, w->candidates);
    h = hash_value(h, w->active_states);
    h = hash_value(h, w->peak_active_states);
    h = hash_value(h, w->state_merges);
    h = hash_value(h, w->safe_edges);
    h = hash_value(h, w->safe_queries);
    h = hash_value(h, 0); /* A removed always-zero counter's slot: the pins keep their values. */
    h = hash_value(h, w->exact_edges);
    h = hash_value(h, w->materializations);
    h = hash_value(h, w->range_queries);
    h = hash_value(h, w->space_queries);
    h = hash_value(h, w->intrinsic_calls);
    h = hash_value(h, w->unsuppressed_certificates);
    h = hash_value(h, w->suppressed_certificates);
    h = hash_value(h, w->uncertified_unsuppressed_edges);
    h = hash_value(h, w->uncertified_suppressed_edges);
    h = hash_value(h, w->discretionary_certificate_calls);
    h = hash_value(h, w->discretionary_certified);
    h = hash_value(h, w->discretionary_uncertified);
    h = hash_value(h, w->discretionary_certified_unavailable);
    h = hash_value(h, w->prepared_boundaries);
    h = hash_value(h, w->prepared_boundary_refusals);
    h = hash_value(h, w->prepared_boundary_retries);
    h = hash_value(h, w->prepared_reuse_edges);
    h = hash_value(h, w->prepared_unavailable_edges);
    h = hash_value(h, w->prepared_fallback_prefix);
    h = hash_value(h, w->prepared_fallback_start);
    h = hash_value(h, w->prepared_fallback_spacing);
    h = hash_value(h, w->prepared_fallback_empty);
    h = hash_value(h, w->ordinary_discretionary_search_calls);
    h = hash_value(h, w->search_resolver_calls);
    h = hash_value(h, w->search_shaper_calls);
    h = hash_value(h, w->selected_certificate_verifications);
    h = hash_value(h, w->certificate_mismatches);
    h = hash_value(h, w->compact_prefix_candidates);
    h = hash_value(h, w->compact_prefix_safe_edges);
    h = hash_value(h, w->compact_prefix_prepared_edges);
    h = hash_value(h, w->compact_prefix_fallback_kind);
    h = hash_value(h, w->compact_prefix_fallback_spacing);
    h = hash_value(h, w->compact_prefix_fallback_bidi);
    h = hash_value(h, w->compact_prefix_fallback_join);
    h = hash_value(h, w->compact_prefix_fallback_floor_certificate);
    h = hash_value(h, w->compact_prefix_fallback_topology);
    h = hash_value(h, w->bounded_floor_certificates);
    h = hash_value(h, w->prepared_prefix_facts);
    h = hash_value(h, w->incoming_prefix_range_queries);
    h = hash_value(h, w->incoming_prefix_space_queries);
    h = hash_value(h, w->bound_prunes);
    h = hash_value(h, w->fast_paragraphs);
    h = hash_value(h, w->mixed_paragraphs);
    h = hash_value(h, w->exact_fallbacks);
    h = hash_value(h, w->replay_lines);
    return h;
}

static bool differential(const litryn_paragraph_optimizer_request *q, bool indexed,
                         bool expect_safe, litryn_paragraph_interactive_work *work)
{
    litryn_paragraph_optimizer_report exact;
    litryn_paragraph_optimizer_report fast;
    litryn_paragraph_optimizer_view a;
    litryn_paragraph_optimizer_view z;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), q, &exact) == LITRYN_OK);
    CHECK(
        litryn_paragraph_optimizer_build_interactive(
            litryn_allocator_system(), q,
            &(litryn_paragraph_interactive_options){.spacing_intrinsic = indexed ? intrinsic : NULL,
                                                    .spacing_intrinsic_user = q->spacing_user},
            &fast) == LITRYN_OK);
    CHECK(exact.outcome == fast.outcome);
    if (exact.result)
    {
        CHECK(fast.result);
        CHECK(litryn_paragraph_optimizer_get(exact.result, &a) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_get(fast.result, &z) == LITRYN_OK);
        uint64_t af = value_fingerprint(&a);
        uint64_t zf = value_fingerprint(&z);
        if (af != zf)
            fprintf(stderr, "differential width=%lld values=%016llx/%016llx\n",
                    (long long)q->max_inline_advance, (unsigned long long)af,
                    (unsigned long long)zf);
        CHECK(af == zf);
        if (q->flow)
        {
            CHECK(a.line_count == z.line_count);
            for (size_t i = 0; i < a.line_count; ++i)
            {
                const litryn_paragraph_flow_line read_left =
                    litryn_paragraph_optimizer_line_at(a.result, i).flow;
                const litryn_paragraph_flow_line *left = &read_left;
                const litryn_paragraph_flow_line read_right =
                    litryn_paragraph_optimizer_line_at(z.result, i).flow;
                const litryn_paragraph_flow_line *right = &read_right;
                CHECK(left->region == right->region && left->block_start == right->block_start &&
                      left->above == right->above && left->below == right->below &&
                      left->lane == right->lane && left->area == right->area &&
                      litryn_paragraph_optimizer_line_at(a.result, i).selected.measure ==
                          litryn_paragraph_optimizer_line_at(z.result, i).selected.measure);
            }
        }
        if (expect_safe)
        {
            CHECK(fast.work.materialized_edges == 0 && fast.interactive.safe_queries > 0);
            CHECK(!fast.work.reconstructions && !fast.work.discretionaries);
        }
        suite = hash_value(suite, zf);
    }
    else
        CHECK(!fast.result);
    suite = hash_value(suite, fast_work_fingerprint(&fast.interactive));
    if (work)
        *work = fast.interactive;
    litryn_paragraph_optimizer_destroy(exact.result);
    litryn_paragraph_optimizer_destroy(fast.result);
    return true;
}

static bool fast_matrix(void)
{
    const char *texts[] = {"a b c d",
                           "a\\space()b c d",
                           "abc def ghi",
                           "אב ג ד",
                           "abc אב def gh",
                           "a\\format(font-size: 2em){ b} c d",
                           "a b\\newline()c d\\newline()",
                           "a b\342\200\250c d",
                           "hy\302\255phenation xx",
                           "abc def ghi",
                           "a b\n\nc d",
                           "\\strong{ }"};
    size_t cases = 0;
    for (size_t t = 0; t < sizeof(texts) / sizeof(*texts); ++t)
        for (unsigned metrics = 0; metrics < 5; ++metrics)
        {
            setup s = {0};
            backend b = {.negative = metrics == 1,
                         .nonmonotonic = metrics == 2,
                         .multiple = metrics == 3,
                         .empty = metrics == 4};
            CHECK(prepare(&s, texts[t], 0, &b, LITRYN_TYPESETTING_AUTO));
            language lp = {0};
            if (t == 9)
                lp = (language){.words = {0}, .lengths = {3}, .boundaries = {1}, .count = 1};
            litryn_hyphenation_result *h;
            CHECK(hyphenate(&s, &lp, &h));
            for (int64_t width = 20; width <= 80; width += 20)
                for (unsigned capacities = 0; capacities < 3; ++capacities)
                {
                    spacing p = {.stretch = 13, .shrink = 7};
                    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, width);
                    if (!capacities)
                        q.spacing_policy = NULL;
                    litryn_paragraph_interactive_work w;
                    CHECK(differential(&q, capacities == 1, false, &w));
                    if (capacities == 2 && w.paragraphs)
                        CHECK(w.exact_fallbacks && !w.safe_queries);
                    ++cases;
                }
            litryn_hyphenation_destroy(h);
            cleanup(&s);
        }
    printf("interactive differential matrix=%zu\n", cases);
    return true;
}

static bool fast_safe(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a b c d e", 0, &b, LITRYN_TYPESETTING_AUTO));
    language lp = {0};
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    spacing p = {.stretch = 9, .shrink = 3};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 40);
    litryn_paragraph_interactive_work w;
    CHECK(differential(&q, true, true, &w));
    CHECK(w.intrinsic_calls == 4 && !b.shapes && !b.fonts && !b.policies);
    q.spacing_policy = NULL;
    CHECK(differential(&q, false, true, &w));
    CHECK(!w.intrinsic_calls);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

/* LCG version 1, fixed seed; unsigned wrap is intentional. */
static bool fast_seeded(void)
{
    uint32_t seed = UINT32_C(0x6c697472);
    for (unsigned trial = 0; trial < 96; ++trial)
    {
        seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
        char text[128];
        size_t used = 0;
        language lp = {0};
        for (unsigned word = 0; word < 4; ++word)
        {
            size_t start = used;
            unsigned letters = 2 + ((seed >> (word * 3)) & 3);
            for (unsigned j = 0; j < letters; ++j)
            {
                text[used++] = (char)('a' + word);
                if (j == 0 && word == 0 && trial % 3 == 0)
                {
                    text[used++] = (char)0xc2;
                    text[used++] = (char)0xad;
                }
            }
            if (trial % 4 == 0 && word == 1)
            {
                lp.words[0] = start;
                lp.lengths[0] = used - start;
                lp.boundaries[0] = start + 1;
                lp.count = 1;
            }
            text[used++] = word == 3 ? 0 : ' ';
        }
        backend b = {.concat = true,
                     .patch_advance = 10,
                     .mark_advance = 5,
                     .seed = trial % 5 == 0 ? seed : 0,
                     .unsafe_spaces = trial % 7 == 0,
                     .policy_kind = trial % 6};
        setup s = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &lp, &h));
        spacing p = {.stretch = (seed >> 8) % 23, .shrink = (seed >> 16) % 9};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 30 + seed % 90);
        CHECK(differential(&q, true, false, NULL));
        if (trial < 12)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      litryn_allocator_system(), &q,
                      &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                              .spacing_intrinsic_user = &p},
                      &r) == LITRYN_OK);
            if (r.result)
            {
                CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
                CHECK(exhaustive(&s, &q, &v));
                litryn_paragraph_optimizer_destroy(r.result);
            }
        }
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    puts("interactive seeded v1 seed=6c697472 cases=96 exhaustive-subset=12");
    return true;
}

static litryn_result swapped_final(void *user, const litryn_spacing_policy_request *q,
                                   litryn_spacing_capacity *out)
{
    (void)user;
    *out =
        (litryn_spacing_capacity){.adjustable = true, .stretch = q->logical_start == 1 ? 10 : 20};
    return LITRYN_OK;
}

static litryn_result swapped_intrinsic(void *user, const litryn_spacing_intrinsic_request *q,
                                       litryn_spacing_intrinsic_certificate *out)
{
    (void)user;
    *out = (litryn_spacing_intrinsic_certificate){
        .unsuppressed_valid = true,
        .suppressed_valid = true,
        .capacity = {.adjustable = true, .stretch = q->logical_start == 1 ? 20 : 10}};
    return LITRYN_OK;
}

static bool fast_individual_contract(void)
{
    setup s = {0};
    backend b = {0};
    language lp = {0};
    spacing p = {.stretch = 20, .shrink = 5};
    CHECK(prepare(&s, "a b c", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 1000);
    /* With no store and two ordinary spaces, verification alone retains the certificates
     * until replay. Both builds publish the same answer and ask ordinary policy equally. */
    size_t attempts[2], calls[2];
    uint64_t value[2];
    for (size_t verify = 0; verify < 2; ++verify)
    {
        test_allocator_state memory = {0};
        q.reuse_verify = verify != 0;
        p.calls = 0;
        litryn_paragraph_optimizer_report selected;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  test_allocator_make(&memory), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                          .spacing_intrinsic_user = &p},
                  &selected) == LITRYN_OK &&
              selected.result);
        litryn_paragraph_optimizer_view view;
        CHECK(litryn_paragraph_optimizer_get(selected.result, &view) == LITRYN_OK &&
              view.line_count == 1 &&
              litryn_paragraph_optimizer_line_at(view.result, 0).fast_selection &&
              litryn_paragraph_optimizer_line_at(view.result, 0).stretch == 40);
        attempts[verify] = memory.attempts;
        calls[verify] = p.calls;
        value[verify] = value_fingerprint(&view);
        litryn_paragraph_optimizer_destroy(selected.result);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("selected space replay allocations %zu, with verification %zu\n", attempts[0],
           attempts[1]);
    CHECK(attempts[0] < attempts[1] && calls[0] == calls[1] && value[0] == value[1]);
    q.reuse_verify = true;
    q.spacing_policy = swapped_final;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_report sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    r = sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(
              test_allocator_make(&a), &q,
              &(litryn_paragraph_interactive_options){.spacing_intrinsic = swapped_intrinsic,
                                                      .spacing_intrinsic_user = NULL},
              &r) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool fast_failures(void)
{
    for (unsigned scenario = 0; scenario < 3; ++scenario)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language lp = {0};
        CHECK(prepare(&s, scenario == 1 ? "ab­cdefgh ij" : "a b c d", 0, &b,
                      LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &lp, &h));
        uint64_t before = lower_snapshot(&s, h);
        litryn_source_destroy(s.f.source);
        s.f.source = NULL;
        litryn_syntax_tree_destroy(s.f.syntax);
        s.f.syntax = NULL;
        litryn_token_stream_destroy(s.f.tokens);
        s.f.tokens = NULL;
        spacing p = {.stretch = 20, .shrink = 5};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 45);
        q.reuse_verify =
            scenario == 0; /* Sweep allocations with and without retained capacities. */
        litryn_spacing_intrinsic_policy_fn ip = scenario == 2 ? NULL : intrinsic;
        test_allocator_state a = {0};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  test_allocator_make(&a), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = ip,
                                                          .spacing_intrinsic_user = &p},
                  &r) == LITRYN_OK &&
              r.result);
        size_t attempts = a.attempts;
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        for (size_t i = 1; i <= attempts; ++i)
        {
            a = (test_allocator_state){.fail_on_attempt = i};
            r = sentinel;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      test_allocator_make(&a), &q,
                      &(litryn_paragraph_interactive_options){.spacing_intrinsic = ip,
                                                              .spacing_intrinsic_user = &p},
                      &r) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        }
        a = (test_allocator_state){0};
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  test_allocator_make(&a), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = ip,
                                                          .spacing_intrinsic_user = &p},
                  &r) == LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count);
        p.fail = true;
        r = sentinel;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  test_allocator_make(&a), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = ip,
                                                          .spacing_intrinsic_user = &p},
                  &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
        p.fail = false;
        if (ip)
        {
            p.invalid = true;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      test_allocator_make(&a), &q,
                      &(litryn_paragraph_interactive_options){.spacing_intrinsic = ip,
                                                              .spacing_intrinsic_user = &p},
                      &r) == LITRYN_OK);
            CHECK(r.outcome == LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY && !r.result);
            CHECK(!a.live_count);
            p.invalid = false;
            /* A certificate other than the policy is refused where a selected line shows it: one
             * with space capacity. At 45 scenario 1's optimum is one overfull word, then "ij",
             * with no space on either line; at 120 its one line holds the space. */
            litryn_paragraph_optimizer_request shown_at =
                scenario == 1 ? request(&s, h, &b, &p, 120) : q;
            bool shown = false;
            {
                litryn_paragraph_optimizer_report selected;
                CHECK(litryn_paragraph_optimizer_build_interactive(
                          test_allocator_make(&a), &shown_at,
                          &(litryn_paragraph_interactive_options){.spacing_intrinsic = ip,
                                                                  .spacing_intrinsic_user = &p},
                          &selected) == LITRYN_OK &&
                      selected.result);
                litryn_paragraph_optimizer_view v;
                CHECK(litryn_paragraph_optimizer_get(selected.result, &v) == LITRYN_OK);
                for (size_t li = 0; li < v.line_count; ++li)
                    shown |= litryn_paragraph_optimizer_line_at(v.result, li).stretch > 0;
                litryn_paragraph_optimizer_destroy(selected.result);
            }
            CHECK(shown && !a.live_count);
            shown_at.reuse_verify = true;
            spacing different = {.stretch = 21, .shrink = 5};
            r = sentinel;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      test_allocator_make(&a), &shown_at,
                      &(litryn_paragraph_interactive_options){.spacing_intrinsic = ip,
                                                              .spacing_intrinsic_user = &different},
                      &r) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
        }
        if (scenario == 1)
            for (unsigned failure = 1; failure <= 6; failure += failure == 1 ? 3 : 2)
            {
                b.failure = failure;
                r = sentinel;
                CHECK(litryn_paragraph_optimizer_build_interactive(
                          test_allocator_make(&a), &q,
                          &(litryn_paragraph_interactive_options){.spacing_intrinsic = ip,
                                                                  .spacing_intrinsic_user = &p},
                          &r) == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
            }
        b.failure = 0;
        CHECK(before == lower_snapshot(&s, h));
        printf("interactive failure scenario=%u allocations=%zu swept; detached lower chain "
               "immutable\n",
               scenario, attempts);
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    return true;
}

#ifdef LITRYN_TEST_LIANG
#include "hyphenation_packs.h"

static bool real_setup(setup *s, backend *b, const char *text, const char *tag,
                       litryn_hyphenation_result **out)
{
    CHECK(create(&s->f, text, 0));
    litryn_typography_request tq = request_for(&s->f);
    tq.baseline.language = tag;
    tq.baseline.language_length = strlen(tag);
    litryn_typography_resolution tr;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    s->typography = tr.result;
    CHECK(finish(s, b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_liang_context context = {.allocator = litryn_allocator_system(),
                                                .registry = test_hyphenation()};
    litryn_hyphenation_request hq = {.linebreak = s->breaks.result,
                                     .provider = litryn_hyphenation_liang_provide,
                                     .provider_user = &context};
    litryn_hyphenation_report hr;
    CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &hr) == LITRYN_OK &&
          hr.result);
    *out = hr.result;
    return true;
}

static bool prepared_differential(const litryn_paragraph_optimizer_request *,
                                  const litryn_paragraph_interactive_options *,
                                  litryn_paragraph_interactive_work *);

static bool fast_liang(void)
{
    const char *text[] = {"hyphenation international associate words",
                          "HYPHENATION hy­phenation as­so­ciate words",
                          "københavn ØNSKER danske ÅRSTIDER"};
    for (size_t i = 0; i < 3; ++i)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        litryn_hyphenation_result *h;
        CHECK(real_setup(&s, &b, text[i], i == 2 ? "da" : "en-us", &h));
        for (int64_t width = 55; width <= 155; width += 50)
        {
            spacing p = {.stretch = 20, .shrink = 5};
            litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, width);
            litryn_paragraph_interactive_work w;
            CHECK(differential(&q, true, false, &w));
            CHECK(w.safe_queries && w.materializations && w.mixed_paragraphs);
            CHECK(prepared_differential(
                &q,
                &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_simple,
                                                        .discretionary_intrinsic_user = &b},
                NULL));
            printf("interactive real language=%s candidates=%zu safe=%zu materialized=%zu\n",
                   i == 2 ? "da" : "en-us", w.candidates, w.safe_queries, w.materializations);
        }
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    return true;
}
#endif

/* Informational clock measurements are never a test threshold. */
#include <time.h>

typedef struct bench_allocator
{
    size_t attempts, live_count;
} bench_allocator;

static void *bench_allocate(void *user, size_t size, size_t alignment)
{
    bench_allocator *a = user;
    void *memory = NULL;
    ++a->attempts;
    if (litryn_allocate(litryn_allocator_system(), size, alignment, &memory) != LITRYN_OK)
        return NULL;
    ++a->live_count;
    return memory;
}

static void bench_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    bench_allocator *a = user;
    --a->live_count;
    litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
}

static bool fast_work(size_t words, unsigned kind)
{
    char text[8193];
    const char *word = kind == 0 ? "aaa " : kind == 1 ? "hyphenation " : "hy­phenation ";
    const char *prose[] = {"the ", "text ",  "has ",   "a ",   "mix ",
                           "of ",  "short ", "words ", "and ", "hyphenation "};
    size_t used = 0;
    CHECK(words);
    for (size_t i = 0; i < words; ++i)
    {
        const char *part = kind == 3 ? prose[i % 10] : word;
        size_t length = strlen(part);
        CHECK(length < sizeof(text) - used);
        memcpy(text + used, part, length);
        used += length;
    }
    text[used - 1] = 0;
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    litryn_hyphenation_result *h;
    if (kind)
    {
#ifdef LITRYN_TEST_LIANG
        CHECK(real_setup(&s, &b, text, "en-us", &h));
#else
        return true;
#endif
    }
    else
    {
        language lp = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &lp, &h));
    }
    spacing p = {.stretch = 20, .shrink = 5};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, kind ? 235 : 195);
    uint64_t expected = 0;
    size_t exact_materialized = 0;
    litryn_paragraph_interactive_work baseline = {0};
    for (unsigned interactive = 0; interactive < 4; ++interactive)
    {
        b.fonts = b.shapes = b.policies = 0;
        bench_allocator a = {0};
        litryn_allocator allocator = {&a, bench_allocate, bench_deallocate};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        struct timespec begin;
        struct timespec end;
        CHECK(timespec_get(&begin, TIME_UTC) == TIME_UTC);
        litryn_result status =
            interactive ? litryn_paragraph_optimizer_build_interactive(
                              allocator, &q,
                              &(litryn_paragraph_interactive_options){
                                  .spacing_intrinsic = intrinsic,
                                  .spacing_intrinsic_user = &p,
                                  .discretionary_intrinsic = interactive == 3   ? certify_bounded
                                                             : interactive == 2 ? certify_simple
                                                                                : NULL,
                                  .discretionary_intrinsic_user = &b},
                              &r)
                        : litryn_paragraph_optimizer_build(allocator, &q, &r);
        CHECK(timespec_get(&end, TIME_UTC) == TIME_UTC);
        double seconds =
            (double)(end.tv_sec - begin.tv_sec) + (double)(end.tv_nsec - begin.tv_nsec) / 1e9;
        CHECK(status == LITRYN_OK && r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        uint64_t value = value_fingerprint(&v);
        if (!interactive)
        {
            expected = value;
            exact_materialized = r.work.materialized_edges;
        }
        CHECK(expected == value);
        if (interactive)
        {
            CHECK(r.work.materialized_edges < exact_materialized);
            CHECK(r.interactive.intrinsic_calls == words - 1);
            if (!kind)
            {
                CHECK(!r.work.materialized_edges && !b.shapes && !b.fonts && !b.policies);
                CHECK(r.work.peak_active_states <= 4 * words + 1);
            }
            suite = hash_value(suite, value);
        }
        if (interactive == 1)
            baseline = r.interactive;
        if (interactive == 2 && kind)
        {
            CHECK(r.interactive.prepared_reuse_edges && r.interactive.prepared_boundaries);
            CHECK(r.work.materialized_edges < baseline.materializations);
            CHECK(r.interactive.ordinary_discretionary_search_calls <
                  baseline.ordinary_discretionary_search_calls);
            CHECK(r.interactive.search_shaper_calls < baseline.search_shaper_calls);
        }
        if (interactive >= 2 && !kind)
            CHECK(!r.interactive.prepared_boundaries && !r.interactive.compact_prefix_candidates);
        if (interactive == 3 && kind)
            CHECK(r.interactive.compact_prefix_safe_edges &&
                  r.interactive.compact_prefix_prepared_edges);
        printf("optimizer bench kind=%u words=%zu algorithm=%s seconds=%.6f candidates=%zu "
               "safe=%zu full=%zu allocations=%zu peak=%zu intrinsic=%zu "
               "prunes=%zu preparations=%zu reuse=%zu policy=%zu shaper=%zu resolver=%zu "
               "prefix_safe=%zu prefix_prepared=%zu value=%016llx\n",
               kind, words,
               interactive == 3   ? "prefix"
               : interactive == 2 ? "prepared"
               : interactive      ? "interactive"
                                  : "exact",
               seconds, r.work.candidates, r.interactive.safe_queries, r.work.materialized_edges,
               a.attempts, r.work.peak_active_states, r.interactive.intrinsic_calls,
               r.interactive.bound_prunes, r.interactive.prepared_boundaries,
               r.interactive.prepared_reuse_edges,
               r.interactive.ordinary_discretionary_search_calls, r.interactive.search_shaper_calls,
               r.interactive.search_resolver_calls, r.interactive.compact_prefix_safe_edges,
               r.interactive.compact_prefix_prepared_edges, (unsigned long long)value);
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count);
    }
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool fast_locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    uint64_t expected = 0;
    size_t attempts = 0;
    size_t calls = 0;
    litryn_paragraph_interactive_work work = {0};
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        const char *target = "ab­cdefgh ij kl mn";
        memcpy(text + used, target, strlen(target));
        used += strlen(target);
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "\n\nother", 7);
            used += 7;
        }
        text[used] = 0;
        setup s = {0};
        CHECK(create(&s.f, text, 0));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = unrelated[n]};
        tq.path = &path;
        tq.path_length = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        language lp = {.words = {0}, .lengths = {10}, .boundaries = {7}, .count = 1};
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &lp, &h));
        spacing p = {.stretch = 20, .shrink = 5};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 45);
        test_allocator_state a = {0};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  test_allocator_make(&a), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                          .spacing_intrinsic_user = &p},
                  &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        uint64_t value = value_fingerprint(&v);
        if (!n)
        {
            expected = value;
            attempts = a.attempts;
            calls = b.fonts + b.shapes + b.policies + p.calls;
            work = r.interactive;
        }
        CHECK(value == expected && attempts == a.attempts &&
              calls == b.fonts + b.shapes + b.policies + p.calls);
        CHECK(!memcmp(&work, &r.interactive, sizeof(work)));
        printf("interactive locality unrelated=%zu allocations=%zu callbacks=%zu value=%016llx\n",
               unrelated[n], attempts, calls, (unsigned long long)value);
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count);
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    return true;
}

static bool fast_fragments(void)
{
    const char *texts[] = {"a b c b d", "a\\format(font-size: 1.5em){ b c} d e", "אב ג ד",
                           "abc אב def gh", "\\space()"};
    for (size_t i = 0; i < 5; ++i)
        for (unsigned metric = 0; metric < 4; ++metric)
        {
            setup s = {0};
            backend b = {.split_faces = true,
                         .upem = 7,
                         .negative = metric == 1,
                         .nonmonotonic = metric == 2,
                         .empty = metric == 3};
            CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_AUTO));
            language lp = {0};
            litryn_hyphenation_result *h;
            CHECK(hyphenate(&s, &lp, &h));
            spacing p = {.stretch = 3, .shrink = 1};
            litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 7);
            CHECK(differential(&q, true, false, NULL));
            litryn_hyphenation_destroy(h);
            cleanup(&s);
        }
    return true;
}

static bool fast_capacity_limits(void)
{
    for (unsigned separated = 0; separated < 2; ++separated)
    {
        setup s = {0};
        backend b = {0};
        language lp = {0};
        CHECK(
            prepare(&s, separated ? "a b\\newline()c d" : "a b c", 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &lp, &h));
        spacing p = {.stretch = INT64_MAX / 2 + 1, .shrink = 0};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 1000);
        if (separated)
            CHECK(differential(&q, true, false, NULL));
        else
        {
            test_allocator_state a = {0};
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_report sentinel;
            memset(&sentinel, 0xa5, sizeof(sentinel));
            r = sentinel;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      test_allocator_make(&a), &q,
                      &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                              .spacing_intrinsic_user = &p},
                      &r) == LITRYN_ERROR_LIMIT);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
        }
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    return true;
}

typedef struct certificate_policy
{
    size_t suppressed_byte, unsuppressed_byte;
    size_t bad_start, bad_end, bad_calls, calls, intrinsic_calls, generated_calls, varying_calls;
    bool invalid, failure, varying, no_unsuppressed;
} certificate_policy;

static litryn_result certified_final(void *user, const litryn_spacing_policy_request *q,
                                     litryn_spacing_capacity *out)
{
    certificate_policy *p = user;
    ++p->calls;
    p->generated_calls += q->space == LITRYN_SPACING_GENERATED_SPACE;
    bool bad = q->line_end_suppressed && q->line_start == p->bad_start && q->line_end == p->bad_end;
    p->bad_calls += bad;
    if (bad && p->failure)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out = (litryn_spacing_capacity){.adjustable = true,
                                     .stretch = bad && p->invalid        ? -1
                                                : q->line_end_suppressed ? 100
                                                                         : 20,
                                     .shrink = q->line_end_suppressed ? 40 : 5};
    if (p->varying && !q->line_end_suppressed && q->logical_start == p->unsuppressed_byte)
    {
        out->stretch += (int64_t)q->line_start;
        p->varying_calls += q->line_start != 0;
    }
    return LITRYN_OK;
}

static litryn_result certified_intrinsic(void *user, const litryn_spacing_intrinsic_request *q,
                                         litryn_spacing_intrinsic_certificate *out)
{
    certificate_policy *p = user;
    ++p->intrinsic_calls;
    if (q->origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL ||
        q->space == LITRYN_SPACING_GENERATED_SPACE)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    bool unsuppressed = !p->no_unsuppressed && q->logical_start != p->unsuppressed_byte;
    *out = (litryn_spacing_intrinsic_certificate){.unsuppressed_valid = unsuppressed,
                                                  .suppressed_valid =
                                                      q->logical_start != p->suppressed_byte};
    if (unsuppressed)
        out->capacity = (litryn_spacing_capacity){.adjustable = true, .stretch = 20, .shrink = 5};
    return LITRYN_OK;
}

static bool suppressed_policy_regression(void)
{
    setup s = {0};
    backend b = {0};
    language lp = {0};
    spacing unused = {0};
    CHECK(prepare(&s, "aaa bbb ccc ddd", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    certificate_policy p = {
        .suppressed_byte = 7, .unsuppressed_byte = SIZE_MAX, .bad_start = 0, .bad_end = 8};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &unused, 75);
    q.spacing_policy = certified_final;
    q.spacing_user = &p;
    litryn_paragraph_optimizer_report good;
    litryn_paragraph_optimizer_report exact;
    litryn_paragraph_optimizer_report fast;
    litryn_paragraph_optimizer_view a;
    litryn_paragraph_optimizer_view z;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &good) == LITRYN_OK &&
          good.result);
    CHECK(litryn_paragraph_optimizer_get(good.result, &a) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_line_at(a.result, 0).selected.consumed_boundary == 8);
    litryn_paragraph_optimizer_destroy(good.result);
    p.invalid = true;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &exact) == LITRYN_OK &&
          exact.result);
    CHECK(litryn_paragraph_optimizer_get(exact.result, &a) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_line_at(a.result, 0).selected.consumed_boundary != 8 &&
          exact.work.refused_edges && p.bad_calls);
    CHECK(litryn_paragraph_optimizer_build_interactive(
              litryn_allocator_system(), &q,
              &(litryn_paragraph_interactive_options){.spacing_intrinsic = certified_intrinsic,
                                                      .spacing_intrinsic_user = &p},
              &fast) == LITRYN_OK);
    printf("suppressed semantic reference=%d interactive=%d\n", exact.outcome, fast.outcome);
    CHECK(fast.result && fast.outcome == exact.outcome);
    CHECK(litryn_paragraph_optimizer_get(fast.result, &z) == LITRYN_OK);
    CHECK(value_fingerprint(&a) == value_fingerprint(&z));
    litryn_paragraph_optimizer_destroy(exact.result);
    litryn_paragraph_optimizer_destroy(fast.result);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool certificate_differential(const litryn_paragraph_optimizer_request *q,
                                     certificate_policy *p, litryn_paragraph_interactive_work *work)
{
    litryn_paragraph_optimizer_report exact;
    litryn_paragraph_optimizer_report fast;
    litryn_paragraph_optimizer_view a;
    litryn_paragraph_optimizer_view z;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), q, &exact) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_build_interactive(
              litryn_allocator_system(), q,
              &(litryn_paragraph_interactive_options){.spacing_intrinsic = certified_intrinsic,
                                                      .spacing_intrinsic_user = p},
              &fast) == LITRYN_OK);
    CHECK(exact.outcome == fast.outcome && exact.result && fast.result);
    CHECK(litryn_paragraph_optimizer_get(exact.result, &a) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_get(fast.result, &z) == LITRYN_OK);
    CHECK(value_fingerprint(&a) == value_fingerprint(&z));
    suite = hash_value(suite, value_fingerprint(&z));
    suite = hash_value(suite, fast_work_fingerprint(&fast.interactive));
    *work = fast.interactive;
    litryn_paragraph_optimizer_destroy(exact.result);
    litryn_paragraph_optimizer_destroy(fast.result);
    return true;
}

static bool policy_certificates(void)
{
    const char *texts[] = {"aaa bbb ccc ddd", "aaa\\space()bbb ccc ddd", "abc אב def gh"};
    for (size_t t = 0; t < 3; ++t)
    {
        setup s = {0};
        backend b = {0};
        language lp = {0};
        spacing unused = {0};
        CHECK(prepare(&s, texts[t], 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &lp, &h));
        certificate_policy p = {.suppressed_byte = 7,
                                .unsuppressed_byte = SIZE_MAX,
                                .bad_start = SIZE_MAX,
                                .bad_end = SIZE_MAX};
        /* A measure whose first pass composes, where two edges end at the suppressed space. */
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &unused, 95);
        q.spacing_policy = certified_final;
        q.spacing_user = &p;
        litryn_paragraph_interactive_work w;
        CHECK(certificate_differential(&q, &p, &w));
        if (t == 0)
        {
            CHECK(w.uncertified_suppressed_edges == 2 && w.materializations == 2);
            CHECK(w.safe_queries + w.short_skipped_edges == 8 && w.mixed_paragraphs == 1 &&
                  w.intrinsic_calls == 3);
            printf("partial suppression safe=%zu exact=%zu certificates=%zu/%zu\n", w.safe_queries,
                   w.materializations, w.unsuppressed_certificates, w.suppressed_certificates);
        }
        /* A measure where a line starts at the second word within tolerance, over the space. */
        q.max_inline_advance = 55;
        p.suppressed_byte = SIZE_MAX;
        p.unsuppressed_byte = t == 2 ? 8 : 7;
        p.varying = true;
        CHECK(certificate_differential(&q, &p, &w));
        CHECK(w.uncertified_unsuppressed_edges && w.safe_queries && p.varying_calls);
        p.no_unsuppressed = true;
        CHECK(certificate_differential(&q, &p, &w));
        CHECK(w.uncertified_unsuppressed_edges && w.safe_queries && p.varying_calls);
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    return true;
}

static bool suppressed_operational_failure(void)
{
    setup s = {0};
    backend b = {0};
    language lp = {0};
    spacing unused = {0};
    CHECK(prepare(&s, "aaa bbb ccc ddd", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    certificate_policy p = {.suppressed_byte = 7,
                            .unsuppressed_byte = SIZE_MAX,
                            .bad_start = 0,
                            .bad_end = 8,
                            .failure = true};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &unused, 75);
    q.spacing_policy = certified_final;
    q.spacing_user = &p;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_report sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (unsigned fast = 0; fast < 2; ++fast)
    {
        r = sentinel;
        p.bad_calls = 0;
        litryn_result status =
            fast ? litryn_paragraph_optimizer_build_interactive(
                       test_allocator_make(&a), &q,
                       &(litryn_paragraph_interactive_options){
                           .spacing_intrinsic = certified_intrinsic, .spacing_intrinsic_user = &p},
                       &r)
                 : litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r);
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && p.bad_calls == 1);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    }
    p.failure = false;
    litryn_paragraph_interactive_work w;
    CHECK(certificate_differential(&q, &p, &w));
    puts("suppressed operational error: exact/interactive reports untouched; retry READY");
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static litryn_result generated_space_policy(void *user,
                                            const litryn_line_discretionary_policy_request *q,
                                            litryn_line_discretionary_transform *t, bool *available)
{
    backend *b = user;
    litryn_result status = policy(user, q, t, available);
    if (status != LITRYN_OK)
        return status;
    t->left.length = 0;
    t->right.utf8 = (const unsigned char *)" ";
    t->right.length = 1;
    t->right.logical_length = b->policy_kind == 8 ? 1 : 0;
    return LITRYN_OK;
}

static bool generated_space_certificate(void)
{
    for (unsigned replacement = 0; replacement < 2; ++replacement)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .policy_kind = replacement ? 8 : 5};
        CHECK(prepare(&s, "abcdef", 0, &b, LITRYN_TYPESETTING_AUTO));
        language lp = {.words = {0}, .lengths = {6}, .boundaries = {3}, .count = 1};
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &lp, &h));
        spacing unused = {0};
        certificate_policy p = {.suppressed_byte = SIZE_MAX,
                                .unsuppressed_byte = SIZE_MAX,
                                .bad_start = SIZE_MAX,
                                .bad_end = SIZE_MAX};
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &unused, 30);
        q.spacing_policy = certified_final;
        q.spacing_user = &p;
        q.discretionary_policy = generated_space_policy;
        litryn_paragraph_interactive_work w;
        CHECK(certificate_differential(&q, &p, &w));
        CHECK(p.generated_calls && !p.intrinsic_calls);
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = certified_intrinsic,
                                                          .spacing_intrinsic_user = &p},
                  &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens == 1);
        litryn_line_compose_view cv;
        CHECK(litryn_line_compose_get(v.composition, &cv) == LITRYN_OK);
        bool found = false;
        for (size_t i = 0; i < cv.mapping_count; ++i)
            found |= cv.mappings[i].origin == (replacement ? LITRYN_LINE_DISCRETIONARY_REPLACEMENT
                                                           : LITRYN_LINE_DISCRETIONARY_INSERTION) &&
                     cv.mappings[i].display_length &&
                     cv.display_utf8[cv.mappings[i].display_start] == ' ';
        CHECK(found && !p.intrinsic_calls);
        printf("generated %s: automatic selected; ordinary calls=%zu intrinsic=0\n",
               replacement ? "replacement" : "insertion", p.generated_calls);
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    return true;
}

#include "paragraph_optimizer_internal.h"

/* Direct indexed-query witness: compare allocator attempts before/after query batches,
 * independently of state-vector/final-replay allocation. */
static bool allocation_free_facts(void)
{
    setup s = {0};
    backend backend_state = {0};
    language lp = {0};
    spacing unused = {0};
    CHECK(prepare(&s, "aaa bbb ccc ddd", 0, &backend_state, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    certificate_policy p = {.suppressed_byte = SIZE_MAX, .unsuppressed_byte = SIZE_MAX};
    litryn_paragraph_optimizer_request q = request(&s, h, &backend_state, &unused, 75);
    q.spacing_policy = certified_final;
    q.spacing_user = &p;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_result storage = {.allocator = test_allocator_make(&a)};
    litryn_optimizer_builder b = {.result = &storage,
                                  .request = &q,
                                  .text = s.tv,
                                  .breaks = s.bv,
                                  .intrinsic = certified_intrinsic,
                                  .intrinsic_user = &p};
    CHECK(litryn_optimizer_fast_create(&b) == LITRYN_OK);
    for (size_t paragraph = 0; paragraph < b.text.paragraph_count; ++paragraph)
    {
        CHECK(litryn_optimizer_fast_paragraph(&b, paragraph, true) == LITRYN_OK);
    }
    size_t attempts = a.attempts;
    size_t callbacks = p.intrinsic_calls;
    for (size_t i = 0; i < 10000; ++i)
    {
        size_t index = i % s.bv.opportunity_count;
        const litryn_linebreak_opportunity o_value =
            litryn_linebreak_opportunity_at(&s.bv, &(litryn_linebreak_paragraph){0}, index);
        const litryn_linebreak_opportunity *o = &o_value;
        litryn_optimizer_candidate c = {.line = {.source = LITRYN_LINE_PLAN_BASE_OPPORTUNITY,
                                                 .source_index = index,
                                                 .visible_end = o->logical_boundary,
                                                 .consumed_boundary = o->logical_boundary,
                                                 .end = o->terminal ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                                    : LITRYN_LINEFLOW_SOFT_WRAP}};
        litryn_optimizer_evaluated e = {0};
        CHECK(litryn_optimizer_fast_edge(&b, &c, 0, 0, NULL, &e) == LITRYN_OK && e.fast);
        CHECK(a.attempts == attempts && p.intrinsic_calls == callbacks);
    }
    CHECK(b.report.interactive.safe_queries == 10000);
    litryn_optimizer_fast_destroy(&b);
    CHECK(!a.live_count && !a.metadata_error);
    printf("10000 safe fact queries: allocator attempts unchanged at %zu; no callbacks\n",
           attempts);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

/* Ordinary prose currently collapses repeated spaces. Exercise the future-valid
 * multi-space index shape using copied scalar descriptors, without mutating the
 * immutable lower result. Flow measurement uses the identical real glyph bytes. */
static bool multiple_suppressed_certificates(void)
{
    setup s = {0};
    backend backend_state = {.upem = 6};
    language lp = {0};
    spacing unused = {0};
    CHECK(prepare(&s, "a\\space()\\space()b", 0, &backend_state, LITRYN_TYPESETTING_AUTO));
    CHECK(s.tv.scalar_count == 4 && s.tv.cluster_count == 4);
    litryn_typesetting_scalar scalars[4];
    for (size_t i = 0; i < 4; ++i)
        scalars[i] = litryn_typesetting_scalar_at(&s.tv, i);
    scalars[1].kind = scalars[2].kind = LITRYN_TEXT_ITEM_ORDINARY_SPACE;
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    certificate_policy p = {.suppressed_byte = 1, .unsuppressed_byte = SIZE_MAX};
    litryn_paragraph_optimizer_request q = request(&s, h, &backend_state, &unused, 75);
    q.spacing_policy = certified_final;
    q.spacing_user = &p;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_result storage = {.allocator = test_allocator_make(&a)};
    litryn_optimizer_builder b = {.result = &storage,
                                  .request = &q,
                                  .text = s.tv,
                                  .breaks = s.bv,
                                  .intrinsic = certified_intrinsic,
                                  .intrinsic_user = &p};
    litryn_typesetting_stand own = {0};
    litryn_typesetting_piece piece =
        *litryn_typesetting_seek(&s.tv, &own, LITRYN_TYPESETTING_SCALARS, 0);
    CHECK(piece.end[LITRYN_TYPESETTING_SCALARS] == 4);
    piece.scalars = scalars;
    b.text.only = &piece;
    b.text.near = NULL;
    CHECK(litryn_optimizer_fast_create(&b) == LITRYN_OK);
    for (size_t paragraph = 0; paragraph < b.text.paragraph_count; ++paragraph)
    {
        CHECK(litryn_optimizer_fast_paragraph(&b, paragraph, true) == LITRYN_OK);
    }
    CHECK(litryn_linebreak_opportunity_at(&s.bv, &(litryn_linebreak_paragraph){0}, 0)
              .logical_boundary == 3);
    litryn_optimizer_candidate c = {.line = {.source_index = 0,
                                             .visible_end = 3,
                                             .consumed_boundary = 3,
                                             .end = LITRYN_LINEFLOW_SOFT_WRAP}};
    litryn_optimizer_evaluated e = {0};
    CHECK(litryn_optimizer_fast_edge(&b, &c, 0, 0, NULL, &e) == LITRYN_OK && !e.fast);
    CHECK(b.report.interactive.uncertified_suppressed_edges == 1);
    /* A line starting after the uncertified space suppresses only the certified one. */
    CHECK(litryn_optimizer_fast_edge(&b, &c, 2, 0, NULL, &e) == LITRYN_OK && e.fast);
    CHECK(e.facts[0].effective_natural_advance == 0);
    litryn_optimizer_fast_destroy(&b);
    p.suppressed_byte = SIZE_MAX;
    CHECK(litryn_optimizer_fast_create(&b) == LITRYN_OK);
    for (size_t paragraph = 0; paragraph < b.text.paragraph_count; ++paragraph)
    {
        CHECK(litryn_optimizer_fast_paragraph(&b, paragraph, true) == LITRYN_OK);
    }
    CHECK(litryn_optimizer_fast_edge(&b, &c, 0, 0, NULL, &e) == LITRYN_OK && e.fast);
    CHECK(e.facts[0].natural_advance == 5 && e.facts[0].effective_natural_advance == 2 &&
          e.facts[0].total_stretch == 0 && e.facts[0].total_shrink == 0);
    CHECK(litryn_typesetting_scalar_at(&s.tv, 1).kind == LITRYN_TEXT_ITEM_EXPLICIT_SPACE &&
          litryn_typesetting_scalar_at(&s.tv, 2).kind == LITRYN_TEXT_ITEM_EXPLICIT_SPACE);
    litryn_optimizer_fast_destroy(&b);
    CHECK(!a.live_count && !a.metadata_error);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static litryn_result malformed_certificate(void *user, const litryn_spacing_intrinsic_request *q,
                                           litryn_spacing_intrinsic_certificate *out)
{
    litryn_result status = certified_intrinsic(user, q, out);
    out->unsuppressed_valid = false; /* Nonzero capacity without authorization is inconsistent. */
    return status;
}

static bool certificate_failures(void)
{
    setup s = {0};
    backend b = {0};
    language lp = {0};
    spacing unused = {0};
    CHECK(prepare(&s, "aaa bbb ccc ddd", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &lp, &h));
    certificate_policy p = {.suppressed_byte = 7,
                            .unsuppressed_byte = SIZE_MAX,
                            .bad_start = 0,
                            .bad_end = 8,
                            .invalid = true};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &unused, 75);
    q.spacing_policy = certified_final;
    q.spacing_user = &p;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_report sentinel;
    CHECK(litryn_paragraph_optimizer_build_interactive(
              test_allocator_make(&a), &q,
              &(litryn_paragraph_interactive_options){.spacing_intrinsic = malformed_certificate,
                                                      .spacing_intrinsic_user = &p},
              &r) == LITRYN_OK &&
          !r.result && r.outcome == LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY);
    CHECK(!a.live_count);
    a = (test_allocator_state){0};
    CHECK(litryn_paragraph_optimizer_build_interactive(
              test_allocator_make(&a), &q,
              &(litryn_paragraph_interactive_options){.spacing_intrinsic = certified_intrinsic,
                                                      .spacing_intrinsic_user = &p},
              &r) == LITRYN_OK &&
          r.result);
    size_t attempts = a.attempts;
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!a.live_count);
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (size_t i = 1; i <= attempts; ++i)
    {
        a = (test_allocator_state){.fail_on_attempt = i};
        r = sentinel;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  test_allocator_make(&a), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = certified_intrinsic,
                                                          .spacing_intrinsic_user = &p},
                  &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    }
    a = (test_allocator_state){0};
    CHECK(litryn_paragraph_optimizer_build_interactive(
              test_allocator_make(&a), &q,
              &(litryn_paragraph_interactive_options){.spacing_intrinsic = certified_intrinsic,
                                                      .spacing_intrinsic_user = &p},
              &r) == LITRYN_OK &&
          r.result);
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!a.live_count);
    printf("partial certificate allocation sweep=%zu attempts; alternate-path retry READY\n",
           attempts);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool prepared_differential(const litryn_paragraph_optimizer_request *q,
                                  const litryn_paragraph_interactive_options *options,
                                  litryn_paragraph_interactive_work *work)
{
    litryn_paragraph_optimizer_report a;
    litryn_paragraph_optimizer_report z;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), q, &a) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), q, options, &z) ==
          LITRYN_OK);
    CHECK(a.outcome == z.outcome);
    if (a.result)
    {
        litryn_paragraph_optimizer_view av;
        litryn_paragraph_optimizer_view zv;
        CHECK(litryn_paragraph_optimizer_get(a.result, &av) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_get(z.result, &zv) == LITRYN_OK);
        if (value_fingerprint(&av) != value_fingerprint(&zv))
            fprintf(stderr, "prepared differential width=%lld exact=%llx fast=%llx\n",
                    (long long)q->max_inline_advance, (unsigned long long)value_fingerprint(&av),
                    (unsigned long long)value_fingerprint(&zv));
        CHECK(value_fingerprint(&av) == value_fingerprint(&zv));
        suite = hash_value(suite, value_fingerprint(&zv));
    }
    suite = hash_value(suite, fast_work_fingerprint(&z.interactive));
    if (work)
        *work = z.interactive;
    litryn_paragraph_optimizer_destroy(a.result);
    litryn_paragraph_optimizer_destroy(z.result);
    return true;
}

#include "paragraph_optimizer_prefix_cases.h"
#include "paragraph_optimizer_prepared_cases.h"

/* The frontier guard must retain exact ties and arithmetic refusal. Short
 * cases use independent exhaustive enumeration; a longer case proves actual
 * edge reduction without changing the stored state inventory. */
static bool history_independent_frontier(void)
{
    const char *texts[] = {"a bb c ddd e ff",
                           "aa b ccc dd e fff",
                           "a b c d e f g h i j k l m n o p",
                           "a bb\\newline()ccc d e ff g hh",
                           "ab­cdefgh ij kl mn op qr",
                           "abc אבג def ghi j kl"};
    bool reduced = false;
    for (size_t fixture_index = 0; fixture_index < sizeof(texts) / sizeof(*texts); ++fixture_index)
    {
        setup s = {0};
        backend b = {0};
        language language_policy = {0};
        spacing p = {.stretch = 15, .shrink = 5};
        CHECK(prepare(&s, texts[fixture_index], 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &language_policy, &h));
        size_t terminals = 0;
        for (size_t i = 0; i < s.bv.opportunity_count; ++i)
            terminals +=
                litryn_linebreak_opportunity_at(&s.bv, &(litryn_linebreak_paragraph){0}, i).kind ==
                LITRYN_LINEBREAK_MANDATORY;
        for (unsigned start = 0; start < 2; ++start)
            for (unsigned history = 0; history < 4; ++history)
                for (litryn_layout_unit width = 25; width <= 85; width += 15)
                {
                    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, width);
                    q.start_aligned = start != 0;
                    if (q.start_aligned)
                        q.spacing_policy = NULL;
                    q.scoring = (litryn_paragraph_scoring){.line_penalty = 10};
                    if (history == 1)
                        q.scoring.adjacent_fitness_demerits = 10000;
                    if (history == 2)
                        q.scoring.double_discretionary_demerits = 10000;
                    if (history == 3)
                        q.scoring.final_discretionary_demerits = 10000;
                    litryn_paragraph_optimizer_report exact, fast;
                    litryn_paragraph_optimizer_view reference, actual;
                    CHECK(optimize(&q, &exact, &reference));
                    if (fixture_index < 2)
                        CHECK(exhaustive(&s, &q, &reference));
                    CHECK(
                        litryn_paragraph_optimizer_build_interactive(
                            litryn_allocator_system(), &q,
                            &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                                    .spacing_intrinsic_user = &p,
                                                                    .complete_traversal = true},
                            &fast) == LITRYN_OK &&
                        fast.result);
                    CHECK(litryn_paragraph_optimizer_get(fast.result, &actual) == LITRYN_OK);
                    CHECK(value_fingerprint(&reference) == value_fingerprint(&actual));
                    /* Existing terminal score-bound pruning can omit one losing
                     * terminal fitness state. Nonterminal indices stay unchanged. */
                    CHECK(fast.work.states <= exact.work.states &&
                          exact.work.states - fast.work.states <= terminals);
                    /* Fitness demerits read a state's history and keep the frontier whole;
                     * the hyphen costs read only its hyphen ending, by which it folds. */
                    if (history != 1 && fast.work.edges < exact.work.edges)
                        reduced = true;
                    if (history == 1)
                        CHECK(fast.work.edges == exact.work.edges);
                    else
                        CHECK(fast.work.edges <= exact.work.edges);
                    litryn_paragraph_optimizer_destroy(fast.result);
                    litryn_paragraph_optimizer_destroy(exact.result);
                }
        /* Huge coefficients still produce the same checked operational error,
         * including when worse partial scores are absent from the active frontier. */
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 40);
        q.scoring = (litryn_paragraph_scoring){.line_penalty = UINT32_MAX - 10000};
        litryn_paragraph_optimizer_report exact = {0}, fast = {0};
        const litryn_result a =
            litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &exact);
        const litryn_result z = litryn_paragraph_optimizer_build_interactive(
            litryn_allocator_system(), &q,
            &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p},
            &fast);
        CHECK(a == LITRYN_ERROR_LIMIT && z == a && !exact.result && !fast.result);
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    CHECK(reduced);
    puts("PASS history-independent frontier: exhaustive ties, both alignments, stored-state order, "
         "history-cost guards, arithmetic refusal and fewer charged edges");
    return true;
}

/* A word-spacing policy reading the space's final bidi level, and its certificate. */
static litryn_result level_capacity(void *user, const litryn_spacing_policy_request *q,
                                    litryn_spacing_capacity *out)
{
    litryn_result status = capacity(user, q, out);
    if (status != LITRYN_OK)
        return status;
    out->stretch += q->level & 1U ? 0 : 6;
    return LITRYN_OK;
}

static litryn_result level_intrinsic(void *user, const litryn_spacing_intrinsic_request *q,
                                     litryn_spacing_intrinsic_certificate *out)
{
    *out = (litryn_spacing_intrinsic_certificate){.unsuppressed_valid = true,
                                                  .suppressed_valid = true};
    return level_capacity(user, &(litryn_spacing_policy_request){.level = q->level},
                          &out->capacity);
}

/* Text against its paragraph's direction (Latin in a right-to-left paragraph, Hebrew in a
 * left-to-right one) is embedded a level above it, and L1 resets a space ending a line to the
 * paragraph's level: such a space is indexed when its policy answers the same at both levels
 * and composed exactly when it does not. Either way the result equals the exact search. */
static bool embedded_level_spaces(void)
{
    const char *texts[] = {"aa bb cc dd ee ff gg hh ii jj kk ll mm nn oo pp",
                           "\xd7\x90\xd7\x91 \xd7\x92\xd7\x93 \xd7\x94\xd7\x95 "
                           "\xd7\x96\xd7\x97 \xd7\x98\xd7\x99 \xd7\x9b\xd7\x9c "
                           "\xd7\x9e\xd7\xa0 \xd7\xa1\xd7\xa2"};
    const litryn_typesetting_direction directions[] = {LITRYN_TYPESETTING_RTL,
                                                       LITRYN_TYPESETTING_LTR};
    for (size_t ti = 0; ti < 2; ++ti)
        for (unsigned dependent = 0; dependent < 2; ++dependent)
            for (int64_t width = 45; width <= 125; width += 20)
            {
                setup s = {0};
                backend b = {0};
                CHECK(prepare(&s, texts[ti], 0, &b, directions[ti]));
                language lp = {0};
                litryn_hyphenation_result *h;
                CHECK(hyphenate(&s, &lp, &h));
                spacing p = {.stretch = 20, .shrink = 5};
                litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, width);
                if (dependent)
                    q.spacing_policy = level_capacity;
                litryn_paragraph_interactive_work w;
                CHECK(prepared_differential(
                    &q,
                    &(litryn_paragraph_interactive_options){
                        .spacing_intrinsic = dependent ? level_intrinsic : intrinsic,
                        .spacing_intrinsic_user = &p},
                    &w));
                /* Independent of level, every line is indexed; dependent, every line holding a
                 * space is composed (only a last line of one word is not). */
                CHECK(dependent ? w.materializations > w.safe_queries
                                : w.safe_queries && !w.materializations);
                litryn_hyphenation_destroy(h);
                cleanup(&s);
            }
    puts("embedded-level spaces: indexed when certified at both levels, exact otherwise");
    return true;
}

static bool fast_suite(void)
{
    CHECK(history_independent_frontier());
    CHECK(prefix_suite());
    CHECK(prepared_suite());
    CHECK(suppressed_policy_regression());
    CHECK(policy_certificates());
    CHECK(suppressed_operational_failure());
    CHECK(generated_space_certificate());
    CHECK(allocation_free_facts());
    CHECK(multiple_suppressed_certificates());
    CHECK(certificate_failures());
    CHECK(fast_safe());
    CHECK(fast_matrix());
    CHECK(fast_seeded());
    CHECK(fast_fragments());
    CHECK(fast_capacity_limits());
    CHECK(embedded_level_spaces());
    CHECK(fast_failures());
    CHECK(fast_individual_contract());
    CHECK(fast_locality());
    CHECK(fast_work(64, 0));
#ifdef LITRYN_TEST_LIANG
    CHECK(fast_liang());
#endif
    printf("interactive suite fingerprint=%016llx\n", (unsigned long long)suite);
    return true;
}
