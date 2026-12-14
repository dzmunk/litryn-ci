#include "line_geometry.h"
#include <litryn/vector.h>
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

struct litryn_line_geometry_result
{
    litryn_allocator allocator;
    const litryn_margin_protrusion_result *protrusion;
    litryn_vector paragraphs, lines, fragments;
};

typedef struct builder
{
    const litryn_line_geometry_request *request;
    litryn_line_geometry_result *result;
    litryn_line_geometry_report report;
    litryn_margin_protrusion_view protrusion;
    litryn_line_compose_view composed;
    litryn_typesetting_view typesetting;
} builder;

static litryn_result add(litryn_layout_unit a, litryn_layout_unit b, litryn_layout_unit *out)
{
    if (a < 0 || b < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (a > INT64_MAX - b)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

static bool same_identity(const litryn_line_compose_run *a, const litryn_line_compose_run *b)
{
    return a->key.family.offset == b->key.family.offset &&
           a->key.family.length == b->key.family.length &&
           a->key.language.offset == b->key.language.offset &&
           a->key.language.length == b->key.language.length && a->key.weight == b->key.weight &&
           a->key.width == b->key.width && litryn_typesetting_same_features(&a->key, &b->key) &&
           litryn_typesetting_same_tracking(&a->key, &b->key) &&
           litryn_typesetting_same_position(&a->key, &b->key) &&
           litryn_typesetting_same_transform(&a->key, &b->key) && a->key.style == b->key.style &&
           a->key.size.absolute.numerator == b->key.size.absolute.numerator &&
           a->key.size.absolute.denominator == b->key.size.absolute.denominator &&
           a->key.size.absolute.negative == b->key.size.absolute.negative &&
           a->key.size.em.numerator == b->key.size.em.numerator &&
           a->key.size.em.denominator == b->key.size.em.denominator &&
           a->key.size.em.negative == b->key.size.em.negative && a->face.value == b->face.value &&
           memcmp(a->script.tag, b->script.tag, 4) == 0 &&
           a->shaping_direction == b->shaping_direction && a->units_per_em == b->units_per_em &&
           a->capabilities == b->capabilities;
}

static litryn_result line(builder *b, size_t pi, size_t li, litryn_line_geometry_strut strut,
                          litryn_layout_unit *cursor, litryn_line_geometry_line *measured)
{
    const litryn_line_compose_line *in = &b->composed.lines[li];
    const litryn_margin_protrusion_line hv =
        b->result ? litryn_margin_protrusion_line_at(&b->protrusion, li)
                  : (litryn_margin_protrusion_line){0};
    const litryn_margin_protrusion_line *horizontal = b->result ? &hv : NULL;
    if (in->first_run > b->composed.run_count ||
        in->run_count > b->composed.run_count - in->first_run ||
        (in->run_count && !b->composed.runs && !b->composed.piece_count) ||
        (horizontal && horizontal->input_line != li))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_line l = {
        .input_line = li,
        .paragraph = pi,
        .logical_inline_advance = horizontal ? horizontal->logical_final_advance : 0,
        .optical_inline_advance = horizontal ? horizontal->optical_advance : 0,
        .left_protrusion = horizontal ? horizontal->left_protrusion : 0,
        .right_protrusion = horizontal ? horizontal->right_protrusion : 0,
        .strut_above = strut.above_baseline,
        .strut_below = strut.below_baseline,
        .content_ascent = strut.ascent,
        .content_descent = strut.descent,
        .block_start = *cursor,
        .first_fragment = b->result ? b->result->fragments.length : 0};
    size_t previous = 0;
    bool have_previous = false;
    /* Composition emits contiguous, increasing fragment groups in logical run order.
     * Final L1 subdivisions stay within their group; no visual-order traversal. */
    for (size_t ri = in->first_run; ri < in->first_run + in->run_count;)
    {
        const litryn_line_compose_run_ref rr = litryn_line_compose_run_at(&b->composed, ri);
        const litryn_line_compose_run *r = rr.record;
        if (have_previous && rr.measurement_fragment <= previous)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous = rr.measurement_fragment;
        have_previous = true;
        size_t end = ri + 1;
        while (end < in->first_run + in->run_count &&
               litryn_line_compose_run_at(&b->composed, end).measurement_fragment ==
                   rr.measurement_fragment)
        {
            if (!same_identity(r, litryn_line_compose_run_at(&b->composed, end).record))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ++end;
        }
        b->report.work.final_runs_examined += end - ri;
        if (r->drop_cap)
        {
            /* A drop cap sets no line's extent: it hangs from its first line down its lines. */
            ri = end;
            continue;
        }
        if (r->object)
        {
            /* An inline object (LANGUAGE §5) stands on the baseline: its height is its extent
             * above it (maths' depth its extent below), and its line grows to hold it. No font
             * sets it. */
            const litryn_line_geometry_fragment f = {.line = li,
                                                     .measurement_fragment =
                                                         rr.measurement_fragment,
                                                     .key = r->key,
                                                     .face = r->face,
                                                     .script = r->script,
                                                     .shaping_direction = r->shaping_direction,
                                                     .units_per_em = r->units_per_em,
                                                     .ascent = r->object_ascent,
                                                     .descent = r->object_descent,
                                                     .object = true};
            if (f.ascent < 0 || f.descent < 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            l.content_ascent = f.ascent > l.content_ascent ? f.ascent : l.content_ascent;
            /* Maths stands below it by its depth, too (LANGUAGE §12). */
            l.content_descent = f.descent > l.content_descent ? f.descent : l.content_descent;
            if (b->result)
            {
                TRY(litryn_vector_push(&b->result->fragments, &f, sizeof(f)));
            }
            ++l.fragment_count;
            ++b->report.work.measurement_fragments;
            ri = end;
            continue;
        }
        litryn_line_geometry_font_metrics_request q = {.linebreak = b->composed.linebreak,
                                                       .key = r->key,
                                                       .face = r->face,
                                                       .script = r->script,
                                                       .shaping_direction = r->shaping_direction,
                                                       .units_per_em = r->units_per_em};
        litryn_line_geometry_font_metrics m = {0};
        ++b->report.work.metric_calls;
        TRY(b->request->font_metrics(b->request->font_metrics_user, &q, &m));
        if (m.ascent < 0 || m.descent < 0)
        {
            b->report.outcome = LITRYN_LINE_GEOMETRY_INVALID_METRICS;
            b->report.paragraph = pi;
            b->report.line = li;
            b->report.measurement_fragment = rr.measurement_fragment;
            return LITRYN_OK;
        }
        litryn_line_geometry_fragment f = {.line = li,
                                           .measurement_fragment = rr.measurement_fragment,
                                           .key = r->key,
                                           .face = r->face,
                                           .script = r->script,
                                           .shaping_direction = r->shaping_direction,
                                           .units_per_em = r->units_per_em,
                                           .design_ascent = m.ascent,
                                           .design_descent = m.descent};
        litryn_layout_unit size;
        TRY(litryn_layout_from_length(r->key.size, &size));
        TRY(litryn_layout_scale_design(m.ascent, size, r->units_per_em, &f.ascent));
        TRY(litryn_layout_scale_design(m.descent, size, r->units_per_em, &f.descent));
        /* A face standing in for its text's first family sets no line's height: line spacing is
         * its paragraph's (LANGUAGE "Selection"). */
        const bool stands_in = (r->face.value & LITRYN_TYPESETTING_FACE_STANDS_IN) != 0;
        if (!stands_in && f.ascent > l.content_ascent)
        {
            l.content_ascent = f.ascent;
        }
        if (!stands_in && f.descent > l.content_descent)
        {
            l.content_descent = f.descent;
        }
        if (b->result)
        {
            TRY(litryn_vector_push(&b->result->fragments, &f, sizeof(f)));
        }
        ++l.fragment_count;
        ++b->report.work.measurement_fragments;
        ri = end;
    }
    l.above_baseline = l.content_ascent > l.strut_above ? l.content_ascent : l.strut_above;
    l.below_baseline = l.content_descent > l.strut_below ? l.content_descent : l.strut_below;
    TRY(add(l.block_start, l.above_baseline, &l.baseline));
    TRY(add(l.baseline, l.below_baseline, &l.block_end));
    *cursor = l.block_end;
    if (b->result)
    {
        TRY(litryn_vector_push(&b->result->lines, &l, sizeof(l)));
    }
    ++b->report.work.lines;
    b->report.work.empty_lines += in->run_count == 0;
    b->report.work.display_only_lines += in->logical_length == 0 && in->display_length != 0;
    b->report.work.content_ascent_dominant += l.content_ascent > l.strut_above;
    b->report.work.content_descent_dominant += l.content_descent > l.strut_below;
    b->report.work.strut_dominant_lines +=
        l.content_ascent <= l.strut_above && l.content_descent <= l.strut_below;
    if (l.fragment_count > b->report.work.peak_fragments_per_line)
    {
        b->report.work.peak_fragments_per_line = l.fragment_count;
    }
    if (measured)
    {
        *measured = l;
    }
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    if (b->composed.line_count != b->protrusion.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t pi = 0; pi < b->composed.paragraph_count; ++pi)
    {
        const litryn_lineflow_paragraph *p = &b->composed.paragraphs[pi];
        if (p->input_paragraph >= b->typesetting.paragraph_count ||
            p->first_line != b->result->lines.length || p->first_line > b->composed.line_count ||
            p->line_count > b->composed.line_count - p->first_line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_typesetting_paragraph *tp = &b->typesetting.paragraphs[p->input_paragraph];
        litryn_line_geometry_strut_request q = {.linebreak = b->composed.linebreak,
                                                .paragraph = p->input_paragraph,
                                                .logical_start = tp->logical_start,
                                                .logical_length = tp->logical_length,
                                                .base_level = tp->base_level};
        litryn_line_geometry_strut s = {0};
        ++b->report.work.strut_calls;
        TRY(b->request->strut(b->request->strut_user, &q, &s));
        if (s.above_baseline < 0 || s.below_baseline < 0 ||
            (!s.above_baseline && !s.below_baseline))
        {
            b->report.outcome = LITRYN_LINE_GEOMETRY_INVALID_STRUT;
            b->report.paragraph = pi;
            return LITRYN_OK;
        }
        litryn_layout_unit height;
        TRY(add(s.above_baseline, s.below_baseline, &height));
        litryn_line_geometry_paragraph out = {.input_paragraph = p->input_paragraph,
                                              .first_line = p->first_line,
                                              .line_count = p->line_count};
        for (size_t i = 0; i < p->line_count; ++i)
        {
            TRY(line(b, pi, p->first_line + i, s, &out.block_extent, NULL));
            if (b->report.outcome != LITRYN_LINE_GEOMETRY_READY)
            {
                return LITRYN_OK;
            }
        }
        TRY(litryn_vector_push(&b->result->paragraphs, &out, sizeof(out)));
        ++b->report.work.paragraphs;
    }
    return b->result->lines.length == b->composed.line_count ? LITRYN_OK
                                                             : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_line_geometry_build(litryn_allocator allocator,
                                         const litryn_line_geometry_request *request,
                                         litryn_line_geometry_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->protrusion ||
        !request->font_metrics || !request->strut || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {
        .request = request,
        .report = {.paragraph = SIZE_MAX, .line = SIZE_MAX, .measurement_fragment = SIZE_MAX}};
    litryn_tracking_view t;
    litryn_font_expansion_view e;
    litryn_justification_view j;
    litryn_linebreak_view lb;
    TRY(litryn_margin_protrusion_get(request->protrusion, &b.protrusion));
    TRY(litryn_tracking_get(b.protrusion.tracking, &t));
    TRY(litryn_font_expansion_get(t.expansion, &e));
    TRY(litryn_justification_get(e.justification, &j));
    TRY(litryn_line_compose_get(j.composition, &b.composed));
    TRY(litryn_linebreak_get(b.composed.linebreak, &lb));
    TRY(litryn_typesetting_get(lb.typesetting, &b.typesetting));
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_line_geometry_result),
                        (void **)&b.result));
    *b.result =
        (litryn_line_geometry_result){.allocator = allocator, .protrusion = request->protrusion};
    litryn_result status =
        litryn_vector_init(&b.result->paragraphs, allocator, sizeof(litryn_line_geometry_paragraph),
                           _Alignof(litryn_line_geometry_paragraph));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->lines, allocator, sizeof(litryn_line_geometry_line),
                                    _Alignof(litryn_line_geometry_line));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->fragments, allocator,
                                    sizeof(litryn_line_geometry_fragment),
                                    _Alignof(litryn_line_geometry_fragment));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (status != LITRYN_OK || b.report.outcome != LITRYN_LINE_GEOMETRY_READY)
    {
        litryn_line_geometry_destroy(b.result);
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

void litryn_line_geometry_destroy(litryn_line_geometry_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_vector_destroy(&r->fragments);
    litryn_vector_destroy(&r->lines);
    litryn_vector_destroy(&r->paragraphs);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_line_geometry_result));
}

litryn_result litryn_line_geometry_get(const litryn_line_geometry_result *r,
                                       litryn_line_geometry_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_line_geometry_view){.protrusion = r->protrusion,
                                       .paragraphs = r->paragraphs.data,
                                       .paragraph_count = r->paragraphs.length,
                                       .lines = r->lines.data,
                                       .line_count = r->lines.length,
                                       .fragments = r->fragments.data,
                                       .fragment_count = r->fragments.length};
    return LITRYN_OK;
}

litryn_result litryn_line_geometry_measure(const litryn_line_geometry_measure_request *q,
                                           litryn_line_geometry_measurement *out)
{
    if (!q || !out || !q->composition || !q->font_metrics || !q->composition->linebreak ||
        q->line >= q->composition->line_count || !q->composition->lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_measurement result = {.invalid_fragment = SIZE_MAX};
    if (q->strut.above_baseline < 0 || q->strut.below_baseline < 0 ||
        (!q->strut.above_baseline && !q->strut.below_baseline))
    {
        result.outcome = LITRYN_LINE_GEOMETRY_INVALID_STRUT;
        *out = result;
        return LITRYN_OK;
    }
    litryn_layout_unit height;
    TRY(add(q->strut.above_baseline, q->strut.below_baseline, &height));
    const litryn_line_geometry_request callbacks = {.font_metrics = q->font_metrics,
                                                    .font_metrics_user = q->font_metrics_user};
    builder b = {
        .request = &callbacks,
        .composed = *q->composition,
        .report = {.paragraph = SIZE_MAX, .line = SIZE_MAX, .measurement_fragment = SIZE_MAX}};
    litryn_layout_unit cursor = 0;
    TRY(line(&b, q->composition->lines[q->line].paragraph, q->line, q->strut, &cursor,
             &result.line));
    result.outcome = b.report.outcome;
    result.work = b.report.work;
    result.invalid_fragment = b.report.measurement_fragment;
    *out = result;
    return LITRYN_OK;
}
