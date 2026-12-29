/* Independent complete-path objective oracle above uses ordinary final replay,
 * never the optimizer's candidate score or its overflow prediction. */
static bool quality_reuse(const litryn_paragraph_optimizer_request *request_value,
                          const litryn_paragraph_interactive_options *options,
                          const litryn_paragraph_optimizer_view *expected)
{
    litryn_paragraph_reuse *reuse = NULL;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    const unsigned char identity[] = {1}; /* Fresh store; this fixture's callbacks remain fixed. */
    litryn_paragraph_optimizer_request q = *request_value;
    q.reuse = reuse;
    q.reuse_identity = identity;
    q.reuse_identity_length = sizeof(identity);
    for (size_t warm = 0; warm < 2; ++warm)
    {
        litryn_paragraph_optimizer_report result;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, options,
                                                           &result) == LITRYN_OK &&
              result.result);
        litryn_paragraph_optimizer_view view;
        CHECK(litryn_paragraph_optimizer_get(result.result, &view) == LITRYN_OK);
        CHECK(result.reuse_hits == warm && value_fingerprint(&view) == value_fingerprint(expected));
        CHECK(litryn_paragraph_optimizer_paragraph_at(view.result, 0).overflow ==
              litryn_paragraph_optimizer_paragraph_at(expected->result, 0).overflow);
        for (size_t i = 0; i < view.line_count; ++i)
        {
            CHECK(litryn_paragraph_optimizer_line_at(view.result, i).overflow ==
                      litryn_paragraph_optimizer_line_at(expected->result, i).overflow &&
                  litryn_paragraph_optimizer_line_at(view.result, i).cumulative_overflow ==
                      litryn_paragraph_optimizer_line_at(expected->result, i).cumulative_overflow &&
                  litryn_paragraph_optimizer_line_at(view.result, i).selected.measure ==
                      litryn_paragraph_optimizer_line_at(expected->result, i).selected.measure &&
                  litryn_paragraph_optimizer_line_at(view.result, i).flow.region ==
                      litryn_paragraph_optimizer_line_at(expected->result, i).flow.region &&
                  litryn_paragraph_optimizer_line_at(view.result, i).flow.block_start ==
                      litryn_paragraph_optimizer_line_at(expected->result, i).flow.block_start &&
                  litryn_paragraph_optimizer_line_at(view.result, i).flow.above ==
                      litryn_paragraph_optimizer_line_at(expected->result, i).flow.above &&
                  litryn_paragraph_optimizer_line_at(view.result, i).flow.below ==
                      litryn_paragraph_optimizer_line_at(expected->result, i).flow.below);
        }
        if (warm)
        {
            CHECK(!result.work.edges &&
                  litryn_paragraph_optimizer_paragraph_at(view.result, 0).mode ==
                      LITRYN_PARAGRAPH_REUSED_PLAN);
        }
        litryn_paragraph_optimizer_destroy(result.result);
    }
    litryn_paragraph_reuse_destroy(reuse);
    return true;
}

static bool quality_matrix(void)
{
    const char *texts[] = {"aaa bbb ccc ddd", "a abcdefghijklmnop b c",
                           "ab­cdefgh ij",    "a b c d e",
                           "abcdef",          "a b c d e f"};
    size_t cases = 0;
    for (size_t text = 0; text < sizeof(texts) / sizeof(*texts); ++text)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        if (text == 2)
            l = (language){.words = {0, 0}, .lengths = {10, 10}, .boundaries = {5, 7}, .count = 2};
        CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &l, &h));
        for (int64_t measure = 20; measure <= 100; measure += 10)
            for (unsigned capacity_index = 0; capacity_index < 4; ++capacity_index)
            {
                spacing p = {.stretch = capacity_index * 5, .shrink = capacity_index * 3};
                litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, measure);
                q.scoring = (litryn_paragraph_scoring){.line_penalty = 10};
                litryn_paragraph_optimizer_report exact;
                litryn_paragraph_optimizer_view ev;
                CHECK(optimize(&q, &exact, &ev));
                CHECK(exhaustive(&s, &q, &ev));
                litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                                .spacing_intrinsic_user = &p,
                                                                .discretionary_intrinsic =
                                                                    certify_bounded,
                                                                .discretionary_intrinsic_user = &b};
                litryn_paragraph_optimizer_report fast;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   &options, &fast) == LITRYN_OK &&
                      fast.result);
                litryn_paragraph_optimizer_view fv;
                CHECK(litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK);
                CHECK(value_fingerprint(&ev) == value_fingerprint(&fv));
                CHECK(litryn_paragraph_optimizer_paragraph_at(ev.result, 0).overflow ==
                      litryn_paragraph_optimizer_paragraph_at(fv.result, 0).overflow);
                for (size_t i = 0; i < ev.line_count; ++i)
                {
                    CHECK(litryn_paragraph_optimizer_line_at(ev.result, i).overflow ==
                          litryn_paragraph_optimizer_line_at(fv.result, i).overflow);
                    CHECK(litryn_paragraph_optimizer_line_at(ev.result, i).final_advance ==
                          litryn_paragraph_optimizer_line_at(fv.result, i).final_advance);
                    CHECK(litryn_paragraph_optimizer_line_at(ev.result, i).cumulative_overflow ==
                          litryn_paragraph_optimizer_line_at(fv.result, i).cumulative_overflow);
                }
                CHECK(quality_reuse(&q, &options, &ev));
                if (text == 0 && measure >= 30)
                    CHECK(litryn_paragraph_optimizer_paragraph_at(ev.result, 0).overflow == 0);
                litryn_paragraph_optimizer_destroy(fast.result);
                litryn_paragraph_optimizer_destroy(exact.result);
                ++cases;
            }
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    printf("fit-first exhaustive, interactive and selected-plan reuse: %zu cases\n", cases);
    return true;
}

static bool quality_arithmetic(void)
{
    litryn_paragraph_optimizer_request q = {.max_inline_advance = 100};
    litryn_optimizer_builder b = {.request = &q};
    litryn_optimizer_candidate c = {0};
    litryn_justification_line facts = {
        .natural_advance = 150, .effective_natural_advance = 150, .total_shrink = 60};
    litryn_line_compose_line physical = {.end = LITRYN_LINEFLOW_PARAGRAPH_END, .display_length = 1};
    litryn_paragraph_expansion_line expansion = {0};
    litryn_paragraph_tracking_line tracking = {0};
    litryn_optimizer_state s = {0};
    CHECK(litryn_optimizer_score_line(&b, &c, &facts, &physical, &expansion, &tracking, &s, 0) ==
          LITRYN_OK);
    CHECK(s.overflow == 50 && s.records[0].final_advance == 150);
    physical.end = LITRYN_LINEFLOW_HARD_BREAK;
    s = (litryn_optimizer_state){0};
    CHECK(litryn_optimizer_score_line(&b, &c, &facts, &physical, &expansion, &tracking, &s, 0) ==
          LITRYN_OK);
    CHECK(s.overflow == 50);
    physical.end = LITRYN_LINEFLOW_SOFT_WRAP;
    s = (litryn_optimizer_state){0};
    CHECK(litryn_optimizer_score_line(&b, &c, &facts, &physical, &expansion, &tracking, &s, 0) ==
          LITRYN_OK);
    CHECK(s.overflow == 0 && s.records[0].final_advance == 100);
    physical.end = LITRYN_LINEFLOW_PARAGRAPH_END;
    s = (litryn_optimizer_state){.overflow = UINT64_MAX - 49};
    CHECK(litryn_optimizer_score_line(&b, &c, &facts, &physical, &expansion, &tracking, &s, 0) ==
          LITRYN_ERROR_LIMIT);
    facts.effective_natural_advance = -50;
    s = (litryn_optimizer_state){0};
    CHECK(litryn_optimizer_score_line(&b, &c, &facts, &physical, &expansion, &tracking, &s, 0) ==
          LITRYN_OK);
    CHECK(s.overflow == 0 && s.records[0].final_advance == -50);
    facts.effective_natural_advance = INT64_MIN;
    CHECK(litryn_optimizer_score_line(&b, &c, &facts, &physical, &expansion, &tracking, &s, 0) ==
          LITRYN_ERROR_LIMIT);
    /* Suppression and demand overflow are separate checked subtractions. */
    facts.natural_advance = INT64_MIN;
    CHECK(litryn_optimizer_score_line(&b, &c, &facts, &physical, &expansion, &tracking, &s, 0) ==
          LITRYN_ERROR_LIMIT);
    facts.effective_natural_advance = INT64_MAX;
    CHECK(litryn_optimizer_score_line(&b, &c, &facts, &physical, &expansion, &tracking, &s, 0) ==
          LITRYN_ERROR_LIMIT);
    return true;
}

/* The fitting callback deliberately offers both edges and justify=true.
 * Start alignment must select only its logical starting edge independently. */
static bool start_fitting(void)
{
    const char *text = "(a b. c d e f.\\newline()(g h. i j.)";
    for (unsigned rtl = 0; rtl < 2; ++rtl)
    {
        setup s = {0};
        backend b = {.concat = true};
        spacing p = {0};
        language l = {0};
        CHECK(prepare(&s, text, 0, &b, rtl ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
        litryn_hyphenation_result *h;
        CHECK(hyphenate(&s, &l, &h));
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 35);
        q.start_aligned = true;
        q.spacing_policy = NULL;
        q.fitting = guarded_fitting;
        const litryn_paragraph_interactive_options options = {.fitting_intrinsic =
                                                                  guarded_intrinsic};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v) && exhaustive(&s, &q, &v));
        litryn_paragraph_optimizer_report fast;
        litryn_paragraph_optimizer_view fv;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                           &fast) == LITRYN_OK &&
              fast.result);
        CHECK(litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK &&
              value_fingerprint(&fv) == value_fingerprint(&v));
        bool edge = false;
        for (size_t i = 0; i < v.line_count; ++i)
        {
            CHECK(!litryn_paragraph_optimizer_line_at(v.result, i).optical_justify &&
                  litryn_paragraph_optimizer_line_at(v.result, i).fitting_target ==
                      35 + (rtl ? litryn_paragraph_optimizer_line_at(v.result, i).optical_right
                                : litryn_paragraph_optimizer_line_at(v.result, i).optical_left));
            edge |= (rtl ? litryn_paragraph_optimizer_line_at(v.result, i).optical_right
                         : litryn_paragraph_optimizer_line_at(v.result, i).optical_left) != 0;
        }
        CHECK(edge && quality_reuse(&q, &options, &v));
        litryn_paragraph_optimizer_destroy(fast.result);
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_hyphenation_destroy(h);
        cleanup(&s);
    }
    return true;
}

/* Protruded justified paragraphs retire an overfull line's start by width (PARAGRAPH_OPTIMIZATION
 * "Width retirement"), every exchange holding as the oracle composes it, with no restart: the
 * reference, the interactive search and the complete traversal (which search it in full, closing
 * no start) select the same lines, warm or cold, and doubling the text no more than doubles the
 * edges. So do paragraphs with ligatures, and with words, numbers or a whole text against their
 * direction, whose lines are read from the index like any other. The reference, which composes
 * every line, takes the shorter text alone. */
static bool fitting_retirement(void)
{
    static const struct
    {
        const char *name;
        const char *words[8];
        litryn_typesetting_direction direction;
        litryn_u32 ligature[2];
        bool edged; /* Every cluster hangs its own amount (edge_fitting). */
    } forms[] = {{.name = "plain",
                  .words = {"(ab", "c.", "def", "gh", "ijk.", "l", "mno", "pq."},
                  .direction = LITRYN_TYPESETTING_LTR},
                 {.name = "ligatures",
                  .words = {"(fi", "c.", "defi", "gh", "fig.", "l", "mfio", "pq."},
                  .direction = LITRYN_TYPESETTING_LTR,
                  .ligature = {'f', 'i'},
                  .edged = true},
                 {.name = "embedded words",
                  .words = {"(ab", "\xd7\x90\xd7\x91\xd7\x92", "def", "gh", "\xd7\x93\xd7\x94.",
                            "12", "mno", "\xd7\x95"},
                  .direction = LITRYN_TYPESETTING_LTR,
                  .edged = true},
                 {.name = "numbers in right-to-left text",
                  .words = {"\xd7\x90\xd7\x91", "\xd7\x92.", "123", "\xd7\x93\xd7\x94\xd7\x95",
                            "4,5", "(\xd7\x96\xd7\x97", "ab", "\xd7\x98"},
                  .direction = LITRYN_TYPESETTING_RTL,
                  .ligature = {0x5d3, 0x5d4},
                  .edged = true},
                 {.name = "all against its direction",
                  .words = {"(ab", "c.", "defi", "gh", "ijk.", "l", "mno", "pq."},
                  .direction = LITRYN_TYPESETTING_RTL,
                  .ligature = {'f', 'i'},
                  .edged = true}};

    for (size_t form = 0; form < sizeof(forms) / sizeof(forms[0]); ++form)
    {
        const bool edged = forms[form].edged;
        size_t edges[2] = {0}, candidates[2] = {0};
        for (unsigned doubled = 0; doubled < 2; ++doubled)
        {
            char text[4096];
            size_t at = 0;
            for (size_t w = 0; w < (doubled ? 400u : 200u); ++w)
            {
                at += (size_t)snprintf(text + at, sizeof(text) - at, "%s%s", w ? " " : "",
                                       forms[form].words[(w * 5 + w / (edged ? 8 : 3)) % 8]);
            }
            CHECK(at < sizeof(text));
            setup s = {0};
            backend b = {.concat = true,
                         .ligature = {forms[form].ligature[0], forms[form].ligature[1]}};
            spacing p = {.stretch = 4, .shrink = 2};
            language l = {0};
            CHECK(prepare(&s, text, 0, &b, forms[form].direction));
            CHECK((s.tv.run_count > 1) == (form > 1)); /* Text at two levels. */
            litryn_hyphenation_result *h;
            CHECK(hyphenate(&s, &l, &h));
            litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 60);
            q.fitting = edged ? edge_fitting : guarded_fitting;
            litryn_paragraph_interactive_options options = {
                .spacing_intrinsic = intrinsic,
                .spacing_intrinsic_user = &p,
                .fitting_intrinsic = edged ? edge_intrinsic : guarded_intrinsic};
            litryn_paragraph_interactive_options traversal = options;
            traversal.complete_traversal = true;
            litryn_paragraph_optimizer_report r = {0}, fast, complete;
            litryn_paragraph_optimizer_view v, fv, cv;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                               &options, &fast) == LITRYN_OK &&
                  fast.result && litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK);
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      litryn_allocator_system(), &q, &traversal, &complete) == LITRYN_OK &&
                  complete.result &&
                  litryn_paragraph_optimizer_get(complete.result, &cv) == LITRYN_OK);
            v = cv;
            CHECK(doubled || optimize(&q, &r, &v));
            CHECK(value_fingerprint(&fv) == value_fingerprint(&v) &&
                  value_fingerprint(&cv) == value_fingerprint(&v) && fv.line_count == v.line_count);
            CHECK(fast.interactive.width_retired_groups && !fast.interactive.width_restarts &&
                  !fast.interactive.exact_edges && !complete.interactive.line_window_closed_starts);
            litryn_paragraph_interactive_options checked = options;
            checked.retirement_oracle = true;
            litryn_paragraph_optimizer_report oracle;
            litryn_paragraph_optimizer_view ov;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                               &checked, &oracle) == LITRYN_OK &&
                  oracle.result && litryn_paragraph_optimizer_get(oracle.result, &ov) == LITRYN_OK);
            const litryn_paragraph_interactive_work *ow = &oracle.interactive;
            CHECK(value_fingerprint(&ov) == value_fingerprint(&v) && ow->retirement_oracle_checks &&
                  ow->retirement_oracle_fast_lines && !ow->retirement_oracle_failures &&
                  !ow->retirement_oracle_overstated && !ow->retirement_oracle_mismatches);
            litryn_paragraph_optimizer_destroy(oracle.result);
            CHECK(quality_reuse(&q, &options, &v)); /* Warm equals cold. */
            edges[doubled] = fast.work.edges;
            candidates[doubled] = fast.work.candidates;
            litryn_paragraph_optimizer_destroy(complete.result);
            litryn_paragraph_optimizer_destroy(fast.result);
            litryn_paragraph_optimizer_destroy(r.result);
            litryn_hyphenation_destroy(h);
            cleanup(&s);
        }
        /* Each start's lines stay within the window: the edges grow with the candidates. */
        CHECK(edges[0] && candidates[1] >= 2 * candidates[0] - 2 &&
              edges[1] * candidates[0] <= edges[0] * candidates[1] * 11 / 10);
        printf("PASS protruded paragraphs, %s, retire overfull starts by width (%zu then %zu edges "
               "over %zu then %zu candidates)\n",
               forms[form].name, edges[0], edges[1], candidates[0], candidates[1]);
    }
    return true;
}
