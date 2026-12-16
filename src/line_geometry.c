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
    litryn_vector struts; /* Each paragraph's, as the callback gave it. */
    litryn_u64 origin;    /* Its composition's (litryn_line_compose_patch), zero for none. */
};

typedef struct builder
{
    const litryn_line_geometry_request *request;
    litryn_line_geometry_result *result;
    litryn_line_geometry_report report;
    litryn_margin_protrusion_view protrusion;
    litryn_line_compose_view composed;
    litryn_typesetting_view typesetting;
    /* The last metrics asked and their run: a run of the same identity (same_identity) asks the
     * same request of a deterministic callback, so it takes them. */
    const litryn_line_compose_run *asked;
    litryn_line_geometry_font_metrics answer;
    /* With a previous result its composition's patch kept: lines [0, front) are that result's in
     * place, their protrusion carried. */
    litryn_line_geometry_view was;
    const litryn_line_geometry_strut *was_struts;
    size_t front;
    const litryn_line_compose_result *composition;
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
        litryn_line_geometry_font_metrics m = b->answer;
        if (b->asked && same_identity(r, b->asked))
        {
            ++b->report.work.metrics_reused;
        }
        else
        {
            litryn_line_geometry_font_metrics_request q = {.linebreak = b->composed.linebreak,
                                                           .key = r->key,
                                                           .face = r->face,
                                                           .script = r->script,
                                                           .shaping_direction =
                                                               r->shaping_direction,
                                                           .units_per_em = r->units_per_em};
            m = (litryn_line_geometry_font_metrics){0};
            ++b->report.work.metric_calls;
            TRY(b->request->font_metrics(b->request->font_metrics_user, &q, &m));
            b->asked = r;
            b->answer = m;
        }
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

static bool same_strut(const litryn_line_geometry_strut *a, const litryn_line_geometry_strut *b)
{
    return a->above_baseline == b->above_baseline && a->below_baseline == b->below_baseline &&
           a->ascent == b->ascent && a->descent == b->descent;
}

/* Paragraph pi's records from the previous result, when its lines lie in the kept front, it was
 * that result's paragraph pi with the same lines and its strut is the same. */
static litryn_result carry(builder *b, size_t pi, const litryn_lineflow_paragraph *p,
                           const litryn_line_geometry_strut *strut, bool *carried)
{
    *carried = false;
    if (pi >= b->was.paragraph_count || p->first_line + p->line_count > b->front || !p->line_count)
    {
        return LITRYN_OK;
    }
    const litryn_line_geometry_paragraph *old = &b->was.paragraphs[pi];
    if (old->input_paragraph != p->input_paragraph || old->first_line != p->first_line ||
        old->line_count != p->line_count || !same_strut(&b->was_struts[pi], strut))
    {
        return LITRYN_OK;
    }
    const litryn_line_geometry_line *first = &b->was.lines[p->first_line];
    const litryn_line_geometry_line *last = &b->was.lines[p->first_line + p->line_count - 1];
    const size_t fragments = last->first_fragment + last->fragment_count - first->first_fragment;
    litryn_line_geometry_result *r = b->result;
    if (first->first_fragment != r->fragments.length ||
        last->first_fragment + last->fragment_count > b->was.fragment_count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(&r->lines, first, p->line_count));
    TRY(litryn_vector_append(&r->fragments, b->was.fragments + first->first_fragment, fragments));
    TRY(litryn_vector_append(&r->paragraphs, old, 1));
    TRY(litryn_vector_append(&r->struts, strut, 1));
    b->report.work.carried_lines += p->line_count;
    b->report.work.carried_fragments += fragments;
    *carried = true;
    return LITRYN_OK;
}

/* The lines the previous result keeps for this one: the patch's front kept in place, as far as
 * the protrusion carried its lines from the result the previous was built on (unmoved). */
static litryn_result kept_front(builder *b)
{
    const litryn_line_geometry_result *previous = b->request->previous;
    litryn_line_compose_patch patch;
    TRY(litryn_line_compose_patch_get(b->composition, &patch));
    if (!previous || !patch.from || previous->origin != patch.from_origin || !patch.front_logical)
    {
        return LITRYN_OK;
    }
    size_t front = patch.front_lines;
    for (size_t i = 0; i < b->protrusion.piece_count; ++i)
    {
        const litryn_margin_protrusion_piece *q = &b->protrusion.pieces[i];
        const size_t start = q->start[LITRYN_MARGIN_PROTRUSION_LINES];
        if (start >= front)
        {
            break;
        }
        if (q->holder == b->protrusion.result || q->move[LITRYN_MARGIN_PROTRUSION_LINES])
        {
            const size_t end =
                i + 1 < b->protrusion.piece_count
                    ? b->protrusion.pieces[i + 1].start[LITRYN_MARGIN_PROTRUSION_LINES]
                    : b->protrusion.line_count;
            if (end > start)
            {
                front = start;
                break;
            }
        }
    }
    TRY(litryn_line_geometry_get(previous, &b->was));
    b->was_struts = previous->struts.data;
    b->front = front <= b->was.line_count ? front : b->was.line_count;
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
        bool carried = false;
        TRY(carry(b, pi, p, &s, &carried));
        if (carried)
        {
            continue;
        }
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
        TRY(litryn_vector_push(&b->result->struts, &s, sizeof(s)));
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
    b.composition = j.composition;
    TRY(litryn_linebreak_get(b.composed.linebreak, &lb));
    TRY(litryn_typesetting_get(lb.typesetting, &b.typesetting));
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_line_geometry_result),
                        (void **)&b.result));
    *b.result =
        (litryn_line_geometry_result){.allocator = allocator, .protrusion = request->protrusion};
    litryn_line_compose_patch patch;
    litryn_result status = litryn_line_compose_patch_get(j.composition, &patch);
    b.result->origin = patch.origin;
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->paragraphs, allocator,
                                    sizeof(litryn_line_geometry_paragraph),
                                    _Alignof(litryn_line_geometry_paragraph));
    }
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
        status =
            litryn_vector_init(&b.result->struts, allocator, sizeof(litryn_line_geometry_strut),
                               _Alignof(litryn_line_geometry_strut));
    }
    /* Every line and paragraph, and at most a fragment a run: no vector grows. */
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&b.result->paragraphs, b.composed.paragraph_count);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&b.result->struts, b.composed.paragraph_count);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&b.result->lines, b.composed.line_count);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&b.result->fragments, b.composed.run_count);
    }
    if (status == LITRYN_OK)
    {
        status = kept_front(&b);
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
    litryn_vector_destroy(&r->struts);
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

static bool same_fragment(const litryn_line_geometry_fragment *a,
                          const litryn_line_geometry_fragment *b)
{
    return a->line == b->line && a->measurement_fragment == b->measurement_fragment &&
           a->design_ascent == b->design_ascent && a->design_descent == b->design_descent &&
           a->ascent == b->ascent && a->descent == b->descent && a->object == b->object;
}

static bool same_line(const litryn_line_geometry_line *a, const litryn_line_geometry_line *b)
{
    return a->input_line == b->input_line && a->paragraph == b->paragraph &&
           a->logical_inline_advance == b->logical_inline_advance &&
           a->optical_inline_advance == b->optical_inline_advance &&
           a->left_protrusion == b->left_protrusion && a->right_protrusion == b->right_protrusion &&
           a->strut_above == b->strut_above && a->strut_below == b->strut_below &&
           a->content_ascent == b->content_ascent && a->content_descent == b->content_descent &&
           a->above_baseline == b->above_baseline && a->below_baseline == b->below_baseline &&
           a->block_start == b->block_start && a->baseline == b->baseline &&
           a->block_end == b->block_end && a->first_fragment == b->first_fragment &&
           a->fragment_count == b->fragment_count;
}

bool litryn_line_geometry_equal(const litryn_line_geometry_result *a,
                                const litryn_line_geometry_result *b)
{
    if (!a || !b || a->paragraphs.length != b->paragraphs.length ||
        a->lines.length != b->lines.length || a->fragments.length != b->fragments.length ||
        a->struts.length != b->struts.length)
    {
        return false;
    }
    const litryn_line_geometry_paragraph *pa = a->paragraphs.data;
    const litryn_line_geometry_paragraph *pb = b->paragraphs.data;
    const litryn_line_geometry_strut *sa = a->struts.data;
    const litryn_line_geometry_strut *sb = b->struts.data;
    for (size_t i = 0; i < a->paragraphs.length; ++i)
    {
        if (pa[i].input_paragraph != pb[i].input_paragraph ||
            pa[i].first_line != pb[i].first_line || pa[i].line_count != pb[i].line_count ||
            pa[i].block_extent != pb[i].block_extent || !same_strut(&sa[i], &sb[i]))
        {
            return false;
        }
    }
    const litryn_line_geometry_line *la = a->lines.data;
    const litryn_line_geometry_line *lb = b->lines.data;
    for (size_t i = 0; i < a->lines.length; ++i)
    {
        if (!same_line(&la[i], &lb[i]))
        {
            return false;
        }
    }
    const litryn_line_geometry_fragment *fa = a->fragments.data;
    const litryn_line_geometry_fragment *fb = b->fragments.data;
    for (size_t i = 0; i < a->fragments.length; ++i)
    {
        if (!same_fragment(&fa[i], &fb[i]))
        {
            return false;
        }
    }
    return true;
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
