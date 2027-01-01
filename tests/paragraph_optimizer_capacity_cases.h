/* Bounded search over the seeded corpus: width retirement, certified vertical metrics
 * and stable-measure merging must select exactly the lines of the reference build and
 * of complete traversal. */
#include "paragraph_optimizer_shards.h"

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
    *out = (litryn_paragraph_vertical_certificate){.certified = true,
                                                   .vertical = {.above = 12 + v->lie, .below = 8}};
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
    size_t shorts[2]; /* Lines refused unseen as too short, justified and start-aligned. */
    size_t oracle_checks, oracle_failures, oracle_overstated, oracle_patches, oracle_fast_lines,
        oracle_mismatches, oracle_short_lines, incoming_spaces, fallback_spacing,
        incoming_end_spaces;
    size_t uniform_edges, uniform_reference, unequal_materialized, unequal_reference;
    size_t zoned; /* Cases whose reference lines a hyphenate zone moves. */
} capacity_totals;

/* The adjustment resources a case composes with: none; glyph scaling; letter spacing; negative
 * fixed tracking (a tenth of an em of glyphs an em wide); desired word and letter spacing; and all
 * of them at once. Each keeps width retirement on, so each must select the reference's lines. */
enum
{
    CAPACITY_PLAIN,
    CAPACITY_SCALING,
    CAPACITY_LETTERS,
    CAPACITY_TRACKING,
    CAPACITY_DESIRED,
    CAPACITY_ALL,
    CAPACITY_RESOURCES
};

/* Each paragraph of text in a \format setting fixed letter spacing, at a size where a glyph is
 * one em and the tracking a tenth of it. */
/* The exchange corpus (capacity_exchange): capacities at the edge of what the exchange inequality
 * allows, so each of its terms decides some midpoint or discharge. */
static bool capacity_adversarial;
/* The bounded search runs the retirement oracle (litryn_paragraph_interactive_options). */
static bool capacity_oracle;
/* Unsafe concatenation over one hyphenated word's left part, which widens that hyphen's LEFT
 * patch back over the space before the word: lines start inside it. */
static bool capacity_patches;

/* Positive fixed tracking instead of negative, where a piece's span adds width. */
static bool capacity_positive;
/* Every case's hyphenate limit (litryn_paragraph_scoring.hyphenate_limit); zero for none. */
static litryn_u32 capacity_hyphen_limit;
/* Every case's hyphenate zone (litryn_paragraph_scoring.hyphenate_zone), in the case's units of
 * advance; zero for none. */
static int64_t capacity_hyphen_zone;
/* The paragraph's direction: Latin set right to left is embedded a level above it. */
static litryn_typesetting_direction capacity_direction = LITRYN_TYPESETTING_LTR;
/* A justified case justifies its last lines too (`full-justify`). */
static bool capacity_justify_last;
/* Two of three words join the next with a hyphen of their own: the line that breaks there keeps
 * its last cluster, as after an ideograph or a space of code. */
static bool capacity_joined;
/* Every case's advances are signed (-30 to 30 by position): the widths of a line's parts do not add
 * up to its own, so no start retires and the window of lines bounds the search. */
static bool capacity_backward;
/* Words every case's text has beyond its own 6 to 25: longer paragraphs cross more regions. */
static size_t capacity_extra_words;

static void capacity_tracked(const char *text, char *out, size_t size)
{
    const char *open = capacity_positive ? "\\format(font-size: 100em, tracking: 0.3em){"
                                         : "\\format(font-size: 100em, tracking: -0.1em){";
    const size_t open_size = strlen(open) + 1;
    size_t at = 0;
    at += (size_t)snprintf(out + at, size - at, "%s", open);
    for (const char *c = text; *c && at + open_size + 4 < size; ++c)
    {
        if (c[0] == '\n' && c[1] == '\n')
        {
            at += (size_t)snprintf(out + at, size - at, "}\n\n%s", open);
            ++c;
            continue;
        }
        out[at++] = *c;
    }
    snprintf(out + at, size - at, "}");
}

static bool capacity_same(const litryn_paragraph_optimizer_view *a,
                          const litryn_paragraph_optimizer_view *z)
{
    CHECK(value_fingerprint(a) == value_fingerprint(z) && a->line_count == z->line_count);
    for (size_t i = 0; i < a->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line read_x =
            litryn_paragraph_optimizer_line_at(a->result, i);
        const litryn_paragraph_optimizer_line *x = &read_x;
        const litryn_paragraph_optimizer_line read_y =
            litryn_paragraph_optimizer_line_at(z->result, i);
        const litryn_paragraph_optimizer_line *y = &read_y;
        CHECK(x->selected.logical_start == y->selected.logical_start &&
              x->selected.consumed_boundary == y->selected.consumed_boundary &&
              x->selected.source == y->selected.source &&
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
    const size_t words = 6 + capacity_next(seed) % 20 + capacity_extra_words;
    const bool paragraphs = !hyphens && capacity_next(seed) % 3 == 0;
    size_t at = 0;
    size_t count = 1;
    for (size_t w = 0; w < words; ++w)
    {
        if (w)
        {
            const bool split = paragraphs && capacity_next(seed) % 9 == 0 && w + 1 < words;
            text[at++] = split ? '\n' : capacity_joined && capacity_next(seed) % 3 ? '-' : ' ';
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
                          unsigned measures, unsigned resources, capacity_totals *totals)
{
    char text[1024];
    char tracked_text[4096];
    language l = {0};
    const bool tall = measures == 2 && seed % 2;
    const size_t paragraphs = capacity_text(&seed, hyphens, tall, text, &l);
    const bool tracked = resources == CAPACITY_TRACKING || resources == CAPACITY_ALL;
    const int64_t scale = tracked ? 10 : 1;
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5, .upem = tracked ? 10 : 0};
    /* Advances from 1 to 30 design units by position where a resource is on and the kind odd:
     * narrow spaces beside wide letters, where only the checked exchange inequality keeps
     * retirement exact. */
    b.seed = capacity_backward || (resources != CAPACITY_PLAIN && kind % 2) ? seed | 1u : 0;
    b.positive_seed = !capacity_backward;
    capacity_positive = capacity_patches && seed / 11 % 2;
    if (capacity_patches && l.count)
    {
        /* LEFT: from the word's start, or a few bytes before it, to its break; RIGHT: from its
         * break over the word's end and the space after it, so an incoming patch holds spaces. */
        const size_t word = seed % l.count, reach = seed / 7 % 3 * 3;
        if (seed / 3 % 2)
        {
            b.concat_unsafe_start = l.words[word] > reach ? l.words[word] - reach : 0;
            b.concat_unsafe_end = l.boundaries[word];
        }
        else
        {
            b.concat_unsafe_start = l.boundaries[word];
            b.concat_unsafe_end = l.words[word] + l.lengths[word] + 2 + reach;
        }
    }
    if (tracked)
    {
        capacity_tracked(text, tracked_text, sizeof(tracked_text));
    }
    CHECK(prepare(&s, tracked ? tracked_text : text, 0, &b, capacity_direction));
    CHECK(hyphenate(&s, &l));
    spacing p = {.stretch = scale * (int64_t)(capacity_next(&seed) % 30)};
    p.shrink = scale * (int64_t)(capacity_next(&seed) % (capacity_adversarial ? 31 : 10));
    int64_t width = scale * (20 + (int64_t)(capacity_next(&seed) % 110));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, width);
    q.scoring.hyphenate_limit = capacity_hyphen_limit;
    q.scoring.hyphenate_zone = scale * capacity_hyphen_zone;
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
    /* Every fourth case takes capacities no face has, a glyph shrinking by most of its width or a
     * pair beside a space by several letters': there a joined line can be narrower than its
     * parts, which the midpoint and discharge checks must see. */
    const bool extreme = capacity_adversarial || seed % 4 == 3;
    expansion_policy scaling = {.stretch = 50000 + seed % 4 * 50000,
                                .shrink = capacity_adversarial       ? 500000 + seed % 5 * 100000
                                          : extreme && seed % 8 == 7 ? 900000
                                                                     : 30000 + seed % 5 * 40000};
    tracking_test_policy letters = {.stretch = scale * (1 + seed % 3),
                                    .shrink = scale * (seed % 3),
                                    .space_shrink = extreme ? scale * 40 : 0};
    static const litryn_desired_spacing desired[] = {
        {-20, 0}, {30, 0}, {0, 2}, {10, -1}, {-30, -1}};
    static const litryn_desired_spacing edge_desired[] = {
        {-90, 0}, {-100, 0}, {-60, 6}, {40, -1}, {-95, -1}};
    /* Glyph scaling and letter spacing adjust justified lines only. */
    if ((resources == CAPACITY_SCALING || resources == CAPACITY_ALL) && !start_aligned)
    {
        q.expansion_policy = expand_policy;
        q.expansion_user = &scaling;
        options.expansion_intrinsic = expand_intrinsic;
        options.expansion_intrinsic_user = &scaling;
    }
    if ((resources == CAPACITY_LETTERS || resources == CAPACITY_ALL) && !start_aligned)
    {
        q.tracking_policy = track_policy;
        q.tracking_user = &letters;
        options.tracking_intrinsic = track_intrinsic;
        options.tracking_intrinsic_user = &letters;
    }
    if (resources == CAPACITY_DESIRED || resources == CAPACITY_ALL)
    {
        q.desired = desired_runs;
        q.desired_user = (void *)&(capacity_adversarial ? edge_desired : desired)[seed % 5];
    }
    q.justify_last = capacity_justify_last && !start_aligned;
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
                .measure = measures == 1 ? width : 25 + (int64_t)(capacity_next(&seed) % 90)};
            regions[i].extent = 25 + (int64_t)(capacity_next(&seed) % 150);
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
        cleanup(&s);
        return true;
    }
    litryn_paragraph_optimizer_report reference;
    litryn_paragraph_optimizer_report bounded;
    litryn_paragraph_optimizer_report complete;
    litryn_paragraph_interactive_options traversal = options;
    traversal.complete_traversal = true;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &reference) == LITRYN_OK);
    if (q.scoring.hyphenate_zone && reference.result)
    {
        /* Whether the zone moves this case's lines: the reference build without it. */
        litryn_paragraph_optimizer_request open = q;
        open.scoring.hyphenate_zone = 0;
        litryn_paragraph_optimizer_report unzoned;
        litryn_paragraph_optimizer_view zv, uv;
        CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &open, &unzoned) ==
              LITRYN_OK);
        if (unzoned.result)
        {
            CHECK(litryn_paragraph_optimizer_get(reference.result, &zv) == LITRYN_OK &&
                  litryn_paragraph_optimizer_get(unzoned.result, &uv) == LITRYN_OK);
            bool same = zv.line_count == uv.line_count;
            for (size_t i = 0; same && i < zv.line_count; ++i)
                same =
                    litryn_paragraph_optimizer_line_at(zv.result, i).selected.consumed_boundary ==
                    litryn_paragraph_optimizer_line_at(uv.result, i).selected.consumed_boundary;
            totals->zoned += !same;
            litryn_paragraph_optimizer_destroy(unzoned.result);
        }
    }
    litryn_paragraph_interactive_options checked = options;
    checked.retirement_oracle = capacity_oracle;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &checked,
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
            fprintf(stderr,
                    "capacity corpus kind=%u hyphens=%d start=%d measures=%u "
                    "resources=%u: %s\n",
                    kind, hyphens, start_aligned, measures, resources, text);
            return false;
        }
        /* Independent complete-path objective, where small enough to enumerate; it composes no
         * desired spacing. */
        if (paragraphs == 1 && kind % 3 != 2 && kind != 3 && bounded.work.candidates < 12 &&
            !q.desired)
        {
            CHECK(exhaustive(&s, &q, &bv));
            ++totals->exhaustive;
        }
        if (paragraphs == 1 && kind % 3 != 2 && resources == CAPACITY_PLAIN)
        {
            /* Warm selected-plan reuse equals the cold reference. */
            CHECK(quality_reuse(&q, &options, &rv));
            ++totals->reused;
        }
        totals->retired += bounded.interactive.width_retired_groups;
        totals->oracle_checks += bounded.interactive.retirement_oracle_checks;
        totals->oracle_failures += bounded.interactive.retirement_oracle_failures;
        totals->oracle_overstated += bounded.interactive.retirement_oracle_overstated;
        totals->oracle_patches += bounded.interactive.retirement_oracle_patches;
        totals->oracle_fast_lines += bounded.interactive.retirement_oracle_fast_lines;
        totals->oracle_mismatches += bounded.interactive.retirement_oracle_mismatches;
        totals->oracle_short_lines += bounded.interactive.retirement_oracle_short_lines;
        totals->incoming_spaces += bounded.interactive.incoming_prefix_space_queries;
        totals->incoming_end_spaces += bounded.interactive.incoming_end_spaces;
        totals->fallback_spacing += bounded.interactive.compact_prefix_fallback_spacing;
        if (bounded.interactive.retirement_oracle_failures ||
            bounded.interactive.retirement_oracle_overstated ||
            bounded.interactive.retirement_oracle_mismatches)
        {
            fprintf(stderr,
                    "retirement oracle seed=%u kind=%u hyphens=%d start=%d resources=%u: "
                    "failures=%zu overstated=%zu mismatches=%zu\n",
                    (unsigned)seed, kind, hyphens, start_aligned, resources,
                    bounded.interactive.retirement_oracle_failures,
                    bounded.interactive.retirement_oracle_overstated,
                    bounded.interactive.retirement_oracle_mismatches);
        }
        totals->skipped += bounded.interactive.width_skipped_edges;
        totals->shorts[start_aligned] += bounded.interactive.short_skipped_edges;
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
    }
    litryn_paragraph_optimizer_destroy(reference.result);
    litryn_paragraph_optimizer_destroy(bounded.result);
    litryn_paragraph_optimizer_destroy(complete.result);
    cleanup(&s);
    return true;
}

/* A suppressed space whose letter spacing outweighs it: "aaaaaaa" overflows a 60-unit measure,
 * yet with the pairs either side of the next space shrinking by 40 each, "aaaaaaa b" fits. The
 * break after "aaaaaaa" is no midpoint, so the line from the start stays active and the bounded
 * search selects the reference's lines, the first ending after "b" with no overflow. */
/* The last join case's midpoints whose retirements were withdrawn. */
static size_t capacity_join_unreached;

static bool capacity_join_case(const char *text, int64_t width, int64_t letter_shrink,
                               int64_t space_shrink, litryn_paragraph_optimizer_view *out,
                               litryn_paragraph_optimizer_report *kept)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &l));
    spacing p = {.stretch = 5, .shrink = 0};
    tracking_test_policy letters = {
        .stretch = 1, .shrink = letter_shrink, .space_shrink = space_shrink};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, width);
    q.tracking_policy = track_policy;
    q.tracking_user = &letters;
    const litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                          .spacing_intrinsic_user = &p,
                                                          .tracking_intrinsic = track_intrinsic,
                                                          .tracking_intrinsic_user = &letters};
    litryn_paragraph_optimizer_report reference;
    litryn_paragraph_optimizer_report bounded;
    litryn_paragraph_optimizer_view rv;
    litryn_paragraph_optimizer_view bv;
    CHECK(optimize(&q, &reference, &rv));
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                       &bounded) == LITRYN_OK &&
          bounded.result);
    CHECK(litryn_paragraph_optimizer_get(bounded.result, &bv) == LITRYN_OK);
    capacity_join_unreached = bounded.interactive.width_unreached_midpoints;
    CHECK(capacity_same(&rv, &bv));
    *out = rv;
    *kept = reference;
    litryn_paragraph_optimizer_destroy(bounded.result);
    cleanup(&s);
    return true;
}

/* Two joins a line's capacities can outweigh. First a suppressed space whose letter spacing
 * outweighs it: "aaaaaaa" overflows a 60-unit measure, yet with the pairs either side of the
 * next space shrinking by 40 each, "aaaaaaa b" fits. The break after "aaaaaaa" is no midpoint,
 * so the line from the start stays active. Then a midpoint's own line narrower than nothing:
 * "a a a a" overflows, yet "bbbbbbbbbb", whose pairs shrink by 15 each, takes back more than it
 * adds, so a line running on past the midpoint fits. Tolerance pass 1 refuses the overfull line
 * to that midpoint, which nothing else reaches: the retirement is withdrawn (with a midpoint
 * reached, its edge could not discharge the exchange and the segment would restart complete).
 * Both select the reference's lines. */
static bool capacity_join_bound(void)
{
    litryn_paragraph_optimizer_view v;
    litryn_paragraph_optimizer_report r;
    CHECK(capacity_join_case("aaaaaaa b cccc", 60, 0, 40, &v, &r));
    CHECK(v.line_count == 2 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 10 &&
          !litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow);
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(capacity_join_case("a a a a a bbbbbbbbbb cc", 60, 15, 1, &v, &r));
    CHECK(v.line_count == 3 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 6 &&
          litryn_paragraph_optimizer_paragraph_at(v.result, 0).pass == 1 &&
          capacity_join_unreached);
    litryn_paragraph_optimizer_destroy(r.result);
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
    CHECK(hyphenate(&s, &l));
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
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
    q.flow = &flow;
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p};
    test_allocator_state memory = {0};
    litryn_paragraph_optimizer_report r;
    memset(&r, 0x5a, sizeof(r));
    q.reuse_verify = true;
    const litryn_paragraph_optimizer_report untouched = r;
    CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q, &options,
                                                       &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&r, &untouched, sizeof(r)) && !memory.live_count && !memory.metadata_error);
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
    CHECK(hyphenate(&s, &l));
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
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = mode ? &flow : NULL;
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
    cleanup(&s);
    return true;
}

/* A justified paragraph whose words are joined by hyphens alone, with each resource: every break
 * keeps its line's last cluster, and what a longer line gains there is nothing or less than nothing
 * (glyph scaling's rounding, the pair a letter spacing closes, fixed tracking below zero). Its
 * overfull starts retire all the same: the search takes a bounded number of lines per break and
 * selects the complete traversal's. */
static bool capacity_joined_cost(void)
{
    capacity_joined = true;
    capacity_extra_words = 150;
    char text[2048];
    language l = {0};
    litryn_u32 seed = 7;
    capacity_text(&seed, false, false, text, &l);
    capacity_joined = false;
    capacity_extra_words = 0;
    for (char *c = text; *c; ++c)
        *c = *c == ' ' || *c == '\n' ? '-' : *c;
    /* Its last line is wider than the margins the exchange keeps for rounding, as in any face. */
    strcat(text, "abab");
    for (unsigned resources = CAPACITY_PLAIN; resources < CAPACITY_DESIRED; ++resources)
    {
        const bool tracked = resources == CAPACITY_TRACKING;
        const int64_t scale = tracked ? 10 : 1;
        char set[8192];
        snprintf(set, sizeof(set), "%s", text);
        if (tracked)
            capacity_tracked(text, set, sizeof(set));
        setup s = {0};
        backend b = {.upem = tracked ? 10 : 0};
        CHECK(prepare(&s, set, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        spacing p = {.stretch = 4 * scale, .shrink = 3 * scale};
        expansion_policy scaling = {.stretch = 20000, .shrink = 20000};
        tracking_test_policy letters = {.stretch = 1, .shrink = 1};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 200 * scale);
        litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p};
        if (resources == CAPACITY_SCALING)
        {
            q.expansion_policy = expand_policy;
            q.expansion_user = &scaling;
            o.expansion_intrinsic = expand_intrinsic;
            o.expansion_intrinsic_user = &scaling;
        }
        if (resources == CAPACITY_LETTERS)
        {
            q.tracking_policy = track_policy;
            q.tracking_user = &letters;
            o.tracking_intrinsic = track_intrinsic;
            o.tracking_intrinsic_user = &letters;
        }
        litryn_paragraph_interactive_options all = o;
        all.complete_traversal = true;
        litryn_paragraph_optimizer_report bounded, complete;
        litryn_paragraph_optimizer_view bv, cv;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &bounded) == LITRYN_OK &&
              litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &all,
                                                           &complete) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_get(bounded.result, &bv) == LITRYN_OK &&
              litryn_paragraph_optimizer_get(complete.result, &cv) == LITRYN_OK &&
              capacity_same(&bv, &cv));
        printf("joined words, resources %u: %zu breaks, %zu edges, %zu complete, %zu retired, "
               "%zu restarts\n",
               resources, bounded.work.candidates, bounded.work.edges, complete.work.edges,
               bounded.interactive.width_retired_groups, bounded.interactive.width_restarts);
        CHECK(!bounded.interactive.width_restarts &&
              bounded.interactive.width_retired_groups * 2 > bounded.work.candidates &&
              bounded.work.edges * 4 < complete.work.edges);
        litryn_paragraph_optimizer_destroy(bounded.result);
        litryn_paragraph_optimizer_destroy(complete.result);
        cleanup(&s);
    }
    return true;
}

/* Each exchange term at its edge: narrow spaces beside wide letters (advances 1 to 30 by
 * position) shrinking up to their whole width, glyph scaling of half to nine tenths, fixed
 * tracking at its least (-0.1em), desired spacing near minus a space; uniform and unequal measures,
 * justified and start-aligned, each resource alone and all at once. Every case selects the
 * reference's lines; a midpoint or discharge term left out lets retirement drop a better line.
 * Every other round joins most words by hyphens. */
static bool capacity_exchange(void)
{
    CHECK(capacity_joined_cost());
    capacity_adversarial = true;
    capacity_totals totals = {0};
    litryn_u32 seed = 20261204u;
    for (unsigned round = 0; round < 12; ++round)
    {
        capacity_joined = round >= 6;
        for (unsigned resources = CAPACITY_SCALING; resources < CAPACITY_RESOURCES; ++resources)
        {
            for (unsigned kind = 0; kind < 6; ++kind)
            {
                for (unsigned style = 0; style < 3; ++style)
                {
                    seed = seed * 1664525u + 1013904223u;
                    const bool ok =
                        capacity_case(seed, kind == 3 ? 1 : kind | 1u, round % 2 == 0, style == 2,
                                      kind % 3 == 2 ? 1 : 0, resources, &totals);
                    if (!ok)
                    {
                        capacity_adversarial = capacity_joined = false;
                        return false;
                    }
                }
            }
        }
    }
    capacity_adversarial = capacity_joined = false;
    printf("capacity exchange: cases=%zu retired=%zu restarts=%zu\n", totals.cases, totals.retired,
           totals.restarts);
    CHECK(totals.retired && totals.restarts);
    totals = (capacity_totals){0};
    capacity_backward = true;
    bool ok = true;
    for (unsigned round = 0; ok && round < 8; ++round)
        for (unsigned resources = 0; ok && resources < CAPACITY_TRACKING; ++resources)
            for (unsigned kind = 0; ok && kind < 6; ++kind)
                for (unsigned style = 0; ok && style < 3; ++style)
                {
                    seed = seed * 1664525u + 1013904223u;
                    ok = capacity_case(seed, kind == 3 ? 1 : kind, round % 2 == 0, style == 2,
                                       kind % 3 == 2 ? 1 : 0, resources, &totals);
                }
    capacity_backward = false;
    printf("signed advances: cases=%zu retired=%zu\n", totals.cases, totals.retired);
    CHECK(ok && !totals.retired);
    return true;
}

/* The discharge by a line starting inside a LEFT patch: unsafe concatenation widens an automatic
 * hyphen's LEFT patch back over the space before its word, so the midpoint's line to that hyphen
 * is composed exactly and the patch replaces its tail in the longer line. Over widths, policies
 * and the resources the discharge counts, the oracle composes each such exchange exactly. */
static bool capacity_patch_discharge(size_t *patches_out)
{
    size_t checks = 0, patches = 0;
    static const char *const texts[] = {"aa bb abcdefgh zz", "a bb ccc abcdefgh zz yy",
                                        "aaaa b abcdefgh zz yy xx w"};
    for (size_t t = 0; t < sizeof(texts) / sizeof(texts[0]); ++t)
    {
        const size_t word = (size_t)(strstr(texts[t], "abcdefgh") - texts[t]);
        for (unsigned kind = 0; kind < 3; kind += 2)
        {
            for (unsigned resources = 0; resources < 3; ++resources)
            {
                setup s = {0};
                backend b = {.concat = true,
                             .patch_advance = 10,
                             .mark_advance = 5,
                             .concat_unsafe_start = word,
                             .concat_unsafe_end = word + 4,
                             .upem = resources == 1 ? 10 : 0};
                language l = {
                    .words = {word}, .lengths = {8}, .boundaries = {word + 4}, .count = 1};
                CHECK(prepare(&s, texts[t], 0, &b, LITRYN_TYPESETTING_AUTO));
                CHECK(hyphenate(&s, &l));
                spacing p = {.stretch = 20, .shrink = resources == 2 ? 9 : 5};
                boundary_policy dp = {.backend = &b, .kind = kind};
                tracking_test_policy letters = {.stretch = 1, .shrink = 2, .space_shrink = 1};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, 75);
                q.discretionary_policy = boundary_ordinary;
                q.discretionary_user = &dp;
                litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                                .spacing_intrinsic_user = &p,
                                                                .discretionary_intrinsic =
                                                                    boundary_intrinsic,
                                                                .discretionary_intrinsic_user = &dp,
                                                                .retirement_oracle = true};
                if (resources == 1)
                {
                    q.tracking_policy = track_policy;
                    q.tracking_user = &letters;
                    options.tracking_intrinsic = track_intrinsic;
                    options.tracking_intrinsic_user = &letters;
                }
                for (int64_t width = 10; width < 200; width += 3)
                {
                    q.max_inline_advance = width * (resources == 1 ? 10 : 1);
                    litryn_paragraph_optimizer_report reference, bounded;
                    litryn_paragraph_optimizer_view rv, bv;
                    CHECK(optimize(&q, &reference, &rv));
                    CHECK(litryn_paragraph_optimizer_build_interactive(
                              litryn_allocator_system(), &q, &options, &bounded) == LITRYN_OK);
                    CHECK(reference.outcome == bounded.outcome);
                    if (bounded.result)
                    {
                        CHECK(litryn_paragraph_optimizer_get(bounded.result, &bv) == LITRYN_OK &&
                              capacity_same(&rv, &bv));
                    }
                    const litryn_paragraph_interactive_work *w = &bounded.interactive;
                    if (w->retirement_oracle_failures || w->retirement_oracle_overstated ||
                        w->retirement_oracle_mismatches)
                    {
                        fprintf(stderr,
                                "patch discharge text=%zu kind=%u resources=%u width=%lld: "
                                "failures=%zu overstated=%zu\n",
                                t, kind, resources, (long long)width, w->retirement_oracle_failures,
                                w->retirement_oracle_overstated);
                        return false;
                    }
                    checks += w->retirement_oracle_checks;
                    patches += w->retirement_oracle_patches;
                    litryn_paragraph_optimizer_destroy(bounded.result);
                    litryn_paragraph_optimizer_destroy(reference.result);
                }
                cleanup(&s);
            }
        }
    }
    printf("retirement oracle patch discharges: checks=%zu patches=%zu\n", checks, patches);
    *patches_out = patches;
    return true;
}

/* Hyphenated text against its paragraph's direction (Latin in a right-to-left paragraph, Hebrew
 * in a left-to-right one) is embedded a level above it, so its hyphens' patches are stored in the
 * run's own direction; and hyphens between two letters set as one cluster, whose patches part it.
 * With unsafe concatenation widening the LEFT or RIGHT patch over a space, spacing certified at
 * both levels or not, and every cluster hanging its own amount at an edge or not, every fast line
 * composed exactly has the exact facts, and the lines are the reference's. */
static bool capacity_embedded_patches(void)
{
    static const char *const texts[] = {
        "aa abcdefgh zz cc abcdefgh dd ee abcdefgh ff gg",
        "\xd7\x90\xd7\x91 \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95 "
        "\xd7\x92\xd7\x93 \xd7\x94\xd7\x95 \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94"
        "\xd7\x95 \xd7\x96\xd7\x97",
        "fi abcfighk zz fi abcfighk dd ee abcfighk ff fi",
        "fi abcfighk zz fi abcfighk dd ee abcfighk ff fi"};
    static const litryn_typesetting_direction directions[] = {
        LITRYN_TYPESETTING_RTL, LITRYN_TYPESETTING_LTR, LITRYN_TYPESETTING_LTR,
        LITRYN_TYPESETTING_RTL};
    static const language latin = {
        .words = {3, 18, 33}, .lengths = {8, 8, 8}, .boundaries = {7, 22, 37}, .count = 3};
    static const language hebrew = {
        .words = {5, 28}, .lengths = {12, 12}, .boundaries = {11, 34}, .count = 2};
    size_t fast = 0, prepared = 0, bidi = 0;
    for (size_t t = 0; t < sizeof(texts) / sizeof(texts[0]); ++t)
    {
        for (unsigned unsafe = 0; unsafe < 3; ++unsafe)
        {
            for (unsigned variant = 0; variant < 16; ++variant)
            {
                /* Spacing certified at both levels or not; letter spacing and desired spacing,
                 * which read each patch's clusters in logical order; and protrusion. */
                const unsigned dependent = variant & 1, resources = variant >> 1;
                const language *l = t == 1 ? &hebrew : &latin;
                setup s = {0};
                backend b = {.concat = true,
                             .patch_advance = 10,
                             .mark_advance = 5,
                             .ligature = {t > 1 ? 'f' : 0, 'i'}};
                if (unsafe == 1)
                {
                    b.concat_unsafe_start = l->words[1] - 3;
                    b.concat_unsafe_end = l->boundaries[1];
                }
                else if (unsafe == 2)
                {
                    b.concat_unsafe_start = l->boundaries[1];
                    b.concat_unsafe_end = l->words[1] + l->lengths[1] + 2;
                }
                language lp = *l;
                CHECK(prepare(&s, texts[t], 0, &b, directions[t]));
                CHECK(hyphenate(&s, &lp));
                spacing p = {.stretch = 20, .shrink = 5};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60);
                if (dependent)
                {
                    q.spacing_policy = level_capacity;
                }
                tracking_test_policy letters = {.stretch = 2, .shrink = 1, .space_shrink = 1};
                static const litryn_desired_spacing desired = {-30, -1};
                if (resources & 1)
                {
                    q.tracking_policy = track_policy;
                    q.tracking_user = &letters;
                }
                if (resources & 2)
                {
                    q.desired = desired_runs;
                    q.desired_user = (void *)&desired;
                }
                q.fitting = resources & 4 ? edge_fitting : NULL;
                const litryn_paragraph_interactive_options options = {
                    .spacing_intrinsic = dependent ? level_intrinsic : intrinsic,
                    .spacing_intrinsic_user = &p,
                    .discretionary_intrinsic = certify_bounded,
                    .discretionary_intrinsic_user = &b,
                    .tracking_intrinsic = resources & 1 ? track_intrinsic : NULL,
                    .tracking_intrinsic_user = &letters,
                    .fitting_intrinsic = resources & 4 ? edge_intrinsic : NULL,
                    .retirement_oracle = true};
                for (int64_t width = 20; width <= 140; width += 4)
                {
                    q.max_inline_advance = width;
                    litryn_paragraph_optimizer_report reference, bounded;
                    litryn_paragraph_optimizer_view rv, bv;
                    CHECK(optimize(&q, &reference, &rv));
                    CHECK(litryn_paragraph_optimizer_build_interactive(
                              litryn_allocator_system(), &q, &options, &bounded) == LITRYN_OK &&
                          bounded.result);
                    CHECK(litryn_paragraph_optimizer_get(bounded.result, &bv) == LITRYN_OK);
                    const litryn_paragraph_interactive_work *w = &bounded.interactive;
                    if (!capacity_same(&rv, &bv) || w->retirement_oracle_failures ||
                        w->retirement_oracle_overstated || w->retirement_oracle_mismatches)
                    {
                        fprintf(stderr,
                                "embedded patches text=%zu unsafe=%u variant=%u width=%lld: "
                                "failures=%zu overstated=%zu mismatches=%zu\n",
                                t, unsafe, variant, (long long)width, w->retirement_oracle_failures,
                                w->retirement_oracle_overstated, w->retirement_oracle_mismatches);
                        return false;
                    }
                    fast += w->retirement_oracle_fast_lines;
                    prepared += w->compact_prefix_prepared_edges + w->prepared_reuse_edges;
                    bidi += w->compact_prefix_fallback_bidi;
                    litryn_paragraph_optimizer_destroy(bounded.result);
                    litryn_paragraph_optimizer_destroy(reference.result);
                }
                cleanup(&s);
            }
        }
    }
    printf("retirement oracle embedded patches: fast=%zu prepared=%zu bidi-fallback=%zu\n", fast,
           prepared, bidi);
    CHECK(fast && prepared);
    return true;
}

/* Patches at a level of their own (PARAGRAPH_OPTIMIZATION "Embedded levels"): an authored break (a
 * soft hyphen) whose LEFT patch, widened over the space before its word, holds a space at an
 * embedded level, Latin set right to left and Hebrew left to right; Hebrew set right to left, whose
 * patches are stored in their own odd level's direction and joined by letter and desired spacing on
 * the prepared route; and patches widened towards a level change, which ends them (Latin words in a
 * right-to-left paragraph of Hebrew, Hebrew words in a left-to-right one of Latin). Letter spacing
 * reads each pair's clusters (their bytes, level and direction) and hanging punctuation the cluster
 * at each side of a line, so a patch read in the wrong order or at the wrong level changes facts
 * that the retirement oracle, the final replay and the reference compare. */
typedef struct capacity_level_text
{
    const char *text;
    litryn_typesetting_direction direction;
    language hyphens;
    size_t word, boundary, end; /* The widened word: its start, its break and its end. */
} capacity_level_text;

static bool capacity_level_patches(void)
{
    static const capacity_level_text texts[] = {
        {"aa abc\xc2\xad"
         "defgh zz cc abc\xc2\xad"
         "defgh dd ee abc\xc2\xad"
         "defgh ff gg",
         LITRYN_TYPESETTING_RTL,
         {.count = 0},
         20,
         25,
         30},
        {"\xd7\x90\xd7\x91 \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95 "
         "\xd7\x92\xd7\x93 \xd7\x94\xd7\x95 \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94"
         "\xd7\x95 \xd7\x96\xd7\x97",
         LITRYN_TYPESETTING_RTL,
         {.words = {5, 28}, .lengths = {12, 12}, .boundaries = {11, 34}, .count = 2},
         28,
         34,
         40},
        {"\xd7\x90\xd7\x91 \xd7\x92\xd7\x93 abcdefgh \xd7\x94\xd7\x95 abcdefgh \xd7\x96\xd7\x97",
         LITRYN_TYPESETTING_RTL,
         {.words = {10, 24}, .lengths = {8, 8}, .boundaries = {14, 28}, .count = 2},
         24,
         28,
         32},
        {"aa bb \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95 cc "
         "\xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95 dd",
         LITRYN_TYPESETTING_LTR,
         {.words = {6, 22}, .lengths = {12, 12}, .boundaries = {12, 28}, .count = 2},
         22,
         28,
         34},
        {"\xd7\x90\xd7\x91 \xd7\x90\xd7\x91\xd7\x92\xc2\xad\xd7\x93\xd7\x94\xd7\x95 "
         "\xd7\x92\xd7\x93 \xd7\x94\xd7\x95 \xd7\x90\xd7\x91\xd7\x92\xc2\xad\xd7\x93\xd7\x94"
         "\xd7\x95 \xd7\x96\xd7\x97",
         LITRYN_TYPESETTING_LTR,
         {.count = 0},
         30,
         38,
         44}};
    size_t fast = 0, prepared = 0, tracked = 0, exact = 0;
    for (size_t t = 0; t < sizeof(texts) / sizeof(texts[0]); ++t)
    {
        for (unsigned unsafe = 0; unsafe < 3; ++unsafe)
        {
            for (unsigned variant = 0; variant < 16; ++variant)
            {
                const unsigned dependent = variant & 1, resources = variant >> 1;
                const capacity_level_text *x = &texts[t];
                setup s = {0};
                backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
                if (unsafe == 1)
                {
                    b.concat_unsafe_start = x->word - 3;
                    b.concat_unsafe_end = x->boundary;
                }
                else if (unsafe == 2)
                {
                    b.concat_unsafe_start = x->boundary;
                    b.concat_unsafe_end = x->end + 2;
                }
                language l = x->hyphens;
                CHECK(prepare(&s, x->text, 0, &b, x->direction));
                CHECK(hyphenate(&s, &l));
                spacing p = {.stretch = 20, .shrink = 5};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60);
                if (dependent)
                {
                    q.spacing_policy = level_capacity;
                }
                tracking_test_policy letters = {
                    .stretch = 2, .shrink = 1, .space_shrink = 1, .geometry_dependent = true};
                static const litryn_desired_spacing desired = {-30, -1};
                if (resources & 1)
                {
                    q.tracking_policy = track_policy;
                    q.tracking_user = &letters;
                }
                if (resources & 2)
                {
                    q.desired = desired_runs;
                    q.desired_user = (void *)&desired;
                }
                q.fitting = resources & 4 ? edge_fitting : NULL;
                const litryn_paragraph_interactive_options options = {
                    .spacing_intrinsic = dependent ? level_intrinsic : intrinsic,
                    .spacing_intrinsic_user = &p,
                    .discretionary_intrinsic = certify_bounded,
                    .discretionary_intrinsic_user = &b,
                    .tracking_intrinsic = resources & 1 ? track_intrinsic : NULL,
                    .tracking_intrinsic_user = &letters,
                    .fitting_intrinsic = resources & 4 ? edge_intrinsic : NULL,
                    .retirement_oracle = true};
                for (int64_t width = 20; width <= 160; width += 4)
                {
                    q.max_inline_advance = width;
                    litryn_paragraph_optimizer_report reference, bounded;
                    litryn_paragraph_optimizer_view rv, bv;
                    CHECK(optimize(&q, &reference, &rv));
                    const litryn_result status = litryn_paragraph_optimizer_build_interactive(
                        litryn_allocator_system(), &q, &options, &bounded);
                    if (status != LITRYN_OK || !bounded.result)
                    {
                        fprintf(stderr,
                                "level patches text=%zu unsafe=%u variant=%u width=%lld: "
                                "status=%d outcome=%d\n",
                                t, unsafe, variant, (long long)width, status,
                                status == LITRYN_OK ? (int)bounded.outcome : -1);
                        return false;
                    }
                    CHECK(litryn_paragraph_optimizer_get(bounded.result, &bv) == LITRYN_OK);
                    const litryn_paragraph_interactive_work *w = &bounded.interactive;
                    if (!capacity_same(&rv, &bv) || w->retirement_oracle_failures ||
                        w->retirement_oracle_overstated || w->retirement_oracle_mismatches)
                    {
                        fprintf(stderr,
                                "level patches text=%zu unsafe=%u variant=%u width=%lld: "
                                "failures=%zu overstated=%zu mismatches=%zu\n",
                                t, unsafe, variant, (long long)width, w->retirement_oracle_failures,
                                w->retirement_oracle_overstated, w->retirement_oracle_mismatches);
                        return false;
                    }
                    fast += w->retirement_oracle_fast_lines;
                    prepared += w->compact_prefix_prepared_edges + w->prepared_reuse_edges;
                    tracked += resources & 1 ? w->tracking_fast_edges : 0;
                    exact += w->exact_edges;
                    litryn_paragraph_optimizer_destroy(bounded.result);
                    litryn_paragraph_optimizer_destroy(reference.result);
                }
                cleanup(&s);
            }
        }
    }
    printf("retirement oracle level patches: fast=%zu prepared=%zu tracked=%zu exact=%zu\n", fast,
           prepared, tracked, exact);
    CHECK(fast && prepared && tracked);
    return true;
}

/* Width retirement's decisions composed exactly (the retirement oracle): over the uniform measure,
 * each resource alone and all at once, plain and at the exchange terms' edges, every exchange a
 * midpoint or a discharge allows holds, and no decision's estimate exceeds the exact gain. */
/* The seed `steps` cases after `seed` (each case advances it once). */
static litryn_u32 capacity_seed_after(litryn_u32 seed, size_t steps)
{
    while (steps--)
        seed = seed * 1664525u + 1013904223u;
    return seed;
}

/* A text of words of both directions, numbers, marks, soft hyphens and isolates, with letters that
 * stand as one cluster, and seldom a tab or spaces that the end of a line keeps. `spaced`: short
 * words, often with several such spaces after them, in an isolate or not, or a soft hyphen before
 * them. */
static void mixed_text(litryn_u32 *seed, char *text, size_t size, bool spaced)
{
    static const char *const latin[] = {"a", "b", "f", "i", "fi", "c", "\xc2\xad"};
    static const char *const hebrew[] = {"\xd7\x90", "\xd7\x91",         "\xd7\x92",
                                         "\xd7\x93", "\xd7\x90\xd7\x91", "\xc2\xad"};
    static const char *const digits[] = {"1", "2", "3", ".4", ",5"};
    static const char *const before[] = {"(", "\"", "-"};
    static const char *const after[] = {".", ",", ")", "?", "-"};
    /* Left-to-right, right-to-left and first-strong isolates, and the end of one. */
    static const char *const isolates[] = {"\xe2\x81\xa6", "\xe2\x81\xa7", "\xe2\x81\xa8"};
    const size_t words = 6 + capacity_next(seed) % 24;
    const unsigned most = capacity_next(seed) % 10; /* How much of it stands against the rest. */
    size_t at = 0;
    unsigned open = 0;
#define PUT(piece) at += (size_t)snprintf(text + at, size - at, "%s", piece)
    for (size_t w = 0; w < words; ++w)
    {
        if (w)
        {
            const unsigned gap = capacity_next(seed) % 40;
            for (unsigned kept = spaced && gap > 19 ? gap % 5 : 0; kept; --kept)
            {
                PUT("\\space()");
            }
            PUT(!gap ? "\\tab()" : gap == 1 ? "\\space()" : gap < 4 ? "\\space()\\space() " : " ");
        }
        if (open < 3 && capacity_next(seed) % (spaced ? 4 : 12) == 0)
        {
            PUT(isolates[capacity_next(seed) % 3]);
            ++open;
        }
        if (capacity_next(seed) % 8 == 0)
        {
            PUT(before[capacity_next(seed) % 3]);
        }
        const size_t parts = capacity_next(seed) % 9 ? 1 : 2;
        for (size_t part = 0; part < parts; ++part)
        {
            const bool number = capacity_next(seed) % 7 == 0;
            const bool left = capacity_next(seed) % 10 < most;
            const size_t length = 1 + capacity_next(seed) % (spaced ? 3 : 6);
            for (size_t i = 0; i < length; ++i)
            {
                const unsigned hyphen = (i || spaced) && i + 1 < length; /* A soft one too. */
                PUT(number ? digits[i ? capacity_next(seed) % 5 : 0]
                    : left ? latin[capacity_next(seed) % (6 + hyphen)]
                           : hebrew[capacity_next(seed) % (5 + hyphen)]);
            }
        }
        if (capacity_next(seed) % 5 == 0)
        {
            PUT(after[capacity_next(seed) % 5]);
        }
        if (open && capacity_next(seed) % 4 == 0)
        {
            for (unsigned kept = spaced ? capacity_next(seed) % 4 : 0; kept; --kept)
            {
                PUT("\\space()");
            }
            PUT("\xe2\x81\xa9");
            --open;
        }
    }
#undef PUT
}

/* Lists of stops that the engine does not set itself. The middle of the text after a tab stands
 * three quarters along the line: that text can pass the line's end before it takes all of the tab's
 * advance. A start stop, a quarter along the line, comes before one that text ends at, the line's
 * end. The first full stop of the text after a tab stands in the line's middle. And that text, or
 * its first full stop, ends 128 units along, past the end of a line that is shorter. */
#define TAB_LIST_LATE_CENTER SIZE_MAX
#define TAB_LIST_START_END (SIZE_MAX - 1)
#define TAB_LIST_DECIMAL (SIZE_MAX - 2)
#define TAB_LIST_FAR_END (SIZE_MAX - 3)
#define TAB_LIST_FAR_DECIMAL (SIZE_MAX - 4)

/* The tabs of a text go by one of the engine's own lists of stops, or by that one, and past it to
 * the multiples of `interval` units (zero: of four spaces). */
static bool set_tab_stops(setup *s, size_t list, uint64_t interval)
{
    uint64_t inch = (uint64_t)LITRYN_LAYOUT_ONE_INCH;
    while (interval && interval % 2 == 0) /* A length is a fraction in its lowest terms. */
    {
        interval /= 2;
        inch /= 2;
    }
    if (list >= TAB_LIST_FAR_DECIMAL)
    {
        static const litryn_tab_stop late_center[] = {{.at_numerator = 3,
                                                       .at_denominator = 4,
                                                       .align = LITRYN_TAB_ALIGN_CENTER,
                                                       .end = true}};
        static const litryn_tab_stop start_end[] = {
            {.at_numerator = 1, .at_denominator = 4, .align = LITRYN_TAB_ALIGN_START, .end = true},
            {.align = LITRYN_TAB_ALIGN_END, .end = true}};
        static const litryn_tab_stop decimal[] = {{.at_numerator = 1,
                                                   .at_denominator = 2,
                                                   .align = LITRYN_TAB_ALIGN_DECIMAL,
                                                   .end = true}};
        static const litryn_tab_stop far_end[] = {
            {.at_numerator = 1,
             .at_denominator = (uint64_t)LITRYN_LAYOUT_ONE_INCH / 128,
             .align = LITRYN_TAB_ALIGN_END}};
        static const litryn_tab_stop far_decimal[] = {
            {.at_numerator = 1,
             .at_denominator = (uint64_t)LITRYN_LAYOUT_ONE_INCH / 128,
             .align = LITRYN_TAB_ALIGN_DECIMAL}};
        static const litryn_tab_stops own[] = {{.stop = late_center, .count = 1},
                                               {.stop = start_end, .count = 2},
                                               {.stop = decimal, .count = 1},
                                               {.stop = far_end, .count = 1},
                                               {.stop = far_decimal, .count = 1}};
        CHECK(litryn_tab_table_intern((litryn_tab_table *)s->tv.tab_lists, &own[SIZE_MAX - list],
                                      &list) == LITRYN_OK);
    }
    for (size_t i = 0; i < s->tv.run_count; ++i)
    {
        ((litryn_typesetting_run *)litryn_typesetting_run_at(&s->tv, i).record)->tab_stops =
            (litryn_tab_held){.size_numerator = interval, .size_denominator = inch, .list = list};
    }
    return true;
}

/* Random texts of both directions (mixed_text), hyphenated or not, with each adjustment, with or
 * without every cluster hanging its own amount at an edge: the reference, the bounded search and
 * the complete traversal select the same lines, every line read from the index is the one composed,
 * and every exchange a retirement rests on holds. */
static bool capacity_mixed_texts(litryn_u32 seed, size_t texts)
{
    size_t fast = 0, exact = 0, checks = 0, restarts = 0, untabbed = 0, refused = 0;
    for (size_t t = 0; t < texts; ++t)
    {
        const litryn_u32 own = seed; /* From which this text alone is made again. */
        char text[6144];
        const bool spaced = capacity_next(&seed) % 3 == 0;
        mixed_text(&seed, text, sizeof(text), spaced);
        CHECK(strlen(text) + 64 < sizeof(text));
        const litryn_typesetting_direction directions[] = {
            LITRYN_TYPESETTING_LTR, LITRYN_TYPESETTING_RTL, LITRYN_TYPESETTING_AUTO};
        setup s = {0};
        backend b = {
            .concat = true, .patch_advance = 10, .mark_advance = 5, .ligature = {'f', 'i'}};
        if (capacity_next(&seed) % 2)
        {
            b.ligature[0] = 0x5d0;
            b.ligature[1] = capacity_next(&seed) % 2 ? 0x5d1 : 0x20;
        }
        /* A break after a space shapes the text on its sides again, and the text shaped for any may
         * not end at a space; a letter of it may have a glyph that goes back. */
        b.unsafe_spaces = capacity_next(&seed) % 3 == 0;
        b.concat_spaces = capacity_next(&seed) % 3 == 0;
        b.backtracking_patch_only = true;
        b.backtracking_scalar = capacity_next(&seed) % 4 ? 0 : 'c';
        const litryn_typesetting_direction direction = directions[capacity_next(&seed) % 3];
        CHECK(prepare(&s, text, 0, &b, direction));
        size_t every = capacity_next(&seed) % 4;
        CHECK(discover(&s, provide_letters, &every));
        static const size_t lists[] = {LITRYN_TAB_LIST_NONE,     LITRYN_TAB_LIST_NONE,
                                       LITRYN_TAB_LIST_LINE_END, LITRYN_TAB_LIST_EQUATION,
                                       TAB_LIST_LATE_CENTER,     TAB_LIST_START_END,
                                       TAB_LIST_DECIMAL};
        CHECK(set_tab_stops(&s, lists[capacity_next(&seed) % (sizeof(lists) / sizeof(*lists))],
                            capacity_next(&seed) % 3 ? 0 : 38));
        spacing p = {.stretch = capacity_next(&seed) % 25, .shrink = capacity_next(&seed) % 8};
        expansion_policy scaling = {.stretch = 10000, .shrink = 30000};
        /* Letter spacing that can take more than half of a letter's width from a pair. */
        const bool wide = capacity_next(&seed) % 2;
        tracking_test_policy letters = {
            .stretch = 2,
            .shrink = 1 + (wide ? capacity_next(&seed) % TRACKING_TEST_MOST : 0),
            .space_shrink = 1 + capacity_next(&seed) % (wide ? TRACKING_TEST_MOST : 2),
            .refuse_pair = capacity_next(&seed) % 3 ? 0 : capacity_next(&seed) % strlen(text),
            .geometry_dependent = capacity_next(&seed) % 2,
            .level_shrink = capacity_next(&seed) % (wide ? TRACKING_TEST_MOST : 2)};
        static const litryn_desired_spacing desired = {-20, 1};
        const unsigned resources = capacity_next(&seed) % 8;
        const bool ragged = capacity_next(&seed) % 4 == 0;
        litryn_paragraph_optimizer_request q = request(
            &s, &b, &p, spaced ? 10 + capacity_next(&seed) % 60 : 25 + capacity_next(&seed) % 200);
        q.fitting = capacity_next(&seed) % 3 ? edge_fitting : NULL;
        q.expansion_policy = resources & 1 && !ragged ? expand_policy : NULL;
        q.expansion_user = &scaling;
        q.tracking_policy = resources & 2 && !ragged ? track_policy : NULL;
        q.tracking_user = &letters;
        q.desired = resources & 4 ? desired_runs : NULL;
        q.desired_user = (void *)&desired;
        q.start_aligned = ragged;
        /* Line by line, no text is looked at that would take back more than a whole line, as many
         * kept spaces can under letter spacing. */
        q.line_oriented = capacity_next(&seed) % 4 == 0 && !((wide || spaced) && q.tracking_policy);
        q.spacing_policy = ragged ? NULL : q.spacing_policy;
        /* Of some, the stops lie past the ends of the shorter lines. */
        const unsigned far = capacity_next(&seed) % 8;
        CHECK(far > 1 || set_tab_stops(&s, far ? TAB_LIST_FAR_END : TAB_LIST_FAR_DECIMAL, 0));
        litryn_paragraph_interactive_options options = {
            .spacing_intrinsic = ragged ? NULL : intrinsic,
            .spacing_intrinsic_user = &p,
            .discretionary_intrinsic = certify_bounded,
            .discretionary_intrinsic_user = &b,
            .expansion_intrinsic = q.expansion_policy ? expand_intrinsic : NULL,
            .expansion_intrinsic_user = &scaling,
            .tracking_intrinsic = q.tracking_policy ? track_intrinsic : NULL,
            .tracking_intrinsic_user = &letters,
            .fitting_intrinsic = q.fitting ? edge_intrinsic : NULL};
        litryn_paragraph_optimizer_report reference;
        litryn_paragraph_optimizer_view rv;
        CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &reference) ==
              LITRYN_OK);
        if (!reference.result)
        {
            /* Where a line ends, the space of a cluster has another level than its letter. */
            CHECK(reference.composition == LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
            CHECK(b.ligature[1] == 0x20);
            ++refused;
            cleanup(&s);
            continue;
        }
        CHECK(litryn_paragraph_optimizer_get(reference.result, &rv) == LITRYN_OK &&
              totals_match(&rv));
        for (unsigned route = 0; route < 3; ++route)
        {
            options.retirement_oracle = route == 1;
            options.complete_traversal = route == 2;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            const litryn_result status = litryn_paragraph_optimizer_build_interactive(
                litryn_allocator_system(), &q, &options, &r);
            const litryn_paragraph_interactive_work *w = &r.interactive;
            if (status != LITRYN_OK || !r.result ||
                litryn_paragraph_optimizer_get(r.result, &v) != LITRYN_OK ||
                value_fingerprint(&rv) != value_fingerprint(&v) || !capacity_same(&rv, &v) ||
                w->retirement_oracle_failures || w->retirement_oracle_overstated ||
                w->retirement_oracle_mismatches)
            {
                fprintf(stderr,
                        "mixed text %u route=%u direction=%d every=%zu resources=%u ragged=%d "
                        "lines=%d width=%lld status=%d: failures=%zu overstated=%zu "
                        "mismatches=%zu\n%s\n",
                        (unsigned)own, route, (int)direction, every, resources, ragged,
                        q.line_oriented, (long long)q.max_inline_advance, (int)status,
                        w->retirement_oracle_failures, w->retirement_oracle_overstated,
                        w->retirement_oracle_mismatches, text);
                return false;
            }
            if (!route)
            {
                const bool read = !strstr(text, "\\tab");
                fast += read ? w->safe_edges + w->prepared_reuse_edges : 0;
                exact += read ? w->exact_edges : 0;
                restarts += read ? w->width_restarts : 0;
                untabbed += read;
            }
            checks += w->retirement_oracle_checks;
            litryn_paragraph_optimizer_destroy(r.result);
        }
        litryn_paragraph_optimizer_destroy(reference.result);
        cleanup(&s);
    }
    printf("retirement oracle mixed texts: %zu, checks=%zu; without tabs %zu, fast=%zu exact=%zu "
           "restarts=%zu; %zu refused\n",
           texts, checks, untabbed, fast, exact, restarts, refused);
    return true;
}

/* No certificate says what a space shrinks by. */
static litryn_result shrink_unknown(void *user, const litryn_spacing_intrinsic_request *q,
                                    litryn_spacing_intrinsic_certificate *out)
{
    (void)user;
    (void)q;
    *out = (litryn_spacing_intrinsic_certificate){0};
    return LITRYN_OK;
}

/* A line that holds a tab is composed, and retires its start as an indexed one does. Where a line
 * holds a space with a mark on it, which the index does not certify, the window of lines closes its
 * start. So with one of them in a text's first line the lines composed are no more in a longer
 * text, and with a tab after each word they grow with the words. The lines are the reference's. */
static bool tabs_close_starts(void)
{
    static const struct
    {
        const char *before, *word;
        size_t stops;    /* The list its tabs go by (set_tab_stops). */
        size_t restarts; /* Searches begun again for the window. */
        bool unknown;    /* Whether no certificate says what its spaces shrink by. */
    } cases[] = {
        {"(a)\\tab() ", "abc ", LITRYN_TAB_LIST_NONE, 0, false},
        {"", "abc\\tab() ", LITRYN_TAB_LIST_NONE, 0, false},
        {"(a)\\tab() ", "abc ", LITRYN_TAB_LIST_LINE_END, 0, false},
        {"", "abc\\tab() ", LITRYN_TAB_LIST_LINE_END, 0, false},
        {"(a)\\tab() ", "abc ", TAB_LIST_START_END, 0, false},
        {"", "abc\\tab() ", TAB_LIST_START_END, 0, false},
        {"(a)\\tab()1.5 ", "abc ", TAB_LIST_DECIMAL, 0, false},
        {"", "abc\\tab()1.5 ", TAB_LIST_DECIMAL, 0, false},
        {"\\tab()b\\tab() ", "abc ", LITRYN_TAB_LIST_EQUATION, 0, false},
        {"\\tab()1.5 ", "\xd7\x90\xd7\x91\xd7\x92 ", TAB_LIST_DECIMAL, 0, false},
        {"(a) \xcc\x81", "abc ", LITRYN_TAB_LIST_NONE, 0, false},
        /* A word that fits no line ends the passes that refuse its line, and a break before a "c"
         * sets the space there anew. Lines from before the tab fill ahead of that word. */
        {"(a)\\tab()b unbreakablewordwiderthanthemeasure ", "abc cab ", LITRYN_TAB_LIST_NONE, 0,
         false},
        {"abc abc abc abc abc abc abc abc abc abc (a)\\tab()b unbreakablewordwiderthanthemeasure ",
         "abc cab ", LITRYN_TAB_LIST_NONE, 0, false},
        {"(a)\\tab() ", "abc ", LITRYN_TAB_LIST_NONE, 1, true},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        size_t exact[2];
        for (size_t longer = 0; longer < 2; ++longer)
        {
            char text[4096];
            size_t n = (size_t)snprintf(text, sizeof(text), "%s", cases[i].before);
            for (size_t word = 0; word < (longer ? 200U : 100U); ++word)
            {
                n += (size_t)snprintf(text + n, sizeof(text) - n, "%s", cases[i].word);
            }
            n += (size_t)snprintf(text + n, sizeof(text) - n, "end");
            CHECK(n < sizeof(text));
            setup s = {0};
            backend b = {.concat = true,
                         .ligature = {0x20, 0x301},
                         .unsafe_word = 'c',
                         .identity_patch = true,
                         .patch_advance = 10,
                         .mark_advance = 5};
            CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
            CHECK(set_tab_stops(&s, cases[i].stops, 0));
            spacing p = {.stretch = 20, .shrink = 5};
            language none = {0};
            CHECK(hyphenate(&s, &none));
            const litryn_paragraph_optimizer_request q = request(&s, &b, &p, 300);
            const litryn_paragraph_interactive_options o = {
                .spacing_intrinsic = cases[i].unknown ? shrink_unknown : intrinsic,
                .spacing_intrinsic_user = &p,
                .reconstructed_spacing_intrinsic = cases[i].unknown ? shrink_unknown : intrinsic,
                .reconstructed_spacing_intrinsic_user = &p};
            litryn_paragraph_optimizer_report reference, r;
            litryn_paragraph_optimizer_view rv, v;
            CHECK(optimize(&q, &reference, &rv));
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_OK &&
                  r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                  value_fingerprint(&v) == value_fingerprint(&rv) && capacity_same(&rv, &v));
            exact[longer] = r.interactive.exact_edges;
            CHECK(r.interactive.width_restarts == cases[i].restarts);
            litryn_paragraph_optimizer_destroy(r.result);
            litryn_paragraph_optimizer_destroy(reference.result);
            cleanup(&s);
        }
        const bool each = cases[i].unknown || strstr(cases[i].word, "tab");
        if (!exact[0] || (each ? exact[1] > 3 * exact[0] : exact[1] != exact[0]))
        {
            fprintf(stderr, "tabs %zu: %zu lines composed of 100 words, %zu of 200\n", i, exact[0],
                    exact[1]);
            return false;
        }
    }
    return true;
}

/* A space shrinks by more the longer its line is, which no certificate can say. */
static litryn_result shrink_by_line(void *user, const litryn_spacing_policy_request *q,
                                    litryn_spacing_capacity *out)
{
    (void)user;
    *out = (litryn_spacing_capacity){
        .adjustable = true, .stretch = 20, .shrink = (int64_t)(q->line_end - q->line_start) / 8};
    return LITRYN_OK;
}

/* Lines with tabs in their first words and further on, in each measure: what one of them says of
 * the longer ones is held to those, composed, and the lines are the reference's. */
static bool tabs_of_longer_lines(void)
{
    static const char latin[] = "abc\\tab()abc ab abcd\\tab()ab abc ab abcd abc ab";
    static const char hebrew[] = "\xd7\x90\xd7\x91\\tab()\xd7\x93\xd7\x90\xe2\x81\xa6\xe2\x81\xa9 "
                                 "\xd7\x92\xd7\x90\xe2\x81\xa6\xe2\x81\xa9 \xd7\x93\xd7\x90\\tab()"
                                 "\xd7\x92\xd7\x90 \xd7\x93\xd7\x90\xe2\x81\xa6\xe2\x81\xa9 "
                                 "\xd7\x92\xd7\x90 \xd7\x93\xd7\x90";
    static const char phrase[] = "\xd7\x90\\tab()abcdefg. ab abc ab abc ab abc";

    static const struct
    {
        const char *text;
        size_t stops;
        int64_t shrink, space_shrink, level_shrink; /* A space's, a pair's with one, a level's. */
        bool by_line, joined, untracked, right_to_left;
    } cases[] = {
        {.text = latin, .shrink = 5},
        {.text = latin, .stops = LITRYN_TAB_LIST_LINE_END, .shrink = 5},
        /* The text after the last tab goes on, to a stop that its middle stands at. */
        {.text = latin, .stops = TAB_LIST_LATE_CENTER, .shrink = 5},
        /* It ends at one past the line's end, or has no full stop yet. */
        {.text = latin, .stops = TAB_LIST_FAR_END, .shrink = 5},
        {.text = latin, .stops = TAB_LIST_FAR_DECIMAL, .shrink = 5},
        /* On the page, what follows its full stop stands between that and the tab. */
        {.text = phrase, .stops = TAB_LIST_DECIMAL, .shrink = 5, .right_to_left = true},
        /* A space shrinks by more in a longer line. */
        {.text = latin, .space_shrink = 1, .level_shrink = 4, .by_line = true},
        {.text = latin,
         .stops = TAB_LIST_LATE_CENTER,
         .space_shrink = 1,
         .level_shrink = 4,
         .by_line = true},
        {.text = hebrew, .space_shrink = 1, .level_shrink = 4, .by_line = true},
        {.text = hebrew,
         .stops = TAB_LIST_LATE_CENTER,
         .space_shrink = 1,
         .level_shrink = 4,
         .by_line = true},
        /* A line's letter spacing finds its last pairs at the paragraph's level. */
        {.text = hebrew, .shrink = 5, .level_shrink = 4},
        {.text = hebrew, .stops = TAB_LIST_LATE_CENTER, .shrink = 5, .level_shrink = 4},
        /* A letter and the space after it are one cluster, of which a line's end sets a part so. */
        {.text = hebrew, .shrink = 5, .level_shrink = 4, .joined = true},
        {.text = hebrew, .shrink = 5, .joined = true, .untracked = true},
        {.text = hebrew, .stops = TAB_LIST_LATE_CENTER, .joined = true, .untracked = true},
        {.text = hebrew, .shrink = 5, .by_line = true, .joined = true, .untracked = true},
        {.text = latin, .stops = TAB_LIST_LATE_CENTER, .by_line = true, .untracked = true},
        /* A line from a break to the next is a tab alone, and a dropped space would take back more
         * than its width. */
        {.text = "abc \\tab() abc ab \\tab() ab abc \\tab() abc ab \\tab() ab",
         .stops = LITRYN_TAB_LIST_LINE_END,
         .shrink = 9,
         .space_shrink = TRACKING_TEST_MOST},
        {.text = "abc \\tab() abc ab \\tab() ab abc \\tab() abc ab \\tab() ab",
         .shrink = 9,
         .space_shrink = TRACKING_TEST_MOST},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        setup s = {0};
        backend b = {.concat = true};
        if (cases[i].joined)
        {
            b.ligature[0] = 0x5d0;
            b.ligature[1] = 0x20;
        }
        CHECK(prepare(&s, cases[i].text, 0, &b,
                      cases[i].right_to_left ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
        CHECK(set_tab_stops(&s, cases[i].stops, 0));
        language none = {0};
        CHECK(hyphenate(&s, &none));
        spacing p = {.stretch = 20, .shrink = cases[i].shrink};
        tracking_test_policy letters = {.stretch = 2,
                                        .shrink = 1,
                                        .space_shrink = cases[i].space_shrink,
                                        .level_shrink = cases[i].level_shrink};
        size_t checks = 0;
        for (litryn_layout_unit measure = 20; measure <= 160; ++measure)
        {
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, measure);
            q.spacing_policy = cases[i].by_line ? shrink_by_line : q.spacing_policy;
            q.tracking_policy = cases[i].untracked ? NULL : track_policy;
            q.tracking_user = &letters;
            const litryn_paragraph_interactive_options o = {
                .spacing_intrinsic = cases[i].by_line ? shrink_unknown : intrinsic,
                .spacing_intrinsic_user = &p,
                .tracking_intrinsic = q.tracking_policy ? track_intrinsic : NULL,
                .tracking_intrinsic_user = &letters,
                .retirement_oracle = true};
            litryn_paragraph_optimizer_report reference, r;
            litryn_paragraph_optimizer_view rv, v;
            CHECK(optimize(&q, &reference, &rv));
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_OK &&
                  r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
            const litryn_paragraph_interactive_work *w = &r.interactive;
            checks += w->retirement_oracle_checks;
            if (value_fingerprint(&v) != value_fingerprint(&rv) || w->retirement_oracle_failures ||
                w->retirement_oracle_overstated || w->retirement_oracle_mismatches)
            {
                fprintf(stderr, "tabs of longer lines %zu, measure %lld: %zu %zu %zu\n", i,
                        (long long)measure, w->retirement_oracle_failures,
                        w->retirement_oracle_overstated, w->retirement_oracle_mismatches);
                return false;
            }
            litryn_paragraph_optimizer_destroy(r.result);
            litryn_paragraph_optimizer_destroy(reference.result);
        }
        printf("tabs of longer lines %zu: %zu exchanges composed\n", i, checks);
        cleanup(&s);
    }
    return true;
}

enum
{
    CAPACITY_MIXED_UNITS = 8, /* Each 100 random texts of both directions. */
    /* Each pass's rounds (two, eight with widened patches, four of joined words), then the patch
     * cases. */
    CAPACITY_ORACLE_UNITS = 2 + 2 + 8 + 8 + 4 + 4 + 1 + 1 + CAPACITY_MIXED_UNITS
};

/* The corpus with the retirement oracle, a pass's round per unit (shard_selection), and the
 * patch cases; each unit requires its own checks. */
static bool capacity_retirement_oracle(shard_selection *selection)
{
    const litryn_u32 first = 20261205u;
    size_t done = 0;
    for (unsigned pass = 0; pass < 6; ++pass)
    {
        const bool joined = pass >= 4;
        const bool patches = pass >= 2 && !joined;
        for (unsigned round = 0; round < (patches ? 8u : joined ? 4u : 2u); ++round)
        {
            const size_t cases = (size_t)CAPACITY_RESOURCES * 6 * 3;
            const size_t before = done;
            done += cases;
            if (!shard_selected(selection))
                continue;
            const clock_t started = clock();
            capacity_totals totals = {0};
            litryn_u32 seed = capacity_seed_after(first, before);
            capacity_oracle = true;
            capacity_adversarial = pass % 2;
            capacity_patches = patches;
            capacity_joined = joined;
            bool ok = true;
            for (unsigned resources = 0; ok && resources < CAPACITY_RESOURCES; ++resources)
                for (unsigned kind = 0; ok && kind < 6; ++kind)
                    for (unsigned style = 0; ok && style < 3; ++style)
                    {
                        seed = seed * 1664525u + 1013904223u;
                        ok = capacity_case(seed, kind == 3 ? 1 : kind, round % 2 == 0, style == 2,
                                           0, resources, &totals);
                    }
            capacity_oracle = capacity_adversarial = capacity_patches = capacity_joined = false;
            CHECK(ok);
            printf("retirement oracle pass %u round %u, %.1f s: cases=%zu retired=%zu checks=%zu "
                   "failures=%zu overstated=%zu patches=%zu fast=%zu mismatches=%zu "
                   "incoming-spaces=%zu fallback=%zu end-spaces=%zu short=%zu+%zu checked=%zu\n",
                   pass, round, (double)(clock() - started) / CLOCKS_PER_SEC, totals.cases,
                   totals.retired, totals.oracle_checks, totals.oracle_failures,
                   totals.oracle_overstated, totals.oracle_patches, totals.oracle_fast_lines,
                   totals.oracle_mismatches, totals.incoming_spaces, totals.fallback_spacing,
                   totals.incoming_end_spaces, totals.shorts[0], totals.shorts[1],
                   totals.oracle_short_lines);
            CHECK(totals.oracle_checks && !totals.oracle_failures && !totals.oracle_overstated &&
                  (totals.oracle_patches || !patches || round % 2) && totals.oracle_fast_lines &&
                  !totals.oracle_mismatches);
            CHECK(totals.shorts[0] && totals.shorts[1] &&
                  totals.oracle_short_lines >= totals.shorts[0] + totals.shorts[1]);
        }
    }
    /* `full-justify` (PARAGRAPH_OPTIMIZATION "Justified last lines"): every last line justified,
     * on one measure and on unequal ones, hyphenated or not, with each resource. The index's facts
     * of a justified last line, width retirement and flow retirement select the complete search's
     * lines, and the exchange the oracle composes holds. */
    if (shard_selected(selection))
    {
        const clock_t started = clock();
        capacity_totals totals = {0};
        litryn_u32 seed = 20261208u;
        capacity_oracle = capacity_justify_last = true;
        bool ok = true;
        for (unsigned resources = 0; ok && resources < CAPACITY_RESOURCES; ++resources)
            for (unsigned kind = 0; ok && kind < 6; ++kind)
                for (unsigned hyphens = 0; ok && hyphens < 2; ++hyphens)
                    for (unsigned measures = 0; ok && measures < 3; ++measures)
                    {
                        seed = seed * 1664525u + 1013904223u;
                        ok = capacity_case(seed, kind == 3 ? 1 : kind, hyphens, false, measures,
                                           resources, &totals);
                    }
        capacity_oracle = capacity_justify_last = false;
        CHECK(ok);
        printf("retirement oracle justified last lines, %.1f s: cases=%zu exhaustive=%zu "
               "retired=%zu checks=%zu fast=%zu edges=%zu/%zu materializations=%zu/%zu\n",
               (double)(clock() - started) / CLOCKS_PER_SEC, totals.cases, totals.exhaustive,
               totals.retired, totals.oracle_checks, totals.oracle_fast_lines, totals.uniform_edges,
               totals.uniform_reference, totals.unequal_materialized, totals.unequal_reference);
        CHECK(totals.retired && totals.oracle_checks && totals.oracle_fast_lines &&
              !totals.oracle_failures && !totals.oracle_overstated && !totals.oracle_mismatches &&
              totals.exhaustive);
        CHECK(totals.uniform_edges < totals.uniform_reference);
        CHECK(totals.unequal_materialized * 2 < totals.unequal_reference);
    }
    if (shard_selected(selection))
    {
        const clock_t started = clock();
        size_t patches = 0;
        CHECK(capacity_patch_discharge(&patches) && patches);
        CHECK(capacity_embedded_patches());
        CHECK(capacity_level_patches());
        CHECK(tabs_close_starts());
        CHECK(tabs_of_longer_lines());
        /* A tab's advance and what dropped spaces take back are more than a narrow line makes up.
         */
        CHECK(capacity_mixed_texts(4015453000U, 1));
        printf("retirement oracle patch cases, %.1f s\n",
               (double)(clock() - started) / CLOCKS_PER_SEC);
    }
    for (litryn_u32 unit = 0; unit < CAPACITY_MIXED_UNITS; ++unit)
    {
        if (shard_selected(selection) && !capacity_mixed_texts(20261229u + unit, 100))
            return false;
    }
    CHECK(selection->count == CAPACITY_ORACLE_UNITS);
    if (!selection->taken)
        puts("PASS retirement oracle");
    return true;
}

/* Desired spacing over hyphenated text: a line after an incoming patch reads each piece's
 * indexed side, while preparing its own hyphen appends to those sides and may move them. Its own
 * mode keeps it quick under the sanitizers, which read any side kept across that append. */
static bool capacity_desired_sides(void)
{
    capacity_totals totals = {0};
    litryn_u32 seed = 20261203u;
    for (unsigned round = 0; round < 2; ++round)
    {
        for (unsigned kind = 0; kind < 6; ++kind)
        {
            for (unsigned style = 0; style < 2; ++style)
            {
                seed = seed * 1664525u + 1013904223u;
                CHECK(capacity_case(seed, kind == 3 ? 0 : kind, true, false, kind % 3 == 2 ? 1 : 0,
                                    round % 2 ? CAPACITY_ALL : CAPACITY_DESIRED, &totals));
            }
        }
    }
    printf("capacity desired sides: cases=%zu\n", totals.cases);
    return true;
}

/* Hyphens' patches widened over spaces, so an incoming patch holds spaces whose certificates its
 * line borrows, in a left-to-right paragraph and a right-to-left one (where Latin is embedded a
 * level above it), plain and with letter spacing, desired spacing and every resource, half of them
 * at the exchange terms' edges: each case selects the reference's and complete traversal's lines.
 * Dropping the incoming spaces' shrink from a line's facts fails here; the `retained` guard (a
 * line ending inside its incoming patch composed) is left to --retirement-oracle's patch
 * discharges. Refusing an incoming patch's last space only composes it exactly, with the same
 * facts: only `incoming_end_spaces` tells. patch_spaces needs no refusal of a LEFT patch's last
 * space: no original space ends a LEFT patch whose summary is read (its generated replacement
 * does; an empty one is composed exactly). */
static bool capacity_widened(void)
{
    litryn_u32 seed = 20261206u;
    static const unsigned resources[] = {CAPACITY_PLAIN, CAPACITY_LETTERS, CAPACITY_DESIRED,
                                         CAPACITY_ALL};
    bool ok = true;
    capacity_patches = true;
    for (unsigned direction = 0; ok && direction < 2; ++direction)
    {
        capacity_direction = direction ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
        capacity_totals widened = {0};
        for (unsigned round = 0; ok && round < 4; ++round)
        {
            capacity_adversarial = round % 2;
            for (size_t r = 0; ok && r < sizeof(resources) / sizeof(resources[0]); ++r)
            {
                for (unsigned kind = 0; ok && kind < 6; ++kind)
                {
                    for (unsigned style = 0; ok && style < 3; ++style)
                    {
                        seed = seed * 1664525u + 1013904223u;
                        ok = capacity_case(seed, kind == 3 ? 0 : kind, true, style == 2, 0,
                                           resources[r], &widened);
                    }
                }
            }
        }
        printf("capacity corpus widened patches direction=%s: cases=%zu retired=%zu "
               "incoming-spaces=%zu edges=%zu/%zu end-spaces=%zu\n",
               direction ? "rtl" : "ltr", widened.cases, widened.retired, widened.incoming_spaces,
               widened.uniform_edges, widened.uniform_reference, widened.incoming_end_spaces);
        /* Some incoming patches' last spaces lend their original certificates (their lines keep
         * text after them), in each direction: refusing them all would send those lines to
         * exact composition, the same output, so only this count tells. */
        ok = ok && widened.retired && widened.incoming_spaces && widened.incoming_end_spaces;
    }
    capacity_patches = capacity_adversarial = capacity_positive = false;
    capacity_direction = LITRYN_TYPESETTING_LTR;
    return ok;
}

enum
{
    /* The plain corpus's rounds, each adjustment resource's corpus, the widened patches, the
     * join bound, false certificates and allocation sweep, hyphenate limits of one and two, and a
     * hyphenate zone. */
    CAPACITY_UNITS = 4 + (CAPACITY_RESOURCES - CAPACITY_SCALING) + 2 + 3 + 2
};

/* Glyph scaling, or letter spacing, in a story whose second frame is narrower, which flow
 * retirement does not bound, keeps each start open only while the window of lines holds it
 * (PARAGRAPH_OPTIMIZATION "Window of lines"): the reference, the interactive search and the
 * complete traversal select the same lines, warm or cold, starts are closed, and doubling the text
 * no more than doubles the edges, give or take a window. The paragraph is tried free at the first
 * frame's measure first ("Free and beside"), which width retirement bounds. */
static bool scaled_window(bool letters)
{
    static const char *const words[] = {"ab", "cde", "f", "ghij", "kl", "mnopq", "rs", "tuv"};
    size_t edges[2] = {0}, candidates[2] = {0};
    for (unsigned doubled = 0; doubled < 2; ++doubled)
    {
        char text[4096];
        size_t at = 0;
        for (size_t w = 0; w < (doubled ? 400u : 200u); ++w)
        {
            at += (size_t)snprintf(text + at, sizeof(text) - at, "%s%s", w ? " " : "",
                                   words[(w * 5 + w / 3) % (sizeof(words) / sizeof(*words))]);
        }
        setup s = {0};
        backend b = {.concat = true};
        spacing p = {.stretch = 4, .shrink = 2};
        language l = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const litryn_paragraph_region regions[] = {{70, 400}, {55, 1000000}};
        capacity_vertical certificate = {0};
        const litryn_paragraph_block_space space = {0, 0};
        const litryn_paragraph_flow flow = {.regions = regions,
                                            .region_count = 2,
                                            .spacing = &space,
                                            .spacing_count = 1,
                                            .vertical = capacity_height,
                                            .vertical_intrinsic = capacity_certify,
                                            .vertical_user = &certificate};
        expansion_policy e = {.stretch = 20000, .shrink = 20000};
        tracking_test_policy t = {.stretch = 1, .shrink = 1};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 70);
        q.flow = &flow;
        litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p};
        if (letters)
        {
            q.tracking_policy = track_policy;
            q.tracking_user = &t;
            options.tracking_intrinsic = track_intrinsic;
            options.tracking_intrinsic_user = &t;
        }
        else
        {
            q.expansion_policy = expand_policy;
            q.expansion_user = &e;
            options.expansion_intrinsic = expand_intrinsic;
            options.expansion_intrinsic_user = &e;
        }
        litryn_paragraph_interactive_options traversal = options;
        traversal.complete_traversal = true;
        litryn_paragraph_optimizer_report r, fast, complete;
        litryn_paragraph_optimizer_view v, fv, cv;
        CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                           &fast) == LITRYN_OK &&
              fast.result && litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                           &traversal, &complete) == LITRYN_OK &&
              complete.result && litryn_paragraph_optimizer_get(complete.result, &cv) == LITRYN_OK);
        CHECK((letters ? v.tracking != NULL : v.expansion != NULL) && v.line_count > 20);
        CHECK(capacity_same(&fv, &v) && capacity_same(&cv, &v));
        CHECK(fast.interactive.line_window_closed_starts &&
              complete.interactive.line_window_closed_starts);
        CHECK(fast.work.unfree_paragraphs == 1 && fast.interactive.width_retired_groups &&
              !fast.interactive.width_restarts);
        CHECK(quality_reuse(&q, &options, &v)); /* Warm equals cold. */
        edges[doubled] = fast.work.edges;
        candidates[doubled] = fast.work.candidates;
        litryn_paragraph_optimizer_destroy(complete.result);
        litryn_paragraph_optimizer_destroy(fast.result);
        litryn_paragraph_optimizer_destroy(r.result);
        cleanup(&s);
    }
    CHECK(edges[0] && candidates[1] >= 2 * candidates[0] - 2 &&
          edges[1] * candidates[0] <= edges[0] * candidates[1] * 11 / 10);
    printf("PASS %s lines across unequal measures keep each start within the window of lines "
           "(%zu then %zu edges over %zu then %zu candidates)\n",
           letters ? "letter-spaced" : "scaled", edges[0], edges[1], candidates[0], candidates[1]);
    return true;
}

/* The cases of the hyphenate zone's corpus (kind * 9 + style * 3 + measures) that run at the
 * sanitizer size: with the plain corpus's round in its shard they reach every line and branch of
 * src/, app/ and cli/ the whole zone does, in a fifth of its time, and 6 is searched exhaustively
 * and warm, as the zone's check asks (docs/VALIDATION.md "Sanitizer sizes"). */
static bool sanitizer_zone_case(unsigned index)
{
    static const unsigned cases[] = {6, 9, 10, 11, 15, 17, 36};
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        if (cases[k] == index)
            return true;
    }
    return false;
}

static bool capacity_suite(shard_selection *selection)
{
    const litryn_u32 first = 20261031u;
    const size_t plain_cases = 4 * 6 * 2 * 3 * 3, resource_cases = 4 * 6 * 2 * 3;
    /* The plain corpus, a round per unit. */
    for (unsigned round = 0; round < 4; ++round)
    {
        if (!shard_selected(selection))
            continue;
        const clock_t started = clock();
        capacity_totals totals = {0};
        litryn_u32 seed = capacity_seed_after(first, (size_t)round * (plain_cases / 4));
        for (unsigned kind = 0; kind < 6; ++kind)
        {
            for (unsigned hyphens = 0; hyphens < 2; ++hyphens)
            {
                for (unsigned style = 0; style < 3; ++style) /* justify/fit, justify/score, start */
                {
                    for (unsigned measures = 0; measures < 3; ++measures)
                    {
                        seed = seed * 1664525u + 1013904223u;
                        CHECK(capacity_case(seed, kind, hyphens, style == 2, measures,
                                            CAPACITY_PLAIN, &totals));
                    }
                }
            }
        }
        printf("capacity corpus round %u, %.1f s: cases=%zu exhaustive=%zu warm=%zu retired=%zu "
               "skipped=%zu restarts=%zu certified=%zu withheld=%zu "
               "edges=%zu/%zu materializations=%zu/%zu\n",
               round, (double)(clock() - started) / CLOCKS_PER_SEC, totals.cases, totals.exhaustive,
               totals.reused, totals.retired, totals.skipped, totals.restarts, totals.certified,
               totals.withheld, totals.uniform_edges, totals.uniform_reference,
               totals.unequal_materialized, totals.unequal_reference);
        /* Each round really exercises each route and its restart. */
        CHECK(totals.retired && totals.skipped && totals.restarts && totals.certified &&
              totals.withheld && totals.exhaustive && totals.reused);
        CHECK(totals.uniform_edges < totals.uniform_reference);
        CHECK(totals.unequal_materialized * 2 < totals.unequal_reference);
    }
    /* Each adjustment resource on the uniform measure, justified both ways and set start. */
    for (unsigned resources = CAPACITY_SCALING; resources < CAPACITY_RESOURCES; ++resources)
    {
        if (!shard_selected(selection))
            continue;
        const clock_t started = clock();
        litryn_u32 seed = capacity_seed_after(
            first, plain_cases + (size_t)(resources - CAPACITY_SCALING) * resource_cases);
        capacity_totals adjusted = {0};
        for (unsigned round = 0; round < 4; ++round)
        {
            for (unsigned kind = 0; kind < 6; ++kind)
            {
                for (unsigned hyphens = 0; hyphens < 2; ++hyphens)
                {
                    for (unsigned style = 0; style < 3; ++style)
                    {
                        seed = seed * 1664525u + 1013904223u;
                        CHECK(capacity_case(seed, kind == 3 ? 0 : kind, hyphens, style == 2,
                                            kind % 3 == 2 ? 1 : 0, resources, &adjusted));
                    }
                }
            }
        }
        printf("capacity corpus resources=%u, %.1f s: cases=%zu exhaustive=%zu retired=%zu "
               "skipped=%zu restarts=%zu edges=%zu/%zu\n",
               resources, (double)(clock() - started) / CLOCKS_PER_SEC, adjusted.cases,
               adjusted.exhaustive, adjusted.retired, adjusted.skipped, adjusted.restarts,
               adjusted.uniform_edges, adjusted.uniform_reference);
        CHECK(adjusted.retired && adjusted.skipped &&
              adjusted.uniform_edges < adjusted.uniform_reference);
        CHECK(resources == CAPACITY_DESIRED || resources == CAPACITY_ALL || adjusted.exhaustive);
    }
    if (shard_selected(selection))
    {
        const clock_t started = clock();
        CHECK(capacity_widened());
        printf("capacity widened patches, %.1f s\n", (double)(clock() - started) / CLOCKS_PER_SEC);
    }
    if (shard_selected(selection))
    {
        const clock_t started = clock();
        CHECK(capacity_join_bound());
        CHECK(capacity_false_certificate());
        CHECK(capacity_allocation_sweep());
        printf("capacity join bound, false certificates and allocation sweep, %.1f s\n",
               (double)(clock() - started) / CLOCKS_PER_SEC);
    }
    /* Hyphenated text under a hyphenate limit: a state's run of hyphenated lines parts states
     * and bars edges, and width retirement still holds (every midpoint is a base break, which
     * ends a run). Then under a hyphenate zone of 25 units: a hyphen's edge is barred where the
     * line to its word's start leaves that or less empty, and retirement still holds (a midpoint
     * edge's zone bars the retired group's too). At the sanitizer size the zone takes the cases
     * listed above. */
    for (litryn_u32 unit = 1; unit <= 3; ++unit)
    {
        if (!shard_selected(selection))
            continue;
        const clock_t started = clock();
        capacity_totals limited = {0};
        /* The zone takes the cases of the limit of one. */
        litryn_u32 seed = capacity_seed_after(first + (unit < 3 ? unit : 1), 0);
        const litryn_u32 limit = unit < 3 ? unit : 0;
        capacity_hyphen_limit = limit;
        capacity_hyphen_zone = unit == 3 ? 25 : 0;
        for (unsigned kind = 0; kind < 6; ++kind)
        {
            for (unsigned style = 0; style < 3; ++style)
            {
                for (unsigned measures = 0; measures < 3; ++measures)
                {
                    seed = seed * 1664525u + 1013904223u;
                    if (unit == 3 && test_size_reduced() &&
                        !sanitizer_zone_case(kind * 9 + style * 3 + measures))
                        continue;
                    const bool ok =
                        capacity_case(seed, kind, true, style == 2, measures,
                                      kind % 3 == 1 ? CAPACITY_ALL : CAPACITY_PLAIN, &limited);
                    if (!ok)
                    {
                        capacity_hyphen_limit = 0;
                        capacity_hyphen_zone = 0;
                        return false;
                    }
                }
            }
        }
        capacity_hyphen_limit = 0;
        capacity_hyphen_zone = 0;
        printf("capacity corpus hyphenate-limit=%u zone=%d, %.1f s: cases=%zu exhaustive=%zu "
               "warm=%zu retired=%zu skipped=%zu restarts=%zu moved=%zu\n",
               (unsigned)limit, unit == 3 ? 25 : 0, (double)(clock() - started) / CLOCKS_PER_SEC,
               limited.cases, limited.exhaustive, limited.reused, limited.retired, limited.skipped,
               limited.restarts, limited.zoned);
        CHECK(limited.retired && limited.exhaustive && limited.reused &&
              (unit < 3 || limited.zoned));
    }
    /* Longer paragraphs across regions of unequal measures, fit-first, justified and set start.
     * Its reference search makes it the corpus's slowest: at the sanitizer size each half runs its
     * first round and, of its second, the fourth kind set start, which with the first round reach
     * every line and branch the whole second round does (docs/VALIDATION.md "Sanitizer sizes"). */
    for (unsigned half = 0; half < 2; ++half)
    {
        if (!shard_selected(selection))
            continue;
        const clock_t started = clock();
        capacity_totals crossing = {0};
        litryn_u32 seed = capacity_seed_after(first + 4, half * 2 * 6 * 2 * 2);
        capacity_extra_words = 18;
        const bool reduced = test_size_reduced();
        for (unsigned round = 2 * half; round < 2 * half + 2; ++round)
        {
            for (unsigned kind = 0; kind < 6; ++kind)
            {
                for (unsigned hyphens = 0; hyphens < 2; ++hyphens)
                {
                    for (unsigned style = 0; style < 3; style += 2)
                    {
                        seed = seed * 1664525u + 1013904223u;
                        if (reduced && round % 2 && (kind != 3 || style != 2))
                            continue;
                        if (!capacity_case(seed, kind, hyphens, style == 2, 2, CAPACITY_PLAIN,
                                           &crossing))
                        {
                            capacity_extra_words = 0;
                            return false;
                        }
                    }
                }
            }
        }
        capacity_extra_words = 0;
        printf("capacity corpus crossing measures %u, %.1f s: cases=%zu\n", half,
               (double)(clock() - started) / CLOCKS_PER_SEC, crossing.cases);
        CHECK(crossing.cases);
    }
    CHECK(selection->count == CAPACITY_UNITS);
    if (!selection->taken)
        puts("PASS bounded search selects the reference lines over the seeded corpus");
    return true;
}

/* Whether the text before byte `at` ends in a soft hyphen. */
static bool ends_at_soft_hyphen(const setup *s, size_t at)
{
    for (size_t i = 0; i < s->tv.scalar_count; ++i)
    {
        const litryn_typesetting_scalar c = litryn_typesetting_scalar_at(&s->tv, i);
        if (c.value == 0xad && c.logical_start + 2 == at)
            return true;
    }
    return false;
}

/* As free_certify, but text shaped again at a line's end has no certificate. */
static litryn_result original_certify(void *user,
                                      const litryn_paragraph_vertical_intrinsic_request *q,
                                      litryn_paragraph_vertical_certificate *out)
{
    const litryn_result status = free_certify(user, q, out);
    out->certified = !q->fragment || q->fragment->origin_mask == LITRYN_FONT_EXPANSION_ORIGINAL;
    return status;
}

/* The word that a line goes on with begins with a `b` for its own letter, in the face that text
 * begun by one has (font). */
static litryn_line_discretionary_transform letter_again(size_t trigger, size_t length,
                                                        size_t boundary)
{
    return (litryn_line_discretionary_transform){
        .left = {.logical_start = trigger,
                 .logical_length = length,
                 .utf8 = (const unsigned char *)"\xe2\x80\x90",
                 .length = 3},
        .right = {.logical_start = boundary,
                  .logical_length = 1,
                  .utf8 = (const unsigned char *)"b",
                  .length = 1}};
}

static litryn_result letter_policy(void *user, const litryn_line_discretionary_policy_request *q,
                                   litryn_line_discretionary_transform *t, bool *available)
{
    (void)user;
    *t = letter_again(q->trigger_start, q->trigger_length, q->boundary);
    *available = true;
    return LITRYN_OK;
}

static litryn_result letter_certify(void *user, const litryn_discretionary_intrinsic_request *q,
                                    litryn_discretionary_intrinsic_certificate *out)
{
    (void)user;
    *out = (litryn_discretionary_intrinsic_certificate){
        .kind = LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM,
        .transform = letter_again(q->trigger_start, q->trigger_length, q->boundary),
        .bounded_floor_valid = true};
    return LITRYN_OK;
}

/* Text in the face of a letter set again stands higher than the rest. */
static litryn_paragraph_vertical letter_extents(litryn_typesetting_face face)
{
    return free_extents(face.value == 2 ? 17 : 12, 8, false);
}

static litryn_result letter_height(void *user, const litryn_line_compose_view *v, size_t line,
                                   litryn_paragraph_vertical *out)
{
    (void)user;
    *out = free_extents(12, 8, false);
    const litryn_line_compose_line l = litryn_line_compose_line_at(v, line);
    for (size_t i = l.first_run; i < l.first_run + l.run_count; ++i)
        free_join(out, letter_extents(litryn_line_compose_run_at(v, i).record->face));
    return LITRYN_OK;
}

static litryn_result letter_height_certify(void *user,
                                           const litryn_paragraph_vertical_intrinsic_request *q,
                                           litryn_paragraph_vertical_certificate *out)
{
    (void)user;
    *out = (litryn_paragraph_vertical_certificate){
        .certified = true,
        .vertical = q->fragment ? letter_extents(q->fragment->face) : free_extents(12, 8, false)};
    return LITRYN_OK;
}

/* A line that a letter changes, after one that stands and ends inside a word: it is as high as the
 * rest of that word set again, which nothing asked the heights of in this build. */
static bool heights_after_a_kept_line(void)
{
    static const char *const words[] = {"nets", "har\302\255vest", "of", "gul\302\255ls", "a"};
    static const unsigned char identity[] = "a line after one that stands";
    char text[4096];
    size_t n = 0;
    for (size_t i = 0; i < 240; ++i)
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s ", words[(i * i + i / 5) % 5]);
    text[n - 1] = 0;
    litryn_paragraph_reuse *store;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &store) == LITRYN_OK);
    size_t changed = SIZE_MAX;
    for (size_t k = 0; k < 2; ++k)
    {
        if (k)
            text[changed] = text[changed] == 'e' ? 'o' : 'e';
        free_flow f = {.region_count = 1, .regions = {{140, 100000 * FREE_UNIT}}};
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5, .split_faces = true};
        language l = {0};
        spacing p = {.stretch = 6, .shrink = 3};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR) && hyphenate(&s, &l));
        const litryn_paragraph_flow flow = {.regions = f.regions,
                                            .region_count = 1,
                                            .vertical = letter_height,
                                            .vertical_intrinsic = letter_height_certify};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 140);
        q.flow = &flow;
        q.discretionary_policy = letter_policy;
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = letter_certify};
        litryn_paragraph_optimizer_report reference, fast;
        litryn_paragraph_optimizer_view rv, v;
        CHECK(optimize(&q, &reference, &rv));
        q.reuse = store;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &fast) == LITRYN_OK &&
              fast.result && litryn_paragraph_optimizer_get(fast.result, &v) == LITRYN_OK &&
              capacity_same(&rv, &v));
        /* Late in the paragraph, the last letter of a line that begins inside a word and holds a
         * hyphen it does not break at: shaping the rest of that word again reads no further. */
        for (size_t i = v.line_count * 3 / 4; !k && i < v.line_count && changed == SIZE_MAX; ++i)
        {
            const litryn_paragraph_optimizer_line at =
                litryn_paragraph_optimizer_line_at(v.result, i);
            const size_t start = at.selected.logical_start;
            const size_t end = at.selected.visible_end;
            bool inside = false;
            for (size_t j = start + 1; j + 2 < end; ++j)
                inside = inside || ends_at_soft_hyphen(&s, j);
            if (inside && ends_at_soft_hyphen(&s, start) && !ends_at_soft_hyphen(&s, end))
            {
                CHECK(at.flow.above == 17 * FREE_UNIT);
                changed = end - 1;
            }
        }
        CHECK(changed != SIZE_MAX && !fast.work.height_lines &&
              (fast.interactive.resumed_states != 0) == (k == 1));
        litryn_paragraph_optimizer_destroy(fast.result);
        litryn_paragraph_optimizer_destroy(reference.result);
        cleanup(&s);
    }
    litryn_paragraph_reuse_destroy(store);
    puts("PASS a line after one that stands is as high as the rest of the word it goes on with");
    return true;
}

/* A line the search chose has its heights from the certificates of its text, and is composed for
 * them only where they are none: one that ends at a hyphen whose patch has no certificate, or one
 * on either side of a hyphen whose transform has none, which the search composed itself. The line
 * without text past a line break that ends its paragraph has a strut's, however high the one before
 * it is. */
static bool heights_of_chosen_lines(void)
{
    static const char *const words[] = {"nets",
                                        "har\xc2\xad"
                                        "bour",
                                        "of",
                                        "\\format(font-size:2em){gul\xc2\xad"
                                        "ls}",
                                        "a"};
    char text[4096];
    size_t n = 0;
    for (size_t i = 0; i < 80; ++i)
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s ", words[(i * i + i / 5) % 5]);
    /* Its last word is wider than a line, so that the last line with text goes on with its rest. */
    n += (size_t)snprintf(text + n, sizeof(text) - n, "\\format(font-size:2em){");
    for (size_t i = 0; i < 6; ++i)
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "gul\xc2\xad"
                              "ls");
    snprintf(text + n, sizeof(text) - n, "}\\newline()");
    for (size_t k = 0; k < 3; ++k)
    {
        free_flow f = {.region_count = 1, .regions = {{140, 100000 * FREE_UNIT}}, .sized = true};
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {.stretch = 6, .shrink = 3};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR) && s.tv.paragraph_count == 1);
        CHECK(hyphenate(&s, &l));
        const litryn_paragraph_flow flow = {.regions = f.regions,
                                            .region_count = 1,
                                            .vertical = free_height,
                                            .vertical_intrinsic =
                                                k == 1 ? original_certify : free_certify,
                                            .vertical_user = &f};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 140);
        q.flow = &flow;
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic =
                                                            k == 2 ? NULL : certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report reference, fast;
        litryn_paragraph_optimizer_view rv, v;
        CHECK(optimize(&q, &reference, &rv));
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &fast) == LITRYN_OK &&
              fast.result && litryn_paragraph_optimizer_get(fast.result, &v) == LITRYN_OK &&
              capacity_same(&rv, &v) && v.line_count > 10);
        size_t hyphened = 0;
        size_t either = 0;
        for (size_t i = 0; i < v.line_count; ++i)
        {
            const litryn_line_plan_line at =
                litryn_paragraph_optimizer_line_at(v.result, i).selected;
            const bool broken = ends_at_soft_hyphen(&s, at.consumed_boundary);
            hyphened += broken;
            either += broken || ends_at_soft_hyphen(&s, at.logical_start);
        }
        const litryn_paragraph_flow_line last =
            litryn_paragraph_optimizer_line_at(v.result, v.line_count - 1).flow;
        const litryn_paragraph_flow_line before =
            litryn_paragraph_optimizer_line_at(v.result, v.line_count - 2).flow;
        CHECK(last.above < before.above && hyphened);
        CHECK(fast.work.height_lines == (k == 1 ? hyphened : k ? either : 0));
        litryn_paragraph_optimizer_destroy(fast.result);
        litryn_paragraph_optimizer_destroy(reference.result);
        cleanup(&s);
    }
    puts("PASS chosen lines are composed for their heights only without a certificate");
    return true;
}
