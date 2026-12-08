/* Bounded search over the seeded corpus: width retirement, certified vertical metrics
 * and stable-measure merging must select exactly the lines of the reference build and
 * of complete traversal, and every unit of real work stays charged. */
typedef struct capacity_vertical
{
    bool withhold;
    litryn_layout_unit lie;
} capacity_vertical;

static litryn_result capacity_certify(void *user,
                                      const litryn_paragraph_vertical_intrinsic_request *q,
                                      litryn_paragraph_vertical_certificate *out)
{
    const capacity_vertical *v = user;
    if (v->withhold && q->fragment)
    {
        *out = (litryn_paragraph_vertical_certificate){0};
        return LITRYN_OK;
    }
    *out = (litryn_paragraph_vertical_certificate){.certified = true, .vertical = {12 + v->lie, 8}};
    return LITRYN_OK;
}

static litryn_result capacity_height(void *user, const litryn_line_compose_view *v, size_t line,
                                     litryn_paragraph_vertical *out)
{
    (void)user;
    return region_height(NULL, v, line, out);
}

typedef struct capacity_totals
{
    size_t cases, retired, skipped, restarts, certified, withheld, exhaustive, reused;
    size_t uniform_edges, uniform_reference, unequal_materialized, unequal_reference;
} capacity_totals;

static bool capacity_same(const litryn_paragraph_optimizer_view *a,
                          const litryn_paragraph_optimizer_view *z)
{
    CHECK(value_fingerprint(a) == value_fingerprint(z) && a->line_count == z->line_count);
    for (size_t i = 0; i < a->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line *x = &a->lines[i];
        const litryn_paragraph_optimizer_line *y = &z->lines[i];
        CHECK(x->selected.logical_start == y->selected.logical_start &&
              x->selected.consumed_boundary == y->selected.consumed_boundary &&
              x->selected.source == y->selected.source &&
              x->selected.source_index == y->selected.source_index &&
              x->selected.measure == y->selected.measure && x->flow.region == y->flow.region &&
              x->flow.block_start == y->flow.block_start && x->flow.above == y->flow.above &&
              x->flow.below == y->flow.below && x->overflow == y->overflow);
    }
    return true;
}

static litryn_u32 capacity_next(litryn_u32 *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

/* Words of a small alphabet produce plenty of exact ties. */
static size_t capacity_text(litryn_u32 *seed, bool hyphens, bool tall, char *text, language *l)
{
    const size_t words = 6 + capacity_next(seed) % 20;
    const bool paragraphs = !hyphens && capacity_next(seed) % 3 == 0;
    size_t at = 0;
    size_t count = 1;
    for (size_t w = 0; w < words; ++w)
    {
        if (w)
        {
            const bool split = paragraphs && capacity_next(seed) % 9 == 0 && w + 1 < words;
            text[at++] = split ? '\n' : ' ';
            if (split)
            {
                text[at++] = '\n';
                ++count;
            }
        }
        const size_t length = 1 + capacity_next(seed) % 7;
        if (hyphens && length >= 4 && l->count < 16)
        {
            l->words[l->count] = at;
            l->lengths[l->count] = length;
            l->boundaries[l->count] = at + 2;
            ++l->count;
        }
        for (size_t i = 0; i < length; ++i)
        {
            text[at++] = tall && capacity_next(seed) % 37 == 0 ? 'Q' : (char)('a' + (w + i) % 2);
        }
    }
    text[at] = 0;
    return count;
}

static bool capacity_case(litryn_u32 seed, unsigned kind, bool hyphens, bool start_aligned,
                          bool fit_first, unsigned measures, capacity_totals *totals)
{
    char text[512];
    language l = {0};
    const bool tall = measures == 2 && seed % 2;
    const size_t paragraphs = capacity_text(&seed, hyphens, tall, text, &l);
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    spacing p = {.stretch = (int64_t)(capacity_next(&seed) % 30),
                 .shrink = (int64_t)(capacity_next(&seed) % 10)};
    int64_t width = 20 + (int64_t)(capacity_next(&seed) % 110);
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, width);
    q.selection =
        fit_first ? LITRYN_PARAGRAPH_SELECTION_FIT_FIRST : LITRYN_PARAGRAPH_SELECTION_SCORE_ONLY;
    if (kind % 2)
    {
        q.scoring.adjacent_fitness_demerits = 10000;
        q.scoring.double_discretionary_demerits = 2500;
    }
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = certify_bounded,
                                                    .discretionary_intrinsic_user = &b};
    if (kind == 4)
    {
        /* Uncertified hyphens compose exactly, so a retiring segment restarts in full. */
        options.discretionary_intrinsic = NULL;
        options.discretionary_intrinsic_user = NULL;
    }
    if (start_aligned)
    {
        q.start_aligned = true;
        q.spacing_policy = NULL;
        q.spacing_user = NULL;
        options.spacing_intrinsic = NULL;
        options.spacing_intrinsic_user = NULL;
    }
    litryn_paragraph_region regions[6];
    capacity_vertical certificate = {.withhold = tall};
    litryn_paragraph_keep keeps[8] = {{0}};
    litryn_paragraph_block_space spacing_between[8];
    litryn_layout_unit indents[8] = {0};
    litryn_paragraph_flow flow = {0};
    if (measures)
    {
        const size_t count = 2 + capacity_next(&seed) % 5;
        for (size_t i = 0; i < count; ++i)
        {
            regions[i] = (litryn_paragraph_region){
                .measure = measures == 1 ? width : 25 + (int64_t)(capacity_next(&seed) % 90),
                .extent = 25 + (int64_t)(capacity_next(&seed) % 150)};
        }
        for (size_t i = 0; i < 8; ++i)
        {
            spacing_between[i] = (litryn_paragraph_block_space){(int64_t)(seed % 5), 3};
            keeps[i].minimum_before = keeps[i].minimum_after = kind % 3 == 2 ? 2 : 0;
            keeps[i].with_next = kind % 3 == 2 && i == 0;
        }
        flow = (litryn_paragraph_flow){.regions = regions,
                                       .region_count = count,
                                       .spacing = spacing_between,
                                       .spacing_count = paragraphs,
                                       .vertical = capacity_height,
                                       .vertical_intrinsic = capacity_certify,
                                       .vertical_user = &certificate,
                                       .keeps = kind % 3 == 2 ? keeps : NULL,
                                       .keep_count = kind % 3 == 2 ? paragraphs : 0};
        /* Every other paragraph narrows its measure, as a list item does. */
        if (kind == 3)
        {
            for (size_t i = 0; i < 8; ++i)
            {
                indents[i] = i % 2 ? 0 : width / 4;
            }
            flow.indents = indents;
            flow.indent_count = paragraphs;
        }
        q.flow = &flow;
    }
    if (paragraphs > 8)
    {
        litryn_hyphenation_destroy(h);
        cleanup(&s);
        return true;
    }
    litryn_paragraph_optimizer_report reference;
    litryn_paragraph_optimizer_report bounded;
    litryn_paragraph_optimizer_report complete;
    litryn_paragraph_interactive_options traversal = options;
    traversal.complete_traversal = true;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &reference) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                       &bounded) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &traversal,
                                                       &complete) == LITRYN_OK);
    CHECK(reference.outcome == bounded.outcome && reference.outcome == complete.outcome);
    ++totals->cases;
    if (reference.result)
    {
        litryn_paragraph_optimizer_view rv;
        litryn_paragraph_optimizer_view bv;
        litryn_paragraph_optimizer_view cv;
        CHECK(litryn_paragraph_optimizer_get(reference.result, &rv) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_get(bounded.result, &bv) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_get(complete.result, &cv) == LITRYN_OK);
        if (!capacity_same(&rv, &bv) || !capacity_same(&rv, &cv))
        {
            fprintf(stderr, "capacity corpus kind=%u hyphens=%d start=%d fit=%d measures=%u: %s\n",
                    kind, hyphens, start_aligned, fit_first, measures, text);
            return false;
        }
        /* Independent complete-path objective, where small enough to enumerate. */
        if (paragraphs == 1 && kind % 3 != 2 && kind != 3 && bounded.work.candidates < 12)
        {
            CHECK(exhaustive(&s, &q, &bv));
            ++totals->exhaustive;
        }
        if (paragraphs == 1 && kind % 3 != 2)
        {
            /* Warm selected-plan reuse equals the cold reference. */
            CHECK(quality_reuse(&q, &options, &rv));
            ++totals->reused;
        }
        totals->retired += bounded.interactive.width_retired_groups;
        totals->skipped += bounded.interactive.width_skipped_edges;
        totals->restarts += bounded.interactive.width_restarts;
        totals->certified += bounded.interactive.vertical_certified_edges;
        totals->withheld += bounded.interactive.vertical_exact_edges;
        if (measures == 2)
        {
            totals->unequal_materialized += bounded.work.materialized_edges;
            totals->unequal_reference += reference.work.materialized_edges;
        }
        else
        {
            totals->uniform_edges += bounded.work.edges;
            totals->uniform_reference += complete.work.edges;
        }
        /* Allowance use accounts for all reported edges, and a tight allowance
         * refuses deterministically with an untouched report. */
        litryn_paragraph_work_budget budget = search_allowance(SIZE_MAX);
        q.work_budget = &budget;
        litryn_paragraph_optimizer_report charged;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                           &charged) == LITRYN_OK &&
              charged.result);
        const size_t edges = SIZE_MAX - budget.remaining[LITRYN_PARAGRAPH_WORK_EDGES];
        CHECK(edges >= charged.work.edges && edges == bounded.work.edges);
        litryn_paragraph_optimizer_destroy(charged.result);
        for (unsigned attempt = 0; edges && attempt < 2; ++attempt)
        {
            budget = search_allowance(SIZE_MAX);
            budget.remaining[LITRYN_PARAGRAPH_WORK_EDGES] = edges - 1;
            litryn_paragraph_optimizer_report refused;
            memset(&refused, 0x5a, sizeof(refused));
            const litryn_paragraph_optimizer_report untouched = refused;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      litryn_allocator_system(), &q, &options, &refused) == LITRYN_ERROR_LIMIT &&
                  budget.exhausted == LITRYN_PARAGRAPH_WORK_EDGES &&
                  !budget.remaining[LITRYN_PARAGRAPH_WORK_EDGES] &&
                  !memcmp(&refused, &untouched, sizeof(refused)));
        }
        q.work_budget = NULL;
    }
    litryn_paragraph_optimizer_destroy(reference.result);
    litryn_paragraph_optimizer_destroy(bounded.result);
    litryn_paragraph_optimizer_destroy(complete.result);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

/* A certificate differing from the ordinary callback cannot publish: final replay
 * compares every selected line and refuses atomically. */
static bool capacity_false_certificate(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {.stretch = 20, .shrink = 5};
    CHECK(prepare(&s, "a bb c dd e ff g hh i jj k ll", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    const litryn_paragraph_region regions[] = {{35, 45}, {55, 500}};
    capacity_vertical certificate = {.lie = 1};
    const litryn_paragraph_block_space space = {0, 0};
    const litryn_paragraph_flow flow = {.regions = regions,
                                        .region_count = 2,
                                        .spacing = &space,
                                        .spacing_count = 1,
                                        .vertical = capacity_height,
                                        .vertical_intrinsic = capacity_certify,
                                        .vertical_user = &certificate};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 55);
    q.flow = &flow;
    q.selection = LITRYN_PARAGRAPH_SELECTION_FIT_FIRST;
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p};
    test_allocator_state memory = {0};
    litryn_paragraph_optimizer_report r;
    memset(&r, 0x5a, sizeof(r));
    const litryn_paragraph_optimizer_report untouched = r;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q, &options,
                                                       &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&r, &untouched, sizeof(r)) && !memory.live_count && !memory.metadata_error);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

/* Allocation failure at every search site leaves no partial owner, with both new
 * indexes live: an unequal-measure certified search and a retiring uniform search. */
static bool capacity_allocation_sweep(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {.stretch = 20, .shrink = 5};
    CHECK(prepare(&s, "a bb c dd e ff g hh i jj k ll", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    const litryn_paragraph_region regions[] = {{35, 45}, {55, 500}};
    capacity_vertical certificate = {0};
    const litryn_paragraph_block_space space = {0, 0};
    const litryn_paragraph_flow flow = {.regions = regions,
                                        .region_count = 2,
                                        .spacing = &space,
                                        .spacing_count = 1,
                                        .vertical = capacity_height,
                                        .vertical_intrinsic = capacity_certify,
                                        .vertical_user = &certificate};
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p};
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 55);
        q.flow = mode ? &flow : NULL;
        q.selection = LITRYN_PARAGRAPH_SELECTION_FIT_FIRST;
        size_t sites = 0;
        for (size_t failure = 0;; ++failure)
        {
            test_allocator_state memory = {.fail_on_attempt = failure};
            litryn_paragraph_optimizer_report r;
            const litryn_result status = litryn_paragraph_optimizer_build_interactive(
                test_allocator_make(&memory), &q, &options, &r);
            if (failure && status == LITRYN_OK)
            {
                litryn_paragraph_optimizer_destroy(r.result);
                sites = failure;
                CHECK(!memory.live_count && !memory.metadata_error);
                break;
            }
            if (!failure)
            {
                CHECK(status == LITRYN_OK);
                litryn_paragraph_optimizer_destroy(r.result);
            }
            else
            {
                CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
            }
            CHECK(!memory.live_count && !memory.metadata_error);
        }
        CHECK(sites > 10);
    }
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool capacity_suite(void)
{
    capacity_totals totals = {0};
    litryn_u32 seed = 20261031u;
    for (unsigned round = 0; round < 4; ++round)
    {
        for (unsigned kind = 0; kind < 6; ++kind)
        {
            for (unsigned hyphens = 0; hyphens < 2; ++hyphens)
            {
                for (unsigned style = 0; style < 3; ++style) /* justify/fit, justify/score, start */
                {
                    for (unsigned measures = 0; measures < 3; ++measures)
                    {
                        seed = seed * 1664525u + 1013904223u;
                        CHECK(capacity_case(seed, kind, hyphens, style == 2, style != 1, measures,
                                            &totals));
                    }
                }
            }
        }
    }
    printf("capacity corpus: cases=%zu exhaustive=%zu warm=%zu retired=%zu skipped=%zu "
           "restarts=%zu certified=%zu withheld=%zu edges=%zu/%zu materializations=%zu/%zu\n",
           totals.cases, totals.exhaustive, totals.reused, totals.retired, totals.skipped,
           totals.restarts, totals.certified, totals.withheld, totals.uniform_edges,
           totals.uniform_reference, totals.unequal_materialized, totals.unequal_reference);
    /* The corpus really exercises each route and its restart. */
    CHECK(totals.retired && totals.skipped && totals.restarts && totals.certified &&
          totals.withheld && totals.exhaustive && totals.reused);
    CHECK(totals.uniform_edges < totals.uniform_reference);
    CHECK(totals.unequal_materialized * 2 < totals.unequal_reference);
    CHECK(capacity_false_certificate());
    CHECK(capacity_allocation_sweep());
    puts("PASS bounded search selects the reference lines over the seeded corpus");
    return true;
}
