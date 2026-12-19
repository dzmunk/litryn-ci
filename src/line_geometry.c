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

/* The records one build made, numbered as it numbered them: its paragraphs, lines, fragments and
 * each paragraph's strut, as the callback gave it. */
struct litryn_line_geometry_chunk
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector paragraphs, lines, fragments, struts;
};

struct litryn_line_geometry_result
{
    litryn_allocator allocator;
    const litryn_margin_protrusion_result *protrusion;
    /* One segment per paragraph, each with a reference on its chunk. */
    litryn_vector segments;
    size_t line_count, fragment_count;
    bool flat;         /* Every segment is this build's own, numbered as it is here. */
    litryn_u64 origin; /* Its composition's (litryn_line_compose_patch), zero for none. */
};

/* A segment being made: kept from the previous result, or this build's records from these
 * offsets in its chunk. */
typedef struct segment_part
{
    litryn_line_geometry_segment segment;
    size_t paragraph_at, line_at, fragment_at;
    bool fresh;
} segment_part;

typedef struct builder
{
    const litryn_line_geometry_request *request;
    litryn_line_geometry_result *result;
    litryn_line_geometry_chunk *chunk; /* This build's records; NULL when measuring. */
    litryn_line_geometry_report report;
    litryn_margin_protrusion_view protrusion;
    litryn_line_compose_view composed;
    litryn_typesetting_view typesetting;
    /* The last metrics asked and their run: a run of the same identity (same_identity) asks the
     * same request of a deterministic callback, so it takes them. */
    const litryn_line_compose_run *asked;
    litryn_line_geometry_font_metrics answer;
    /* With a previous result its composition's patch kept: lines [0, front) are that result's in
     * place, and those from tail_to that result's from tail_from (when tail), moved. */
    litryn_line_geometry_view was;
    size_t front, tail_from, tail_to;
    bool tail;
    const litryn_line_compose_result *composition;
    litryn_vector parts;
    size_t fragments; /* The result's fragments so far. */
} builder;

static void chunk_release(const litryn_line_geometry_chunk *c)
{
    litryn_line_geometry_chunk *m = (litryn_line_geometry_chunk *)(void *)c;
    if (m && !--m->references)
    {
        litryn_vector_destroy(&m->struts);
        litryn_vector_destroy(&m->fragments);
        litryn_vector_destroy(&m->lines);
        litryn_vector_destroy(&m->paragraphs);
        litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_line_geometry_chunk));
    }
}

static litryn_result chunk_create(litryn_allocator allocator, litryn_line_geometry_chunk **out)
{
    litryn_line_geometry_chunk *c;
    TRY(litryn_allocate(allocator, sizeof(*c), _Alignof(litryn_line_geometry_chunk), (void **)&c));
    *c = (litryn_line_geometry_chunk){.allocator = allocator, .references = 1};
    litryn_result s =
        litryn_vector_init(&c->paragraphs, allocator, sizeof(litryn_line_geometry_paragraph),
                           _Alignof(litryn_line_geometry_paragraph));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->lines, allocator, sizeof(litryn_line_geometry_line),
                               _Alignof(litryn_line_geometry_line));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->fragments, allocator, sizeof(litryn_line_geometry_fragment),
                               _Alignof(litryn_line_geometry_fragment));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->struts, allocator, sizeof(litryn_line_geometry_strut),
                               _Alignof(litryn_line_geometry_strut));
    }
    if (s != LITRYN_OK)
    {
        chunk_release(c);
        return s;
    }
    *out = c;
    return LITRYN_OK;
}

static void chunk_retain(const litryn_line_geometry_chunk *c)
{
    ++((litryn_line_geometry_chunk *)(void *)c)->references;
}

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
    const litryn_line_compose_line in_at = litryn_line_compose_line_at(&b->composed, li);
    const litryn_line_compose_line *in = &in_at;
    const litryn_margin_protrusion_line hv =
        b->chunk ? litryn_margin_protrusion_line_at(&b->protrusion, li)
                 : (litryn_margin_protrusion_line){0};
    const litryn_margin_protrusion_line *horizontal = b->chunk ? &hv : NULL;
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
        .first_fragment = b->chunk ? b->chunk->fragments.length : 0};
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
            if (b->chunk)
            {
                TRY(litryn_vector_push(&b->chunk->fragments, &f, sizeof(f)));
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
        if (b->chunk)
        {
            TRY(litryn_vector_push(&b->chunk->fragments, &f, sizeof(f)));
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
    if (b->chunk)
    {
        TRY(litryn_vector_push(&b->chunk->lines, &l, sizeof(l)));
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

/* Whether the protrusion carried lines [first, first + count) from the previous one, by
 * reference: their records are the ones the previous result's lines were built on. */
static bool protrusion_carried(const builder *b, size_t first, size_t count)
{
    const litryn_margin_protrusion_view *v = &b->protrusion;
    if (!v->piece_count || first > v->line_count || count > v->line_count - first)
    {
        return false;
    }
    for (size_t li = first; li < first + count;)
    {
        const litryn_margin_protrusion_piece *q =
            litryn_margin_protrusion_seek(v, LITRYN_MARGIN_PROTRUSION_LINES, li);
        const size_t i = (size_t)(q - v->pieces);
        const size_t end = i + 1 < v->piece_count
                               ? v->pieces[i + 1].start[LITRYN_MARGIN_PROTRUSION_LINES]
                               : v->line_count;
        if (q->holder == v->result || end <= li)
        {
            return false;
        }
        li = end;
    }
    return true;
}

/* The measurement fragment of the first fragment lines [first, end) make (SIZE_MAX none): their
 * first run that is not a drop cap's. */
static size_t first_measurement(const builder *b, size_t first, size_t end)
{
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(&b->composed);
    for (size_t li = first; li < end; ++li)
    {
        const litryn_line_compose_line l_at = litryn_line_compose_read_line(&lines, li);
        const litryn_line_compose_line *l = &l_at;
        for (size_t ri = l->first_run; ri < l->first_run + l->run_count; ++ri)
        {
            const litryn_line_compose_run_ref r = litryn_line_compose_run_at(&b->composed, ri);
            if (!r.record->drop_cap)
            {
                return r.measurement_fragment;
            }
        }
    }
    return SIZE_MAX;
}

/* Paragraph pi's segment from the previous result, when its lines lie in the patch's kept front or
 * tail, it was that result's paragraph there with the same lines, the protrusion carried them and
 * its strut is the same: held, its numbers moved as far as the paragraph moved. */
static void carry(builder *b, size_t pi, const litryn_lineflow_paragraph *p,
                  const litryn_line_geometry_strut *strut, segment_part *x, bool *carried)
{
    *carried = false;
    const size_t first = p->first_line;
    if (!b->was.segments || !p->line_count)
    {
        return;
    }
    size_t from;
    size_t old_pi;
    if (first + p->line_count <= b->front)
    {
        from = first;
        old_pi = pi;
    }
    else if (b->tail && first >= b->tail_to)
    {
        from = b->tail_from + (first - b->tail_to);
        old_pi = pi + b->was.paragraph_count - b->composed.paragraph_count; /* Modular. */
    }
    else
    {
        return;
    }
    if (old_pi >= b->was.paragraph_count)
    {
        return;
    }
    const litryn_line_geometry_segment *old = &b->was.segments[old_pi];
    const litryn_line_geometry_paragraph op = litryn_line_geometry_paragraph_at(&b->was, old_pi);
    if (op.first_line != from || op.line_count != p->line_count ||
        op.input_paragraph + (pi - old_pi) != p->input_paragraph ||
        !same_strut(old->strut, strut) || !protrusion_carried(b, first, p->line_count))
    {
        return;
    }
    size_t measurement = 0;
    if (old->fragment_count)
    {
        const size_t now = first_measurement(b, first, first + p->line_count);
        if (now == SIZE_MAX)
        {
            return;
        }
        measurement = now - (old->fragments[0].measurement_fragment + old->measurement_delta);
    }
    x->segment = *old;
    x->segment.line_delta += first - from;
    x->segment.paragraph_delta += pi - old_pi;
    x->segment.input_delta += pi - old_pi;
    x->segment.fragment_delta += b->fragments - old->first_fragment;
    x->segment.measurement_delta += measurement;
    x->segment.first_line = first;
    x->segment.first_fragment = b->fragments;
    x->fresh = false;
    b->report.work.carried_lines += p->line_count;
    b->report.work.carried_fragments += old->fragment_count;
    *carried = true;
}

/* The lines the previous result keeps for this one: the patch's front kept in place and its tail
 * moved, where their logical offsets are kept or all moved alike. */
static litryn_result kept_lines(builder *b)
{
    const litryn_line_geometry_result *previous = b->request->previous;
    litryn_line_compose_patch patch;
    TRY(litryn_line_compose_patch_get(b->composition, &patch));
    if (!previous || !patch.from || previous->origin != patch.from_origin)
    {
        return LITRYN_OK;
    }
    TRY(litryn_line_geometry_get(previous, &b->was));
    b->front = patch.front_logical ? patch.front_lines : 0;
    b->front = b->front <= b->was.line_count ? b->front : b->was.line_count;
    b->tail = patch.tail_logical && patch.tail_to <= b->composed.line_count &&
              patch.tail_from <= b->was.line_count &&
              b->was.line_count - patch.tail_from == b->composed.line_count - patch.tail_to;
    b->tail_from = patch.tail_from;
    b->tail_to = patch.tail_to;
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    if (b->composed.line_count != b->protrusion.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_chunk *c = b->chunk;
    size_t lines = 0;
    for (size_t pi = 0; pi < b->composed.paragraph_count; ++pi)
    {
        const litryn_lineflow_paragraph p_at = litryn_line_compose_paragraph_at(&b->composed, pi);
        const litryn_lineflow_paragraph *p = &p_at;
        if (p->input_paragraph >= b->typesetting.paragraph_count || p->first_line != lines ||
            p->first_line > b->composed.line_count ||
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
        segment_part x = {0};
        bool carried = false;
        carry(b, pi, p, &s, &x, &carried);
        if (!carried)
        {
            litryn_line_geometry_paragraph out = {.input_paragraph = p->input_paragraph,
                                                  .first_line = p->first_line,
                                                  .line_count = p->line_count};
            x = (segment_part){.paragraph_at = c->paragraphs.length,
                               .line_at = c->lines.length,
                               .fragment_at = c->fragments.length,
                               .fresh = true};
            for (size_t i = 0; i < p->line_count; ++i)
            {
                TRY(line(b, pi, p->first_line + i, s, &out.block_extent, NULL));
                if (b->report.outcome != LITRYN_LINE_GEOMETRY_READY)
                {
                    return LITRYN_OK;
                }
            }
            TRY(litryn_vector_push(&c->paragraphs, &out, sizeof(out)));
            TRY(litryn_vector_push(&c->struts, &s, sizeof(s)));
            ++b->report.work.paragraphs;
            /* Lines and fragments' lines and measurement fragments are numbered as here; a line's
             * first fragment from the chunk's first. */
            x.segment = (litryn_line_geometry_segment){
                .line_count = p->line_count,
                .fragment_count = c->fragments.length - x.fragment_at,
                .first_line = p->first_line,
                .first_fragment = b->fragments,
                .fragment_delta = b->fragments - x.fragment_at};
        }
        b->fragments += x.segment.fragment_count;
        lines += p->line_count;
        TRY(litryn_vector_append(&b->parts, &x, 1));
    }
    return lines == b->composed.line_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The result's segments from its parts, the fresh ones pointing into this build's chunk, now
 * final, each segment holding a reference on its chunk. */
static litryn_result segment(builder *b)
{
    litryn_line_geometry_result *r = b->result;
    const segment_part *x = b->parts.data;
    const size_t n = b->parts.length;
    TRY(litryn_vector_reserve_exact(&r->segments, n ? n : 1));
    const litryn_line_geometry_chunk *c = b->chunk;
    bool flat = true;
    for (size_t i = 0; i < n; ++i)
    {
        litryn_line_geometry_segment g = x[i].segment;
        if (x[i].fresh)
        {
            g.chunk = c;
            g.paragraph =
                (const litryn_line_geometry_paragraph *)c->paragraphs.data + x[i].paragraph_at;
            g.strut = (const litryn_line_geometry_strut *)c->struts.data + x[i].paragraph_at;
            g.lines = (const litryn_line_geometry_line *)c->lines.data + x[i].line_at;
            g.fragments =
                (const litryn_line_geometry_fragment *)c->fragments.data + x[i].fragment_at;
        }
        flat &= x[i].fresh;
        chunk_retain(g.chunk);
        (void)litryn_vector_append(&r->segments, &g, 1); /* Reserved above. */
    }
    r->line_count = b->composed.line_count;
    r->fragment_count = b->fragments;
    r->flat = flat;
    return LITRYN_OK;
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
        status =
            litryn_vector_init(&b.result->segments, allocator, sizeof(litryn_line_geometry_segment),
                               _Alignof(litryn_line_geometry_segment));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.parts, allocator, sizeof(segment_part), _Alignof(segment_part));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(
            &b.parts, b.composed.paragraph_count ? b.composed.paragraph_count : 1);
    }
    if (status == LITRYN_OK)
    {
        status = chunk_create(allocator, &b.chunk);
    }
    if (status == LITRYN_OK)
    {
        status = kept_lines(&b);
    }
    /* With nothing to keep, every line and paragraph, and at most a fragment a run: no vector
     * grows. With a previous result, the few paragraphs made again. */
    if (status == LITRYN_OK && !b.was.segments)
    {
        status = litryn_vector_reserve_exact(&b.chunk->paragraphs, b.composed.paragraph_count);
        if (status == LITRYN_OK)
        {
            status = litryn_vector_reserve_exact(&b.chunk->struts, b.composed.paragraph_count);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_reserve_exact(&b.chunk->lines, b.composed.line_count);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_reserve_exact(&b.chunk->fragments, b.composed.run_count);
        }
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_LINE_GEOMETRY_READY)
    {
        status = segment(&b);
    }
    chunk_release(b.chunk); /* Its segments hold it. */
    litryn_vector_destroy(&b.parts);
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
    const litryn_line_geometry_segment *g = r->segments.data;
    for (size_t i = 0; i < r->segments.length; ++i)
    {
        chunk_release(g[i].chunk);
    }
    litryn_vector_destroy(&r->segments);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_line_geometry_result));
}

litryn_result litryn_line_geometry_get(const litryn_line_geometry_result *r,
                                       litryn_line_geometry_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_geometry_segment *g = r->segments.data;
    const litryn_line_geometry_chunk *c = r->segments.length ? g[0].chunk : NULL;
    *out = (litryn_line_geometry_view){.protrusion = r->protrusion,
                                       .paragraph_count = r->segments.length,
                                       .line_count = r->line_count,
                                       .fragment_count = r->fragment_count,
                                       .segments = g,
                                       .paragraphs = r->flat && c ? c->paragraphs.data : NULL,
                                       .lines = r->flat && c ? c->lines.data : NULL,
                                       .fragments = r->flat && c ? c->fragments.data : NULL};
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
    litryn_line_geometry_view x;
    litryn_line_geometry_view y;
    if (!a || !b || litryn_line_geometry_get(a, &x) != LITRYN_OK ||
        litryn_line_geometry_get(b, &y) != LITRYN_OK || x.paragraph_count != y.paragraph_count ||
        x.line_count != y.line_count || x.fragment_count != y.fragment_count)
    {
        return false;
    }
    for (size_t i = 0; i < x.paragraph_count; ++i)
    {
        const litryn_line_geometry_paragraph p = litryn_line_geometry_paragraph_at(&x, i);
        const litryn_line_geometry_paragraph q = litryn_line_geometry_paragraph_at(&y, i);
        const litryn_line_geometry_strut sp = litryn_line_geometry_strut_at(&x, i);
        const litryn_line_geometry_strut sq = litryn_line_geometry_strut_at(&y, i);
        if (p.input_paragraph != q.input_paragraph || p.first_line != q.first_line ||
            p.line_count != q.line_count || p.block_extent != q.block_extent ||
            !same_strut(&sp, &sq))
        {
            return false;
        }
    }
    litryn_line_geometry_reader rx = {.view = &x};
    litryn_line_geometry_reader ry = {.view = &y};
    for (size_t i = 0; i < x.line_count; ++i)
    {
        const litryn_line_geometry_line p = litryn_line_geometry_line_at(&rx, i);
        const litryn_line_geometry_line q = litryn_line_geometry_line_at(&ry, i);
        if (!same_line(&p, &q))
        {
            return false;
        }
    }
    for (size_t i = 0; i < x.fragment_count; ++i)
    {
        const litryn_line_geometry_fragment p = litryn_line_geometry_fragment_at(&rx, i);
        const litryn_line_geometry_fragment q = litryn_line_geometry_fragment_at(&ry, i);
        if (!same_fragment(&p, &q))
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
        q->line >= q->composition->line_count)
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
    TRY(line(&b, litryn_line_compose_line_at(q->composition, q->line).paragraph, q->line, q->strut,
             &cursor, &result.line));
    result.outcome = b.report.outcome;
    result.work = b.report.work;
    result.invalid_fragment = b.report.measurement_fragment;
    *out = result;
    return LITRYN_OK;
}
