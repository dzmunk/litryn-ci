#ifndef LITRYN_TEST_FIXED_LINE_GEOMETRY_FIXTURE_H
#define LITRYN_TEST_FIXED_LINE_GEOMETRY_FIXTURE_H
#include "font_expansion.h"
#include "line_composition_fixture.h"

static uint64_t hash(uint64_t h, uint64_t v)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        h ^= (v >> (i * 8)) & 255;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t bytes(uint64_t h, const void *p, size_t n)
{
    const unsigned char *b = p;
    for (size_t i = 0; i < n; ++i)
        h = hash(h, b[i]);
    return h;
}

static uint64_t snapshot(const litryn_line_compose_view *c, const litryn_justification_view *j)
{
    uint64_t h = 0;
#define SNAP(v, p, n) h = bytes(h, (v)->p, (v)->n * sizeof(*(v)->p))
    SNAP(c, display_utf8, display_length);
    SNAP(c, line_array, line_count);
    SNAP(c, runs, run_count);
    for (size_t i = 0; i < c->glyph_count; ++i)
    {
        const litryn_typesetting_glyph g = litryn_line_compose_glyph_at(c, i);
        h = bytes(h, &g, sizeof g);
    }
    for (size_t i = 0; i < c->cluster_count; ++i)
    {
        const litryn_line_compose_cluster k = litryn_line_compose_cluster_at(c, i);
        h = bytes(h, &k, sizeof k);
    }
    SNAP(c, mappings, mapping_count);
    SNAP(c, bidi_array, bidi_run_count);
    SNAP(c, visual_clusters, visual_cluster_count);
    SNAP(j, lines, line_count);
    SNAP(j, opportunities, opportunity_count);
    SNAP(j, adjustments, adjustment_count);
#undef SNAP
    return h;
}

static litryn_result spaces(void *user, const litryn_spacing_policy_request *q,
                            litryn_spacing_capacity *out)
{
    (void)q;
    int64_t v = *(int64_t *)user;
    *out = (litryn_spacing_capacity){.adjustable = true, .stretch = v, .shrink = v};
    return LITRYN_OK;
}

static bool justify(const litryn_line_compose_result *c, int64_t cap,
                    litryn_justification_report *j, litryn_justification_view *v)
{
    litryn_justification_request q = {
        .composition = c, .policy = cap ? spaces : NULL, .policy_user = &cap};
    CHECK(litryn_justification_build(litryn_allocator_system(), &q, j) == LITRYN_OK && j->result);
    CHECK(litryn_justification_get(j->result, v) == LITRYN_OK);
    return true;
}

static bool planned(setup *s, backend *b, size_t boundary, int64_t measure,
                    litryn_line_compose_report *c, litryn_line_compose_view *v)
{
    size_t index = SIZE_MAX;
    for (size_t i = 0; i < s->bv.opportunity_count; ++i)
        if (litryn_linebreak_opportunity_at(&s->bv, &(litryn_linebreak_paragraph){0}, i)
                .logical_boundary == boundary)
            index = i;
    CHECK(index != SIZE_MAX);
    litryn_line_plan_line lines[2] = {{.visible_end = boundary,
                                       .consumed_boundary = boundary,
                                       .end = LITRYN_LINEFLOW_SOFT_WRAP,
                                       .source_index = index},
                                      {.logical_start = boundary,
                                       .visible_end = s->text.utf8_length,
                                       .consumed_boundary = s->text.utf8_length,
                                       .end = LITRYN_LINEFLOW_PARAGRAPH_END,
                                       .source_index = s->bv.opportunity_count - 1}};
    litryn_line_plan plan = {.linebreak = s->breaks.result, .lines = lines, .line_count = 2};
    litryn_line_compose_request q = request(s, b, measure);
    CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &q, &plan, c) == LITRYN_OK &&
          c->result);
    CHECK(litryn_line_compose_get(c->result, v) == LITRYN_OK);
    return true;
}

static litryn_result expansion_policy(void *user, const litryn_font_expansion_policy_request *q,
                                      litryn_font_expansion_limit *out)
{
    (void)user;
    (void)q;
    *out = (litryn_font_expansion_limit){
        .adjustable = true, .stretch_ppm = 500000, .shrink_ppm = 500000};
    return LITRYN_OK;
}

static uint64_t expansion_snapshot(const litryn_font_expansion_view *v)
{
    uint64_t h = 0;
    h = bytes(h, v->lines, v->line_count * sizeof(*v->lines));
    h = bytes(h, v->opportunities, v->opportunity_count * sizeof(*v->opportunities));
    return bytes(h, v->adjustments, v->adjustment_count * sizeof(*v->adjustments));
}

/* Independent edge oracle tests every suppression range, not the production suffix
 * summary. It deliberately scans all visual clusters to derive the outer pair. */
#endif
