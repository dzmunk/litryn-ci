#include "margin_protrusion.h"
#include "fragment_measure.h"
#include "integer_ratio.h"
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

struct litryn_margin_protrusion_result
{
    litryn_allocator allocator;
    const litryn_tracking_result *tracking;
    litryn_line_directory directory; /* A line's `aligned` is what it counts adjusted. */
    litryn_vector lines, unused;     /* Its streams: the other two have no records. */
    litryn_u64 stamp, origin;        /* Its composition's (litryn_line_compose_patch). */
};

typedef struct builder
{
    const litryn_margin_protrusion_request *request;
    litryn_margin_protrusion_result *result;
    litryn_margin_protrusion_report report;
    litryn_tracking_view tracking;
    litryn_tracking_reader tracking_reader;
    litryn_font_expansion_view expansion;
    litryn_font_expansion_reader expansion_reader;
    litryn_justification_view spacing;
    litryn_justification_reader spacing_reader;
    litryn_line_compose_view composed;
    litryn_line_compose_line_reader lines;
    litryn_typesetting_view shaped;
    litryn_line_compose_patch patch;
    litryn_margin_protrusion_view was; /* The previous result's, of the composition patched. */
    litryn_margin_protrusion_reader was_reader; /* Without a view: no line can be taken. */
    size_t paragraph, first_line; /* The paragraph of the last line made, and its first line. */
} builder;

/* Ordinary suppression is one contiguous logical suffix. Validate this invariant
 * once per line; physical visual scans need only a constant-time range test. */
static litryn_result suppression(builder *b, size_t li, size_t *first, size_t *after)
{
    const litryn_justification_line line = litryn_justification_line_at(&b->spacing_reader, li);
    const litryn_justification_line *l = &line;
    *first = SIZE_MAX;
    *after = 0;
    size_t count = 0;
    for (size_t i = 0; i < l->adjustment_count; ++i)
    {
        const litryn_spacing_adjustment adjustment =
            litryn_justification_adjustment_at(&b->spacing_reader, l->first_adjustment + i);
        const litryn_spacing_adjustment *a = &adjustment;
        ++b->report.work.suppression_adjustments_examined;
        if (a->kind != LITRYN_SPACING_LINE_END_SUPPRESSION)
        {
            continue;
        }
        if (!a->cluster_count || a->cluster >= b->composed.cluster_count ||
            a->cluster_count > b->composed.cluster_count - a->cluster)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t end = a->cluster + a->cluster_count;
        if (!count)
        {
            *first = a->cluster;
            *after = end;
        }
        else if (end == *first)
        {
            *first = a->cluster;
        }
        else if (a->cluster == *after)
        {
            *after = end;
        }
        else
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++count;
    }
    return LITRYN_OK;
}

/* The outermost cluster line li shows at an edge, but those in [first, after); SIZE_MAX for none.
 */
static size_t edge(builder *b, size_t li, size_t first, size_t after, bool right)
{
    const litryn_line_compose_line l_at = litryn_line_compose_line_at(&b->composed, li);
    const litryn_line_compose_line *l = &l_at;
    for (size_t i = 0; i < l->visual_cluster_count; ++i)
    {
        size_t vi = l->first_visual_cluster + (right ? l->visual_cluster_count - 1 - i : i);
        size_t ci = litryn_line_compose_visual_at(&b->composed, vi);
        ++b->report.work.visual_clusters_examined;
        if (ci >= first && ci < after)
        {
            ++b->report.work.suppressed_clusters_skipped;
            continue;
        }
        if (litryn_line_compose_cluster_at(&b->composed, ci).display_length)
        {
            return ci;
        }
    }
    return SIZE_MAX;
}

static litryn_result scales(builder *b, size_t li, const size_t edges[2], litryn_u64 n[2],
                            litryn_u64 d[2])
{
    const litryn_font_expansion_line line = litryn_font_expansion_line_at(&b->expansion_reader, li);
    const litryn_font_expansion_line *l = &line;
    size_t after = 0;
    n[0] = n[1] = d[0] = d[1] = 1;
    for (size_t i = 0; i < l->adjustment_count; ++i)
    {
        const litryn_font_expansion_adjustment adjustment =
            litryn_font_expansion_adjustment_at(&b->expansion_reader, l->first_adjustment + i);
        const litryn_font_expansion_adjustment *a = &adjustment;
        ++b->report.work.expansion_adjustments_examined;
        if (!a->cluster_count || a->first_cluster < after ||
            a->first_cluster > b->composed.cluster_count ||
            a->cluster_count > b->composed.cluster_count - a->first_cluster ||
            !a->scale_numerator || !a->scale_denominator || a->line != li)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        after = a->first_cluster + a->cluster_count;
        for (size_t side = 0; side < 2; ++side)
        {
            if (edges[side] >= a->first_cluster && edges[side] < after)
            {
                n[side] = a->scale_numerator;
                d[side] = a->scale_denominator;
            }
        }
    }
    return LITRYN_OK;
}

/* The policy's answer for line li's edge cluster ci on `side`, scaled by numerator / denominator. A
 * refusal is the report's. */
static litryn_result ask(builder *b, size_t li, size_t ci, litryn_margin_protrusion_side side,
                         bool alone, litryn_u64 numerator, litryn_u64 denominator,
                         litryn_margin_protrusion_limit *limit)
{
    const litryn_line_compose_view *v = &b->composed;
    const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(v, ci);
    const litryn_line_compose_cluster *c = &cv;
    const litryn_line_compose_run *run = litryn_line_compose_run_at(v, c->run).record;
    litryn_fragment_measurement m;
    TRY(litryn_fragment_measure(v, run, ci, 1, 1, &m));
    b->report.work.glyphs_inspected += m.glyphs_inspected;
    const litryn_typesetting_glyph *glyphs =
        c->glyph_count ? litryn_line_compose_glyphs(v, c->first_glyph) : NULL;
    litryn_margin_protrusion_policy_request q = {
        .paragraph = b->paragraph,
        .line_in_paragraph = li - b->first_line,
        .alone = alone,
        .typesetting = v->typesetting,
        .display_utf8 = litryn_line_compose_text(v, c->display_start),
        .display_length = c->display_length,
        .geometry = {.side = side,
                     .left_glyph = glyphs ? glyphs[0].glyph : UINT32_MAX,
                     .right_glyph = glyphs ? glyphs[c->glyph_count - 1].glyph : UINT32_MAX,
                     .logical_start = c->logical_start,
                     .logical_length = c->logical_length,
                     .affinity = c->affinity,
                     .key = run->key,
                     .face = run->face,
                     .script = run->script,
                     .shaping_direction = run->shaping_direction,
                     .final_direction = run->direction,
                     .final_level = run->level,
                     .units_per_em = run->units_per_em,
                     .design_advance = m.design_advance,
                     .natural_advance = m.advance,
                     .scale_numerator = numerator,
                     .scale_denominator = denominator}};
    litryn_u64 quotient;
    litryn_u64 remainder;
    TRY(litryn_integer_product_ratio((litryn_u64)m.advance, numerator, denominator, &quotient,
                                     &remainder));
    if (quotient > INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    q.geometry.expanded_advance = (int64_t)quotient;
    for (size_t i = 0; i < c->mapping_count; ++i)
    {
        const litryn_line_compose_mapping mv =
            litryn_line_compose_mapping_at(v, c->first_mapping + i);
        const litryn_line_compose_mapping *map = &mv;
        ++b->report.work.mappings_inspected;
        if (map->display_length && map->display_start < c->display_start + c->display_length &&
            map->display_start + map->display_length > c->display_start)
        {
            q.geometry.origin_mask |= UINT32_C(1) << map->origin;
        }
    }
    *limit = (litryn_margin_protrusion_limit){0};
    if (b->request->policy)
    {
        ++b->report.work.policy_calls;
        TRY(b->request->policy(b->request->policy_user, &q, limit));
    }
    if (limit->amount < 0 || (!limit->enabled && limit->amount) ||
        limit->amount > q.geometry.expanded_advance ||
        limit->source > LITRYN_MARGIN_PROTRUSION_AMOUNTS)
    {
        b->report.outcome = LITRYN_MARGIN_PROTRUSION_INVALID_POLICY;
        b->report.line = li;
    }
    b->report.work.enabled_edges += limit->enabled;
    return LITRYN_OK;
}

/* The optical margin count includes only nonzero hangs on aligned sides. */
static unsigned char aligned_edges(builder *b, size_t li, const litryn_margin_protrusion_line *line)
{
    if (!line->left_protrusion && !line->right_protrusion)
    {
        return 0;
    }
    const size_t paragraph = litryn_line_compose_read_paragraph(&b->lines, li);
    const bool rtl = (litryn_typesetting_paragraph_at(&b->shaped, paragraph).base_level & 1u) != 0;
    const bool both = litryn_justification_line_at(&b->spacing_reader, li).optical_justify;
    return (unsigned char)(((both || !rtl) && line->left_protrusion) +
                           ((both || rtl) && line->right_protrusion));
}

/* Takes the lines from li on that the composition's patch kept of the previous result's, `*taken`
 * of them, up to one it made or one at another final advance or aligned edges. */
static litryn_result lines_take(builder *b, size_t li, size_t *taken)
{
    *taken = 0;
    const litryn_edit_index *made = &b->patch.made.lines;
    const size_t k = litryn_edit_index_standing(made, li);
    const litryn_edit_gap gap = litryn_edit_index_gap(made, k, b->was.line_count);
    const size_t at = li - gap.to; /* In the gap; past its end for a line made. */
    if (at >= gap.count)
    {
        return LITRYN_OK;
    }
    const size_t from = gap.from + at;
    const size_t most = gap.count - at;
    /* The composition patch already intersects the selected plans with
     * the ranges it retained. A more distant result with the same origin
     * can lend records but cannot certify their spacing. */
    const bool certified =
        b->request->selected_plans && b->request->previous->stamp == b->patch.from;
    size_t n = certified ? most : 0;
    b->report.work.certified_lines += n;
    for (; n < most; ++n)
    {
        ++b->report.work.advance_checks;
        const litryn_margin_protrusion_line old =
            litryn_margin_protrusion_line_at(&b->was_reader, from + n);
        if (old.logical_final_advance !=
                litryn_tracking_line_at(&b->tracking_reader, li + n).final_advance ||
            old.aligned != aligned_edges(b, li + n, &old))
        {
            break;
        }
    }
    *taken = n;
    return litryn_line_directory_take(&b->result->directory, b->was.directory, from, n,
                                      &b->patch.shift[k]);
}

/* Lines from li on taken from the previous result, or line li made. */
static litryn_result line_body(void *user, size_t li)
{
    builder *b = user;
    if (b->was_reader.view)
    {
        size_t taken;
        TRY(lines_take(b, li, &taken));
        if (taken)
        {
            return LITRYN_OK;
        }
    }
    const size_t paragraph = litryn_line_compose_read_paragraph(&b->lines, li);
    if (paragraph != b->paragraph)
    {
        b->paragraph = paragraph;
        b->first_line = litryn_line_compose_paragraph_at(&b->composed, paragraph).first_line;
    }
    litryn_margin_protrusion_line l = {
        .input_line = li,
        .logical_final_advance = litryn_tracking_line_at(&b->tracking_reader, li).final_advance};
    if (l.logical_final_advance < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t first;
    size_t after;
    TRY(suppression(b, li, &first, &after));
    const size_t edges[2] = {edge(b, li, first, after, false), edge(b, li, first, after, true)};
    litryn_u64 n[2];
    litryn_u64 d[2];
    TRY(scales(b, li, edges, n, d));
    litryn_margin_protrusion_limit limit[2] = {0};
    for (size_t side = 0; side < 2 && edges[side] != SIZE_MAX; ++side)
    {
        TRY(ask(b, li, edges[side], (litryn_margin_protrusion_side)side, edges[0] == edges[1],
                n[side], d[side], &limit[side]));
        if (b->report.outcome != LITRYN_MARGIN_PROTRUSION_READY)
        {
            return LITRYN_OK;
        }
    }
    if (limit[0].amount > INT64_MAX - limit[1].amount)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_layout_unit total = limit[0].amount + limit[1].amount;
    if (total > l.logical_final_advance)
    {
        b->report.outcome = LITRYN_MARGIN_PROTRUSION_INVALID_POLICY;
        b->report.line = li;
        return LITRYN_OK;
    }
    l.optical_advance = l.logical_final_advance - total;
    l.left_cluster = edges[0];
    l.right_cluster = edges[1];
    l.left_protrusion = limit[0].amount;
    l.right_protrusion = limit[1].amount;
    l.left_source = limit[0].source;
    l.right_source = limit[1].source;
    l.left_enabled = limit[0].enabled;
    l.right_enabled = limit[1].enabled;
    l.aligned = aligned_edges(b, li, &l);
    ++b->report.work.lines;
    b->report.work.nonempty_lines += edges[0] != SIZE_MAX;
    TRY(litryn_vector_append(&b->result->lines, &l, 1));
    return litryn_line_directory_add(&b->result->directory, l.aligned, false);
}

static litryn_result build(builder *b, litryn_allocator allocator)
{
    litryn_margin_protrusion_result *r = b->result;
    TRY(litryn_vector_init(&r->lines, allocator, sizeof(litryn_margin_protrusion_line),
                           _Alignof(litryn_margin_protrusion_line)));
    TRY(litryn_vector_init(&r->unused, allocator, 1, 1));
    litryn_vector *const streams[] = {&r->lines, &r->unused, &r->unused};
    TRY(litryn_line_directory_init(&r->directory, allocator, streams, b->request->keep));
    const litryn_line_reuse none = {0}; /* line_body takes them, by the composition's patch. */
    TRY(litryn_line_directory_build(&r->directory, b->composed.line_count, &none, line_body, b));
    b->report.work.carried_lines = r->directory.taken;
    return LITRYN_OK;
}

litryn_result litryn_margin_protrusion_build(litryn_allocator allocator,
                                             const litryn_margin_protrusion_request *request,
                                             litryn_margin_protrusion_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->tracking || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.request = request, .report = {.line = SIZE_MAX}, .paragraph = SIZE_MAX};
    TRY(litryn_tracking_get(request->tracking, &b.tracking));
    b.tracking_reader = (litryn_tracking_reader){.view = &b.tracking};
    TRY(litryn_font_expansion_get(b.tracking.expansion, &b.expansion));
    b.expansion_reader = (litryn_font_expansion_reader){.view = &b.expansion};
    TRY(litryn_justification_get(b.expansion.justification, &b.spacing));
    b.spacing_reader = (litryn_justification_reader){.view = &b.spacing};
    TRY(litryn_line_compose_get(b.spacing.composition, &b.composed));
    b.lines = litryn_line_compose_lines_read(&b.composed);
    TRY(litryn_typesetting_get(b.composed.typesetting, &b.shaped));
    TRY(litryn_line_compose_patch_get(b.spacing.composition, &b.patch));
    if (b.composed.line_count != b.spacing.line_count ||
        b.composed.line_count != b.expansion.line_count ||
        b.composed.line_count != b.tracking.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_margin_protrusion_result *was = request->previous;
    if (request->keep && was && !was->directory.flat && b.patch.from &&
        was->origin == b.patch.from_origin)
    {
        TRY(litryn_margin_protrusion_get(was, &b.was));
        b.was_reader.view = &b.was;
    }
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_margin_protrusion_result),
                        (void **)&b.result));
    *b.result = (litryn_margin_protrusion_result){.allocator = allocator,
                                                  .tracking = request->tracking,
                                                  .stamp = b.patch.stamp,
                                                  .origin = b.patch.origin};
    const litryn_result status = build(&b, allocator);
    if (status != LITRYN_OK || b.report.outcome != LITRYN_MARGIN_PROTRUSION_READY)
    {
        litryn_margin_protrusion_destroy(b.result);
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

void litryn_margin_protrusion_destroy(litryn_margin_protrusion_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_line_directory_destroy(&r->directory);
    litryn_vector_destroy(&r->unused);
    litryn_vector_destroy(&r->lines);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_margin_protrusion_result));
}

litryn_result litryn_margin_protrusion_get(const litryn_margin_protrusion_result *r,
                                           litryn_margin_protrusion_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out =
        (litryn_margin_protrusion_view){.tracking = r->tracking,
                                        .line_count = r->directory.total[LITRYN_LINE_STREAM_LINES],
                                        .aligned_count = r->directory.adjusted,
                                        .directory = &r->directory,
                                        .lines = r->lines.data};
    return LITRYN_OK;
}

bool litryn_margin_protrusion_equal(const litryn_margin_protrusion_result *x,
                                    const litryn_margin_protrusion_result *y)
{
    litryn_margin_protrusion_view xv;
    litryn_margin_protrusion_view yv;
    if (litryn_margin_protrusion_get(x, &xv) != LITRYN_OK ||
        litryn_margin_protrusion_get(y, &yv) != LITRYN_OK || xv.tracking != yv.tracking ||
        xv.line_count != yv.line_count || xv.aligned_count != yv.aligned_count)
    {
        return false;
    }
    litryn_margin_protrusion_reader xr = {.view = &xv};
    litryn_margin_protrusion_reader yr = {.view = &yv};
    for (size_t i = 0; i < xv.line_count; ++i)
    {
        const litryn_margin_protrusion_line a = litryn_margin_protrusion_line_at(&xr, i);
        const litryn_margin_protrusion_line c = litryn_margin_protrusion_line_at(&yr, i);
        if (a.input_line != c.input_line || a.logical_final_advance != c.logical_final_advance ||
            a.left_protrusion != c.left_protrusion || a.right_protrusion != c.right_protrusion ||
            a.optical_advance != c.optical_advance || a.left_cluster != c.left_cluster ||
            a.right_cluster != c.right_cluster || a.left_source != c.left_source ||
            a.right_source != c.right_source || a.left_enabled != c.left_enabled ||
            a.right_enabled != c.right_enabled || a.aligned != c.aligned)
        {
            return false;
        }
    }
    return true;
}
