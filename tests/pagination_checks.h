#ifndef LITRYN_TEST_PAGINATION_CHECKS_H
#define LITRYN_TEST_PAGINATION_CHECKS_H
#include "pagination.h"
#include "test.h"

static uint64_t page_hash(uint64_t h, uint64_t v)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        h ^= (v >> (8 * i)) & 255;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t page_fingerprint(const litryn_pagination_view *v, const litryn_pagination_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
#define H(x) h = page_hash(h, (uint64_t)(x))
    H(v->page_block_extent);
    H(v->page_count);
    H(v->line_count);
    for (size_t i = 0; i < v->page_count; ++i)
    {
        const litryn_pagination_page *p = &v->pages[i];
        H(p->first_line);
        H(p->line_count);
        H(p->flow_start);
        H(p->flow_end);
        H(p->block_extent);
        H(p->blank);
        H(p->overfull);
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_pagination_line *l = &v->lines[i];
        H(l->input_line);
        H(l->page);
        H(l->paragraph);
        H(l->block_start);
        H(l->baseline);
        H(l->block_end);
    }
    H(w->pages);
    H(w->lines);
    H(w->blank_pages);
    H(w->overfull_pages);
    H(w->nominal_boundaries);
    H(w->snapped_boundaries);
    H(w->exact_line_start_boundaries);
    H(w->exact_line_end_boundaries);
    H(w->lines_examined);
    H(w->max_lines_per_page);
#undef H
    return h;
}

/* Block layout's lines stacked from zero, each paragraph's outer start the outer end before it,
 * and the stack's extent: summed here, apart from the production stack. */
typedef struct page_stack
{
    size_t line_count;
    int64_t block_extent;
    litryn_block_layout_line *lines;
} page_stack;

static bool page_stack_of(litryn_block_layout_reader *r, page_stack *out)
{
    *out = (page_stack){.line_count = r->line_count};
    CHECK(!out->line_count ||
          litryn_allocate(litryn_allocator_system(), out->line_count * sizeof(*out->lines),
                          _Alignof(litryn_block_layout_line), (void **)&out->lines) == LITRYN_OK);
    int64_t cursor = 0;
    for (size_t pi = 0; pi < r->paragraph_count; ++pi)
    {
        const litryn_block_layout_paragraph p = litryn_block_layout_paragraph_at(r, pi);
        for (size_t i = 0; i < p.line_count; ++i)
        {
            CHECK(p.first_line + i < out->line_count);
            litryn_block_layout_line l = litryn_block_layout_line_at(r, p.first_line + i);
            l.block_start += cursor;
            l.baseline += cursor;
            l.block_end += cursor;
            out->lines[p.first_line + i] = l;
        }
        cursor += p.outer_end;
    }
    out->block_extent = cursor;
    return true;
}

static void page_stack_free(page_stack *s)
{
    litryn_deallocate(litryn_allocator_system(), s->lines, s->line_count * sizeof(*s->lines),
                      _Alignof(litryn_block_layout_line));
    *s = (page_stack){0};
}

/* Independent test oracle: inspect all line intervals for each nominal boundary,
 * rather than using the production monotone cursor. No production helper calls. */
static bool page_verify_stack(const page_stack *b, const litryn_pagination_view *v,
                              const litryn_pagination_work *w);

static bool page_verify(litryn_block_layout_reader *r, const litryn_pagination_view *v,
                        const litryn_pagination_work *w)
{
    page_stack b;
    CHECK(page_stack_of(r, &b));
    const bool ok = page_verify_stack(&b, v, w);
    page_stack_free(&b);
    return ok;
}

static bool page_verify_stack(const page_stack *b, const litryn_pagination_view *v,
                              const litryn_pagination_work *w)
{
    size_t next = 0;
    size_t blanks = 0;
    size_t overs = 0;
    size_t snaps = 0;
    size_t starts = 0;
    size_t ends = 0;
    size_t peak = 0;
    int64_t cursor = 0;
    for (size_t pi = 0; pi < v->page_count; ++pi)
    {
        const litryn_pagination_page *p = &v->pages[pi];
        int64_t left = b->block_extent - cursor;
        int64_t nominal = cursor + (left < v->page_block_extent ? left : v->page_block_extent);
        int64_t expected = nominal;
        for (size_t i = 0; i < b->line_count; ++i)
        {
            const litryn_block_layout_line *l = &b->lines[i];
            starts += l->block_start == nominal;
            ends += l->block_end == nominal;
            if (l->block_start < nominal && nominal < l->block_end)
            {
                expected = l->block_start > cursor ? l->block_start : l->block_end;
                snaps += l->block_start > cursor;
            }
        }
        CHECK(p->flow_start == cursor && p->flow_end == expected && expected > cursor);
        CHECK(p->block_extent == expected - cursor && p->first_line == next);
        CHECK(p->blank == (p->line_count == 0));
        CHECK(p->overfull == (p->block_extent > v->page_block_extent));
        if (p->overfull)
        {
            CHECK(p->line_count == 1 && b->lines[next].block_start == cursor &&
                  b->lines[next].block_end == expected);
        }
        for (size_t i = 0; i < p->line_count; ++i)
        {
            CHECK(next < v->line_count && next < b->line_count);
            const litryn_pagination_line *l = &v->lines[next];
            const litryn_block_layout_line *in = &b->lines[next];
            CHECK(l->input_line == next && l->page == pi && l->paragraph == in->paragraph);
            CHECK(in->block_start >= cursor && in->block_end <= expected);
            CHECK(l->block_start == in->block_start - cursor &&
                  l->baseline == in->baseline - cursor && l->block_end == in->block_end - cursor);
            ++next;
        }
        if (next < b->line_count)
        {
            CHECK(b->lines[next].block_start >= expected);
        }
        blanks += p->blank;
        overs += p->overfull;
        if (p->line_count > peak)
        {
            peak = p->line_count;
        }
        cursor = expected;
    }
    CHECK(cursor == b->block_extent && next == b->line_count && next == v->line_count);
    CHECK(w->lines == next && w->lines_examined == next && w->pages == v->page_count);
    CHECK(w->nominal_boundaries == w->pages && w->blank_pages == blanks &&
          w->overfull_pages == overs);
    CHECK(w->snapped_boundaries == snaps && w->exact_line_start_boundaries == starts &&
          w->exact_line_end_boundaries == ends && w->max_lines_per_page == peak);
    return true;
}
#endif
