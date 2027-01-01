/* Paragraphs with first lines of their own, a drop cap's, each narrowed by it, or one whose end is
 * given, and split ones, in a story of one measure (PARAGRAPH_OPTIMIZATION "First lines"): the
 * search of the index sets the reference build's lines with each adjustment, and takes no more
 * lines for them than for a paragraph without. */

enum
{
    OWN_PARAGRAPHS = 3,
    OWN_REGIONS = 4,
    OWN_TEXT = 6144
};

typedef struct own_lines
{
    const litryn_typesetting_view *shaped;
    litryn_paragraph_region regions[OWN_REGIONS];
    litryn_paragraph_block_space spaces[OWN_PARAGRAPHS];
    litryn_paragraph_keep keeps[OWN_PARAGRAPHS];
    litryn_layout_unit indents[OWN_PARAGRAPHS], line_indents[2 * OWN_PARAGRAPHS];
    unsigned char cap_lines[OWN_PARAGRAPHS];
    litryn_layout_unit cap_widths[OWN_PARAGRAPHS], cap_pitches[OWN_PARAGRAPHS];
    size_t cap_ends[OWN_PARAGRAPHS], first_ends[OWN_PARAGRAPHS];
    unsigned lanes[OWN_PARAGRAPHS];
    litryn_layout_unit lane_measures[OWN_PARAGRAPHS];
    bool oriented[OWN_PARAGRAPHS];
    capacity_vertical vertical;
} own_lines;

/* As edge_fitting, but that a line beside a drop cap hangs nothing at the cap's side. */
static litryn_result own_fitting(void *user, const litryn_optical_fitting_request *q,
                                 litryn_optical_fitting_allowance *out)
{
    const own_lines *o = user;
    const litryn_result status = edge_fitting(NULL, q, out);
    const size_t p = litryn_line_compose_line_at(q->composition, q->line).paragraph;
    if (q->line_in_paragraph && q->line_in_paragraph < o->cap_lines[p])
    {
        const bool right = (litryn_typesetting_paragraph_at(o->shaped, p).base_level & 1u) != 0;
        *(right ? &out->right : &out->left) = 0;
    }
    return status;
}

static litryn_paragraph_flow own_flow(own_lines *o, size_t regions, size_t paragraphs)
{
    return (litryn_paragraph_flow){.regions = o->regions,
                                   .region_count = regions,
                                   .spacing = o->spaces,
                                   .spacing_count = paragraphs,
                                   .vertical = capacity_height,
                                   .vertical_intrinsic = capacity_certify,
                                   .vertical_user = &o->vertical,
                                   .keeps = o->keeps,
                                   .keep_count = paragraphs,
                                   .indents = o->indents,
                                   .indent_count = paragraphs,
                                   .line_indents = o->line_indents,
                                   .cap_lines = o->cap_lines,
                                   .cap_widths = o->cap_widths,
                                   .cap_pitches = o->cap_pitches,
                                   .cap_ends = o->cap_ends,
                                   .cap_count = paragraphs,
                                   .first_line_ends = o->first_ends,
                                   .first_line_count = paragraphs,
                                   .split_lanes = o->lanes,
                                   .split_measures = o->lane_measures,
                                   .split_count = paragraphs};
}

/* Up to three paragraphs, of two letters, whose words tie, or of both directions (mixed_text), some
 * of their spaces line breaks. */
static size_t own_text(uint64_t *r, bool tall, char text[OWN_TEXT])
{
    const size_t paragraphs = 1 + draw(r, OWN_PARAGRAPHS);
    const size_t breaks = draw(r, 3) ? 0 : 2 + draw(r, 12); /* One space in as many. */
    size_t at = 0;
    for (size_t i = 0; i < paragraphs; ++i)
    {
        char words[2048];
        litryn_u32 seed = (litryn_u32)draw(r, UINT32_MAX);
        if (draw(r, 2))
            capacity_text(&seed, true, tall, words, &(language){0});
        else
            mixed_text(&seed, words, sizeof(words), false);
        if (i)
            at += (size_t)snprintf(text + at, OWN_TEXT - at, "\n\n");
        for (const char *c = words; *c && at + 16 < OWN_TEXT; ++c)
        {
            if (*c == ' ' && breaks && !draw(r, breaks))
                at += (size_t)snprintf(text + at, OWN_TEXT - at, "\\newline()");
            else
                text[at++] = *c;
        }
    }
    text[at] = 0;
    return paragraphs;
}

/* Where paragraph p's first line ends, from its start: at one of its first breaks, none past its
 * first line break, in half of them at the last hyphenation point before that (none where a `zone`
 * may refuse it), and none within its first word where `whole`. SIZE_MAX where it has none but its
 * end. */
static size_t own_first_end(uint64_t *r, const setup *s, size_t p, bool whole, bool zone)
{
    const size_t breaks = test_records_in(&s->tv, LITRYN_PARAGRAPH_BREAKS, p);
    const size_t points = test_records_in(&s->tv, LITRYN_PARAGRAPH_HYPHENS, p);
    const size_t words = 1 + draw(r, 9);
    const bool hyphenated = draw(r, 2) != 0 && !zone;
    size_t first = SIZE_MAX;
    size_t end = SIZE_MAX;
    for (size_t i = 0; i < words && i < breaks; ++i)
    {
        const litryn_linebreak_opportunity at = test_break_in(&s->tv, p, i);
        if (at.terminal)
            break;
        if (whole && first == SIZE_MAX && ends_at_soft_hyphen(s, at.logical_boundary))
            continue;
        end = at.logical_boundary;
        first = first == SIZE_MAX ? end : first;
        if (at.kind == LITRYN_LINEBREAK_MANDATORY)
            break;
    }
    size_t last = 0;
    for (size_t i = 0; hyphenated && end != SIZE_MAX && i < points; ++i)
    {
        const litryn_hyphenation_candidate h = test_candidate_in(&s->tv, p, i);
        if (h.logical_boundary < end && (!whole || h.logical_boundary > first))
            last = h.logical_boundary > last ? h.logical_boundary : last;
    }
    end = last ? last : end;
    return end == SIZE_MAX ? SIZE_MAX
                           : end - litryn_typesetting_paragraph_at(&s->tv, p).logical_start;
}

/* What each paragraph has of its own: a cap or lanes, either with a given first line or without,
 * one alone, or an indent; one cap in eight leaves its lines next to nothing. One with line breaks
 * has a cap or a first line, which sets it whole: without, each stretch between two of them is
 * searched in passes of its own, and in one with the others by the reference build. */
static void own_draw(uint64_t *r, own_lines *o, const setup *s, size_t paragraphs, int64_t width,
                     bool zone)
{
    for (size_t p = 0; p < paragraphs; ++p)
    {
        const size_t start = litryn_typesetting_paragraph_at(&s->tv, p).logical_start;
        bool broken = false;
        for (size_t i = 0; i < test_records_in(&s->tv, LITRYN_PARAGRAPH_BREAKS, p); ++i)
        {
            const litryn_linebreak_opportunity at = test_break_in(&s->tv, p, i);
            broken |= at.kind == LITRYN_LINEBREAK_MANDATORY && !at.terminal;
        }
        const size_t what = draw(r, broken ? 7 : 9);
        const bool capped = what < 4, given = what >= 3 && what < 7;
        o->spaces[p] = (litryn_paragraph_block_space){(int64_t)draw(r, 5), 3};
        o->keeps[p].minimum_before = (unsigned char)draw(r, 3);
        o->keeps[p].minimum_after = (unsigned char)draw(r, 3);
        o->indents[p] = draw(r, 2) ? (litryn_layout_unit)draw(r, 20) : 0;
        o->line_indents[2 * p] =
            capped ? 0 : (litryn_layout_unit)draw(r, 20) - (o->indents[p] < 9 ? o->indents[p] : 9);
        o->first_ends[p] = given ? own_first_end(r, s, p, capped, zone) : SIZE_MAX;
        o->oriented[p] = draw(r, 6) == 0;
        if (capped)
        {
            const bool narrow = draw(r, 8) == 0;
            o->cap_lines[p] = (unsigned char)(2 + draw(r, 4));
            o->cap_widths[p] = narrow ? width - 4 + (litryn_layout_unit)draw(r, 8)
                                      : 1 + (litryn_layout_unit)draw(r, (size_t)width * 3 / 4);
            o->cap_pitches[p] = 20;
            const litryn_typesetting_cluster cap = litryn_typesetting_cluster_at(
                &s->tv, litryn_typesetting_cluster_lower(&s->tv, start + 1) - 1);
            o->cap_ends[p] = cap.logical_start + cap.logical_length - start;
        }
        else if (what == 6 || what == 7)
        {
            const size_t lanes = 2 + draw(r, 2);
            o->lanes[p] = (unsigned)lanes;
            o->lane_measures[p] = width / (litryn_layout_unit)lanes;
        }
    }
}

typedef struct own_totals
{
    size_t checks, fast, exact, retired, restarts, shorts, warm, windowed;
} own_totals;

/* What a case that failed drew. */
static void own_show(uint64_t seed, const own_lines *o, const litryn_paragraph_optimizer_request *q,
                     const backend *b, unsigned resources, size_t paragraphs, const char *text)
{
    fprintf(stderr,
            "own lines %llu: resources=%u ragged=%d balance=%d width=%lld seed=%u backtracking=%d "
            "withheld=%d zone=%lld limit=%u\n",
            (unsigned long long)seed, resources, q->start_aligned, q->scoring.balance,
            (long long)q->max_inline_advance, b->seed, b->backtracking_scalar != 0,
            o->vertical.withhold, (long long)q->scoring.hyphenate_zone, q->scoring.hyphenate_limit);
    for (size_t i = 0; i < paragraphs; ++i)
        fprintf(stderr, "  %zu: cap %d x %lld first %zu lanes %u indents %lld %lld%s\n", i,
                o->cap_lines[i], (long long)o->cap_widths[i], o->first_ends[i], o->lanes[i],
                (long long)o->indents[i], (long long)o->line_indents[2 * i],
                q->flow->line_oriented && o->oriented[i] ? " oriented" : "");
    fprintf(stderr, "%s\n", text);
}

/* One random text, its dress and its adjustments: the reference, the bounded search, with its
 * oracle and out of a store too, and the complete traversal select the same lines. Where the window
 * of lines closes a start of the bounded search (PARAGRAPH_OPTIMIZATION "Window of lines"), its
 * lines may be others, on each of its routes the same. */
static bool own_case(uint64_t seed, own_totals *totals)
{
    uint64_t r = (seed + 1) * UINT64_C(0x9e3779b97f4a7c15);
    char text[OWN_TEXT], tracked[2 * OWN_TEXT];
    const bool tall = draw(&r, 4) == 0;
    const size_t paragraphs = own_text(&r, tall, text);
    const unsigned resources = (unsigned)draw(&r, 32); /* Of the five below. */
    const bool fixed = (resources & 16) != 0;
    const int64_t scale = fixed ? 10 : 1;
    if (fixed)
    {
        capacity_positive = draw(&r, 2) != 0;
        capacity_tracked(text, tracked, sizeof(tracked));
        capacity_positive = false;
    }
    const litryn_typesetting_direction directions[] = {
        LITRYN_TYPESETTING_LTR, LITRYN_TYPESETTING_RTL, LITRYN_TYPESETTING_AUTO};
    setup s = {0};
    backend b = {.concat = true,
                 .patch_advance = 10,
                 .mark_advance = 5,
                 .ligature = {'f', 'i'},
                 .upem = fixed ? 10 : 0};
    b.backtracking_scalar = !(resources & 8) && draw(&r, 8) == 0 ? 'b' : 0;
    b.positive_seed = true;
    b.seed = draw(&r, 3) == 0 ? (unsigned)draw(&r, 1000) | 1u : 0;
    if (draw(&r, 4) == 0)
    {
        b.concat_unsafe_start = draw(&r, strlen(text));
        b.concat_unsafe_end = b.concat_unsafe_start + 1 + draw(&r, 12);
    }
    const litryn_typesetting_direction direction = directions[draw(&r, 3)];
    CHECK(prepare(&s, fixed ? tracked : text, 0, &b, direction));
    size_t every = draw(&r, 4);
    CHECK(discover(&s, provide_letters, &every));
    CHECK(test_records_in(&s.tv, LITRYN_PARAGRAPH_BREAKS, paragraphs - 1));

    const int64_t width = scale * (25 + (int64_t)draw(&r, 200));
    own_lines o = {.shaped = &s.tv, .vertical = {.withhold = tall}};
    const size_t regions = 1 + draw(&r, OWN_REGIONS);
    for (size_t i = 0; i < regions; ++i)
        o.regions[i] =
            (litryn_paragraph_region){.measure = width, .extent = 25 + (int64_t)draw(&r, 200)};
    const litryn_layout_unit zone =
        draw(&r, 4) ? 0 : scale * (1 + (litryn_layout_unit)draw(&r, 40));
    own_draw(&r, &o, &s, paragraphs, width, zone > 0);
    litryn_paragraph_flow flow = own_flow(&o, regions, paragraphs);
    if (draw(&r, 4) == 0)
    {
        flow.line_oriented = o.oriented;
        flow.composer_count = paragraphs;
    }

    const bool ragged = draw(&r, 4) == 0;
    const bool extreme = draw(&r, 6) == 0;
    spacing p = {.stretch = scale * (int64_t)draw(&r, 25)};
    p.shrink = scale * (int64_t)draw(&r, 9);
    expansion_policy scaling = {.stretch = 10000 * (litryn_u32)draw(&r, 6)};
    scaling.shrink = extreme ? 900000 : 10000 * (litryn_u32)draw(&r, 10);
    tracking_test_policy letters = {.stretch = scale * (int64_t)draw(&r, 3),
                                    .space_shrink = extreme ? scale * 40 : 0};
    letters.shrink = scale * (int64_t)draw(&r, 3);
    static const litryn_desired_spacing desired[] = {{-20, 1}, {30, 0}, {-90, 0}, {10, -1}};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, width);
    q.flow = &flow;
    q.start_aligned = ragged;
    q.spacing_policy = ragged ? NULL : q.spacing_policy;
    q.expansion_policy = resources & 1 && !ragged ? expand_policy : NULL;
    q.expansion_user = &scaling;
    q.tracking_policy = resources & 2 && !ragged ? track_policy : NULL;
    q.tracking_user = &letters;
    q.desired = resources & 4 ? desired_runs : NULL;
    q.desired_user = (void *)&desired[draw(&r, 4)];
    q.fitting = resources & 8 ? own_fitting : NULL;
    q.fitting_user = &o;
    q.justify_last = !ragged && draw(&r, 5) == 0;
    q.scoring.balance = ragged && draw(&r, 3) == 0;
    q.scoring.adjacent_fitness_demerits = draw(&r, 2) * 10000;
    q.scoring.double_discretionary_demerits = draw(&r, 2) * 2500;
    q.scoring.final_discretionary_demerits = draw(&r, 2) * 9000;
    q.scoring.automatic_hyphenation_penalty = (litryn_u32)draw(&r, 3) * 50;
    q.scoring.hyphenate_limit = draw(&r, 4) ? 0 : 1 + (litryn_u32)draw(&r, 2);
    q.scoring.hyphenate_zone = zone;
    const bool certified = draw(&r, 8) != 0;
    litryn_paragraph_interactive_options options = {
        .spacing_intrinsic = ragged ? NULL : intrinsic,
        .spacing_intrinsic_user = &p,
        .discretionary_intrinsic = certified ? certify_bounded : NULL,
        .discretionary_intrinsic_user = certified ? &b : NULL,
        .expansion_intrinsic = q.expansion_policy ? expand_intrinsic : NULL,
        .expansion_intrinsic_user = &scaling,
        .tracking_intrinsic = q.tracking_policy ? track_intrinsic : NULL,
        .tracking_intrinsic_user = &letters,
        .fitting_intrinsic = q.fitting ? edge_intrinsic : NULL};

    litryn_paragraph_optimizer_report reference;
    litryn_paragraph_optimizer_view rv;
    const litryn_result built =
        litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &reference);
    if (built != LITRYN_OK || !reference.result)
    {
        fprintf(stderr, "reference status=%d outcome=%d at %zu to %zu\n", (int)built,
                built == LITRYN_OK ? (int)reference.outcome : -1, reference.line_start,
                reference.boundary);
        own_show(seed, &o, &q, &b, resources, paragraphs, text);
        return false;
    }
    CHECK(litryn_paragraph_optimizer_get(reference.result, &rv) == LITRYN_OK && totals_match(&rv));
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    const uint64_t full = value_fingerprint(&rv);
    uint64_t bounded = full;
    for (unsigned route = 0; route < 5; ++route)
    {
        /* The bounded search, with its oracle, the complete one, and into a store and out of it. */
        options.retirement_oracle = route == 1;
        options.complete_traversal = route == 2;
        q.reuse = route < 3 ? NULL : reuse;
        q.reuse_identity = (const unsigned char *)"own";
        q.reuse_identity_length = 3;
        litryn_paragraph_optimizer_report set;
        litryn_paragraph_optimizer_view v;
        const litryn_result status = litryn_paragraph_optimizer_build_interactive(
            litryn_allocator_system(), &q, &options, &set);
        const litryn_paragraph_interactive_work *w = &set.interactive;
        const bool got = status == LITRYN_OK && set.result &&
                         litryn_paragraph_optimizer_get(set.result, &v) == LITRYN_OK;
        if (got && !route && w->line_window_closed_starts)
            bounded = value_fingerprint(&v);
        const uint64_t expected = options.complete_traversal ? full : bounded;
        if (!got || value_fingerprint(&v) != expected || w->retirement_oracle_failures ||
            w->retirement_oracle_overstated || w->retirement_oracle_mismatches)
        {
            fprintf(stderr,
                    "route=%u status=%d outcome=%d: failures=%zu overstated=%zu mismatches=%zu\n",
                    route, (int)status, status == LITRYN_OK ? (int)set.outcome : -1,
                    w->retirement_oracle_failures, w->retirement_oracle_overstated,
                    w->retirement_oracle_mismatches);
            own_show(seed, &o, &q, &b, resources, paragraphs, text);
            return false;
        }
        CHECK(expected != full || capacity_same(&rv, &v));
        if (!route)
        {
            totals->windowed += bounded != full;
            totals->fast += w->safe_edges + w->prepared_reuse_edges;
            totals->exact += w->exact_edges;
            totals->retired += w->width_retired_groups;
            totals->restarts += w->width_restarts;
            totals->shorts += w->short_skipped_edges;
        }
        totals->checks += w->retirement_oracle_checks;
        totals->warm += route == 4 ? set.reuse_hits : 0;
        litryn_paragraph_optimizer_destroy(set.result);
    }
    litryn_paragraph_reuse_destroy(reuse);
    litryn_paragraph_optimizer_destroy(reference.result);
    cleanup(&s);
    return true;
}

static bool own_lines_from(uint64_t first, uint64_t count)
{
    own_totals totals = {0};
    for (uint64_t seed = first; seed < first + count; ++seed)
        CHECK(own_case(seed, &totals));
    printf("own lines %llu to %llu: retired=%zu checks=%zu restarts=%zu short=%zu fast=%zu "
           "exact=%zu warm=%zu windowed=%zu\n",
           (unsigned long long)first, (unsigned long long)(first + count - 1), totals.retired,
           totals.checks, totals.restarts, totals.shorts, totals.fast, totals.exact, totals.warm,
           totals.windowed);
    CHECK(count < 100 || (totals.retired && totals.checks && totals.shorts && totals.fast &&
                          totals.exact && totals.warm));
    return true;
}

static bool own_lines_random(void)
{
    return own_lines_from(0, 400);
}

/* A drop cap, a given first line, line breaks between words beside a cap and lanes: the search of
 * the index takes the paragraph's lines, set with protrusion, from about as many starts to a break
 * as without them, whatever its length, and composes none but the given first line and those the
 * breaks shape again. */
static bool own_lines_follow_the_text(void)
{
    static const char *const names[] = {"plain", "cap", "first line", "cap and breaks", "lanes"};
    static const char *const words[] = {"ab", "cde", "f", "ghij", "kl", "mnopq", "rs", "tuv"};

    enum
    {
        DRESSES = sizeof(names) / sizeof(*names)
    };

    size_t edges[DRESSES][2], candidates[DRESSES][2];
    for (size_t dress = 0; dress < DRESSES; ++dress)
    {
        for (size_t doubled = 0; doubled < 2; ++doubled)
        {
            char text[4096];
            size_t at = 0;
            size_t first = 0; /* Past eight words. */
            uint64_t r = 7;
            for (size_t w = 0; w < (doubled ? 400u : 200u); ++w)
            {
                const char *between = !w ? "" : dress == 3 && w % 50 == 0 ? "\\newline()" : " ";
                first = w == 8 ? at + 1 : first;
                at += (size_t)snprintf(text + at, sizeof(text) - at, "%s%s", between,
                                       words[draw(&r, sizeof(words) / sizeof(*words))]);
            }
            setup s = {0};
            backend b = {.concat = true};
            spacing p = {.stretch = 6, .shrink = 3};
            language l = {0};
            CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
            CHECK(hyphenate(&s, &l));
            own_lines o = {.shaped = &s.tv,
                           .regions = {{300, 1000000}},
                           .first_ends = {dress == 2 ? first : SIZE_MAX}};
            if (dress == 1 || dress == 3)
            {
                o.cap_lines[0] = 3;
                o.cap_widths[0] = 60;
                o.cap_pitches[0] = 20;
                o.cap_ends[0] = 1;
            }
            o.lanes[0] = dress == 4 ? 2 : 0;
            o.lane_measures[0] = dress == 4 ? 145 : 0;
            const litryn_paragraph_flow flow = own_flow(&o, 1, 1);
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, 300);
            q.flow = &flow;
            q.fitting = own_fitting;
            q.fitting_user = &o;
            litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                            .spacing_intrinsic_user = &p,
                                                            .fitting_intrinsic = edge_intrinsic};
            litryn_paragraph_optimizer_report reference, fast;
            litryn_paragraph_optimizer_view rv, v;
            CHECK(optimize(&q, &reference, &rv));
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                               &options, &fast) == LITRYN_OK &&
                  fast.result && litryn_paragraph_optimizer_get(fast.result, &v) == LITRYN_OK &&
                  capacity_same(&rv, &v) && v.line_count > 10 && !fast.work.unfree_paragraphs);
            CHECK(fast.interactive.exact_edges <= (dress == 2));
            edges[dress][doubled] = fast.work.edges;
            candidates[dress][doubled] = fast.work.candidates;
            litryn_paragraph_optimizer_destroy(fast.result);
            litryn_paragraph_optimizer_destroy(reference.result);
            cleanup(&s);
        }
        printf("own lines, %s: %zu and %zu lines measured to %zu and %zu breaks\n", names[dress],
               edges[dress][0], edges[dress][1], candidates[dress][0], candidates[dress][1]);
    }
    for (size_t dress = 1; dress < DRESSES; ++dress)
        for (size_t doubled = 0; doubled < 2; ++doubled)
            CHECK(edges[dress][doubled] * 4 <= edges[0][doubled] * 5);
    return true;
}

/* A drop cap that takes another width, its paragraph's text as it was. The lines beside it that end
 * where they did are set to their new measure and not as the last plan has them, and the lines past
 * it stay that plan's. */
static bool caps_take_another_width(void)
{
    static const char *const words[] = {"ab", "cde", "f", "ghij", "kl", "mnopq", "rs", "tuv"};

    enum
    {
        CAP_LINES = 3,
        WIDTHS = 8
    };

    char text[4096];
    size_t at = 0;
    uint64_t r = 7;
    for (size_t w = 0; w < 400; ++w)
        at += (size_t)snprintf(text + at, sizeof(text) - at, "%s%s", w ? " " : "",
                               words[draw(&r, sizeof(words) / sizeof(*words))]);
    const litryn_u64 metrics = 1;
    const unsigned char identity[] = {7};
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    size_t ends[CAP_LINES] = {0};
    size_t stood = 0;
    size_t kept = 0;
    for (size_t e = 0; e < WIDTHS; ++e)
    {
        setup s = {0};
        backend b = {.concat = true};
        spacing p = {.stretch = 6, .shrink = 3};
        language l = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        own_lines o = {.shaped = &s.tv,
                       .regions = {{300, 1000000}},
                       .first_ends = {SIZE_MAX},
                       .cap_lines = {CAP_LINES},
                       .cap_widths = {60 + (litryn_layout_unit)(e * 3 % 4)},
                       .cap_pitches = {20},
                       .cap_ends = {1}};
        litryn_paragraph_flow flow = own_flow(&o, 1, 1);
        flow.paragraph_identity = &metrics;
        flow.identity_count = flow.identity_words = 1;
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 300);
        q.flow = &flow;
        const litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                              .spacing_intrinsic_user = &p};
        litryn_paragraph_optimizer_report reference, fast;
        litryn_paragraph_optimizer_view rv, v;
        CHECK(optimize(&q, &reference, &rv));
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                           &fast) == LITRYN_OK &&
              fast.result && litryn_paragraph_optimizer_get(fast.result, &v) == LITRYN_OK &&
              capacity_same(&rv, &v) && v.line_count > 40);
        for (size_t i = 0; i < CAP_LINES; ++i)
        {
            const size_t end =
                litryn_paragraph_optimizer_line_at(v.result, i).selected.consumed_boundary;
            stood += end == ends[i];
            ends[i] = end;
        }
        kept += e ? fast.counted.copied : 0;
        litryn_paragraph_optimizer_destroy(fast.result);
        litryn_paragraph_optimizer_destroy(reference.result);
        cleanup(&s);
    }
    litryn_paragraph_reuse_destroy(reuse);
    CHECK(stood && kept);
    printf("PASS drop caps of another width: %zu lines beside them end where they did, %zu past "
           "them kept\n",
           stood, kept);
    return true;
}
