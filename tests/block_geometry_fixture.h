#ifndef LITRYN_TEST_BLOCK_GEOMETRY_FIXTURE_H
#define LITRYN_TEST_BLOCK_GEOMETRY_FIXTURE_H
#include "block_layout.h"
#include "fixed_line_geometry_fixture.h"

typedef struct chain
{
    litryn_justification_report j;
    litryn_justification_view jv;
    litryn_font_expansion_report e;
    litryn_font_expansion_view ev;
    litryn_tracking_report t;
    litryn_tracking_view tv;
    litryn_margin_protrusion_report p;
    litryn_margin_protrusion_view pv;
    litryn_line_geometry_report g;
    litryn_line_geometry_view gv;
    size_t metrics, struts;
} chain;

static litryn_result metrics(void *user, const litryn_line_geometry_font_metrics_request *q,
                             litryn_line_geometry_font_metrics *out)
{
    chain *c = user;
    ++c->metrics;
    *out = (litryn_line_geometry_font_metrics){q->face.value == 2 ? 14 : 8, 3};
    return LITRYN_OK;
}

static litryn_result strut(void *user, const litryn_line_geometry_strut_request *q,
                           litryn_line_geometry_strut *out)
{
    chain *c = user;
    ++c->struts;
    *out = q->paragraph % 2
               ? (litryn_line_geometry_strut){.above_baseline = 18, .below_baseline = 12}
               : (litryn_line_geometry_strut){.above_baseline = 12, .below_baseline = 8};
    return LITRYN_OK;
}

static litryn_result track(void *user, const litryn_tracking_policy_request *q,
                           litryn_tracking_capacity *out)
{
    (void)user;
    (void)q;
    *out = (litryn_tracking_capacity){true, 2, 2};
    return LITRYN_OK;
}

static litryn_result optical(void *user, const litryn_margin_protrusion_policy_request *q,
                             litryn_margin_protrusion_limit *out)
{
    (void)user;
    *out = (litryn_margin_protrusion_limit){.enabled = true,
                                            .amount = q->geometry.expanded_advance / 8};
    return LITRYN_OK;
}

static bool derive(const litryn_line_compose_result *composition, bool adjusted, chain *c)
{
    CHECK(justify(composition, adjusted ? 2 : 0, &c->j, &c->jv));
    litryn_font_expansion_request e = {.justification = c->j.result,
                                       .policy = adjusted ? expansion_policy : NULL};
    CHECK(litryn_font_expansion_build(litryn_allocator_system(), &e, &c->e) == LITRYN_OK &&
          c->e.result);
    CHECK(litryn_font_expansion_get(c->e.result, &c->ev) == LITRYN_OK);
    litryn_tracking_request t = {.expansion = c->e.result, .policy = adjusted ? track : NULL};
    CHECK(litryn_tracking_build(litryn_allocator_system(), &t, &c->t) == LITRYN_OK && c->t.result);
    CHECK(litryn_tracking_get(c->t.result, &c->tv) == LITRYN_OK);
    litryn_margin_protrusion_request p = {.tracking = c->t.result,
                                          .policy = adjusted ? optical : NULL};
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &p, &c->p) == LITRYN_OK &&
          c->p.result);
    CHECK(litryn_margin_protrusion_get(c->p.result, &c->pv) == LITRYN_OK);
    litryn_line_geometry_request g = {.protrusion = c->p.result,
                                      .font_metrics = metrics,
                                      .font_metrics_user = c,
                                      .strut = strut,
                                      .strut_user = c};
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &g, &c->g) == LITRYN_OK &&
          c->g.result);
    CHECK(litryn_line_geometry_get(c->g.result, &c->gv) == LITRYN_OK);
    return true;
}

static void release(chain *c)
{
    litryn_line_geometry_destroy(c->g.result);
    litryn_margin_protrusion_destroy(c->p.result);
    litryn_tracking_destroy(c->t.result);
    litryn_font_expansion_destroy(c->e.result);
    litryn_justification_destroy(c->j.result);
}

static uint64_t lower_snapshot(const litryn_line_compose_view *cv, const chain *c)
{
    uint64_t h = hash(snapshot(cv, &c->jv), expansion_snapshot(&c->ev));
#define S(v, f, n) h = bytes(h, (v).f, (v).n * sizeof(*(v).f))
    /* Unadjusted lines live in the expansion snapshot above. */
    h = hash(h, c->tv.line_count);
    h = hash(h, c->tv.overfull_lines);
    if (c->tv.records)
    {
        S(c->tv, records, line_count);
    }
    S(c->tv, opportunities, opportunity_count);
    S(c->tv, adjustments, adjustment_count);
    S(c->pv, lines, line_count);
    S(c->pv, adjustments, adjustment_count);
    S(c->gv, paragraphs, paragraph_count);
    S(c->gv, lines, line_count);
    S(c->gv, fragments, fragment_count);
#undef S
    return h;
}

#endif
