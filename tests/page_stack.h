#ifndef LITRYN_TEST_PAGE_STACK_H
#define LITRYN_TEST_PAGE_STACK_H
#include "pagination.h"
#include "test.h"

/* The lines stacked from zero, each paragraph between its space before and after, and the stack's
 * extent: summed here, apart from the production stack. */
typedef struct page_stack
{
    size_t line_count;
    int64_t block_extent;
    litryn_pagination_stacked_line *lines;
} page_stack;

static bool page_stack_of(const litryn_line_geometry *geometry, page_stack *out)
{
    litryn_line_geometry_reader r;
    CHECK(litryn_line_geometry_read(geometry, &r) == LITRYN_OK);
    *out = (page_stack){.line_count = r.composed.line_count};
    CHECK(!out->line_count ||
          litryn_allocate(litryn_allocator_system(), out->line_count * sizeof(*out->lines),
                          _Alignof(litryn_pagination_stacked_line),
                          (void **)&out->lines) == LITRYN_OK);
    int64_t cursor = 0;
    for (size_t pi = 0; pi < r.composed.paragraph_count; ++pi)
    {
        const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(&r.composed, pi);
        litryn_line_geometry_space space;
        CHECK(litryn_line_geometry_space_at(&r, pi, &space) == LITRYN_OK);
        cursor += space.before;
        for (size_t i = p.first_line; i < p.first_line + p.line_count; ++i)
        {
            litryn_line_geometry_line l;
            CHECK(i < out->line_count && litryn_line_geometry_line_at(&r, i, &l) == LITRYN_OK);
            out->lines[i] = (litryn_pagination_stacked_line){
                .paragraph = pi,
                .block_start = cursor,
                .baseline = cursor + l.above_baseline,
                .block_end = cursor + l.above_baseline + l.below_baseline};
            cursor = out->lines[i].block_end;
        }
        cursor += space.after;
    }
    out->block_extent = cursor;
    return true;
}

static void page_stack_free(page_stack *s)
{
    litryn_deallocate(litryn_allocator_system(), s->lines, s->line_count * sizeof(*s->lines),
                      _Alignof(litryn_pagination_stacked_line));
    *s = (page_stack){0};
}

#endif
