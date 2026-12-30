#ifndef LITRYN_PARAGRAPH_PLAN_REUSE_CHECKS_H
#define LITRYN_PARAGRAPH_PLAN_REUSE_CHECKS_H
#ifdef LITRYN_TEXT_OPTIMIZER
#include "edit_fixture.h"
#include "paragraph_reuse_internal.h"

/* Several plans can lend one paragraph their lines, and one plan several paragraphs, in order and
 * each line once. A retry returns all the claims of its paragraph and none of those before it. */
static bool staged_origin_claims(void)
{
    test_allocator_state state = {0};
    litryn_vector claims;
    CHECK(litryn_vector_init(&claims, test_allocator_make(&state), sizeof(litryn_plan_claim),
                             _Alignof(litryn_plan_claim)) == LITRYN_OK);

    enum
    {
        A,
        B,
        C
    };

    /* Lines [first, end) of a plan claimed for a paragraph, or that no more than returned. */
    static const struct
    {
        size_t plan, paragraph, first, end;
        bool taken;
    } steps[] = {{A, 0, 0, 5, true},
                 {A, 0, 7, 9, true}, /* More of its lines for the same paragraph. */
                 {A, 0, 8, 10, false},
                 {A, 1, 4, 6, false},
                 {A, 1, 9, 12, true}, /* The rest of a paragraph that was split. */
                 {B, 3, 2, 4, true},
                 {C, 2, 0, 1, false}, /* A later paragraph has claimed. */
                 {C, SIZE_MAX, 0, 1, false},
                 {C, 3, 0, 1, true}};

    size_t held[3] = {0};
    state.fail_on_attempt = state.attempts + 1;
    bool taken = true;
    CHECK(litryn_plan_claim_take(&claims, &held[A], 0, 0, 5, &taken) == LITRYN_ERROR_OUT_OF_MEMORY);
    state.fail_on_attempt = 0;
    CHECK(!taken && !held[A] && !claims.length);
    for (size_t round = 0; round < 2; ++round)
    {
        for (size_t i = 0; i < sizeof(steps) / sizeof(*steps); ++i)
        {
            CHECK(litryn_plan_claim_take(&claims, &held[steps[i].plan], steps[i].paragraph,
                                         steps[i].first, steps[i].end, &taken) == LITRYN_OK);
            CHECK(taken == steps[i].taken);
        }
        CHECK(held[A] == 12 && held[B] == 4 && held[C] == 1);
        litryn_plan_claims_rewind(&claims, 4);
        CHECK(held[A] == 12 && held[B] == 4 && held[C] == 1);
        litryn_plan_claims_rewind(&claims, 3);
        CHECK(held[A] == 12 && !held[B] && !held[C]);
        litryn_plan_claims_rewind(&claims, 1);
        CHECK(held[A] == 9);
        litryn_plan_claims_rewind(&claims, 0);
        CHECK(!held[A] && !claims.length);
    }
    litryn_vector_destroy(&claims);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

/* Rewinding from a fresh record, the middle of a held run, and its first record must leave
 * exactly the same places among the fresh records as a flat build. */
static bool staged_plan_ranges(void)
{
    test_allocator_state a = {0};
    litryn_plan_ranges r;
    CHECK(litryn_plan_ranges_init(&r, test_allocator_make(&a)) == LITRYN_OK);
    a.fail_on_attempt = a.attempts + 1;
    CHECK(litryn_plan_ranges_take(&r, 1, 3) == LITRYN_ERROR_OUT_OF_MEMORY);
    a.fail_on_attempt = 0;
    CHECK(!r.held && !r.runs.length);
    CHECK(litryn_plan_ranges_take(&r, 1, 1) == LITRYN_OK);
    /* A run that goes on is one run. */
    CHECK(litryn_plan_ranges_take(&r, 2, 2) == LITRYN_OK && r.runs.length == 1 && r.held == 3);
    CHECK(litryn_plan_ranges_take(&r, 3, 2) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_plan_ranges_take(&r, 6, 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_plan_ranges_take(&r, SIZE_MAX, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_plan_ranges_take(&r, 6, 3) == LITRYN_OK && r.runs.length == 2 && r.held == 6);
    const bool was_held[] = {false, true, true, true, false, false, true, true, true, false};
    for (size_t end = 10; end; --end)
    {
        litryn_plan_ranges_rewind(&r, end);
        size_t made = 0;
        for (size_t i = 0; i <= 10; ++i)
        {
            size_t slot = SIZE_MAX;
            const bool held = litryn_plan_ranges_held(&r, i, &slot);
            CHECK(held == (i < end && was_held[i]));
            CHECK(slot == (held ? SIZE_MAX : made));
            made += !held;
        }
        CHECK(r.held == 11 - made);
    }
    litryn_plan_ranges_destroy(&r);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

/* Paragraphs as the starts read them: the plans say only what each adds to its start. */
#define STARTS_PARAGRAPHS ((size_t)90)

static void starts_record_keep(void *user, const void *record)
{
    (void)user;
    (void)record;
}

/* One start each and the end of the last, a region holding heights up to 100: every paragraph
 * goes on from the one before it, but a break starts one in the next region, the first too, where
 * the note lines are numbered on. */
static void starts_of(reuse_plan *const *plans, const bool *breaks, size_t count,
                      litryn_optimizer_cursor *at)
{
    litryn_optimizer_cursor c = {0};
    for (size_t i = 0; i < count; ++i)
    {
        c = breaks[i]
                ? (litryn_optimizer_cursor){.region = c.region + 1, .pending = c.due, .due = c.due}
                : c;
        at[i] = c;
        c = litryn_optimizer_cursor_after(&c, &plans[i]->step);
    }
    at[count] = c;
}

/* Every seventh paragraph moved, with its cause up to three later. This includes
 * moves with no change of cursor, even at the start of the text. */
static litryn_paragraph_move starts_move(size_t i, size_t count)
{
    if (i >= count || i % 7)
    {
        return (litryn_paragraph_move){0};
    }
    const size_t after = count - i - 1;
    return (litryn_paragraph_move){.reason = 1u + (unsigned)(i % 4),
                                   .distance = after < 3 ? after : 3};
}

static bool starts_explained(const litryn_driver_sequence *starts, litryn_paragraph_move seen,
                             size_t i, size_t count)
{
    const litryn_paragraph_move expected = starts_move(i, count);
    const litryn_paragraph_move direct = litryn_paragraph_move_at(starts, i);
    CHECK(seen.distance == expected.distance && seen.reason == expected.reason);
    CHECK(direct.distance == seen.distance && direct.reason == seen.reason);
    return true;
}

static bool starts_noted(litryn_paragraph_start_runs *runs, reuse_plan *const *plans,
                         const litryn_optimizer_cursor *at, size_t first, size_t end, size_t count)
{
    for (size_t i = first; i < end; ++i)
    {
        const litryn_optimizer_cursor past = litryn_optimizer_cursor_after(&at[i], &plans[i]->step);
        CHECK(litryn_paragraph_start_note(runs, i, &at[i], &past, starts_move(i, count)) ==
              LITRYN_OK);
    }
    return true;
}

static litryn_result starts_plans(litryn_allocator allocator, reuse_plan *const *plans,
                                  size_t count, litryn_driver_sequence **out)
{
    static const litryn_driver_records records = {.hold = starts_record_keep,
                                                  .drop = starts_record_keep};
    litryn_driver_build b;
    litryn_result s = litryn_driver_build_init_records(&b, allocator, 0, NULL, &records, NULL);
    const size_t none[LITRYN_DRIVER_SPACES] = {0};
    for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
    {
        s = litryn_driver_build_chunk(&b, 0, none, NULL);
        s = s == LITRYN_OK ? litryn_driver_build_record(&b, plans[i]) : s;
    }
    s = s == LITRYN_OK ? litryn_driver_build_commit(&b, out) : s;
    litryn_driver_build_destroy(&b);
    return s;
}

/* A sequence of runs found whole, where one ends with the paragraphs. */
typedef struct starts_runs
{
    const litryn_paragraph_start *runs;
    size_t count, paragraphs;
    const litryn_optimizer_cursor *at;
} starts_runs;

static size_t starts_first(const starts_runs *r, size_t k)
{
    return k < r->count ? r->runs[k].paragraph : r->paragraphs;
}

/* Whether run k of one and run m of the other start with the same paragraph at the same place, or
 * both texts end there. */
static bool starts_common(const starts_runs *was, size_t k, const starts_runs *now, size_t m)
{
    const size_t first = starts_first(was, k);
    return first == starts_first(now, m) &&
           (first == now->paragraphs ||
            litryn_optimizer_same_place(&was->at[first], &now->at[first]));
}

/* The note lines that run k's paragraphs add. */
static size_t starts_lines(const starts_runs *r, size_t k)
{
    return r->at[starts_first(r, k + 1)].due - r->at[starts_first(r, k)].due;
}

/* The parts in which the runs are others, each found again by naming its paragraphs; two that would
 * stand side by side are one. */
static bool starts_parts(const starts_runs *was, const starts_runs *now, reuse_plan *const *plans,
                         litryn_paragraph_start_runs *found, litryn_vector *parts)
{
    size_t k = 0;
    size_t m = 0;
    while (k < was->count || m < now->count)
    {
        const bool last = k + 1 >= was->count && m + 1 >= now->count;
        if (k < was->count && m < now->count && starts_common(was, k + 1, now, m + 1) &&
            starts_lines(was, k) == starts_lines(now, m) &&
            (!last ||
             litryn_optimizer_same_place(&was->at[was->paragraphs], &now->at[now->paragraphs])))
        {
            ++k;
            ++m;
            continue;
        }
        litryn_paragraph_start_splice *part =
            parts->length ? (litryn_paragraph_start_splice *)parts->data + parts->length - 1 : NULL;
        if (!part || part->end < k)
        {
            /* The first paragraph's follows the text's own start. */
            const litryn_paragraph_start_splice next = {.first = starts_first(was, k) ? k : 0,
                                                        .from = found->runs.length};
            CHECK(litryn_vector_append(parts, &next, 1) == LITRYN_OK);
            part = (litryn_paragraph_start_splice *)parts->data + parts->length - 1;
            found->end.region = SIZE_MAX; /* The first goes on with no earlier part's. */
        }
        const size_t from = starts_first(now, m);
        do
        {
            const size_t next = k < was->count ? starts_first(was, k + 1) : SIZE_MAX;
            const size_t next_now = m < now->count ? starts_first(now, m + 1) : SIZE_MAX;
            k += next <= next_now;
            m += next_now <= next;
        } while (!starts_common(was, k, now, m));
        part->end = k;
        part->past = starts_first(now, m);
        part->due = now->at[part->past].due;
        CHECK(starts_noted(found, plans, now->at, from, part->past, now->paragraphs));
        part->count = found->runs.length - part->from;
    }
    return true;
}

/* Another height from one paragraph on; a note of another number of lines, which moves nothing; or
 * a break taken out or put in, which a paragraph after it that goes on past its region makes good,
 * so that those after that one start where they did. */
static void starts_change(reuse_plan *const *plans, bool *breaks, size_t count, litryn_u32 random)
{
    const size_t at = (random >> 9) % count;
    if (random % 4 == 1)
    {
        plans[at]->step.pending = plans[at]->step.due = plans[at]->step.due ? 0 : 2;
        return;
    }
    if (random % 4 == 0)
    {
        plans[at]->step.used += 3;
        plans[at]->step.region += (random >> 20) % 2;
        return;
    }
    size_t past = at;
    while (past < count && plans[past]->step.region < (breaks[at] ? 1u : 2u))
    {
        ++past;
    }
    if (past < count)
    {
        plans[past]->step.region += breaks[at] ? 1 : SIZE_MAX;
        breaks[at] = !breaks[at];
    }
}

/* A generation's starts, built whole and spliced after changes to some paragraphs, in every part
 * where they are others, read in any order as they were placed; the splice refuses to stand for
 * other starts, and every allocation failure leaves the generation before it as it was. */
static bool paragraph_starts(void)
{
    test_allocator_state a = {0};
    litryn_allocator allocator = test_allocator_make(&a);
    litryn_u32 random = 7;
    size_t several = 0; /* Splices of more than one part, and of none. */
    size_t none = 0;
    for (size_t round = 0; round < 200; ++round)
    {
        reuse_plan *plans[STARTS_PARAGRAPHS] = {NULL};
        bool breaks[STARTS_PARAGRAPHS] = {false};
        litryn_optimizer_cursor at[STARTS_PARAGRAPHS + 1];
        const size_t count = 1 + (random = random * 1664525u + 1013904223u) % STARTS_PARAGRAPHS;
        for (size_t i = 0; i < count; ++i)
        {
            random = random * 1664525u + 1013904223u;
            const bool on = (random >> 8) % 6 == 0;
            const size_t notes = (random >> 11) % 4 == 0;
            void *plan = NULL;
            CHECK(litryn_allocate(allocator, sizeof(reuse_plan), _Alignof(reuse_plan), &plan) ==
                  LITRYN_OK);
            plans[i] = plan;
            memset(plans[i], 0, sizeof(reuse_plan));
            plans[i]->step = (litryn_optimizer_cursor){.region = on ? 1 + (random >> 13) % 2 : 0,
                                                       .used = (random >> 16) % 30,
                                                       .area = notes ? (random >> 20) % 5 : 0,
                                                       .pending = notes,
                                                       .due = notes};
            breaks[i] = (random >> 24) % 11 == 0;
        }
        starts_of(plans, breaks, count, at);
        litryn_paragraph_start_runs runs;
        litryn_driver_sequence *starts = NULL;
        litryn_driver_sequence *held = NULL;
        CHECK(litryn_paragraph_start_runs_init(&runs, allocator) == LITRYN_OK);
        CHECK(starts_noted(&runs, plans, at, 0, count, count));
        CHECK(litryn_paragraph_starts_build(allocator, &runs, count, &starts) == LITRYN_OK);
        CHECK(starts_plans(allocator, plans, count, &held) == LITRYN_OK);
        litryn_paragraph_start_reader reader = {0};
        for (size_t k = 0; k < 3 * count; ++k)
        {
            random = random * 1664525u + 1013904223u;
            const size_t i = k <= count ? k : (random >> 8) % (count + 1);
            CHECK(litryn_optimizer_same_cursor(
                litryn_paragraph_start_read(&reader, starts, held, i), &at[i]));
            CHECK(starts_explained(starts, reader.move, i, count));
        }
        litryn_optimizer_cursor stood[STARTS_PARAGRAPHS + 1];
        memcpy(stood, at, sizeof(stood));
        for (size_t n = 1 + (random >> 5) % 3; n; --n)
        {
            random = random * 1664525u + 1013904223u;
            starts_change(plans, breaks, count, random);
        }
        starts_of(plans, breaks, count, at);
        litryn_paragraph_start_runs whole;
        litryn_paragraph_start_runs found;
        litryn_vector parts;
        litryn_driver_sequence *cold = NULL;
        litryn_driver_sequence *spliced = NULL;
        CHECK(litryn_paragraph_start_runs_init(&whole, allocator) == LITRYN_OK &&
              litryn_paragraph_start_runs_init(&found, allocator) == LITRYN_OK &&
              litryn_vector_init(&parts, allocator, sizeof(litryn_paragraph_start_splice),
                                 _Alignof(litryn_paragraph_start_splice)) == LITRYN_OK);
        CHECK(starts_noted(&whole, plans, at, 0, count, count));
        CHECK(litryn_paragraph_starts_build(allocator, &whole, count, &cold) == LITRYN_OK);
        const starts_runs was = {runs.runs.data, runs.runs.length, count, stood};
        const starts_runs now = {whole.runs.data, whole.runs.length, count, at};
        CHECK(starts_parts(&was, &now, plans, &found, &parts));
        litryn_paragraph_start_splice *splices = parts.data;
        several += parts.length > 1;
        none += !parts.length;
        const size_t before = a.live_count;
        for (size_t fail = 1; !spliced; ++fail)
        {
            a.fail_on_attempt = a.attempts + fail;
            const litryn_result s = litryn_paragraph_starts_splice(
                allocator, starts, splices, parts.length, &found, cold, &spliced);
            CHECK(s == LITRYN_OK
                      ? spliced != NULL
                      : s == LITRYN_ERROR_OUT_OF_MEMORY && !spliced && a.live_count == before);
        }
        a.fail_on_attempt = 0;
        CHECK((spliced == starts) == !parts.length);
        for (size_t i = count + 1; i-- > 0;)
        {
            CHECK(litryn_optimizer_same_cursor(
                litryn_paragraph_start_read(&reader, spliced, held, i), &at[i]));
            CHECK(starts_explained(spliced, reader.move, i, count));
        }
        litryn_driver_sequence *wrong = NULL;
        if (parts.length > 1)
        {
            /* Parts with no run left between them are one. */
            const size_t end = splices[0].end;
            splices[0].end = splices[1].first;
            CHECK(litryn_paragraph_starts_splice(allocator, starts, splices, parts.length, &found,
                                                 NULL, &wrong) == LITRYN_ERROR_INVALID_ARGUMENT);
            splices[0].end = end;
        }
        if (parts.length)
        {
            /* Starts found where the generation built whole has others. */
            ((litryn_paragraph_start *)found.runs.data)[found.runs.length - 1].at.used += 1;
            CHECK(litryn_paragraph_starts_splice(allocator, starts, splices, parts.length, &found,
                                                 cold, &wrong) != LITRYN_OK &&
                  !wrong);
            ((litryn_paragraph_start *)found.runs.data)[found.runs.length - 1].at.used -= 1;
            if (splices[0].end < litryn_driver_sequence_count(starts))
            {
                /* So many note lines up to where the text stands again that it has others. */
                splices[0].due += 1;
                CHECK(litryn_paragraph_starts_splice(allocator, starts, splices, parts.length,
                                                     &found, cold, &wrong) != LITRYN_OK &&
                      !wrong);
                splices[0].due -= 1;
            }
            splices[0].first = splices[0].end;
            CHECK(litryn_paragraph_starts_splice(allocator, starts, splices, 1, &found, NULL,
                                                 &wrong) == LITRYN_ERROR_INVALID_ARGUMENT);
        }
        litryn_driver_sequence_drop(spliced);
        litryn_driver_sequence_drop(cold);
        litryn_driver_sequence_drop(held);
        litryn_driver_sequence_drop(starts);
        for (size_t i = 0; i < count; ++i)
        {
            litryn_deallocate(allocator, plans[i], sizeof(reuse_plan), _Alignof(reuse_plan));
        }
        litryn_vector_destroy(&parts);
        litryn_vector_destroy(&found.runs);
        litryn_vector_destroy(&whole.runs);
        litryn_vector_destroy(&runs.runs);
    }
    CHECK(several && none);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

#ifdef LITRYN_TEXT_LIANG
static litryn_result reuse_display_failure(void *user, const litryn_typesetting_shape_request *q,
                                           litryn_typesetting_emit_fn emit, void *sink,
                                           bool *accepted)
{
    if (q->domain == LITRYN_TYPESETTING_DISPLAY)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    return litryn_typesetting_harfbuzz_shape(user, q, emit, sink, accepted);
}

#endif

static bool plan_reuse_pipeline(void)
{
    fixture f;
    CHECK(create(
        &f,
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography begins with words and spaces. A paragraph can choose its lines together.\n\n"
        "A different paragraph includes hyphenation and punctuation, too.",
        0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = policy.protrusion = true;
    litryn_composition_settle(&policy);
    policy.glyph_scaling[LITRYN_RANGE_MAX] = 1010000;
    policy.glyph_scaling[LITRYN_RANGE_MIN] = 990000;
    policy.letter_spacing[LITRYN_RANGE_MAX] = 80;
    policy.letter_spacing[LITRYN_RANGE_MIN] = -40;
#ifdef LITRYN_TEXT_LIANG
    policy.hyphenation = true;
#endif
    q.composition = &policy;
    q.measure = LITRYN_LAYOUT_ONE_INCH * 2;
    litryn_paragraph_reuse *reuse = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &reuse) == LITRYN_OK);
    q.reuse = reuse;
    litryn_text_layout_report cold = {0};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
    CHECK(cold.reuse_hits == 0 && cold.reuse_misses == 2);
    litryn_text_display_view cv;
    CHECK(litryn_text_display_get(cold.display, &cv) == LITRYN_OK);
    litryn_vector cold_svg = {0};
    litryn_text_svg_work work;
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a), cold.display, svg_limits(),
                                           &cold_svg, &work, NULL, NULL) == LITRYN_OK);
    litryn_text_layout_report warm = {0};
    const size_t before = a.attempts;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display);
    const size_t sites = a.attempts - before;
    CHECK(warm.reuse_hits == 2 && warm.reuse_misses == 0 && warm.optimizer_edges == 0);
    litryn_vector warm_svg = {0};
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a), warm.display, svg_limits(),
                                           &warm_svg, &work, NULL, NULL) == LITRYN_OK);
    CHECK(cold_svg.length == warm_svg.length &&
          !memcmp(cold_svg.data, warm_svg.data, cold_svg.length));
    litryn_vector_destroy(&warm_svg);
    litryn_text_display_destroy(warm.display);
    litryn_vector_destroy(&cold_svg);
    litryn_text_display_destroy(cold.display);
    /* Every operation allocation on a hit, including new generation ownership.
     * Failed staging must leave the prior store usable and the output untouched. */
    const size_t retained = a.live_count;
    for (size_t site = 1; site <= sites; ++site)
    {
        a.fail_on_attempt = a.attempts + site;
        litryn_text_layout_report sentinel = {.selected_lines = 9876};
        litryn_result result = litryn_text_layout(test_allocator_make(&a), &q, &sentinel);
        CHECK(result != LITRYN_OK && sentinel.selected_lines == 9876 && !sentinel.display);
        a.fail_on_attempt = 0;
        CHECK(a.live_count == retained && !a.metadata_error);
    }
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 2);
    litryn_text_display_destroy(warm.display);
    q.measure += LITRYN_LAYOUT_ONE_INCH / 4;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 0);
    litryn_text_display_destroy(warm.display);
    q.page_extent += LITRYN_LAYOUT_ONE_INCH;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 2);
    litryn_text_display_destroy(warm.display);
    /* Equal shaped bytes cannot identify a different immutable resource bank. */
    litryn_font_opentype *replacement_fonts = NULL;
    CHECK(open_fonts_namespace(&fa, &replacement_fonts, 0, 17));
    litryn_font_opentype_destroy(fonts);
    fonts = replacement_fonts;
    q.font_user = fonts;
    q.metrics_user = fonts;
    q.face_metrics_user = fonts;
    q.resources = litryn_font_opentype_resources(fonts);
    q.resource_namespace = 17;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 0 && warm.reuse_misses == 2);
    litryn_text_display_destroy(warm.display);
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 2);
    litryn_text_display_destroy(warm.display);
    litryn_document_destroy(document.result);
    destroy(&f);
    CHECK(create(&f, "\\blankline()", 0));
    CHECK(document_success(&f, &document));
    q.items = litryn_content_realization_items(litryn_document_realization(document.result));
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 0 && warm.selected_lines == 1);
    litryn_text_display_destroy(warm.display);
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 1 && warm.selected_lines == 1);
    litryn_text_display_destroy(warm.display);
#ifdef LITRYN_TEXT_LIANG
    litryn_document_destroy(document.result);
    destroy(&f);
    CHECK(create(&f,
                 "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")"
                 "\n\\document(style:basic)"
                 "\n\nSome hyphenation",
                 0));
    CHECK(document_success(&f, &document));
    q.items = litryn_content_realization_items(litryn_document_realization(document.result));
    q.measure = LITRYN_LAYOUT_ONE_INCH;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.automatic_breaks > 0);
    litryn_text_display_destroy(warm.display);
    /* The store's retained composition holds this plan, so the paragraph is copied and its
     * discretionary replay is not run again: the reuse identity certifies the callbacks would
     * give the same result. Composing it (no store) still meets an operational failure, which
     * propagates without output. */
    q.shape = reuse_display_failure;
    warm = (litryn_text_layout_report){.selected_lines = 9876};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.copied_paragraphs == 1);
    litryn_text_display_destroy(warm.display);
    q.reuse = NULL;
    warm = (litryn_text_layout_report){.selected_lines = 9876};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_ERROR_OUT_OF_MEMORY &&
          !warm.display && warm.selected_lines == 9876);
    q.reuse = reuse;
    q.shape = litryn_typesetting_harfbuzz_shape;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 1 && warm.automatic_breaks > 0);
    litryn_text_display_destroy(warm.display);
#endif
    litryn_paragraph_reuse_destroy(reuse);
    litryn_document_destroy(document.result);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf(
        "PASS owned plan values, ordinary replay, cold admission and %zu hit allocation failures\n",
        sites);
    return true;
}

/* A store lent another's plans: a miss in its own last generation probes them, read-only. Plans
 * found there compose the same output and keep their identities, whatever became of the lender. */
static bool plan_reuse_partner(void)
{
    fixture f;
    CHECK(create(
        &f,
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography begins with words and spaces. A paragraph can choose its lines together.\n\n"
        "A different paragraph includes hyphenation and punctuation, too.",
        0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = policy.protrusion = true;
    litryn_composition_settle(&policy);
    policy.glyph_scaling[LITRYN_RANGE_MAX] = 1010000;
    policy.glyph_scaling[LITRYN_RANGE_MIN] = 990000;
    q.composition = &policy;
    q.measure = LITRYN_LAYOUT_ONE_INCH * 2;
    litryn_paragraph_reuse *sizing = NULL;
    litryn_paragraph_reuse *final = NULL;
    litryn_paragraph_reuse *other = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &final) == LITRYN_OK);
    CHECK(litryn_paragraph_reuse_branch(final, &sizing) == LITRYN_OK);
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &other) == LITRYN_OK);
    q.reuse = sizing;
    litryn_text_layout_report cold = {0};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
    CHECK(cold.reuse_hits == 0 && cold.reuse_misses == 2 && cold.reuse_partner_hits == 0);
    litryn_vector cold_svg = {0};
    litryn_text_svg_work work;
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a), cold.display, svg_limits(),
                                           &cold_svg, &work, NULL, NULL) == LITRYN_OK);
    /* The final store is empty: both plans come from the sizing's, searched by no edge. A store
     * that is not of the lender's family is lent nothing, for the two number apart. */
    litryn_paragraph_reuse_partner(final, sizing);
    litryn_paragraph_reuse_partner(other, sizing);
    litryn_paragraph_reuse_destroy(sizing);
    q.reuse = final;
    litryn_text_layout_report warm = {0};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display);
    CHECK(warm.reuse_hits == 2 && warm.reuse_partner_hits == 2 && warm.optimizer_edges == 0);
    litryn_vector warm_svg = {0};
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a), warm.display, svg_limits(),
                                           &warm_svg, &work, NULL, NULL) == LITRYN_OK);
    CHECK(cold_svg.length == warm_svg.length &&
          !memcmp(cold_svg.data, warm_svg.data, cold_svg.length));
    litryn_vector_destroy(&warm_svg);
    litryn_text_display_destroy(warm.display);
    /* Its own generation now holds them. The other store searches. */
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 2 && warm.reuse_partner_hits == 0);
    litryn_text_display_destroy(warm.display);
    q.reuse = other;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display &&
          warm.reuse_hits == 0 && warm.reuse_partner_hits == 0);
    litryn_text_display_destroy(warm.display);
    litryn_vector_destroy(&cold_svg);
    litryn_text_display_destroy(cold.display);
    litryn_paragraph_reuse_destroy(final);
    litryn_paragraph_reuse_destroy(other);
    litryn_document_destroy(document.result);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf("PASS partner plan stores: plans lent within a family, past their lender's end\n");
    return true;
}

/* Composition by plan: a paragraph whose plan entry the store's retained composition holds is
 * copied from it. Text edited before it moves its offsets, and paragraphs after an edited one are
 * copied too; the display equals laying out the edited text cold, and each warm layout copies all
 * but the edited paragraph. */
/* Lays `text` out with `store` (none: cold) and reports whether it equals a cold layout. */
static bool generation_layout(const char *text, litryn_paragraph_reuse *store,
                              litryn_font_opentype *fonts, test_allocator_state *a,
                              litryn_text_layout_report *out)
{
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = true;
    litryn_composition_settle(&policy);
    q.composition = &policy;
    q.measure = LITRYN_LAYOUT_ONE_INCH * 2;
    q.reuse = store;
    /* Every paragraph's key is made afresh and compared: one kept for another text refuses the
     * layout. */
    q.verify_reuse = true;
    *out = (litryn_text_layout_report){0};
    CHECK(litryn_text_layout(test_allocator_make(a), &q, out) == LITRYN_OK && out->display);
    /* Ordinary text packs every record. */
    litryn_text_display_view packed;
    CHECK(litryn_text_display_get(out->display, &packed) == LITRYN_OK);
    for (size_t p = 0; p < packed.page_count; ++p)
    {
        CHECK(litryn_text_display_page_exact(&packed, p));
        const litryn_text_display_page_records *r = litryn_text_display_records_at(&packed, p);
        for (size_t k = 0; k < r->piece_count; ++k)
        {
            const litryn_run_record *run = r->pieces[k].run;
            CHECK(!run->wide_cluster_count && !run->wide_draw_count);
        }
    }
    q.reuse = NULL;
    litryn_text_layout_report cold = {0};
    CHECK(litryn_text_layout(test_allocator_make(a), &q, &cold) == LITRYN_OK && cold.display);
    bool equal = false;
    CHECK(litryn_text_display_equal(out->display, cold.display, &equal) == LITRYN_OK && equal);
    litryn_text_display_destroy(out->display);
    litryn_text_display_destroy(cold.display);
    out->display = NULL;
    litryn_document_destroy(document.result);
    destroy(&f);
    return true;
}

/* A branch holds what its store holds, and each goes on alone: what one lays out changes nothing of
 * the other's, whose plans stay the very ones and are still kept in place. The two number their
 * shapings and plans together: other texts laid out from one generation are of other generations. A
 * store is held as often as it is destroyed. */
static bool plan_reuse_branches(void)
{
#define DOCUMENT_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",space-before:0pt," \
    "space-after:0pt)\n\\document(style:" \
    "basic)\n\n"
#define FIRST "A first story paragraph with words enough to wrap across a line or two here.\n\n"
    static const char text[] =
        DOCUMENT_HEAD FIRST "Its second paragraph, also long enough to need more than one line.";
    static const char one[] =
        DOCUMENT_HEAD FIRST "Its second paragraph, edited, long enough to need more than one line.";
    static const char two[] =
        DOCUMENT_HEAD FIRST "Its second paragraph, also changed, needs more than one line to set.";
#undef FIRST
#undef DOCUMENT_HEAD
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_paragraph_reuse *store = NULL;
    litryn_paragraph_reuse *branch = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &store) == LITRYN_OK);
    litryn_text_layout_report r;
    CHECK(litryn_paragraph_reuse_renewed(store));
    CHECK(generation_layout(text, store, fonts, &a, &r) && r.reuse_hits == 0);
    CHECK(litryn_paragraph_reuse_renewed(store));
    CHECK(generation_layout(text, store, fonts, &a, &r) && r.reuse_kept == 2);
    CHECK(!litryn_paragraph_reuse_renewed(store));
    const litryn_u64 held = litryn_paragraph_reuse_generation(store);
    const litryn_paragraph_reuse_record *shaped = litryn_paragraph_reuse_shaping(store);
    const litryn_paragraph_reuse_record *lines = litryn_paragraph_reuse_lines(store);
    size_t references;
    const void *plans[2] = {litryn_paragraph_reuse_plan(store, 0, &references),
                            litryn_paragraph_reuse_plan(store, 1, &references)};
    CHECK(held && shaped && lines && plans[0] && plans[1]);
    CHECK(litryn_paragraph_reuse_branch(store, &branch) == LITRYN_OK &&
          litryn_paragraph_reuse_generation(branch) == held &&
          litryn_paragraph_reuse_shaping(branch) == shaped &&
          litryn_paragraph_reuse_lines(branch) == lines);
    CHECK(generation_layout(one, branch, fonts, &a, &r) && r.reuse_kept == 1);
    CHECK(litryn_paragraph_reuse_generation(branch) != held &&
          litryn_paragraph_reuse_plan(branch, 0, &references) == plans[0] && references == 2 &&
          litryn_paragraph_reuse_plan(branch, 1, &references) != plans[1]);
    CHECK(litryn_paragraph_reuse_generation(store) == held &&
          litryn_paragraph_reuse_shaping(store) == shaped &&
          litryn_paragraph_reuse_lines(store) == lines &&
          litryn_paragraph_reuse_plan(store, 0, &references) == plans[0] &&
          litryn_paragraph_reuse_plan(store, 1, &references) == plans[1] && references == 1);
    /* The store's own next text: kept from what it held, numbered past what its branch made. */
    CHECK(generation_layout(two, store, fonts, &a, &r) && r.reuse_kept == 1);
    CHECK(litryn_paragraph_reuse_generation(store) != held &&
          litryn_paragraph_reuse_generation(store) != litryn_paragraph_reuse_generation(branch));
    CHECK(generation_layout(one, branch, fonts, &a, &r) && r.reuse_kept == 2);
    CHECK(litryn_paragraph_reuse_hold(branch) == branch && !litryn_paragraph_reuse_hold(NULL));
    litryn_paragraph_reuse_destroy(branch);
    litryn_paragraph_reuse_destroy(store);
    CHECK(generation_layout(one, branch, fonts, &a, &r) && r.reuse_kept == 2 &&
          r.copied_paragraphs == 2);
    litryn_paragraph_reuse_destroy(branch);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf("PASS plan branches: a store and its branch each keep what they held\n");
    return true;
}

static bool plan_reuse_composition(void)
{
    const char *texts[] = {
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography begins with words and spaces. A paragraph can choose its lines together.\n\n"
        "A different paragraph includes hyphenation and punctuation, too.\n\n"
        "A third paragraph closes the story with a few more words to break.",
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography begins with many words and spaces. A paragraph can choose its lines "
        "together.\n\n"
        "A different paragraph includes hyphenation and punctuation, too.\n\n"
        "A third paragraph closes the story with a few more words to break.",
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography.\n\n"
        "A different paragraph includes hyphenation and punctuation, too.\n\n"
        "A third paragraph closes the story with a few more words to break.",
        /* Composed in place from here: an inserted paragraph, a removed one, the last one
         * changed, then repeated paragraphs, each kept at its own place. */
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography.\n\n"
        "An inserted paragraph with words enough to wrap across a line or two.\n\n"
        "A different paragraph includes hyphenation and punctuation, too.\n\n"
        "A third paragraph closes the story with a few more words to break.",
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography.\n\n"
        "An inserted paragraph with words enough to wrap across a line or two.\n\n"
        "A third paragraph closes the story with a few more words to break.",
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Typography.\n\n"
        "An inserted paragraph with words enough to wrap across a line or two.\n\n"
        "A third paragraph closes the story with a few more words to break, now changed.",
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Same words in a paragraph that repeats.\n\nSame words in a paragraph that repeats.\n\n"
        "Same words in a paragraph that repeats.\n\nSame words in a paragraph that repeats.",
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "Same words in a paragraph that repeats.\n\nSame words in a paragraph that repeats.\n\n"
        "Other words in this one.\n\nSame words in a paragraph that repeats.",
        /* The same text with and without a decoration: the middle paragraph's bytes and shaping
         * are equal, its plan inputs are not (the shaping signs the decoration), so its key is
         * made again while its neighbours keep theirs. */
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "A first paragraph that stays as it is across the decoration.\n\n"
        "A middle paragraph whose \\strike{struck words} come and go.\n\n"
        "A last paragraph that stays as it is across the decoration.",
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "A first paragraph that stays as it is across the decoration.\n\n"
        "A middle paragraph whose struck words come and go.\n\n"
        "A last paragraph that stays as it is across the decoration.",
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n\\document(style:"
        "basic)\n\n"
        "A first paragraph that stays as it is across the decoration.\n\n"
        "A middle paragraph whose \\strike{struck words} come and go.\n\n"
        "A last paragraph that stays as it is across the decoration."};
    /* Paragraphs kept from the previous text, at least. */
    static const size_t kept[] = {0, 2, 2, 3, 3, 2, 0, 3, 0, 2, 2};
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &store) == LITRYN_OK);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = policy.protrusion = true;
    litryn_composition_settle(&policy);
    policy.glyph_scaling[LITRYN_RANGE_MAX] = 1010000;
    policy.glyph_scaling[LITRYN_RANGE_MIN] = 990000;
    for (size_t t = 0; t < sizeof(texts) / sizeof(*texts); ++t)
    {
        fixture f;
        CHECK(create(&f, texts[t], 0));
        litryn_document_report document;
        CHECK(document_success(&f, &document));
        litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
        litryn_text_layout_request q = layout_input(
            litryn_content_realization_items(litryn_document_realization(document.result)), fonts,
            &hb);
        q.composition = &policy;
        q.measure = LITRYN_LAYOUT_ONE_INCH * 2;
        q.reuse = store;
        /* Supply the same edit information as a framed story. No
         * comparison of repeated text may choose the insertion site. */
        const litryn_edit_range changed =
            t == 3 ? (litryn_edit_range){1, 1, 1} : (litryn_edit_range){2, 3, 0};
        q.text.stamp = t + 1;
        if (t == 3 || t == 4)
        {
            q.text.from = t;
            q.text.ranges = &changed;
            q.text.count = 1;
            q.text.change = fixture_change;
        }
        /* Every kept shaping, analysis and justification is compared with a full one. */
        q.verify_reuse = true;
        litryn_text_layout_report warm = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display);
        CHECK(t < 3 ? warm.copied_paragraphs == kept[t] : warm.copied_paragraphs >= kept[t]);
        /* The paragraphs the shaping keeps keep their keys, and take the plans made for them. */
        CHECK(warm.reuse_kept == kept[t] && warm.reuse_kept <= warm.reuse_hits);
        /* The copied lines are the justified ones kept, by reference (and verified). */
        CHECK(warm.kept_spacing_lines == warm.copied_lines &&
              warm.copied_lines >= warm.copied_paragraphs);
        q.reuse = NULL;
        litryn_text_layout_report cold = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
        CHECK(!cold.copied_paragraphs && !cold.copied_lines && !cold.kept_spacing_lines);
        bool equal = false;
        CHECK(litryn_text_display_equal(warm.display, cold.display, &equal) == LITRYN_OK && equal);
        litryn_text_display_destroy(warm.display);
        litryn_text_display_destroy(cold.display);
        litryn_document_destroy(document.result);
        destroy(&f);
    }
    litryn_paragraph_reuse_destroy(store);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf("PASS composition by plan: copied paragraphs equal a cold layout of edited text\n");
    return true;
}

/* A paragraph style's `protrusion-amounts` table keys its plans by a digest of its contents: an
 * equal table, however written, takes the stored plans; a changed one composes its paragraph again.
 * Each document holds its own tables, so a plan taken never reads an older document's. */
static bool plan_reuse_amounts(void)
{
#define AMOUNTS_TEXT(table) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",align:justify," \
    "protrusion:true)\n" \
    "\\style(t,protrusion-amounts:" table ")\n\\document(style:basic)\n" \
    "\\page(p,width:6in,height:6in,bleed:0in){\n" \
    "  \\frame(f,x:1in,y:1in,width:2in,height:4in,inset:0in,gutter:0in)\n}\n" \
    "\\story(s,through:[f]){\\block{A first paragraph that stays as it is whatever the table " \
    "says.}\\block(t){A middle paragraph set with its own table of amounts for its line edges, " \
    "long enough to wrap across a few lines at either side.}\\block{A last paragraph that stays " \
    "as it is whatever the table says.}}\n"
    const char *texts[] = {
        AMOUNTS_TEXT("[(characters:\"aeinost\",left:20%,right:30%)]"),
        /* The same contents: written in two entries, the later overriding the earlier. */
        AMOUNTS_TEXT("[(characters:\"aeinost\",left:50%,right:30%),(characters:\"tsoniea\","
                     "left:20.0%)]"),
        /* Changed contents. */
        AMOUNTS_TEXT("[(characters:\"aeinost\",left:20%,right:90%)]"),
        AMOUNTS_TEXT("[(characters:\"aeinost\",left:20%,right:90%)]")};
#undef AMOUNTS_TEXT
    /* Paragraphs kept from the previous text. */
    static const size_t kept[] = {0, 3, 2, 3};
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &store) == LITRYN_OK);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = policy.protrusion = true;
    litryn_composition_settle(&policy);
    litryn_text_display *previous = NULL;
    for (size_t t = 0; t < sizeof(texts) / sizeof(*texts); ++t)
    {
        fixture f;
        CHECK(create(&f, texts[t], 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_document_request dq = document_request(&f);
        dq.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
              document.result);
        litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
        litryn_text_layout_request q = layout_input(
            litryn_content_realization_items(litryn_document_realization(document.result)), fonts,
            &hb);
        litryn_text_layout_frames frames = {.publishing = graph.result};
        q.frames = &frames;
        q.page_extent = 0;
        q.composition = &policy;
        q.protrusion_tables = litryn_document_protrusion_tables(document.result);
        q.reuse = store;
        q.verify_reuse = true;
        litryn_text_layout_report warm = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display);
        CHECK(warm.reuse_kept == kept[t]);
        q.reuse = NULL;
        litryn_text_layout_report cold = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
        bool equal = false;
        CHECK(litryn_text_display_equal(warm.display, cold.display, &equal) == LITRYN_OK && equal);
        /* Equal tables set equal lines; the changed one hangs its lines' right edges otherwise. */
        if (previous)
        {
            CHECK(litryn_text_display_equal(previous, cold.display, &equal) == LITRYN_OK &&
                  equal == (kept[t] == 3));
            litryn_text_display_destroy(previous);
        }
        previous = cold.display;
        litryn_text_display_destroy(warm.display);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    litryn_text_display_destroy(previous);
    litryn_paragraph_reuse_destroy(store);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf("PASS protrusion-amounts by plan: an equal table takes its plans, a changed one not\n");
    return true;
}

/* A long paragraph set by the document's settings, one of which changes at a time: what was found
 * of its text under the setting before says nothing of its lines now. Each is laid out with the
 * store and without, once checked against what is held and once not. */
static bool plan_reuse_settings(void)
{
    static const char sentence[] = "Typography begins with words and spaces, and a long paragraph "
                                   "can choose all of its lines together. ";

    enum
    {
        SENTENCES = 60
    };

    char *text = malloc(256 + SENTENCES * sizeof(sentence));
    CHECK(text != NULL);
    size_t length = (size_t)snprintf(text, 256,
                                     "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:"
                                     "\"en-us\")\n\\document(style:basic)\n\n");
    for (size_t i = 0; i < SENTENCES; ++i)
    {
        memcpy(text + length, sentence, sizeof(sentence));
        length += sizeof(sentence) - 1;
    }
    fixture f;
    CHECK(create(&f, text, 0));
    free(text);
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = policy.protrusion = true;
    litryn_composition_settle(&policy);
#ifdef LITRYN_TEXT_LIANG
    policy.hyphenation = true;
#endif
    q.composition = &policy;
    q.measure = LITRYN_LAYOUT_ONE_INCH * 3;
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &store) == LITRYN_OK);
    size_t changed = 0;
    litryn_text_display *previous = NULL;

    const struct
    {
        litryn_i16 *spacing; /* Or, */
        litryn_i32 *scaling; /* where that is NULL. */
        litryn_i32 value;
    } changes[] = {{&policy.letter_spacing[LITRYN_RANGE_MAX], NULL, 300},
                   {&policy.letter_spacing[LITRYN_RANGE_MIN], NULL, -200},
                   {&policy.letter_spacing[LITRYN_RANGE_DESIRED], NULL, 100},
                   {&policy.letter_spacing[LITRYN_RANGE_MAX], NULL, 200},
                   {&policy.letter_spacing[LITRYN_RANGE_DESIRED], NULL, 0},
                   {&policy.word_spacing[LITRYN_RANGE_MAX], NULL, 110},
                   {&policy.word_spacing[LITRYN_RANGE_MIN], NULL, 95},
                   {&policy.word_spacing[LITRYN_RANGE_MAX], NULL, 160},
                   {NULL, &policy.glyph_scaling[LITRYN_RANGE_MAX], 1020000},
                   {NULL, &policy.glyph_scaling[LITRYN_RANGE_MIN], 980000}};

    for (size_t i = 0; i < sizeof(changes) / sizeof(*changes); ++i)
    {
        if (changes[i].spacing)
        {
            *changes[i].spacing = (litryn_i16)changes[i].value;
        }
        else
        {
            *changes[i].scaling = changes[i].value;
        }
        litryn_text_layout_report cold = {0};
        q.reuse = NULL;
        q.verify_reuse = false;
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
        for (int checked = 0; checked < 2; ++checked)
        {
            bool equal = false;
            litryn_text_layout_report warm = {0};
            q.reuse = store;
            q.verify_reuse = checked != 0;
            CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK &&
                  warm.display);
            CHECK(litryn_text_display_equal(warm.display, cold.display, &equal) == LITRYN_OK &&
                  equal);
            litryn_text_display_destroy(warm.display);
        }
        bool same = true;
        if (previous)
        {
            CHECK(litryn_text_display_equal(previous, cold.display, &same) == LITRYN_OK);
            litryn_text_display_destroy(previous);
        }
        changed += !same;
        previous = cold.display;
    }
    CHECK(changed >= 6); /* The settings do decide the lines. */
    litryn_text_display_destroy(previous);
    litryn_paragraph_reuse_destroy(store);
    litryn_document_destroy(document.result);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf("PASS a long paragraph follows each of the document's spacing settings: %zu changes\n",
           changed);
    return true;
}

/* An allocator that gives a freed block back to the next request of its size and alignment, the
 * one freed last first, as a system allocator's size classes may: a store made after another is
 * destroyed then has the destroyed one's address. It holds the last RECYCLED blocks freed. */
enum
{
    RECYCLED = 64
};

typedef struct freed_block
{
    void *memory;
    size_t size, alignment;
} freed_block;

typedef struct recycler
{
    litryn_allocator under;
    freed_block held[RECYCLED];
    size_t count;
} recycler;

static void *recycle_allocate(void *user, size_t size, size_t alignment)
{
    recycler *r = user;
    for (size_t i = r->count; i-- > 0;)
    {
        if (r->held[i].size == size && r->held[i].alignment == alignment)
        {
            void *block = r->held[i].memory;
            memmove(&r->held[i], &r->held[i + 1], (r->count - i - 1) * sizeof(freed_block));
            --r->count;
            return block;
        }
    }
    return r->under.allocate(r->under.user, size, alignment);
}

static void recycle_release(recycler *r)
{
    for (size_t i = 0; i < r->count; ++i)
    {
        r->under.deallocate(r->under.user, r->held[i].memory, r->held[i].size,
                            r->held[i].alignment);
    }
    r->count = 0;
}

static void recycle_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    recycler *r = user;
    if (!memory)
    {
        return;
    }
    if (r->count == RECYCLED)
    {
        r->under.deallocate(r->under.user, r->held[0].memory, r->held[0].size,
                            r->held[0].alignment);
        memmove(&r->held[0], &r->held[1], (RECYCLED - 1) * sizeof(freed_block));
        --r->count;
    }
    r->held[r->count++] = (freed_block){memory, size, alignment};
}

/* A stopped layout's continuation holds what the layout kept in its plan store: it goes on past the
 * stop, the same as a whole layout, once the store keeps another layout's and once it is destroyed,
 * its memory given out again. */
static bool plan_reuse_continuation_store(void)
{
    char text[16384];
    size_t n = (size_t)snprintf(text, sizeof(text),
                                "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:"
                                "\"en-us\")\n\\document(style:basic)\n\n");
    for (size_t i = 0; i < 40; ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %zu begins with words and spaces, and a paragraph can "
                              "choose its lines together across the measure it is set in.\n\n",
                              i);
    }
    CHECK(n < sizeof(text));
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    recycler stores = {.under = test_allocator_make(&a)};
    /* What the store lets go is given out again at once. */
    const litryn_allocator store_allocator = {&stores, recycle_allocate, recycle_deallocate};
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = policy.protrusion = true;
    litryn_composition_settle(&policy);
    q.composition = &policy;
    q.exact_pages = 1;
    q.keep_continuation = true;
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(store_allocator, &store) == LITRYN_OK);
    q.reuse = store;
    litryn_text_layout_report stopped = {0};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &stopped) == LITRYN_OK &&
          stopped.display && stopped.continuation);
    q.exact_pages = 0;
    q.keep_continuation = false;
    litryn_text_layout_report whole = {0};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &whole) == LITRYN_OK && whole.display);
    litryn_text_layout_report again[2] = {{0}, {0}};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_text_layout_continuable(stopped.continuation, &q));
        CHECK(litryn_text_layout_continue(test_allocator_make(&a), stopped.continuation, &q,
                                          &again[i]) == LITRYN_OK &&
              again[i].display);
        bool equal = false;
        CHECK(litryn_text_display_equal(whole.display, again[i].display, &equal) == LITRYN_OK &&
              equal);
        if (!i)
        {
            litryn_paragraph_reuse_destroy(store);
            q.reuse = NULL;
        }
    }
    litryn_text_display_view stopped_view, whole_view;
    CHECK(litryn_text_display_get(stopped.display, &stopped_view) == LITRYN_OK &&
          litryn_text_display_get(whole.display, &whole_view) == LITRYN_OK &&
          stopped_view.page_count > 1 && stopped_view.exact_pages == 1 &&
          whole_view.exact_pages == whole_view.page_count &&
          whole_view.page_count == stopped_view.page_count);
    /* Another display before it is another capture. */
    q.previous = stopped.display;
    CHECK(!litryn_text_layout_continuable(stopped.continuation, &q));
    litryn_text_layout_continuation_destroy(stopped.continuation);
    recycle_release(&stores);
    litryn_text_display_destroy(whole.display);
    litryn_text_display_destroy(again[0].display);
    litryn_text_display_destroy(again[1].display);
    litryn_text_display_destroy(stopped.display);
    /* The displays held runs of the plan store past its destruction. */
    CHECK(stores.count);
    recycle_release(&stores);
    litryn_document_destroy(document.result);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !fa.live_count && !a.metadata_error && !fa.metadata_error);
    puts("PASS a continuation goes on after its store is destroyed");
    return true;
}

/* A text with something it is set without is set by a request of the layout's own. The continuation
 * of a layout stopped before the end holds it, and its capture past the stop is a whole layout's.
 */
static bool plan_reuse_continued_stand_in(void)
{
    static const char text[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\")\n"
        "\\document(style:basic)\n"
        "\\page(p1,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(f1,x:1in,y:1in,width:2in,height:1in,inset:0in,gutter:0in)\n}\n"
        "\\page(p2,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(f2,x:1in,y:1in,width:2in,height:1in,inset:0in,gutter:0in)\n}\n"
        "\\story(s,through:[f1,f2]){A paragraph with a note\\footnote{Its body.}.\n\nA second "
        "paragraph of words enough for lines on both the pages this text is set on, the first of "
        "them asked for alone.}";
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    /* A break before the note's body, the last paragraph, which a note is set without. */
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(q.items, &items) == LITRYN_OK);
    litryn_paragraph_inputs rows[8] = {0};
    CHECK(items.paragraph_count > 2 && items.paragraph_count <= 8);
    rows[items.paragraph_count - 1].break_before = 2;
    litryn_text_layout_frames frames = {.publishing = graph.result,
                                        .paragraph_inputs = rows,
                                        .input_count = items.paragraph_count,
                                        .inputs_has = LITRYN_PARAGRAPH_HAS_BREAKS};
    q.frames = &frames;
    q.page_extent = 0;
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = true;
    litryn_composition_settle(&policy);
    q.composition = &policy;
    litryn_vector stand_ins;
    CHECK(litryn_vector_init(&stand_ins, test_allocator_make(&a),
                             sizeof(litryn_text_layout_stand_in),
                             _Alignof(litryn_text_layout_stand_in)) == LITRYN_OK);
    q.stand_ins = &stand_ins;
    litryn_text_layout_report whole = {0};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &whole) == LITRYN_OK && whole.display);
    CHECK(stand_ins.length == 1);
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &store) == LITRYN_OK);
    q.reuse = store;
    q.exact_pages = 1;
    q.keep_continuation = true;
    stand_ins.length = 0;
    litryn_text_layout_report stopped = {0};
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &stopped) == LITRYN_OK &&
          stopped.display && stopped.continuation);
    CHECK(stand_ins.length == 1);
    q.exact_pages = 0;
    q.keep_continuation = false;
    stand_ins.length = 0;
    litryn_text_layout_report completed = {0};
    CHECK(litryn_text_layout_continue(test_allocator_make(&a), stopped.continuation, &q,
                                      &completed) == LITRYN_OK &&
          completed.display);
    CHECK(stand_ins.length == 1);
    bool equal = false;
    CHECK(litryn_text_display_equal(whole.display, completed.display, &equal) == LITRYN_OK &&
          equal);
    litryn_text_layout_continuation_destroy(stopped.continuation);
    litryn_text_display_destroy(completed.display);
    litryn_text_display_destroy(stopped.display);
    litryn_text_display_destroy(whole.display);
    litryn_vector_destroy(&stand_ins);
    litryn_paragraph_reuse_destroy(store);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !fa.live_count && !a.metadata_error && !fa.metadata_error);
    puts("PASS a continuation goes on from a text set without what it cannot take");
    return true;
}

/* Tell the layout the change relative to the last fixture. A cold input has no preceding stamp. */
static void plan_inputs(litryn_text_layout_request *q, litryn_u64 stamp,
                        const litryn_edit_range *change)
{
    q->text = (litryn_edit_source){.stamp = stamp};
    if (change)
    {
        q->text.from = stamp - 1;
        q->text.ranges = change;
        q->text.count = 1;
        q->text.change = fixture_change;
    }
}

/* The paragraph-local fast path (PUBLISHING "The paragraph-local edit"): told that only
 * one paragraph changed, the composition restores every other one from the store's last
 * generation and composes that one alone when its lines keep their count and places; a changed
 * line count composes every paragraph, as does a caller's claim the store cannot confirm: its
 * last generation followed a text whose other paragraphs differ. The text's last paragraph places
 * none after it, so it is composed alone whatever lines it makes. The paragraphs before the range
 * take their line geometry from the last layout, but under a strut it was not made with. Each
 * layout equals a cold one. */
static bool plan_reuse_splice(void)
{
#define DOCUMENT_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",space-before:0pt," \
    "space-after:0pt)\n\\document(style:" \
    "basic)\n\n"
#define FIRST "A first paragraph that stays as it is while the middle one is typed into.\n\n"
#define LAST "A last paragraph that stays as it is too, with words enough for two lines."

    static const struct
    {
        const char *text;
        bool local;
        litryn_paragraph_splice splice;
        size_t paragraph, count, was; /* The paragraphs from `paragraph` that replaced how many. */
    } edits[] = {
        {DOCUMENT_HEAD FIRST
         "A middle paragraph that is typed into, one letter at a time.\n\n" LAST,
         false, LITRYN_PARAGRAPH_SPLICE_NONE, 1, 1, 1},
        {DOCUMENT_HEAD FIRST
         "A middle paragraph that is typed into, one letter at a times.\n\n" LAST,
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 1, 1, 1},
        {DOCUMENT_HEAD FIRST
         "A middle paragraph that is typed into, one letter at a time.\n\n" LAST,
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 1, 1, 1},
        /* Words enough for more lines than it had: the last paragraph placed again from its
         * plan. */
        {DOCUMENT_HEAD FIRST "A middle paragraph that is typed into, one letter at a time, and "
                             "then a whole clause more, which needs lines of its own.\n\n" LAST,
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 1, 1, 1},
        {DOCUMENT_HEAD FIRST "A middle paragraph that is typed into, one letter at a time, and "
                             "then a whole clause more, which needs lines of its owns.\n\n" LAST,
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 1, 1, 1},
        /* Split in two where a line ends, then joined again: every line stands where it stood.
         * Split where no line ends, the first part ends a line early, moving the last
         * paragraph's lines. */
        {DOCUMENT_HEAD FIRST "A middle paragraph that is\n\ntyped into, one letter at a time, and "
                             "then a whole clause more, which needs lines of its owns.\n\n" LAST,
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 1, 2, 1},
        {DOCUMENT_HEAD FIRST "A middle paragraph that is typed into, one letter at a time, and "
                             "then a whole clause more, which needs lines of its owns.\n\n" LAST,
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 1, 1, 2},
        {DOCUMENT_HEAD FIRST "A middle paragraph that is typed into,\n\none letter at a time, and "
                             "then a whole clause more, which needs lines of its owns.\n\n" LAST,
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 1, 2, 1},
        /* The last paragraph: a clause more, for more lines than it had, a letter, and back to
         * its two lines. */
        {DOCUMENT_HEAD FIRST "A middle paragraph that is typed into,\n\none letter at a time, and "
                             "then a whole clause more, which needs lines of its owns.\n\n" LAST
                             ", and then a clause more at its end, for lines of its own.",
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 3, 1, 1},
        {DOCUMENT_HEAD FIRST "A middle paragraph that is typed into,\n\none letter at a time, and "
                             "then a whole clause more, which needs lines of its owns.\n\n" LAST
                             ", and then a clause more at its end, for lines of its owns.",
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 3, 1, 1},
        {DOCUMENT_HEAD FIRST "A middle paragraph that is typed into,\n\none letter at a time, and "
                             "then a whole clause more, which needs lines of its owns.\n\n" LAST,
         true, LITRYN_PARAGRAPH_SPLICE_TAKEN, 3, 1, 1},
    };

#undef LAST
#undef FIRST
#undef DOCUMENT_HEAD
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_paragraph_reuse *store = NULL;
    litryn_paragraph_reuse *other = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &store) == LITRYN_OK);
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &other) == LITRYN_OK);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = true;
    litryn_composition_settle(&policy);
    const size_t count = sizeof(edits) / sizeof(*edits);
    /* Last, a text whose first paragraph differs too, with a store that last followed the
     * fourth's. */
    static const char stale_text[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",space-before:0pt,"
        "space-after:0pt)\n\\document(style:basic)\n\nA first paragraph that changed while the "
        "middle one was typed into.\n\n"
        "A middle paragraph that is typed into, one letter at a time.\n\n"
        "A last paragraph that stays as it is too, with words enough for two lines.";
    size_t splice_sites = 0; /* The allocations of a taken splice, each failed in turn. */
    for (size_t t = 0; t <= count; ++t)
    {
        const bool stale = t == count;
        fixture f;
        CHECK(create(&f, stale ? stale_text : edits[t].text, 0));
        litryn_document_report document;
        CHECK(document_success(&f, &document));
        litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
        litryn_text_layout_request q = layout_input(
            litryn_content_realization_items(litryn_document_realization(document.result)), fonts,
            &hb);
        q.composition = &policy;
        q.measure = LITRYN_LAYOUT_ONE_INCH * 2;
        q.reuse = stale ? other : store;
        q.verify_reuse = t % 2;
        const size_t first = stale ? 1 : edits[t].paragraph;
        const litryn_edit_range changed = {first, first + (stale ? 1 : edits[t].was),
                                           stale ? 1 : edits[t].count};
        /* The stale store did not read the previous input of this edit. */
        plan_inputs(&q, t + 1, stale || edits[t].local ? &changed : NULL);
        /* The last generation's plans, each held by it alone, and their lines. */
        const void *plans[8] = {0};
        const void *bodies[8] = {0};
        size_t held = 0;
        for (size_t i = 0; !stale && i < 8; ++i)
        {
            size_t references = 0;
            plans[i] = litryn_paragraph_reuse_plan(store, i, &references);
            CHECK(!plans[i] || references == 1);
            bodies[i] = litryn_paragraph_reuse_body(store, i, &references);
            CHECK(!bodies[i] == !plans[i] && (!bodies[i] || references == 1));
            held += plans[i] != NULL;
        }
        litryn_text_layout_report warm = {0};
        if (t == 1)
        {
            /* Every allocation of a taken splice failing in turn, from a store that followed the
             * text before it: the paragraphs around the range keep their plans, held once each,
             * whether the store kept its generation or took the edited one; past the last
             * allocation, the layout is made. */
            fixture g;
            CHECK(create(&g, edits[0].text, 0));
            litryn_document_report before;
            CHECK(document_success(&g, &before));
            litryn_text_layout_request was = q;
            was.items =
                litryn_content_realization_items(litryn_document_realization(before.result));
            plan_inputs(&was, 1, NULL);
            litryn_result made = LITRYN_ERROR_OUT_OF_MEMORY;
            size_t sites = 0;
            for (size_t site = 1; made != LITRYN_OK; ++site)
            {
                sites = site;
                litryn_text_layout_report again = {0};
                CHECK(litryn_text_layout(test_allocator_make(&a), &was, &again) == LITRYN_OK);
                litryn_text_display_destroy(again.display);
                held = 0;
                for (size_t i = 0; i < 8; ++i)
                {
                    size_t references = 0;
                    plans[i] = litryn_paragraph_reuse_plan(store, i, &references);
                    CHECK(!plans[i] || references == 1);
                    bodies[i] = litryn_paragraph_reuse_body(store, i, &references);
                    held += plans[i] != NULL;
                }
                a.fail_on_attempt = a.attempts + site;
                made = litryn_text_layout(test_allocator_make(&a), &q, &warm);
                a.fail_on_attempt = 0;
                CHECK(made == LITRYN_OK ||
                      (made == LITRYN_ERROR_OUT_OF_MEMORY && !warm.display && !a.metadata_error));
                for (size_t i = 0; made != LITRYN_OK && i < held; ++i)
                {
                    size_t references = 0;
                    const void *now = litryn_paragraph_reuse_plan(store, i, &references);
                    CHECK(references == 1 && (now == plans[i] || i == edits[t].paragraph));
                }
            }
            CHECK(sites > 1);
            splice_sites = sites - 1;
            litryn_document_destroy(before.result);
            destroy(&g);
        }
        else
        {
            CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK);
        }
        CHECK(warm.display);
        CHECK(warm.splice == (stale ? LITRYN_PARAGRAPH_SPLICE_STORE : edits[t].splice));
        if (warm.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN)
        {
            /* The paragraphs around the range hold the last generation's plans, not copies, but
             * for those placed again after it, the range moving their lines, which hold a
             * placement of their own and share the last plan's lines, relative to the paragraph;
             * the range's are made. The last generation gone, the new one holds them alone. */
            const size_t p = edits[t].paragraph;
            const size_t n = edits[t].count;
            const size_t m = edits[t].was;
            CHECK(warm.splice_count >= n && warm.splice_was >= m &&
                  warm.splice_count - n == warm.splice_was - m);
            for (size_t i = 0; i < held - m + n; ++i)
            {
                size_t references = 0;
                const void *now = litryn_paragraph_reuse_plan(store, i, &references);
                CHECK(now && references == 1);
                const void *body = litryn_paragraph_reuse_body(store, i, &references);
                CHECK(body && references == 1);
                if (i < p || i >= p + n)
                {
                    CHECK(body == bodies[i < p ? i : i - n + m]);
                }
                if (i < p || i >= p + warm.splice_count)
                {
                    CHECK(now == plans[i < p ? i : i - n + m]);
                }
                for (size_t k = 0; i >= p && i < p + n && k < held; ++k)
                {
                    CHECK(now != plans[k] && body != bodies[k]);
                }
            }
        }
        /* The paragraphs before the range take the last layout's geometry, and those after it,
         * moved with it: typed into the middle, the first's three lines and the last's three. */
        CHECK(!t || stale || warm.geometry_carried_lines);
        CHECK(t < 1 || t > 7 || warm.geometry_carried_lines == 6);
        q.reuse = NULL;
        plan_inputs(&q, 0, NULL);
        litryn_text_layout_report cold = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
        CHECK(cold.splice == LITRYN_PARAGRAPH_SPLICE_NONE);
        CHECK(!cold.copied_lines && !cold.kept_spacing_lines);
        CHECK(!cold.protrusion_certified_lines && !cold.protrusion_advance_checks);
        CHECK(cold.optical_edges == warm.optical_edges);
        /* Growing and splitting the middle paragraph place the tail again.
         * Its selected plan still certifies the final advances on both sides. */
        if (t == 1 || t == 3 || t == 7)
        {
            CHECK(warm.copied_lines >= 6 && warm.kept_spacing_lines == warm.copied_lines);
            CHECK(warm.protrusion_certified_lines == warm.copied_lines &&
                  !warm.protrusion_advance_checks);
        }
        bool equal = false;
        CHECK(litryn_text_display_equal(warm.display, cold.display, &equal) == LITRYN_OK && equal);
        litryn_text_display_destroy(warm.display);
        litryn_text_display_destroy(cold.display);
        if (t == 3)
        {
            /* The other store follows this text. */
            q.reuse = other;
            CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK);
            litryn_text_display_destroy(cold.display);
        }
        litryn_document_destroy(document.result);
        destroy(&f);
    }
    {
        /* The last text again under a taller strut: every line kept, none of its geometry. */
        fixture f;
        CHECK(create(&f, edits[count - 1].text, 0));
        litryn_document_report document;
        CHECK(document_success(&f, &document));
        litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
        litryn_text_layout_request q = layout_input(
            litryn_content_realization_items(litryn_document_realization(document.result)), fonts,
            &hb);
        q.composition = &policy;
        q.measure = LITRYN_LAYOUT_ONE_INCH * 2;
        q.strut = taller_strut;
        q.reuse = store;
        q.verify_reuse = true;
        litryn_text_layout_report warm = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display);
        CHECK(!warm.geometry_carried_lines);
        /* No splice was requested. The composition still identifies the
         * exact same plans even though the strut changed their geometry. */
        CHECK(warm.splice == LITRYN_PARAGRAPH_SPLICE_NONE && warm.selected_lines);
        CHECK(warm.protrusion_certified_lines == warm.selected_lines &&
              !warm.protrusion_advance_checks);
        q.reuse = NULL;
        litryn_text_layout_report cold = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
        bool equal = false;
        CHECK(litryn_text_display_equal(warm.display, cold.display, &equal) == LITRYN_OK && equal);
        litryn_text_display_destroy(warm.display);
        litryn_text_display_destroy(cold.display);
        litryn_document_destroy(document.result);
        destroy(&f);
    }
    litryn_paragraph_reuse_destroy(other);
    litryn_paragraph_reuse_destroy(store);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf("PASS paragraph splice: edited paragraphs composed alone equal a cold layout, the "
           "paragraphs around them holding the last generation's plans or lines (through %zu "
           "allocation failures) and the paragraphs before them its geometry, and none under "
           "another strut\n",
           splice_sites);
    return true;
}

/* A frame flow made from the last layout's (litryn_publishing_flow_request.previous) looks for the
 * lines of those columns alone that the lines a paragraph-local edit composed or moved end in:
 * through frames on three pages, a letter typed into the middle paragraph, and the last
 * paragraph's, the later layouts stopped after a page and completed. A clause that adds lines
 * moves every later paragraph, and each column is looked at. Each layout's flow equals one made
 * without the last (the layout's oracle) and its display a cold layout's; every allocation of such
 * a layout fails in turn, and the next one is made the same way again. With a footnote the bodies
 * stand as they stood once the text's end is placed, their area's lines with them. */
static bool plan_reuse_flow(void)
{
#define FLOW_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",space-before:0pt," \
    "space-after:6pt)\n\\document(style:basic)\n" \
    "\\page(p1,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(f1,x:1in,y:1in,width:2in,height:1in,inset:0in,gutter:0in)\n}\n" \
    "\\page(p2,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(f2,x:1in,y:1in,width:2in,height:1in,inset:0in,gutter:0in)\n}\n" \
    "\\page(p3,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(f3,x:1in,y:1in,width:2in,height:1in,inset:0in,gutter:0in)\n}\n" \
    "\\story(s,through:[f1,f2,f3]){"
#define FLOW_FIRST "A first paragraph that stays as it is while another is typed into.\n\n"
#define FLOW_SECOND "A second paragraph that stays as it is too.\n\n"
#define FLOW_LAST "A last paragraph, words enough for two lines."
#define FLOW_NOTED "A second paragraph with a note\\footnote{Its body.} that stays as it is.\n\n"

    static const struct
    {
        const char *text;
        bool local;
        size_t paragraph;
        size_t sought;  /* The columns whose lines the flow looks for, */
        size_t columns; /* of all: the three frames' and a footnote area. */
        size_t copied;  /* The paragraphs whose composition is the last layout's, at least. */
    } edits[] = {
        {FLOW_HEAD FLOW_FIRST FLOW_SECOND "A middle paragraph that is typed into.\n\n" FLOW_LAST
                                          "}",
         false, 2, 2, 3, 0},
        {FLOW_HEAD FLOW_FIRST FLOW_SECOND "A middle paragraph that is typed intoo.\n\n" FLOW_LAST
                                          "}",
         true, 2, 1, 3, 0},
        {FLOW_HEAD FLOW_FIRST FLOW_SECOND "A middle paragraph that is typed into.\n\n" FLOW_LAST
                                          "}",
         true, 2, 1, 3, 0},
        /* A clause more: more lines, every later one moved. */
        {FLOW_HEAD FLOW_FIRST FLOW_SECOND "A middle paragraph that is typed into, and then a "
                                          "whole clause more for lines of its own.\n\n" FLOW_LAST
                                          "}",
         true, 2, 3, 3, 0},
        {FLOW_HEAD FLOW_FIRST FLOW_SECOND "A middle paragraph that is typed into, and then a "
                                          "whole clause more for lines of its owns.\n\n" FLOW_LAST
                                          "}",
         true, 2, 1, 3, 0},
        {FLOW_HEAD FLOW_FIRST FLOW_SECOND "A middle paragraph that is typed into, and then a "
                                          "whole clause more for lines of its owns.\n\n" FLOW_LAST
                                          "s}",
         true, 3, 2, 3, 0},
        /* With a footnote: the bodies stand as they stood once the text's end is placed. */
        {FLOW_HEAD FLOW_FIRST FLOW_NOTED "A middle paragraph that is typed into.\n\n" FLOW_LAST "}",
         false, 2, 3, 4, 0},
        {FLOW_HEAD FLOW_FIRST FLOW_NOTED "A middle paragraph that is typed into, and then a "
                                         "whole clause more for lines of its own.\n\n" FLOW_LAST
                                         "}",
         true, 2, 2, 4, 0},
        /* That text again, of which nothing is told: each paragraph's plan is found and its lines
         * are the ones they were, the note's too, which are composed alone before they stand. */
        {FLOW_HEAD FLOW_FIRST FLOW_NOTED "A middle paragraph that is typed into, and then a "
                                         "whole clause more for lines of its own.\n\n" FLOW_LAST
                                         "}",
         false, 2, 3, 4, 6},
    };

#undef FLOW_NOTED
#undef FLOW_LAST
#undef FLOW_SECOND
#undef FLOW_FIRST
#undef FLOW_HEAD
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &store) == LITRYN_OK);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = true;
    litryn_composition_settle(&policy);
    litryn_record_ids ids = {0}; /* A session's: each line is known by where it was made. */
    size_t flow_sites = 0; /* The allocations of a layout whose flow is taken, failed in turn. */
    for (size_t t = 0; t < sizeof(edits) / sizeof(*edits); ++t)
    {
        fixture f;
        CHECK(create(&f, edits[t].text, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_document_request dq = document_request(&f);
        dq.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
              document.result);
        litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
        litryn_text_layout_request q = layout_input(
            litryn_content_realization_items(litryn_document_realization(document.result)), fonts,
            &hb);
        litryn_text_layout_frames frames = {.publishing = graph.result};
        q.frames = &frames;
        q.page_extent = 0;
        q.composition = &policy;
        q.ids = &ids;
        q.reuse = store;
        q.verify_reuse = true;
        const litryn_edit_range changed = {edits[t].paragraph, edits[t].paragraph + 1, 1};
        plan_inputs(&q, t + 1, edits[t].local ? &changed : NULL);
        /* From the third layout on each stops after its first page and is completed from its
         * continuation, which reads the flow and lines the store keeps for the next layout. */
        const bool stopped = t >= 2;
        q.exact_pages = stopped ? 1 : 0;
        q.keep_continuation = stopped;
        litryn_text_layout_report warm = {0};
        if (t == 1)
        {
            /* Every allocation failing in turn, from a store and flow that followed the text
             * before it; past the last one the layout is made, from that flow. */
            litryn_text_layout_request was = q;
            fixture g;
            CHECK(create(&g, edits[0].text, 0));
            litryn_publishing_report before_graph;
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), g.source, source_id,
                                                    g.authored, NULL, NULL,
                                                    &before_graph) == LITRYN_OK &&
                  before_graph.result);
            litryn_document_request bq = document_request(&g);
            bq.document.publishing = before_graph.result;
            litryn_document_report before;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &bq, &before) == LITRYN_OK &&
                  before.result);
            litryn_text_layout_frames before_frames = {.publishing = before_graph.result};
            was.frames = &before_frames;
            was.items =
                litryn_content_realization_items(litryn_document_realization(before.result));
            plan_inputs(&was, 1, NULL);
            litryn_result made = LITRYN_ERROR_OUT_OF_MEMORY;
            for (size_t site = 1; made != LITRYN_OK; ++site)
            {
                flow_sites = site - 1;
                litryn_text_layout_report again = {0};
                CHECK(litryn_text_layout(test_allocator_make(&a), &was, &again) == LITRYN_OK &&
                      again.display);
                litryn_text_display_destroy(again.display);
                a.fail_on_attempt = a.attempts + site;
                made = litryn_text_layout(test_allocator_make(&a), &q, &warm);
                a.fail_on_attempt = 0;
                CHECK(made == LITRYN_OK ||
                      (made == LITRYN_ERROR_OUT_OF_MEMORY && !warm.display && !a.metadata_error));
            }
            CHECK(flow_sites > 0);
            litryn_document_destroy(before.result);
            litryn_document_report_release(&before);
            litryn_publishing_report_destroy(&before_graph);
            destroy(&g);
        }
        else
        {
            CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK);
        }
        CHECK(warm.display && warm.copied_paragraphs >= edits[t].copied);
        CHECK(warm.splice ==
              (edits[t].local ? LITRYN_PARAGRAPH_SPLICE_TAKEN : LITRYN_PARAGRAPH_SPLICE_NONE));
        CHECK(warm.work.stage[LITRYN_STAGE_PAGINATION].made == edits[t].sought &&
              warm.work.stage[LITRYN_STAGE_PAGINATION].walked == edits[t].columns);
        q.exact_pages = 0;
        q.keep_continuation = false;
        if (stopped)
        {
            litryn_text_layout_report completed = {0};
            CHECK(warm.continuation &&
                  litryn_text_layout_continue(test_allocator_make(&a), warm.continuation, &q,
                                              &completed) == LITRYN_OK &&
                  completed.display);
            litryn_text_layout_continuation_destroy(warm.continuation);
            litryn_text_display_destroy(warm.display);
            warm.display = completed.display;
        }
        q.reuse = NULL;
        plan_inputs(&q, 0, NULL);
        litryn_text_layout_report cold = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
        bool equal = false;
        CHECK(litryn_text_display_equal(warm.display, cold.display, &equal) == LITRYN_OK && equal);
        litryn_text_display_destroy(warm.display);
        litryn_text_display_destroy(cold.display);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    litryn_paragraph_reuse_destroy(store);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf("PASS flow by plan: a paragraph-local edit looks for the lines of the columns it "
           "reaches alone (through %zu allocation failures), and an edit that moves later "
           "paragraphs for each column's, each equal to a cold layout\n",
           flow_sites);
    return true;
}

/* A paragraph an edit moves inside its region keeps its plan, which says how it is set and not
 * where it stands: a line more in the first of eight short paragraphs in one tall frame moves every
 * later one by a line. */
static bool plan_reuse_moved_lines(unsigned flags)
{
    const bool scaling = (flags & 1u) != 0;
#define MOVED_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",space-before:0pt," \
    "space-after:6pt)\n\\document(style:basic)\n" \
    "\\page(p1,width:4in,height:8in,bleed:0in){\n" \
    "  \\frame(f1,x:1in,y:1in,width:2in,height:6in,inset:0in,gutter:0in)\n}\n" \
    "\\story(s,through:[f1]){"
#define MOVED_REST \
    "Two.\n\nThree, a little longer.\n\nFour.\n\nFive, a little longer.\n\nSix.\n\nSeven.\n\n" \
    "Eight.}"
    static const char *const texts[] = {
        MOVED_HEAD "One.\n\n" MOVED_REST,
        MOVED_HEAD "Ones.\n\n" MOVED_REST,
        MOVED_HEAD "One, and then words enough for a line more.\n\n" MOVED_REST,
    };
#undef MOVED_REST
#undef MOVED_HEAD
    test_allocator_state fa = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fa, &fonts, 0));
    test_allocator_state a = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&a), &store) == LITRYN_OK);
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.present = policy.optimized = policy.justify = true;
    litryn_composition_settle(&policy);
    if (scaling)
    {
        policy.glyph_scaling[LITRYN_RANGE_MAX] = 1010000;
        policy.glyph_scaling[LITRYN_RANGE_MIN] = 990000;
    }
    if (flags & 2u)
    {
        policy.letter_spacing[LITRYN_RANGE_MAX] = 80;
        policy.letter_spacing[LITRYN_RANGE_MIN] = -40;
    }
    const void *plans[8] = {0};
    const void *bodies[8] = {0};
    size_t moved = 0;
    for (size_t t = 0; t < 3; ++t)
    {
        fixture f;
        CHECK(create(&f, texts[t], 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_document_request dq = document_request(&f);
        dq.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
              document.result);
        litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
        litryn_text_layout_request q = layout_input(
            litryn_content_realization_items(litryn_document_realization(document.result)), fonts,
            &hb);
        litryn_text_layout_frames frames = {.publishing = graph.result};
        q.frames = &frames;
        q.page_extent = 0;
        q.composition = &policy;
        q.reuse = store;
        q.verify_reuse = t == 1;
        const litryn_edit_range changed = {0, 1, 1};
        plan_inputs(&q, t + 1, t ? &changed : NULL);
        litryn_text_layout_report warm = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &warm) == LITRYN_OK && warm.display);
        if (t < 2)
        {
            if (t)
            {
                CHECK(warm.kept_spacing_ranges && warm.kept_spacing_lines >= 7);
                CHECK(warm.held_selection_lines <= warm.kept_spacing_lines &&
                      warm.kept_spacing_lines == warm.copied_lines);
                if (scaling)
                {
                    CHECK(warm.expansion_selected_lines <= 1);
                    CHECK(warm.kept_expansion_ranges == warm.kept_spacing_ranges &&
                          warm.kept_expansion_lines == warm.kept_spacing_lines);
                }
                if (flags & 2u)
                {
                    CHECK(warm.kept_tracking_ranges == warm.kept_spacing_ranges &&
                          warm.kept_tracking_lines == warm.kept_spacing_lines);
                }
            }
            for (size_t i = 0; i < 8; ++i)
            {
                size_t references = 0;
                plans[i] = litryn_paragraph_reuse_plan(store, i, &references);
                bodies[i] = litryn_paragraph_reuse_body(store, i, &references);
                CHECK(plans[i] && bodies[i] && references == 1);
            }
        }
        else
        {
            CHECK(warm.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && warm.splice_count > 1);
            for (size_t i = 1; i < warm.splice_count; ++i)
            {
                size_t references = 0;
                const void *now = litryn_paragraph_reuse_plan(store, i, &references);
                CHECK(now && now == plans[i] && references == 1);
                CHECK(litryn_paragraph_reuse_body(store, i, &references) == bodies[i] &&
                      references == 1);
                ++moved;
            }
        }
        q.reuse = NULL;
        plan_inputs(&q, 0, NULL);
        litryn_text_layout_report cold = {0};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &cold) == LITRYN_OK && cold.display);
        bool equal = false;
        CHECK(litryn_text_display_equal(warm.display, cold.display, &equal) == LITRYN_OK && equal);
        litryn_text_display_destroy(warm.display);
        litryn_text_display_destroy(cold.display);
        litryn_document_destroy(document.result);
        litryn_document_report_release(&document);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    litryn_paragraph_reuse_destroy(store);
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error && !fa.live_count && !fa.metadata_error);
    printf("PASS moved lines: %zu paragraphs moved by a line inside their frame each hold the "
           "plan they had, equal to a cold layout\n",
           moved);
    return true;
}
#endif
#endif
