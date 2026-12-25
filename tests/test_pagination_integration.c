#include "block_geometry_fixture.h"
#include "line_plan.h"
#include "pagination_checks.h"

static uint64_t suite = UINT64_C(14695981039346656037);

typedef struct spacing_state
{
    size_t calls;
} spacing_state;

static litryn_result spacing(void *user, const litryn_block_layout_spacing_request *q,
                             litryn_block_layout_spacing *out)
{
    spacing_state *s = user;
    ++s->calls;
    *out = (litryn_block_layout_spacing){q->paragraph ? 7 : 120, 130};
    return LITRYN_OK;
}

/* Every paragraph and line of a block layout read, folded. */
static uint64_t blocks_hash(litryn_block_layout_reader *r)
{
    uint64_t h = 0;
    for (size_t i = 0; i < r->paragraph_count; ++i)
    {
        const litryn_block_layout_paragraph p = litryn_block_layout_paragraph_at(r, i);
        const int64_t fields[] = {(int64_t)p.input_paragraph,
                                  (int64_t)p.first_line,
                                  (int64_t)p.line_count,
                                  p.before,
                                  p.after,
                                  p.content_start,
                                  p.content_end,
                                  p.outer_end};
        h = bytes(h, fields, sizeof(fields));
    }
    for (size_t i = 0; i < r->line_count; ++i)
    {
        const litryn_block_layout_line l = litryn_block_layout_line_at(r, i);
        const int64_t fields[] = {(int64_t)l.input_line, (int64_t)l.paragraph, l.block_start,
                                  l.baseline, l.block_end};
        h = bytes(h, fields, sizeof(fields));
    }
    return h;
}

/* The most paragraphs a plan's inputs here have. */
#define PLAN_PARAGRAPHS 16u

/* A plan's paragraph inputs as arrays, each optional, of `count` paragraphs, and the records
 * text layout makes of them (plan_use). */
typedef struct plan_inputs
{
    const unsigned char *break_before;
    const litryn_paragraph_keep *keeps;
    const litryn_layout_unit *indents, *hanging_ends, *kept_before;
    const unsigned char *cap_lines;
    const litryn_layout_unit *cap_widths, *cap_pitches;
    const litryn_publishing_flow_split *splits;
    const unsigned char *cells, *row_roles;
    const litryn_layout_unit *row_heights;
    const unsigned *row_spans, *span_columns;
    const bool *grid_align;
    litryn_paragraph_record records[PLAN_PARAGRAPHS];
} plan_inputs;

static litryn_publishing_flow_position plan_position(const void *user, size_t i)
{
    return ((const litryn_publishing_flow_position *)user)[i];
}

typedef struct position_probe
{
    const litryn_publishing_flow_position *positions;
    size_t *reads;
    const litryn_publishing_flow_column *columns; /* One paragraph in each. */
} position_probe;

/* Each paragraph starts where the one before it ended, in that one's column; none moved with
 * others. */
static litryn_publishing_flow_carry probe_carried(const void *user, size_t paragraph, size_t limit)
{
    const position_probe *probe = user;
    (void)limit;
    litryn_publishing_flow_carry carry = {.end = paragraph};
    if (paragraph)
    {
        carry.column = paragraph - 1;
        carry.from = carry.to = probe->columns[paragraph - 1].used;
    }
    return carry;
}

static litryn_publishing_flow_position read_position(const void *user, size_t i)
{
    const position_probe *probe = user;
    ++probe->reads[i];
    return probe->positions[i];
}

static size_t plan_floor(const void *user, size_t i)
{
    return ((const size_t *)user)[i];
}

static const litryn_paragraph_record *plan_input_at(void *user, size_t paragraph)
{
    return &((const plan_inputs *)user)->records[paragraph];
}

/* The plan reads `in`'s records, made from its arrays for `count` paragraphs. */
static bool plan_use(litryn_publishing_flow_plan *plan, plan_inputs *in, size_t count)
{
    if (count > PLAN_PARAGRAPHS)
    {
        return false;
    }
    unsigned has = (in->keeps ? LITRYN_PARAGRAPH_HAS_KEEPS : 0u) |
                   (in->indents ? LITRYN_PARAGRAPH_HAS_INDENTS : 0u) |
                   (in->splits ? LITRYN_PARAGRAPH_HAS_SPLITS : 0u) |
                   (in->cells && in->row_roles ? LITRYN_PARAGRAPH_HAS_ROW_ROLES : 0u) |
                   (in->span_columns ? LITRYN_PARAGRAPH_HAS_SPANS : 0u) |
                   (in->grid_align ? LITRYN_PARAGRAPH_HAS_GRID : 0u);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_paragraph_record *r = &in->records[i];
        *r = (litryn_paragraph_record){.setup = {.first_line_end = SIZE_MAX, .first_floor = -1}};
        r->setup.break_before = in->break_before ? in->break_before[i] : 0;
        r->frame_keep = in->keeps ? in->keeps[i] : (litryn_paragraph_keep){0};
        r->setup.indent = in->indents ? in->indents[i] : 0;
        r->hanging_end = in->indents && in->hanging_ends ? in->hanging_ends[i] : 0;
        r->setup.kept_before = in->kept_before ? in->kept_before[i] : 0;
        if (in->cap_lines && in->cap_lines[i])
        {
            r->setup.cap = (litryn_paragraph_flow_cap){
                .lines = in->cap_lines[i], .width = in->cap_widths[i], .pitch = in->cap_pitches[i]};
        }
        if (in->splits)
        {
            r->setup.split_lanes = in->splits[i].lanes;
            r->split_from_right = in->splits[i].from_right;
            r->split_gutter = in->splits[i].gutter;
            r->split_left = in->splits[i].left;
            r->split_width = in->splits[i].width;
        }
        if (in->cells)
        {
            r->setup.cell = in->cells[i];
            r->setup.row_height = in->row_heights ? in->row_heights[i] : 0;
            r->setup.row_role = in->row_roles ? in->row_roles[i] : LITRYN_PUBLISHING_ROW_BODY;
            r->setup.row_span = in->row_spans ? in->row_spans[i] : 0;
        }
        r->setup.span_columns = in->span_columns ? in->span_columns[i] : 0;
        r->setup.grid_align = in->grid_align && in->grid_align[i];
    }
    plan->record_at = count ? plan_input_at : NULL;
    plan->record_user = in;
    plan->record_has = has;
    return true;
}

static bool inspect(chain *c, const litryn_line_compose_view *cv, bool spaced, int64_t capacity,
                    uint64_t *value, size_t *allocations)
{
    spacing_state state = {0};
    litryn_block_layout_request bq = {
        .geometry = c->g.result, .spacing = spaced ? spacing : NULL, .spacing_user = &state};
    litryn_block_layout_report br;
    litryn_block_layout_reader bv;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK && br.result);
    CHECK(litryn_block_layout_read(br.result, &bv) == LITRYN_OK);
    uint64_t before = lower_snapshot(cv, c);
    uint64_t blocks = blocks_hash(&bv);
    size_t mc = c->metrics;
    size_t sc = c->struts;
    size_t pc = state.calls;
    litryn_pagination_request q = {br.result, capacity};
    litryn_pagination_report r;
    litryn_pagination_view v;
    test_allocator_state a = {0};
    CHECK(litryn_pagination_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_pagination_get(r.result, &v) == LITRYN_OK && page_verify(&bv, &v, &r.work));
    uint64_t h = page_fingerprint(&v, &r.work);
    suite = page_hash(suite, h);
    if (value)
    {
        *value = h;
    }
    if (allocations)
    {
        *allocations = a.attempts;
    }
    if (bv.line_count >= 4096)
    {
        CHECK(r.work.pages == 1024 && r.work.lines_examined == 4096 &&
              r.work.max_lines_per_page == 4);
        CHECK(!r.work.blank_pages && !r.work.overfull_pages && !r.work.snapped_boundaries);
        printf("pagination long: lines=%zu pages=%zu examined=%zu nominal=%zu start=%zu end=%zu "
               "peak=%zu allocations=%zu fingerprint=%016llx\n",
               r.work.lines, r.work.pages, r.work.lines_examined, r.work.nominal_boundaries,
               r.work.exact_line_start_boundaries, r.work.exact_line_end_boundaries,
               r.work.max_lines_per_page, a.attempts, (unsigned long long)h);
    }
    litryn_pagination_destroy(r.result);
    CHECK(!a.live_count && !a.metadata_error);
    CHECK(c->metrics == mc && c->struts == sc && state.calls == pc);
    CHECK(before == lower_snapshot(cv, c));
    CHECK(blocks_hash(&bv) == blocks);
    litryn_block_layout_destroy(br.result);
    return true;
}

static bool physical_lines(void)
{
    const char *texts[] = {
        "",
        "\\strong{}",
        "\\strong{}\n\n\\strong{}",
        "\\newline()\\newline()",
        "ab­",
        "a b c",
        "אבג דהו\n\nabc אבג",
        "a \\format(font-family: \"Other\", font-size: 2em){b}\\newline()c\n\nd"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 2, .alternate_faces = true};
        if (i == 4)
        {
            b.policy_kind = 1;
            b.mark_advance = 50;
        }
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        if (i == 5)
        {
            CHECK(planned(&s, &b, 4, 100, &cr, &cv));
        }
        else
        {
            CHECK(compose(&s, &b, i == 4 ? 10 : 100, &cr, &cv));
        }
        if (i < 3)
            CHECK(cv.paragraph_count == 0 && cv.line_count == 0);
        if (i == 3)
            CHECK(cv.paragraph_count == 1 && cv.line_count == 3);
        /* Immutable lower results remain sufficient after front-end destruction. */
        litryn_syntax_tree_destroy(s.f.syntax);
        s.f.syntax = NULL;
        litryn_token_stream_destroy(s.f.tokens);
        s.f.tokens = NULL;
        litryn_source_destroy(s.f.source);
        s.f.source = NULL;
        uint64_t same = 0;
        for (unsigned adjusted = 0; adjusted < 2; ++adjusted)
        {
            chain c = {0};
            CHECK(derive(cr.result, adjusted != 0, &c));
            if (i == 4)
            {
                CHECK(c.g.work.display_only_lines == 1);
            }
            uint64_t value;
            CHECK(inspect(&c, &cv, i % 2 != 0, 35, &value, NULL));
            if (!adjusted)
            {
                same = value;
            }
            else
            {
                CHECK(value == same);
            }
            if (i == 5 && adjusted)
            {
                CHECK(c.ev.adjustment_count && c.tv.adjustment_count && c.jv.adjustment_count &&
                      c.pv.adjustment_count);
            }
            release(&c);
        }
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    puts("pagination real greedy/planned empty/HardBreak/display-only/RTL/mixed heights; source "
         "detached, horizontal/lower immutable");
    return true;
}

static bool locality_and_long(void)
{
    const size_t counts[] = {0, 100, 1000, 4096};
    uint64_t same = 0;
    size_t same_allocations = 0;
    for (size_t k = 0; k < 4; ++k)
    {
        size_t n = counts[k];
        size_t capacity = k == 3 ? 3 * n + 1 : 7 * n + 20;
        char *text;
        CHECK(litryn_allocate(litryn_allocator_system(), capacity, 1, (void **)&text) == LITRYN_OK);
        size_t at = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const char *part = k == 3 ? "x\n\n" : "other\n\n";
            size_t len = strlen(part);
            memcpy(text + at, part, len);
            at += len;
        }
        if (k == 3)
        {
            at -= 2;
        }
        else
        {
            memcpy(text + at, "target", 6);
            at += 6;
        }
        text[at] = 0;
        setup s = {0};
        backend b = {0};
        CHECK(create(&s.f, text, 0));
        litryn_deallocate(litryn_allocator_system(), text, capacity, 1);
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = n};
        if (k != 3)
        {
            tq.path = &path;
            tq.path_length = 1;
        }
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 100, &cr, &cv));
        chain c = {0};
        CHECK(derive(cr.result, false, &c));
        uint64_t value;
        size_t allocations;
        CHECK(inspect(&c, &cv, k != 3, k == 3 ? 100 : 50, &value, &allocations));
        if (k == 0)
        {
            same = value;
            same_allocations = allocations;
        }
        if (k < 3)
        {
            CHECK(value == same && allocations == same_allocations);
            printf("pagination locality=%zu allocations=%zu fingerprint=%016llx\n", n, allocations,
                   (unsigned long long)value);
        }
        release(&c);
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    return true;
}

static litryn_result thread_spacing(void *user, const litryn_block_layout_spacing_request *q,
                                    litryn_block_layout_spacing *out)
{
    (void)q;
    *out = (litryn_block_layout_spacing){.before = *(const litryn_layout_unit *)user};
    return LITRYN_OK;
}

static bool frame_thread(void)
{
    /* Declaration/z/page order deliberately differs from story flow order. */
    static const char document[] =
        "\\page(p1,width:1in,height:1in,bleed:0in){\n"
        "  "
        "\\frame(f2,x:300in/4294967296,y:200in/4294967296,width:50in/4294967296,height:40in/"
        "4294967296,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(p2,width:1in,height:1in,bleed:0in){\n"
        "  "
        "\\frame(f1,x:10in/4294967296,y:20in/4294967296,width:200in/4294967296,height:40in/"
        "4294967296,inset:0in,gutter:0in,columns:2)\n"
        "}\n"
        "\\story(s,through:[f1,f2]){}\n"
        "\\story(unplaced,through:[]){}\n"
        "\n"
        "\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f); /* Placement does not dereference the former source/authored owners. */
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\\newline()g",
                  0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv) && cv.line_count == 7);
    litryn_line_plan_line selected[7];
    for (size_t i = 0; i < 7; ++i)
    {
        selected[i] = (litryn_line_plan_line){
            .source_index = i,
            .logical_start = litryn_line_compose_line_at(&cv, i).logical_start,
            .visible_end = litryn_line_compose_line_at(&cv, i).logical_start +
                           litryn_line_compose_line_at(&cv, i).logical_length,
            .consumed_boundary = litryn_line_compose_line_at(&cv, i).consumed_boundary,
            .end = litryn_line_compose_line_at(&cv, i).end,
            .measure = i < 4 ? 100 : 50};
    }
    litryn_line_plan plan = {.linebreak = s.breaks.result, .lines = selected, .line_count = 7};
    litryn_line_compose_request cq = {.linebreak = s.breaks.result,
                                      .max_inline_advance = 100,
                                      .resolve_font = font,
                                      .font_user = &b,
                                      .shape = shape,
                                      .shape_user = &b};
    litryn_line_compose_report changed;
    CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &cq, &plan, &changed) ==
              LITRYN_OK &&
          changed.result);
    for (unsigned pass = 0; pass < 2; ++pass)
    {
        chain c = {0};
        const litryn_line_compose_result *input = pass ? changed.result : cr.result;
        CHECK(derive(input, false, &c));
        litryn_line_compose_view before;
        CHECK(litryn_line_compose_get(input, &before) == LITRYN_OK);
        const uint64_t snapshot_before = lower_snapshot(&before, &c);
        litryn_block_layout_request bq = {.geometry = c.g.result};
        litryn_block_layout_report br;
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
        litryn_publishing_flow_request q = {
            .publishing = model.result, .story = 0, .layout = br.result};
        test_allocator_state memory = {0};
        litryn_publishing_flow_result *r;
        CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &r) == LITRYN_OK);
        const size_t attempts = memory.attempts;
        litryn_publishing_flow_view v;
        CHECK(litryn_publishing_flow_get(r, &v) == LITRYN_OK);
        CHECK(v.column_count == 3 && v.line_count == 7 && v.placed_lines == 6 && v.overset &&
              v.first_width_mismatch == (pass ? SIZE_MAX : 4));
        CHECK(v.columns[0].box.frame == 1 && v.columns[0].box.page == 1 &&
              v.columns[0].box.left == 10 && v.columns[1].box.left == 110 &&
              v.columns[2].box.frame == 0 && v.columns[2].box.page == 0 &&
              v.columns[2].box.left == 300);
        for (size_t i = 0; i < 6; ++i)
        {
            const litryn_publishing_flow_line *line = &v.lines[i];
            const litryn_layout_unit top = i < 4 ? 20 : 200;
            CHECK(line->input_line == i && line->column == i / 2 &&
                  line->block_start == top + (litryn_layout_unit)(i % 2) * 20 &&
                  line->baseline == line->block_start + 12 &&
                  line->block_end == line->block_start + 20 &&
                  line->required_measure == (i < 4 ? 100 : 50));
        }
        CHECK(v.lines[6].column == SIZE_MAX && !v.lines[6].required_measure &&
              !v.lines[6].block_start && !v.lines[6].baseline && !v.lines[6].block_end);
        for (size_t i = 0; i < 3; ++i)
            CHECK(v.columns[i].first_line == 2 * i && v.columns[i].line_count == 2 &&
                  v.columns[i].used == 40);
        if (pass)
        {
            litryn_publishing_flow_position positions[7];
            for (size_t i = 0; i < 7; ++i)
            {
                positions[i] = (litryn_publishing_flow_position){
                    .column = i / 2, .block_start = (litryn_layout_unit)(i % 2) * 20};
            }
            litryn_paragraph_keep keep = {.minimum_before = 2, .minimum_after = 2};
            size_t floor = 0;
            litryn_publishing_flow_plan selected_plan = {.position_at = plan_position,
                                                         .position_user = positions,
                                                         .line_count = 7,
                                                         .start_region_at = plan_floor,
                                                         .start_region_user = &floor,
                                                         .start_region_count = 1};
            plan_inputs inputs = {.keeps = &keep};
            CHECK(plan_use(&selected_plan, &inputs, 1));
            q.plan = &selected_plan;
            litryn_publishing_flow_result *selected_flow;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &selected_flow) ==
                  LITRYN_OK);
            litryn_publishing_flow_view sv;
            CHECK(litryn_publishing_flow_get(selected_flow, &sv) == LITRYN_OK && sv.overset &&
                  sv.placed_lines == v.placed_lines && sv.first_width_mismatch == SIZE_MAX &&
                  sv.line_count == v.line_count && sv.column_count == v.column_count);
            for (size_t i = 0; i < sv.line_count; ++i)
            {
                CHECK(sv.lines[i].input_line == v.lines[i].input_line &&
                      sv.lines[i].column == v.lines[i].column &&
                      sv.lines[i].block_start == v.lines[i].block_start &&
                      sv.lines[i].baseline == v.lines[i].baseline &&
                      sv.lines[i].block_end == v.lines[i].block_end &&
                      sv.lines[i].required_measure == v.lines[i].required_measure);
            }
            litryn_publishing_flow_destroy(selected_flow);
            const size_t allocations_before = memory.attempts;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &selected_flow) ==
                  LITRYN_OK);
            const size_t allocation_count = memory.attempts - allocations_before;
            litryn_publishing_flow_destroy(selected_flow);
            for (size_t fail = 1; fail <= allocation_count; ++fail)
            {
                const size_t live = memory.live_count;
                memory.fail_on_attempt = memory.attempts + fail;
                selected_flow = r;
                CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q,
                                                   &selected_flow) == LITRYN_ERROR_OUT_OF_MEMORY &&
                      selected_flow == r && memory.live_count == live && !memory.metadata_error);
            }
            memory.fail_on_attempt = 0;
            for (unsigned change = 0; change < 7; ++change)
            {
                const litryn_publishing_flow_position first = positions[0];
                const litryn_publishing_flow_position last = positions[6];
                if (change == 0)
                    positions[0].column = 4;
                if (change == 1)
                    positions[0].block_start = -1;
                if (change == 2)
                    positions[0].block_start = 1;
                if (change == 3)
                    positions[0].column = 1;
                if (change == 4)
                    positions[6].block_start = 1;
                if (change == 5)
                    selected_plan.line_count = 6;
                if (change == 6)
                    selected_plan.position_at = NULL;
                const size_t live = memory.live_count;
                selected_flow = r;
                CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q,
                                                   &selected_flow) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      selected_flow == r && memory.live_count == live && !memory.metadata_error);
                positions[0] = first;
                positions[6] = last;
                selected_plan.line_count = 7;
                selected_plan.position_at = plan_position;
            }
            /* Correct geometry alone is insufficient: the keeps are checked by physical
             * placement, not optimizer metadata. Columns of two lines cannot keep three before or
             * after a split, so those rules stand aside (LANGUAGE §6) and the plan is placed; a
             * plan without its floors, or with a floor it was not placed from, is refused. */
            for (unsigned invalid = 0; invalid < 5; ++invalid)
            {
                if (invalid == 0)
                    keep.minimum_before = 3;
                if (invalid == 1)
                    keep.minimum_after = 3;
                if (invalid == 2)
                    selected_plan.start_region_count = 0;
                if (invalid == 3)
                    selected_plan.start_region_at = NULL;
                if (invalid == 4)
                    floor = 4;
                CHECK(plan_use(&selected_plan, &inputs, 1));
                const size_t live = memory.live_count;
                selected_flow = r;
                if (invalid < 2)
                {
                    CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q,
                                                       &selected_flow) == LITRYN_OK &&
                          selected_flow != r);
                    litryn_publishing_flow_destroy(selected_flow);
                    CHECK(memory.live_count == live && !memory.metadata_error);
                }
                else
                {
                    CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q,
                                                       &selected_flow) ==
                              LITRYN_ERROR_INVALID_ARGUMENT &&
                          selected_flow == r && memory.live_count == live &&
                          !memory.metadata_error);
                }
                keep = (litryn_paragraph_keep){.minimum_before = 2, .minimum_after = 2};
                CHECK(plan_use(&selected_plan, &inputs, 1));
                selected_plan.start_region_at = plan_floor;
                selected_plan.start_region_count = 1;
                floor = 0;
            }
            q.plan = NULL;
        }
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            memory.fail_on_attempt = memory.attempts + fail;
            litryn_publishing_flow_result *out = r;
            const size_t live = memory.live_count;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &out) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  out == r);
            CHECK(memory.live_count == live && !memory.metadata_error);
        }
        memory.fail_on_attempt = 0;
        const size_t before_invalid = memory.attempts;
        q.story = 2;
        litryn_publishing_flow_result *invalid = r;
        CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &invalid) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              invalid == r && memory.attempts == before_invalid);
        q.story = 0;
        /* A before-space at the first column's top is dropped (LANGUAGE §7), however large:
         * every line stands where it does without it. */
        litryn_publishing_flow_view plain;
        CHECK(litryn_publishing_flow_get(r, &plain) == LITRYN_OK);
        for (unsigned large = 0; large < 2; ++large)
        {
            const litryn_layout_unit lead = large ? INT64_MAX - 140 : 45;
            bq.spacing = thread_spacing;
            bq.spacing_user = (void *)&lead;
            litryn_block_layout_report spaced;
            CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &spaced) == LITRYN_OK);
            q.layout = spaced.result;
            litryn_publishing_flow_result *with_spacing;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &with_spacing) ==
                  LITRYN_OK);
            CHECK(litryn_publishing_flow_get(with_spacing, &v) == LITRYN_OK && v.overset &&
                  v.placed_lines == plain.placed_lines &&
                  v.first_width_mismatch == plain.first_width_mismatch &&
                  v.line_count == plain.line_count);
            for (size_t i = 0; i < v.line_count; ++i)
                CHECK(v.lines[i].column == plain.lines[i].column &&
                      v.lines[i].block_start == plain.lines[i].block_start &&
                      v.lines[i].block_end == plain.lines[i].block_end);
            for (size_t i = 0; i < v.column_count; ++i)
                CHECK(v.columns[i].used == plain.columns[i].used &&
                      v.columns[i].line_count == plain.columns[i].line_count);
            litryn_publishing_flow_destroy(with_spacing);
            litryn_block_layout_destroy(spaced.result);
        }
        q.layout = br.result;
        q.story = 1;
        litryn_publishing_flow_result *unplaced;
        CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &unplaced) ==
              LITRYN_OK);
        CHECK(litryn_publishing_flow_get(unplaced, &v) == LITRYN_OK && !v.column_count &&
              !v.placed_lines && v.overset && v.first_width_mismatch == SIZE_MAX);
        litryn_publishing_flow_destroy(unplaced);
        litryn_publishing_flow_destroy(r);
        CHECK(!memory.live_count && !memory.metadata_error &&
              snapshot_before == lower_snapshot(&before, &c));
        litryn_block_layout_destroy(br.result);
        release(&c);
    }
    litryn_line_compose_destroy(changed.result);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    /* Actual larger native metrics cannot be clipped into a smaller frame. The
     * short line after an unplaceable line must not jump ahead of the story. */
    s = (setup){0};
    b = (backend){0};
    CHECK(prepare(&s, "a\\newline()\\format(font-size:4em){b}\\newline()c", 0, &b,
                  LITRYN_TYPESETTING_LTR));
    CHECK(compose(&s, &b, 100, &cr, &cv) && cv.line_count == 3);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    CHECK(c.gv.lines[1].above_baseline + c.gv.lines[1].below_baseline == 44);
    litryn_block_layout_request bq = {.geometry = c.g.result};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    litryn_publishing_flow_request q = {
        .publishing = model.result, .story = 0, .layout = br.result};
    litryn_publishing_flow_result *r;
    litryn_publishing_flow_view v;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          litryn_publishing_flow_get(r, &v) == LITRYN_OK);
    CHECK(v.overset && v.placed_lines == 1 && v.lines[1].column == SIZE_MAX &&
          v.lines[2].column == SIZE_MAX && v.first_width_mismatch == 1 && v.mismatch_column == 2);
    litryn_publishing_flow_destroy(r);
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing thread: real native lines, exact columns, width mismatch, overset and failure "
         "atomicity");
    return true;
}

static litryn_result transition_spacing(void *user, const litryn_block_layout_spacing_request *q,
                                        litryn_block_layout_spacing *out)
{
    (void)user;
    (void)q;
    *out = (litryn_block_layout_spacing){.before = 3, .after = 5};
    return LITRYN_OK;
}

/* What an edit of a text's paragraphs left standing, for a flow that takes from the last one: each
 * run of bits of `changed` a stretch, its paragraphs and lines as many as they were. */
typedef struct changed_paragraphs
{
    litryn_edit_range paragraphs[4], lines[4];
    size_t moved[4];
    litryn_paragraph_stretches stretches;
} changed_paragraphs;

static bool change_paragraphs(changed_paragraphs *c, const litryn_block_layout_result *layout,
                              unsigned changed)
{
    litryn_block_layout_reader blocks;
    size_t count = 0;
    *c = (changed_paragraphs){0};
    CHECK(litryn_block_layout_read(layout, &blocks) == LITRYN_OK);
    for (size_t p = 0; p < blocks.paragraph_count; ++p)
    {
        if (!(changed >> p & 1u))
            continue;
        const litryn_block_layout_paragraph at = litryn_block_layout_paragraph_at(&blocks, p);
        if (!count || c->paragraphs[count - 1].end != p)
        {
            CHECK(count < 4);
            c->paragraphs[count].start = p;
            c->lines[count++].start = at.first_line;
        }
        c->paragraphs[count - 1].end = p + 1;
        c->lines[count - 1].end = at.first_line + at.line_count;
        ++c->paragraphs[count - 1].length;
        c->lines[count - 1].length += at.line_count;
    }
    c->stretches =
        (litryn_paragraph_stretches){{c->paragraphs, c->moved, count}, {c->lines, c->moved, count}};
    return true;
}

/* A flow that took from `last` as the bits of `placed` say: those paragraphs placed one by one, the
 * others taken; and each line outside its line_changes, those of the others, that flow's line in
 * the same place. */
static bool took(const litryn_publishing_flow_result *flow,
                 const litryn_publishing_flow_result *last, unsigned placed)
{
    litryn_publishing_flow_view v;
    litryn_block_layout_reader blocks;
    litryn_publishing_flow_lines now;
    litryn_publishing_flow_lines was;
    CHECK(litryn_publishing_flow_get(flow, &v) == LITRYN_OK &&
          litryn_block_layout_read(v.layout, &blocks) == LITRYN_OK &&
          litryn_publishing_flow_read(flow, &now) == LITRYN_OK &&
          litryn_publishing_flow_read(last, &was) == LITRYN_OK);
    unsigned runs = 0;
    size_t count = 0;
    for (size_t k = 0; k < v.placed_run_count; ++k)
    {
        const litryn_publishing_flow_run run = v.placed_runs[k];
        CHECK(run.from < run.end && run.end <= blocks.paragraph_count &&
              run.first_line == litryn_block_layout_paragraph_at(&blocks, run.from).first_line);
        for (size_t p = run.from; p < run.end; ++p, ++count)
            runs |= 1u << p;
    }
    if (runs != placed)
        fprintf(stderr, "placed %x, not %x\n", runs, placed);
    CHECK(runs == placed && v.placed_paragraphs == count &&
          v.taken_paragraphs == blocks.paragraph_count - count);
    for (size_t p = 0; p < blocks.paragraph_count; ++p)
    {
        const litryn_block_layout_paragraph at = litryn_block_layout_paragraph_at(&blocks, p);
        for (size_t i = at.first_line; i < at.first_line + at.line_count; ++i)
        {
            const size_t k = litryn_edit_index_last(&v.line_changes, i, NULL);
            CHECK((k == SIZE_MAX) == (placed >> p & 1u));
            if (k != SIZE_MAX)
            {
                const litryn_publishing_flow_line a = litryn_publishing_flow_line_at(&now, i);
                const litryn_publishing_flow_line b = litryn_publishing_flow_line_at(&was, k);
                CHECK(a.column == b.column && a.block_start == b.block_start &&
                      a.baseline == b.baseline && a.block_end == b.block_end && a.left == b.left &&
                      a.right == b.right);
            }
        }
    }
    return true;
}

static bool transition_model(bool longer, litryn_publishing_report *model)
{
    static const char pattern[] = "\\page(p1,width:1in,height:1in,bleed:0in){\n"
                                  "  "
                                  "\\frame(c,x:0in,y:0in,width:200in/4294967296,height:40in/"
                                  "4294967296,inset:0in,gutter:0in,columns:2)\n"
                                  "}\n"
                                  "\\page(p2,width:1in,height:1in,bleed:0in){\n"
                                  "  "
                                  "\\frame(a,x:0in,y:0in,width:200in/4294967296,height:40in/"
                                  "4294967296,inset:0in,gutter:0in,columns:2)\n"
                                  "  "
                                  "\\frame(b,x:0in,y:0in,width:100in/4294967296,height:40in/"
                                  "4294967296,inset:0in,gutter:0in,columns:1)\n"
                                  "}\n"
                                  "%s\\story(s,through:[a,b,c%s]){}\n";
    static const char extra[] = "\\page(p3,width:1in,height:1in,bleed:0in){"
                                "\\frame(d,x:0in,y:0in,width:100in/4294967296,height:40in/"
                                "4294967296,inset:0in,gutter:0in,columns:1)}\n";
    char document[sizeof(pattern) + sizeof(extra)];
    const int written =
        snprintf(document, sizeof(document), pattern, longer ? extra : "", longer ? ",d" : "");
    CHECK(written > 0 && (size_t)written < sizeof(document));
    fixture f;
    CHECK(create(&f, document, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, model) == LITRYN_OK &&
          model->result);
    destroy(&f);
    return true;
}

static bool frame_transitions(void)
{
    litryn_publishing_report model;
    CHECK(transition_model(false, &model));
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc\n\nd", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv) && cv.line_count == 4 && cv.paragraph_count == 4);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    litryn_block_layout_request bq = {.geometry = c.g.result, .spacing = transition_spacing};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    /* Independent literal placements: two columns, another frame on the same
     * page, then two columns on a different page. Page order is reversed. */
    static const size_t destinations[][4] = {
        {0, 1, 2, 3}, {0, 2, 3, 5}, {0, 3, 5, 5}, {3, 5, 5, 5}};
    static const litryn_layout_unit starts[][4] = {
        {0, 0, 0, 0}, {0, 0, 0, 3}, {0, 3, 3, 31}, {3, 3, 41, 69}};
    for (size_t row = 0; row < 4; ++row)
    {
        unsigned char transitions[4] = {0, (unsigned char)(row + 1), (unsigned char)(row + 1),
                                        (unsigned char)(row + 1)};
        if (row == 3)
            for (size_t i = 0; i < 4; ++i)
                transitions[i] = 3;
        litryn_publishing_flow_position positions[4];
        for (size_t i = 0; i < 4; ++i)
            positions[i] = (litryn_publishing_flow_position){.column = destinations[row][i],
                                                             .block_start = starts[row][i]};
        litryn_paragraph_keep keeps[4] = {{.minimum_before = 8, .minimum_after = 8}, {0}, {0}, {0}};
        litryn_publishing_flow_plan plan = {.position_at = plan_position,
                                            .position_user = positions,
                                            .line_count = 4,
                                            .start_region_at = plan_floor,
                                            .start_region_user = destinations[row],
                                            .start_region_count = 4};
        plan_inputs inputs = {.break_before = transitions, .keeps = keeps};
        CHECK(plan_use(&plan, &inputs, 4));
        litryn_publishing_flow_request q = {
            .publishing = model.result, .layout = br.result, .plan = &plan};
        test_allocator_state memory = {0};
        litryn_publishing_flow_result *result;
        CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &result) == LITRYN_OK);
        const size_t attempts = memory.attempts;
        litryn_publishing_flow_view v;
        CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && v.line_count == 4 &&
              v.column_count == 5 && v.overset == (row != 0));
        for (size_t i = 0; i < 4; ++i)
        {
            const bool placed = destinations[row][i] < 5;
            CHECK(v.lines[i].column == (placed ? destinations[row][i] : SIZE_MAX) &&
                  v.lines[i].block_start == (placed ? starts[row][i] : 0) &&
                  v.lines[i].block_end == (placed ? starts[row][i] + (i % 2 ? 30 : 20) : 0));
        }
        const size_t live = memory.live_count;
        if (row == 0)
        {
            /* Only the declared paragraph needs placement: the next one starting where the last
             * flow's did certifies the rest. The last flow holds no lines either. */
            size_t reads[4] = {0};
            const position_probe probe = {positions, reads, v.columns};
            litryn_publishing_flow_plan observed = plan;
            observed.plain = true;
            observed.carried_at = probe_carried;
            observed.position_at = read_position;
            observed.position_user = &probe;
            litryn_publishing_flow_request patch = q;
            patch.plan = &observed;
            litryn_publishing_flow_result *follows = NULL;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &patch, &follows) ==
                  LITRYN_OK);
            litryn_publishing_flow_view fv;
            CHECK(litryn_publishing_flow_get(follows, &fv) == LITRYN_OK && !fv.lines &&
                  fv.line_count == 4 && fv.placed_paragraphs == 4 && !fv.taken_paragraphs &&
                  litryn_publishing_flow_equal(result, follows));
            changed_paragraphs changed;
            CHECK(change_paragraphs(&changed, br.result, 2));
            patch.previous = follows;
            patch.stretches = &changed.stretches;
            memset(reads, 0, sizeof(reads));
            litryn_publishing_flow_result *placed = NULL;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &patch, &placed) ==
                  LITRYN_OK);
            /* Placing it reads its line, and the keeps check that line and the one before it. */
            CHECK(reads[1] && !reads[2] && !reads[3]);
            CHECK(took(placed, follows, 2) && litryn_publishing_flow_equal(result, placed));
            litryn_publishing_flow_destroy(placed);
            /* A column more or less past the text's end affects none of its placement. */
            litryn_publishing_report longer;
            CHECK(transition_model(true, &longer));
            litryn_publishing_flow_request cold = patch;
            cold.publishing = longer.result;
            cold.previous = NULL;
            litryn_publishing_flow_result *expanded = NULL;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &cold, &expanded) ==
                  LITRYN_OK);
            for (size_t shrink = 0; shrink < 2; ++shrink)
            {
                patch.previous = shrink ? expanded : follows;
                patch.publishing = shrink ? model.result : longer.result;
                memset(reads, 0, sizeof(reads));
                CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &patch, &placed) ==
                      LITRYN_OK);
                CHECK(reads[1] && !reads[2] && !reads[3]);
                CHECK(took(placed, patch.previous, 2) &&
                      litryn_publishing_flow_equal(shrink ? result : expanded, placed));
                litryn_publishing_flow_destroy(placed);
            }
            litryn_publishing_flow_destroy(expanded);
            litryn_publishing_flow_destroy(follows);
            litryn_publishing_report_destroy(&longer);
            CHECK(memory.live_count == live && !memory.metadata_error);
        }
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            memory.fail_on_attempt = memory.attempts + fail;
            litryn_publishing_flow_result *marker = result;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &marker) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  marker == result && memory.live_count == live && !memory.metadata_error);
        }
        memory.fail_on_attempt = 0;
        {
            /* A position its transitions do not make is refused. */
            litryn_publishing_flow_result *marker = result;
            ++positions[1].block_start;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &marker) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  marker == result && memory.live_count == live && !memory.metadata_error);
            positions[1].block_start = starts[row][1];
        }
        /* All complete one-line paragraphs satisfy split minima. A keep-next
         * request, however, cannot cross these physical/virtual boundaries. */
        keeps[0].with_next = true;
        CHECK(plan_use(&plan, &inputs, 4));
        litryn_publishing_flow_result *marker = result;
        CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &marker) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              marker == result && memory.live_count == live);
        litryn_publishing_flow_destroy(result);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing transitions: exact column/frame/page destinations, spacing and overset");
    return true;
}

typedef struct column_space
{
    litryn_layout_unit before[4], after[4];
} column_space;

static litryn_result column_spacing(void *user, const litryn_block_layout_spacing_request *q,
                                    litryn_block_layout_spacing *out)
{
    const column_space *s = user;
    *out = (litryn_block_layout_spacing){.before = s->before[q->input_paragraph],
                                         .after = s->after[q->input_paragraph]};
    return LITRYN_OK;
}

/* LANGUAGE §7, checked independently of the optimizer on literal plans: a column's top drops
 * a before-space but its kept part, except after an explicit page break; spacing never crosses a
 * column's end. Without a plan, placement agrees where there are no breaks and no kept parts. */
static bool column_top_spacing(void)
{
    static const char document[] = "\\page(p1,width:1in,height:1in,bleed:0in){\n"
                                   "  "
                                   "\\frame(a,x:0in,y:0in,width:200in/4294967296,height:100in/"
                                   "4294967296,inset:0in,gutter:0in,columns:2)\n"
                                   "}\n"
                                   "\\page(p2,width:1in,height:1in,bleed:0in){\n"
                                   "  "
                                   "\\frame(b,x:0in,y:0in,width:100in/4294967296,height:100in/"
                                   "4294967296,inset:0in,gutter:0in,columns:1)\n"
                                   "}\n"
                                   "\\story(s,through:[a,b]){}\n"
                                   "\n"
                                   "\n"
                                   "\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc\n\nd", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv) && cv.line_count == 4 && cv.paragraph_count == 4);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));

    /* Lines 20, 30, 20 and 30 high; columns 100 high: two on page p1, then one on p2. */
    static const struct
    {
        column_space space;
        unsigned char transitions[4];
        litryn_layout_unit kept;
        bool opens_page;
        size_t column[4];
        litryn_layout_unit start[4];
    } cases[] = {
        /* The first column's top drops the space; within a column it stays. */
        {{{6, 6, 6, 6}, {0}}, {0}, 0, false, {0, 0, 0, 1}, {0, 26, 62, 0}},
        /* An after-space cut at the column's end; the next top drops the before-space. */
        {{{6, 30, 6, 6}, {0, 50, 0, 0}}, {0}, 0, false, {0, 0, 1, 1}, {0, 50, 0, 26}},
        /* A before-space wider than the rest of the column is cut there. */
        {{{6, 6, 90, 6}, {0}}, {0}, 0, false, {0, 0, 1, 1}, {0, 26, 0, 26}},
        /* Kept parts at the tops of the flow and after a column break; a page break keeps all. */
        {{{6, 6, 6, 6}, {0}}, {0, 1, 3, 0}, 2, false, {0, 1, 2, 2}, {2, 2, 6, 32}},
        /* A frame break drops it. */
        {{{6, 6, 6, 6}, {0}}, {0, 2, 0, 0}, 0, false, {0, 2, 2, 2}, {0, 0, 36, 62}},
        /* A story that opens its page (a paginate's text) keeps it at the first column's top
         * only. */
        {{{6, 6, 6, 6}, {0}}, {0}, 0, true, {0, 0, 0, 1}, {6, 32, 68, 0}},
        {{{6, 6, 6, 6}, {0}}, {0, 1, 0, 0}, 0, true, {0, 1, 1, 1}, {6, 0, 36, 62}},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        litryn_block_layout_request bq = {.geometry = c.g.result,
                                          .spacing = column_spacing,
                                          .spacing_user = (void *)&cases[k].space};
        litryn_block_layout_report br;
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
        litryn_publishing_flow_position positions[4];
        for (size_t i = 0; i < 4; ++i)
            positions[i] = (litryn_publishing_flow_position){.column = cases[k].column[i],
                                                             .block_start = cases[k].start[i]};
        litryn_layout_unit kept[4];
        for (size_t i = 0; i < 4; ++i)
            kept[i] = cases[k].kept;
        unsigned char transitions[4];
        memcpy(transitions, cases[k].transitions, sizeof(transitions));
        litryn_publishing_flow_plan plan = {.position_at = plan_position,
                                            .position_user = positions,
                                            .line_count = 4,
                                            .opens_page = cases[k].opens_page};
        plan_inputs inputs = {.break_before = transitions,
                              .kept_before = cases[k].kept ? kept : NULL};
        CHECK(plan_use(&plan, &inputs, 4));
        litryn_publishing_flow_request q = {
            .publishing = model.result, .layout = br.result, .plan = &plan};
        litryn_publishing_flow_result *result;
        CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
        litryn_publishing_flow_view v;
        CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && v.line_count == 4 &&
              v.column_count == 3 && !v.overset);
        for (size_t i = 0; i < 4; ++i)
            CHECK(v.lines[i].column == cases[k].column[i] &&
                  v.lines[i].block_start == cases[k].start[i]);
        litryn_publishing_flow_destroy(result);
        /* A start that keeps a dropped space, or carries a cut one, is refused. */
        for (size_t i = 0; i < 4; ++i)
        {
            positions[i].block_start += 6;
            litryn_publishing_flow_result *refused = NULL;
            CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &refused) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  !refused);
            positions[i].block_start = cases[k].start[i];
        }
        kept[0] = cases[k].space.before[0] + 1;
        inputs.kept_before = kept;
        CHECK(plan_use(&plan, &inputs, 4));
        litryn_publishing_flow_result *refused = NULL;
        CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &refused) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !refused);
        if (!cases[k].kept && !cases[k].opens_page && !cases[k].transitions[1] &&
            !cases[k].transitions[2])
        {
            /* Without a plan: the same columns and starts. */
            q.plan = NULL;
            CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) ==
                      LITRYN_OK &&
                  litryn_publishing_flow_get(result, &v) == LITRYN_OK && !v.overset);
            for (size_t i = 0; i < 4; ++i)
                CHECK(v.lines[i].column == cases[k].column[i] &&
                      v.lines[i].block_start == cases[k].start[i]);
            litryn_publishing_flow_destroy(result);
        }
        litryn_block_layout_destroy(br.result);
    }
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing spacing: column tops drop before-space except after a page break, kept "
         "parts stay, spacing is cut at a column's end");
    return true;
}

/* A plan's balanced frame (`column-balance`), checked independently of the optimizer: its columns
 * hold its extent for fit, spacing and tops; it must be every column of one frame, two or more,
 * below their extent, and hold the last line with nothing overset. */
static bool balanced_columns(void)
{
    static const char document[] =
        "\\page(p1,width:1in,height:1in,bleed:0in){\n"
        "  "
        "\\frame(a,x:0in,y:0in,width:200in/4294967296,height:100in/"
        "4294967296,inset:0in,gutter:0in,columns:2,column-balance:true)\n"
        "}\n"
        "\\page(p2,width:1in,height:1in,bleed:0in){\n"
        "  "
        "\\frame(b,x:0in,y:0in,width:100in/4294967296,height:100in/"
        "4294967296,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[a,b]){}\n"
        "\n"
        "\n"
        "\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    litryn_publishing_view graph;
    CHECK(litryn_publishing_get(model.result, &graph) == LITRYN_OK && graph.frame_count == 2 &&
          litryn_publishing_frame_at(graph.order, 0).definition->column_balance &&
          !litryn_publishing_frame_at(graph.order, 1).definition->column_balance);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc\n\nd", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv) && cv.line_count == 4 && cv.paragraph_count == 4);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    const column_space space = {{0}, {0}};
    litryn_block_layout_request bq = {
        .geometry = c.g.result, .spacing = column_spacing, .spacing_user = (void *)&space};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    /* Lines 20, 30, 20 and 30 high: two in each column of a, each holding 50. */
    litryn_publishing_flow_position positions[4] = {
        {0, 0, 0, 0}, {0, 20, 0, 0}, {1, 0, 0, 0}, {1, 20, 0, 0}};
    litryn_publishing_flow_plan plan = {.position_at = plan_position,
                                        .position_user = positions,
                                        .line_count = 4,
                                        .balance = {0, 2, 50}};
    litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = br.result, .plan = &plan};
    litryn_publishing_flow_result *result;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
    litryn_publishing_flow_view v;
    CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && !v.overset &&
          v.balance.column_count == 2 && v.balance.extent == 50 && v.columns[0].used == 50 &&
          v.columns[1].used == 50);
    for (size_t i = 0; i < 4; ++i)
        CHECK(v.lines[i].column == positions[i].column);
    litryn_publishing_flow_destroy(result);
    /* A limit the lines do not fit, one not below the box, a column short of the frame or past
     * it, a lone column, and one not starting its frame: refused. */
    const litryn_publishing_flow_balance refused[] = {{0, 2, 49},  {0, 2, 0},  {0, 2, 100},
                                                      {0, 2, 101}, {0, 1, 50}, {1, 1, 50},
                                                      {1, 2, 50},  {0, 3, 50}, {3, 2, 50}};
    for (size_t k = 0; k < sizeof(refused) / sizeof(*refused); ++k)
    {
        plan.balance = refused[k];
        result = NULL;
        CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !result);
    }
    /* The unbalanced positions under the limit: the third line starts a full column. */
    litryn_publishing_flow_position unbalanced[4] = {
        {0, 0, 0, 0}, {0, 20, 0, 0}, {0, 50, 0, 0}, {0, 70, 0, 0}};
    plan.position_user = unbalanced;
    plan.balance = (litryn_publishing_flow_balance){0, 2, 50};
    result = NULL;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !result);
    plan.balance = (litryn_publishing_flow_balance){0};
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
    litryn_publishing_flow_destroy(result);
    /* Only the frame holding the last line balances: here it is b. */
    litryn_publishing_flow_position later[4] = {
        {0, 0, 0, 0}, {0, 20, 0, 0}, {1, 0, 0, 0}, {2, 0, 0, 0}};
    plan.position_user = later;
    plan.balance = (litryn_publishing_flow_balance){0, 2, 50};
    result = NULL;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !result);
    plan.balance = (litryn_publishing_flow_balance){0};
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
    litryn_publishing_flow_destroy(result);
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing balance: a balanced frame's extent holds for fit and tops; a limit the "
         "lines exceed, or on another frame, is refused");
    return true;
}

/* A plan's split paragraph (`split`, LANGUAGE §4), checked independently of the optimizer: its
 * lines run down each lane from the band's top in order, the lanes the narrowest column's width
 * less the gutters over their count, from the column's left or, right to left, its right; each
 * line's box is its lane from the band's top to its bottom, and the column has used the band; in
 * a table's cell, the lanes stand likewise in the cell's content. Lanes out of order, a line off
 * its lane's place, a measure not the lane's, a lane on a paragraph that is not split or in the
 * overset suffix, and lanes with no width are refused. */
static bool split_plans(void)
{
    static const char document[] =
        "\\page(p1,width:1in,height:1in,bleed:0in){\n"
        "  \\frame(a,x:0in,y:0in,width:100in/4294967296,height:100in/4294967296,inset:0in,"
        "columns:1)\n"
        "}\n"
        "\\story(s,through:[a]){}\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\\newline()b\\newline()c\\newline()d", 0, &b, LITRYN_TYPESETTING_LTR));
    for (unsigned measure = 45; measure <= 50; measure += 5)
    {
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, measure, &cr, &cv) && cv.line_count == 4 && cv.paragraph_count == 1);
        chain c = {0};
        CHECK(derive(cr.result, false, &c));
        const column_space space = {{0}, {0}};
        litryn_block_layout_request bq = {
            .geometry = c.g.result, .spacing = column_spacing, .spacing_user = (void *)&space};
        litryn_block_layout_report br;
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
        litryn_block_layout_reader blocks;
        CHECK(litryn_block_layout_read(br.result, &blocks) == LITRYN_OK && blocks.line_count == 4);
        litryn_layout_unit h[4];
        for (size_t i = 0; i < 4; ++i)
            h[i] = litryn_block_layout_line_at(&blocks, i).block_end -
                   litryn_block_layout_line_at(&blocks, i).block_start;
        const litryn_layout_unit band = h[0] + h[1] > h[2] + h[3] ? h[0] + h[1] : h[2] + h[3];
        CHECK(band <= 100);
        litryn_publishing_flow_position positions[4] = {
            {0, 0, 0, 0}, {0, h[0], 0, 0}, {0, 0, 1, 0}, {0, h[2], 1, 0}};
        litryn_publishing_flow_split splits[1] = {{.lanes = 2, .gutter = 10}};
        litryn_publishing_flow_plan plan = {
            .position_at = plan_position, .position_user = positions, .line_count = 4};
        plan_inputs inputs = {.splits = splits};
        CHECK(plan_use(&plan, &inputs, 1));
        litryn_publishing_flow_request q = {
            .publishing = model.result, .layout = br.result, .plan = &plan};
        /* In a table's cell, its lanes stand in the cell's content: 98 wide from 2, 8 apart. */
        const unsigned char cells[1] = {LITRYN_PUBLISHING_CELL_OPENS | LITRYN_PUBLISHING_CELL_TOP |
                                        LITRYN_PUBLISHING_CELL_CLOSES |
                                        LITRYN_PUBLISHING_ROW_OPENS | LITRYN_PUBLISHING_ROW_CLOSES |
                                        LITRYN_PUBLISHING_TABLE_OPENS |
                                        LITRYN_PUBLISHING_TABLE_CLOSES};
        const litryn_layout_unit row_heights[1] = {0};
        const litryn_paragraph_keep cell_keeps[1] = {{0}};
        for (unsigned variant = 0; measure == 45 && variant < 4; ++variant)
        {
            const unsigned right = variant & 1u, cell = variant >> 1;
            splits[0] = cell ? (litryn_publishing_flow_split){2, right != 0, 8, 2, 98}
                             : (litryn_publishing_flow_split){2, right != 0, 10, 0, 0};
            inputs.cells = cell ? cells : NULL;
            inputs.row_heights = cell ? row_heights : NULL;
            inputs.keeps = cell ? cell_keeps : NULL;
            CHECK(plan_use(&plan, &inputs, 1));
            litryn_publishing_flow_result *result;
            CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) ==
                  LITRYN_OK);
            litryn_publishing_flow_view v;
            CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && !v.overset &&
                  v.columns[0].used == band);
            for (size_t i = 0; i < 4; ++i)
            {
                const litryn_layout_unit left = (i < 2) != (right != 0) ? (cell ? 2 : 0) : 55;
                CHECK(v.lines[i].column == 0 && v.lines[i].lane == i / 2 &&
                      v.lines[i].left == left && v.lines[i].right == left + 45 &&
                      v.lines[i].top == 0 && v.lines[i].bottom == band &&
                      v.lines[i].block_start == positions[i].block_start &&
                      v.lines[i].required_measure == 45);
            }
            litryn_publishing_flow_destroy(result);
        }

        inputs.cells = NULL;
        inputs.row_heights = NULL;
        inputs.keeps = NULL;

        /* Refused: a measure not the lane's; then, at the lane's, tampered plans. */
        const struct
        {
            size_t line;
            litryn_publishing_flow_position at;
            litryn_publishing_flow_split split;
        } tampered[] = {
            {0, {0, 0, 0, 0}, {2, false, 10, 0, 0}},    /* At 50 wide: the lane is 45. */
            {2, {0, 0, 2, 0}, {2, false, 10, 0, 0}},    /* A third lane of two. */
            {3, {0, 0, 1, 0}, {2, false, 10, 0, 0}},    /* Not below the lane's line before it. */
            {2, {0, h[1], 1, 0}, {2, false, 10, 0, 0}}, /* Not at the band's top. */
            {3, {0, 0, 0, 0}, {2, false, 10, 0, 0}},    /* Lane one, then lane zero again. */
            {0, {0, 0, 0, 0}, {2, false, 100, 0, 0}},   /* Gutters leave the lanes no width. */
            {0, {0, 0, 0, 0}, {17, false, 1, 0, 0}},    /* Seventeen lanes. */
            {2, {0, 0, 1, 0}, {0, false, 0, 0, 0}},  /* A lane on a paragraph that is not split. */
            {0, {1, 0, 1, 0}, {2, false, 10, 0, 0}}, /* A lane in the overset suffix. */
            {0, {0, 0, 0, 0}, {2, false, 8, 2, 98}}, /* A cell's lanes in no cell. */
        };

        for (size_t k = measure == 45; k < sizeof(tampered) / sizeof(*tampered); ++k)
        {
            if (measure == 50 && k)
                break;
            litryn_publishing_flow_position changed[4];
            memcpy(changed, positions, sizeof(changed));
            changed[tampered[k].line] = tampered[k].at;
            if (k == 8)
                changed[1] = changed[2] = changed[3] =
                    (litryn_publishing_flow_position){1, 0, 0, 0};
            splits[0] = tampered[k].split;
            CHECK(plan_use(&plan, &inputs, 1));
            plan.position_user = changed;
            litryn_publishing_flow_result *result = NULL;
            if (litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) !=
                LITRYN_ERROR_INVALID_ARGUMENT)
                fprintf(stderr, "split plan %zu at %u accepted\n", k, measure);
            CHECK(!result);
        }
        plan.position_user = positions;
        splits[0] = (litryn_publishing_flow_split){.lanes = 2, .gutter = 10};
        CHECK(plan_use(&plan, &inputs, 1));
        litryn_block_layout_destroy(br.result);
        release(&c);
        litryn_line_compose_destroy(cr.result);
    }
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing split: lanes from the band's top, left or right, in a column or a cell's "
         "content, boxed per lane; out of order, off place, mismeasured, widthless or cell lanes "
         "outside a cell refused");
    return true;
}

/* A plan's regions with spans (`span`, LANGUAGE §4), checked independently of the optimizer:
 * a two-column frame 110 wide, its columns 50 wide 10 apart, 100 high, holds a band of columns at
 * its top and a span band of both columns below it; the regions' boxes are the one region box,
 * and the spanning line keeps its before-space below the band. Bands that overlap, a span not at
 * an edge, a band of columns short of one, a band past the frame, a column of another width, a
 * spanning line in a column, and a region of a frame outside the thread are refused. */
static bool span_plans(void)
{
    static const char document[] =
        "\\page(p1,width:1in,height:1in,bleed:0in){\n"
        "  \\frame(a,x:0in,y:0in,width:110in/4294967296,height:100in/4294967296,inset:0in,"
        "columns:2,gutter:10in/4294967296)\n"
        "  \\frame(z,x:0in,y:0.5in,width:110in/4294967296,height:100in/4294967296,inset:0in,"
        "columns:2,gutter:10in/4294967296)\n"
        "}\n"
        "\\story(s,through:[a]){}\n"
        "\\story(t,through:[z]){}\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\\newline()b\n\nc", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 50, &cr, &cv) && cv.line_count == 3 && cv.paragraph_count == 2);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    const column_space space = {{0, 5}, {0}};
    litryn_block_layout_request bq = {
        .geometry = c.g.result, .spacing = column_spacing, .spacing_user = (void *)&space};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    litryn_block_layout_reader blocks;
    CHECK(litryn_block_layout_read(br.result, &blocks) == LITRYN_OK && blocks.line_count == 3);
    const litryn_layout_unit h0 = litryn_block_layout_line_at(&blocks, 0).block_end -
                                  litryn_block_layout_line_at(&blocks, 0).block_start;
    const litryn_layout_unit h1 = litryn_block_layout_line_at(&blocks, 1).block_end -
                                  litryn_block_layout_line_at(&blocks, 1).block_start;
    /* The first paragraph balanced one line a column in a band as high as a line, the second
     * spanning below it, keeping its 5 of before-space. */
    CHECK(h0 == h1);
    const litryn_layout_unit top = h0;
    litryn_publishing_flow_region regions[3] = {{0, 0, 1, false, 50, 0, top},
                                                {0, 1, 1, false, 50, 0, top},
                                                {0, 0, 2, false, 110, top, 100 - top}};
    const unsigned spans[2] = {0, 2};
    /* Composed at a column's width: an indent of the gutter and a column sets the span's line at
     * it too. */
    const litryn_layout_unit indents[2] = {0, 60}, hanging[2] = {0, 0};
    litryn_publishing_flow_position positions[3] = {{0, 0, 0, 0}, {1, 0, 0, 0}, {2, 5, 0, 0}};
    litryn_publishing_flow_plan plan = {.position_at = plan_position,
                                        .position_user = positions,
                                        .line_count = 3,
                                        .regions = regions,
                                        .region_count = 3};
    plan_inputs inputs = {.indents = indents, .hanging_ends = hanging, .span_columns = spans};
    CHECK(plan_use(&plan, &inputs, 2));
    litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = br.result, .plan = &plan};
    litryn_publishing_flow_result *result;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
    litryn_publishing_flow_view v;
    CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && !v.overset && v.column_count == 3);
    const litryn_layout_unit boxes[3][4] = {{0, 0, 50, top}, {60, 0, 110, top}, {0, top, 110, 100}};
    for (size_t i = 0; i < 3; ++i)
        CHECK(v.columns[i].box.left == boxes[i][0] && v.columns[i].box.top == boxes[i][1] &&
              v.columns[i].box.right == boxes[i][2] && v.columns[i].box.bottom == boxes[i][3] &&
              v.columns[i].region.columns == regions[i].columns);
    if (v.lines[2].column != 2 || v.lines[2].block_start != top + 5 || v.lines[2].left != 0 ||
        v.lines[2].right != 110)
        fprintf(stderr, "span line at %zu %lld %lld %lld\n", v.lines[2].column,
                (long long)v.lines[2].block_start, (long long)v.lines[2].left,
                (long long)v.lines[2].right);
    CHECK(v.lines[2].column == 2 && v.lines[2].block_start == top + 5 && v.lines[2].left == 0 &&
          v.lines[2].right == 110);
    litryn_publishing_flow_destroy(result);
    /* Tampered: each refused. */
    for (unsigned k = 0; k < 7; ++k)
    {
        litryn_publishing_flow_region changed[3];
        memcpy(changed, regions, sizeof(regions));
        litryn_publishing_flow_position moved[3];
        memcpy(moved, positions, sizeof(positions));
        size_t count = 3;
        switch (k)
        {
            case 0: /* The span overlaps the band of columns above. */
                changed[2].top = top - 1;
                break;
            case 1: /* A span starting at the second column, not at the right edge. */
                changed[2].first_column = 1;
                break;
            case 2: /* A band of columns short of one. */
                changed[1] = changed[2];
                count = 2;
                moved[1] = (litryn_publishing_flow_position){0, h0, 0, 0};
                moved[2].column = 1;
                break;
            case 3: /* A band past the frame's foot. */
                changed[2].extent = 101 - top;
                break;
            case 4: /* A column of another width. */
                changed[1].measure = 49;
                break;
            case 5: /* A spanning line in a column. */
                moved[2] = (litryn_publishing_flow_position){1, 0, 0, 0};
                break;
            default: /* A region of the other story's frame. */
                changed[2].frame = 1;
                break;
        }
        plan.regions = changed;
        plan.region_count = count;
        plan.position_user = moved;
        result = NULL;
        if (litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) !=
            LITRYN_ERROR_INVALID_ARGUMENT)
            fprintf(stderr, "span plan %u accepted\n", k);
        CHECK(!result);
    }
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing span: band regions boxed and tiled, a span's before-space kept below a band; "
         "overlaps, edges, short bands, overruns, widths, classes and frames refused");
    return true;
}

/* The baseline grid (`baseline-grid`, LANGUAGE §4) in a plan, checked independently of the
 * optimizer: a one-column frame 200 high under \document(baseline-grid:, baseline-grid-start:) of
 * 30 and 5 units; an aligned paragraph's lines stand where each baseline meets the first grid line
 * at most the plan's tolerance (one unit) above where it would stand, found here by stepping the
 * grid; an unaligned one's where the column has reached. Positions left where the column reached,
 * one unit off, an alignment for an unaligned paragraph, a grid of no paragraph count and a grid
 * without the model's are refused. */
static bool grid_plans(void)
{
    for (unsigned model_grid = 0; model_grid < 2; ++model_grid)
    {
        char document[512];
        CHECK((size_t)snprintf(document, sizeof(document),
                               "%s\\page(p1,width:1in,height:1in,bleed:0in){\n"
                               "  \\frame(a,x:0in,y:0in,width:50in/4294967296,"
                               "height:200in/4294967296,inset:0in,columns:1)\n"
                               "}\n"
                               "\\story(s,through:[a]){}\n",
                               model_grid ? "\\document(baseline-grid:30in/4294967296,"
                                            "baseline-grid-start:5in/4294967296)\n"
                                          : "") < sizeof(document));
        fixture f;
        CHECK(create(&f, document, 0));
        litryn_publishing_report model;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &model) == LITRYN_OK &&
              model.result);
        destroy(&f);
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, "a\\newline()b\n\nc\\newline()d", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 50, &cr, &cv) && cv.line_count == 4 && cv.paragraph_count == 2);
        chain c = {0};
        CHECK(derive(cr.result, false, &c));
        const column_space space = {{0, 0}, {0}};
        litryn_block_layout_request bq = {
            .geometry = c.g.result, .spacing = column_spacing, .spacing_user = (void *)&space};
        litryn_block_layout_report br;
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
        litryn_block_layout_reader blocks;
        CHECK(litryn_block_layout_read(br.result, &blocks) == LITRYN_OK && blocks.line_count == 4);
        /* The first paragraph aligned, the second not. */
        litryn_publishing_flow_position positions[4];
        litryn_layout_unit used = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            const litryn_layout_unit above = litryn_block_layout_line_at(&blocks, i).baseline -
                                             litryn_block_layout_line_at(&blocks, i).block_start;
            const litryn_layout_unit height = litryn_block_layout_line_at(&blocks, i).block_end -
                                              litryn_block_layout_line_at(&blocks, i).block_start;
            litryn_layout_unit top = used;
            if (i < 2)
            {
                litryn_layout_unit line = 5;
                while (line < used + above - (used < 1 ? used : 1))
                    line += 30;
                top = line - above;
            }
            positions[i] = (litryn_publishing_flow_position){0, top, 0, 0};
            used = top + height;
        }
        CHECK(positions[0].block_start > 0 || positions[1].block_start > positions[0].block_start);
        bool align[2] = {true, false};
        litryn_publishing_flow_plan plan = {.position_at = plan_position,
                                            .position_user = positions,
                                            .line_count = 4,
                                            .grid_tolerance = 1};
        plan_inputs inputs = {.grid_align = align};
        CHECK(plan_use(&plan, &inputs, 2));
        litryn_publishing_flow_request q = {
            .publishing = model.result, .layout = br.result, .plan = &plan};
        litryn_publishing_flow_result *result = NULL;
        const litryn_result built =
            litryn_publishing_flow_build(litryn_allocator_system(), &q, &result);
        if (!model_grid)
        {
            /* An alignment without the model's grid. */
            CHECK(built == LITRYN_ERROR_INVALID_ARGUMENT && !result);
        }
        else
        {
            CHECK(built == LITRYN_OK);
            litryn_publishing_flow_view v;
            CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && !v.overset);
            for (size_t i = 0; i < 2; ++i)
                CHECK((v.lines[i].baseline - 5) % 30 == 0);
            litryn_publishing_flow_destroy(result);
            for (unsigned k = 0; k < 3; ++k)
            {
                litryn_publishing_flow_position moved[4];
                memcpy(moved, positions, sizeof(positions));
                bool changed[2] = {true, false};
                litryn_publishing_flow_plan tampered = plan;
                plan_inputs tampered_inputs = {.grid_align = changed};
                tampered.position_user = moved;
                switch (k)
                {
                    case 0: /* Where the column reached, off the grid. */
                        moved[0].block_start = 0;
                        moved[1].block_start = litryn_block_layout_line_at(&blocks, 0).block_end -
                                               litryn_block_layout_line_at(&blocks, 0).block_start;
                        break;
                    case 1: /* One unit below its grid line. */
                        moved[1].block_start += 1;
                        break;
                    default: /* Both paragraphs aligned: the second's lines are off the grid. */
                        changed[1] = true;
                        CHECK(plan_use(&tampered, &tampered_inputs, 2));
                        break;
                }
                q.plan = &tampered;
                result = NULL;
                if (litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) !=
                    LITRYN_ERROR_INVALID_ARGUMENT)
                    fprintf(stderr, "grid plan %u accepted\n", k);
                CHECK(!result);
            }
        }
        litryn_block_layout_destroy(br.result);
        release(&c);
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
        litryn_publishing_report_destroy(&model);
    }
    puts("publishing grid: aligned lines on the model's grid, unaligned ones where the column "
         "reached; off-grid, one unit off, misaligned, short and gridless plans refused");
    return true;
}

/* A table's rows on literal plans (LANGUAGE §8), checked independently of the optimizer: four
 * one-line paragraphs are two rows of two cells in a two-column frame 100 high, the first row in
 * the first column and the second, moved by its floor, in the second, each cell at its row's top.
 * Refused: a row's cell in another column or below its row's top, a row moved without its floor,
 * a row whose least height passes its column's foot, and a row broken from the next where a keep
 * holds it. */
static bool table_plans(void)
{
    static const char document[] =
        "\\page(p1,width:1in,height:1in,bleed:0in){\n"
        "  \\frame(a,x:0in,y:0in,width:110in/4294967296,height:100in/4294967296,inset:0in,"
        "columns:2,gutter:10in/4294967296)\n"
        "}\n"
        "\\story(s,through:[a]){}\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc\n\nd", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 50, &cr, &cv) && cv.line_count == 4 && cv.paragraph_count == 4);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    const column_space space = {{0}, {0}};
    litryn_block_layout_request bq = {
        .geometry = c.g.result, .spacing = column_spacing, .spacing_user = (void *)&space};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    litryn_block_layout_reader blocks;
    CHECK(litryn_block_layout_read(br.result, &blocks) == LITRYN_OK && blocks.line_count == 4);
    const litryn_layout_unit h = litryn_block_layout_line_at(&blocks, 0).block_end -
                                 litryn_block_layout_line_at(&blocks, 0).block_start;
    CHECK(h > 0 && h <= 50);

    enum
    {
        OPENS = LITRYN_PUBLISHING_CELL_OPENS | LITRYN_PUBLISHING_CELL_TOP,
        CLOSES = LITRYN_PUBLISHING_CELL_CLOSES,
        ROW = LITRYN_PUBLISHING_ROW_OPENS,
        END = LITRYN_PUBLISHING_ROW_CLOSES
    };

    const unsigned char cells[4] = {OPENS | ROW | CLOSES | LITRYN_PUBLISHING_TABLE_OPENS,
                                    OPENS | CLOSES | END, OPENS | ROW | CLOSES,
                                    OPENS | CLOSES | END | LITRYN_PUBLISHING_TABLE_CLOSES};
    litryn_layout_unit heights[4] = {0};
    size_t floors[4] = {0, 0, 1, 1};
    litryn_paragraph_keep keeps[4] = {{.with_next = true}, {0}, {.with_next = true}, {0}};
    litryn_publishing_flow_position positions[4] = {
        {0, 0, 0, 0}, {0, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}};
    litryn_publishing_flow_plan plan = {.position_at = plan_position,
                                        .position_user = positions,
                                        .line_count = 4,
                                        .start_region_at = plan_floor,
                                        .start_region_user = floors,
                                        .start_region_count = 4};
    plan_inputs inputs = {.keeps = keeps, .cells = cells, .row_heights = heights};
    CHECK(plan_use(&plan, &inputs, 4));
    litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = br.result, .plan = &plan};
    litryn_publishing_flow_result *result;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
    litryn_publishing_flow_view v;
    CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && !v.overset && v.column_count == 2);
    for (size_t i = 0; i < 4; ++i)
        CHECK(v.lines[i].column == i / 2 && v.lines[i].block_start == 0);
    /* Each column as deep as its row: a cell's line and the paragraph's own extent after it. */
    CHECK(v.columns[0].used >= h && v.columns[1].used == v.columns[0].used);
    litryn_publishing_flow_destroy(result);
    for (unsigned k = 0; k < 5; ++k)
    {
        litryn_publishing_flow_position moved[4];
        memcpy(moved, positions, sizeof(positions));
        size_t lowered[4] = {0, 0, 1, 1};
        litryn_paragraph_keep kept[4];
        memcpy(kept, keeps, sizeof(keeps));
        litryn_layout_unit least[4] = {0};
        switch (k)
        {
            case 0: /* The second row's second cell in the first column. */
                moved[3] = (litryn_publishing_flow_position){0, h, 0, 0};
                lowered[3] = 0;
                break;
            case 1: /* The second row's second cell below its row's top. */
                moved[3].block_start = h;
                break;
            case 2: /* The second row moved without its floor. */
                lowered[2] = lowered[3] = 0;
                break;
            case 3: /* The first row's least height past the column's foot. */
                least[1] = 101;
                break;
            default: /* The first row kept with the second, which stands in another column. */
                kept[1].with_next = true;
                break;
        }
        plan.position_user = moved;
        plan.start_region_user = lowered;
        inputs.keeps = kept;
        inputs.row_heights = least;
        CHECK(plan_use(&plan, &inputs, 4));
        result = NULL;
        if (litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) !=
            LITRYN_ERROR_INVALID_ARGUMENT)
            fprintf(stderr, "table plan %u accepted\n", k);
        CHECK(!result);
    }
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing tables: rows break between columns at their floors, cells at their row's "
         "top; cells apart, off their row, unfloored, overrunning or kept rows refused");
    return true;
}

/* No paragraph spacing, for any number of paragraphs. */
static litryn_result no_spacing(void *user, const litryn_block_layout_spacing_request *q,
                                litryn_block_layout_spacing *out)
{
    (void)user;
    (void)q;
    *out = (litryn_block_layout_spacing){0, 0};
    return LITRYN_OK;
}

/* Repeated header and footer rows on literal plans (LANGUAGE §8): a header row, two body rows
 * and a footer row of two one-line cells each in a two-column frame 200 high. The first
 * part holds the header and the first body row; the second body row continues in the second
 * column below the header's extent left for it, and the footer row follows it. Refused: the
 * continuing row at its column's top (no room left for the header), the same plan without row
 * parts (the room left unexplained), and a first part whose last row leaves the footer's extent
 * no room below it. */
static bool table_repeat_plans(void)
{
    static const char document[] =
        "\\page(p1,width:1in,height:1in,bleed:0in){\n"
        "  \\frame(a,x:0in,y:0in,width:110in/4294967296,height:200in/4294967296,inset:0in,"
        "columns:2,gutter:10in/4294967296)\n"
        "}\n"
        "\\story(s,through:[a]){}\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc\n\nd\n\ne\n\nf\n\ng\n\nh", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 50, &cr, &cv) && cv.line_count == 8 && cv.paragraph_count == 8);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    litryn_block_layout_request bq = {.geometry = c.g.result, .spacing = no_spacing};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    litryn_block_layout_reader blocks;
    CHECK(litryn_block_layout_read(br.result, &blocks) == LITRYN_OK && blocks.line_count == 8);
    /* Each row as deep as its deeper cell's paragraph. */
    litryn_layout_unit rows[4];
    for (size_t k = 0; k < 4; ++k)
    {
        const litryn_layout_unit one =
            litryn_block_layout_paragraph_at(&blocks, 2 * k).outer_end -
            litryn_block_layout_paragraph_at(&blocks, 2 * k).content_start;
        const litryn_layout_unit two =
            litryn_block_layout_paragraph_at(&blocks, 2 * k + 1).outer_end -
            litryn_block_layout_paragraph_at(&blocks, 2 * k + 1).content_start;
        rows[k] = one > two ? one : two;
    }
    const litryn_layout_unit head = rows[0];
    CHECK(head > 0 && head + rows[2] + 15 < 200 && head + rows[2] + rows[3] <= 200);

    enum
    {
        OPENS = LITRYN_PUBLISHING_CELL_OPENS | LITRYN_PUBLISHING_CELL_TOP,
        CLOSES = LITRYN_PUBLISHING_CELL_CLOSES,
        ROW = LITRYN_PUBLISHING_ROW_OPENS,
        END = LITRYN_PUBLISHING_ROW_CLOSES,
        HEAD = LITRYN_PUBLISHING_ROW_HEADER,
        BODY = LITRYN_PUBLISHING_ROW_BODY,
        FOOT = LITRYN_PUBLISHING_ROW_FOOTER
    };

    const unsigned char cells[8] = {OPENS | ROW | CLOSES | LITRYN_PUBLISHING_TABLE_OPENS,
                                    OPENS | CLOSES | END,
                                    OPENS | ROW | CLOSES,
                                    OPENS | CLOSES | END,
                                    OPENS | ROW | CLOSES,
                                    OPENS | CLOSES | END,
                                    OPENS | ROW | CLOSES,
                                    OPENS | CLOSES | END | LITRYN_PUBLISHING_TABLE_CLOSES};
    const unsigned char roles[8] = {HEAD, HEAD, BODY, BODY, BODY, BODY, FOOT, FOOT};
    litryn_layout_unit heights[8] = {0};
    size_t floors[8] = {0, 0, 0, 0, 1, 1, 1, 1};
    litryn_paragraph_keep keeps[8] = {
        {.with_next = true}, {.with_next = true}, {.with_next = true}, {0},
        {.with_next = true}, {.with_next = true}, {.with_next = true}, {0}};
    litryn_publishing_flow_position positions[8] = {
        {0, 0, 0, 0},    {0, 0, 0, 0},    {0, head, 0, 0},           {0, head, 0, 0},
        {1, head, 0, 0}, {1, head, 0, 0}, {1, head + rows[2], 0, 0}, {1, head + rows[2], 0, 0}};
    litryn_publishing_flow_plan plan = {.position_at = plan_position,
                                        .position_user = positions,
                                        .line_count = 8,
                                        .start_region_at = plan_floor,
                                        .start_region_user = floors,
                                        .start_region_count = 8};
    plan_inputs inputs = {
        .keeps = keeps, .cells = cells, .row_heights = heights, .row_roles = roles};
    CHECK(plan_use(&plan, &inputs, 8));
    litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = br.result, .plan = &plan};
    litryn_publishing_flow_result *result;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
    litryn_publishing_flow_view v;
    CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && !v.overset && v.column_count == 2);
    CHECK(v.columns[0].used == head + rows[1] && v.columns[1].used == head + rows[2] + rows[3]);
    litryn_publishing_flow_destroy(result);
    for (unsigned k = 0; k < 3; ++k)
    {
        litryn_publishing_flow_position moved[8];
        memcpy(moved, positions, sizeof(positions));
        litryn_layout_unit least[8] = {0};
        inputs.row_roles = roles;
        switch (k)
        {
            case 0: /* The second body row at its column's top: no room for the header. */
                moved[4].block_start = moved[5].block_start = 0;
                moved[6].block_start = moved[7].block_start = rows[2];
                break;
            case 1: /* No row parts: the room left above the second body row is unexplained. */
                inputs.row_roles = NULL;
                break;
            default: /* The first part's last row deeper: the footer has no room below it. */
                least[3] = rows[2] + 15;
                least[7] = 200 - head - rows[2] - 10;
                break;
        }
        plan.position_user = moved;
        inputs.row_heights = least;
        CHECK(plan_use(&plan, &inputs, 8));
        result = NULL;
        if (litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) !=
            LITRYN_ERROR_INVALID_ARGUMENT)
            fprintf(stderr, "repeated rows plan %u accepted\n", k);
        CHECK(!result);
    }
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts(
        "publishing repeated rows: a part continues below its header's extent and holds its "
        "footer's below its last row; rows at the top, unexplained room or no footer room refused");
    return true;
}

static litryn_publishing_flow_note given_note(const void *user, size_t note)
{
    return ((const litryn_publishing_flow_note *)user)[note];
}

/* Footnote areas (litryn_publishing_flow_plan.areas), checked on the placement independently of
 * composition: text "a", "b", "c" and two notes, "n"/"o" marked on "a" and "m" marked on "c", in
 * a frame of two columns exactly as tall as a, b, n and o. Literal plans: the notes at their
 * columns' feet; the text overset with no note placed; and refused, an area that leaves out a line
 * that fits, a first line not in its mark's column, a note placed with the text overset, a note
 * line in the text's column, a text line in an area, and an area of the wrong height. */
/* The last paragraph's after-space, *user; none before or between. */
static litryn_result last_after(void *user, const litryn_block_layout_spacing_request *q,
                                litryn_block_layout_spacing *out)
{
    *out =
        (litryn_block_layout_spacing){0, q->input_paragraph == 4 ? *(litryn_layout_unit *)user : 0};
    return LITRYN_OK;
}

static bool footnote_plans(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc\n\nn\\newline()o\n\nm", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv) && cv.line_count == 6 && cv.paragraph_count == 5);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    litryn_block_layout_request bq = {.geometry = c.g.result};
    litryn_block_layout_report br;
    litryn_block_layout_reader bv;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK &&
          litryn_block_layout_read(br.result, &bv) == LITRYN_OK);
    litryn_layout_unit h[6];
    for (size_t i = 0; i < 6; ++i)
        h[i] = litryn_block_layout_line_at(&bv, i).block_end -
               litryn_block_layout_line_at(&bv, i).block_start;
    const litryn_layout_unit height = h[0] + h[1] + h[3] + h[4];
    CHECK(h[2] + h[4] + h[5] <= height);
    /* "m" shorter than a cap two lines deep: text layout grows its after-space by a pitch. */
    litryn_layout_unit pitch = h[4];
    litryn_block_layout_request capped_q = {
        .geometry = c.g.result, .spacing = last_after, .spacing_user = &pitch};
    litryn_block_layout_report capped;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &capped_q, &capped) == LITRYN_OK);
    char document[512];
    CHECK(snprintf(document, sizeof(document),
                   "\\page(p,width:1in,height:1in,bleed:0in){\n"
                   "  \\frame(f,x:0in,y:0in,width:200in/4294967296,height:%lldin/4294967296,"
                   "inset:0in,gutter:0in,columns:2)\n}\n\\story(s,through:[f]){}\n",
                   (long long)height) < (int)sizeof(document));
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    const size_t marks[2] = {0, 2}, starts[2] = {3, 5};
    for (unsigned k = 0; k < 12; ++k)
    {
        /* Columns 0 and 1 are the frame's; 2 and 3 their areas; 4 the virtual suffix. */
        litryn_publishing_flow_position positions[6] = {{0, 0, 0, 0},    {0, h[0], 0, 0},
                                                        {1, 0, 0, 0},    {2, 0, 0, 0},
                                                        {2, h[3], 0, 0}, {3, 0, 0, 0}};
        litryn_publishing_flow_area areas[2] = {{0, h[3] + h[4], 3, 2}, {1, h[5], 5, 1}};
        size_t area_count = 2;
        size_t mark_lines[2] = {marks[0], marks[1]};
        bool valid = k < 2 || k == 9 || k == 11;
        /* Drop caps (LANGUAGE §4), two lines deep, of no width: the vertical rule alone. */
        unsigned char cap_lines[5] = {0};
        const litryn_layout_unit cap_widths[5] = {0}, cap_pitches[5] = {1, 1, 1, h[4], h[4]};
        if (k == 1)
        {
            /* The text overset: no note is placed, the first column's area stays (the virtual
             * suffix is column 3, after it). */
            positions[2] = (litryn_publishing_flow_position){3, 0, 0, 0};
            positions[3] = (litryn_publishing_flow_position){3, h[2], 0, 0};
            positions[4] = (litryn_publishing_flow_position){3, h[2] + h[3], 0, 0};
            positions[5] = (litryn_publishing_flow_position){3, h[2] + h[3] + h[4], 0, 0};
            area_count = 1;
        }
        if (k == 2)
        {
            /* "o" carried though it fits below "n". */
            areas[0] = (litryn_publishing_flow_area){0, h[3], 3, 1};
            areas[1] = (litryn_publishing_flow_area){1, h[4] + h[5], 4, 2};
            positions[4] = (litryn_publishing_flow_position){3, 0, 0, 0};
            positions[5] = (litryn_publishing_flow_position){3, h[4], 0, 0};
        }
        if (k == 3)
            mark_lines[1] = 1; /* "m" in the area of a column its mark is not in. */
        if (k == 4)
            positions[2] =
                (litryn_publishing_flow_position){4, 0, 0, 0}; /* "m" with "c" overset. */
        if (k == 5)
        {
            /* "m" in the text's column. */
            positions[5] = (litryn_publishing_flow_position){1, h[2], 0, 0};
            area_count = 1;
        }
        if (k == 6)
        {
            /* "c" in the first column's area. */
            positions[2] = (litryn_publishing_flow_position){2, 0, 0, 0};
            positions[3].block_start = h[2];
        }
        if (k == 7)
            ++areas[1].height; /* An area taller than its lines. */
        if (k == 8)
            mark_lines[0] = 3; /* A mark in a note's line. */
        if (k == 9 || k == 10)
        {
            /* "m" a line shorter than its cap: its area holds the missing line, and is refused
             * without it. */
            cap_lines[4] = 2;
            areas[1].height = h[5] + (k == 9 ? h[4] : 0);
        }
        if (k == 11)
            cap_lines[3] = 2; /* "n" and "o" together in one area. */
        const litryn_publishing_flow_note notes[2] = {{mark_lines[0], starts[0]},
                                                      {mark_lines[1], starts[1]}};
        litryn_publishing_flow_plan plan = {.position_at = plan_position,
                                            .position_user = positions,
                                            .line_count = 6,
                                            .areas = areas,
                                            .area_count = area_count,
                                            .note_at = given_note,
                                            .note_user = notes,
                                            .note_count = 2,
                                            .note_paragraph = 3};
        plan_inputs inputs = {
            .cap_lines = cap_lines, .cap_widths = cap_widths, .cap_pitches = cap_pitches};
        CHECK(plan_use(&plan, &inputs, 5));
        litryn_publishing_flow_request q = {.publishing = model.result,
                                            .layout = k == 9 || k == 10 ? capped.result : br.result,
                                            .plan = &plan};
        test_allocator_state memory = {0};
        litryn_publishing_flow_result *result = NULL;
        const litryn_result built =
            litryn_publishing_flow_build(test_allocator_make(&memory), &q, &result);
        if ((built == LITRYN_OK) != valid)
            fprintf(stderr, "footnote plan %u: %d\n", k, (int)built);
        CHECK(valid ? built == LITRYN_OK && result
                    : built == LITRYN_ERROR_INVALID_ARGUMENT && !result);
        CHECK(valid || !memory.live_count);
        if (!valid)
            continue;
        litryn_publishing_flow_view v;
        CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK &&
              v.column_count == 2 + area_count && v.overset == (k == 1));
        const bool overset = k == 1;
        /* An area is its column's foot, the notes' lines in it in order. */
        for (size_t a = 0; a < area_count; ++a)
            CHECK(v.columns[2 + a].box.bottom == v.columns[a].box.bottom &&
                  v.columns[2 + a].box.top == v.columns[a].box.bottom - areas[a].height &&
                  v.columns[2 + a].line_count == (overset ? 0u
                                                  : a     ? 1u
                                                          : 2u));
        for (size_t i = 3; i < 6; ++i)
            CHECK(v.lines[i].column == (overset ? SIZE_MAX : i < 5 ? 2u : 3u));
        const size_t attempts = memory.attempts;
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            test_allocator_state failing = {.fail_on_attempt = fail};
            litryn_publishing_flow_result *marker = NULL;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&failing), &q, &marker) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  !marker && !failing.live_count);
        }
        litryn_publishing_flow_destroy(result);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_block_layout_destroy(br.result);
    litryn_block_layout_destroy(capped.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing footnotes: areas at their columns' feet; a non-maximal area, a first line "
         "away from its mark, a note with the text overset, notes and text out of their columns "
         "and a wrong height refused; a note's drop cap holds its missing lines");
    return true;
}

/* A plan whose second column holds a wrap's block (wrap_plans), its paragraphs of two lines each.
 */
typedef struct wrap_plan
{
    position_probe lines; /* First: read_position reads it. */
    litryn_publishing_flow_block block;
} wrap_plan;

/* The fixture's lines are 20 high, every other paragraph's 30. */
static litryn_layout_unit wrap_height(size_t line)
{
    return line / 2 % 2 ? 30 : 20;
}

/* Each paragraph starts where the last line of the one before it ends; none moved with others. */
static litryn_publishing_flow_carry wrap_carried(const void *user, size_t paragraph, size_t limit)
{
    const wrap_plan *plan = user;
    (void)limit;
    litryn_publishing_flow_carry carry = {.end = paragraph};
    if (paragraph)
    {
        const size_t line = 2 * paragraph - 1;
        carry.column = plan->lines.positions[line].column;
        carry.from = carry.to = plan->lines.positions[line].block_start + wrap_height(line);
    }
    return carry;
}

static litryn_publishing_flow_block wrap_block_at(const void *user, size_t k)
{
    (void)k;
    return ((const wrap_plan *)user)->block;
}

/* Text beside a rectangle's wrap on literal plans, checked apart from the optimizer: fifteen lines
 * in three columns of five, the rectangle at the left of the second one, its height within one
 * line. A flow that holds no lines gives that line its stretch. Edited, it takes the rest of the
 * last flow's placement, the line beside the wrap with it, but never across a block that is other
 * than the last flow's. */
static bool wrap_plans(void)
{
    enum
    {
        LINES = 15,
        PARAGRAPHS = 8
    };

    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s,
                  "a\\newline()a\n\nb\\newline()b\n\nc\\newline()c\n\nd\\newline()d\n\n"
                  "e\\newline()e\n\nf\\newline()f\n\ng\\newline()g\n\nh",
                  0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv) && cv.line_count == LINES &&
          cv.paragraph_count == PARAGRAPHS);
    litryn_publishing_flow_position positions[LINES];
    for (size_t i = 0; i < LINES; ++i)
        positions[i] = (litryn_publishing_flow_position){
            .column = i / 5,
            .block_start = i % 5 ? positions[i - 1].block_start + wrap_height(i - 1) : 0};

    /* The rectangle beside line 6, then beside line 7, both the fourth paragraph's. */
    struct
    {
        litryn_publishing_report model;
        litryn_line_compose_report composed;
        chain c;
        litryn_block_layout_report blocks;
        size_t reads[LINES];
        wrap_plan probe;
        plan_inputs inputs;
        litryn_publishing_flow_plan plan;
        litryn_publishing_flow_result *cold, *follows;
    } at[2] = {0};

    for (size_t k = 0; k < 2; ++k)
    {
        const size_t beside = 6 + k;
        const litryn_layout_unit top = positions[beside].block_start + 5;
        char document[512];
        CHECK(snprintf(document, sizeof(document),
                       "\\page(p,width:1in,height:1in,bleed:0in){\n"
                       "  \\frame(a,x:0in,y:0in,width:300in/4294967296,height:130in/4294967296,"
                       "inset:0in,gutter:0in,columns:3)\n"
                       "  \\rectangle(r,x:100in/4294967296,y:%lldin/4294967296,"
                       "width:40in/4294967296,height:10in/4294967296,fill:black,wrap:bounds)\n"
                       "}\n\\story(s,through:[a]){}\n",
                       (long long)top) < (int)sizeof(document));
        fixture f;
        CHECK(create(&f, document, 0));
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL,
                                                &at[k].model) == LITRYN_OK &&
              at[k].model.result);
        destroy(&f);
        litryn_line_plan_line selected[LINES];
        for (size_t i = 0; i < LINES; ++i)
        {
            const litryn_line_compose_line line = litryn_line_compose_line_at(&cv, i);
            selected[i] =
                (litryn_line_plan_line){.paragraph = i / 2,
                                        .source_index = i,
                                        .logical_start = line.logical_start,
                                        .visible_end = line.logical_start + line.logical_length,
                                        .consumed_boundary = line.consumed_boundary,
                                        .end = line.end,
                                        .measure = i == beside ? 60 : 100};
        }
        const litryn_line_plan lines = {
            .linebreak = s.breaks.result, .lines = selected, .line_count = LINES};
        const litryn_line_compose_request cq = {.linebreak = s.breaks.result,
                                                .max_inline_advance = 100,
                                                .resolve_font = font,
                                                .font_user = &b,
                                                .shape = shape,
                                                .shape_user = &b};
        CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &cq, &lines,
                                             &at[k].composed) == LITRYN_OK &&
              at[k].composed.result);
        CHECK(derive(at[k].composed.result, false, &at[k].c));
        const litryn_block_layout_request bq = {.geometry = at[k].c.g.result};
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &at[k].blocks) ==
              LITRYN_OK);
        at[k].probe = (wrap_plan){
            .lines = {.positions = positions, .reads = at[k].reads},
            .block = {.column = 1, .block = {.top = top, .bottom = top + 10, .right = 40}}};
        litryn_publishing_flow_plan *plan = &at[k].plan;
        *plan = (litryn_publishing_flow_plan){
            .position_at = plan_position, .position_user = positions, .line_count = LINES};
        CHECK(plan_use(plan, &at[k].inputs, PARAGRAPHS));
        const litryn_publishing_flow_request q = {
            .publishing = at[k].model.result, .layout = at[k].blocks.result, .plan = plan};
        CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &at[k].cold) ==
              LITRYN_OK);
        litryn_publishing_flow_view v;
        CHECK(litryn_publishing_flow_get(at[k].cold, &v) == LITRYN_OK && v.lines && !v.overset &&
              v.line_count == LINES && v.lanes);
        for (size_t i = 0; i < LINES; ++i)
            CHECK(v.lines[i].left == (litryn_layout_unit)(i / 5) * 100 + (i == beside ? 40 : 0) &&
                  v.lines[i].right == (litryn_layout_unit)(i / 5 + 1) * 100 &&
                  v.lines[i].wrapped == (i == beside));
        /* The same flow read from its plan. */
        plan->plain = true;
        plan->position_at = read_position;
        plan->position_user = &at[k].probe;
        plan->carried_at = wrap_carried;
        plan->block_at = wrap_block_at;
        plan->block_count = 1;
        test_allocator_state memory = {0};
        CHECK(litryn_publishing_flow_build(test_allocator_make(&memory), &q, &at[k].follows) ==
              LITRYN_OK);
        CHECK(litryn_publishing_flow_get(at[k].follows, &v) == LITRYN_OK && !v.lines &&
              !v.taken_paragraphs && v.lanes &&
              litryn_publishing_flow_equal(at[k].cold, at[k].follows));
        litryn_publishing_flow_destroy(at[k].follows);
        const size_t attempts = memory.attempts;
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            test_allocator_state failing = {.fail_on_attempt = fail};
            litryn_publishing_flow_result *marker = NULL;
            CHECK(litryn_publishing_flow_build(test_allocator_make(&failing), &q, &marker) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  !marker && !failing.live_count);
        }
        CHECK(!memory.live_count && !memory.metadata_error);
        CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &at[k].follows) ==
              LITRYN_OK);
    }

    static const struct
    {
        size_t from, to;          /* The rectangle's places in the last flow and in this one. */
        unsigned changed, placed; /* The paragraphs edited and those placed again, a bit each. */
    } cases[] = {
        /* The wrap as it was: only the edited paragraphs are placed, before, beside and past it,
         * however far apart; with none, nothing. */
        {0, 0, 0x02, 0x02},
        {0, 0, 0x08, 0x08},
        {0, 0, 0x10, 0x10},
        {0, 0, 0x80, 0x80},
        {0, 0, 0x42, 0x42},
        {0, 0, 0x99, 0x99},
        {0, 0, 0, 0},
        /* The rectangle moved within the edited paragraph, up or down. */
        {0, 1, 0x08, 0x08},
        {1, 0, 0x08, 0x08},
        /* Moved past the edits, before or between them: what reaches its column down to the last of
         * both blocks is placed too, the third paragraph and the fourth. */
        {0, 1, 0x02, 0x0e},
        {0, 1, 0x20, 0x2c},
        {1, 0, 0x81, 0x8d},
        {0, 1, 0, 0x0c},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        const size_t to = cases[k].to;
        const unsigned placed = cases[k].placed;
        changed_paragraphs changed;
        CHECK(change_paragraphs(&changed, at[to].blocks.result, cases[k].changed));
        const litryn_publishing_flow_request q = {.publishing = at[to].model.result,
                                                  .layout = at[to].blocks.result,
                                                  .plan = &at[to].plan,
                                                  .previous = at[cases[k].from].follows,
                                                  .stretches = &changed.stretches};
        memset(at[to].reads, 0, sizeof(at[to].reads));
        litryn_publishing_flow_result *result = NULL;
        CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
        /* Only their lines are read, and by the keeps the line before each. */
        for (size_t i = 0; i < LINES; ++i)
            CHECK(!at[to].reads[i] || (placed >> i / 2 & 1u) || (placed >> (i + 1) / 2 & 1u));
        if (!took(result, at[cases[k].from].follows, placed))
            fprintf(stderr, "wrap case %zu\n", k);
        CHECK(litryn_publishing_flow_equal(at[to].cold, result));
        litryn_publishing_flow_destroy(result);
    }
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_publishing_flow_destroy(at[k].follows);
        litryn_publishing_flow_destroy(at[k].cold);
        litryn_block_layout_destroy(at[k].blocks.result);
        release(&at[k].c);
        litryn_line_compose_destroy(at[k].composed.result);
        litryn_publishing_report_destroy(&at[k].model);
    }
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    puts("publishing wraps: a line's stretch read from its plan; an edit takes the last placement "
         "but across a block that changed");
    return true;
}

/* A cell spanning rows on literal plans (LANGUAGE §8), checked apart from the optimizer: a first
 * row of a two-line cell spanning two rows and a one-line cell, then a row of one one-line cell.
 * The second row starts at the first row's foot, the one-line cell's, beside the spanning cell's
 * second line, and ends no higher than the spanning cell. Refused: the second row at the first's
 * top, the same plan with no row spans (then the first row is the spanning cell's depth), and the
 * second row at the top of the frame's next column, its keep with the first broken, while the
 * span is still open. */
static bool table_row_span_plans(void)
{
    static const char document[] =
        "\\page(p1,width:1in,height:1in,bleed:0in){\n"
        "  \\frame(a,x:0in,y:0in,width:100in/4294967296,height:200in/4294967296,inset:0in,"
        "columns:2,gutter:0in)\n"
        "}\n"
        "\\story(s,through:[a]){}\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\\newline()b\n\nc\n\nd", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 50, &cr, &cv) && cv.line_count == 4 && cv.paragraph_count == 3);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    litryn_block_layout_request bq = {.geometry = c.g.result, .spacing = no_spacing};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    litryn_block_layout_reader blocks;
    CHECK(litryn_block_layout_read(br.result, &blocks) == LITRYN_OK && blocks.line_count == 4);
    const litryn_block_layout_paragraph ps[3] = {litryn_block_layout_paragraph_at(&blocks, 0),
                                                 litryn_block_layout_paragraph_at(&blocks, 1),
                                                 litryn_block_layout_paragraph_at(&blocks, 2)};
    page_stack stacked;
    CHECK(page_stack_of(&blocks, &stacked));
    const litryn_layout_unit second = stacked.lines[1].block_start - stacked.lines[0].block_start;
    page_stack_free(&stacked);
    const litryn_layout_unit spanning = ps[0].outer_end - ps[0].content_start;
    const litryn_layout_unit first_row = ps[1].outer_end - ps[1].content_start;
    const litryn_layout_unit last = ps[2].outer_end - ps[2].content_start;
    CHECK(first_row < spanning && spanning < 200 && first_row + last <= 200);

    enum
    {
        OPENS = LITRYN_PUBLISHING_CELL_OPENS | LITRYN_PUBLISHING_CELL_TOP,
        CLOSES = LITRYN_PUBLISHING_CELL_CLOSES,
        ROW = LITRYN_PUBLISHING_ROW_OPENS,
        END = LITRYN_PUBLISHING_ROW_CLOSES
    };

    const unsigned char cells[3] = {OPENS | ROW | CLOSES | LITRYN_PUBLISHING_TABLE_OPENS,
                                    OPENS | CLOSES | END,
                                    OPENS | ROW | CLOSES | END | LITRYN_PUBLISHING_TABLE_CLOSES};
    const unsigned spans[3] = {2, 0, 0};
    litryn_layout_unit heights[3] = {0};
    litryn_paragraph_keep keeps[3] = {{.with_next = true}, {.with_next = true}, {0}};
    litryn_publishing_flow_position positions[4] = {
        {0, 0, 0, 0}, {0, second, 0, 0}, {0, 0, 0, 0}, {0, first_row, 0, 0}};
    litryn_publishing_flow_plan plan = {
        .position_at = plan_position, .position_user = positions, .line_count = 4};
    plan_inputs inputs = {
        .keeps = keeps, .cells = cells, .row_heights = heights, .row_spans = spans};
    CHECK(plan_use(&plan, &inputs, 3));
    litryn_publishing_flow_request q = {
        .publishing = model.result, .layout = br.result, .plan = &plan};
    litryn_publishing_flow_result *result;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) == LITRYN_OK);
    litryn_publishing_flow_view v;
    CHECK(litryn_publishing_flow_get(result, &v) == LITRYN_OK && !v.overset);
    const litryn_layout_unit depth = first_row + last > spanning ? first_row + last : spanning;
    CHECK(v.columns[0].used == depth);
    litryn_publishing_flow_destroy(result);
    for (unsigned k = 0; k < 3; ++k)
    {
        litryn_publishing_flow_position moved[4];
        memcpy(moved, positions, sizeof(positions));
        inputs.row_spans = spans;
        keeps[1].with_next = true;
        if (k == 0)
        {
            moved[3].block_start = 0; /* The second row at the first's top. */
        }
        else if (k == 1)
        {
            inputs.row_spans = NULL; /* The spanning cell counted in its first row. */
        }
        else
        {
            /* The second row at the next column's top, its keep with the first broken. */
            keeps[1].with_next = false;
            moved[3] = (litryn_publishing_flow_position){1, 0, 0, 0};
        }
        plan.position_user = moved;
        CHECK(plan_use(&plan, &inputs, 3));
        result = NULL;
        if (litryn_publishing_flow_build(litryn_allocator_system(), &q, &result) !=
            LITRYN_ERROR_INVALID_ARGUMENT)
            fprintf(stderr, "row span plan %u accepted\n", k);
        CHECK(!result);
    }
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
    puts("publishing row spans: the next row at the first's foot beside the spanning cell, ending "
         "no higher than it; a row at the first's top, the span counted in its first row, or the "
         "next row in another column with the span open, refused");
    return true;
}

int main(void)
{
    if (!physical_lines() || !locality_and_long() || !frame_thread() || !frame_transitions() ||
        !column_top_spacing() || !balanced_columns() || !split_plans() || !span_plans() ||
        !grid_plans() || !table_plans() || !table_repeat_plans() || !footnote_plans() ||
        !wrap_plans() || !table_row_span_plans())
    {
        return 1;
    }
    printf("pagination integration fingerprint=%016llx\n", (unsigned long long)suite);
    return suite == UINT64_C(0x5d3c00a499b49af3) ? 0 : 1;
}
