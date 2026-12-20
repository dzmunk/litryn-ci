#include "block_geometry_fixture.h"

static uint64_t suite = UINT64_C(14695981039346656037);

/* A paragraph stacked after those before it (litryn_block_layout_stack): its positions in the
 * flow of a layout set without frames. */
typedef struct stacked_paragraph
{
    size_t input_paragraph, first_line, line_count;
    int64_t before, after, outer_start, content_start, content_end, outer_end;
} stacked_paragraph;

/* A result's paragraphs and lines stacked from zero, read through its reader. */
typedef struct stacked
{
    size_t paragraph_count, line_count;
    int64_t block_extent;
    stacked_paragraph *paragraphs;
    litryn_block_layout_line *lines;
} stacked;

static void stack_free(stacked *v)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_deallocate(a, v->paragraphs, v->paragraph_count * sizeof(*v->paragraphs),
                      _Alignof(stacked_paragraph));
    litryn_deallocate(a, v->lines, v->line_count * sizeof(*v->lines),
                      _Alignof(litryn_block_layout_line));
    *v = (stacked){0};
}

static bool stack_of(const litryn_block_layout_result *r, stacked *v)
{
    litryn_block_layout_reader read;
    CHECK(litryn_block_layout_read(r, &read) == LITRYN_OK);
    litryn_allocator a = litryn_allocator_system();
    *v = (stacked){.paragraph_count = read.paragraph_count, .line_count = read.line_count};
    CHECK(!v->paragraph_count ||
          litryn_allocate(a, v->paragraph_count * sizeof(*v->paragraphs),
                          _Alignof(stacked_paragraph), (void **)&v->paragraphs) == LITRYN_OK);
    CHECK(!v->line_count ||
          litryn_allocate(a, v->line_count * sizeof(*v->lines), _Alignof(litryn_block_layout_line),
                          (void **)&v->lines) == LITRYN_OK);
    int64_t cursor = 0;
    for (size_t pi = 0; pi < v->paragraph_count; ++pi)
    {
        const litryn_block_layout_paragraph p = litryn_block_layout_paragraph_at(&read, pi);
        CHECK(p.content_start == p.before && p.content_end >= p.content_start &&
              p.outer_end == p.content_end + p.after);
        v->paragraphs[pi] = (stacked_paragraph){.input_paragraph = p.input_paragraph,
                                                .first_line = p.first_line,
                                                .line_count = p.line_count,
                                                .before = p.before,
                                                .after = p.after,
                                                .outer_start = cursor,
                                                .content_start = cursor + p.content_start,
                                                .content_end = cursor + p.content_end,
                                                .outer_end = cursor + p.outer_end};
        cursor += p.outer_end;
    }
    litryn_block_layout_stack stack = {0};
    for (size_t li = 0; li < v->line_count; ++li)
    {
        CHECK(litryn_block_layout_stacked_line(&read, &stack, li, &v->lines[li]) == LITRYN_OK);
    }
    CHECK(litryn_block_layout_extent(&read, &v->block_extent) == LITRYN_OK &&
          v->block_extent == cursor);
    return true;
}

static uint64_t fingerprint(const stacked *v, const litryn_block_layout_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
#define H(x) h = hash(h, (uint64_t)(x))
    H(v->block_extent);
    H(v->paragraph_count);
    H(v->line_count);
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const stacked_paragraph *p = &v->paragraphs[i];
        H(p->input_paragraph);
        H(p->first_line);
        H(p->line_count);
        H(p->before);
        H(p->after);
        H(p->outer_start);
        H(p->content_start);
        H(p->content_end);
        H(p->outer_end);
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_block_layout_line *l = &v->lines[i];
        H(l->input_line);
        H(l->paragraph);
        H(l->block_start);
        H(l->baseline);
        H(l->block_end);
    }
    H(w->paragraphs);
    H(w->lines);
    H(w->spacing_policy_calls);
    H(w->zero_spacing_paragraphs);
    H(w->nonzero_before);
    H(w->nonzero_after);
    H(w->empty_paragraphs);
    H(w->max_lines_per_paragraph);
#undef H
    return h;
}

typedef struct spacing_state
{
    size_t calls, fail_at;
    unsigned invalid;
    bool overflow;
} spacing_state;

static litryn_result spacing(void *user, const litryn_block_layout_spacing_request *q,
                             litryn_block_layout_spacing *out)
{
    spacing_state *s = user;
    ++s->calls;
    if (s->calls == s->fail_at)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_line_geometry_view v;
    if (litryn_line_geometry_get(q->geometry, &v) != LITRYN_OK ||
        q->paragraph >= v.paragraph_count ||
        q->input_paragraph != v.paragraphs[q->paragraph].input_paragraph ||
        q->line_count != v.paragraphs[q->paragraph].line_count ||
        q->content_extent != v.paragraphs[q->paragraph].block_extent)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = q->paragraph % 2 ? (litryn_block_layout_spacing){7, 11}
                            : (litryn_block_layout_spacing){3, 5};
    if (s->invalid == 1)
    {
        out->before = -1;
    }
    if (s->invalid == 2)
    {
        out->after = -1;
    }
    if (s->overflow)
    {
        out->before = INT64_MAX;
    }
    return LITRYN_OK;
}

static bool translate(const stacked *v, const litryn_line_geometry_view *g)
{
    CHECK(v->paragraph_count == g->paragraph_count && v->line_count == g->line_count);
    int64_t cursor = 0;
    for (size_t pi = 0; pi < v->paragraph_count; ++pi)
    {
        const stacked_paragraph *p = &v->paragraphs[pi];
        CHECK(p->outer_start == cursor && p->content_start == cursor + p->before);
        CHECK(p->content_end == p->content_start + g->paragraphs[pi].block_extent);
        CHECK(p->outer_end == p->content_end + p->after);
        for (size_t i = 0; i < p->line_count; ++i)
        {
            size_t li = p->first_line + i;
            CHECK(v->lines[li].input_line == li && v->lines[li].paragraph == pi);
            CHECK(v->lines[li].block_start == p->content_start + g->lines[li].block_start);
            CHECK(v->lines[li].baseline == p->content_start + g->lines[li].baseline);
            CHECK(v->lines[li].block_end == p->content_start + g->lines[li].block_end);
        }
        cursor = p->outer_end;
    }
    CHECK(v->block_extent == cursor);
    return true;
}

static bool basic(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "A\n\nB", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv));
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    CHECK(c.gv.paragraph_count == 2 && c.gv.paragraphs[0].block_extent == 20 &&
          c.gv.paragraphs[1].block_extent == 30);
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    uint64_t before = lower_snapshot(&cv, &c);
    litryn_block_layout_request q = {.geometry = c.g.result};
    litryn_block_layout_report r;
    stacked v = {0};
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(stack_of(r.result, &v) && translate(&v, &c.gv));
    CHECK(v.block_extent == 50 && v.paragraphs[1].content_start == 20);
    CHECK(r.work.spacing_policy_calls == 0 && r.work.zero_spacing_paragraphs == 2);
    suite = hash(suite, fingerprint(&v, &r.work));
    stack_free(&v);
    litryn_block_layout_destroy(r.result);
    spacing_state state = {0};
    q.spacing = spacing;
    q.spacing_user = &state;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(stack_of(r.result, &v) && translate(&v, &c.gv));
    CHECK(v.paragraphs[0].outer_start == 0 && v.paragraphs[0].content_start == 3 &&
          v.paragraphs[0].content_end == 23 && v.paragraphs[0].outer_end == 28);
    CHECK(v.paragraphs[1].outer_start == 28 && v.paragraphs[1].content_start == 35 &&
          v.paragraphs[1].content_end == 65 && v.paragraphs[1].outer_end == 76 &&
          v.block_extent == 76);
    CHECK(v.paragraphs[1].content_start - v.paragraphs[0].content_end == 12);
    CHECK(state.calls == 2 && r.work.spacing_policy_calls == 2);
    suite = hash(suite, fingerprint(&v, &r.work));
    stack_free(&v);
    litryn_block_layout_destroy(r.result);
    CHECK(before == lower_snapshot(&cv, &c) && c.metrics == c.g.work.metric_calls &&
          c.g.work.metric_calls + c.g.work.metrics_reused == 2 && c.struts == 2);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    puts("block spacing: zero=50, explicit=76, gap=12; source detached; no repeated metrics");
    return true;
}

static bool failures(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a\\newline()b\n\nc", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv));
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    spacing_state state = {0};
    litryn_block_layout_request q = {
        .geometry = c.g.result, .spacing = spacing, .spacing_user = &state};
    litryn_block_layout_report sentinel;
    litryn_block_layout_report r;
    memset(&sentinel, 0x5a, sizeof(sentinel));
    for (unsigned i = 1; i <= 2; ++i)
    {
        state = (spacing_state){.invalid = i};
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_BLOCK_LAYOUT_INVALID_SPACING && !r.result && r.paragraph == 0);
    }
    for (size_t i = 1; i <= 2; ++i)
    {
        state = (spacing_state){.fail_at = i};
        memcpy(&r, &sentinel, sizeof(r));
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&r, &sentinel, sizeof(r)) == 0);
    }
    state = (spacing_state){.overflow = true};
    memcpy(&r, &sentinel, sizeof(r));
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_LIMIT);
    CHECK(memcmp(&r, &sentinel, sizeof(r)) == 0);
    state = (spacing_state){0};
    test_allocator_state counted = {0};
    CHECK(litryn_block_layout_build(test_allocator_make(&counted), &q, &r) == LITRYN_OK);
    litryn_block_layout_destroy(r.result);
    const size_t attempts = counted.attempts;
    for (size_t fail = 1; fail <= attempts + 1; ++fail)
    {
        test_allocator_state a = {.fail_on_attempt = fail};
        memcpy(&r, &sentinel, sizeof(r));
        litryn_result status = litryn_block_layout_build(test_allocator_make(&a), &q, &r);
        if (fail <= attempts)
        {
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && memcmp(&r, &sentinel, sizeof(r)) == 0);
            CHECK(a.live_count == 0 && !a.metadata_error);
            a.fail_on_attempt = 0;
            CHECK(litryn_block_layout_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
                  r.result);
        }
        else
        {
            CHECK(status == LITRYN_OK && a.attempts == attempts);
        }
        litryn_block_layout_destroy(r.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    /* Deliberate test-only corruption of published values; restore each case. */
    litryn_line_geometry_paragraph *p = (litryn_line_geometry_paragraph *)c.gv.paragraphs;
    litryn_line_geometry_line *l = (litryn_line_geometry_line *)c.gv.lines;
    litryn_line_geometry_paragraph saved[2];
    memcpy(saved, p, sizeof(saved));
    litryn_line_geometry_line lines[3];
    memcpy(lines, l, sizeof(lines));
    for (unsigned which = 0; which < 12; ++which)
    {
        switch (which)
        {
            case 0:
                p[0].first_line = 1;
                break;
            case 1:
                p[1].first_line = 1;
                break;
            case 2:
                p[1].line_count = SIZE_MAX;
                break;
            case 3:
                p[1].line_count = 0;
                p[1].block_extent = 0;
                break;
            case 4:
                l[0].paragraph = 1;
                break;
            case 5:
                l[0].block_start = -1;
                break;
            case 6:
                l[0].baseline = -1;
                break;
            case 7:
                l[0].block_end = l[0].baseline - 1;
                break;
            case 8:
                l[1].block_start++;
                break;
            case 9:
                p[0].block_extent++;
                break;
            case 10:
                p[0].block_extent = -1;
                break;
            case 11:
                p[0].line_count = 0;
                break;
        }
        state.calls = 0;
        memcpy(&r, &sentinel, sizeof(r));
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(memcmp(&r, &sentinel, sizeof(r)) == 0);
        memcpy(p, saved, sizeof(saved));
        memcpy(l, lines, sizeof(lines));
    }
    /* Coherent huge intervals: each paragraph's own positions fit, from its own start; stacked
     * one after another they do not. */
    p[0].block_extent = INT64_MAX;
    l[1].block_end = INT64_MAX;
    q.spacing = NULL;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    litryn_block_layout_reader read;
    litryn_layout_unit extent;
    CHECK(litryn_block_layout_read(r.result, &read) == LITRYN_OK &&
          litryn_block_layout_extent(&read, &extent) == LITRYN_ERROR_LIMIT);
    litryn_block_layout_destroy(r.result);
    memcpy(p, saved, sizeof(saved));
    memcpy(l, lines, sizeof(lines));
    /* The first paragraph's after fills INT64_MAX: its own positions fit. */
    p[0].block_extent = INT64_MAX - 8;
    l[1].block_end = p[0].block_extent;
    q.spacing = spacing;
    state = (spacing_state){0};
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(state.calls == 2);
    litryn_block_layout_destroy(r.result);
    /* content fits but after does not. */
    p[0].block_extent = INT64_MAX - 3;
    l[1].block_end = p[0].block_extent;
    state = (spacing_state){0};
    memcpy(&r, &sentinel, sizeof(r));
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_LIMIT);
    CHECK(state.calls == 1 && memcmp(&r, &sentinel, sizeof(r)) == 0);
    memcpy(p, saved, sizeof(saved));
    memcpy(l, lines, sizeof(lines));
    CHECK(litryn_block_layout_build(litryn_allocator_system(), NULL, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_block_layout_get(NULL, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_block_layout_destroy(NULL);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    printf("block failures: 12 topology corruptions, negative spacing, overflow, late callback, "
           "all %zu allocations/retry\n",
           attempts);
    return true;
}

static bool topology_and_horizontal(void)
{
    const char *texts[] = {"",
                           "\\strong{}",
                           "\\newline()\n\n\\newline()\n\n\\newline()",
                           "\\newline()\\newline()\n\nz",
                           "ab­",
                           "a b c"};
    const size_t paragraphs[] = {0, 0, 3, 2, 1, 1};
    const size_t counts[] = {0, 0, 6, 4, 2, 2};
    for (size_t i = 0; i < 6; ++i)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 2};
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
        uint64_t projection = 0;
        for (unsigned adjusted = 0; adjusted < 2; ++adjusted)
        {
            chain c = {0};
            CHECK(derive(cr.result, adjusted != 0, &c));
            uint64_t before = lower_snapshot(&cv, &c);
            spacing_state state = {0};
            litryn_block_layout_request q = {
                .geometry = c.g.result, .spacing = spacing, .spacing_user = &state};
            litryn_block_layout_report r;
            stacked v = {0};
            CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
                  r.result);
            CHECK(stack_of(r.result, &v) && translate(&v, &c.gv));
            CHECK(v.paragraph_count == paragraphs[i] && v.line_count == counts[i]);
            CHECK(state.calls == paragraphs[i]);
            if (i == 2)
            {
                CHECK(v.paragraphs[0].content_end - v.paragraphs[0].content_start == 40);
            }
            if (i == 3)
            {
                CHECK(v.paragraphs[0].line_count == 3);
            }
            if (i == 4)
            {
                CHECK(c.g.work.display_only_lines == 1);
            }
            uint64_t value = fingerprint(&v, &r.work);
            if (!adjusted)
            {
                projection = value;
            }
            else
            {
                CHECK(value == projection);
            }
            suite = hash(suite, value);
            stack_free(&v);
            litryn_block_layout_destroy(r.result);
            CHECK(before == lower_snapshot(&cv, &c));
            release(&c);
        }
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    puts("block empty/consecutive-empty/HardBreak/display-only topology; horizontal changes leave "
         "placement identical");
    return true;
}

static bool mixed_heights(void)
{
    setup s = {0};
    backend b = {.alternate_faces = true};
    CHECK(prepare(&s, "a \\format(font-family: \"Other\", font-size: 2em){b}\\newline()c\n\nd", 0,
                  &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, 100, &cr, &cv));
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    CHECK(c.gv.line_count == 3 && c.gv.lines[0].content_ascent == 28);
    CHECK(c.gv.lines[0].block_end == 36 && c.gv.paragraphs[0].block_extent == 56);
    litryn_block_layout_request q = {.geometry = c.g.result};
    litryn_block_layout_report r;
    stacked v = {0};
    size_t metrics_before = c.metrics;
    size_t struts_before = c.struts;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
    CHECK(stack_of(r.result, &v) && translate(&v, &c.gv));
    CHECK(v.lines[2].block_start == 56 && v.block_extent == 86);
    CHECK(c.metrics == metrics_before && c.struts == struts_before);
    suite = hash(suite, fingerprint(&v, &r.work));
    stack_free(&v);
    litryn_block_layout_destroy(r.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    puts("block mixed faces/sizes/struts: local heights 36/20/30, translated extent 86");
    return true;
}

static bool locality_and_long(void)
{
    uint64_t expected = 0;
    const size_t unrelated[] = {0, 100, 1000};
    for (size_t k = 0; k < 4; ++k)
    {
        size_t n = k == 3 ? 4096 : unrelated[k];
        char *text;
        size_t capacity = k == 3 ? 3 * n + 1 : 7 * n + 20;
        CHECK(litryn_allocate(litryn_allocator_system(), capacity, 1, (void **)&text) == LITRYN_OK);
        size_t at = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const char *part = k == 3 ? "x\n\n" : "other\n\n";
            size_t length = strlen(part);
            memcpy(text + at, part, length);
            at += length;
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
        spacing_state state = {0};
        test_allocator_state a = {0};
        litryn_block_layout_request q = {
            .geometry = c.g.result, .spacing = spacing, .spacing_user = &state};
        litryn_block_layout_report r;
        stacked v = {0};
        CHECK(litryn_block_layout_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
        CHECK(stack_of(r.result, &v) && translate(&v, &c.gv));
        CHECK(r.work.paragraphs == (k == 3 ? n : 1));
        CHECK(r.work.lines == r.work.paragraphs && state.calls == r.work.paragraphs);
        CHECK(r.work.max_lines_per_paragraph == 1);
        uint64_t f = fingerprint(&v, &r.work);
        if (!k)
        {
            expected = f;
        }
        if (k < 3)
        {
            CHECK(f == expected);
        }
        else
        {
            CHECK(v.block_extent == 155648);
        }
        printf("block %s=%zu: paragraphs=%zu lines=%zu policies=%zu allocations=%zu "
               "fingerprint=%016llx\n",
               k == 3 ? "long" : "locality", n, r.work.paragraphs, r.work.lines,
               r.work.spacing_policy_calls, a.attempts, (unsigned long long)f);
        suite = hash(suite, f);
        stack_free(&v);
        litryn_block_layout_destroy(r.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
        release(&c);
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    return true;
}

int main(void)
{
    if (!basic() || !failures() || !topology_and_horizontal() || !mixed_heights() ||
        !locality_and_long())
    {
        return 1;
    }
    printf("block layout fingerprint=%016llx\n", (unsigned long long)suite);
    return suite == UINT64_C(0x2da0c84077997d90) ? 0 : 1;
}
