#include "line_compose_internal.h"
#include "line_discretionary_internal.h"
#include "lineflow_internal.h"
#include "tab_stop.h"
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK || b->report.outcome != LITRYN_LINE_COMPOSE_READY) \
            return status_; \
    } while (0)

/* Where a paragraph's records start in each array of a composition built from a plan, and its
 * logical start: what copying it into a later composition rebases by. One more entry closes the
 * last paragraph. fragments counts the shaping runs final runs number their measurement groups by.
 */
typedef struct paragraph_base
{
    size_t bytes, lines, mappings, fragments, runs, glyphs, clusters, bidi, visual, logical;
} paragraph_base;

struct litryn_line_compose_result
{
    litryn_allocator allocator;
    const litryn_linebreak_result *input;
    litryn_vector bytes, paragraphs, lines, mappings, runs, glyphs, clusters, bidi, visual;
    litryn_vector bases; /* paragraph_base per paragraph and one more, from a plan; else empty. */
    size_t references;
    litryn_line_compose_patch patch; /* Its stamp, and what its last build kept. */
};

typedef struct patch_state
{
    litryn_line_reconstruct_result *reconstruction;
    litryn_line_discretionary_result *discretionary;
    litryn_line_reconstruct_view r;
    litryn_line_discretionary_view d;
} patch_state;

typedef struct builder
{
    const litryn_line_compose_request *request;
    litryn_line_compose_result *result;
    bool joined; /* The result is the patched one (join). */
    litryn_line_compose_report report;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view input;
    litryn_flow_engine *engine;
    litryn_vector bidi_scratch, final_runs;
    patch_state active, pending;
    bool borrowed_active, planned;
    /* The search's evaluator: it measures lines, so tabs take no leaders (they paint, and change
     * no width). */
    bool measuring;
    bool borrowed_engine; /* request->engine: neither its work counted nor destroyed here. */
    /* A count or index past the 32-bit record width (LITRYN_LINE_COMPOSE_NONE): refused at the end.
     */
    bool too_wide;
    const litryn_line_plan_line *selected;
    /* The line being composed: its paragraph, and for its desired spacing (LANGUAGE_12 §6) the
     * end of its clusters and the first of its suppressed suffix (the end for none). */
    size_t line_paragraph, desired_end, desired_suppressed;
} builder;

/* A cluster record's 32-bit count or index; anything at or past LITRYN_LINE_COMPOSE_NONE marks the
 * composition for refusal (LITRYN_ERROR_LIMIT) instead of being truncated into a result. */
static litryn_u32 narrow(builder *b, size_t value)
{
    if (value >= LITRYN_LINE_COMPOSE_NONE)
    {
        b->too_wide = true;
        return 0;
    }
    return (litryn_u32)value;
}

static litryn_result refuse(builder *b, litryn_line_compose_outcome outcome)
{
    b->report.outcome = outcome;
    return LITRYN_OK;
}

static void patch_destroy(patch_state *p)
{
    litryn_line_reconstruct_destroy(p->reconstruction);
    litryn_line_discretionary_destroy(p->discretionary);
    *p = (patch_state){0};
}

static bool patch_present(const patch_state *p)
{
    return p->reconstruction || p->discretionary;
}

static size_t patch_start(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].logical_start : p->d.patches[side].logical_start;
}

static size_t patch_end(const patch_state *p, size_t side)
{
    return patch_start(p, side) + (p->reconstruction ? p->r.patches[side].logical_length
                                                     : p->d.patches[side].logical_length);
}

static litryn_layout_unit patch_width(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].natural_advance
                             : p->d.patches[side].natural_advance;
}

/* A patch's fixed letter spacing (LANGUAGE_12 §6), by the rule litryn_fixed_tracking_line applies
 * to the clusters copy_patch makes of it. Read for an evaluator's preparation too, whatever its
 * builder's last outcome, so no TRY here. */
static litryn_result patch_tracking(const builder *b, const patch_state *p, size_t side,
                                    litryn_fixed_tracking_span *out)
{
    *out = (litryn_fixed_tracking_span){0};
    if (p->reconstruction)
    {
        const litryn_line_reconstruct_patch *x = &p->r.patches[side];
        const litryn_typesetting_run *state = &b->text.runs[x->original_run];
        const litryn_typesetting_cluster *clusters = p->r.clusters + x->first_cluster;
        if (!x->logical_length || state->drop_cap || state->object ||
            (x->cluster_count == 1 && (clusters[0].flags & LITRYN_TYPESETTING_CLUSTER_TAB)))
        {
            return LITRYN_OK;
        }
        litryn_layout_unit amount = 0;
        const litryn_result status = litryn_fixed_tracking_amount(&state->key, &amount);
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t i = 0; i < x->cluster_count; ++i)
        {
            const litryn_typesetting_cluster *c = &clusters[i];
            int64_t design = 0;
            for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            {
                design += p->r.glyphs[g].x_advance;
            }
            if (design && !(c->logical_length == 1 && b->input.utf8[c->logical_start] == 0x20))
            {
                out->sum += amount;
                out->last = amount;
                out->any = true;
            }
        }
        return LITRYN_OK;
    }
    const litryn_line_discretionary_view *v = &p->d;
    const litryn_line_discretionary_patch *x = &v->patches[side];
    for (size_t i = x->first_run; i < x->first_run + x->run_count; ++i)
    {
        const litryn_line_discretionary_run *r = &v->runs[i];
        litryn_layout_unit amount = 0;
        const litryn_result status = litryn_fixed_tracking_amount(&r->key, &amount);
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t j = r->first_cluster; j < r->first_cluster + r->cluster_count; ++j)
        {
            const litryn_line_discretionary_cluster *c = &v->clusters[j];
            int64_t design = 0;
            for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            {
                design += v->glyphs[g].x_advance;
            }
            if (design && !(c->display_length == 1 && v->display_utf8[c->display_start] == 0x20))
            {
                out->sum += amount;
                out->last = amount;
                out->any = true;
            }
        }
    }
    return LITRYN_OK;
}

static bool patch_prefix_safe(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].prefix_splice_safe
                             : p->d.patches[side].prefix_splice_safe;
}

static bool patch_suffix_safe(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].suffix_splice_safe
                             : p->d.patches[side].suffix_splice_safe;
}

static size_t patch_bytes(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].logical_length
                             : p->d.patches[side].display_length;
}

static litryn_result map_original(builder *b, size_t start, size_t length)
{
    if (length == 0)
    {
        return LITRYN_OK;
    }
    litryn_line_compose_mapping m = {.line = b->result->lines.length,
                                     .display_start = b->result->bytes.length,
                                     .display_length = length,
                                     .origin = LITRYN_LINE_DISCRETIONARY_ORIGINAL,
                                     .logical_start = start,
                                     .logical_length = length};
    return litryn_vector_append(&b->result->mappings, &m, 1);
}

static litryn_result width_add(builder *b, const litryn_line_compose_run *r,
                               litryn_layout_unit *width)
{
    if (r->tab)
    {
        if (*width > INT64_MAX - r->tab_advance)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *width += r->tab_advance; /* Set by its line's stops (tab_fold); none before. */
        return LITRYN_OK;
    }
    if (r->object)
    {
        if (*width > INT64_MAX - r->object_advance)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *width += r->object_advance; /* Its width, never its glyph's (LANGUAGE_12 §5). */
        return LITRYN_OK;
    }
    const litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
    int64_t sum = 0;
    for (size_t i = r->first_glyph; i < r->first_glyph + r->glyph_count; ++i)
    {
        int64_t a = glyphs[i].x_advance;
        if ((a > 0 && sum > INT64_MAX - a) || (a < 0 && sum < INT64_MIN - a))
        {
            return LITRYN_ERROR_LIMIT;
        }
        sum += a;
    }
    litryn_layout_unit size;
    litryn_layout_unit value;
    TRY(litryn_layout_from_length(r->key.size, &size));
    TRY(litryn_layout_scale_advance(sum, size, r->units_per_em, &value));
    if (value == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (value < 0)
    {
        value = -value;
    }
    if (*width > INT64_MAX - value)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *width += value;
    return LITRYN_OK;
}

/* A run's desired spacing (LANGUAGE_12 §6), from the request's source; none without one. */
static litryn_result run_desired(builder *b, size_t paragraph, litryn_line_compose_run *run)
{
    run->desired = (litryn_desired_spacing){0};
    if (!b->request->desired)
    {
        return LITRYN_OK;
    }
    const litryn_desired_request q = {.paragraph = paragraph,
                                      .key = run->key,
                                      .face = run->face,
                                      .script = run->script,
                                      .shaping_direction = run->shaping_direction,
                                      .units_per_em = run->units_per_em,
                                      .tab = run->tab,
                                      .drop_cap = run->drop_cap != 0};
    return b->request->desired(b->request->desired_user, &q, &run->desired);
}

/* Copy a whole-cluster original/reconstructed shape fragment. Its glyph slice is
 * contiguous in backend order even when logical clusters are RTL. */
static litryn_result copy_logical(builder *b, const litryn_typesetting_run *state,
                                  const litryn_typesetting_cluster *clusters, size_t count,
                                  const litryn_typesetting_glyph *glyphs, size_t start, size_t end,
                                  litryn_u32 upem, litryn_u32 capabilities,
                                  litryn_layout_unit *width)
{
    if (start == end)
    {
        return LITRYN_OK;
    }
    if (count == 0 || clusters[0].logical_start != start ||
        clusters[count - 1].logical_start + clusters[count - 1].logical_length != end)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    size_t base = b->result->bytes.length;
    size_t first_glyph = SIZE_MAX;
    size_t glyph_count = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (clusters[i].first_glyph < first_glyph)
        {
            first_glyph = clusters[i].first_glyph;
        }
        if (clusters[i].glyph_count > SIZE_MAX - glyph_count)
        {
            return LITRYN_ERROR_LIMIT;
        }
        glyph_count += clusters[i].glyph_count;
    }
    litryn_line_compose_run run = {.line = b->result->lines.length,
                                   .display_start = base,
                                   .display_length = end - start,
                                   .key = state->key,
                                   .face = state->face,
                                   .level = state->level,
                                   .direction = state->direction,
                                   .shaping_direction = state->direction,
                                   .script = state->script,
                                   .units_per_em = upem,
                                   .capabilities = capabilities,
                                   .first_glyph = b->result->glyphs.length,
                                   .glyph_count = glyph_count,
                                   .first_cluster = b->result->clusters.length,
                                   .cluster_count = count,
                                   .measurement_fragment = b->result->runs.length,
                                   .tab = count == 1 &&
                                          (clusters[0].flags & LITRYN_TYPESETTING_CLUSTER_TAB),
                                   .tab_space = state->tab_space,
                                   .tab_stops = state->tab_stops,
                                   .object = state->object,
                                   .drop_cap = state->drop_cap};
    if (run.object)
    {
        if (count != 1)
        {
            return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
        }
        if (state->math)
        {
            /* A piece of inline maths: its ends rounded once each (litryn_layout_from_span). */
            TRY(litryn_layout_from_span(state->math_start, state->math_end, &run.math_origin,
                                        &run.object_advance));
            run.math_gap = state->math_gap;
        }
        else
        {
            TRY(litryn_layout_from_length(state->object_width, &run.object_advance));
        }
        /* Maths may stand wholly below or above its baseline, or set no ink at all: a zero
         * height or depth is none (litryn_layout_from_length admits positive lengths only). */
        if (!state->math || state->object_height.absolute.numerator)
        {
            TRY(litryn_layout_from_length(state->object_height, &run.object_ascent));
        }
        if (state->math && state->object_depth.absolute.numerator)
        {
            TRY(litryn_layout_from_length(state->object_depth, &run.object_descent));
        }
    }
    TRY(run_desired(b, state->paragraph, &run));
    size_t mapping = b->result->mappings.length;
    TRY(map_original(b, start, end - start));
    TRY(litryn_vector_append(&b->result->bytes, b->input.utf8 + start, end - start));
    TRY(litryn_vector_append(&b->result->glyphs, glyph_count ? glyphs + first_glyph : NULL,
                             glyph_count));
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typesetting_cluster *c = &clusters[i];
        litryn_line_compose_cluster out = {
            .run = narrow(b, b->result->runs.length),
            .display_start = base + c->logical_start - start,
            .display_length = narrow(b, c->logical_length),
            .first_glyph = narrow(b, run.first_glyph + c->first_glyph - first_glyph),
            .glyph_count = narrow(b, c->glyph_count),
            .flags = c->flags,
            .first_mapping = narrow(b, mapping),
            .mapping_count = 1,
            .logical_start = c->logical_start,
            .logical_length = narrow(b, c->logical_length),
            .bidi_run = LITRYN_LINE_COMPOSE_NONE};
        for (size_t j = out.first_glyph; j < out.first_glyph + out.glyph_count; ++j)
        {
            ((litryn_typesetting_glyph *)b->result->glyphs.data)[j].cluster =
                narrow(b, b->result->clusters.length);
        }
        TRY(litryn_vector_append(&b->result->clusters, &out, 1));
    }
    TRY(width_add(b, &run, width));
    return litryn_vector_append(&b->result->runs, &run, 1);
}

static litryn_result copy_initial(builder *b, size_t start, size_t end, litryn_layout_unit *width)
{
    if (start == end)
    {
        return LITRYN_OK;
    }
    if (start > end || !litryn_flow_cluster_boundary(b->engine, start) ||
        !litryn_flow_cluster_boundary(b->engine, end))
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    size_t first = litryn_flow_cluster_lower(b->engine, start);
    size_t last = litryn_flow_cluster_lower(b->engine, end);
    while (first < last)
    {
        const litryn_typesetting_cluster *c = &b->text.clusters[first];
        const litryn_typesetting_run *r = &b->text.runs[c->run];
        size_t next = r->first_cluster + r->cluster_count;
        if (next > last)
        {
            next = last;
        }
        size_t finish =
            b->text.clusters[next - 1].logical_start + b->text.clusters[next - 1].logical_length;
        TRY(copy_logical(b, r, c, next - first, b->text.glyphs, c->logical_start, finish,
                         r->units_per_em, r->capabilities, width));
        first = next;
    }
    return LITRYN_OK;
}

static void association_map(litryn_line_compose_cluster *c, const litryn_line_compose_mapping *m,
                            size_t *lo, size_t *hi, size_t *anchor)
{
    if (m->logical_length == 0)
    {
        *anchor = m->logical_start;
        c->affinity = m->affinity;
        return;
    }
    size_t a = m->logical_start;
    size_t z = a + m->logical_length;
    if (m->origin == LITRYN_LINE_DISCRETIONARY_ORIGINAL)
    {
        size_t begin = c->display_start > m->display_start ? c->display_start : m->display_start;
        size_t end = c->display_start + c->display_length;
        if (end > m->display_start + m->display_length)
        {
            end = m->display_start + m->display_length;
        }
        a += begin - m->display_start;
        z = a + end - begin;
    }
    if (a < *lo)
    {
        *lo = a;
    }
    if (z > *hi)
    {
        *hi = z;
    }
}

static litryn_result association_finish(litryn_line_compose_cluster *c, size_t lo, size_t hi,
                                        size_t anchor)
{
    if (lo == SIZE_MAX)
    {
        if (anchor == SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        c->logical_start = anchor;
        c->logical_length = 0;
    }
    else
    {
        if (hi - lo >= LITRYN_LINE_COMPOSE_NONE)
        {
            return LITRYN_ERROR_LIMIT; /* Past the record width (LITRYN_LINE_COMPOSE_NONE). */
        }
        c->logical_start = lo;
        c->logical_length = (litryn_u32)(hi - lo);
    }
    return LITRYN_OK;
}

static litryn_result association(builder *b, litryn_line_compose_cluster *c)
{
    const litryn_line_compose_mapping *maps = b->result->mappings.data;
    size_t lo = SIZE_MAX;
    size_t hi = 0;
    size_t anchor = SIZE_MAX;
    for (size_t i = c->first_mapping; i < c->first_mapping + c->mapping_count; ++i)
    {
        association_map(c, &maps[i], &lo, &hi, &anchor);
    }
    return association_finish(c, lo, hi, anchor);
}

static litryn_result copy_patch(builder *b, const patch_state *p, size_t side,
                                litryn_layout_unit *width)
{
    if (p->reconstruction)
    {
        const litryn_line_reconstruct_patch *x = &p->r.patches[side];
        if (x->logical_length == 0)
        {
            return LITRYN_OK;
        }
        return copy_logical(b, &b->text.runs[x->original_run], p->r.clusters + x->first_cluster,
                            x->cluster_count, p->r.glyphs, x->logical_start,
                            x->logical_start + x->logical_length, x->units_per_em, x->capabilities,
                            width);
    }
    const litryn_line_discretionary_view *v = &p->d;
    const litryn_line_discretionary_patch *x = &v->patches[side];
    size_t base = b->result->bytes.length;
    size_t map_base = b->result->mappings.length;
    TRY(litryn_vector_append(&b->result->bytes,
                             x->display_length ? v->display_utf8 + x->display_start : NULL,
                             x->display_length));
    for (size_t i = x->first_mapping; i < x->first_mapping + x->mapping_count; ++i)
    {
        const litryn_line_discretionary_mapping *m = &v->mappings[i];
        litryn_line_compose_mapping out = {
            .line = b->result->lines.length,
            .display_start = base + m->display_start - x->display_start,
            .display_length = m->display_length,
            .origin = m->origin,
            .logical_start = m->logical_start,
            .logical_length = m->logical_length,
            .affinity = side == 0 ? LITRYN_LINE_COMPOSE_BEFORE : LITRYN_LINE_COMPOSE_AFTER};
        TRY(litryn_vector_append(&b->result->mappings, &out, 1));
    }
    for (size_t i = x->first_run; i < x->first_run + x->run_count; ++i)
    {
        const litryn_line_discretionary_run *r = &v->runs[i];
        litryn_line_compose_run run = {.line = b->result->lines.length,
                                       .display_start = base + r->display_start - x->display_start,
                                       .display_length = r->display_length,
                                       .key = r->key,
                                       .face = r->face,
                                       .level = r->level,
                                       .direction = r->direction,
                                       .shaping_direction = r->direction,
                                       .script = r->script,
                                       .units_per_em = r->units_per_em,
                                       .capabilities = r->capabilities,
                                       .first_glyph = b->result->glyphs.length,
                                       .glyph_count = r->glyph_count,
                                       .first_cluster = b->result->clusters.length,
                                       .cluster_count = r->cluster_count,
                                       .measurement_fragment = b->result->runs.length};
        TRY(run_desired(b, b->line_paragraph, &run));
        TRY(litryn_vector_append(&b->result->glyphs,
                                 r->glyph_count ? v->glyphs + r->first_glyph : NULL,
                                 r->glyph_count));
        for (size_t j = r->first_cluster; j < r->first_cluster + r->cluster_count; ++j)
        {
            const litryn_line_discretionary_cluster *c = &v->clusters[j];
            litryn_line_compose_cluster out = {
                .run = narrow(b, b->result->runs.length),
                .display_start = base + c->display_start - x->display_start,
                .display_length = narrow(b, c->display_length),
                .first_glyph = narrow(b, run.first_glyph + c->first_glyph - r->first_glyph),
                .glyph_count = narrow(b, c->glyph_count),
                .flags = c->flags,
                .first_mapping = narrow(b, map_base + c->first_mapping - x->first_mapping),
                .mapping_count = narrow(b, c->mapping_count),
                .bidi_run = LITRYN_LINE_COMPOSE_NONE};
            TRY(association(b, &out));
            for (size_t k = out.first_glyph; k < out.first_glyph + out.glyph_count; ++k)
            {
                ((litryn_typesetting_glyph *)b->result->glyphs.data)[k].cluster =
                    narrow(b, b->result->clusters.length);
            }
            TRY(litryn_vector_append(&b->result->clusters, &out, 1));
        }
        TRY(width_add(b, &run, width));
        TRY(litryn_vector_append(&b->result->runs, &run, 1));
    }
    return LITRYN_OK;
}

static litryn_result reconstruct(builder *b, const litryn_flow_selection *s, size_t start,
                                 size_t floor)
{
    litryn_lineflow_report handoff = {.linebreak = b->request->linebreak,
                                      .outcome = LITRYN_LINEFLOW_RESHAPE_REQUIRED,
                                      .paragraph = b->report.paragraph,
                                      .line_start = start,
                                      .boundary = s->boundary,
                                      .reason = s->reason};
    bool bounded = patch_present(&b->active) || b->planned;
    ++b->report.work.deferred_handoffs;
    b->report.reason = s->reason;
    b->report.boundary = s->boundary;
    if (s->reason == LITRYN_LINEFLOW_UNSAFE_SHAPING)
    {
        if (!b->request->resolve_font || !b->request->shape)
        {
            b->report.reconstruction = LITRYN_LINE_RECONSTRUCT_SHAPER_REJECTED;
            return refuse(b, LITRYN_LINE_COMPOSE_UNSAFE_RECONSTRUCTION_REFUSED);
        }
        litryn_line_reconstruct_request q = {.linebreak = b->request->linebreak,
                                             .handoff = handoff,
                                             .has_left_splice_floor = bounded,
                                             .left_splice_floor = floor,
                                             .resolve_font = b->request->resolve_font,
                                             .font_user = b->request->font_user,
                                             .shape = b->request->shape,
                                             .shape_user = b->request->shape_user};
        litryn_line_reconstruct_report r;
        ++b->report.work.reconstructions;
        TRY(litryn_line_reconstruct_build(b->result->allocator, &q, &r));
        b->report.reconstruction = r.outcome;
        b->report.work.patch_retries += r.work.retries;
        if (r.outcome != LITRYN_LINE_RECONSTRUCT_READY)
        {
            return refuse(b, r.outcome == LITRYN_LINE_RECONSTRUCT_SPLICE_UNSUPPORTED
                                 ? LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED
                                 : LITRYN_LINE_COMPOSE_UNSAFE_RECONSTRUCTION_REFUSED);
        }
        b->pending.reconstruction = r.result;
        TRY(litryn_line_reconstruct_get(r.result, &b->pending.r));
    }
    else
    {
        if (!b->request->policy || !b->request->resolve_font || !b->request->shape)
        {
            b->report.discretionary = !b->request->policy
                                          ? LITRYN_LINE_DISCRETIONARY_POLICY_UNAVAILABLE
                                          : LITRYN_LINE_DISCRETIONARY_SHAPER_REJECTED;
            return refuse(b, LITRYN_LINE_COMPOSE_DISCRETIONARY_REFUSED);
        }
        litryn_line_discretionary_request q = {.linebreak = b->request->linebreak,
                                               .handoff = handoff,
                                               .has_left_splice_floor = bounded,
                                               .left_splice_floor = floor,
                                               .policy = b->request->policy,
                                               .policy_user = b->request->policy_user,
                                               .resolve_font = b->request->resolve_font,
                                               .font_user = b->request->font_user,
                                               .shape = b->request->shape,
                                               .shape_user = b->request->shape_user};
        litryn_line_discretionary_report r;
        ++b->report.work.discretionaries;
        if (b->selected && b->selected->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
        {
            TRY(litryn_discretionary_automatic(b->result->allocator, &q, b->selected->word_start,
                                               b->selected->word_length, &r));
        }
        else
        {
            TRY(litryn_line_discretionary_build(b->result->allocator, &q, &r));
        }
        b->report.discretionary = r.outcome;
        b->report.work.patch_retries += r.work.retries;
        if (r.outcome != LITRYN_LINE_DISCRETIONARY_READY)
        {
            return refuse(b, r.outcome == LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED
                                 ? LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED
                                 : LITRYN_LINE_COMPOSE_DISCRETIONARY_REFUSED);
        }
        b->pending.discretionary = r.result;
        TRY(litryn_line_discretionary_get(r.result, &b->pending.d));
    }
    if (patch_start(&b->pending, 0) < floor ||
        (patch_present(&b->active) && patch_start(&b->pending, 0) == floor &&
         (!patch_suffix_safe(&b->active, 1) || !patch_prefix_safe(&b->pending, 0))))
    {
        return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
    }
    return LITRYN_OK;
}

static size_t logical_lower(const litryn_line_compose_cluster *c, size_t first, size_t last,
                            size_t byte)
{
    while (first < last)
    {
        size_t mid = first + (last - first) / 2;
        if (c[mid].logical_start < byte)
        {
            first = mid + 1;
        }
        else
        {
            last = mid;
        }
    }
    return first;
}

static litryn_result attach_bidi(builder *b, litryn_line_compose_bidi_run *r, size_t first,
                                 size_t last)
{
    litryn_line_compose_cluster *clusters = b->result->clusters.data;
    size_t end = r->logical_start + r->logical_length;
    size_t lo = r->synthetic ? first : logical_lower(clusters, first, last, r->logical_start);
    if (!r->synthetic && lo > first &&
        clusters[lo - 1].logical_start + clusters[lo - 1].logical_length > r->logical_start)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    size_t hi = lo;
    while (hi < last && (r->synthetic || clusters[hi].logical_start <= end))
    {
        ++hi;
    }
    r->first_visual_cluster = b->result->visual.length;
    for (size_t i = lo; i < hi; ++i)
    {
        size_t ci = (r->level & 1U) ? hi - 1 - (i - lo) : i;
        litryn_line_compose_cluster *c = &clusters[ci];
        bool included = r->synthetic;
        if (!included && c->logical_length)
        {
            included = c->logical_start < end;
            if (included && c->logical_start + c->logical_length > end)
            {
                return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
            }
        }
        else if (!included)
        {
            included = c->affinity == LITRYN_LINE_COMPOSE_BEFORE
                           ? c->logical_start > r->logical_start && c->logical_start <= end
                           : c->logical_start >= r->logical_start && c->logical_start < end;
        }
        if (!included)
        {
            continue;
        }
        if (c->bidi_run != LITRYN_LINE_COMPOSE_NONE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        c->bidi_run = narrow(b, b->result->bidi.length);
        litryn_line_compose_visual_cluster v = {.cluster = narrow(b, ci)};
        TRY(litryn_vector_append(&b->result->visual, &v, 1));
    }
    r->visual_cluster_count = b->result->visual.length - r->first_visual_cluster;
    return litryn_vector_append(&b->result->bidi, r, 1);
}

static litryn_result final_bidi(builder *b, litryn_line_compose_line *line, size_t first_cluster)
{
    size_t last = b->result->clusters.length;
    line->first_bidi_run = b->result->bidi.length;
    line->first_visual_cluster = b->result->visual.length;
    if (line->logical_length)
    {
        litryn_vector_clear(&b->bidi_scratch);
        TRY(litryn_flow_bidi(b->engine, line->paragraph, b->result->lines.length,
                             line->logical_start, line->logical_length, &b->bidi_scratch));
        const litryn_lineflow_bidi_run *runs = b->bidi_scratch.data;
        for (size_t i = 0; i < b->bidi_scratch.length; ++i)
        {
            litryn_line_compose_bidi_run r = {.line = b->result->lines.length,
                                              .logical_start = runs[i].logical_start,
                                              .logical_length = runs[i].logical_length,
                                              .level = runs[i].level,
                                              .direction = runs[i].direction};
            TRY(attach_bidi(b, &r, first_cluster, last));
        }
    }
    else if (first_cluster < last)
    {
        const litryn_line_compose_run *first =
            &((litryn_line_compose_run *)b->result->runs.data)[line->first_run];
        litryn_line_compose_bidi_run r = {.line = b->result->lines.length,
                                          .logical_start = line->logical_start,
                                          .level = first->level,
                                          .direction = first->direction,
                                          .synthetic = true};
        TRY(attach_bidi(b, &r, first_cluster, last));
    }
    line->bidi_run_count = b->result->bidi.length - line->first_bidi_run;
    line->visual_cluster_count = b->result->visual.length - line->first_visual_cluster;
    if (line->visual_cluster_count != last - first_cluster)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    /* L1 can split a shaping run's final level. Keep its measurement group, glyph
     * storage and logical cluster order, while publishing exact final run levels. */
    size_t first_run = b->final_runs.length;
    litryn_line_compose_cluster *clusters = b->result->clusters.data;
    const litryn_line_compose_bidi_run *bidi = b->result->bidi.data;
    const litryn_line_compose_run *runs = b->result->runs.data;
    for (size_t i = line->first_run; i < b->result->runs.length; ++i)
    {
        const litryn_line_compose_run *old = &runs[i];
        size_t at = old->first_cluster;
        size_t finish = at + old->cluster_count;
        while (at < finish)
        {
            size_t next = at + 1;
            unsigned char level = bidi[clusters[at].bidi_run].level;
            while (next < finish && bidi[clusters[next].bidi_run].level == level)
            {
                ++next;
            }
            litryn_line_compose_run r = *old;
            r.level = level;
            r.direction = (level & 1U) ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
            r.display_start = clusters[at].display_start;
            r.display_length = clusters[next - 1].display_start +
                               clusters[next - 1].display_length - r.display_start;
            r.first_cluster = at;
            r.cluster_count = next - at;
            r.first_glyph = SIZE_MAX;
            r.glyph_count = 0;
            for (size_t j = at; j < next; ++j)
            {
                if (clusters[j].first_glyph < r.first_glyph)
                {
                    r.first_glyph = clusters[j].first_glyph;
                }
                r.glyph_count += clusters[j].glyph_count;
                clusters[j].run = narrow(b, b->final_runs.length);
            }
            TRY(litryn_vector_append(&b->final_runs, &r, 1));
            at = next;
        }
    }
    line->first_run = first_run;
    line->run_count = b->final_runs.length - first_run;
    return LITRYN_OK;
}

/* The composition being built, as a view of its records so far. */
static litryn_line_compose_view building_view(const builder *b)
{
    return (litryn_line_compose_view){.linebreak = b->result->input,
                                      .display_utf8 = b->result->bytes.data,
                                      .display_length = b->result->bytes.length,
                                      .runs = b->result->runs.data,
                                      .run_count = b->result->runs.length,
                                      .glyphs = b->result->glyphs.data,
                                      .glyph_count = b->result->glyphs.length,
                                      .clusters = b->result->clusters.data,
                                      .cluster_count = b->result->clusters.length,
                                      .mappings = b->result->mappings.data,
                                      .mapping_count = b->result->mappings.length};
}

/* The fixed letter spacing (LANGUAGE_12 §6) of run r's clusters before cluster `end`, added; its
 * line's last tracked cluster, `last`, takes none. */
static litryn_result tracking_add(builder *b, const litryn_line_compose_run *r, size_t end,
                                  size_t last, litryn_layout_unit *width)
{
    const bool desired = r->desired.word || r->desired.letter;
    if (!litryn_fixed_tracking_asked(r) && !desired)
    {
        return LITRYN_OK;
    }
    const litryn_line_compose_view v = building_view(b);
    for (size_t ci = r->first_cluster; ci < r->first_cluster + r->cluster_count && ci < end; ++ci)
    {
        litryn_layout_unit amounts[3] = {0};
        TRY(litryn_fixed_tracking_cluster(&v, ci, last, &amounts[0]));
        if (desired)
        {
            TRY(litryn_desired_cluster(&v, ci, b->desired_end, ci >= b->desired_suppressed,
                                       &amounts[1], &amounts[2]));
        }
        for (size_t i = 0; i < 3; ++i)
        {
            const litryn_layout_unit amount = amounts[i];
            if ((amount > 0 && *width > INT64_MAX - amount) ||
                (amount < 0 && *width < INT64_MIN - amount))
            {
                return LITRYN_ERROR_LIMIT;
            }
            *width += amount;
        }
    }
    return LITRYN_OK;
}

/* A run's width up to its first full stop, added; the whole run's when it has none. *found says
 * whether it had one. Its clusters' fixed letter spacing counts, `last` taking none, and their
 * desired spacing (LANGUAGE_12 §6). */
static litryn_result decimal_prefix(builder *b, const litryn_line_compose_run *r, size_t last,
                                    litryn_layout_unit *width, bool *found)
{
    const litryn_line_compose_cluster *clusters = b->result->clusters.data;
    const litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
    int64_t sum = 0;
    for (size_t c = r->first_cluster; c < r->first_cluster + r->cluster_count; ++c)
    {
        if (clusters[c].flags & LITRYN_TYPESETTING_CLUSTER_DECIMAL)
        {
            *found = true;
            litryn_layout_unit size;
            litryn_layout_unit value;
            TRY(litryn_layout_from_length(r->key.size, &size));
            TRY(litryn_layout_scale_advance(sum, size, r->units_per_em, &value));
            if (value < 0 || *width > INT64_MAX - value)
            {
                return LITRYN_ERROR_LIMIT;
            }
            *width += value;
            return tracking_add(b, r, c, last, width);
        }
        for (size_t g = clusters[c].first_glyph;
             g < clusters[c].first_glyph + clusters[c].glyph_count; ++g)
        {
            const int64_t a = glyphs[g].x_advance;
            if ((a > 0 && sum > INT64_MAX - a) || (a < 0 && sum < INT64_MIN - a))
            {
                return LITRYN_ERROR_LIMIT;
            }
            sum += a;
        }
    }
    TRY(width_add(b, r, width));
    return tracking_add(b, r, SIZE_MAX, last, width);
}

/* The leader of tab run ri (LANGUAGE_12 §4), whose gap runs from pen, measured from its line's
 * content start, for advance: as many whole repetitions of the leader as fit there on a grid of
 * its width from the content start, shaped in the tab's own font and size, the rest of the gap
 * left empty. They are glyphs of the tab's cluster after its space (litryn_line_compose_run),
 * placed by glyph geometry; the glyphs of the line's later runs move up. None when the tab's font
 * cannot set the leader, or without a shaper. */
static litryn_result tab_leader(builder *b, size_t ri, litryn_layout_unit pen,
                                litryn_layout_unit advance, const char *leader)
{
    size_t length = 0;
    while (length < LITRYN_TAB_LEADER_BYTES && leader[length])
    {
        ++length;
    }
    if (!length || pen < 0 || advance <= 0)
    {
        return LITRYN_OK;
    }
    const litryn_line_compose_run run = ((const litryn_line_compose_run *)b->result->runs.data)[ri];
    litryn_discretionary_leader q = {.utf8 = (const unsigned char *)leader,
                                     .length = length,
                                     .key = run.key,
                                     .face = run.face,
                                     .script = run.script,
                                     .resolve_font = b->request->resolve_font,
                                     .font_user = b->request->font_user,
                                     .shape = b->request->shape,
                                     .shape_user = b->request->shape_user};
    TRY(litryn_typography_get_text(b->input.typography, run.key.family, &q.family));
    TRY(litryn_typography_get_text(b->input.typography, run.key.language, &q.language));
    litryn_vector shaped;
    TRY(litryn_vector_init(&shaped, b->result->allocator, sizeof(litryn_typesetting_shaper_glyph),
                           _Alignof(litryn_typesetting_shaper_glyph)));
    litryn_u32 upem = 0;
    bool found = false;
    litryn_result status = litryn_discretionary_shape_leader(&q, &shaped, &upem, &found);
    const litryn_typesetting_shaper_glyph *wire = shaped.data;
    const size_t m = found ? shaped.length : 0;
    /* Each glyph's place in a repetition, and the repetition's width, in design units. */
    int64_t design = 0;
    bool usable = status == LITRYN_OK && m && upem == run.units_per_em;
    for (size_t g = 0; usable && g < m; ++g)
    {
        /* Its place, design and its own offset, is stored as a 32-bit offset. */
        const int64_t place = design + wire[g].x_offset;
        usable = wire[g].x_advance >= 0 && design <= INT32_MAX - wire[g].x_advance &&
                 place >= INT32_MIN && place <= INT32_MAX;
        design += usable ? wire[g].x_advance : 0;
    }
    litryn_layout_unit size = 0;
    litryn_layout_unit width = 0;
    if (status == LITRYN_OK && usable)
    {
        status = litryn_layout_from_length(run.key.size, &size);
    }
    if (status == LITRYN_OK && usable)
    {
        status = litryn_layout_scale_advance(design, size, run.units_per_em, &width);
    }
    /* Whole repetitions on the grid: from the first multiple of width at or after pen to the
     * last that ends by the gap's end. */
    size_t repetitions = 0;
    litryn_layout_unit first = 0;
    if (status == LITRYN_OK && usable && width > 0 && pen <= INT64_MAX - advance)
    {
        const litryn_layout_unit from = pen / width + (pen % width != 0);
        const litryn_layout_unit to = (pen + advance) / width;
        if (to > from && (size_t)(to - from) <= (SIZE_MAX - 1) / m)
        {
            repetitions = (size_t)(to - from);
            first = from * width;
        }
    }
    const size_t added = repetitions * m;
    litryn_typesetting_glyph *glyphs = NULL;
    const size_t tail = b->result->glyphs.length;
    if (status == LITRYN_OK && added > SIZE_MAX - tail)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK && added)
    {
        /* Room for them at the end, then the later glyphs move up past them. */
        const litryn_typesetting_glyph none = {0};
        status = litryn_vector_reserve(&b->result->glyphs, tail + added);
        for (size_t k = 0; status == LITRYN_OK && k < added; ++k)
        {
            status = litryn_vector_append(&b->result->glyphs, &none, 1);
        }
        glyphs = b->result->glyphs.data;
    }
    if (status == LITRYN_OK && added)
    {
        litryn_line_compose_run *runs = b->result->runs.data;
        litryn_line_compose_cluster *clusters = b->result->clusters.data;
        litryn_line_compose_run *r = &runs[ri];
        const size_t at = r->first_glyph + r->glyph_count;
        memmove(glyphs + at + added, glyphs + at, (tail - at) * sizeof(*glyphs));
        const litryn_u32 cluster = narrow(b, r->first_cluster);
        for (size_t k = 0; k < repetitions; ++k)
        {
            int64_t x = 0;
            for (size_t g = 0; g < m; ++g)
            {
                glyphs[at + k * m + g] =
                    (litryn_typesetting_glyph){.glyph = (litryn_u32)wire[g].glyph,
                                               .x_offset = (int32_t)(x + wire[g].x_offset),
                                               .y_offset = (int32_t)wire[g].y_offset,
                                               .cluster = cluster};
                x += wire[g].x_advance;
            }
        }
        r->glyph_count += added;
        r->leader_start = first - pen;
        r->leader_width = width;
        r->leader_first = narrow(b, r->glyph_count - added);
        r->leader_glyphs = narrow(b, m);
        clusters[r->first_cluster].glyph_count =
            narrow(b, clusters[r->first_cluster].glyph_count + added);
        for (size_t i = ri + 1; i < b->result->runs.length; ++i)
        {
            runs[i].first_glyph += added;
        }
        for (size_t i = r->first_cluster + r->cluster_count; i < b->result->clusters.length; ++i)
        {
            clusters[i].first_glyph = narrow(b, clusters[i].first_glyph + added);
        }
    }
    litryn_vector_destroy(&shaped);
    return status;
}

/* Each tab of the line from its first run (LANGUAGE_12 §4): the distance from the pen, measured
 * from the line's content start, to the next stop; none for a tab ending its line. Stops fall every
 * four spaces of the tab's own font and size. Its advance is kept on its run, in layout units;
 * *added is their sum, which the line's width and the index's both lack. The pen counts the fixed
 * letter spacing before it, the line's last tracked cluster, `last`, taking none, and the desired
 * spacing before it (LANGUAGE_12 §6). */
static litryn_result tab_fold(builder *b, size_t first_run, litryn_layout_unit measure, size_t last,
                              litryn_layout_unit *added)
{
    *added = 0;
    litryn_layout_unit pen = 0;
    litryn_line_compose_run *runs = b->result->runs.data;
    for (size_t i = first_run; i < b->result->runs.length; ++i)
    {
        litryn_line_compose_run *r = &runs[i];
        if (!r->tab)
        {
            TRY(width_add(b, r, &pen));
            TRY(tracking_add(b, r, SIZE_MAX, last, &pen));
            continue;
        }
        litryn_layout_unit size;
        litryn_layout_unit space;
        TRY(litryn_layout_from_length(r->key.size, &size));
        TRY(litryn_layout_scale_advance(r->tab_space, size, r->units_per_em, &space));
        if (space < 0 || space > INT64_MAX / 4)
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_layout_unit advance = 0;
        unsigned index = LITRYN_TAB_STOP_COUNT;
        /* A tab ending its line takes no advance, as trailing spaces take none, and no leader. */
        if (i + 1 < b->result->runs.length)
        {
            litryn_layout_unit stop;
            unsigned align;
            if (!litryn_tab_stop_next(&r->tab_stops, space, measure, pen, &stop, &align, &index))
            {
                return LITRYN_ERROR_LIMIT;
            }
            /* The text after it, to the next tab or the line's end, for an end or centre stop. */
            litryn_layout_unit following = 0;
            bool point = false;
            for (size_t k = i + 1; align != LITRYN_TAB_ALIGN_START && !point &&
                                   k < b->result->runs.length && !runs[k].tab;
                 ++k)
            {
                if (align == LITRYN_TAB_ALIGN_DECIMAL)
                {
                    TRY(decimal_prefix(b, &runs[k], last, &following, &point));
                    continue;
                }
                TRY(width_add(b, &runs[k], &following));
                TRY(tracking_add(b, &runs[k], SIZE_MAX, last, &following));
            }
            advance = litryn_tab_advance(pen, stop, align, following);
        }
        r->tab_advance = advance;
        if (index < LITRYN_TAB_STOP_COUNT && advance > 0 && !b->measuring)
        {
            TRY(tab_leader(b, i, pen, advance, r->tab_stops.leader[index]));
            runs = b->result->runs.data;
            r = &runs[i];
        }
        if (pen > INT64_MAX - advance || *added > INT64_MAX - advance)
        {
            return LITRYN_ERROR_LIMIT;
        }
        pen += advance;
        *added += advance;
    }
    return LITRYN_OK;
}

static size_t scalar_at(const builder *b, size_t byte);

/* The first of a soft-wrapped line's suppressed suffix, as justification suppresses it: its
 * trailing ordinary original word spaces; the end for any other line. */
static size_t suppressed_suffix(const builder *b, size_t first, size_t end, bool soft)
{
    if (!soft)
    {
        return end;
    }
    const litryn_line_compose_cluster *clusters = b->result->clusters.data;
    const litryn_line_compose_mapping *mappings = b->result->mappings.data;
    const unsigned char *bytes = b->result->bytes.data;
    size_t k = end;
    /* The space a break inside inline maths ends its line with (justification suppresses it). */
    if (k > first &&
        ((const litryn_line_compose_run *)b->result->runs.data)[clusters[k - 1].run].math_gap)
    {
        return k - 1;
    }
    while (k > first)
    {
        const litryn_line_compose_cluster *c = &clusters[k - 1];
        if (c->display_length != 1 || bytes[c->display_start] != 0x20)
        {
            break;
        }
        bool generated = false;
        for (size_t m = c->first_mapping; m < c->first_mapping + c->mapping_count; ++m)
        {
            const litryn_line_compose_mapping *map = &mappings[m];
            if (map->display_start <= c->display_start &&
                map->display_start + map->display_length > c->display_start)
            {
                generated = map->origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL;
                break;
            }
        }
        const size_t at = scalar_at(b, c->logical_start);
        if (generated || at >= b->text.scalar_count ||
            b->text.scalars[at].logical_start != c->logical_start ||
            b->text.scalars[at].value != 0x20 ||
            b->text.scalars[at].kind != LITRYN_TEXT_ITEM_ORDINARY_SPACE)
        {
            break;
        }
        --k;
    }
    return k;
}

static litryn_result compose_line(builder *b, litryn_lineflow_line selection, bool transformed,
                                  litryn_layout_unit measure)
{
    b->line_paragraph = selection.paragraph;
    litryn_line_compose_line line = {.paragraph = selection.paragraph,
                                     .logical_start = selection.logical_start,
                                     .logical_length = selection.logical_length,
                                     .consumed_boundary = selection.consumed_boundary,
                                     .end = selection.end,
                                     .display_start = b->result->bytes.length,
                                     .max_inline_advance =
                                         measure ? measure : b->request->max_inline_advance,
                                     .first_run = b->result->runs.length,
                                     .first_mapping = b->result->mappings.length};
    size_t first_cluster = b->result->clusters.length;
    size_t start = line.logical_start;
    size_t end = start + line.logical_length;
    litryn_layout_unit expected = 0;
    litryn_layout_unit middle = 0;
    if (patch_present(&b->active))
    {
        if (patch_start(&b->active, 1) != start || patch_end(&b->active, 1) > end ||
            !patch_suffix_safe(&b->active, 1))
        {
            return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
        }
        TRY(copy_patch(b, &b->active, 1, &line.natural_advance));
        expected = patch_width(&b->active, 1);
        start = patch_end(&b->active, 1);
        ++b->report.work.prefix_lines;
    }
    size_t suffix = transformed ? patch_start(&b->pending, 0) : end;
    if (suffix < start)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
    }
    TRY(litryn_flow_width(b->engine, start, suffix, &middle));
    if (middle > INT64_MAX - expected)
    {
        return LITRYN_ERROR_LIMIT;
    }
    expected += middle;
    TRY(copy_initial(b, start, suffix, &line.natural_advance));
    if (transformed)
    {
        litryn_layout_unit width = patch_width(&b->pending, 0);
        if (width > INT64_MAX - expected)
        {
            return LITRYN_ERROR_LIMIT;
        }
        expected += width;
        TRY(copy_patch(b, &b->pending, 0, &line.natural_advance));
    }
    /* The fixed letter spacing and desired spacing (LANGUAGE_12 §6) and the tabs' advances, which
     * neither sum has yet: one fold over the line's runs gives both. */
    litryn_layout_unit tracking = 0;
    size_t last = SIZE_MAX;
    const litryn_line_compose_view building = building_view(b);
    TRY(litryn_fixed_tracking_line(&building, line.first_run,
                                   b->result->runs.length - line.first_run, &tracking, &last));
    b->desired_end = b->result->clusters.length;
    b->desired_suppressed = suppressed_suffix(b, first_cluster, b->desired_end,
                                              selection.end == LITRYN_LINEFLOW_SOFT_WRAP);
    TRY(litryn_desired_line(&building, first_cluster, b->desired_end, b->desired_suppressed,
                            &line.desired_advance));
    if ((line.desired_advance > 0 && tracking > INT64_MAX - line.desired_advance) ||
        (line.desired_advance < 0 && tracking < INT64_MIN - line.desired_advance))
    {
        return LITRYN_ERROR_LIMIT;
    }
    tracking += line.desired_advance;
    litryn_layout_unit tabs = 0;
    TRY(tab_fold(b, line.first_run, line.max_inline_advance, last, &tabs));
    if (expected > INT64_MAX - tabs || line.natural_advance > INT64_MAX - tabs)
    {
        return LITRYN_ERROR_LIMIT;
    }
    expected += tabs;
    line.natural_advance += tabs;
    if ((tracking > 0 &&
         (expected > INT64_MAX - tracking || line.natural_advance > INT64_MAX - tracking)) ||
        (tracking < 0 &&
         (expected < INT64_MIN - tracking || line.natural_advance < INT64_MIN - tracking)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    expected += tracking;
    line.natural_advance += tracking;
    if (expected != line.natural_advance)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    line.overfull = line.natural_advance > line.max_inline_advance;
    line.display_length = b->result->bytes.length - line.display_start;
    line.mapping_count = b->result->mappings.length - line.first_mapping;
    TRY(final_bidi(b, &line, first_cluster));
    TRY(litryn_vector_append(&b->result->lines, &line, 1));
    ++b->report.work.lines;
    if (line.overfull)
    {
        ++b->report.work.overfull;
    }
    if (!b->borrowed_active)
    {
        patch_destroy(&b->active);
    }
    b->active = (patch_state){0};
    b->borrowed_active = false;
    if (transformed)
    {
        b->active = b->pending;
        b->pending = (patch_state){0};
        size_t bytes = patch_bytes(&b->active, 1);
        size_t count = b->active.reconstruction ? b->active.r.patches[1].cluster_count
                                                : b->active.d.patches[1].cluster_count;
        if (bytes > b->report.work.peak_active_bytes)
        {
            b->report.work.peak_active_bytes = bytes;
        }
        if (count > b->report.work.peak_active_clusters)
        {
            b->report.work.peak_active_clusters = count;
        }
    }
    return LITRYN_OK;
}

static size_t scalar_at(const builder *b, size_t byte)
{
    size_t lo = 0;
    size_t hi = b->text.scalar_count;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        if (b->text.scalars[mid].logical_start < byte)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

static litryn_result selected_line(builder *b, const litryn_line_plan_line *p,
                                   litryn_layout_unit continuation_measure)
{
    if (p->paragraph >= b->breaks.paragraph_count || p->continuation || p->measure < 0 ||
        continuation_measure < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_linebreak_paragraph *paragraph = &b->breaks.paragraphs[p->paragraph];
    size_t end = paragraph->logical_start + paragraph->logical_length;
    if (p->logical_start < paragraph->logical_start || p->visible_end < p->logical_start ||
        p->consumed_boundary < p->visible_end || p->consumed_boundary > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->report.paragraph = p->paragraph;
    b->report.line_start = p->logical_start;
    b->report.boundary = p->consumed_boundary;
    b->selected = p;
    bool transformed = false, terminal = false, separator = false;
    litryn_flow_selection selection = {.boundary = p->consumed_boundary};
    if (p->source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY)
    {
        if (p->source_index < paragraph->first_opportunity ||
            p->source_index - paragraph->first_opportunity >= paragraph->opportunity_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_linebreak_opportunity *o = &b->breaks.opportunities[p->source_index];
        litryn_lineflow_end reason = o->hard_break         ? LITRYN_LINEFLOW_HARD_BREAK
                                     : o->separator_length ? LITRYN_LINEFLOW_UNICODE_FORCED_BREAK
                                     : o->terminal         ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                           : LITRYN_LINEFLOW_SOFT_WRAP;
        if (o->logical_boundary != p->consumed_boundary ||
            p->visible_end != (o->separator_length ? o->separator_start : o->logical_boundary) ||
            p->end != reason)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t si = scalar_at(b, o->logical_boundary);
        bool shy = si > 0 && b->text.scalars[si - 1].value == 0xad &&
                   b->text.scalars[si - 1].logical_start >= p->logical_start;
        transformed = shy || o->safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE;
        selection.reason = shy ? LITRYN_LINEFLOW_SOFT_HYPHEN : LITRYN_LINEFLOW_UNSAFE_SHAPING;
        terminal = o->terminal;
        separator = o->separator_length != 0;
    }
    else if (p->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
    {
        if (p->end != LITRYN_LINEFLOW_SOFT_WRAP || p->visible_end != p->consumed_boundary ||
            p->consumed_boundary <= p->logical_start || p->consumed_boundary >= end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        transformed = true;
        selection.reason = LITRYN_LINEFLOW_SOFT_HYPHEN;
    }
    else
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t floor = patch_present(&b->active) ? patch_end(&b->active, 1) : p->logical_start;
    if (floor > p->visible_end)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
    }
    if (transformed)
    {
        TRY(reconstruct(b, &selection, p->logical_start, floor));
    }
    else
    {
        ++b->report.work.safe_selections;
    }
    litryn_lineflow_line line = {.paragraph = p->paragraph,
                                 .logical_start = p->logical_start,
                                 .logical_length = p->visible_end - p->logical_start,
                                 .consumed_boundary = p->consumed_boundary,
                                 .end = p->end};
    TRY(compose_line(b, line, transformed, p->measure));
    if (terminal && (separator || (patch_present(&b->active) && patch_bytes(&b->active, 1))))
    {
        line = (litryn_lineflow_line){.paragraph = p->paragraph,
                                      .logical_start = p->consumed_boundary,
                                      .consumed_boundary = p->consumed_boundary,
                                      .end = LITRYN_LINEFLOW_PARAGRAPH_END};
        TRY(compose_line(b, line, false, continuation_measure));
    }
    if (terminal)
    {
        patch_destroy(&b->active);
    }
    b->selected = NULL;
    return LITRYN_OK;
}

static litryn_result build_paragraph(builder *, size_t);

/* This composition's array lengths as the next paragraph starts, and that paragraph's logical
 * start: its paragraph_base. */
static paragraph_base base_now(const builder *b, size_t logical)
{
    const litryn_line_compose_result *r = b->result;
    return (paragraph_base){.bytes = r->bytes.length,
                            .lines = r->lines.length,
                            .mappings = r->mappings.length,
                            .fragments = r->runs.length,
                            .runs = b->final_runs.length,
                            .glyphs = r->glyphs.length,
                            .clusters = r->clusters.length,
                            .bidi = r->bidi.length,
                            .visual = r->visual.length,
                            .logical = logical};
}

/* Earlier composition paragraph q as input paragraph pi: its plan lines (from *at) must be q's
 * lines in count, extent and end, relative to their paragraphs; then every record of q is appended
 * with each index moved from q's base to this composition's and each logical offset from q's start
 * to pi's. Shaping runs are numbered on as composing pi would number them. */
/* Earlier paragraph q's lines must be the plan's for input paragraph pi from `at`, relative to
 * their paragraphs; *count is their number. */
static litryn_result lines_match(const builder *b, const litryn_line_compose_result *o,
                                 const litryn_line_plan *plan, size_t at, size_t pi, size_t q,
                                 size_t *count_out)
{
    const paragraph_base *bases = o->bases.data;
    if (q + 1 >= o->bases.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const paragraph_base from = bases[q];
    const paragraph_base to = bases[q + 1];
    const size_t start = b->breaks.paragraphs[pi].logical_start;
    if (to.bytes < from.bytes || to.lines < from.lines || to.mappings < from.mappings ||
        to.fragments < from.fragments || to.runs < from.runs || to.glyphs < from.glyphs ||
        to.clusters < from.clusters || to.bidi < from.bidi || to.visual < from.visual ||
        to.bytes > o->bytes.length || to.lines > o->lines.length ||
        to.mappings > o->mappings.length || to.runs > o->runs.length ||
        to.glyphs > o->glyphs.length || to.clusters > o->clusters.length ||
        to.bidi > o->bidi.length || to.visual > o->visual.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t count = to.lines - from.lines;
    const litryn_line_compose_line *was =
        (const litryn_line_compose_line *)o->lines.data + from.lines;
    if (count > plan->line_count - at ||
        (at + count < plan->line_count && plan->lines[at + count].paragraph == pi))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_line_plan_line *l = &plan->lines[at + k];
        const litryn_line_compose_line *x = &was[k];
        if (l->paragraph != pi || l->logical_start < start || x->logical_start < from.logical ||
            l->consumed_boundary < start || x->consumed_boundary < from.logical ||
            l->logical_start - start != x->logical_start - from.logical ||
            l->consumed_boundary - start != x->consumed_boundary - from.logical ||
            l->end != x->end ||
            x->max_inline_advance != (l->measure ? l->measure : b->request->max_inline_advance))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    *count_out = count;
    return LITRYN_OK;
}

static litryn_result copy_paragraph(builder *b, const litryn_line_plan *plan, size_t *at, size_t pi,
                                    size_t q)
{
    const litryn_line_compose_result *o = b->request->reuse->previous;
    const paragraph_base *bases = o->bases.data;
    if (q + 1 >= o->bases.length || patch_present(&b->active) || patch_present(&b->pending))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t matched = 0;
    TRY(lines_match(b, o, plan, *at, pi, q, &matched));
    const paragraph_base from = bases[q];
    const paragraph_base to = bases[q + 1];
    const size_t start = b->breaks.paragraphs[pi].logical_start;
    const paragraph_base now = base_now(b, start);
    if (to.bytes < from.bytes || to.lines < from.lines || to.mappings < from.mappings ||
        to.fragments < from.fragments || to.runs < from.runs || to.glyphs < from.glyphs ||
        to.clusters < from.clusters || to.bidi < from.bidi || to.visual < from.visual ||
        to.bytes > o->bytes.length || to.lines > o->lines.length ||
        to.mappings > o->mappings.length || to.runs > o->runs.length ||
        to.glyphs > o->glyphs.length || to.clusters > o->clusters.length ||
        to.bidi > o->bidi.length || to.visual > o->visual.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t count = to.lines - from.lines;
    const litryn_line_compose_line *was =
        (const litryn_line_compose_line *)o->lines.data + from.lines;
    if (count > plan->line_count - *at ||
        (*at + count < plan->line_count && plan->lines[*at + count].paragraph == pi))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_line_plan_line *l = &plan->lines[*at + k];
        const litryn_line_compose_line *x = &was[k];
        if (l->paragraph != pi || l->logical_start < start || x->logical_start < from.logical ||
            l->consumed_boundary < start || x->consumed_boundary < from.logical ||
            l->logical_start - start != x->logical_start - from.logical ||
            l->consumed_boundary - start != x->consumed_boundary - from.logical ||
            l->end != x->end ||
            x->max_inline_advance != (l->measure ? l->measure : b->request->max_inline_advance))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
#define MOVE(value, field) ((value) - from.field + now.field)
/* Each array's slice is appended at once, then rebased in place. */
#define SLICE(into, from_items, first, last, T, out) \
    do \
    { \
        const size_t base_ = (into)->length; \
        TRY(litryn_vector_append((into), (const T *)(from_items) + (first), (last) - (first))); \
        (out) = (T *)(into)->data + base_; \
    } while (0)
    TRY(litryn_vector_append(&b->result->bytes, (const unsigned char *)o->bytes.data + from.bytes,
                             to.bytes - from.bytes));
    litryn_line_compose_line *lines;
    SLICE(&b->result->lines, o->lines.data, from.lines, to.lines, litryn_line_compose_line, lines);
    for (size_t k = 0; k < count; ++k)
    {
        litryn_line_compose_line *x = &lines[k];
        x->paragraph = pi;
        x->logical_start = MOVE(x->logical_start, logical);
        x->consumed_boundary = MOVE(x->consumed_boundary, logical);
        x->display_start = MOVE(x->display_start, bytes);
        x->first_run = MOVE(x->first_run, runs);
        x->first_mapping = MOVE(x->first_mapping, mappings);
        x->first_bidi_run = MOVE(x->first_bidi_run, bidi);
        x->first_visual_cluster = MOVE(x->first_visual_cluster, visual);
    }
    litryn_line_compose_mapping *maps;
    SLICE(&b->result->mappings, o->mappings.data, from.mappings, to.mappings,
          litryn_line_compose_mapping, maps);
    for (size_t i = 0; i < to.mappings - from.mappings; ++i)
    {
        litryn_line_compose_mapping *x = &maps[i];
        x->line = MOVE(x->line, lines);
        x->display_start = MOVE(x->display_start, bytes);
        x->logical_start = MOVE(x->logical_start, logical);
    }
    litryn_line_compose_run *runs;
    SLICE(&b->final_runs, o->runs.data, from.runs, to.runs, litryn_line_compose_run, runs);
    for (size_t i = 0; i < to.runs - from.runs; ++i)
    {
        litryn_line_compose_run *x = &runs[i];
        x->line = MOVE(x->line, lines);
        x->display_start = MOVE(x->display_start, bytes);
        x->first_glyph = MOVE(x->first_glyph, glyphs);
        x->first_cluster = MOVE(x->first_cluster, clusters);
        x->measurement_fragment = MOVE(x->measurement_fragment, fragments);
    }
    /* The shaping runs composing pi would have made: only their count is ever read again. */
    const size_t fragments = to.fragments - from.fragments;
    if (fragments)
    {
        TRY(litryn_vector_reserve(&b->result->runs, b->result->runs.length + fragments));
        memset((litryn_line_compose_run *)b->result->runs.data + b->result->runs.length, 0,
               fragments * sizeof(litryn_line_compose_run));
        b->result->runs.length += fragments;
    }
    litryn_typesetting_glyph *glyphs;
    SLICE(&b->result->glyphs, o->glyphs.data, from.glyphs, to.glyphs, litryn_typesetting_glyph,
          glyphs);
    for (size_t i = 0; i < to.glyphs - from.glyphs; ++i)
    {
        glyphs[i].cluster = narrow(b, MOVE((size_t)glyphs[i].cluster, clusters));
    }
    litryn_line_compose_cluster *clusters;
    SLICE(&b->result->clusters, o->clusters.data, from.clusters, to.clusters,
          litryn_line_compose_cluster, clusters);
    for (size_t i = 0; i < to.clusters - from.clusters; ++i)
    {
        litryn_line_compose_cluster *x = &clusters[i];
        x->run = narrow(b, MOVE((size_t)x->run, runs));
        x->display_start = MOVE(x->display_start, bytes);
        x->logical_start = MOVE(x->logical_start, logical);
        x->first_glyph = narrow(b, MOVE((size_t)x->first_glyph, glyphs));
        x->first_mapping = narrow(b, MOVE((size_t)x->first_mapping, mappings));
        if (x->bidi_run != LITRYN_LINE_COMPOSE_NONE)
        {
            x->bidi_run = narrow(b, MOVE((size_t)x->bidi_run, bidi));
        }
    }
    litryn_line_compose_bidi_run *bidi;
    SLICE(&b->result->bidi, o->bidi.data, from.bidi, to.bidi, litryn_line_compose_bidi_run, bidi);
    for (size_t i = 0; i < to.bidi - from.bidi; ++i)
    {
        litryn_line_compose_bidi_run *x = &bidi[i];
        x->line = MOVE(x->line, lines);
        x->logical_start = MOVE(x->logical_start, logical);
        x->first_visual_cluster = MOVE(x->first_visual_cluster, visual);
    }
    litryn_line_compose_visual_cluster *visual;
    SLICE(&b->result->visual, o->visual.data, from.visual, to.visual,
          litryn_line_compose_visual_cluster, visual);
    for (size_t i = 0; i < to.visual - from.visual; ++i)
    {
        visual[i].cluster = narrow(b, MOVE((size_t)visual[i].cluster, clusters));
    }
#undef SLICE
#undef MOVE
    const litryn_lineflow_paragraph record = {
        .input_paragraph = pi, .first_line = now.lines, .line_count = count};
    TRY(litryn_vector_append(&b->result->paragraphs, &record, 1));
    *at += count;
    b->report.work.lines += count;
    ++b->report.work.paragraphs;
    ++b->report.work.copied_paragraphs;
    return LITRYN_OK;
}

static litryn_result room(litryn_vector *v, size_t length)
{
    /* A little headroom, not doubling: the arrays hold the whole story. */
    return length <= v->capacity ? LITRYN_OK
                                 : litryn_vector_reserve_exact(v, length + length / 64 + 16);
}

/* into: [0, keep) stays, [from, length) moves to follow `middle`, copied in at `keep`. */
static void splice(litryn_vector *into, size_t keep, size_t from, const litryn_vector *middle)
{
    const size_t size = into->element_size;
    unsigned char *data = into->data;
    const size_t tail = into->length - from;
    if (tail != 0 && keep + middle->length != from)
    {
        memmove(data + (keep + middle->length) * size, data + from * size, tail * size);
    }
    if (middle->length != 0)
    {
        memcpy(data + keep * size, middle->data, middle->length * size);
    }
    into->length = keep + middle->length + tail;
}

static size_t total(size_t head, size_t middle, size_t end, size_t tail)
{
    return head + middle + (end - tail);
}

/* Paragraph `pi`'s records, already at their place, moved: every index by `d` (logical excepted)
 * and every logical offset by `logical`. Values wrap modulo their width and end in range. */
static void rebase(litryn_line_compose_result *r, size_t pi, paragraph_base from, paragraph_base to,
                   paragraph_base d, size_t logical, bool renumber)
{
#define ADD32(x, v) ((x) = (litryn_u32)((x) + (v)))
    litryn_line_compose_line *lines = r->lines.data;
    for (size_t i = from.lines + d.lines; i < to.lines + d.lines; ++i)
    {
        litryn_line_compose_line *x = &lines[i];
        if (renumber)
        {
            x->paragraph = pi;
        }
        x->logical_start += logical;
        x->consumed_boundary += logical;
        x->display_start += d.bytes;
        x->first_run += d.runs;
        x->first_mapping += d.mappings;
        x->first_bidi_run += d.bidi;
        x->first_visual_cluster += d.visual;
    }
    litryn_line_compose_mapping *maps = r->mappings.data;
    for (size_t i = from.mappings + d.mappings; i < to.mappings + d.mappings; ++i)
    {
        maps[i].line += d.lines;
        maps[i].display_start += d.bytes;
        maps[i].logical_start += logical;
    }
    litryn_line_compose_run *runs = r->runs.data;
    for (size_t i = from.runs + d.runs; i < to.runs + d.runs; ++i)
    {
        runs[i].line += d.lines;
        runs[i].display_start += d.bytes;
        runs[i].first_glyph += d.glyphs;
        runs[i].first_cluster += d.clusters;
        runs[i].measurement_fragment += d.fragments;
    }
    litryn_typesetting_glyph *glyphs = r->glyphs.data;
    for (size_t i = from.glyphs + d.glyphs; i < to.glyphs + d.glyphs; ++i)
    {
        ADD32(glyphs[i].cluster, d.clusters);
    }
    litryn_line_compose_cluster *clusters = r->clusters.data;
    for (size_t i = from.clusters + d.clusters; i < to.clusters + d.clusters; ++i)
    {
        litryn_line_compose_cluster *x = &clusters[i];
        ADD32(x->run, d.runs);
        x->display_start += d.bytes;
        x->logical_start += logical;
        ADD32(x->first_glyph, d.glyphs);
        ADD32(x->first_mapping, d.mappings);
        if (x->bidi_run != LITRYN_LINE_COMPOSE_NONE)
        {
            ADD32(x->bidi_run, d.bidi);
        }
    }
    litryn_line_compose_bidi_run *bidi = r->bidi.data;
    for (size_t i = from.bidi + d.bidi; i < to.bidi + d.bidi; ++i)
    {
        bidi[i].line += d.lines;
        bidi[i].logical_start += logical;
        bidi[i].first_visual_cluster += d.visual;
    }
    litryn_line_compose_visual_cluster *visual = r->visual.data;
    for (size_t i = from.visual + d.visual; i < to.visual + d.visual; ++i)
    {
        ADD32(visual[i].cluster, d.clusters);
    }
#undef ADD32
}

static paragraph_base shift(paragraph_base x, paragraph_base d, size_t logical)
{
    return (paragraph_base){x.bytes + d.bytes,       x.lines + d.lines,
                            x.mappings + d.mappings, x.fragments + d.fragments,
                            x.runs + d.runs,         x.glyphs + d.glyphs,
                            x.clusters + d.clusters, x.bidi + d.bidi,
                            x.visual + d.visual,     logical};
}

/* `o`'s first `front` and last `back` paragraphs stay, renumbered for this build's input; this
 * build's records, the paragraphs between composed from zero, go between them. Everything that
 * can fail is done before a record moves. Then `o` is the result, with one more reference. */
static litryn_result join(builder *b, litryn_line_compose_result *o, size_t front, size_t back)
{
    litryn_line_compose_result *t = b->result;
    const size_t was = o->bases.length - 1;
    const size_t now = b->breaks.paragraph_count;
    const paragraph_base *ob = o->bases.data;
    const paragraph_base head = ob[front];
    const paragraph_base tail = ob[was - back];
    const paragraph_base end = ob[was];
    const paragraph_base mid = ((const paragraph_base *)t->bases.data)[t->bases.length - 1];
    const size_t counts[] = {total(head.glyphs, mid.glyphs, end.glyphs, tail.glyphs),
                             total(head.clusters, mid.clusters, end.clusters, tail.clusters),
                             total(head.runs, mid.runs, end.runs, tail.runs),
                             total(head.mappings, mid.mappings, end.mappings, tail.mappings),
                             total(head.bidi, mid.bidi, end.bidi, tail.bidi)};
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i)
    {
        if (counts[i] >= LITRYN_LINE_COMPOSE_NONE)
        {
            return LITRYN_ERROR_LIMIT; /* The clusters' 32-bit indexes. */
        }
    }
    if (o->paragraphs.length != was || t->paragraphs.length != now - front - back ||
        t->bases.length != now - front - back + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(room(&o->bytes, total(head.bytes, mid.bytes, end.bytes, tail.bytes)));
    TRY(room(&o->lines, total(head.lines, mid.lines, end.lines, tail.lines)));
    TRY(room(&o->mappings, counts[3]));
    TRY(room(&o->runs, counts[2]));
    TRY(room(&o->glyphs, counts[0]));
    TRY(room(&o->clusters, counts[1]));
    TRY(room(&o->bidi, counts[4]));
    TRY(room(&o->visual, total(head.visual, mid.visual, end.visual, tail.visual)));
    TRY(room(&o->paragraphs, now));
    TRY(room(&o->bases, now + 1));
    /* Nothing fails from here. */
    const litryn_u64 patched = o->patch.stamp;
    splice(&o->bytes, head.bytes, tail.bytes, &t->bytes);
    splice(&o->lines, head.lines, tail.lines, &t->lines);
    splice(&o->mappings, head.mappings, tail.mappings, &t->mappings);
    splice(&o->runs, head.runs, tail.runs, &t->runs);
    splice(&o->glyphs, head.glyphs, tail.glyphs, &t->glyphs);
    splice(&o->clusters, head.clusters, tail.clusters, &t->clusters);
    splice(&o->bidi, head.bidi, tail.bidi, &t->bidi);
    splice(&o->visual, head.visual, tail.visual, &t->visual);
    splice(&o->paragraphs, front, was - back, &t->paragraphs);
    /* Bases: the middle's (less its end), then the tail's and the end. */
    litryn_vector middle_bases = t->bases;
    --middle_bases.length;
    splice(&o->bases, front, was - back, &middle_bases);
    const paragraph_base zero = {0};
    const paragraph_base d = {head.bytes + mid.bytes - tail.bytes,
                              head.lines + mid.lines - tail.lines,
                              head.mappings + mid.mappings - tail.mappings,
                              head.fragments + mid.fragments - tail.fragments,
                              head.runs + mid.runs - tail.runs,
                              head.glyphs + mid.glyphs - tail.glyphs,
                              head.clusters + mid.clusters - tail.clusters,
                              head.bidi + mid.bidi - tail.bidi,
                              head.visual + mid.visual - tail.visual,
                              0};
    paragraph_base *bases = o->bases.data;
    litryn_lineflow_paragraph *records = o->paragraphs.data;
    bool front_logical = true;
    bool tail_logical = true;
    size_t tail_shift = 0;
    /* Front: in place; only a moved start changes it. */
    for (size_t pi = 0; pi < front; ++pi)
    {
        const size_t logical = b->breaks.paragraphs[pi].logical_start - bases[pi].logical;
        if (logical)
        {
            front_logical = false;
            rebase(o, pi, bases[pi], pi + 1 < front ? bases[pi + 1] : head, zero, logical, false);
            bases[pi].logical += logical;
        }
    }
    /* Middle: composed from zero, so every index moves by the head; logical offsets are right. */
    for (size_t pi = front; pi < now - back; ++pi)
    {
        const paragraph_base from = bases[pi];
        const paragraph_base to =
            pi + 1 < now - back ? bases[pi + 1] : mid; /* Still middle-relative. */
        rebase(o, pi, from, to, head, 0, false);
        records[pi].first_line += head.lines;
    }
    for (size_t pi = front; pi < now - back; ++pi)
    {
        bases[pi] = shift(bases[pi], head, bases[pi].logical);
    }
    /* Tail: moved by d, each paragraph's logical offsets by the change in its start. */
    for (size_t k = 0; k < back; ++k)
    {
        const size_t pi = now - back + k;
        const paragraph_base from = bases[pi]; /* Old values, at the new place. */
        const paragraph_base to = k + 1 < back ? bases[pi + 1] : end;
        const size_t logical = b->breaks.paragraphs[pi].logical_start - from.logical;
        tail_logical = tail_logical && (k == 0 || logical == tail_shift);
        tail_shift = logical;
        rebase(o, pi, from, to, d, logical, true);
        records[pi].input_paragraph = pi;
        records[pi].first_line += d.lines;
    }
    for (size_t k = 0; k < back; ++k)
    {
        const size_t pi = now - back + k;
        bases[pi] = shift(bases[pi], d, b->breaks.paragraphs[pi].logical_start);
    }
    bases[now] = shift(end, d, b->input.utf8_length);
    o->input = b->request->linebreak;
    const litryn_u64 stamp = b->request->stamp;
    o->patch = (litryn_line_compose_patch){.stamp = stamp};
    if (stamp && patched)
    {
        o->patch = (litryn_line_compose_patch){.stamp = stamp,
                                               .from = patched,
                                               .front_lines = head.lines,
                                               .front_logical = front_logical,
                                               .tail_from = tail.lines,
                                               .tail_to = head.lines + mid.lines,
                                               .lines = d.lines,
                                               .clusters = d.clusters,
                                               .glyphs = d.glyphs,
                                               .mappings = d.mappings,
                                               .bytes = d.bytes,
                                               .logical = back ? tail_shift : 0,
                                               .tail_logical = tail_logical};
    }
    b->joined = true;
    b->report.work.copied_paragraphs += front + back;
    b->report.work.paragraphs += front + back;
    b->report.work.lines += head.lines + (end.lines - tail.lines);
    litryn_line_compose_retain(o);
    litryn_line_compose_destroy(t);
    b->result = o;
    return LITRYN_OK;
}

static litryn_result build_plan(builder *b, const litryn_line_plan *plan, bool mixed)
{
    if (plan->linebreak != b->request->linebreak || (plan->line_count && !plan->lines))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->planned = true;
    const litryn_line_compose_reuse *reuse = b->request->reuse;
    /* The paragraphs a patch keeps: copied in order at the front and the back. */
    size_t front = 0;
    size_t back = 0;
    litryn_line_compose_result *kept = reuse && !mixed ? reuse->patch : NULL;
    if (kept && (kept != reuse->previous || kept->bases.length == 0 || !reuse->paragraphs ||
                 reuse->paragraph_count != b->breaks.paragraph_count))
    {
        kept = NULL;
    }
    if (kept)
    {
        const size_t was = kept->bases.length - 1;
        const size_t now = b->breaks.paragraph_count;
        while (front < now && front < was && reuse->paragraphs[front] == front)
        {
            ++front;
        }
        while (back < now - front && back < was - front &&
               reuse->paragraphs[now - 1 - back] == was - 1 - back)
        {
            ++back;
        }
        if (front + back == 0)
        {
            kept = NULL;
        }
    }
    /* Every paragraph is composed: about one byte, cluster and glyph out per one in, and a few
     * more per line for a hyphen or a replacement. Reserving that once spares growth copying
     * the arrays again and again (about 200 MB per composition at 440 pages); a capacity changes
     * no result, so an estimate that falls short only grows as before. A patch composes only the
     * paragraphs between those it keeps. */
    const size_t lines = plan->line_count;
    if (!kept && lines <= (SIZE_MAX - b->input.utf8_length) / 8 &&
        lines <= (SIZE_MAX - b->text.glyph_count) / 4 &&
        lines <= (SIZE_MAX - b->text.cluster_count) / 2)
    {
        TRY(litryn_vector_reserve_exact(&b->result->bytes, b->input.utf8_length + 8 * lines));
        TRY(litryn_vector_reserve_exact(&b->result->glyphs, b->text.glyph_count + 4 * lines));
        TRY(litryn_vector_reserve_exact(&b->result->clusters, b->text.cluster_count + 2 * lines));
        TRY(litryn_vector_reserve_exact(&b->result->lines, lines));
        TRY(litryn_vector_reserve_exact(&b->result->paragraphs, b->breaks.paragraph_count));
    }
    if (reuse && (mixed || !reuse->previous ||
                  reuse->paragraph_count != b->breaks.paragraph_count || !reuse->paragraphs))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_reserve_exact(&b->result->bases, b->breaks.paragraph_count + 1));
    size_t at = 0;
    const size_t now = b->breaks.paragraph_count;
    /* The kept paragraphs' plan lines must be theirs, as a copy's must. */
    for (size_t pi = 0; kept && pi < front; ++pi)
    {
        size_t count = 0;
        TRY(lines_match(b, kept, plan, at, pi, pi, &count));
        at += count;
    }
    for (size_t pi = front; pi < now - back; ++pi)
    {
        const paragraph_base base = base_now(b, b->breaks.paragraphs[pi].logical_start);
        TRY(litryn_vector_append(&b->result->bases, &base, 1));
        if (mixed && (at == plan->line_count || plan->lines[at].paragraph > pi))
        {
            b->planned = false;
            TRY(build_paragraph(b, pi));
            b->planned = true;
            continue;
        }
        if (reuse && reuse->paragraphs[pi] != SIZE_MAX)
        {
            TRY(copy_paragraph(b, plan, &at, pi, reuse->paragraphs[pi]));
            continue;
        }
        const litryn_linebreak_paragraph *p = &b->breaks.paragraphs[pi];
        size_t start = p->logical_start;
        size_t oi = p->first_opportunity;
        litryn_lineflow_paragraph record = {.input_paragraph = pi,
                                            .first_line = b->result->lines.length};
        bool finished = false;
        while (!finished)
        {
            if (at == plan->line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_line_plan_line *l = &plan->lines[at++];
            if (l->paragraph != pi || l->logical_start != start || l->continuation)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            while (oi < p->first_opportunity + p->opportunity_count &&
                   b->breaks.opportunities[oi].logical_boundary < l->consumed_boundary)
            {
                if (b->breaks.opportunities[oi].kind == LITRYN_LINEBREAK_MANDATORY)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                ++oi;
            }
            if (oi == p->first_opportunity + p->opportunity_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t before = b->result->lines.length;
            litryn_layout_unit following =
                at < plan->line_count && plan->lines[at].continuation ? plan->lines[at].measure : 0;
            TRY(selected_line(b, l, following));
            if (b->result->lines.length - before == 2)
            {
                if (at == plan->line_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                const litryn_line_plan_line *extra = &plan->lines[at++];
                if (!extra->continuation || extra->paragraph != pi ||
                    extra->logical_start != l->consumed_boundary ||
                    extra->visible_end != l->consumed_boundary ||
                    extra->consumed_boundary != l->consumed_boundary ||
                    extra->end != LITRYN_LINEFLOW_PARAGRAPH_END || extra->source != l->source ||
                    extra->source_index != l->source_index)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            finished = l->source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
                       b->breaks.opportunities[l->source_index].terminal;
            if (!finished && l->consumed_boundary <= start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            start = l->consumed_boundary;
            if (l->source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY)
            {
                oi = l->source_index + 1;
            }
            if (!finished && l->end != LITRYN_LINEFLOW_SOFT_WRAP)
            {
                patch_destroy(&b->active);
            }
        }
        record.line_count = b->result->lines.length - record.first_line;
        TRY(litryn_vector_append(&b->result->paragraphs, &record, 1));
        ++b->report.work.paragraphs;
    }
    if (kept && (patch_present(&b->active) || patch_present(&b->pending)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t pi = now - back; kept && pi < now; ++pi)
    {
        size_t count = 0;
        TRY(lines_match(b, kept, plan, at, pi, pi - now + kept->bases.length - 1, &count));
        at += count;
    }
    if (at != plan->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const paragraph_base end = base_now(b, b->input.utf8_length);
    TRY(litryn_vector_append(&b->result->bases, &end, 1));
    litryn_vector_destroy(&b->result->runs);
    b->result->runs = b->final_runs;
    b->final_runs = (litryn_vector){0};
    b->report.paragraph = b->report.line_start = b->report.boundary = SIZE_MAX;
    if (kept)
    {
        TRY(join(b, kept, front, back));
    }
    return LITRYN_OK;
}

static litryn_result build_paragraph(builder *b, size_t pi)
{
    const litryn_linebreak_paragraph *p = &b->breaks.paragraphs[pi];
    litryn_lineflow_paragraph record = {.input_paragraph = pi,
                                        .first_line = b->result->lines.length};
    size_t first = p->first_opportunity;
    size_t start = p->logical_start;
    b->report.paragraph = pi;
    for (size_t last = first; last < p->first_opportunity + p->opportunity_count; ++last)
    {
        const litryn_linebreak_opportunity *terminal = &b->breaks.opportunities[last];
        if (terminal->kind != LITRYN_LINEBREAK_MANDATORY)
        {
            continue;
        }
        TRY(litryn_flow_segment(b->engine, first, last));
        while (first <= last)
        {
            b->report.line_start = start;
            size_t prefix_end = patch_present(&b->active) ? patch_end(&b->active, 1) : start;
            litryn_layout_unit prefix_width =
                patch_present(&b->active) ? patch_width(&b->active, 1) : 0;
            while (first <= last && b->breaks.opportunities[first].logical_boundary < prefix_end)
            {
                if (b->breaks.opportunities[first].kind == LITRYN_LINEBREAK_MANDATORY)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                ++first;
            }
            if (first > last)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_flow_selection s;
            TRY(litryn_flow_select(b->engine, pi, start, first, last, prefix_end, prefix_width,
                                   &s));
            b->report.boundary = s.boundary;
            if (s.outcome == LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY)
            {
                return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
            }
            bool transformed = s.outcome == LITRYN_LINEFLOW_RESHAPE_REQUIRED;
            if (transformed)
            {
                TRY(reconstruct(b, &s, start, prefix_end));
                const litryn_linebreak_opportunity *o = &b->breaks.opportunities[s.opportunity];
                s.line = (litryn_lineflow_line){.paragraph = pi,
                                                .logical_start = start,
                                                .logical_length = s.boundary - start,
                                                .consumed_boundary = s.boundary,
                                                .end = o->terminal ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                                   : LITRYN_LINEFLOW_SOFT_WRAP};
            }
            else
            {
                ++b->report.work.safe_selections;
            }
            TRY(compose_line(b, s.line, transformed, 0));
            if (s.opportunity == last)
            {
                bool extra = terminal->terminal &&
                             (terminal->separator_length != 0 ||
                              (patch_present(&b->active) && patch_bytes(&b->active, 1) != 0));
                if (extra)
                {
                    litryn_lineflow_line empty = {.paragraph = pi,
                                                  .logical_start = terminal->logical_boundary,
                                                  .consumed_boundary = terminal->logical_boundary,
                                                  .end = LITRYN_LINEFLOW_PARAGRAPH_END};
                    TRY(compose_line(b, empty, false, 0));
                }
                patch_destroy(&b->active);
                start = terminal->logical_boundary;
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
    record.line_count = b->result->lines.length - record.first_line;
    TRY(litryn_vector_append(&b->result->paragraphs, &record, 1));
    ++b->report.work.paragraphs;
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    for (size_t pi = 0; pi < b->breaks.paragraph_count; ++pi)
    {
        TRY(build_paragraph(b, pi));
    }
    litryn_vector_destroy(&b->result->runs);
    b->result->runs = b->final_runs;
    b->final_runs = (litryn_vector){0};
    b->report.paragraph = b->report.line_start = b->report.boundary = SIZE_MAX;
    return LITRYN_OK;
}

static litryn_result initialize(builder *b, litryn_allocator allocator)
{
    TRY(litryn_linebreak_get(b->request->linebreak, &b->breaks));
    TRY(litryn_typesetting_get(b->breaks.typesetting, &b->text));
    TRY(litryn_text_itemization_get(b->text.itemization, &b->input));
    TRY(litryn_allocate(allocator, sizeof(*b->result), _Alignof(litryn_line_compose_result),
                        (void **)&b->result));
    *b->result = (litryn_line_compose_result){
        .allocator = allocator, .input = b->request->linebreak, .references = 1};
    TRY(litryn_vector_init(&b->result->bases, allocator, sizeof(paragraph_base),
                           _Alignof(paragraph_base)));
    litryn_vector *v[] = {&b->result->bytes,    &b->result->paragraphs, &b->result->lines,
                          &b->result->mappings, &b->result->runs,       &b->result->glyphs,
                          &b->result->clusters, &b->result->bidi,       &b->result->visual,
                          &b->bidi_scratch,     &b->final_runs};
    const size_t sizes[] = {1,
                            sizeof(litryn_lineflow_paragraph),
                            sizeof(litryn_line_compose_line),
                            sizeof(litryn_line_compose_mapping),
                            sizeof(litryn_line_compose_run),
                            sizeof(litryn_typesetting_glyph),
                            sizeof(litryn_line_compose_cluster),
                            sizeof(litryn_line_compose_bidi_run),
                            sizeof(litryn_line_compose_visual_cluster),
                            sizeof(litryn_lineflow_bidi_run),
                            sizeof(litryn_line_compose_run)};
    const size_t align[] = {1,
                            _Alignof(litryn_lineflow_paragraph),
                            _Alignof(litryn_line_compose_line),
                            _Alignof(litryn_line_compose_mapping),
                            _Alignof(litryn_line_compose_run),
                            _Alignof(litryn_typesetting_glyph),
                            _Alignof(litryn_line_compose_cluster),
                            _Alignof(litryn_line_compose_bidi_run),
                            _Alignof(litryn_line_compose_visual_cluster),
                            _Alignof(litryn_lineflow_bidi_run),
                            _Alignof(litryn_line_compose_run)};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < 11 && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(v[i], allocator, sizes[i], align[i]);
    }
    if (status == LITRYN_OK && b->request->engine)
    {
        b->engine = b->request->engine;
        b->borrowed_engine = true;
        status =
            litryn_flow_serves(b->engine, b->request->linebreak, b->request->max_inline_advance)
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else if (status == LITRYN_OK)
    {
        status = litryn_flow_create(allocator, b->request->linebreak,
                                    b->request->max_inline_advance, &b->engine);
    }
    return status;
}

static litryn_result build_internal(litryn_allocator allocator,
                                    const litryn_line_compose_request *request,
                                    const litryn_line_plan *plan, bool mixed,
                                    litryn_line_compose_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !out || !request->linebreak ||
        request->max_inline_advance <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder storage = {
        .request = request,
        .report = {.paragraph = SIZE_MAX, .line_start = SIZE_MAX, .boundary = SIZE_MAX}};
    builder *b = &storage;
    litryn_result status = initialize(b, allocator);
    if (status == LITRYN_OK)
    {
        status = plan ? build_plan(b, plan, mixed) : build(b);
    }
    if (status == LITRYN_OK && b->too_wide)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    patch_destroy(&b->active);
    patch_destroy(&b->pending);
    litryn_vector_destroy(&b->bidi_scratch);
    litryn_vector_destroy(&b->final_runs);
    if (b->engine && !b->borrowed_engine)
    {
        b->report.work.flow = litryn_flow_work(b->engine);
        litryn_flow_destroy(b->engine);
    }
    if (status != LITRYN_OK || b->report.outcome != LITRYN_LINE_COMPOSE_READY)
    {
        litryn_line_compose_destroy(b->result);
    }
    else
    {
        if (!b->joined)
        {
            b->result->patch = (litryn_line_compose_patch){.stamp = request->stamp};
        }
        b->report.result = b->result;
        b->report.work.runs = b->result->runs.length;
        b->report.work.glyphs = b->result->glyphs.length;
        b->report.work.clusters = b->result->clusters.length;
        b->report.work.mappings = b->result->mappings.length;
        b->report.work.display_bytes = b->result->bytes.length;
        b->report.work.visual_clusters = b->result->visual.length;
    }
    if (status == LITRYN_OK)
    {
        *out = b->report;
    }
    return status;
}

void litryn_line_compose_retain(litryn_line_compose_result *r)
{
    if (r)
    {
        ++r->references;
    }
}

bool litryn_line_compose_sole(const litryn_line_compose_result *r)
{
    return r && r->references == 1;
}

bool litryn_line_compose_same_allocator(const litryn_line_compose_result *r, litryn_allocator a)
{
    return r && r->allocator.user == a.user && r->allocator.allocate == a.allocate &&
           r->allocator.deallocate == a.deallocate;
}

void litryn_line_compose_destroy(litryn_line_compose_result *r)
{
    if (!r || --r->references)
    {
        return;
    }
    litryn_vector *v[] = {&r->bytes,  &r->paragraphs, &r->lines, &r->mappings, &r->runs,
                          &r->glyphs, &r->clusters,   &r->bidi,  &r->visual,   &r->bases};
    for (size_t i = 0; i < 10; ++i)
    {
        litryn_vector_destroy(v[i]);
    }
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_line_compose_result));
}

litryn_result litryn_line_compose_patch_get(const litryn_line_compose_result *r,
                                            litryn_line_compose_patch *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->patch;
    return LITRYN_OK;
}

litryn_result litryn_line_compose_get(const litryn_line_compose_result *r,
                                      litryn_line_compose_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_line_compose_view){.linebreak = r->input,
                                      .display_utf8 = r->bytes.data,
                                      .display_length = r->bytes.length,
                                      .paragraphs = r->paragraphs.data,
                                      .paragraph_count = r->paragraphs.length,
                                      .lines = r->lines.data,
                                      .line_count = r->lines.length,
                                      .mappings = r->mappings.data,
                                      .mapping_count = r->mappings.length,
                                      .runs = r->runs.data,
                                      .run_count = r->runs.length,
                                      .glyphs = r->glyphs.data,
                                      .glyph_count = r->glyphs.length,
                                      .clusters = r->clusters.data,
                                      .cluster_count = r->clusters.length,
                                      .bidi_runs = r->bidi.data,
                                      .bidi_run_count = r->bidi.length,
                                      .visual_clusters = r->visual.data,
                                      .visual_cluster_count = r->visual.length};
    return LITRYN_OK;
}

struct litryn_compose_prefix
{
    size_t references;
    litryn_allocator allocator;
    patch_state patch;
    litryn_vector signature, fragments;
    size_t left_fragments;
    bool measured, clusters_indexed;
    bool original_checked, original_equivalent;
    litryn_vector clusters;
    litryn_compose_cluster_view cluster_views[2];
    unsigned char base_level;
    litryn_compose_prefix_facts facts;
};

struct litryn_compose_evaluator
{
    litryn_allocator allocator;
    litryn_line_compose_request request;
    builder b;
};

static void prefix_facts(litryn_compose_prefix *p, const builder *b, size_t paragraph,
                         bool prepared)
{
    p->base_level = b->text.paragraphs[paragraph].base_level;
    const patch_state *patch = &p->patch;
    litryn_compose_prefix_facts f = {
        .origin = patch->reconstruction ? LITRYN_COMPOSE_PREFIX_RECONSTRUCTION
                  : prepared            ? LITRYN_COMPOSE_PREFIX_PREPARED_DISCRETIONARY
                                        : LITRYN_COMPOSE_PREFIX_EXACT_DISCRETIONARY,
        .paragraph = paragraph,
        .logical_start = patch_start(patch, 1),
        .logical_end = patch_end(patch, 1),
        .natural_advance = patch_width(patch, 1),
        .suffix_safe = patch_suffix_safe(patch, 1)};
    if (patch->discretionary)
    {
        const litryn_line_discretionary_view *v = &patch->d;
        const litryn_line_discretionary_patch *r = &v->patches[1];
        f.run_count = r->run_count;
        f.cluster_count = r->cluster_count;
        f.visible = r->display_length && r->cluster_count && r->run_count;
        for (size_t i = 0; i < r->display_length; ++i)
        {
            f.spacing |= v->display_utf8[r->display_start + i] == 0x20;
        }
        unsigned char base = b->text.paragraphs[paragraph].base_level;
        f.bidi = true;
        for (size_t i = scalar_at(b, f.logical_start);
             i < b->text.scalar_count && b->text.scalars[i].logical_start < f.logical_end; ++i)
        {
            f.bidi &= b->text.scalars[i].level == base;
        }
        for (size_t i = 0; i < r->run_count; ++i)
        {
            f.bidi &= v->runs[r->first_run + i].level == base;
        }
        /* These mapping bounds, constant base level and AFTER insertion affinity
         * put every kept cluster wholly within the first final logical bidi run.
         * The candidate must extend beyond physical start; empty logical lines
         * and anchors at the suffix edge are conservatively exact. */
        f.topology = true;
        for (size_t i = 0; i < r->mapping_count; ++i)
        {
            const litryn_line_discretionary_mapping *m = &v->mappings[r->first_mapping + i];
            f.topology &= m->logical_start >= f.logical_start &&
                          m->logical_start <= f.logical_end &&
                          m->logical_length <= f.logical_end - m->logical_start;
            if (m->display_length && !m->logical_length && m->logical_start == f.logical_end &&
                f.logical_end != f.logical_start)
            {
                f.topology = false;
            }
        }
        for (size_t i = 0; i < r->cluster_count; ++i)
        {
            f.topology &= v->clusters[r->first_cluster + i].mapping_count != 0;
        }
    }
    f.compact = prepared && f.visible && !f.spacing && f.bidi && f.topology && f.suffix_safe;
    if (patch_tracking(b, patch, 1, &f.tracking) != LITRYN_OK)
    {
        /* No amount (a size the layout cannot hold, refused where it is measured): lines that
         * start with this patch compose exactly. */
        f.tracking = (litryn_fixed_tracking_span){0};
        f.compact = f.visible = false;
    }
    p->facts = f;
}

void litryn_compose_prefix_get_facts(const litryn_compose_prefix *p,
                                     litryn_compose_prefix_facts *out)
{
    *out = p->facts;
}

/* A reconstructed or unchanged discretionary RIGHT keeps ORIGINAL bytes and one
 * measurement fragment. Reuse requires exact original glyph/cluster geometry. Splice flags
 * remain those of the retained patch; no future floor is changed by this proof. */
void litryn_compose_prefix_original(litryn_compose_evaluator *e, litryn_compose_prefix *p,
                                    bool *out, size_t *visits)
{
    *visits = 0;
    if (p->original_checked)
    {
        *out = p->original_equivalent;
        return;
    }
    p->original_checked = true;
    *out = false;
    if (!p->facts.suffix_safe)
    {
        return;
    }
    if ((p->patch.reconstruction && (!p->patch.r.patches || p->patch.r.patch_count != 2)) ||
        (!p->patch.reconstruction &&
         (!p->patch.discretionary || !p->patch.d.patches || p->patch.d.patch_count != 2)))
    {
        return;
    }
    const litryn_typesetting_view *text = &e->b.text;
    const litryn_line_reconstruct_patch *r =
        p->patch.reconstruction ? &p->patch.r.patches[1] : NULL;
    const litryn_line_discretionary_patch *d = r ? NULL : &p->patch.d.patches[1];
    size_t run_index = r ? r->original_run : d->original_run;
    size_t cluster_count = r ? r->cluster_count : d->cluster_count;
    const litryn_typesetting_run *run = &text->runs[run_index];
    litryn_u32 upem = r ? r->units_per_em : 0;
    if (d)
    {
        if (d->run_count != 1 || d->mapping_count != 1 || d->logical_length != d->display_length)
        {
            return;
        }
        const litryn_line_discretionary_mapping *m = &p->patch.d.mappings[d->first_mapping];
        if (m->origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL ||
            m->logical_start != d->logical_start || m->logical_length != d->logical_length ||
            m->display_start != d->display_start || m->display_length != d->display_length)
        {
            return;
        }
        const litryn_line_discretionary_run *dr = &p->patch.d.runs[d->first_run];
        upem = dr->units_per_em;
        if (dr->face.value != run->face.value || dr->level != run->level ||
            dr->direction != run->direction)
        {
            return;
        }
        *visits += d->display_length;
        if (memcmp(p->patch.d.display_utf8 + d->display_start, e->b.input.utf8 + d->logical_start,
                   d->display_length))
        {
            return;
        }
    }
    if (p->facts.logical_start == p->facts.logical_end || !cluster_count ||
        upem != run->units_per_em || run->level != p->base_level ||
        !litryn_flow_cluster_boundary(e->b.engine, p->facts.logical_start) ||
        !litryn_flow_cluster_boundary(e->b.engine, p->facts.logical_end))
    {
        return;
    }
    size_t first = litryn_flow_cluster_lower(e->b.engine, p->facts.logical_start);
    size_t after = litryn_flow_cluster_lower(e->b.engine, p->facts.logical_end);
    if (after - first != cluster_count || e->b.input.utf8[p->facts.logical_end - 1] == ' ')
    {
        return;
    }
    for (size_t i = 0; i < cluster_count; ++i)
    {
        const litryn_typesetting_cluster *a = &text->clusters[first + i];
        litryn_typesetting_cluster other;
        const litryn_typesetting_glyph *glyphs;
        if (r)
        {
            other = p->patch.r.clusters[r->first_cluster + i];
            glyphs = p->patch.r.glyphs;
        }
        else
        {
            const litryn_line_discretionary_cluster *dc =
                &p->patch.d.clusters[d->first_cluster + i];
            /* A patch's own cluster in the shaping record's form: positions within the story's
             * bytes and the patch's glyphs, both below the 32 bits shaping checked. */
            other = (litryn_typesetting_cluster){
                .logical_start =
                    (litryn_u32)(d->logical_start + dc->display_start - d->display_start),
                .logical_length = (litryn_u32)dc->display_length,
                .first_glyph = (litryn_u32)dc->first_glyph,
                .glyph_count = (litryn_u32)dc->glyph_count};
            glyphs = p->patch.d.glyphs;
        }
        ++*visits;
        if (a->run != run_index || a->logical_start != other.logical_start ||
            a->logical_length != other.logical_length || a->glyph_count != other.glyph_count)
        {
            return;
        }
        for (size_t j = 0; j < a->glyph_count; ++j)
        {
            ++*visits;
            const litryn_typesetting_glyph *ag = &text->glyphs[a->first_glyph + j];
            const litryn_typesetting_glyph *zg = &glyphs[other.first_glyph + j];
            if (ag->glyph != zg->glyph || ag->x_advance != zg->x_advance ||
                ag->y_advance != zg->y_advance || ag->x_offset != zg->x_offset ||
                ag->y_offset != zg->y_offset)
            {
                return;
            }
        }
    }
    for (size_t i = scalar_at(&e->b, p->facts.logical_start);
         i < text->scalar_count && text->scalars[i].logical_start < p->facts.logical_end; ++i)
    {
        ++*visits;
        if (text->scalars[i].level != p->base_level)
        {
            return;
        }
    }
    p->original_equivalent = *out = true;
}

#define VALUE(value) \
    do \
    { \
        litryn_u64 value_ = (litryn_u64)(value); \
        litryn_result status_ = litryn_vector_append(&p->signature, &value_, 1); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result prefix_signature(litryn_compose_prefix *p)
{
    const patch_state *s = &p->patch;
    VALUE(s->reconstruction != NULL);
    VALUE(patch_start(s, 1));
    VALUE(patch_end(s, 1));
    VALUE(patch_width(s, 1));
    VALUE(patch_prefix_safe(s, 1));
    VALUE(patch_suffix_safe(s, 1));
    const litryn_typesetting_glyph *glyphs;
    size_t first;
    size_t count;
    size_t cluster_base;
    if (s->reconstruction)
    {
        const litryn_line_reconstruct_patch *x = &s->r.patches[1];
        VALUE(x->original_run);
        VALUE(x->units_per_em);
        VALUE(x->capabilities);
        VALUE(x->cluster_count);
        first = x->first_glyph;
        count = x->glyph_count;
        cluster_base = x->first_cluster;
        glyphs = s->r.glyphs;
        for (size_t i = 0; i < x->cluster_count; ++i)
        {
            const litryn_typesetting_cluster *c = &s->r.clusters[cluster_base + i];
            VALUE(c->logical_start);
            VALUE(c->logical_length);
            VALUE(c->first_glyph - first);
            VALUE(c->glyph_count);
            VALUE(c->flags);
        }
    }
    else
    {
        const litryn_line_discretionary_patch *x = &s->d.patches[1];
        VALUE(x->original_run);
        VALUE(x->display_length);
        for (size_t i = 0; i < x->display_length; ++i)
        {
            VALUE(s->d.display_utf8[x->display_start + i]);
        }
        VALUE(x->mapping_count);
        for (size_t i = 0; i < x->mapping_count; ++i)
        {
            const litryn_line_discretionary_mapping *m = &s->d.mappings[x->first_mapping + i];
            VALUE(m->display_start - x->display_start);
            VALUE(m->display_length);
            VALUE(m->origin);
            VALUE(m->logical_start);
            VALUE(m->logical_length);
        }
        first = x->run_count ? s->d.runs[x->first_run].first_glyph : 0;
        count = 0;
        cluster_base = x->first_cluster;
        glyphs = s->d.glyphs;
        VALUE(x->run_count);
        for (size_t i = 0; i < x->run_count; ++i)
        {
            const litryn_line_discretionary_run *r = &s->d.runs[x->first_run + i];
            VALUE(r->display_start - x->display_start);
            VALUE(r->display_length);
            VALUE(r->key.family.offset);
            VALUE(r->key.family.length);
            VALUE(r->key.language.offset);
            VALUE(r->key.language.length);
            VALUE(r->key.features_on);
            VALUE(r->key.features_off);
            VALUE(r->key.tracking.numerator);
            VALUE(r->key.tracking.denominator);
            VALUE(r->key.tracking.negative);
            VALUE(r->key.position);
            VALUE(r->key.shift.numerator);
            VALUE(r->key.shift.denominator);
            VALUE(r->key.shift.negative);
            VALUE(r->key.size.absolute.numerator);
            VALUE(r->key.size.absolute.denominator);
            VALUE(r->key.size.absolute.negative);
            VALUE(r->key.size.em.numerator);
            VALUE(r->key.size.em.denominator);
            VALUE(r->key.size.em.negative);
            VALUE(r->key.weight);
            VALUE(r->key.style);
            VALUE(r->face.value);
            VALUE(r->level);
            VALUE(r->direction);
            for (size_t j = 0; j < 4; ++j)
            {
                VALUE(r->script.tag[j]);
            }
            VALUE(r->units_per_em);
            VALUE(r->capabilities);
            VALUE(r->first_glyph - first);
            VALUE(r->glyph_count);
            VALUE(r->first_cluster - cluster_base);
            VALUE(r->cluster_count);
            count += r->glyph_count;
        }
        VALUE(x->cluster_count);
        for (size_t i = 0; i < x->cluster_count; ++i)
        {
            const litryn_line_discretionary_cluster *c = &s->d.clusters[cluster_base + i];
            VALUE(c->run - x->first_run);
            VALUE(c->display_start - x->display_start);
            VALUE(c->display_length);
            VALUE(c->first_glyph - first);
            VALUE(c->glyph_count);
            VALUE(c->flags);
            VALUE(c->first_mapping - x->first_mapping);
            VALUE(c->mapping_count);
        }
    }
    VALUE(count);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typesetting_glyph *g = &glyphs[first + i];
        VALUE(g->glyph);
        VALUE(g->x_advance);
        VALUE(g->y_advance);
        VALUE(g->x_offset);
        VALUE(g->y_offset);
        VALUE(g->flags);
        VALUE(g->cluster - cluster_base);
    }
    return LITRYN_OK;
}

#undef VALUE

void litryn_compose_prefix_destroy(litryn_compose_prefix *p)
{
    if (!p)
    {
        return;
    }
    if (--p->references != 0)
    {
        return;
    }
    patch_destroy(&p->patch);
    litryn_vector_destroy(&p->fragments);
    litryn_vector_destroy(&p->clusters);
    litryn_vector_destroy(&p->signature);
    litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_compose_prefix));
}

bool litryn_compose_prefix_equal(const litryn_compose_prefix *a, const litryn_compose_prefix *b)
{
    if (a == b)
    {
        return true;
    }
    if (!a || !b)
    {
        return false;
    }
    return a->signature.length == b->signature.length &&
           !memcmp(a->signature.data, b->signature.data, a->signature.length * sizeof(litryn_u64));
}

size_t litryn_compose_prefix_end(const litryn_compose_prefix *p)
{
    return p ? patch_end(&p->patch, 1) : 0;
}

void litryn_compose_evaluator_destroy(litryn_compose_evaluator *e)
{
    if (!e)
    {
        return;
    }
    builder *b = &e->b;
    if (!b->borrowed_active)
    {
        patch_destroy(&b->active);
    }
    patch_destroy(&b->pending);
    litryn_vector_destroy(&b->bidi_scratch);
    litryn_vector_destroy(&b->final_runs);
    litryn_flow_destroy(b->engine);
    litryn_line_compose_destroy(b->result);
    litryn_deallocate(e->allocator, e, sizeof(*e), _Alignof(litryn_compose_evaluator));
}

litryn_flow_engine *litryn_compose_evaluator_flow(litryn_compose_evaluator *e,
                                                  litryn_layout_unit measure)
{
    return e && e->request.max_inline_advance == measure ? e->b.engine : NULL;
}

litryn_result litryn_compose_evaluator_create(litryn_allocator allocator,
                                              const litryn_line_compose_request *request,
                                              litryn_compose_evaluator **out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->linebreak ||
        request->max_inline_advance <= 0 || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_compose_evaluator *e;
    litryn_result status =
        litryn_allocate(allocator, sizeof(*e), _Alignof(litryn_compose_evaluator), (void **)&e);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *e = (litryn_compose_evaluator){.allocator = allocator, .request = *request};
    e->b.request = &e->request;
    e->b.measuring = true;
    status = initialize(&e->b, allocator);
    if (status != LITRYN_OK)
    {
        litryn_compose_evaluator_destroy(e);
        return status;
    }
    *out = e;
    return LITRYN_OK;
}

litryn_result litryn_compose_evaluate(litryn_compose_evaluator *e,
                                      const litryn_line_plan_line *line,
                                      const litryn_compose_prefix *prefix,
                                      litryn_layout_unit continuation_measure,
                                      litryn_compose_evaluation *out)
{
    if (!e || !line || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder *b = &e->b;
    if (!b->borrowed_active)
    {
        patch_destroy(&b->active);
    }
    patch_destroy(&b->pending);
    b->active = prefix ? prefix->patch : (patch_state){0};
    b->borrowed_active = prefix != NULL;
    b->planned = true;
    b->report = (litryn_line_compose_report){0};
    litryn_line_compose_result *r = b->result;
    litryn_vector *v[] = {&r->bytes,  &r->paragraphs,   &r->lines,     &r->mappings,
                          &r->runs,   &r->glyphs,       &r->clusters,  &r->bidi,
                          &r->visual, &b->bidi_scratch, &b->final_runs};
    for (size_t i = 0; i < 11; ++i)
    {
        litryn_vector_clear(v[i]);
    }
    litryn_result status = selected_line(b, line, continuation_measure);
    litryn_compose_evaluation result = {.report = b->report};
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_COMPOSE_READY)
    {
        status = litryn_line_compose_get(r, &result.view);
        result.view.runs = b->final_runs.data;
        result.view.run_count = b->final_runs.length;
        if (status == LITRYN_OK && patch_present(&b->active) &&
            (patch_end(&b->active, 1) != patch_start(&b->active, 1) || patch_bytes(&b->active, 1)))
        {
            litryn_compose_prefix *p = NULL;
            status = litryn_allocate(e->allocator, sizeof(*p), _Alignof(litryn_compose_prefix),
                                     (void **)&p);
            if (status == LITRYN_OK)
            {
                *p = (litryn_compose_prefix){
                    .references = 1, .allocator = e->allocator, .patch = b->active};
                prefix_facts(p, b, line->paragraph, false);
                b->active = (patch_state){0};
                status = litryn_vector_init(&p->signature, e->allocator, sizeof(litryn_u64),
                                            _Alignof(litryn_u64));
                if (status == LITRYN_OK)
                {
                    status = prefix_signature(p);
                }
                if (status != LITRYN_OK)
                {
                    litryn_compose_prefix_destroy(p);
                }
                else
                {
                    result.prefix = p;
                }
            }
        }
    }
    if (!b->borrowed_active)
    {
        patch_destroy(&b->active);
    }
    b->active = (patch_state){0};
    b->borrowed_active = false;
    patch_destroy(&b->pending);
    if (status == LITRYN_OK)
    {
        *out = result;
    }
    return status;
}

litryn_result litryn_compose_prefix_retain(litryn_compose_prefix *p)
{
    if (p && p->references == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (p)
    {
        ++p->references;
    }
    return LITRYN_OK;
}

#undef TRY
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

struct litryn_compose_prepared_boundary
{
    litryn_allocator allocator;
    litryn_vector bytes;
    litryn_line_discretionary_transform transform;
    litryn_compose_prepared_facts facts;
    litryn_compose_prefix *owner;
};

/* Both canonical preparation and selected verification use discretionary's exact
 * admission/request constructor, with the same no-prefix floor as selected_line. */
static litryn_line_discretionary_request boundary_request(const litryn_compose_evaluator *e,
                                                          const litryn_line_plan_line *line)
{
    return (litryn_line_discretionary_request){
        .linebreak = e->request.linebreak,
        .handoff = {.linebreak = e->request.linebreak,
                    .outcome = LITRYN_LINEFLOW_RESHAPE_REQUIRED,
                    .reason = LITRYN_LINEFLOW_SOFT_HYPHEN,
                    .paragraph = line->paragraph,
                    .line_start = line->logical_start,
                    .boundary = line->consumed_boundary},
        .has_left_splice_floor = true,
        .left_splice_floor = line->logical_start,
        .policy = e->request.policy,
        .policy_user = e->request.policy_user,
        .resolve_font = e->request.resolve_font,
        .font_user = e->request.font_user,
        .shape = e->request.shape,
        .shape_user = e->request.shape_user};
}

void litryn_compose_prepared_destroy(litryn_compose_prepared_boundary *p)
{
    if (!p)
    {
        return;
    }
    litryn_compose_prefix_destroy(p->owner);
    litryn_vector_destroy(&p->bytes);
    litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_compose_prepared_boundary));
}

static litryn_line_reconstruct_request reconstruction_request(const litryn_compose_evaluator *e,
                                                              const litryn_line_plan_line *line,
                                                              litryn_compose_prepared_use use)
{
    return (litryn_line_reconstruct_request){
        .linebreak = e->request.linebreak,
        .handoff = {.linebreak = e->request.linebreak,
                    .outcome = LITRYN_LINEFLOW_RESHAPE_REQUIRED,
                    .reason = LITRYN_LINEFLOW_UNSAFE_SHAPING,
                    .paragraph = line->paragraph,
                    .line_start = line->logical_start,
                    .boundary = line->consumed_boundary},
        .has_left_splice_floor = use.has_left_splice_floor,
        .left_splice_floor = use.left_splice_floor,
        .resolve_font = e->request.resolve_font,
        .font_user = e->request.font_user,
        .shape = e->request.shape,
        .shape_user = e->request.shape_user};
}

litryn_result litryn_compose_prepare_reconstruction(litryn_compose_evaluator *e,
                                                    const litryn_line_plan_line *line,
                                                    litryn_compose_preparation *out)
{
    if (!e || !line || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_compose_preparation result = {.attempted = true};
    litryn_compose_prepared_use use = {.has_left_splice_floor = true,
                                       .left_splice_floor = line->logical_start};
    litryn_line_reconstruct_request q = reconstruction_request(e, line, use);
    if (!q.shape || !q.resolve_font)
    {
        *out = result;
        return LITRYN_OK;
    }
    litryn_line_reconstruct_report r;
    TRY(litryn_line_reconstruct_build(e->allocator, &q, &r));
    result.reconstruction_work = r.work;
    if (!r.result)
    {
        *out = result;
        return LITRYN_OK;
    }
    litryn_compose_prepared_boundary *p = NULL;
    litryn_result status = litryn_allocate(e->allocator, sizeof(*p),
                                           _Alignof(litryn_compose_prepared_boundary), (void **)&p);
    if (status != LITRYN_OK)
    {
        litryn_line_reconstruct_destroy(r.result);
        return status;
    }
    *p = (litryn_compose_prepared_boundary){
        .allocator = e->allocator,
        .facts = {.candidate = *line, .reconstruction = true, .bounded_floor_valid = true}};
    litryn_compose_prefix *owner = NULL;
    status = litryn_allocate(e->allocator, sizeof(*owner), _Alignof(litryn_compose_prefix),
                             (void **)&owner);
    if (status != LITRYN_OK)
    {
        litryn_line_reconstruct_destroy(r.result);
        litryn_compose_prepared_destroy(p);
        return status;
    }
    *owner = (litryn_compose_prefix){
        .references = 1, .allocator = e->allocator, .patch = {.reconstruction = r.result}};
    p->owner = owner;
    status = litryn_line_reconstruct_get(r.result, &owner->patch.r);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&owner->signature, e->allocator, sizeof(litryn_u64),
                                    _Alignof(litryn_u64));
    }
    if (status == LITRYN_OK)
    {
        status = prefix_signature(owner);
    }
    if (status != LITRYN_OK)
    {
        litryn_compose_prepared_destroy(p);
        return status;
    }
    prefix_facts(owner, &e->b, line->paragraph, true);
    status = patch_tracking(&e->b, &owner->patch, 0, &p->facts.left_tracking);
    if (status != LITRYN_OK)
    {
        litryn_compose_prepared_destroy(p);
        return status;
    }
    const litryn_line_reconstruct_patch *left = &owner->patch.r.patches[0];
    const litryn_line_reconstruct_patch *right = &owner->patch.r.patches[1];
    p->facts.left_start = left->logical_start;
    p->facts.left_end = left->logical_start + left->logical_length;
    p->facts.right_end = right->logical_start + right->logical_length;
    p->facts.left_advance = left->natural_advance;
    p->facts.prefix_safe = left->prefix_splice_safe;
    p->facts.suffix_safe = right->suffix_splice_safe;
    p->facts.empty = !left->cluster_count;
    /* Narrow LTR/base-level original mapping subset. Other direction/topology
     * remains exact; this does not restrict the generic reconstruction service. */
    bool valid = owner->base_level == 0;
    for (size_t i = scalar_at(&e->b, left->logical_start);
         i < e->b.text.scalar_count && e->b.text.scalars[i].logical_start < p->facts.right_end; ++i)
    {
        valid &= e->b.text.scalars[i].level == 0;
    }
    valid &= e->b.text.runs[left->original_run].level == 0 &&
             e->b.text.runs[right->original_run].level == 0;
    owner->facts.bidi = valid;
    p->facts.certified = valid && p->facts.prefix_safe && p->facts.suffix_safe &&
                         line->logical_start < left->logical_start;
    for (size_t i = left->logical_start; i < p->facts.left_end; ++i)
    {
        p->facts.spacing |= e->b.input.utf8[i] == ' ';
    }
    result.boundary = p;
    *out = result;
    return LITRYN_OK;
}

static litryn_result copy_transform(litryn_compose_prepared_boundary *p,
                                    const litryn_line_discretionary_transform *t)
{
    if ((t->left.length && !t->left.utf8) || (t->right.length && !t->right.utf8))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (t->left.length > SIZE_MAX - t->right.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_append(&p->bytes, t->left.utf8, t->left.length));
    TRY(litryn_vector_append(&p->bytes, t->right.utf8, t->right.length));
    p->transform = *t;
    p->transform.left.utf8 = p->bytes.data;
    p->transform.right.utf8 =
        p->bytes.data ? (const unsigned char *)p->bytes.data + t->left.length : NULL;
    return LITRYN_OK;
}

static litryn_result prepare_transform(litryn_compose_evaluator *e,
                                       const litryn_line_discretionary_request *q,
                                       const litryn_discretionary_context *context,
                                       litryn_compose_prepared_boundary *p,
                                       litryn_compose_preparation *out)
{
    const litryn_line_plan_line *line = &p->facts.candidate;
    litryn_line_discretionary_report r;
    out->attempted = true;
    TRY(litryn_discretionary_transform_build(
        e->allocator, q, line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION, line->word_start,
        line->word_length, &p->transform, &r));
    out->outcome = r.outcome;
    out->work = r.work;
    if (!r.result)
    {
        return LITRYN_OK;
    }
    litryn_compose_prefix *owner = NULL;
    litryn_result status = litryn_allocate(e->allocator, sizeof(*owner),
                                           _Alignof(litryn_compose_prefix), (void **)&owner);
    if (status != LITRYN_OK)
    {
        litryn_line_discretionary_destroy(r.result);
        return status;
    }
    *owner = (litryn_compose_prefix){
        .references = 1, .allocator = e->allocator, .patch = {.discretionary = r.result}};
    p->owner = owner;
    TRY(litryn_line_discretionary_get(r.result, &owner->patch.d));
    TRY(litryn_vector_init(&owner->signature, e->allocator, sizeof(litryn_u64),
                           _Alignof(litryn_u64)));
    TRY(prefix_signature(owner));
    prefix_facts(owner, &e->b, line->paragraph, true);
    status = patch_tracking(&e->b, &owner->patch, 0, &p->facts.left_tracking);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_line_discretionary_view *v = &owner->patch.d;
    const litryn_line_discretionary_patch *left = &v->patches[0];
    p->facts.left_start = left->logical_start;
    p->facts.left_end = left->logical_start + left->logical_length;
    p->facts.right_end = patch_end(&owner->patch, 1);
    p->facts.left_advance = left->natural_advance;
    p->facts.prefix_safe = left->prefix_splice_safe;
    p->facts.suffix_safe = v->patches[1].suffix_splice_safe;
    p->facts.empty = !left->display_length || !left->cluster_count || !p->transform.left.length;
    /* Reject even a space inside an atomic wider cluster. This stronger predicate
     * proves no patch space can be inspected by ordinary spacing policy. */
    for (size_t i = 0; i < left->display_length; ++i)
    {
        p->facts.spacing |= v->display_utf8[left->display_start + i] == 0x20;
    }
    bool bidi = true;
    unsigned char base = context->text.paragraphs[line->paragraph].base_level;
    for (size_t i = scalar_at(&e->b, left->logical_start);
         i < context->text.scalar_count &&
         context->text.scalars[i].logical_start < p->facts.left_end;
         ++i)
    {
        bidi &= context->text.scalars[i].level == base;
    }
    for (size_t i = 0; i < left->run_count; ++i)
    {
        bidi &= v->runs[left->first_run + i].level == base;
    }
    /* Constant base-level association cannot cross a final L1/L2 level boundary;
     * context/bytes/font requests and retry probes are unchanged above a strict floor. */
    p->facts.certified = bidi && p->facts.prefix_safe && p->facts.suffix_safe &&
                         v->patches[1].prefix_splice_safe &&
                         line->logical_start < left->logical_start &&
                         context->policy.left_transform_floor <= left->logical_start;
    return LITRYN_OK;
}

litryn_result litryn_compose_prepare(litryn_compose_evaluator *e, const litryn_line_plan_line *line,
                                     litryn_discretionary_intrinsic_policy_fn intrinsic, void *user,
                                     litryn_compose_preparation *out)
{
    if (!e || !line || !intrinsic || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_compose_preparation result = {0};
    litryn_line_discretionary_request q = boundary_request(e, line);
    litryn_discretionary_context context;
    TRY(litryn_discretionary_inspect(&q, line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION,
                                     line->word_start, line->word_length, &context));
    result.outcome = context.outcome;
    if (context.outcome != LITRYN_LINE_DISCRETIONARY_READY || !e->request.policy ||
        !e->request.resolve_font || !e->request.shape)
    {
        *out = result;
        return LITRYN_OK;
    }
    const litryn_line_discretionary_policy_request *r = &context.policy;
    litryn_discretionary_intrinsic_request request = {.paragraph = r->paragraph,
                                                      .boundary = r->boundary,
                                                      .trigger_start = r->trigger_start,
                                                      .trigger_length = r->trigger_length,
                                                      .trigger = r->trigger,
                                                      .has_word_context = r->has_word_context,
                                                      .word_start = r->word_start,
                                                      .word_length = r->word_length,
                                                      .text = r->text,
                                                      .logical_utf8 = r->logical_utf8,
                                                      .logical_length = r->logical_length,
                                                      .left_run = r->left_run,
                                                      .right_run = r->right_run,
                                                      .left_language = r->left_language,
                                                      .right_language = r->right_language};
    litryn_discretionary_intrinsic_certificate certificate = {0};
    result.certificate_called = true;
    TRY(intrinsic(user, &request, &certificate));
    result.certificate = certificate.kind;
    if (certificate.kind == LITRYN_DISCRETIONARY_UNCERTIFIED)
    {
        *out = result;
        return LITRYN_OK;
    }
    if (certificate.kind != LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE &&
        certificate.kind != LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (certificate.kind == LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM)
    {
        TRY(litryn_discretionary_validate_transform(&context, &certificate.transform,
                                                    &result.outcome));
        if (result.outcome != LITRYN_LINE_DISCRETIONARY_READY)
        {
            *out = result;
            return LITRYN_OK;
        }
    }
    litryn_compose_prepared_boundary *p = NULL;
    TRY(litryn_allocate(e->allocator, sizeof(*p), _Alignof(litryn_compose_prepared_boundary),
                        (void **)&p));
    *p = (litryn_compose_prepared_boundary){
        .allocator = e->allocator,
        .facts = {.candidate = *line,
                  .left_start = r->trigger_start,
                  .unavailable = certificate.kind == LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE,
                  .bounded_floor_valid = certificate.bounded_floor_valid}};
    litryn_result status = litryn_vector_init(&p->bytes, e->allocator, 1, 1);
    if (status == LITRYN_OK && !p->facts.unavailable)
    {
        status = copy_transform(p, &certificate.transform);
        if (status == LITRYN_OK)
        {
            status = prepare_transform(e, &q, &context, p, &result);
        }
    }
    if (status != LITRYN_OK || result.outcome != LITRYN_LINE_DISCRETIONARY_READY)
    {
        litryn_compose_prepared_destroy(p);
    }
    else
    {
        result.boundary = p;
    }
    if (status == LITRYN_OK)
    {
        *out = result;
    }
    return status;
}

void litryn_compose_prepared_get(const litryn_compose_prepared_boundary *p,
                                 litryn_compose_prepared_facts *out)
{
    *out = p->facts;
}

litryn_result litryn_compose_prepared_prefix(const litryn_compose_prepared_boundary *p,
                                             litryn_compose_prefix **out)
{
    litryn_compose_prefix *owner = p->owner;
    if (owner && (patch_end(&owner->patch, 1) != patch_start(&owner->patch, 1) ||
                  patch_bytes(&owner->patch, 1)))
    {
        TRY(litryn_compose_prefix_retain(owner));
        *out = owner;
    }
    else
    {
        *out = NULL;
    }
    return LITRYN_OK;
}

static bool replacement_equal(const litryn_line_discretionary_replacement *a,
                              const litryn_line_discretionary_replacement *b)
{
    return a->logical_start == b->logical_start && a->logical_length == b->logical_length &&
           a->length == b->length &&
           (!a->length || (a->utf8 && b->utf8 && !memcmp(a->utf8, b->utf8, a->length)));
}

static litryn_result prepared_context(litryn_compose_evaluator *e,
                                      const litryn_compose_prepared_boundary *p,
                                      const litryn_line_plan_line *line,
                                      litryn_compose_prepared_use use,
                                      litryn_discretionary_context *context, bool *eligible)
{
    *eligible = false;
    const litryn_line_plan_line *canonical = &p->facts.candidate;
    if (line->paragraph != canonical->paragraph || line->source != canonical->source ||
        line->source_index != canonical->source_index ||
        line->visible_end != canonical->visible_end ||
        line->consumed_boundary != canonical->consumed_boundary || line->end != canonical->end ||
        line->word_start != canonical->word_start || line->word_length != canonical->word_length ||
        line->logical_start < canonical->logical_start ||
        line->logical_start >= p->facts.left_start ||
        (use.incoming_prefix && (!p->facts.bounded_floor_valid || !use.has_left_splice_floor ||
                                 use.left_splice_floor >= p->facts.left_start)))
    {
        return LITRYN_OK;
    }
    litryn_line_discretionary_request q = boundary_request(e, line);
    q.has_left_splice_floor = use.has_left_splice_floor;
    q.left_splice_floor = use.left_splice_floor;
    TRY(litryn_discretionary_inspect(&q, line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION,
                                     line->word_start, line->word_length, context));
    if (context->outcome != LITRYN_LINE_DISCRETIONARY_READY ||
        context->policy.left_transform_floor > p->facts.left_start)
    {
        return LITRYN_OK;
    }
    /* Bounded reuse admits exactly the requested EGC/concat floor. Run-floor
     * promotion or a floor at the splice stays exact. Both physical starts are
     * strictly before LEFT: identical context, retry probes and BOT/EOT flags. */
    if (use.incoming_prefix && context->policy.left_transform_floor != use.left_splice_floor)
    {
        return LITRYN_OK;
    }
    *eligible = true;
    return LITRYN_OK;
}

static bool reconstruction_candidate(const litryn_compose_prepared_boundary *p,
                                     const litryn_line_plan_line *line)
{
    const litryn_line_plan_line *a = &p->facts.candidate;
    return line->paragraph == a->paragraph && line->source == a->source &&
           line->source_index == a->source_index && line->visible_end == a->visible_end &&
           line->consumed_boundary == a->consumed_boundary && line->end == a->end &&
           line->word_start == a->word_start && line->word_length == a->word_length;
}

litryn_result litryn_compose_prepared_can_reuse(litryn_compose_evaluator *e,
                                                const litryn_compose_prepared_boundary *p,
                                                const litryn_line_plan_line *line,
                                                litryn_compose_prepared_use use, bool *eligible)
{
    if (p->facts.reconstruction)
    {
        if (!reconstruction_candidate(p, line))
        {
            *eligible = false;
            return LITRYN_OK;
        }
        litryn_line_reconstruct_request q = reconstruction_request(e, line, use);
        return litryn_line_reconstruct_can_reuse(p->owner->patch.reconstruction, &q, eligible);
    }
    litryn_discretionary_context context;
    return prepared_context(e, p, line, use, &context, eligible);
}

static bool reconstruction_equal(const litryn_line_reconstruct_view *a,
                                 const litryn_line_reconstruct_view *z)
{
    if (a->linebreak != z->linebreak || a->paragraph != z->paragraph ||
        a->boundary != z->boundary || a->patch_count != z->patch_count ||
        a->glyph_count != z->glyph_count || a->cluster_count != z->cluster_count)
    {
        return false;
    }
#define SAME(field) (x->field == y->field)
    for (size_t i = 0; i < a->patch_count; ++i)
    {
        const litryn_line_reconstruct_patch *x = &a->patches[i];
        const litryn_line_reconstruct_patch *y = &z->patches[i];
        if (!(SAME(original_run) && SAME(logical_start) && SAME(logical_length) && SAME(side) &&
              SAME(first_glyph) && SAME(glyph_count) && SAME(first_cluster) &&
              SAME(cluster_count) && SAME(units_per_em) && SAME(capabilities) &&
              SAME(natural_advance) && SAME(prefix_splice_safe) && SAME(suffix_splice_safe)))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->glyph_count; ++i)
    {
        const litryn_typesetting_glyph *x = &a->glyphs[i];
        const litryn_typesetting_glyph *y = &z->glyphs[i];
        if (!(SAME(glyph) && SAME(cluster) && SAME(x_advance) && SAME(y_advance) &&
              SAME(x_offset) && SAME(y_offset) && SAME(flags)))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->cluster_count; ++i)
    {
        const litryn_typesetting_cluster *x = &a->clusters[i];
        const litryn_typesetting_cluster *y = &z->clusters[i];
        if (!(SAME(run) && SAME(logical_start) && SAME(logical_length) && SAME(first_glyph) &&
              SAME(glyph_count) && SAME(flags)))
        {
            return false;
        }
    }
#undef SAME
    return true;
}

litryn_result litryn_compose_prepared_verify(litryn_compose_evaluator *e,
                                             const litryn_compose_prepared_boundary *p,
                                             const litryn_line_plan_line *line,
                                             litryn_compose_prepared_use use,
                                             litryn_line_discretionary_policy_fn policy, void *user,
                                             bool *matches)
{
    if (p->facts.reconstruction)
    {
        if (!reconstruction_candidate(p, line))
        {
            *matches = false;
            return LITRYN_OK;
        }
        litryn_line_reconstruct_request q = reconstruction_request(e, line, use);
        bool eligible = false;
        TRY(litryn_line_reconstruct_can_reuse(p->owner->patch.reconstruction, &q, &eligible));
        *matches = false;
        if (!eligible)
        {
            return LITRYN_OK;
        }
        litryn_line_reconstruct_report r;
        TRY(litryn_line_reconstruct_build(e->allocator, &q, &r));
        if (!r.result)
        {
            return LITRYN_OK;
        }
        litryn_line_reconstruct_view view;
        litryn_result status = litryn_line_reconstruct_get(r.result, &view);
        if (status == LITRYN_OK)
        {
            *matches = reconstruction_equal(&p->owner->patch.r, &view);
        }
        litryn_line_reconstruct_destroy(r.result);
        return status;
    }
    litryn_discretionary_context context;
    bool eligible = false;
    TRY(prepared_context(e, p, line, use, &context, &eligible));
    if (!eligible)
    {
        *matches = false;
        return LITRYN_OK;
    }
    litryn_line_discretionary_transform t = {0};
    bool available = false;
    TRY(policy(user, &context.policy, &t, &available));
    *matches = available && replacement_equal(&t.left, &p->transform.left) &&
               replacement_equal(&t.right, &p->transform.right);
    return LITRYN_OK;
}

/* Measurement fragments are kept patch runs, exactly as copy_patch publishes
 * them. Cached only on explicit request, preserving no-expansion allocations. */
litryn_result litryn_compose_prepared_measure(litryn_compose_prepared_boundary *p)
{
    litryn_compose_prefix *owner = p->owner;
    if (!owner || owner->measured)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&owner->fragments, owner->allocator, sizeof(litryn_shaped_fragment),
                           _Alignof(litryn_shaped_fragment)));
    const litryn_line_discretionary_view *v = &owner->patch.d;
    for (size_t side = 0; side < 2; ++side)
    {
        const litryn_line_discretionary_patch *patch = &v->patches[side];
        for (size_t i = patch->first_run; i < patch->first_run + patch->run_count; ++i)
        {
            const litryn_line_discretionary_run *r = &v->runs[i];
            if (!r->cluster_count)
            {
                continue;
            }
            litryn_shaped_fragment f = {.key = r->key,
                                        .face = r->face,
                                        .script = r->script,
                                        .shaping_direction = r->direction,
                                        .units_per_em = r->units_per_em};
            for (size_t j = r->first_glyph; j < r->first_glyph + r->glyph_count; ++j)
            {
                int64_t a = v->glyphs[j].x_advance;
                if ((a > 0 && f.design_advance > INT64_MAX - a) ||
                    (a < 0 && f.design_advance < INT64_MIN - a))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                f.design_advance += a;
            }
            litryn_layout_unit size;
            litryn_layout_unit scaled;
            TRY(litryn_layout_from_length(r->key.size, &size));
            TRY(litryn_layout_scale_advance(f.design_advance, size, r->units_per_em, &scaled));
            if (scaled == INT64_MIN)
            {
                return LITRYN_ERROR_LIMIT;
            }
            f.base_advance = scaled < 0 ? -scaled : scaled;
            for (size_t ci = r->first_cluster; ci < r->first_cluster + r->cluster_count; ++ci)
            {
                const litryn_line_discretionary_cluster *c = &v->clusters[ci];
                for (size_t mi = c->first_mapping; mi < c->first_mapping + c->mapping_count; ++mi)
                {
                    const litryn_line_discretionary_mapping *m = &v->mappings[mi];
                    if (m->display_start < c->display_start + c->display_length &&
                        m->display_start + m->display_length > c->display_start)
                    {
                        f.origin_mask |= UINT32_C(1) << m->origin;
                    }
                }
            }
            TRY(litryn_vector_append(&owner->fragments, &f, 1));
        }
        if (!side)
        {
            owner->left_fragments = owner->fragments.length;
        }
    }
    owner->measured = true;
    return LITRYN_OK;
}

void litryn_compose_prepared_fragments(const litryn_compose_prepared_boundary *p,
                                       const litryn_shaped_fragment **out, size_t *count)
{
    *out = p->owner->fragments.data;
    *count = p->owner->left_fragments;
}

void litryn_compose_prefix_fragments(const litryn_compose_prefix *p,
                                     const litryn_shaped_fragment **out, size_t *count)
{
    *out = p->fragments.data ? (const litryn_shaped_fragment *)p->fragments.data + p->left_fragments
                             : NULL;
    *count = p->fragments.length - p->left_fragments;
}

/* Reconstructed sides each have exactly one original measurement fragment.
 * Preserve full metrics for inspection and separately measure the retained suffix
 * after ordinary-space suppression. No sum of individually rounded clusters. */
static litryn_result reconstruction_index(litryn_compose_prepared_boundary *p, size_t slot)
{
    litryn_compose_prefix *owner = p->owner;
    const litryn_line_reconstruct_view *v = &owner->patch.r;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view input;
    TRY(litryn_linebreak_get(v->linebreak, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &text));
    TRY(litryn_text_itemization_get(text.itemization, &input));
    TRY(litryn_vector_init(&owner->fragments, owner->allocator, sizeof(litryn_shaped_fragment),
                           _Alignof(litryn_shaped_fragment)));
    for (size_t side = 0; side < 2; ++side)
    {
        const litryn_line_reconstruct_patch *patch = &v->patches[side];
        const litryn_typesetting_run *r = &text.runs[patch->original_run];
        litryn_compose_cluster_view view = {.count = patch->cluster_count,
                                            .cache_index = slot + side,
                                            .valid = p->facts.certified,
                                            .nonbacktracking = true};
        litryn_shaped_fragment f = {.key = r->key,
                                    .face = r->face,
                                    .script = r->script,
                                    .shaping_direction = r->direction,
                                    .units_per_em = patch->units_per_em,
                                    .origin_mask = UINT32_C(1)};
        size_t scalar = 0;
        /* One binary lower-bound, then one forward scalar pass per side. */
        size_t high = text.scalar_count;
        while (scalar < high)
        {
            size_t mid = scalar + (high - scalar) / 2;
            if (text.scalars[mid].logical_start < patch->logical_start)
            {
                scalar = mid + 1;
            }
            else
            {
                high = mid;
            }
        }
        size_t trailing = 0;
        int64_t trailing_design = 0;
        for (size_t i = 0; i < patch->cluster_count; ++i)
        {
            const litryn_typesetting_cluster *c = &v->clusters[patch->first_cluster + i];
            litryn_shaped_cluster value = {.display_utf8 = input.utf8 + c->logical_start,
                                           .display_length = c->logical_length,
                                           .logical_start = c->logical_start,
                                           .logical_length = c->logical_length,
                                           .affinity = side ? LITRYN_LINE_COMPOSE_AFTER
                                                            : LITRYN_LINE_COMPOSE_BEFORE,
                                           .level = r->level,
                                           .direction = r->direction,
                                           .geometry = f};
            value.geometry.design_advance = 0;
            for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            {
                ++view.glyph_count;
                int64_t a = v->glyphs[g].x_advance;
                view.nonbacktracking &= a >= 0;
                if ((a > 0 && value.geometry.design_advance > INT64_MAX - a) ||
                    (a < 0 && value.geometry.design_advance < INT64_MIN - a))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                value.geometry.design_advance += a;
            }
            int64_t a = value.geometry.design_advance;
            if ((a > 0 && f.design_advance > INT64_MAX - a) ||
                (a < 0 && f.design_advance < INT64_MIN - a))
            {
                return LITRYN_ERROR_LIMIT;
            }
            f.design_advance += a;
            litryn_layout_unit size;
            TRY(litryn_layout_from_length(r->key.size, &size));
            TRY(litryn_layout_scale_advance(a, size, patch->units_per_em,
                                            &value.geometry.base_advance));
            if (value.geometry.base_advance < 0)
            {
                view.valid = false;
            }
            while (scalar < text.scalar_count &&
                   text.scalars[scalar].logical_start < c->logical_start)
            {
                ++scalar;
            }
            const litryn_typesetting_scalar *s =
                scalar < text.scalar_count ? &text.scalars[scalar] : NULL;
            bool single = s && s->logical_start == c->logical_start &&
                          s->logical_length == c->logical_length && s->level == 0;
            view.valid &= single;
            if (single && s->value == 0x20 && s->kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE)
            {
                ++trailing;
                if ((a > 0 && trailing_design > INT64_MAX - a) ||
                    (a < 0 && trailing_design < INT64_MIN - a))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                trailing_design += a;
            }
            else
            {
                trailing = 0;
                trailing_design = 0;
            }
            TRY(litryn_vector_append(&owner->clusters, &value, 1));
        }
        view.valid &= view.nonbacktracking;
        view.suppressed_count = side ? 0 : trailing;
        if (!side && trailing == view.count)
        {
            view.valid = false; /* Suppression crossing the original middle stays exact. */
        }
        litryn_layout_unit size;
        TRY(litryn_layout_from_length(r->key.size, &size));
        if (!side)
        {
            if ((trailing_design > 0 && f.design_advance < INT64_MIN + trailing_design) ||
                (trailing_design < 0 && f.design_advance > INT64_MAX + trailing_design))
            {
                return LITRYN_ERROR_LIMIT;
            }
            f.design_advance -= trailing_design;
        }
        TRY(litryn_layout_scale_advance(f.design_advance, size, patch->units_per_em,
                                        &f.base_advance));
        if (!side)
        {
            if (f.base_advance < 0 || f.base_advance > patch->natural_advance)
            {
                view.valid = false;
            }
            else
            {
                p->facts.left_suppression = patch->natural_advance - f.base_advance;
            }
        }
        TRY(litryn_vector_append(&owner->fragments, &f, 1));
        if (!side)
        {
            owner->left_fragments = owner->fragments.length;
        }
        owner->cluster_views[side] = view;
    }
    p->facts.certified &= owner->cluster_views[0].valid && owner->cluster_views[1].valid;
    owner->measured = true;
    return LITRYN_OK;
}

litryn_result litryn_compose_prepared_index_clusters(litryn_compose_prepared_boundary *p,
                                                     size_t slot)
{
    litryn_compose_prefix *owner = p->owner;
    if (!owner || owner->clusters_indexed)
    {
        return LITRYN_OK;
    }
    if (slot == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_init(&owner->clusters, owner->allocator, sizeof(litryn_shaped_cluster),
                           _Alignof(litryn_shaped_cluster)));
    if (p->facts.reconstruction)
    {
        TRY(reconstruction_index(p, slot));
    }
    else
    {
        const litryn_line_discretionary_view *v = &owner->patch.d;
        for (size_t side = 0; side < 2; ++side)
        {
            const litryn_line_discretionary_patch *patch = &v->patches[side];
            litryn_compose_cluster_view view = {.count = patch->cluster_count,
                                                .nonbacktracking = true,
                                                .cache_index = slot + side,
                                                .valid =
                                                    side ? owner->facts.bidi : p->facts.certified};
            for (size_t k = 0; k < patch->cluster_count; ++k)
            {
                size_t ci = patch->first_cluster +
                            (owner->base_level & 1 ? patch->cluster_count - 1 - k : k);
                const litryn_line_discretionary_cluster *c = &v->clusters[ci];
                const litryn_line_discretionary_run *r = &v->runs[c->run];
                litryn_shaped_cluster out = {.display_utf8 = v->display_utf8 + c->display_start,
                                             .display_length = c->display_length,
                                             .level = r->level,
                                             .direction = r->direction,
                                             .geometry = {.key = r->key,
                                                          .face = r->face,
                                                          .script = r->script,
                                                          .shaping_direction = r->direction,
                                                          .units_per_em = r->units_per_em}};
                view.valid &= c->display_length && r->level == owner->base_level;
                int64_t design = 0;
                for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
                {
                    ++view.glyph_count;
                    int64_t a = v->glyphs[g].x_advance;
                    view.nonbacktracking &= a >= 0;
                    if ((a > 0 && design > INT64_MAX - a) || (a < 0 && design < INT64_MIN - a))
                    {
                        return LITRYN_ERROR_LIMIT;
                    }
                    design += a;
                }
                out.geometry.design_advance = design;
                litryn_layout_unit size;
                litryn_layout_unit scaled;
                TRY(litryn_layout_from_length(r->key.size, &size));
                TRY(litryn_layout_scale_advance(design, size, r->units_per_em, &scaled));
                if (scaled == INT64_MIN)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                out.geometry.base_advance = scaled < 0 ? -scaled : scaled;
                if (c->display_length >= LITRYN_LINE_COMPOSE_NONE)
                {
                    return LITRYN_ERROR_LIMIT; /* Past the record width. */
                }
                litryn_line_compose_cluster association_cluster = {
                    .display_start = c->display_start,
                    .display_length = (litryn_u32)c->display_length};
                size_t lo = SIZE_MAX;
                size_t hi = 0;
                size_t anchor = SIZE_MAX;
                for (size_t mi = c->first_mapping; mi < c->first_mapping + c->mapping_count; ++mi)
                {
                    const litryn_line_discretionary_mapping *m = &v->mappings[mi];
                    litryn_line_compose_mapping map = {
                        .display_start = m->display_start,
                        .display_length = m->display_length,
                        .logical_start = m->logical_start,
                        .logical_length = m->logical_length,
                        .origin = m->origin,
                        .affinity = side ? LITRYN_LINE_COMPOSE_AFTER : LITRYN_LINE_COMPOSE_BEFORE};
                    association_map(&association_cluster, &map, &lo, &hi, &anchor);
                    if (m->display_length &&
                        m->display_start < c->display_start + c->display_length &&
                        m->display_start + m->display_length > c->display_start)
                    {
                        out.geometry.origin_mask |= UINT32_C(1) << m->origin;
                    }
                }
                TRY(association_finish(&association_cluster, lo, hi, anchor));
                out.logical_start = association_cluster.logical_start;
                out.logical_length = association_cluster.logical_length;
                out.affinity = (unsigned char)association_cluster.affinity;
                TRY(litryn_vector_append(&owner->clusters, &out, 1));
            }
            owner->cluster_views[side] = view;
        }
    }
    owner->cluster_views[0].clusters = owner->clusters.data;
    owner->cluster_views[1].clusters =
        owner->clusters.data
            ? (const litryn_shaped_cluster *)owner->clusters.data + owner->cluster_views[0].count
            : NULL;
    owner->clusters_indexed = true;
    return LITRYN_OK;
}

void litryn_compose_prepared_clusters(const litryn_compose_prepared_boundary *p,
                                      litryn_compose_cluster_view *out)
{
    *out = p->owner->cluster_views[0];
}

void litryn_compose_prefix_clusters(const litryn_compose_prefix *p,
                                    litryn_compose_cluster_view *out)
{
    *out = p->cluster_views[1];
}

litryn_result litryn_compose_build_internal(litryn_allocator allocator,
                                            const litryn_line_compose_request *request,
                                            const litryn_line_plan *plan,
                                            litryn_line_compose_report *out)
{
    return build_internal(allocator, request, plan, false, out);
}

litryn_result litryn_line_compose_build_mixed(litryn_allocator a,
                                              const litryn_line_compose_request *q,
                                              const litryn_line_plan *p,
                                              litryn_line_compose_report *out)
{
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return build_internal(a, q, p, true, out);
}
