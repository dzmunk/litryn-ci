#include "edit_fixture.h"

/* Selected line lifetimes, placement of a path's lines and reuse across region changes. */
/* The lines of a path, a plan's and this build's own, are placed as they stand in it, each from
 * where the one before ended, in the next region where it does not fit, with the totals up to it;
 * of the paragraph's space before only its first line keeps some at a region's top. There is no
 * evaluator here to compose one. */
static bool path_lines_placed(void)
{
    test_allocator_state memory = {0};
    const litryn_allocator allocator = test_allocator_make(&memory);
    const litryn_paragraph_region regions[2] = {{50, 25}, {50, 80}};
    const litryn_layout_unit kept[2] = {0, 6};
    const litryn_paragraph_flow flow = {.regions = regions,
                                        .region_count = 2,
                                        .vertical = region_height,
                                        .spacing_count = 2,
                                        .kept_before = kept};
    const litryn_paragraph_optimizer_request request = {.flow = &flow};
    litryn_optimizer_bands bands = {0}; /* None: each region stands by itself. */
    litryn_paragraph_optimizer_result out = {.allocator = allocator, .bands = &bands};
    setup s = {0};
    backend shaping = {0};
    CHECK(prepare(&s, "forty bytes stand before the second one.\n\nabc", 0, &shaping,
                  LITRYN_TYPESETTING_LTR));
    CHECK(litryn_typesetting_paragraph_at(&s.tv, 1).logical_start == 40);
    litryn_optimizer_builder b = {.request = &request,
                                  .result = &out,
                                  .text = s.tv,
                                  .over = SIZE_MAX,
                                  .free_measure = 50,
                                  .first_measure = 50,
                                  .body_measure = 50};
    CHECK(litryn_vector_init(&out.lines, allocator, sizeof(litryn_paragraph_optimizer_line),
                             _Alignof(litryn_paragraph_optimizer_line)) == LITRYN_OK);
    CHECK(litryn_vector_init(&out.paragraphs, allocator,
                             sizeof(litryn_paragraph_optimizer_paragraph),
                             _Alignof(litryn_paragraph_optimizer_paragraph)) == LITRYN_OK);
    CHECK(litryn_vector_init(&b.found, allocator, sizeof(litryn_optimizer_found),
                             _Alignof(litryn_optimizer_found)) == LITRYN_OK);
    CHECK(litryn_vector_init(&b.fresh, allocator, sizeof(litryn_optimizer_plan_line),
                             _Alignof(litryn_optimizer_plan_line)) == LITRYN_OK);
    /* The plan's paragraph stood elsewhere: its places are counted from where this one starts. */
    litryn_optimizer_plan_line lines[3] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        const size_t at = i == 1 ? 40 + i : i;
        lines[i].value.fast_selection = true;
        lines[i].value.line_demerits = 3 + i;
        lines[i].value.overflow = i;
        lines[i].value.fitness = i ? LITRYN_PARAGRAPH_TIGHT : LITRYN_PARAGRAPH_LOOSE;
        lines[i].value.selected = (litryn_line_plan_line){
            .logical_start = at, .visible_end = at + 1, .consumed_boundary = at + 1, .measure = 50};
        lines[i].value.flow =
            (litryn_paragraph_flow_line){.above = 7, .below = i ? 3 : 4, .ascent = 6, .leading = 9};
    }
    const litryn_optimizer_found runs[3] = {
        {.plan = 0, .count = 1, .start = 40, .fresh = SIZE_MAX, .kept = lines},
        {.plan = SIZE_MAX, .line = SIZE_MAX, .before = 1, .count = 1},
        {.plan = 0,
         .line = 2,
         .before = 2,
         .count = 1,
         .start = 40,
         .fresh = SIZE_MAX,
         .kept = &lines[2]}};
    CHECK(litryn_vector_append(&b.found, runs, 3) == LITRYN_OK &&
          litryn_vector_append(&b.fresh, &lines[1], 1) == LITRYN_OK);
    litryn_optimizer_state at = {.score = 5, .cursor = {.used = 10}};
    CHECK(litryn_optimizer_place_path(&b, 1, &at) == LITRYN_OK);
    CHECK(out.lines.length == 3 && out.line_count == 3 && at.lines == 3 && at.score == 17 &&
          at.overflow == 3 && at.fitness == LITRYN_PARAGRAPH_TIGHT && at.cursor.region == 1 &&
          at.cursor.used == 20);
    CHECK(b.report.counted.copied == 2 && !b.report.counted.made);
    static const litryn_paragraph_flow_line places[3] = {
        {.block_start = 10}, {.region = 1}, {.region = 1, .block_start = 10}};
    static const litryn_u64 demerits[3] = {8, 12, 17};
    static const litryn_u64 overflows[3] = {0, 1, 3};
    const litryn_paragraph_optimizer_line *set = out.lines.data;
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_paragraph_flow_line *l = &set[i].flow;
        CHECK(set[i].selected.logical_start == 40 + i &&
              set[i].selected.consumed_boundary == 41 + i && set[i].selected.paragraph == 1);
        CHECK(l->region == places[i].region && l->block_start == places[i].block_start &&
              l->above == 7 && l->below == (i ? 3 : 4) && l->ascent == 6 && l->leading == 9);
        CHECK(set[i].cumulative_demerits == demerits[i] &&
              set[i].cumulative_overflow == overflows[i] && set[i].fast_selection == (i == 1));
    }
    litryn_vector_destroy(&b.fresh);
    litryn_vector_destroy(&b.found);
    litryn_vector_destroy(&out.lines);
    litryn_vector_destroy(&out.paragraphs);
    CHECK(!memory.live_count && !memory.metadata_error);
    cleanup(&s);
    return true;
}

/* A line past an edit that breaks where the last plan's does, after one that breaks elsewhere, can
 * cost other demerits than there, its neighbour being looser or tighter. It is this build's own
 * then, at the heights the plan has for it, and the paragraph's lines stand and cost as those of a
 * build without the store. */
static bool kept_breaks_at_other_demerits(void)
{
    static const char *const words[] = {"harbour", "nets",           "at",    "quiet",
                                        "a",       "responsibility", "gulls", "interpretation",
                                        "boats",   "early"};

    enum
    {
        WORDS = 200,
        LETTERS = 24,
        REGIONS = 8,
        ROOM = 16 * WORDS
    };

    char text[ROOM];
    size_t n = 0;
    litryn_u32 seed = 1;
    for (size_t i = 0; i < WORDS; ++i)
    {
        seed = seed * UINT32_C(1103515245) + 12345;
        n += (size_t)snprintf(text + n, ROOM - n, "%s%s", i ? " " : "", words[(seed >> 16) % 10]);
    }
    litryn_paragraph_region regions[REGIONS];
    for (size_t i = 0; i < REGIONS; ++i)
    {
        regions[i] = (litryn_paragraph_region){200, 300};
    }
    const litryn_u64 metrics = 1;
    const litryn_paragraph_flow flow = {.regions = regions,
                                        .region_count = REGIONS,
                                        .vertical = region_height,
                                        .paragraph_identity = &metrics,
                                        .identity_count = 1,
                                        .identity_words = 1};
    const unsigned char identity[] = {7};
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    litryn_paragraph_optimizer_line *was = NULL;
    size_t was_count = 0;
    size_t met = 0;
    for (size_t e = 0; e <= LETTERS; ++e)
    {
        const size_t at = e * n / (LETTERS + 1);
        if (e)
        {
            memmove(text + at + 1, text + at, n + 1 - at);
            text[at] = 'x';
            ++n;
        }
        setup s = {0};
        backend b = {0};
        language l = {0};
        spacing p = {.stretch = 5, .shrink = 3};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO) && hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 200);
        q.flow = &flow;
        q.scoring.adjacent_fitness_demerits = 10000;
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result && litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK);
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
        litryn_paragraph_optimizer_line *now = malloc(v.line_count * sizeof(*now));
        CHECK(now);
        for (size_t i = 0, j = 0; i < v.line_count; ++i)
        {
            now[i] = litryn_paragraph_optimizer_line_at(v.result, i);
            const litryn_paragraph_flow_line *x = &now[i].flow;
            const litryn_paragraph_flow_line set =
                litryn_paragraph_optimizer_line_at(expected.result, i).flow;
            CHECK(x->region == set.region && x->block_start == set.block_start &&
                  x->above == set.above && x->below == set.below && x->region < REGIONS);
            const size_t start = now[i].selected.logical_start;
            while (j < was_count && was[j].selected.logical_start + 1 < start)
            {
                ++j;
            }
            met += start > at && j < was_count && was[j].selected.logical_start + 1 == start &&
                   was[j].selected.consumed_boundary + 1 == now[i].selected.consumed_boundary &&
                   was[j].line_demerits != now[i].line_demerits;
        }
        free(was);
        was = now;
        was_count = v.line_count;
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    free(was);
    litryn_paragraph_reuse_destroy(reuse);
    CHECK(met != 0);
    puts("PASS a line that keeps its breaks at other demerits stands and costs as set anew");
    return true;
}

/* Per-paragraph metric environment can change independently of source text. */
typedef struct region_reuse_metrics
{
    litryn_u64 words[3];
    bool fail;
} region_reuse_metrics;

static litryn_result region_reuse_height(void *user, const litryn_line_compose_view *v, size_t line,
                                         litryn_paragraph_vertical *out)
{
    const region_reuse_metrics *metrics = user;
    if (metrics->fail)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    if (line >= v->line_count || litryn_line_compose_line_at(v, line).paragraph >= 3)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    *out = (litryn_paragraph_vertical){
        .above = (litryn_layout_unit)metrics->words[litryn_line_compose_line_at(v, line).paragraph],
        .below = 8};
    return LITRYN_OK;
}

/* Replacing the middle paragraph changes the last one's byte and opportunity
 * bases. Read both retained sides after their store is gone, including a walk
 * from the last line back to the first. */
static bool selected_range(const char *before, const char *after, size_t prior, size_t now,
                           bool overflow)
{
    backend b = {0};
    language l = {0};
    spacing p = {0};
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
    const unsigned char identity[] = {1};
    setup a = {0};
    setup z = {0};
    CHECK(create(&a.f, before, 0) && resolve(&a.f, &a.typography));
    CHECK(finish_shaping(&a, &b, LITRYN_TYPESETTING_AUTO, (litryn_edit_source){.stamp = 1}, NULL));
    CHECK(hyphenate(&a, &l));
    litryn_paragraph_optimizer_request q = request(&a, &b, &p, 55);
    q.reuse = store;
    q.reuse_identity = identity;
    q.reuse_identity_length = sizeof(identity);
    q.shaped = &a.shaped;
    litryn_paragraph_optimizer_report seed;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q, NULL,
                                                       &seed) == LITRYN_OK &&
          seed.result);
    litryn_paragraph_optimizer_destroy(seed.result);
    CHECK(create(&z.f, after, 0) && resolve(&z.f, &z.typography));
    const litryn_edit_range changed = {1, 1 + prior, now};
    const litryn_edit_source edit = {
        .stamp = 2, .from = 1, .ranges = &changed, .count = 1, .change = fixture_change};
    CHECK(finish_shaping(&z, &b, LITRYN_TYPESETTING_AUTO, edit, a.shaped.result));
    a.shaped.result = NULL;
    CHECK(z.shaped.work.kept_paragraphs == 2 && hyphenate(&z, &l));
    q = request(&z, &b, &p, 55);
    litryn_paragraph_optimizer_report cold;
    litryn_paragraph_optimizer_view expected;
    CHECK(optimize(&q, &cold, &expected));
    q.reuse = store;
    q.reuse_identity = identity;
    q.reuse_identity_length = sizeof(identity);
    q.shaped = &z.shaped;
    q.local_edit = true;
    q.reuse_verify = true;
    litryn_paragraph_optimizer_report warm;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q, NULL,
                                                       &warm) == LITRYN_OK &&
          warm.result);
    CHECK(warm.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN);
    litryn_paragraph_reuse_destroy(store);
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_get(warm.result, &v) == LITRYN_OK &&
          v.line_count == expected.line_count);
    CHECK(v.paragraph_count == now + 2 && v.paragraph_count == expected.paragraph_count);
    CHECK(warm.result->held_paragraphs.held == 2 && warm.result->paragraphs.length == now);
    CHECK(totals_match(&v) && v.totals->overflow == expected.totals->overflow);
    if (overflow)
        CHECK(v.totals->overflow && v.totals->beyond_tolerance >= 2);
    size_t fresh = 0;
    litryn_paragraph_line_reader positions = {.result = v.result};
    for (size_t i = 0; i < v.paragraph_count; ++i)
    {
        const litryn_paragraph_optimizer_paragraph got =
            litryn_paragraph_optimizer_paragraph_at(v.result, i);
        const litryn_paragraph_optimizer_paragraph ref =
            litryn_paragraph_optimizer_paragraph_at(expected.result, i);
        const litryn_paragraph_selection *at = litryn_paragraph_selection_read(&positions, i);
        CHECK(!!got.plan == (i == 0 || i == now + 1) && at->plan == got.plan &&
              at->first_line == got.first_line && at->input_paragraph == got.input_paragraph &&
              at->line_count == got.line_count && at->identity == got.identity &&
              at->floor_cause == got.floor_cause && at->floor_reason == got.floor_reason &&
              at->start_region_floor == got.start_region_floor);
        CHECK(got.input_paragraph == i && got.first_line == ref.first_line &&
              got.line_count == ref.line_count && got.overflow == ref.overflow &&
              got.beyond_tolerance == ref.beyond_tolerance &&
              got.floor_reason == ref.floor_reason && got.floor_cause == ref.floor_cause);
        if (!got.plan)
            fresh += got.line_count;
    }
    CHECK(warm.result->lines.length == fresh);
    CHECK(warm.held_selection_lines == v.line_count - warm.result->lines.length);
    CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
    litryn_paragraph_line_reader reader = {.result = v.result};
    for (size_t k = 0; k < v.line_count; ++k)
    {
        const size_t i = (k + v.line_count - 1) % v.line_count;
        const litryn_paragraph_line_position pos = litryn_paragraph_position_read(&reader, i);
        const litryn_paragraph_optimizer_line was =
            litryn_paragraph_optimizer_line_at(expected.result, i);
        const litryn_paragraph_optimizer_line got = litryn_paragraph_optimizer_line_at(v.result, i);
        CHECK(pos.logical_start == was.selected.logical_start &&
              pos.consumed_boundary == was.selected.consumed_boundary &&
              got.selected.source == was.selected.source &&
              got.selected.paragraph == was.selected.paragraph &&
              got.selected.visible_end == was.selected.visible_end);
    }
    litryn_paragraph_optimizer_destroy(warm.result);
    litryn_paragraph_optimizer_destroy(cold.result);
    cleanup(&z);
    cleanup(&a);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool held_selections(void)
{
    CHECK(selected_range("aa bb cc\n\nx\n\ndd ee ff", "aa bb cc\n\nx y z a b c\n\ndd ee ff", 1, 1,
                         false));
    const char *one = "aaaaaaaaaaaa\n\nx\n\nbbbbbbbbbbbb";
    const char *two = "aaaaaaaaaaaa\n\nx y z\n\nu v w\n\nbbbbbbbbbbbb";
    CHECK(selected_range(one, two, 1, 2, true));
    CHECK(selected_range(two, one, 2, 1, true));
    puts("PASS held selections read current breaks and positions beyond the store's lifetime");
    return true;
}

static bool region_reuse(void)
{
    setup s = {0};
    backend b = {0};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &reuse) == LITRYN_OK);
    litryn_paragraph_region regions[] = {{75, 25}, {100, 25}, {50, 25}};
    litryn_paragraph_block_space spaces[3] = {{0}};
    region_reuse_metrics metrics = {.words = {12, 12, 12}};
    litryn_paragraph_flow flow = {.regions = regions,
                                  .region_count = 3,
                                  .spacing = spaces,
                                  .spacing_count = 3,
                                  .vertical = region_reuse_height,
                                  .vertical_user = &metrics,
                                  .paragraph_identity = metrics.words,
                                  .identity_count = 3,
                                  .identity_words = 1};
    const unsigned char identity[] = {1};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
    q.flow = &flow;
    q.reuse_identity = identity;
    q.reuse_identity_length = sizeof(identity);
    for (unsigned scenario = 0; scenario < 11; ++scenario)
    {
        if (scenario == 1)
            spaces[0].after = 1;
        if (scenario == 2)
            metrics.words[0] = 13;
        if (scenario == 3)
            regions[0].measure = 70;
        if (scenario == 4)
            regions[0].extent = 26;
        if (scenario == 5)
            regions[0].measure = 110; /* The widest now, which a paragraph set free never reads. */
        if (scenario == 6)
            flow.region_count = 0;
        if (scenario == 7)
            q.max_inline_advance = 60;
        if (scenario >= 8)
            q.line_oriented = scenario != 9;
        q.reuse = NULL;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&q, &cold, &expected) && expected.line_count == 3);
        q.reuse = reuse;
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report r;
            CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q,
                                                               NULL, &r) == LITRYN_OK &&
                  r.result);
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                  value_fingerprint(&v) == value_fingerprint(&expected));
            for (size_t i = 0; i < v.line_count; ++i)
                CHECK(litryn_paragraph_optimizer_line_at(v.result, i).flow.region ==
                          litryn_paragraph_optimizer_line_at(expected.result, i).flow.region &&
                      litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start ==
                          litryn_paragraph_optimizer_line_at(expected.result, i).flow.block_start &&
                      litryn_paragraph_optimizer_line_at(v.result, i).flow.above ==
                          litryn_paragraph_optimizer_line_at(expected.result, i).flow.above &&
                      litryn_paragraph_optimizer_line_at(v.result, i).flow.below ==
                          litryn_paragraph_optimizer_line_at(expected.result, i).flow.below &&
                      litryn_paragraph_optimizer_line_at(v.result, i).selected.measure ==
                          litryn_paragraph_optimizer_line_at(expected.result, i).selected.measure);
            if (warm)
                CHECK(r.reuse_hits == 3 && !r.work.edges);
            else if (scenario && scenario < 6)
                CHECK(r.reuse_hits == 1 &&
                      litryn_paragraph_optimizer_paragraph_at(v.result, 2).mode ==
                          LITRYN_PARAGRAPH_REUSED_PLAN);
            else
                CHECK(!r.reuse_hits);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        litryn_paragraph_optimizer_destroy(cold.result);
    }
    /* A failed height callback must leave the store intact. A changed metric needs a new
     * measurement during layout. For the kept metric, verification asks again at replay. */
    litryn_paragraph_optimizer_report marker;
    memset(&marker, 0x5a, sizeof(marker));
    litryn_paragraph_optimizer_report r = marker;
    const size_t retained = memory.live_count;
    metrics.fail = true;
    for (unsigned verify = 0; verify < 2; ++verify)
    {
        litryn_paragraph_optimizer_request failing = q;
        failing.reuse_verify = verify != 0;
        const litryn_u64 previous = metrics.words[0];
        if (!verify)
            ++metrics.words[0];
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  test_allocator_make(&memory), &failing, NULL, &r) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !memcmp(&r, &marker, sizeof(r)) && memory.live_count == retained &&
              !memory.metadata_error);
        metrics.words[0] = previous;
    }
    metrics.fail = false;
    const size_t before = memory.attempts;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q, NULL,
                                                       &r) == LITRYN_OK &&
          r.reuse_hits == 3);
    const size_t attempts = memory.attempts - before;
    litryn_paragraph_optimizer_destroy(r.result);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        r = marker;
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q, NULL,
                                                           &r) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !memcmp(&r, &marker, sizeof(r)) && memory.live_count == retained &&
              !memory.metadata_error);
    }
    memory.fail_on_attempt = 0;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q, NULL,
                                                       &r) == LITRYN_OK &&
          r.reuse_hits == 3);
    litryn_paragraph_optimizer_destroy(r.result);
    litryn_paragraph_reuse_destroy(reuse);
    CHECK(!memory.live_count && !memory.metadata_error);
    cleanup(&s);
    puts("PASS exact flow-plan reuse, outgoing cursor, convergence, overset and failure atomicity");
    return true;
}
