/* Passes that fail near a paragraph's start (PARAGRAPH_OPTIMIZATION "Dead starts"). Included by
 * test_paragraph_optimizer.c, after the builders these use. */

/* A word wider than the measure early in a long paragraph with no hyphenation: the first tolerance
 * pass reaches no line past it, every line from a start before it to a later base end overflows,
 * and the pass parks those starts and ends failed there, searching none of the paragraph after it,
 * before the pass that admits an overfull line sets the paragraph (PARAGRAPH_OPTIMIZATION "Dead
 * starts"). The retirement oracle composes every line from each parked start to each later
 * destination and finds each overflowing by at least the bound that parked it; the lines are those
 * the complete traversal selects. */
static bool dead_starts_end_a_failed_pass(void)
{
    static const char *const words[] = {"harbour", "nets", "at", "quiet", "gulls", "a", "boats"};
    char text[4096];
    size_t n = 0;
    for (size_t i = 0; i < 300; ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? " " : "",
                              i == 12 ? "unbreakablewordwiderthanthemeasure"
                                      : words[(i * 5 + i / 4) % 7]);
    }
    CHECK(n < sizeof(text));
    setup s = {0};
    backend b = {0};
    language l = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing p = {.stretch = 15, .shrink = 10};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 120);
    size_t lines = 0;
    litryn_u64 demerits = 0;
    for (unsigned route = 0; route < 3; ++route)
    {
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b,
                                                        .complete_traversal = route == 1,
                                                        .retirement_oracle = route == 2};
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result && r.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
              litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow);
        if (route == 0)
        {
            lines = v.line_count;
            demerits = litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits;
        }
        CHECK(v.line_count == lines &&
              litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits == demerits);
        CHECK((r.interactive.dead_starts != 0) == (route != 1) &&
              (r.interactive.dead_passes != 0) == (route != 1));
        CHECK(route != 2 || (r.interactive.retirement_oracle_checks &&
                             !r.interactive.retirement_oracle_failures));
        litryn_paragraph_optimizer_destroy(r.result);
    }
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    puts(
        "PASS a word wider than the measure ends the first tolerance pass where every start before "
        "it overflows to every later destination");
    return true;
}

/* A word only a hyphen lets into the measure, early in a long paragraph with spaces unsafe to
 * break at: the pass without hyphenation dies there and composes no line past it, however many
 * such ends follow, since the next pass admits every line it does (PARAGRAPH_OPTIMIZATION "Dead
 * starts"). Its edges are those the same search composes over one that never runs the pass, whose
 * hyphens cost no more than a line. The lines are the complete traversal's. */
static bool dead_pass_without_hyphens_ends(void)
{
    static const char *const words[] = {"harbour", "nets", "at", "quiet", "gulls", "a", "boats"};
    size_t extra[2];
    for (size_t size = 0; size < 2; ++size)
    {
        char text[4096];
        size_t n = 0;
        for (size_t i = 0; i < (size ? 480u : 120u); ++i)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? " " : "",
                                  i == 2 ? "hyphenatedwordwiderthanthemeasure"
                                         : words[(i * 5 + i / 4) % 7]);
        }
        CHECK(n < sizeof(text));
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5, .unsafe_word = 'q'};
        const size_t word = (size_t)(strstr(text, "hyphenated") - text);
        language l = {.words = {word}, .lengths = {33}, .boundaries = {word + 10}, .count = 1};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &l, &h));
        spacing p = {.stretch = 15, .shrink = 10};
        size_t edges[3];
        litryn_u64 lines[3];
        for (unsigned route = 0; route < 3 - size; ++route)
        {
            litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 260);
            q.scoring.automatic_hyphenation_penalty = route ? 100 : 10;
            const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                            .spacing_intrinsic_user = &p,
                                                            .discretionary_intrinsic =
                                                                certify_bounded,
                                                            .discretionary_intrinsic_user = &b,
                                                            .complete_traversal = route == 2};
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_OK &&
                  r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
            lines[route] = value_fingerprint(&v);
            CHECK(r.interactive.hyphen_free_segments == (route == 1) &&
                  !r.interactive.hyphen_free_selected &&
                  litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens);
            edges[route] = r.work.edges;
            litryn_paragraph_optimizer_destroy(r.result);
        }
        CHECK(edges[1] >= edges[0] && (size || lines[2] == lines[1]));
        extra[size] = edges[1] - edges[0];
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    if (extra[0] != extra[1])
        fprintf(stderr, "a dead pass composed %zu and %zu edges\n", extra[0], extra[1]);
    CHECK(extra[0] == extra[1]);
    printf("PASS the pass without hyphenation ends at its dead start: %zu edges\n", extra[0]);
    return true;
}

/* The first pair uses 100 of 119 units. Its one space offers 15 more, enough in the
 * widened pass. Three words overflow. The first pass has no path beyond them but must
 * account for every later break, authored or automatic. Between letters the settled
 * chunks put a bound on the patches it has to prepare. */
static bool parked_hyphen_intervals(void)
{
    const unsigned char identity[] = {4};
    for (unsigned mode = 0; mode < 12; ++mode)
    {
        const bool fitting = mode & 1;
        const bool verify = mode & 4;
        const bool inserting = mode == 8 || mode == 9;
        const bool unproved = mode >= 10;
        const bool authored = mode & 2;
        const char *pair = authored ? "aa\xC2\xAD"
                                      "aa aa\xC2\xAD"
                                      "aaa "
                                    : "aaaa aaaaa ";
        const size_t n = strlen(pair);
        const size_t edits[] = {SIZE_MAX, n + 1, 334 * n + 1, 593 * n + 1};
        size_t every = authored ? 0 : 2;
        char text[15 * 600];
        for (size_t j = 0; j < 600 * n; j += n)
        {
            memcpy(text + j, pair, n);
        }
        text[600 * n - 1] = 0;
        test_allocator_state memory = {0};
        size_t retained = 0;
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &reuse) == LITRYN_OK);
        const size_t count = inserting ? 9 : sizeof(edits) / sizeof(*edits);
        for (size_t i = 0; i < count; ++i)
        {
            if (i && inserting)
            {
                /* Insertion in a repeated run moves a boundary whose text also matches the head.
                 * Vary the first letter to make the two matching regions disjoint. */
                char *at = text + 20 * n;
                memmove(at + n, at, strlen(at) + 1);
                memcpy(at, pair, n);
                if (mode == 9)
                {
                    *at = (char)('b' + i);
                }
            }
            else if (i)
            {
                text[edits[i]] = 'b';
            }
            setup s = {0};
            /* The last two modes withhold the floor certificate or leave too little
             * for rounding after optical fitting. Both require ordinary traversal. */
            const bool narrow = unproved && fitting;
            backend b = {
                .concat = true, .patch_advance = narrow ? 1 : 10, .mark_advance = narrow ? 1 : 5};
            spacing p = {.stretch = 15};
            CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
            const litryn_hyphenation_request points = {
                .linebreak = s.breaks.result, .provider = provide_every, .provider_user = &every};
            litryn_hyphenation_report h;
            CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &points, &h) ==
                      LITRYN_OK &&
                  h.result);
            litryn_paragraph_optimizer_request q = request(&s, h.result, &b, &p, 119);
            q.fitting = fitting ? guarded_fitting : NULL;
            const litryn_paragraph_interactive_options o = {
                .spacing_intrinsic = intrinsic,
                .spacing_intrinsic_user = &p,
                .fitting_intrinsic = fitting ? guarded_intrinsic : NULL,
                .discretionary_intrinsic = unproved && !fitting ? certify_simple : certify_bounded,
                .discretionary_intrinsic_user = &b};
            litryn_paragraph_optimizer_report cold;
            litryn_paragraph_optimizer_view expected;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &cold) == LITRYN_OK &&
                  cold.result &&
                  litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK);
            q.reuse = reuse;
            q.reuse_identity = identity;
            q.reuse_identity_length = sizeof(identity);
            q.reuse_verify = verify;
            litryn_paragraph_optimizer_report warm;
            litryn_paragraph_optimizer_view got;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &warm) == LITRYN_OK &&
                  warm.result && litryn_paragraph_optimizer_get(warm.result, &got) == LITRYN_OK);
            CHECK(litryn_paragraph_optimizer_paragraph_at(got.result, 0).pass == 2 &&
                  value_fingerprint(&got) == value_fingerprint(&expected));
            if (unproved)
            {
                CHECK(i != 1 ||
                      warm.interactive.prepared_boundaries == cold.interactive.prepared_boundaries);
            }
            else
            {
                CHECK(!i || verify ||
                      2 * warm.interactive.prepared_boundaries <
                          cold.interactive.prepared_boundaries);
            }
            litryn_paragraph_optimizer_destroy(warm.result);
            litryn_paragraph_optimizer_destroy(cold.result);
            litryn_hyphenation_destroy(h.result);
            cleanup(&s);
            if (!i)
            {
                retained = memory.live_count;
            }
            /* Eight new lines can need a new interval. They must not leave a separate
             * checkpoint for every edit, in either pass. */
            CHECK(!inserting || memory.live_count <= retained + 2);
        }
        litryn_paragraph_reuse_destroy(reuse);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS settled hyphenation patches bound a failed pass at both ends and in the middle");
    return true;
}
