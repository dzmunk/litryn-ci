/* What the four stages after composition make of its lines stands with the lines (line_records.h):
 * a composition that takes lines from another reads their records there, moved with them, and each
 * stage makes those of the other lines alone. The records are always a whole build's. */
#include "line_composition_fixture.h"
#include "margin_protrusion.h"

typedef struct stages
{
    litryn_justification_result *spacing;
    litryn_font_expansion_result *expansion;
    litryn_tracking_result *tracking;
    litryn_margin_protrusion_result *protrusion;
    size_t lines[LITRYN_LINE_STAGES]; /* That each stage made. */
    size_t scalars, first_read, reads;
} stages;

static litryn_result space(void *user, const litryn_spacing_policy_request *q,
                           litryn_spacing_capacity *out)
{
    (void)user;
    (void)q;
    *out = (litryn_spacing_capacity){.adjustable = true, .stretch = 2, .shrink = 2};
    return LITRYN_OK;
}

static litryn_result scale(void *user, const litryn_font_expansion_policy_request *q,
                           litryn_font_expansion_limit *out)
{
    (void)user;
    (void)q;
    *out = (litryn_font_expansion_limit){
        .adjustable = true, .stretch_ppm = 100000, .shrink_ppm = 100000};
    return LITRYN_OK;
}

static litryn_result track(void *user, const litryn_tracking_policy_request *q,
                           litryn_tracking_capacity *out)
{
    (void)user;
    (void)q;
    *out = (litryn_tracking_capacity){.adjustable = true, .stretch = 2, .shrink = 2};
    return LITRYN_OK;
}

static litryn_result optical(void *user, const litryn_margin_protrusion_policy_request *q,
                             litryn_margin_protrusion_limit *out)
{
    (void)user;
    *out = (litryn_margin_protrusion_limit){.enabled = true,
                                            .amount = q->geometry.expanded_advance / 8};
    return LITRYN_OK;
}

/* The share glyph scaling takes, asked for the lines made alone. */
static litryn_layout_unit read_scale(void *user, size_t line)
{
    stages *s = user;
    s->first_read = s->reads++ ? s->first_read : line;
    return 0;
}

static void stages_destroy(stages *s)
{
    litryn_margin_protrusion_destroy(s->protrusion);
    litryn_tracking_destroy(s->tracking);
    litryn_font_expansion_destroy(s->expansion);
    litryn_justification_destroy(s->spacing);
    *s = (stages){0};
}

/* The stages that are not made yet, up to one that has no memory. */
static litryn_result stages_make(litryn_allocator a, const litryn_line_compose_result *c, bool keep,
                                 stages *s)
{
    if (!s->spacing)
    {
        litryn_justification_report r = {0};
        const litryn_justification_request q = {.composition = c,
                                                .policy = space,
                                                .scaled_first = read_scale,
                                                .scaled_user = s,
                                                .keep = keep};
        const litryn_result status = litryn_justification_build(a, &q, &r);
        if (status != LITRYN_OK)
        {
            return status;
        }
        s->spacing = r.result;
        s->lines[LITRYN_LINE_SPACING] = r.work.lines;
        s->scalars = r.work.scalars;
    }
    if (!s->expansion)
    {
        litryn_font_expansion_report r = {0};
        const litryn_font_expansion_request q = {
            .justification = s->spacing, .policy = scale, .keep = keep};
        const litryn_result status = litryn_font_expansion_build(a, &q, &r);
        if (status != LITRYN_OK)
        {
            return status;
        }
        s->expansion = r.result;
        s->lines[LITRYN_LINE_EXPANSION] = r.work.lines;
    }
    if (!s->tracking)
    {
        litryn_tracking_report r = {0};
        const litryn_tracking_request q = {
            .expansion = s->expansion, .policy = track, .keep = keep};
        const litryn_result status = litryn_tracking_build(a, &q, &r);
        if (status != LITRYN_OK)
        {
            return status;
        }
        s->tracking = r.result;
        s->lines[LITRYN_LINE_TRACKING] = r.work.lines;
    }
    litryn_margin_protrusion_report r = {0};
    const litryn_margin_protrusion_request q = {
        .tracking = s->tracking, .policy = optical, .keep = keep};
    const litryn_result status = litryn_margin_protrusion_build(a, &q, &r);
    s->protrusion = r.result;
    s->lines[LITRYN_LINE_PROTRUSION] = r.work.lines;
    return status;
}

/* The kept stages of a composition hold what a build of all its lines holds, read in any order,
 * and what they count together. */
static bool stages_right(const litryn_line_compose_result *c, const stages *kept)
{
    stages whole = {0};
    CHECK(stages_make(litryn_allocator_system(), c, false, &whole) == LITRYN_OK);
    CHECK(litryn_justification_equal(kept->spacing, whole.spacing) &&
          litryn_font_expansion_equal(kept->expansion, whole.expansion) &&
          litryn_tracking_equal(kept->tracking, whole.tracking));
    litryn_margin_protrusion_view p;
    litryn_margin_protrusion_view q;
    CHECK(litryn_margin_protrusion_get(kept->protrusion, &p) == LITRYN_OK &&
          litryn_margin_protrusion_get(whole.protrusion, &q) == LITRYN_OK &&
          p.line_count == q.line_count && p.aligned_count == q.aligned_count && p.aligned_count);
    litryn_margin_protrusion_reader edges = {.view = &p};
    litryn_justification_view v;
    CHECK(litryn_justification_get(kept->spacing, &v) == LITRYN_OK && v.line_count);
    litryn_justification_reader reader = {.view = &v};
    size_t moved = 0;
    for (size_t i = v.line_count; i--;)
    {
        const litryn_justification_line l = litryn_justification_line_at(&reader, i);
        CHECK(l.input_line == i);
        for (size_t k = 0; k < l.adjustment_count; ++k)
        {
            const litryn_spacing_adjustment a =
                litryn_justification_adjustment_at(&reader, l.first_adjustment + k);
            CHECK(a.line == i);
            moved += a.kind == LITRYN_SPACING_WORD_SPACE_JUSTIFICATION && a.advance_delta;
        }
        const litryn_margin_protrusion_line e = litryn_margin_protrusion_line_at(&edges, i);
        CHECK(e.input_line == i && e.left_cluster == q.lines[i].left_cluster &&
              e.right_cluster == q.lines[i].right_cluster &&
              e.optical_advance == q.lines[i].optical_advance);
    }
    CHECK(moved && litryn_justification_adjusted_spaces(kept->spacing) == moved &&
          litryn_justification_adjusted_spaces(whole.spacing) == moved);
    CHECK(litryn_font_expansion_expanded_fragments(kept->expansion) ==
          litryn_font_expansion_expanded_fragments(whole.expansion));
    stages_destroy(&whole);
    return true;
}

/* The lines of a composition as a plan's. */
static bool plan_of(const litryn_line_compose_view *v, litryn_line_plan_line *lines)
{
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_line_compose_line l = litryn_line_compose_line_at(v, i);
        lines[i] = (litryn_line_plan_line){.paragraph = l.paragraph,
                                           .logical_start = l.logical_start,
                                           .visible_end = l.logical_start + l.logical_length,
                                           .consumed_boundary = l.consumed_boundary,
                                           .end = l.end};
    }
    return true;
}

/* The composition again, its stages kept, with the takes from `last`; with `failing`, first with
 * each allocation of the stages failing in turn. */
static bool again(setup *s, backend *b, const litryn_line_plan *plan,
                  const litryn_line_compose_result *last, const litryn_line_compose_take *takes,
                  size_t count, bool failing, litryn_line_compose_result **out, stages *kept)
{
    litryn_line_compose_request q = request(s, b, 95);
    const litryn_line_compose_reuse reuse = {
        .previous = last, .takes = takes, .take_count = count, .verify = true};
    q.reuse = last ? &reuse : NULL;
    litryn_line_compose_report c;
    CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &q, plan, &c) == LITRYN_OK &&
          c.result);
    *out = c.result;
    *kept = (stages){0};
    if (failing)
    {
        /* A stage that has no memory leaves the composition without its records. */
        for (size_t fail = 1;; ++fail)
        {
            test_allocator_state a = {.fail_on_attempt = fail};
            stages trial = {0};
            const litryn_result made = stages_make(test_allocator_make(&a), c.result, true, &trial);
            CHECK(made == LITRYN_OK || made == LITRYN_ERROR_OUT_OF_MEMORY);
            for (litryn_line_stage k = 0; k < LITRYN_LINE_STAGES; ++k)
            {
                const bool has[] = {trial.spacing, trial.expansion, trial.tracking,
                                    trial.protrusion};
                CHECK(has[k] == (litryn_line_compose_records(c.result, k) != NULL));
            }
            stages_destroy(&trial);
            litryn_line_compose_destroy(c.result);
            CHECK(!a.live_count && !a.metadata_error);
            CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &q, plan, &c) ==
                      LITRYN_OK &&
                  c.result);
            *out = c.result;
            if (made == LITRYN_OK)
            {
                break;
            }
        }
    }
    CHECK(stages_make(litryn_allocator_system(), c.result, true, kept) == LITRYN_OK);
    return stages_right(c.result, kept);
}

/* Paragraphs of the same words in the same many lines, one of which has some lines composed again
 * between lines taken from wherever they stand alike: on either side of it, from an earlier
 * paragraph, from one that took them itself. Each stage makes the lines composed and no other. */
static bool taken_beside(void)
{
    enum
    {
        WORDS = 1200,
        PARAGRAPHS = 3,
        LINES = PARAGRAPHS * WORDS
    };

    static char text[PARAGRAPHS * (5 * WORDS + 2)];
    static litryn_line_plan_line planned_lines[LINES];
    size_t used = 0;
    for (size_t p = 0; p < PARAGRAPHS; ++p)
    {
        used += p ? (size_t)snprintf(text + used, sizeof(text) - used, "\n\n") : 0;
        for (size_t i = 0; i < WORDS; ++i)
        {
            used += (size_t)snprintf(text + used, sizeof(text) - used, "%s%.*s", i ? " " : "",
                                     (int)(i % 50 == 20 ? 12 : 1 + i * 7 % 3), "wwwwwwwwwwww");
        }
    }
    CHECK(used < sizeof(text));
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report greedy;
    litryn_line_compose_view v;
    CHECK(compose(&s, &b, 95, &greedy, &v));
    const size_t lines = v.line_count / PARAGRAPHS;
    CHECK(v.paragraph_count == PARAGRAPHS && v.line_count == PARAGRAPHS * lines && lines > 256 &&
          v.line_count <= LINES && plan_of(&v, planned_lines));
    const litryn_line_plan plan = {
        .typesetting = s.shaped.result, .lines = planned_lines, .line_count = v.line_count};
    litryn_line_compose_result *last;
    stages was;
    CHECK(again(&s, &b, &plan, NULL, NULL, 0, false, &last, &was));
    CHECK(was.lines[LITRYN_LINE_SPACING] == v.line_count);
    for (size_t at = 0; at <= lines; at += at < 3 || at + 3 >= lines ? 1 : 37)
    {
        const size_t made = at < lines ? 1 + at % 3 : 0;
        const size_t past = at + made < lines ? at + made : lines;
        const size_t other = at % 2 ? 0 : 1; /* Whose lines the ones after them are. */
        litryn_line_compose_take takes[4];
        size_t count = 0;
        takes[count++] = whole_paragraphs(&v, 0, 0, 1);
        if (at)
        {
            takes[count++] = (litryn_line_compose_take){
                .paragraph = 1, .earlier = 1, .line = lines, .earlier_line = lines, .lines = at};
        }
        if (past < lines)
        {
            takes[count++] = (litryn_line_compose_take){.paragraph = 1,
                                                        .earlier = other,
                                                        .line = lines + past,
                                                        .earlier_line = other * lines + past,
                                                        .lines = lines - past};
        }
        takes[count++] = whole_paragraphs(&v, 2, at % 3, 1);
        litryn_line_compose_result *now;
        stages kept;
        CHECK(again(&s, &b, &plan, last, takes, count, at == 1, &now, &kept));
        for (litryn_line_stage k = 0; k < LITRYN_LINE_STAGES; ++k)
        {
            CHECK(kept.lines[k] == past - at);
        }
        CHECK(kept.scalars <= 40 * (past - at));
        CHECK(kept.reads <= past - at && (!kept.reads || kept.first_read >= lines + at));
        /* The lines taken outlive the result they were taken from. */
        stages_destroy(&was);
        litryn_line_compose_destroy(last);
        CHECK(stages_right(now, &kept));
        last = now;
        was = kept;
    }
    stages_destroy(&was);
    litryn_line_compose_destroy(last);
    litryn_line_compose_destroy(greedy.result);
    cleanup(&s);
    return true;
}

/* A composition of a text's first paragraphs, and one of the rest that takes those lines, hold what
 * one of the whole text holds; a plan that only leaves out the last paragraphs is refused. */
static bool first_paragraphs(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "ww www w wwww\n\nw\n\nwww ww w ww wwww", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report greedy;
    litryn_line_compose_view v;
    CHECK(compose(&s, &b, 95, &greedy, &v) && v.paragraph_count == 3);
    litryn_line_plan_line lines[16];
    CHECK(v.line_count <= 16 && plan_of(&v, lines));
    const litryn_line_plan whole = {
        .typesetting = s.shaped.result, .lines = lines, .line_count = v.line_count};
    for (size_t paragraphs = 1; paragraphs < v.paragraph_count; ++paragraphs)
    {
        const litryn_lineflow_paragraph last = litryn_line_compose_paragraph_at(&v, paragraphs - 1);
        litryn_line_plan part = whole;
        part.line_count = last.first_line + last.line_count;
        litryn_line_compose_request q = request(&s, &b, 95);
        litryn_line_compose_report refused = {0};
        CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &q, &part, &refused) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !refused.result);
        part.paragraph_count = paragraphs;
        litryn_line_compose_result *first;
        stages begun;
        CHECK(again(&s, &b, &part, NULL, NULL, 0, paragraphs == 1, &first, &begun));
        litryn_line_compose_view f;
        CHECK(litryn_line_compose_get(first, &f) == LITRYN_OK && f.paragraph_count == paragraphs &&
              f.line_count == part.line_count);
        const litryn_line_compose_take before = whole_paragraphs(&v, 0, 0, paragraphs);
        litryn_line_compose_result *now;
        stages kept;
        CHECK(again(&s, &b, &whole, first, &before, 1, paragraphs == 1, &now, &kept));
        CHECK(kept.lines[LITRYN_LINE_SPACING] == v.line_count - part.line_count);
        stages_destroy(&begun);
        litryn_line_compose_destroy(first);
        CHECK(stages_right(now, &kept) && litryn_line_compose_equal(now, greedy.result));
        stages_destroy(&kept);
        litryn_line_compose_destroy(now);
    }
    litryn_line_compose_destroy(greedy.result);
    cleanup(&s);
    return true;
}

/* A stage's records take memory in proportion to the lines made and few allocations: one line, as
 * a page's header is, takes no block made for a chapter's lines, and a chapter's are packed. A
 * stage is kept once. */
static bool in_proportion(void)
{
    static const char paragraph[] = "some words here\n\n";
    for (size_t paragraphs = 1; paragraphs <= 256; paragraphs *= 256)
    {
        static char text[256 * sizeof(paragraph)];
        for (size_t i = 0; i < paragraphs; ++i)
        {
            memcpy(text + i * (sizeof(paragraph) - 1), paragraph, sizeof(paragraph));
        }
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report c;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 65, &c, &v) && v.line_count >= paragraphs);
        const litryn_justification_request q = {
            .composition = c.result, .policy = space, .keep = true};
        test_allocator_state a = {0};
        litryn_justification_report r;
        litryn_justification_report refused = {0};
        litryn_justification_view j;
        CHECK(litryn_justification_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result && litryn_justification_get(r.result, &j) == LITRYN_OK);
        const size_t records = j.line_count * sizeof(litryn_justification_line) +
                               j.opportunity_count * sizeof(litryn_spacing_opportunity) +
                               j.adjustment_count * sizeof(litryn_spacing_adjustment);
        CHECK(paragraphs > 1
                  ? a.live_bytes < records / 3 && a.live_count <= 11
                  : a.live_bytes <= 1536 + records + 20 * j.line_count && a.live_count <= 6);
        CHECK(litryn_justification_build(litryn_allocator_system(), &q, &refused) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !refused.result);
        litryn_justification_destroy(r.result);
        litryn_line_compose_destroy(c.result);
        CHECK(!a.live_count && !a.metadata_error);
        cleanup(&s);
    }
    return true;
}

/* A composition that reads nothing from its text's shaping shows its records and no piece: its
 * stages are kept all the same. */
static bool without_pieces(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "\\tab\\tab\n\n\\tab", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view v;
    CHECK(compose(&s, &b, 65, &c, &v) && v.line_count == 2 && !v.piece_count);
    stages kept = {0};
    CHECK(stages_make(litryn_allocator_system(), c.result, true, &kept) == LITRYN_OK);
    for (litryn_line_stage k = 0; k < LITRYN_LINE_STAGES; ++k)
    {
        CHECK(kept.lines[k] == v.line_count && litryn_line_compose_records(c.result, k));
    }
    litryn_justification_view j;
    CHECK(litryn_justification_get(kept.spacing, &j) == LITRYN_OK && j.line_count == v.line_count);
    litryn_justification_reader reader = {.view = &j};
    CHECK(litryn_justification_line_at(&reader, 1).input_line == 1);
    stages_destroy(&kept);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

/* How often each of the stand-ins below was given back. */
static unsigned given_back[4];

static void give_back(const struct litryn_run_record *record)
{
    ++given_back[(const char *)(const void *)record - (const char *)(const void *)given_back];
}

/* Run records stand with the lines of the build that composed them, one a line, in whatever order
 * they are kept; each is given back once. */
static bool runs_beside(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc\n\nd", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view v;
    CHECK(compose(&s, &b, 65, &c, &v) && v.line_count == 4);
    const struct litryn_run_record *record[4];
    litryn_line_compose_own own[4];
    for (size_t i = 0; i < 4; ++i)
    {
        record[i] = (const struct litryn_run_record *)(const void *)((const char *)given_back + i);
        own[i] = litryn_line_compose_own_line(c.result, i);
        CHECK(own[i].chunk == c.result && own[i].line == i &&
              !litryn_line_compose_run_record(&own[i]));
    }
    static const size_t order[] = {2, 0, 3};
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(litryn_line_compose_keep_run(&own[order[k]], record[order[k]], give_back) ==
              LITRYN_OK);
    }
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(litryn_line_compose_run_record(&own[i]) == (i == 1 ? NULL : record[i]));
    }
    CHECK(litryn_line_compose_keep_run(&own[2], record[1], give_back) == LITRYN_OK &&
          litryn_line_compose_run_record(&own[2]) == record[1] && given_back[2] == 1);
    litryn_line_compose_destroy(c.result);
    CHECK(given_back[0] == 1 && given_back[1] == 1 && given_back[2] == 1 && given_back[3] == 1);
    cleanup(&s);
    return true;
}

static litryn_result scale_none(void *user, const litryn_font_expansion_policy_request *q,
                                litryn_font_expansion_limit *out)
{
    (void)user;
    (void)q;
    *out = (litryn_font_expansion_limit){0};
    return LITRYN_OK;
}

static litryn_result track_none(void *user, const litryn_tracking_policy_request *q,
                                litryn_tracking_capacity *out)
{
    (void)user;
    (void)q;
    *out = (litryn_tracking_capacity){0};
    return LITRYN_OK;
}

/* What a stage records of a line follows from the line alone: one that can neither scale nor be
 * spaced has the same records whether another line of its text can or none. */
static bool by_the_line_alone(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "wwww www ww wwww www ww w ww www", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report c;
    litryn_line_compose_view v;
    CHECK(compose(&s, &b, 95, &c, &v) && v.line_count > 2);
    litryn_justification_report spaced;
    CHECK(litryn_justification_build(
              litryn_allocator_system(),
              &(litryn_justification_request){.composition = c.result, .policy = space},
              &spaced) == LITRYN_OK &&
          spaced.result);
    litryn_font_expansion_report scaled[2];
    litryn_tracking_report tracked[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_font_expansion_build(
                  litryn_allocator_system(),
                  &(litryn_font_expansion_request){.justification = spaced.result,
                                                   .policy = i ? scale_none : NULL},
                  &scaled[i]) == LITRYN_OK &&
              scaled[i].result);
        CHECK(litryn_tracking_build(litryn_allocator_system(),
                                    &(litryn_tracking_request){.expansion = scaled[i].result,
                                                               .policy = i ? track_none : NULL},
                                    &tracked[i]) == LITRYN_OK &&
              tracked[i].result);
    }
    CHECK(scaled[1].work.opportunities && tracked[1].work.opportunities);
    CHECK(litryn_font_expansion_equal(scaled[0].result, scaled[1].result) &&
          litryn_tracking_equal(tracked[0].result, tracked[1].result));
    litryn_tracking_view t;
    CHECK(litryn_tracking_get(tracked[1].result, &t) == LITRYN_OK && !t.opportunity_count);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_tracking_destroy(tracked[i].result);
        litryn_font_expansion_destroy(scaled[i].result);
    }
    litryn_justification_destroy(spaced.result);
    litryn_line_compose_destroy(c.result);
    cleanup(&s);
    return true;
}

/* Packed records are read back as they were, in any order: words that stay, count on, jump and turn
 * their sign, in blocks whole and begun. What fails leaves nothing. */
static bool packed_as_written(void)
{
    typedef struct record
    {
        size_t stays, counts, jumps;
        int64_t turns;
        litryn_u32 narrow;
        bool flag;
    } record;

    enum
    {
        COUNT = 3 * LITRYN_PACKED_BLOCK + 7
    };

    static record all[COUNT];
    memset(all, 0, sizeof(all)); /* The bytes between fields are compared too. */
    for (size_t i = 0; i < COUNT; ++i)
    {
        all[i].stays = SIZE_MAX - 5;
        all[i].counts = (size_t)UINT32_MAX - 40 + 3 * i;
        all[i].jumps = i % 9 == 4 ? SIZE_MAX : i * 7919 % 70001;
        all[i].turns = (i % 2 ? -1 : 1) * (int64_t)(i * 31);
        all[i].narrow = (litryn_u32)(i % 5);
        all[i].flag = i % 3 == 0;
    }
    static const size_t counts[] = {1, 2, LITRYN_PACKED_BLOCK, LITRYN_PACKED_BLOCK + 1, COUNT};
    for (size_t c = 0; c < sizeof(counts) / sizeof(counts[0]); ++c)
    {
        bool failed = true;
        for (size_t fail = 1; failed; ++fail)
        {
            test_allocator_state a = {.fail_on_attempt = fail};
            litryn_packed_records packed = {0};
            const litryn_result made = litryn_records_pack(&packed, test_allocator_make(&a), all,
                                                           sizeof(record), counts[c]);
            failed = made != LITRYN_OK;
            CHECK(!failed || (made == LITRYN_ERROR_OUT_OF_MEMORY && !packed.count));
            for (size_t i = packed.count; i--;)
            {
                record now;
                litryn_packed_record_read(&packed, i, &now);
                CHECK(!memcmp(&now, &all[i], sizeof(now)));
            }
            CHECK(failed || packed.count == counts[c]);
            CHECK(counts[c] < LITRYN_PACKED_BLOCK ||
                  packed.words.length * sizeof(litryn_u32) < counts[c] * sizeof(record) / 2);
            litryn_packed_records_destroy(&packed);
            CHECK(!a.live_count && !a.metadata_error);
        }
    }
    litryn_packed_records packed = {0};
    CHECK(litryn_records_pack(&packed, litryn_allocator_system(), all, 6, 1) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

int main(void)
{
    if (!packed_as_written() || !taken_beside() || !first_paragraphs() || !in_proportion() ||
        !without_pieces() || !runs_beside() || !by_the_line_alone())
    {
        return 1;
    }
    puts("the stages' records stand with the composition's lines: made once, moved with them");
    return 0;
}
