#include "block_geometry_fixture.h"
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
                      c.pv.lines[0].left_protrusion);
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

int main(void)
{
    if (!physical_lines() || !locality_and_long())
    {
        return 1;
    }
    printf("pagination integration fingerprint=%016llx\n", (unsigned long long)suite);
    return suite == UINT64_C(0x5d3c00a499b49af3) ? 0 : 1;
}
