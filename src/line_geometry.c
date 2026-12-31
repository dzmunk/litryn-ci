#include "line_geometry.h"
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)
/* Adds to what the request counts, where it does. */
#define COUNT(reader, what, by_) \
    do \
    { \
        litryn_line_geometry_work *work_ = \
            (reader)->geometry ? (reader)->geometry->by.work : NULL; \
        if (work_) \
        { \
            work_->what += (by_); \
        } \
    } while (0)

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

litryn_result litryn_line_geometry_leading(litryn_quantity_length leading,
                                           const litryn_typesetting_key *key,
                                           litryn_layout_unit *above, litryn_layout_unit *below)
{
    if (!litryn_typesetting_small_capitals(key))
    {
        return litryn_layout_leading(leading, key->size, above, below);
    }
    /* At 7/10 of their text's size. */
    litryn_quantity ratio;
    litryn_quantity size;
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_scalar(10, 7, false, &outcome, &ratio));
    TRY(litryn_layout_exact(
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = key->size}, ratio,
        LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
    return litryn_layout_leading(leading, size.as.length, above, below);
}

static bool strut_valid(const litryn_line_geometry_strut *s)
{
    return s->above_baseline >= 0 && s->below_baseline >= 0 &&
           (s->above_baseline || s->below_baseline) &&
           (!s->leading.em.numerator || (litryn_quantity_length_valid(s->leading) &&
                                         !s->leading.em.negative && !s->leading.absolute.negative));
}

/* The leading text of key `key` gives its line, joined into `lead`, by the last answer where it
 * asks the same. */
static litryn_result text_leading(litryn_line_geometry_reader *r, litryn_quantity_length leading,
                                  const litryn_typesetting_key *key, litryn_layout_unit lead[2])
{
    const bool capitals = litryn_typesetting_small_capitals(key);
    if (!r->led.em.numerator || capitals != r->led_capitals ||
        !litryn_quantity_length_same(r->led_size, key->size) ||
        !litryn_quantity_length_same(r->led, leading))
    {
        TRY(litryn_line_geometry_leading(leading, key, &r->lead[0], &r->lead[1]));
        r->led = leading;
        r->led_size = key->size;
        r->led_capitals = capitals;
    }
    lead[0] = r->lead[0] > lead[0] ? r->lead[0] : lead[0];
    lead[1] = r->lead[1] > lead[1] ? r->lead[1] : lead[1];
    return LITRYN_OK;
}

/* A run's font's metrics, by the last answer where it is of the same identity. */
static litryn_result run_metrics(litryn_line_geometry_reader *r,
                                 litryn_line_geometry_font_metrics_fn font_metrics, void *user,
                                 const litryn_line_compose_run *run,
                                 litryn_line_geometry_font_metrics *out)
{
    if (r->asked && litryn_line_compose_same_face(run, r->asked))
    {
        COUNT(r, metrics_reused, 1);
        *out = r->answer;
        return LITRYN_OK;
    }
    const litryn_line_geometry_font_metrics_request q = {.typesetting = r->composed.typesetting,
                                                         .key = run->key,
                                                         .face = run->face,
                                                         .script = run->script,
                                                         .shaping_direction =
                                                             run->shaping_direction,
                                                         .units_per_em = run->units_per_em};
    *out = (litryn_line_geometry_font_metrics){0};
    COUNT(r, metric_calls, 1);
    TRY(font_metrics(user, &q, out));
    r->asked = run;
    r->answer = *out;
    return LITRYN_OK;
}

static void raise(litryn_layout_unit extent, litryn_layout_unit *of)
{
    *of = extent > *of ? extent : *of;
}

/* The box of line li of the reader's composition with this strut; the outcome says why there is
 * none. */
static litryn_result measure(litryn_line_geometry_reader *r,
                             litryn_line_geometry_font_metrics_fn font_metrics, void *user,
                             size_t li, const litryn_line_geometry_strut *strut,
                             litryn_line_geometry_line *out)
{
    litryn_layout_unit height;
    if (!strut_valid(strut))
    {
        r->outcome = LITRYN_LINE_GEOMETRY_INVALID_STRUT;
        return LITRYN_OK;
    }
    TRY(add(strut->above_baseline, strut->below_baseline, &height));
    const litryn_line_compose_line in = litryn_line_compose_line_at(&r->composed, li);
    if (in.first_run > r->composed.run_count ||
        in.run_count > r->composed.run_count - in.first_run ||
        (in.run_count && !r->composed.runs && !r->composed.piece_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_line l = {.strut_above = strut->above_baseline,
                                   .strut_below = strut->below_baseline,
                                   .content_ascent = strut->ascent,
                                   .content_descent = strut->descent};
    size_t previous = 0;
    bool any = false;                    /* Of its measurement fragments, but a drop cap's. */
    litryn_layout_unit lead[2] = {0, 0}; /* Its largest text's leading, zero with no text. */
    /* Composition emits contiguous, increasing fragment groups in logical run order.
     * Final L1 subdivisions stay within their group; no visual-order traversal. */
    for (size_t ri = in.first_run, end; ri < in.first_run + in.run_count; ri = end)
    {
        const litryn_line_compose_run_ref rr = litryn_line_compose_run_at(&r->composed, ri);
        const litryn_line_compose_run *run = rr.record;
        if (ri > in.first_run && rr.measurement_fragment <= previous)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous = rr.measurement_fragment;
        for (end = ri + 1; end < in.first_run + in.run_count; ++end)
        {
            const litryn_line_compose_run_ref next = litryn_line_compose_run_at(&r->composed, end);
            if (next.measurement_fragment != previous)
            {
                break;
            }
            if (!litryn_line_compose_same_face(run, next.record))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        COUNT(r, final_runs_examined, end - ri);
        if (run->drop_cap)
        {
            /* A drop cap sets no line's extent: it hangs from its first line down its lines. */
            continue;
        }
        any = true;
        if (run->object)
        {
            /* An inline object (LANGUAGE §5) stands on the baseline: its height is its extent
             * above it (maths' depth its extent below), and its line grows to hold it. No font
             * sets it. */
            if (run->object_ascent < 0 || run->object_descent < 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            raise(run->object_ascent, &l.content_ascent);
            /* Maths stands below it by its depth, too (LANGUAGE §12). */
            raise(run->object_descent, &l.content_descent);
            continue;
        }
        litryn_line_geometry_font_metrics m;
        TRY(run_metrics(r, font_metrics, user, run, &m));
        if (m.ascent < 0 || m.descent < 0)
        {
            r->outcome = LITRYN_LINE_GEOMETRY_INVALID_METRICS;
            return LITRYN_OK;
        }
        litryn_layout_unit size;
        litryn_layout_unit ascent;
        litryn_layout_unit descent;
        TRY(litryn_layout_from_length(run->key.size, &size));
        TRY(litryn_layout_scale_design(m.ascent, size, run->units_per_em, &ascent));
        TRY(litryn_layout_scale_design(m.descent, size, run->units_per_em, &descent));
        raise(ascent, &l.text_ascent);
        raise(descent, &l.text_descent);
        /* A face standing in for its text's first family sets no line's height: line spacing is
         * its paragraph's (LANGUAGE "Selection"). */
        if (!(run->face.value & LITRYN_TYPESETTING_FACE_STANDS_IN))
        {
            raise(ascent, &l.content_ascent);
            raise(descent, &l.content_descent);
        }
        if (strut->leading.em.numerator && litryn_line_geometry_leads(&run->key))
        {
            TRY(text_leading(r, strut->leading, &run->key, lead));
        }
    }
    if (!any)
    {
        l.text_ascent = l.content_ascent;
        l.text_descent = l.content_descent;
    }
    if (lead[0] || lead[1])
    {
        l.strut_above = lead[0];
        l.strut_below = lead[1];
    }
    l.above_baseline = l.content_ascent > l.strut_above ? l.content_ascent : l.strut_above;
    l.below_baseline = l.content_descent > l.strut_below ? l.content_descent : l.strut_below;
    TRY(add(l.above_baseline, l.below_baseline, &height));
    COUNT(r, lines, 1);
    *out = l;
    return LITRYN_OK;
}

litryn_result litryn_line_geometry_create(litryn_allocator allocator,
                                          const litryn_line_geometry_request *request,
                                          litryn_line_geometry **out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->protrusion ||
        !request->font_metrics || !request->strut || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry *g;
    TRY(litryn_allocate(allocator, sizeof(*g), _Alignof(litryn_line_geometry), (void **)&g));
    *g = (litryn_line_geometry){.allocator = allocator, .by = *request};
    *out = g;
    return LITRYN_OK;
}

void litryn_line_geometry_destroy(litryn_line_geometry *g)
{
    if (g)
    {
        litryn_deallocate(g->allocator, g, sizeof(*g), _Alignof(litryn_line_geometry));
    }
}

litryn_result litryn_line_geometry_read(const litryn_line_geometry *geometry,
                                        litryn_line_geometry_reader *out)
{
    if (!geometry || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_reader r = {.geometry = geometry};
    litryn_margin_protrusion_view p;
    litryn_tracking_view t;
    litryn_font_expansion_view e;
    litryn_justification_view j;
    TRY(litryn_margin_protrusion_get(geometry->by.protrusion, &p));
    TRY(litryn_tracking_get(p.tracking, &t));
    TRY(litryn_font_expansion_get(t.expansion, &e));
    TRY(litryn_justification_get(e.justification, &j));
    TRY(litryn_line_compose_get(j.composition, &r.composed));
    TRY(litryn_typesetting_get(r.composed.typesetting, &r.typesetting));
    *out = r;
    return LITRYN_OK;
}

/* The strut of input paragraph `paragraph`, asked once for the lines read in a row. */
static litryn_result strut_of(litryn_line_geometry_reader *r, size_t paragraph)
{
    if (r->strut_held == paragraph + 1)
    {
        return LITRYN_OK;
    }
    if (paragraph >= r->typesetting.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_paragraph p =
        litryn_typesetting_paragraph_at(&r->typesetting, paragraph);
    const litryn_line_geometry_strut_request q = {.typesetting = r->composed.typesetting,
                                                  .paragraph = paragraph,
                                                  .logical_start = p.logical_start,
                                                  .logical_length = p.logical_length,
                                                  .base_level = p.base_level};
    litryn_line_geometry_strut s = {0};
    COUNT(r, strut_calls, 1);
    TRY(r->geometry->by.strut(r->geometry->by.strut_user, &q, &s));
    r->strut = s;
    r->strut_held = paragraph + 1;
    return LITRYN_OK;
}

litryn_result litryn_line_geometry_line_at(litryn_line_geometry_reader *r, size_t i,
                                           litryn_line_geometry_line *out)
{
    if (r->line_held != i + 1)
    {
        if (i >= r->composed.line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_line_geometry_request *by = &r->geometry->by;
        r->line_held = 0;
        r->outcome = LITRYN_LINE_GEOMETRY_READY;
        TRY(strut_of(r, litryn_line_compose_line_at(&r->composed, i).paragraph));
        TRY(measure(r, by->font_metrics, by->font_metrics_user, i, &r->strut, &r->line));
        if (r->outcome != LITRYN_LINE_GEOMETRY_READY)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r->line_held = i + 1;
    }
    *out = r->line;
    return LITRYN_OK;
}

litryn_result litryn_line_geometry_space_at(litryn_line_geometry_reader *r, size_t i,
                                            litryn_line_geometry_space *out)
{
    if (i >= r->composed.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(&r->composed, i);
    litryn_line_geometry_space space = {0};
    if (r->geometry->by.space)
    {
        const litryn_line_geometry_space_request q = {.paragraph = p.input_paragraph,
                                                      .line_count = p.line_count};
        COUNT(r, space_calls, 1);
        TRY(r->geometry->by.space(r->geometry->by.space_user, &q, &space));
    }
    if (space.before < 0 || space.after < 0)
    {
        r->outcome = LITRYN_LINE_GEOMETRY_INVALID_SPACE;
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = space;
    return LITRYN_OK;
}

litryn_result litryn_line_geometry_measure(const litryn_line_geometry_measure_request *q,
                                           litryn_line_geometry_measurement *out)
{
    if (!q || !out || !q->composition || !q->font_metrics || !q->composition->typesetting ||
        q->line >= q->composition->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_reader r = {.composed = *q->composition};
    litryn_line_geometry_measurement result = {0};
    TRY(measure(&r, q->font_metrics, q->font_metrics_user, q->line, &q->strut, &result.line));
    result.outcome = r.outcome;
    *out = result;
    return LITRYN_OK;
}
