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
    CHECK(hyphenate(&s, &l));
    spacing p = {.stretch = 15, .shrink = 10};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 120);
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
        CHECK(hyphenate(&s, &l));
        spacing p = {.stretch = 15, .shrink = 10};
        size_t edges[3];
        litryn_u64 lines[3];
        for (unsigned route = 0; route < 3 - size; ++route)
        {
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, 260);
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
        cleanup(&s);
    }
    if (extra[0] != extra[1])
        fprintf(stderr, "a dead pass composed %zu and %zu edges\n", extra[0], extra[1]);
    CHECK(extra[0] == extra[1]);
    printf("PASS the pass without hyphenation ends at its dead start: %zu edges\n", extra[0]);
    return true;
}

/* What a case of parked_hyphen_intervals has besides its words. */
enum
{
    FITTED = 1,       /* Protrusion. */
    AUTHORED = 2,     /* Soft hyphens, no automatic hyphenation. */
    VERIFIED = 4,     /* The search from scratch beside the resumed one. */
    SCALED = 8,       /* Glyph scaling. */
    REPEATED = 16,    /* Edits that insert a pair more, */
    MARKED = 32,      /* or one whose first letter is another each time. */
    UNSAFE = 64,      /* The break before a pair's second word shapes its space anew. */
    REST = 128,       /* A first line that ends in a hyphen, and a run of its own for each edit. */
    UNCERTIFIED = 256 /* The hyphens withhold the certificate of their floor. */
};

/* The first pair uses 100 of 119 units. Its one space offers 15 more, enough in the
 * widened pass. Three words overflow, with what glyph scaling takes from them too. The first
 * pass has no path beyond them, or beyond the rest of a word that its first line hyphenates, but
 * must account for every later break, authored or automatic. Between letters the settled chunks
 * put a bound on the patches it has to prepare. */
static bool parked_hyphen_intervals(void)
{
    const unsigned char identity[] = {4};

    /* What a letter and the hyphen of a patch are wide. In the last ones a patch has no
     * certificate, gives too little for the rounding of a join, or for the margin of a scaled one,
     * or its hyphen may hang more than any letter: they require ordinary traversal. */
    static const struct
    {
        unsigned has;
        int64_t patch, mark;
        bool unproved;
    } cases[] = {{0, 10, 5, false},
                 {FITTED, 10, 5, false},
                 {AUTHORED, 10, 5, false},
                 {AUTHORED | FITTED, 10, 5, false},
                 {VERIFIED, 10, 5, false},
                 {VERIFIED | FITTED, 10, 5, false},
                 {VERIFIED | AUTHORED, 10, 5, false},
                 {VERIFIED | AUTHORED | FITTED, 10, 5, false},
                 {REPEATED, 10, 5, false},
                 {MARKED | FITTED, 10, 5, false},
                 {SCALED, 20, 5, false},
                 {SCALED | FITTED, 20, 5, false},
                 {SCALED | AUTHORED, 20, 5, false},
                 {SCALED | AUTHORED | FITTED, 20, 5, false},
                 {SCALED | VERIFIED, 20, 5, false},
                 {SCALED | VERIFIED | FITTED, 20, 5, false},
                 {SCALED | VERIFIED | AUTHORED, 20, 5, false},
                 {SCALED | VERIFIED | AUTHORED | FITTED, 20, 5, false},
                 {UNSAFE, 10, 5, false},
                 {UNSAFE | FITTED, 10, 5, false},
                 {UNSAFE | SCALED | FITTED, 10, 5, false},
                 {UNSAFE | SCALED | FITTED | VERIFIED, 10, 5, false},
                 {REST, 10, 5, false},
                 {REST | FITTED, 10, 5, false},
                 {REST | SCALED | FITTED, 10, 5, false},
                 {REST | FITTED | VERIFIED, 10, 5, false},
                 {AUTHORED | FITTED, 1, 1, false},
                 {AUTHORED | UNCERTIFIED, 10, 5, true},
                 {AUTHORED, 1, -1, true},
                 {SCALED, 1, 1, true},
                 {FITTED, 10, 100, true}};

    for (size_t t = 0; t < sizeof(cases) / sizeof(*cases); ++t)
    {
        const unsigned has = cases[t].has;
        const bool inserting = has & (REPEATED | MARKED);
        const char *pair = has & AUTHORED ? "aa\xC2\xAD"
                                            "aa aa\xC2\xAD"
                                            "aaa "
                           : has & UNSAFE ? "aaaa caaaa "
                                          : "aaaa aaaaa ";
        const char *lead = has & REST ? "aaa aaaa aaaaaa " : "";
        const size_t n = strlen(pair);
        const size_t led = strlen(lead);
        const size_t edits[] = {SIZE_MAX, led + n + 1, led + 334 * n + 1, led + 593 * n + 1};
        size_t every = has & AUTHORED ? 0 : 2;
        char text[15 * 602];
        memcpy(text, lead, led);
        for (size_t j = 0; j < 600; ++j)
        {
            memcpy(text + led + j * n, pair, n);
        }
        text[led + 600 * n - 1] = 0;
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
                if (has & MARKED)
                {
                    *at = (char)('b' + i);
                }
            }
            else if (i)
            {
                text[edits[i]] = 'b';
            }
            setup s = {0};
            backend b = {.concat = true,
                         .unsafe_word = has & UNSAFE ? 'c' : 0,
                         .split_faces = has & REST,
                         .identity_patch = has & (REST | UNSAFE),
                         .patch_advance = cases[t].patch,
                         .mark_advance = cases[t].mark};
            spacing p = {.stretch = 15};
            expansion_policy scaling = {.shrink = 20000};
            CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
            CHECK(discover(&s, provide_every, &every));
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, 119);
            q.fitting = has & FITTED ? guarded_fitting : NULL;
            q.expansion_policy = has & SCALED ? expand_policy : NULL;
            q.expansion_user = &scaling;
            const litryn_paragraph_interactive_options o = {
                .spacing_intrinsic = intrinsic,
                .spacing_intrinsic_user = &p,
                .reconstructed_spacing_intrinsic = intrinsic,
                .reconstructed_spacing_intrinsic_user = &p,
                .fitting_intrinsic = has & FITTED ? guarded_intrinsic : NULL,
                .expansion_intrinsic = has & SCALED ? expand_intrinsic : NULL,
                .expansion_intrinsic_user = &scaling,
                .discretionary_intrinsic = has & UNCERTIFIED ? certify_simple : certify_bounded,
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
            q.reuse_verify = has & VERIFIED;
            litryn_paragraph_optimizer_report warm;
            litryn_paragraph_optimizer_view got;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &warm) == LITRYN_OK &&
                  warm.result && litryn_paragraph_optimizer_get(warm.result, &got) == LITRYN_OK);
            CHECK(litryn_paragraph_optimizer_paragraph_at(got.result, 0).pass == 2 &&
                  value_fingerprint(&got) == value_fingerprint(&expected));
            const size_t prepared = warm.interactive.prepared_boundaries;
            if (cases[t].unproved)
            {
                CHECK(i != 1 || prepared == cold.interactive.prepared_boundaries);
            }
            else if (i && !(has & VERIFIED) && 2 * prepared >= cold.interactive.prepared_boundaries)
            {
                fprintf(stderr, "case %zu, edit %zu: %zu boundaries prepared, %zu from scratch\n",
                        t, i, prepared, cold.interactive.prepared_boundaries);
                return false;
            }
            litryn_paragraph_optimizer_destroy(warm.result);
            litryn_paragraph_optimizer_destroy(cold.result);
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
