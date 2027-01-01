/* Lines worked out from their two ends and not composed (PARAGRAPH_OPTIMIZATION "A line from its
 * two ends"): each form of text composes no line whose ends certify it, and sets the lines a search
 * of every pair of breaks does. */

/* Certifies all spaces but every third's stretch, which only composition reads then. */
static litryn_result two_in_three(void *user, const litryn_spacing_intrinsic_request *q,
                                  litryn_spacing_intrinsic_certificate *out)
{
    *out = (litryn_spacing_intrinsic_certificate){0};
    return q->logical_start % 3 ? intrinsic(user, q, out) : LITRYN_OK;
}

/* Short lines are refused before composition (PARAGRAPH_OPTIMIZATION "Short lines"). In plain
 * text this bounds the number composed per break. With protrusion the allowance of each edge is
 * asked once per side in each pass, and on one-cluster lines for both sides together. Compare
 * both with complete traversal and the retirement oracle, including generated hyphens with their
 * own glyph scaling, tabs and uncertified spaces, hyphens between two letters set as one cluster,
 * and words against their paragraph's direction, where a line may ask for its own edges. Under a
 * range of letter spacing no line is refused for being short. */
static bool lines_from_two_ends(void)
{
    static const char *const plain[] = {"harbour", "nets", "at", "quiet", "gulls", "a", "boats"};
    static const char *const punctuated[] = {"harbour", "(nets", "at",   "quiet.",
                                             "gulls",   "a",     "boats"};
    static const char *const joined[] = {"harfibour", "(nets", "at", "quifiet.",
                                         "gulls",     "a",     "fi"};
    static const char *const embedded[] = {
        "harbour", "(nets", "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d", "quiet.",
        "gulls",   "12",    "\xd7\x90\xd7\x91\xd7\x92."};

    static const struct
    {
        const char *name;
        size_t every;
        bool ragged, tabs, uncertified, spaced;
        size_t most;              /* Plain text: lines composed per break. Zero for protrusion. */
        const char *const *words; /* Of a text whose every cluster hangs its own amount. */
        litryn_typesetting_direction direction;
    } forms[] = {{.name = "plain justified", .most = 1},
                 {.name = "plain justified, hyphens", .every = 3, .most = 2},
                 {.name = "plain left-aligned", .ragged = true, .most = 1},
                 {.name = "plain left-aligned, hyphens", .every = 3, .ragged = true, .most = 4},
                 {.name = "justified"},
                 {.name = "justified, hyphens", .every = 3},
                 {.name = "left-aligned", .ragged = true},
                 {.name = "left-aligned, hyphens", .every = 3, .ragged = true},
                 {.name = "left-aligned, tabs", .ragged = true, .tabs = true},
                 {.name = "justified, uncertified spaces", .uncertified = true},
                 {.name = "justified, ligatures", .words = joined},
                 {.name = "justified, hyphens in ligatures", .every = 4, .words = joined},
                 {.name = "justified, embedded words", .words = embedded},
                 {.name = "justified, hyphens in embedded words", .every = 4, .words = embedded},
                 {.name = "right to left, embedded words",
                  .words = embedded,
                  .direction = LITRYN_TYPESETTING_RTL},
                 {.name = "right to left, hyphens in embedded words",
                  .every = 4,
                  .words = embedded,
                  .direction = LITRYN_TYPESETTING_RTL},
                 {.name = "right to left, all embedded, ligatures",
                  .every = 4,
                  .words = joined,
                  .direction = LITRYN_TYPESETTING_RTL},
                 {.name = "justified, embedded words, letter spacing",
                  .every = 4,
                  .words = embedded,
                  .spaced = true},
                 {.name = "right to left, embedded words, letter spacing",
                  .every = 4,
                  .words = embedded,
                  .spaced = true,
                  .direction = LITRYN_TYPESETTING_RTL},
                 {.name = "right to left, all embedded, letter spacing",
                  .every = 4,
                  .words = joined,
                  .spaced = true,
                  .direction = LITRYN_TYPESETTING_RTL}};

    for (size_t form = 0; form < sizeof(forms) / sizeof(forms[0]); ++form)
    {
        const bool fitting = !forms[form].most;
        const bool edged = forms[form].words != NULL;
        const char *const *words = edged ? forms[form].words : fitting ? punctuated : plain;
        const bool composes = forms[form].tabs || forms[form].uncertified;
        char text[4096];
        size_t n = 0;
        for (size_t i = 0; i < 300; ++i)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s",
                                  !i                             ? ""
                                  : forms[form].tabs && !(i % 4) ? "\\tab()"
                                                                 : " ",
                                  words[(i * 5 + i / (edged ? 7 : 4)) % 7]);
        }
        CHECK(n < sizeof(text));
        size_t every = forms[form].every;
        setup s = {0};
        backend b = {.concat = true,
                     .patch_advance = 10,
                     .mark_advance = 5,
                     .ligature = {edged ? 'f' : 0, 'i'}};
        CHECK(prepare(&s, text, 0, &b, forms[form].direction));
        CHECK((s.tv.run_count > 1) == (forms[form].tabs || words == embedded));
        CHECK(discover(&s, provide_every, &every));
        spacing p = {.stretch = fitting ? 8 : 5, .shrink = 2};
        expansion_policy e = {.stretch = 10000, .shrink = 10000, .widen_generated = true};
        tracking_test_policy letters = {.stretch = 2, .shrink = 1};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 300);
        const bool ragged = forms[form].ragged;
        const bool scaled = fitting && !ragged;
        q.fitting = edged ? edge_fitting : fitting ? guarded_fitting : NULL;
        q.expansion_policy = scaled ? expand_policy : NULL;
        q.expansion_user = scaled ? &e : NULL;
        q.tracking_policy = forms[form].spaced ? track_policy : NULL;
        q.tracking_user = &letters;
        if (ragged)
        {
            q.start_aligned = true;
            q.spacing_policy = NULL;
            q.spacing_user = NULL;
        }
        litryn_u64 selected = 0;
        for (unsigned route = 0; route < 3; ++route)
        {
            const litryn_paragraph_interactive_options o = {
                .spacing_intrinsic = ragged                    ? NULL
                                     : forms[form].uncertified ? two_in_three
                                                               : intrinsic,
                .spacing_intrinsic_user = ragged ? NULL : &p,
                .discretionary_intrinsic = certify_bounded,
                .discretionary_intrinsic_user = &b,
                .expansion_intrinsic = scaled ? expand_intrinsic : NULL,
                .expansion_intrinsic_user = scaled ? &e : NULL,
                .tracking_intrinsic = forms[form].spaced ? track_intrinsic : NULL,
                .tracking_intrinsic_user = &letters,
                .fitting_intrinsic = edged     ? edge_intrinsic
                                     : fitting ? guarded_intrinsic
                                               : NULL,
                .complete_traversal = route == 1,
                .retirement_oracle = route == 2};
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_OK &&
                  r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
            selected = route ? selected : value_fingerprint(&v);
            CHECK(value_fingerprint(&v) == selected);
            const litryn_paragraph_interactive_work *w = &r.interactive;
            /* Of each start, each end, and the line of one cluster a start may have. */
            const size_t sides =
                3 * r.work.candidates * litryn_paragraph_optimizer_paragraph_at(v.result, 0).pass;
            const size_t lines =
                w->safe_edges + w->prepared_reuse_edges + w->compact_prefix_safe_edges;
            CHECK((w->exact_edges != 0) == composes &&
                  (w->short_skipped_edges != 0) == (route != 1 && !forms[form].spaced));
            const bool once = forms[form].direction != LITRYN_TYPESETTING_RTL;
            const size_t asked = w->fitting_queries;
            const size_t most_asked = !fitting ? 0 : once ? sides : sides + lines;
            const size_t most_lines =
                fitting || route == 1 ? SIZE_MAX : forms[form].most * r.work.candidates;
            if (asked > most_asked || lines > most_lines)
                fprintf(stderr, "%s, route %u: %zu edges asked, %zu sides, %zu lines, %zu breaks\n",
                        forms[form].name, route, asked, sides, lines, r.work.candidates);
            CHECK(asked <= most_asked && lines <= most_lines);
            /* Glyph scaling's groups: a line's first and last, and the rows between them, each once
             * for all lines from one start. */
            CHECK(w->expansion_fragment_queries <= 2 * lines &&
                  w->expansion_row_sums <= lines + 2 * sides);
            CHECK(!fitting || (asked && (route != 1 || composes || lines > 2 * sides)));
            CHECK(route != 2 ||
                  (w->retirement_oracle_fast_lines && !w->retirement_oracle_mismatches &&
                   w->retirement_oracle_short_lines >= w->short_skipped_edges &&
                   !w->retirement_oracle_failures));
            if (!route)
            {
                printf("PASS %s: %zu lines from their two ends, %zu edges asked what they hang, "
                       "%zu breaks\n",
                       forms[form].name, lines, asked, r.work.candidates);
            }
            litryn_paragraph_optimizer_destroy(r.result);
        }
        CHECK(!every || !scaled || e.generated);
        cleanup(&s);
    }
    return true;
}
