#include "edit_fixture.h"

/* Selected line lifetimes, placement of kept lines and reuse across region changes. */
/* Kept lines are placed up to one of another measure, which only an edge can place. The ones after
 * it go on from what the last left, in the room made for all of them. */
static bool kept_lines_placed(void)
{
    test_allocator_state memory = {0};
    const litryn_allocator allocator = test_allocator_make(&memory);
    const litryn_paragraph_region region = {50, 80};
    const litryn_paragraph_flow flow = {
        .regions = &region, .region_count = 1, .vertical = region_height};
    const litryn_paragraph_optimizer_request request = {.flow = &flow};
    litryn_paragraph_optimizer_result out = {.allocator = allocator};
    setup s = {0};
    backend shaping = {0};
    CHECK(prepare(&s, "forty bytes stand before the second one.\n\nab", 0, &shaping,
                  LITRYN_TYPESETTING_LTR));
    CHECK(litryn_typesetting_paragraph_at(&s.tv, 1).logical_start == 40);
    litryn_optimizer_builder b = {.request = &request,
                                  .result = &out,
                                  .text = s.tv,
                                  .free_measure = 50,
                                  .first_measure = 50,
                                  .body_measure = 50};
    CHECK(litryn_vector_init(&out.lines, allocator, sizeof(litryn_paragraph_optimizer_line),
                             _Alignof(litryn_paragraph_optimizer_line)) == LITRYN_OK);
    CHECK(litryn_vector_init(&out.paragraphs, allocator,
                             sizeof(litryn_paragraph_optimizer_paragraph),
                             _Alignof(litryn_paragraph_optimizer_paragraph)) == LITRYN_OK);
    litryn_optimizer_plan_line lines[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        lines[i].value.fast_selection = true;
        lines[i].value.line_demerits = 3 + i;
        lines[i].value.overflow = i;
        lines[i].value.fitness = i ? LITRYN_PARAGRAPH_TIGHT : LITRYN_PARAGRAPH_LOOSE;
        lines[i].value.selected = (litryn_line_plan_line){.logical_start = i,
                                                          .visible_end = i + 1,
                                                          .consumed_boundary = i + 1,
                                                          .measure = i ? 30 : 50};
        lines[i].value.flow = (litryn_paragraph_flow_line){.above = 7, .below = 3, .ascent = 7};
    }
    litryn_optimizer_state at = {.score = 5, .cursor = {.used = 10}};
    size_t done = 2;
    CHECK(litryn_optimizer_output_kept(&b, 1, lines, 2, 40, true, &at, &done) == LITRYN_OK);
    CHECK(done == 1 && out.lines.length == 1 && out.line_count == 1 && at.lines == 1 &&
          at.score == 8 && at.cursor.used == 20 && !at.cursor.region);
    const size_t attempts = memory.attempts;
    lines[1].value.selected.measure = 50;
    CHECK(litryn_optimizer_output_kept(&b, 1, &lines[1], 1, 40, true, &at, &done) == LITRYN_OK);
    CHECK(done == 1 && out.lines.length == 2 && out.line_count == 2 && at.lines == 2 &&
          at.score == 12 && at.overflow == 1 && at.fitness == LITRYN_PARAGRAPH_TIGHT &&
          at.cursor.used == 30 && !at.cursor.region && memory.attempts == attempts);
    const litryn_paragraph_optimizer_line *set = out.lines.data;
    CHECK(set[0].selected.logical_start == 40 && set[1].selected.consumed_boundary == 42);
    CHECK(set[0].flow.block_start == 10 && set[1].flow.block_start == 20);
    CHECK(set[0].cumulative_demerits == 8 && set[1].cumulative_demerits == 12 &&
          !set[0].cumulative_overflow && set[1].cumulative_overflow == 1);
    CHECK(!set[0].fast_selection && !set[1].fast_selection);
    litryn_vector_destroy(&out.lines);
    litryn_vector_destroy(&out.paragraphs);
    CHECK(!memory.live_count && !memory.metadata_error);
    cleanup(&s);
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
