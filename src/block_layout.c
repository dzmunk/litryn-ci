#include "block_layout.h"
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

struct litryn_block_layout_result
{
    litryn_allocator allocator;
    const litryn_line_geometry_result *geometry;
    litryn_layout_unit block_extent;
    litryn_vector paragraphs, lines;
};

static litryn_result add(litryn_layout_unit a, litryn_layout_unit b, litryn_layout_unit *out)
{
    if (a > INT64_MAX - b)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

/* Validate the complete partition before invoking caller policy. Placement below
 * is a second linear pass, with no scan of preceding Paragraphs or glyph data. */
static litryn_result validate(const litryn_line_geometry_view *v)
{
    if (v->paragraph_count && !v->segments)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t next = 0;
    for (size_t pi = 0; pi < v->paragraph_count; ++pi)
    {
        const litryn_line_geometry_segment *g = &v->segments[pi];
        const litryn_line_geometry_paragraph pv = litryn_line_geometry_paragraph_at(v, pi);
        const litryn_line_geometry_paragraph *p = &pv;
        if (p->first_line != next || p->line_count > v->line_count - next || p->block_extent < 0 ||
            g->first_line != next || g->line_count != p->line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_layout_unit end = 0;
        for (size_t i = 0; i < p->line_count; ++i)
        {
            const litryn_line_geometry_line *l = &g->lines[i];
            if (l->paragraph + g->paragraph_delta != pi || l->block_start != end ||
                l->baseline < l->block_start || l->block_end < l->baseline)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            end = l->block_end;
        }
        if (end != p->block_extent)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        next += p->line_count;
    }
    return next == v->line_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result place(const litryn_block_layout_request *q, const litryn_line_geometry_view *v,
                           litryn_block_layout_result *r, litryn_block_layout_report *report)
{
    for (size_t pi = 0; pi < v->paragraph_count; ++pi)
    {
        const litryn_line_geometry_segment *g = &v->segments[pi];
        const litryn_line_geometry_paragraph pv = litryn_line_geometry_paragraph_at(v, pi);
        const litryn_line_geometry_paragraph *p = &pv;
        litryn_block_layout_spacing s = {0};
        if (q->spacing)
        {
            litryn_block_layout_spacing_request request = {.geometry = q->geometry,
                                                           .paragraph = pi,
                                                           .input_paragraph = p->input_paragraph,
                                                           .line_count = p->line_count,
                                                           .content_extent = p->block_extent};
            ++report->work.spacing_policy_calls;
            TRY(q->spacing(q->spacing_user, &request, &s));
        }
        if (s.before < 0 || s.after < 0)
        {
            report->outcome = LITRYN_BLOCK_LAYOUT_INVALID_SPACING;
            report->paragraph = pi;
            return LITRYN_OK;
        }
        litryn_block_layout_paragraph out = {.input_paragraph = p->input_paragraph,
                                             .first_line = p->first_line,
                                             .line_count = p->line_count,
                                             .before = s.before,
                                             .after = s.after,
                                             .outer_start = r->block_extent};
        TRY(add(out.outer_start, s.before, &out.content_start));
        TRY(add(out.content_start, p->block_extent, &out.content_end));
        TRY(add(out.content_end, s.after, &out.outer_end));
        for (size_t i = 0; i < p->line_count; ++i)
        {
            size_t li = p->first_line + i;
            const litryn_line_geometry_line *l = &g->lines[i]; /* Offsets need no numbers. */
            litryn_block_layout_line line = {.input_line = li, .paragraph = pi};
            TRY(add(out.content_start, l->block_start, &line.block_start));
            TRY(add(out.content_start, l->baseline, &line.baseline));
            TRY(add(out.content_start, l->block_end, &line.block_end));
            TRY(litryn_vector_append(&r->lines, &line, 1));
            ++report->work.lines;
        }
        TRY(litryn_vector_append(&r->paragraphs, &out, 1));
        r->block_extent = out.outer_end;
        ++report->work.paragraphs;
        report->work.zero_spacing_paragraphs += !s.before && !s.after;
        report->work.nonzero_before += s.before != 0;
        report->work.nonzero_after += s.after != 0;
        report->work.empty_paragraphs += p->line_count == 0;
        if (p->line_count > report->work.max_lines_per_paragraph)
        {
            report->work.max_lines_per_paragraph = p->line_count;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_block_layout_build(litryn_allocator allocator,
                                        const litryn_block_layout_request *q,
                                        litryn_block_layout_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !q || !q->geometry || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_view v;
    TRY(litryn_line_geometry_get(q->geometry, &v));
    TRY(validate(&v));
    litryn_block_layout_result *r;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_block_layout_result), (void **)&r));
    *r = (litryn_block_layout_result){.allocator = allocator, .geometry = q->geometry};
    litryn_block_layout_report report = {.paragraph = SIZE_MAX};
    litryn_result status =
        litryn_vector_init(&r->paragraphs, allocator, sizeof(litryn_block_layout_paragraph),
                           _Alignof(litryn_block_layout_paragraph));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->lines, allocator, sizeof(litryn_block_layout_line),
                                    _Alignof(litryn_block_layout_line));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&r->paragraphs, v.paragraph_count);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&r->lines, v.line_count);
    }
    if (status == LITRYN_OK)
    {
        status = place(q, &v, r, &report);
    }
    if (status != LITRYN_OK || report.outcome != LITRYN_BLOCK_LAYOUT_READY)
    {
        litryn_block_layout_destroy(r);
    }
    else
    {
        report.result = r;
    }
    if (status == LITRYN_OK)
    {
        *out = report;
    }
    return status;
}

void litryn_block_layout_destroy(litryn_block_layout_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_vector_destroy(&r->lines);
    litryn_vector_destroy(&r->paragraphs);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_block_layout_result));
}

litryn_result litryn_block_layout_get(const litryn_block_layout_result *r,
                                      litryn_block_layout_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_block_layout_view){.geometry = r->geometry,
                                      .block_extent = r->block_extent,
                                      .paragraphs = r->paragraphs.data,
                                      .paragraph_count = r->paragraphs.length,
                                      .lines = r->lines.data,
                                      .line_count = r->lines.length};
    return LITRYN_OK;
}
