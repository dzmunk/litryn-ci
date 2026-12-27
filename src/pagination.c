/* A block layout's lines in pages of one height. */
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
    const litryn_block_layout_result *layout;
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

/* The paragraphs one after another, each line within its paragraph's content after the one before
 * it, and the whitespace between and around them: the stack's extent less the lines' extents. */
static litryn_result validate(litryn_block_layout_reader *v, litryn_layout_unit *extent,
                              litryn_layout_unit *whitespace)
{
    litryn_layout_unit cursor = 0;
    litryn_layout_unit lines = 0;
    size_t next = 0;
    for (size_t pi = 0; pi < v->paragraph_count; ++pi)
    {
        const litryn_block_layout_paragraph p = litryn_block_layout_paragraph_at(v, pi);
        if (p.first_line != next || p.line_count > v->line_count - next || p.before < 0 ||
            p.after < 0 || p.content_start != p.before || p.content_end < p.content_start ||
            (!p.line_count && p.content_start != p.content_end))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_layout_unit end;
        TRY(add(p.content_end, p.after, &end));
        if (end != p.outer_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_layout_unit previous_end = p.content_start;
        for (size_t i = 0; i < p.line_count; ++i)
        {
            const litryn_block_layout_line l = litryn_block_layout_line_at(v, next + i);
            if (l.paragraph != pi || l.input_line != next + i || l.block_start < previous_end ||
                l.block_end <= l.block_start || l.block_end > p.content_end ||
                l.baseline < l.block_start || l.baseline > l.block_end ||
                (!i && l.block_start != p.content_start))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(add(lines, l.block_end - l.block_start, &lines));
            previous_end = l.block_end;
        }
        if (p.line_count && previous_end != p.content_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(add(cursor, p.outer_end, &cursor));
        next += p.line_count;
    }
    if (next != v->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *extent = cursor;
    *whitespace = cursor - lines;
    return LITRYN_OK;
}

typedef struct scanner
{
    litryn_block_layout_reader *input;
    litryn_block_layout_stack stack;
    litryn_layout_unit extent;
    litryn_pagination_result *result;
    litryn_pagination_work work;
    size_t next;
    litryn_block_layout_line current;
} scanner;

static litryn_result load(scanner *s)
{
    if (s->next < s->input->line_count)
    {
        TRY(litryn_block_layout_stacked_line(s->input, &s->stack, s->next, &s->current));
        ++s->work.lines_examined;
    }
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
        while (s->next < s->input->line_count && s->current.block_end <= nominal)
        {
            s->work.exact_line_end_boundaries += s->current.block_end == nominal;
            TRY(emit_line(s, start));
        }
        if (s->next < s->input->line_count)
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
    if (!litryn_allocator_is_valid(allocator) || !q || !q->layout || q->page_block_extent <= 0 ||
        !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_block_layout_reader v;
    TRY(litryn_block_layout_read(q->layout, &v));
    litryn_layout_unit extent;
    litryn_layout_unit whitespace;
    TRY(validate(&v, &extent, &whitespace));
    /* Each page contains at most nominal capacity of whitespace; overfull pages
     * contain only one atomic line. Reject an impossible minimum output size
     * without iterating through a gigantic spacing interval. */
    uint64_t minimum_pages =
        (uint64_t)(whitespace / q->page_block_extent) + (whitespace % q->page_block_extent != 0);
    if (minimum_pages > SIZE_MAX / sizeof(litryn_pagination_page))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (v.line_count > SIZE_MAX / sizeof(litryn_pagination_line))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_pagination_result *r;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_pagination_result), (void **)&r));
    *r = (litryn_pagination_result){
        .allocator = allocator, .layout = q->layout, .page_block_extent = q->page_block_extent};
    litryn_result status = litryn_vector_init(&r->pages, allocator, sizeof(litryn_pagination_page),
                                              _Alignof(litryn_pagination_page));
    r->line_count = v.line_count;
    if (status == LITRYN_OK && v.line_count)
    {
        status = litryn_allocate(allocator, v.line_count * sizeof(*r->lines),
                                 _Alignof(litryn_pagination_line), (void **)&r->lines);
    }
    scanner s = {.input = &v, .result = r, .extent = extent};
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
    *out = (litryn_pagination_view){.layout = r->layout,
                                    .page_block_extent = r->page_block_extent,
                                    .pages = r->pages.data,
                                    .page_count = r->pages.length,
                                    .lines = r->lines,
                                    .line_count = r->line_count};
    return LITRYN_OK;
}
