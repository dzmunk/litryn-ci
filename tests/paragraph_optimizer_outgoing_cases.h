/* Independent ordinary/certificate policies inspect the actual shaped space.
 * Withholding suppressed certification must preserve a losing edge's error. */
typedef struct outgoing_policy
{
    spacing space;
    bool withhold, fail;
} outgoing_policy;

static litryn_result outgoing_space(void *user, const litryn_spacing_policy_request *q,
                                    litryn_spacing_capacity *out)
{
    outgoing_policy *p = user;
    if (p->fail && q->line_end_suppressed && q->design_advance == 12)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    return capacity(&p->space, q, out);
}

static litryn_result outgoing_intrinsic(void *user, const litryn_spacing_intrinsic_request *q,
                                        litryn_spacing_intrinsic_certificate *out)
{
    outgoing_policy *p = user;
    *out = (litryn_spacing_intrinsic_certificate){.unsuppressed_valid = true,
                                                  .suppressed_valid = !p->withhold && !p->fail};
    return capacity(&p->space,
                    &(litryn_spacing_policy_request){.design_advance = q->design_advance},
                    &out->capacity);
}

static bool outgoing_matrix(void)
{
    const char *texts[] = {"aa bb cc dd ee ff gg.",
                           "aa bb\\space{}cc dd ee ff gg.",
                           "aa bb \\strong{cc dd} ee ff gg.",
                           "aa ab­cdefgh zz cc dd ee ff.",
                           "aa abcdefghijklmnop zz cc dd ee.",
                           "aa אב cd ef gh ij.",
                           "aa bb cc dd ee ff gg.",
                           "aa bb cc dd ee ff gg.",
                           "aa bb cc dd ee ff gg."};
    size_t reused = 0;
    size_t verified = 0;
    for (unsigned scenario = 0; scenario < 9; ++scenario)
        for (unsigned mode = 0; mode < 2; ++mode)
        {
            setup s = {0};
            backend b = {.concat = true,
                         .identity_patch = true,
                         .patch_advance = 12,
                         .unsafe_spaces = true,
                         .concat_spaces = true,
                         .retry_width = scenario == 6 ? 4 : 0,
                         .backtracking_scalar = scenario == 7 ? 'b' : 0};
            CHECK(prepare(&s, texts[scenario], 0, &b, LITRYN_TYPESETTING_AUTO));
            language l = {0};
            if (scenario == 4)
                l = (language){
                    .words = {3, 3}, .lengths = {16, 16}, .boundaries = {8, 14}, .count = 2};
            litryn_hyphenation_result *h;
            CHECK(hyphenate(&s, &l, &h));
            outgoing_policy p = {.space = {.stretch = 5, .shrink = 3}, .withhold = scenario == 8};
            litryn_paragraph_optimizer_request q = request(&s, h, &b, &p.space, 65);
            q.spacing_policy = outgoing_space;
            q.spacing_user = &p;
            q.selection =
                mode ? LITRYN_PARAGRAPH_SELECTION_FIT_FIRST : LITRYN_PARAGRAPH_SELECTION_SCORE_ONLY;
            litryn_paragraph_interactive_options options = {
                .spacing_intrinsic = outgoing_intrinsic,
                .spacing_intrinsic_user = &p,
                .reconstructed_spacing_intrinsic = outgoing_intrinsic,
                .reconstructed_spacing_intrinsic_user = &p,
                .discretionary_intrinsic = certify_bounded,
                .discretionary_intrinsic_user = &b};
            litryn_paragraph_optimizer_report exact;
            litryn_paragraph_optimizer_view ev;
            CHECK(optimize(&q, &exact, &ev));
            test_allocator_state a = {0};
            litryn_paragraph_optimizer_report fast;
            CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q,
                                                               &options, &fast) == LITRYN_OK &&
                  fast.result);
            litryn_paragraph_optimizer_view fv;
            CHECK(litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK);
            CHECK(value_fingerprint(&ev) == value_fingerprint(&fv));
            CHECK(ev.paragraphs[0].overflow == fv.paragraphs[0].overflow);
            reused += fast.interactive.reconstruction_reuse_queries;
            verified += fast.interactive.reconstruction_verifications;
            printf("outgoing scenario=%u mode=%u queries=%zu verifications=%zu\n", scenario, mode,
                   fast.interactive.reconstruction_reuse_queries,
                   fast.interactive.reconstruction_verifications);
            size_t attempts = a.attempts;
            litryn_paragraph_optimizer_destroy(fast.result);
            litryn_paragraph_optimizer_destroy(exact.result);
            if (!scenario && mode)
            {
                for (size_t fail = 1; fail <= attempts; ++fail)
                {
                    a = (test_allocator_state){.fail_on_attempt = fail};
                    litryn_paragraph_optimizer_report sentinel;
                    memset(&sentinel, 0xa5, sizeof(sentinel));
                    fast = sentinel;
                    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q,
                                                                       &options, &fast) ==
                          LITRYN_ERROR_OUT_OF_MEMORY);
                    CHECK(!memcmp(&fast, &sentinel, sizeof(fast)) && !a.live_count &&
                          !a.metadata_error);
                }
                a = (test_allocator_state){0};
                litryn_paragraph_work_budget budget = {.exhausted = LITRYN_PARAGRAPH_WORK_COUNT};
                for (size_t k = 0; k < LITRYN_PARAGRAPH_WORK_COUNT; ++k)
                    budget.remaining[k] = SIZE_MAX;
                q.work_budget = &budget;
                CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q,
                                                                   &options, &fast) == LITRYN_OK &&
                      fast.result);
                litryn_paragraph_optimizer_destroy(fast.result);
                size_t needed[LITRYN_PARAGRAPH_WORK_COUNT];
                for (size_t k = 0; k < LITRYN_PARAGRAPH_WORK_COUNT; ++k)
                    needed[k] = SIZE_MAX - budget.remaining[k];
                for (size_t missing = 0; missing <= LITRYN_PARAGRAPH_WORK_COUNT; ++missing)
                {
                    for (size_t k = 0; k < LITRYN_PARAGRAPH_WORK_COUNT; ++k)
                        budget.remaining[k] = needed[k] - (missing == k);
                    budget.exhausted = LITRYN_PARAGRAPH_WORK_COUNT;
                    litryn_paragraph_optimizer_report sentinel;
                    memset(&sentinel, 0xa5, sizeof(sentinel));
                    fast = sentinel;
                    litryn_result status = litryn_paragraph_optimizer_build_interactive(
                        test_allocator_make(&a), &q, &options, &fast);
                    if (missing == LITRYN_PARAGRAPH_WORK_COUNT)
                    {
                        CHECK(status == LITRYN_OK && fast.result);
                        litryn_paragraph_optimizer_destroy(fast.result);
                    }
                    else
                    {
                        CHECK(status == LITRYN_ERROR_LIMIT && budget.exhausted == missing &&
                              !memcmp(&fast, &sentinel, sizeof(fast)));
                    }
                    CHECK(!a.live_count && !a.metadata_error);
                }
                q.work_budget = NULL;
            }
            CHECK(!a.live_count && !a.metadata_error);
            if (!scenario)
            {
                p.fail = true;
                litryn_paragraph_optimizer_report sentinel;
                memset(&sentinel, 0xa5, sizeof(sentinel));
                exact = fast = sentinel;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &exact) ==
                      LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q,
                                                                   &options, &fast) ==
                      LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memcmp(&exact, &sentinel, sizeof(exact)) &&
                      !memcmp(&fast, &sentinel, sizeof(fast)) && !a.live_count &&
                      !a.metadata_error);
            }
            litryn_hyphenation_destroy(h);
            cleanup(&s);
        }
    CHECK(reused > 0 && verified > 0);
    return true;
}

/* A retained preparation cannot bless later changed shaping or a different
 * destination. Deliberately violate the immutable backend contract at replay. */
static bool outgoing_replay_guard(void)
{
    setup s = {0};
    backend b = {.concat = true,
                 .identity_patch = true,
                 .patch_advance = 12,
                 .unsafe_spaces = true,
                 .concat_spaces = true};
    CHECK(prepare(&s, "aa bb cc dd ee", 0, &b, LITRYN_TYPESETTING_AUTO));
    b.patch = true;
    litryn_line_compose_request q = {.linebreak = s.breaks.result,
                                     .max_inline_advance = 65,
                                     .resolve_font = font,
                                     .font_user = &b,
                                     .shape = shape,
                                     .shape_user = &b};
    test_allocator_state a = {0};
    litryn_compose_evaluator *engine;
    CHECK(litryn_compose_evaluator_create(test_allocator_make(&a), &q, &engine) == LITRYN_OK);
    litryn_line_plan_line line = {.visible_end = 6,
                                  .consumed_boundary = 6,
                                  .end = LITRYN_LINEFLOW_SOFT_WRAP,
                                  .source_index = 1};
    litryn_compose_preparation prepared;
    CHECK(litryn_compose_prepare_reconstruction(engine, &line, &prepared) == LITRYN_OK &&
          prepared.boundary);
    litryn_compose_prepared_facts facts;
    litryn_compose_prepared_get(prepared.boundary, &facts);
    CHECK(facts.certified && facts.left_start > 3);
    line.logical_start = 3;
    litryn_compose_prepared_use use = {.has_left_splice_floor = true, .left_splice_floor = 3};
    bool matches = false;
    CHECK(litryn_compose_prepared_verify(engine, prepared.boundary, &line, use, NULL, NULL,
                                         &matches) == LITRYN_OK &&
          matches);
    b.patch_advance = 13;
    CHECK(litryn_compose_prepared_verify(engine, prepared.boundary, &line, use, NULL, NULL,
                                         &matches) == LITRYN_OK &&
          !matches);
    b.patch_advance = 12;
    b.failure = 4;
    CHECK(litryn_compose_prepared_verify(engine, prepared.boundary, &line, use, NULL, NULL,
                                         &matches) == LITRYN_ERROR_OUT_OF_MEMORY);
    b.failure = 0;
    ++line.source_index;
    CHECK(litryn_compose_prepared_can_reuse(engine, prepared.boundary, &line, use, &matches) ==
              LITRYN_OK &&
          !matches);
    --line.source_index;
    use.left_splice_floor = facts.left_start;
    CHECK(litryn_compose_prepared_can_reuse(engine, prepared.boundary, &line, use, &matches) ==
              LITRYN_OK &&
          !matches);
    litryn_compose_prepared_destroy(prepared.boundary);
    litryn_compose_evaluator_destroy(engine);
    CHECK(!a.live_count && !a.metadata_error);
    cleanup(&s);
    return true;
}
