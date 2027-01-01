/* A line geometry's lines in pages of one height. */
#include "pagination.h"
#include <litryn/vector.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

struct litryn_pagination_result
{
    litryn_allocator allocator;
    const litryn_line_geometry *geometry;
    litryn_layout_unit page_block_extent;
    litryn_vector pages;
    litryn_pagination_line *lines;
    size_t line_count;
};

static litryn_result add(litryn_layout_unit a, litryn_layout_unit b, litryn_layout_unit *out)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

litryn_result litryn_pagination_stack_open(const litryn_line_geometry *geometry,
                                           litryn_pagination_stack *out)
{
    if (!geometry || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_pagination_stack){0};
    return litryn_line_geometry_read(geometry, &out->read);
}

litryn_result litryn_pagination_stack_next(litryn_pagination_stack *s,
                                           litryn_pagination_stacked_line *out, bool *more)
{
    while (!s->left)
    {
        TRY(add(s->end, s->after, &s->end));
        s->after = 0;
        *more = s->paragraph < s->read.composed.paragraph_count;
        if (!*more)
        {
            return s->line == s->read.composed.line_count ? LITRYN_OK
                                                          : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_lineflow_paragraph p =
            litryn_line_compose_paragraph_at(&s->read.composed, s->paragraph);
        litryn_line_geometry_space space;
        TRY(litryn_line_geometry_space_at(&s->read, s->paragraph, &space));
        if (p.first_line != s->line || p.line_count > s->read.composed.line_count - s->line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(add(s->end, space.before, &s->end));
        s->after = space.after;
        s->left = p.line_count;
        ++s->paragraph;
    }
    litryn_line_geometry_line l;
    TRY(litryn_line_geometry_line_at(&s->read, s->line, &l));
    *out = (litryn_pagination_stacked_line){.paragraph = s->paragraph - 1, .block_start = s->end};
    TRY(add(out->block_start, l.above_baseline, &out->baseline));
    TRY(add(out->baseline, l.below_baseline, &out->block_end));
    s->end = out->block_end;
    ++s->line;
    --s->left;
    *more = true;
    return LITRYN_OK;
}

litryn_result litryn_pagination_extent(const litryn_line_geometry *geometry,
                                       litryn_layout_unit *extent, litryn_layout_unit *space)
{
    litryn_pagination_stack s;
    litryn_pagination_stacked_line l = {0};
    litryn_layout_unit lines = 0;
    TRY(litryn_pagination_stack_open(geometry, &s));
    for (bool more = true; more;)
    {
        TRY(litryn_pagination_stack_next(&s, &l, &more));
        lines += more ? l.block_end - l.block_start : 0; /* No more than the extent. */
    }
    *extent = s.end;
    if (space)
    {
        *space = s.end - lines;
    }
    return LITRYN_OK;
}

typedef struct scanner
{
    litryn_pagination_stack stack;
    litryn_layout_unit extent;
    litryn_pagination_result *result;
    litryn_pagination_work work;
    size_t next;
    bool more; /* `current` is line `next`. */
    litryn_pagination_stacked_line current;
} scanner;

static litryn_result load(scanner *s)
{
    TRY(litryn_pagination_stack_next(&s->stack, &s->current, &s->more));
    s->work.lines_examined += s->more;
    return LITRYN_OK;
}

static litryn_result emit_line(scanner *s, litryn_layout_unit start)
{
    litryn_pagination_line l = {.input_line = s->next,
                                .page = s->result->pages.length,
                                .paragraph = s->current.paragraph,
                                .block_start = s->current.block_start - start,
                                .baseline = s->current.baseline - start,
                                .block_end = s->current.block_end - start};
    s->result->lines[s->next] = l;
    ++s->next;
    ++s->work.lines;
    return load(s);
}

static litryn_result paginate(scanner *s)
{
    litryn_layout_unit start = 0;
    TRY(load(s));
    while (start < s->extent)
    {
        /* Output counts/bytes cannot wrap, even for enormous whitespace flow. */
        if (s->result->pages.length >= SIZE_MAX / sizeof(litryn_pagination_page))
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_layout_unit remaining = s->extent - start;
        litryn_layout_unit amount =
            remaining < s->result->page_block_extent ? remaining : s->result->page_block_extent;
        litryn_layout_unit nominal = start + amount; /* <= validated root extent. */
        litryn_pagination_page p = {
            .first_line = s->next, .flow_start = start, .flow_end = nominal};
        ++s->work.nominal_boundaries;
        while (s->more && s->current.block_end <= nominal)
        {
            s->work.exact_line_end_boundaries += s->current.block_end == nominal;
            TRY(emit_line(s, start));
        }
        if (s->more)
        {
            s->work.exact_line_start_boundaries += s->current.block_start == nominal;
            if (s->current.block_start < nominal)
            {
                /* The current line ends after nominal. All earlier lines have
                 * been emitted; validation proves it cannot start before start. */
                if (s->current.block_start > start)
                {
                    p.flow_end = s->current.block_start;
                    ++s->work.snapped_boundaries;
                }
                else
                {
                    p.flow_end = s->current.block_end;
                    p.overfull = true;
                    TRY(emit_line(s, start));
                }
            }
        }
        p.line_count = s->next - p.first_line;
        p.block_extent = p.flow_end - start;
        p.blank = p.line_count == 0;
        TRY(litryn_vector_append(&s->result->pages, &p, 1));
        ++s->work.pages;
        s->work.blank_pages += p.blank;
        s->work.overfull_pages += p.overfull;
        if (p.line_count > s->work.max_lines_per_page)
        {
            s->work.max_lines_per_page = p.line_count;
        }
        start = p.flow_end;
    }
    return LITRYN_OK;
}

litryn_result litryn_pagination_build(litryn_allocator allocator,
                                      const litryn_pagination_request *q,
                                      litryn_pagination_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !q || !q->geometry || q->page_block_extent <= 0 ||
        !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    scanner s = {0};
    litryn_layout_unit whitespace;
    TRY(litryn_pagination_extent(q->geometry, &s.extent, &whitespace));
    TRY(litryn_pagination_stack_open(q->geometry, &s.stack));
    const size_t line_count = s.stack.read.composed.line_count;
    /* Each page contains at most nominal capacity of whitespace; overfull pages
     * contain only one atomic line. Reject an impossible minimum output size
     * without iterating through a gigantic spacing interval. */
    uint64_t minimum_pages =
        (uint64_t)(whitespace / q->page_block_extent) + (whitespace % q->page_block_extent != 0);
    if (minimum_pages > SIZE_MAX / sizeof(litryn_pagination_page))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (line_count > SIZE_MAX / sizeof(litryn_pagination_line))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_pagination_result *r;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_pagination_result), (void **)&r));
    *r = (litryn_pagination_result){
        .allocator = allocator, .geometry = q->geometry, .page_block_extent = q->page_block_extent};
    litryn_result status = litryn_vector_init(&r->pages, allocator, sizeof(litryn_pagination_page),
                                              _Alignof(litryn_pagination_page));
    r->line_count = line_count;
    if (status == LITRYN_OK && line_count)
    {
        status = litryn_allocate(allocator, line_count * sizeof(*r->lines),
                                 _Alignof(litryn_pagination_line), (void **)&r->lines);
    }
    s.result = r;
    if (status == LITRYN_OK)
    {
        status = paginate(&s);
    }
    if (status != LITRYN_OK)
    {
        litryn_pagination_destroy(r);
    }
    else
    {
        *out = (litryn_pagination_report){.result = r, .work = s.work};
    }
    return status;
}

void litryn_pagination_destroy(litryn_pagination_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_deallocate(r->allocator, r->lines, r->line_count * sizeof(*r->lines),
                      _Alignof(litryn_pagination_line));
    litryn_vector_destroy(&r->pages);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_pagination_result));
}

litryn_result litryn_pagination_get(const litryn_pagination_result *r, litryn_pagination_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_pagination_view){.geometry = r->geometry,
                                    .page_block_extent = r->page_block_extent,
                                    .pages = r->pages.data,
                                    .page_count = r->pages.length,
                                    .lines = r->lines,
                                    .line_count = r->line_count};
    return LITRYN_OK;
}
