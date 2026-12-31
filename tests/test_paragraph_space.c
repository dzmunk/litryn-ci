#include "block_geometry_fixture.h"
#include "page_stack.h"

static uint64_t suite = UINT64_C(14695981039346656037);

/* A paragraph stacked after those before it: its positions in the flow of a layout set without
 * frames. */
typedef struct stacked_paragraph
{
    size_t input_paragraph, first_line, line_count;
    int64_t before, after, outer_start, content_start, content_end, outer_end;
} stacked_paragraph;

/* Paragraphs and lines stacked from zero, the lines by the production stack. */
typedef struct stacked
{
    size_t paragraph_count, line_count;
    int64_t block_extent;
    stacked_paragraph *paragraphs;
    litryn_pagination_stacked_line *lines;
} stacked;

static void stack_free(stacked *v)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_deallocate(a, v->paragraphs, v->paragraph_count * sizeof(*v->paragraphs),
                      _Alignof(stacked_paragraph));
    litryn_deallocate(a, v->lines, v->line_count * sizeof(*v->lines),
                      _Alignof(litryn_pagination_stacked_line));
    *v = (stacked){0};
}

/* What the production stack says of every line and of the whole is what the oracle sums. */
static bool stack_of(const litryn_line_geometry *geometry, stacked *v)
{
    page_stack oracle;
    CHECK(page_stack_of(geometry, &oracle));
    litryn_pagination_stack stack;
    CHECK(litryn_pagination_stack_open(geometry, &stack) == LITRYN_OK);
    litryn_line_geometry_reader read = stack.read;
    litryn_allocator a = litryn_allocator_system();
    *v = (stacked){.paragraph_count = read.composed.paragraph_count,
                   .line_count = read.composed.line_count};
    CHECK(!v->paragraph_count ||
          litryn_allocate(a, v->paragraph_count * sizeof(*v->paragraphs),
                          _Alignof(stacked_paragraph), (void **)&v->paragraphs) == LITRYN_OK);
    CHECK(!v->line_count || litryn_allocate(a, v->line_count * sizeof(*v->lines),
                                            _Alignof(litryn_pagination_stacked_line),
                                            (void **)&v->lines) == LITRYN_OK);
    litryn_pagination_stacked_line past;
    bool more = true;
    for (size_t i = 0; i < v->line_count; ++i)
    {
        CHECK(litryn_pagination_stack_next(&stack, &v->lines[i], &more) == LITRYN_OK && more);
        CHECK(!memcmp(&v->lines[i], &oracle.lines[i], sizeof(*v->lines)));
    }
    CHECK(litryn_pagination_stack_next(&stack, &past, &more) == LITRYN_OK && !more);
    int64_t cursor = 0;
    int64_t spaces = 0;
    for (size_t pi = 0; pi < v->paragraph_count; ++pi)
    {
        const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(&read.composed, pi);
        litryn_line_geometry_space space;
        CHECK(litryn_line_geometry_space_at(&read, pi, &space) == LITRYN_OK);
        const int64_t start = cursor + space.before;
        const int64_t end =
            p.line_count ? oracle.lines[p.first_line + p.line_count - 1].block_end : start;
        v->paragraphs[pi] = (stacked_paragraph){.input_paragraph = p.input_paragraph,
                                                .first_line = p.first_line,
                                                .line_count = p.line_count,
                                                .before = space.before,
                                                .after = space.after,
                                                .outer_start = cursor,
                                                .content_start = start,
                                                .content_end = end,
                                                .outer_end = end + space.after};
        cursor = end + space.after;
        spaces += space.before + space.after;
    }
    litryn_layout_unit space;
    CHECK(litryn_pagination_extent(geometry, &v->block_extent, &space) == LITRYN_OK);
    CHECK(v->block_extent == cursor && stack.end == cursor && oracle.block_extent == cursor &&
          space == spaces);
    page_stack_free(&oracle);
    return true;
}

static uint64_t fingerprint(const stacked *v)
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
        const litryn_pagination_stacked_line *l = &v->lines[i];
        H(i);
        H(l->paragraph);
        H(l->block_start);
        H(l->baseline);
        H(l->block_end);
    }
#undef H
    return h;
}

typedef struct space_state
{
    size_t calls, fail_at;
    unsigned invalid;
    bool overflow;
} space_state;

static litryn_result space_of(void *user, const litryn_line_geometry_space_request *q,
                              litryn_line_geometry_space *out)
{
    space_state *s = user;
    ++s->calls;
    if (s->calls == s->fail_at)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    *out =
        q->paragraph % 2 ? (litryn_line_geometry_space){7, 11} : (litryn_line_geometry_space){3, 5};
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

/* c's lines with the space `state` asks, none for NULL, stacked: each paragraph is as high as
 * without it. */
static bool spaced(chain *c, space_state *state, stacked *v)
{
    litryn_line_geometry *geometry;
    stacked plain = {0};
    CHECK(geometry_of(c, state ? space_of : NULL, state, &geometry) == LITRYN_OK);
    CHECK(stack_of(geometry, v) && stack_of(c->g, &plain));
    CHECK(!state || !v->paragraph_count || state->calls);
    CHECK(plain.paragraph_count == v->paragraph_count && plain.line_count == v->line_count);
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const stacked_paragraph *p = &v->paragraphs[i];
        const stacked_paragraph *q = &plain.paragraphs[i];
        CHECK(!q->before && !q->after &&
              p->content_end - p->content_start == q->content_end - q->content_start);
    }
    stack_free(&plain);
    litryn_line_geometry_destroy(geometry);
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
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    const uint64_t before = lower_snapshot(&cv, &c);
    stacked v = {0};
    CHECK(spaced(&c, NULL, &v));
    CHECK(v.paragraph_count == 2 && v.block_extent == 50 && v.paragraphs[1].content_start == 20);
    suite = hash(suite, fingerprint(&v));
    stack_free(&v);
    space_state state = {0};
    CHECK(spaced(&c, &state, &v));
    CHECK(v.paragraphs[0].outer_start == 0 && v.paragraphs[0].content_start == 3 &&
          v.paragraphs[0].content_end == 23 && v.paragraphs[0].outer_end == 28);
    CHECK(v.paragraphs[1].outer_start == 28 && v.paragraphs[1].content_start == 35 &&
          v.paragraphs[1].content_end == 65 && v.paragraphs[1].outer_end == 76 &&
          v.block_extent == 76);
    CHECK(v.paragraphs[1].content_start - v.paragraphs[0].content_end == 12);
    suite = hash(suite, fingerprint(&v));
    stack_free(&v);
    CHECK(before == lower_snapshot(&cv, &c));
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    puts("paragraph space: zero=50, explicit=76, gap=12; source detached");
    return true;
}

/* The space `user` holds after the second paragraph, none elsewhere. */
static litryn_result space_given(void *user, const litryn_line_geometry_space_request *q,
                                 litryn_line_geometry_space *out)
{
    *out = q->paragraph == 1 ? *(const litryn_line_geometry_space *)user
                             : (litryn_line_geometry_space){0};
    return LITRYN_OK;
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
    space_state state = {0};
    litryn_line_geometry *geometry;
    litryn_layout_unit whole = 7;
    CHECK(geometry_of(&c, space_of, &state, &geometry) == LITRYN_OK);
    for (unsigned i = 0; i < 5; ++i)
    {
        state = (space_state){.invalid = i < 2 ? i + 1 : 0,
                              .fail_at = i == 2 || i == 3 ? i - 1 : 0,
                              .overflow = i == 4};
        CHECK(litryn_pagination_extent(geometry, &whole, NULL) ==
              (i < 2   ? LITRYN_ERROR_INVALID_ARGUMENT
               : i < 4 ? LITRYN_ERROR_OUT_OF_MEMORY
                       : LITRYN_ERROR_LIMIT));
        CHECK(whole == 7);
    }
    litryn_line_geometry_destroy(geometry);
    /* The most space after the last paragraph fits, and one more does not: its lines still do. */
    CHECK(litryn_pagination_extent(c.g, &whole, NULL) == LITRYN_OK);
    for (int64_t more = 0; more <= 1; ++more)
    {
        litryn_line_geometry_space most = {.after = INT64_MAX - whole + more};
        litryn_layout_unit extent;
        CHECK(geometry_of(&c, space_given, &most, &geometry) == LITRYN_OK);
        const litryn_result status = litryn_pagination_extent(geometry, &extent, NULL);
        CHECK(more ? status == LITRYN_ERROR_LIMIT : status == LITRYN_OK && extent == INT64_MAX);
        litryn_pagination_stack stack;
        litryn_pagination_stacked_line line;
        bool next = true;
        CHECK(litryn_pagination_stack_open(geometry, &stack) == LITRYN_OK);
        for (size_t i = 0; i < cv.line_count; ++i)
        {
            CHECK(litryn_pagination_stack_next(&stack, &line, &next) == LITRYN_OK && next);
        }
        CHECK(litryn_pagination_stack_next(&stack, &line, &next) == status);
        litryn_line_geometry_destroy(geometry);
    }
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    puts("paragraph space refused: negative, too much, a late callback; the output untouched");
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
            space_state state = {0};
            stacked v = {0};
            CHECK(spaced(&c, &state, &v));
            CHECK(v.paragraph_count == paragraphs[i] && v.line_count == counts[i]);
            if (i == 2)
            {
                CHECK(v.paragraphs[0].content_end - v.paragraphs[0].content_start == 40);
            }
            if (i == 3)
            {
                CHECK(v.paragraphs[0].line_count == 3);
            }
            uint64_t value = fingerprint(&v);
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
            CHECK(before == lower_snapshot(&cv, &c));
            release(&c);
        }
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    puts("paragraph space: empty/consecutive-empty/HardBreak/display-only topology; horizontal "
         "changes leave "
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
    stacked v = {0};
    CHECK(spaced(&c, NULL, &v));
    CHECK(v.line_count == 3 && v.lines[0].block_end == 36 && v.lines[2].block_start == 56 &&
          v.block_extent == 86);
    suite = hash(suite, fingerprint(&v));
    stack_free(&v);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    puts("paragraph space: mixed faces/sizes/struts: local heights 36/20/30, translated extent 86");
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
        space_state state = {0};
        stacked v = {0};
        CHECK(spaced(&c, &state, &v));
        CHECK(v.paragraph_count == (k == 3 ? n : 1) && v.line_count == v.paragraph_count);
        uint64_t f = fingerprint(&v);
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
        printf("paragraph space %s=%zu: paragraphs=%zu fingerprint=%016llx\n",
               k == 3 ? "long" : "locality", n, v.paragraph_count, (unsigned long long)f);
        suite = hash(suite, f);
        stack_free(&v);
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
    printf("paragraph space fingerprint=%016llx\n", (unsigned long long)suite);
    return suite == UINT64_C(0x387622956b6d001d) ? 0 : 1;
}
