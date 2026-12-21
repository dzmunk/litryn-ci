#include "lineflow_internal.h"
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

struct litryn_lineflow_result
{
    litryn_allocator allocator;
    const litryn_linebreak_result *input;
    litryn_vector paragraphs, lines, bidi_runs, visual;
};

typedef struct builder
{
    litryn_flow_engine *engine;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_lineflow_result *result;
    litryn_lineflow_report report;
} builder;

static litryn_result visual_line(builder *b, size_t index)
{
    litryn_lineflow_line *l = &((litryn_lineflow_line *)b->result->lines.data)[index];
    l->first_bidi_run = b->result->bidi_runs.length;
    l->first_visual_cluster = b->result->visual.length;
    TRY(litryn_flow_bidi(b->engine, l->paragraph, index, l->logical_start, l->logical_length,
                         &b->result->bidi_runs));
    litryn_lineflow_bidi_run *runs = b->result->bidi_runs.data;
    for (size_t i = l->first_bidi_run; i < b->result->bidi_runs.length; ++i)
    {
        litryn_lineflow_bidi_run *r = &runs[i];
        size_t end = r->logical_start + r->logical_length;
        if (!litryn_flow_cluster_boundary(b->engine, r->logical_start) ||
            !litryn_flow_cluster_boundary(b->engine, end))
        {
            b->report.outcome = LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY;
            b->report.paragraph = l->paragraph;
            b->report.line_start = l->logical_start;
            b->report.boundary =
                !litryn_flow_cluster_boundary(b->engine, r->logical_start) ? r->logical_start : end;
            return LITRYN_OK;
        }
        size_t first = litryn_flow_cluster_lower(b->engine, r->logical_start);
        size_t last = litryn_flow_cluster_lower(b->engine, end);
        r->first_visual_cluster = b->result->visual.length;
        r->visual_cluster_count = last - first;
        for (size_t j = first; j < last; ++j)
        {
            size_t c = (r->level & 1U) ? last - 1 - (j - first) : j;
            litryn_lineflow_visual_cluster v = {.typesetting_cluster = c,
                                                .typesetting_run =
                                                    litryn_typesetting_cluster_at(&b->text, c).run,
                                                .line_level = r->level};
            TRY(litryn_vector_append(&b->result->visual, &v, 1));
        }
    }
    l->bidi_run_count = b->result->bidi_runs.length - l->first_bidi_run;
    l->visual_cluster_count = b->result->visual.length - l->first_visual_cluster;
    size_t expected = litryn_flow_cluster_lower(b->engine, l->logical_start + l->logical_length) -
                      litryn_flow_cluster_lower(b->engine, l->logical_start);
    return expected == l->visual_cluster_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result build(builder *b)
{
    for (size_t p = 0; p < b->breaks.paragraph_count; ++p)
    {
        const litryn_linebreak_paragraph paragraph_value =
            litryn_linebreak_paragraph_at(&b->breaks, p);
        const litryn_linebreak_paragraph *paragraph = &paragraph_value;
        litryn_lineflow_paragraph record = {.input_paragraph = p,
                                            .first_line = b->result->lines.length};
        size_t first = paragraph->first_opportunity;
        size_t start = paragraph->logical_start;
        for (size_t last = first;
             last < paragraph->first_opportunity + paragraph->opportunity_count; ++last)
        {
            if (litryn_linebreak_paragraph_opportunity(paragraph,
                                                       last - paragraph->first_opportunity)
                    .kind != LITRYN_LINEBREAK_MANDATORY)
            {
                continue;
            }
            TRY(litryn_flow_segment(b->engine, first, last));
            while (first <= last)
            {
                litryn_flow_selection s;
                TRY(litryn_flow_select(b->engine, p, start, first, last, start, 0, NULL, &s));
                if (s.outcome != LITRYN_LINEFLOW_READY)
                {
                    b->report.outcome = s.outcome;
                    b->report.paragraph = p;
                    b->report.line_start = start;
                    b->report.boundary = s.boundary;
                    b->report.reason = s.reason;
                    return LITRYN_OK;
                }
                TRY(litryn_vector_append(&b->result->lines, &s.line, 1));
                if (s.opportunity == last)
                {
                    const litryn_linebreak_opportunity o_value =
                        litryn_linebreak_paragraph_opportunity(paragraph,
                                                               last - paragraph->first_opportunity);
                    const litryn_linebreak_opportunity *o = &o_value;
                    if (o->terminal && o->separator_length)
                    {
                        litryn_lineflow_line empty = {.paragraph = p,
                                                      .logical_start = o->logical_boundary,
                                                      .consumed_boundary = o->logical_boundary,
                                                      .end = LITRYN_LINEFLOW_PARAGRAPH_END,
                                                      .max_inline_advance =
                                                          s.line.max_inline_advance};
                        TRY(litryn_vector_append(&b->result->lines, &empty, 1));
                    }
                    start = o->logical_boundary;
                    first = last + 1;
                    break;
                }
                if (s.line.consumed_boundary <= start)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                start = s.line.consumed_boundary;
                first = s.opportunity + 1;
            }
        }
        for (size_t i = record.first_line; i < b->result->lines.length; ++i)
        {
            TRY(visual_line(b, i));
            if (b->report.outcome != LITRYN_LINEFLOW_READY)
            {
                return LITRYN_OK;
            }
        }
        record.line_count = b->result->lines.length - record.first_line;
        TRY(litryn_vector_append(&b->result->paragraphs, &record, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_lineflow_build(litryn_allocator allocator,
                                    const litryn_lineflow_request *request,
                                    litryn_lineflow_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->linebreak ||
        request->max_inline_advance <= 0 || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.report = {.linebreak = request->linebreak,
                            .paragraph = LITRYN_LINEFLOW_NONE,
                            .line_start = LITRYN_LINEFLOW_NONE,
                            .boundary = LITRYN_LINEFLOW_NONE}};
    TRY(litryn_linebreak_get(request->linebreak, &b.breaks));
    TRY(litryn_typesetting_get(b.breaks.typesetting, &b.text));
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_lineflow_result),
                        (void **)&b.result));
    *b.result = (litryn_lineflow_result){.allocator = allocator, .input = request->linebreak};
    litryn_vector *v[] = {&b.result->paragraphs, &b.result->lines, &b.result->bidi_runs,
                          &b.result->visual};
    const size_t sizes[] = {sizeof(litryn_lineflow_paragraph), sizeof(litryn_lineflow_line),
                            sizeof(litryn_lineflow_bidi_run),
                            sizeof(litryn_lineflow_visual_cluster)};
    const size_t aligns[] = {_Alignof(litryn_lineflow_paragraph), _Alignof(litryn_lineflow_line),
                             _Alignof(litryn_lineflow_bidi_run),
                             _Alignof(litryn_lineflow_visual_cluster)};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < 4 && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(v[i], allocator, sizes[i], aligns[i]);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_flow_create(allocator, request->linebreak, request->max_inline_advance,
                                    &b.engine);
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (b.engine)
    {
        b.report.work = litryn_flow_work(b.engine);
    }
    b.report.work.paragraphs = b.result->paragraphs.length;
    b.report.work.lines = b.result->lines.length;
    b.report.work.visual_clusters = b.result->visual.length;
    const litryn_lineflow_line *lines = b.result->lines.data;
    for (size_t i = 0; i < b.result->lines.length; ++i)
    {
        if (lines[i].overfull)
        {
            ++b.report.work.overfull;
        }
    }
    litryn_flow_destroy(b.engine);
    if (status != LITRYN_OK || b.report.outcome != LITRYN_LINEFLOW_READY)
    {
        litryn_lineflow_destroy(b.result);
    }
    else
    {
        b.report.result = b.result;
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

void litryn_lineflow_destroy(litryn_lineflow_result *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_vector_destroy(&result->paragraphs);
    litryn_vector_destroy(&result->lines);
    litryn_vector_destroy(&result->bidi_runs);
    litryn_vector_destroy(&result->visual);
    litryn_deallocate(result->allocator, result, sizeof(*result), _Alignof(litryn_lineflow_result));
}

litryn_result litryn_lineflow_get(const litryn_lineflow_result *result, litryn_lineflow_view *out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_lineflow_view){.linebreak = result->input,
                                  .paragraphs = result->paragraphs.data,
                                  .paragraph_count = result->paragraphs.length,
                                  .lines = result->lines.data,
                                  .line_count = result->lines.length,
                                  .bidi_runs = result->bidi_runs.data,
                                  .bidi_run_count = result->bidi_runs.length,
                                  .visual_clusters = result->visual.data,
                                  .visual_cluster_count = result->visual.length};
    return LITRYN_OK;
}
