static bool prefix_identity_reuse(bool outgoing)
{
    const char *texts[] = {"aa A paragraph words.", "aa A\\space{}paragraph words.",
                           "aa A \\strong{paragraph} words.", "aa ab­cdefgh words.",
                           "aa abcdefghijklmnop zz"};
    size_t reused = 0;
    size_t reconstructions = 0;
    for (unsigned text = 0; text < 5; ++text)
        for (unsigned changed = 0; changed < 2; ++changed)
            for (unsigned mode = 0; mode < 2; ++mode)
            {
                setup s = {0};
                backend b = {.concat = true,
                             .identity_patch = true,
                             .patch_advance = changed ? 12 : 10,
                             .unsafe_spaces = text < 3,
                             .concat_unsafe_start = 4,
                             .concat_unsafe_end = 6};
                CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_AUTO));
                language l = {0};
                if (text == 4)
                    l = (language){
                        .words = {3, 3}, .lengths = {16, 16}, .boundaries = {8, 14}, .count = 2};
                litryn_hyphenation_result *h;
                CHECK(hyphenate(&s, &l, &h));
                spacing p = {.stretch = 5, .shrink = 3};
                litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 65);
                q.selection = mode ? LITRYN_PARAGRAPH_SELECTION_FIT_FIRST
                                   : LITRYN_PARAGRAPH_SELECTION_SCORE_ONLY;
                q.fitting = guarded_fitting;
                litryn_paragraph_interactive_options options = {
                    .spacing_intrinsic = intrinsic,
                    .spacing_intrinsic_user = &p,
                    .reconstructed_spacing_intrinsic = outgoing ? intrinsic : NULL,
                    .reconstructed_spacing_intrinsic_user = &p,
                    .discretionary_intrinsic = certify_bounded,
                    .discretionary_intrinsic_user = &b,
                    .fitting_intrinsic = guarded_intrinsic};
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
                reused += fast.interactive.prefix_identity_reuses;
                reconstructions += fast.interactive.reconstruction_preparations;
                if (changed)
                    CHECK(!fast.interactive.prefix_identity_reuses);
                printf("prefix identity text=%u changed=%u mode=%u: %zu reuses, %zu visits; "
                       "%zu/%zu materializations\n",
                       text, changed, mode, fast.interactive.prefix_identity_reuses,
                       fast.interactive.prefix_identity_visits, exact.work.materialized_edges,
                       fast.work.materialized_edges);
                size_t attempts = a.attempts;
                litryn_paragraph_optimizer_destroy(fast.result);
                CHECK(!a.live_count && !a.metadata_error);
                if (!text && mode && (outgoing || !changed))
                    for (size_t fail = 1; fail <= attempts; ++fail)
                    {
                        a = (test_allocator_state){.fail_on_attempt = fail};
                        litryn_paragraph_optimizer_report sentinel;
                        memset(&sentinel, 0xa5, sizeof(sentinel));
                        fast = sentinel;
                        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a),
                                                                           &q, &options, &fast) ==
                              LITRYN_ERROR_OUT_OF_MEMORY);
                        CHECK(!memcmp(&fast, &sentinel, sizeof(fast)) && !a.live_count &&
                              !a.metadata_error);
                    }
                litryn_paragraph_optimizer_destroy(exact.result);
                litryn_hyphenation_destroy(h);
                cleanup(&s);
            }
    CHECK(reused > 0);
    CHECK(!outgoing || reconstructions > 0);
    return true;
}

/* Fixed letter spacing (LANGUAGE_12 §6) through every index route: whole safe lines, lines that
 * end at a prepared discretionary break, lines that start with its prefix (reshaped or original),
 * reconstructed breaks at unsafe spaces, mixed runs and a negative amount (no retirement), each
 * selecting exactly what the exact search selects, with every route taken. */
static bool fixed_tracking_routes(void)
{
    const char *texts[] = {"\\format(tracking: 1em){aa A paragraph words.}",
                           "\\format(tracking: 1em){aa ab­cdefgh words.}",
                           "\\format(tracking: 1em){aa abcdefghijklmnop zz}",
                           "aa \\format(tracking: 1em){abcdefghijklmnop} zz",
                           "\\format(font-size: 10em, tracking: -0.1em){aa abcdefghijklmnop zz}"};
    size_t safe = 0, prepared = 0, prefixed = 0, reconstructed = 0, identity = 0;
    for (unsigned text = 0; text < 5; ++text)
        for (unsigned mode = 0; mode < 2; ++mode)
            for (int64_t width = 45; width <= 95; width += 25)
            {
                setup s = {0};
                backend b = {.concat = true,
                             .identity_patch = true,
                             .patch_advance = 10,
                             .unsafe_spaces = text == 0,
                             .concat_unsafe_start = 4,
                             .concat_unsafe_end = 6};
                CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_AUTO));
                language l = {0};
                if (text >= 2)
                    l = (language){
                        .words = {3, 3}, .lengths = {16, 16}, .boundaries = {8, 14}, .count = 2};
                litryn_hyphenation_result *h;
                CHECK(hyphenate(&s, &l, &h));
                spacing p = {.stretch = 5, .shrink = 3};
                litryn_paragraph_optimizer_request q =
                    request(&s, h, &b, &p, width * (text == 4 ? 10 : 1));
                q.selection = mode ? LITRYN_PARAGRAPH_SELECTION_FIT_FIRST
                                   : LITRYN_PARAGRAPH_SELECTION_SCORE_ONLY;
                litryn_paragraph_interactive_options options = {
                    .spacing_intrinsic = intrinsic,
                    .spacing_intrinsic_user = &p,
                    .reconstructed_spacing_intrinsic = intrinsic,
                    .reconstructed_spacing_intrinsic_user = &p,
                    .discretionary_intrinsic = certify_bounded,
                    .discretionary_intrinsic_user = &b};
                litryn_paragraph_optimizer_report exact;
                litryn_paragraph_optimizer_view ev;
                CHECK(optimize(&q, &exact, &ev));
                litryn_paragraph_optimizer_report fast;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   &options, &fast) == LITRYN_OK &&
                      fast.result);
                litryn_paragraph_optimizer_view fv;
                CHECK(litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK);
                if (value_fingerprint(&ev) != value_fingerprint(&fv))
                    fprintf(stderr, "fixed tracking text=%u mode=%u width=%lld differs\n", text,
                            mode, (long long)width);
                CHECK(value_fingerprint(&ev) == value_fingerprint(&fv));
                CHECK(ev.paragraphs[0].overflow == fv.paragraphs[0].overflow);
                safe += fast.interactive.safe_edges;
                prepared += fast.interactive.prepared_reuse_edges;
                prefixed += fast.interactive.compact_prefix_prepared_edges;
                reconstructed += fast.interactive.reconstruction_preparations;
                identity += fast.interactive.prefix_identity_reuses;
                litryn_paragraph_optimizer_destroy(fast.result);
                litryn_paragraph_optimizer_destroy(exact.result);
                litryn_hyphenation_destroy(h);
                cleanup(&s);
            }
    printf("fixed tracking routes: safe=%zu prepared=%zu prefixed=%zu reconstructed=%zu "
           "identity=%zu\n",
           safe, prepared, prefixed, reconstructed, identity);
    CHECK(safe && prepared && prefixed && reconstructed && identity);
    return true;
}

/* Desired spacing (LANGUAGE_12 §6): every run's desired word and letter spacing, as given. */
static litryn_result desired_runs(void *user, const litryn_desired_request *q,
                                  litryn_desired_spacing *out)
{
    *out =
        q->tab || q->drop_cap ? (litryn_desired_spacing){0} : *(const litryn_desired_spacing *)user;
    return LITRYN_OK;
}

/* Desired word and letter spacing through the index: whole lines add it in constant time and
 * select exactly what the exact search (which composes every line) selects; lines with a reshaped
 * piece are composed. Negative letter spacing keeps retirement off. Each desired value changes
 * some selection or width against none. */
static bool desired_spacing_routes(void)
{
    const char *texts[] = {"aa A paragraph words of the text.",
                           ("aa ab\xc2\xad"
                            "cdefgh words."),
                           "aa abcdefghijklmnop zz", "aa \\format(font-size: 2em){abcdefgh} zz"};
    static const litryn_desired_spacing values[] = {{-20, 0}, {30, 0}, {0, 2}, {10, -1}};
    size_t safe = 0, changed = 0;
    for (unsigned text = 0; text < 4; ++text)
        for (unsigned value = 0; value < 4; ++value)
            for (unsigned mode = 0; mode < 2; ++mode)
                for (int64_t width = 45; width <= 95; width += 25)
                {
                    setup s = {0};
                    backend b = {.concat = true,
                                 .identity_patch = true,
                                 .patch_advance = 10,
                                 .unsafe_spaces = text == 0,
                                 .concat_unsafe_start = 4,
                                 .concat_unsafe_end = 6};
                    CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_AUTO));
                    language l = {0};
                    if (text == 2)
                        l = (language){.words = {3, 3},
                                       .lengths = {16, 16},
                                       .boundaries = {8, 14},
                                       .count = 2};
                    litryn_hyphenation_result *h;
                    CHECK(hyphenate(&s, &l, &h));
                    spacing p = {.stretch = 5, .shrink = 3};
                    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, width);
                    q.selection = mode ? LITRYN_PARAGRAPH_SELECTION_FIT_FIRST
                                       : LITRYN_PARAGRAPH_SELECTION_SCORE_ONLY;
                    litryn_paragraph_interactive_options options = {
                        .spacing_intrinsic = intrinsic,
                        .spacing_intrinsic_user = &p,
                        .reconstructed_spacing_intrinsic = intrinsic,
                        .reconstructed_spacing_intrinsic_user = &p,
                        .discretionary_intrinsic = certify_bounded,
                        .discretionary_intrinsic_user = &b};
                    litryn_paragraph_optimizer_report none;
                    litryn_paragraph_optimizer_view nv;
                    CHECK(optimize(&q, &none, &nv));
                    q.desired = desired_runs;
                    q.desired_user = (void *)&values[value];
                    litryn_paragraph_optimizer_report exact;
                    litryn_paragraph_optimizer_view ev;
                    CHECK(optimize(&q, &exact, &ev));
                    litryn_paragraph_optimizer_report fast;
                    CHECK(litryn_paragraph_optimizer_build_interactive(
                              litryn_allocator_system(), &q, &options, &fast) == LITRYN_OK &&
                          fast.result);
                    litryn_paragraph_optimizer_view fv;
                    CHECK(litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK);
                    if (value_fingerprint(&ev) != value_fingerprint(&fv))
                        fprintf(stderr, "desired text=%u value=%u mode=%u width=%lld differs\n",
                                text, value, mode, (long long)width);
                    CHECK(value_fingerprint(&ev) == value_fingerprint(&fv));
                    CHECK(ev.paragraphs[0].overflow == fv.paragraphs[0].overflow);
                    changed += value_fingerprint(&ev) != value_fingerprint(&nv);
                    safe += fast.interactive.safe_edges;
                    litryn_paragraph_optimizer_destroy(fast.result);
                    litryn_paragraph_optimizer_destroy(exact.result);
                    litryn_paragraph_optimizer_destroy(none.result);
                    litryn_hyphenation_destroy(h);
                    cleanup(&s);
                }
    if (!safe || !changed)
        fprintf(stderr, "desired routes: safe %zu changed %zu\n", safe, changed);
    CHECK(safe > 0 && changed > 0);
    return true;
}
