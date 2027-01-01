#ifndef LITRYN_TEST_BLOCK_GEOMETRY_FIXTURE_H
#define LITRYN_TEST_BLOCK_GEOMETRY_FIXTURE_H
#include "fixed_line_geometry_fixture.h"
#include "line_geometry.h"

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
    litryn_line_geometry *g;
    litryn_line_geometry_work work; /* What every read of a geometry of its lines did. */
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

/* What c's protruded lines are measured by, with the space `space` gives; none without it. */
static litryn_result geometry_of(chain *c, litryn_line_geometry_space_fn space, void *user,
                                 litryn_line_geometry **out)
{
    const litryn_line_geometry_request g = {.protrusion = c->p.result,
                                            .font_metrics = metrics,
                                            .font_metrics_user = c,
                                            .strut = strut,
                                            .strut_user = c,
                                            .space = space,
                                            .space_user = user,
                                            .work = &c->work};
    return litryn_line_geometry_create(litryn_allocator_system(), &g, out);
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
    CHECK(geometry_of(c, NULL, NULL, &c->g) == LITRYN_OK);
    return true;
}

static void release(chain *c)
{
    litryn_line_geometry_destroy(c->g);
    litryn_margin_protrusion_destroy(c->p.result);
    litryn_tracking_destroy(c->t.result);
    litryn_font_expansion_destroy(c->e.result);
    litryn_justification_destroy(c->j.result);
}

/* Every line as it is measured and every paragraph's space, folded; zero where one is refused. */
static uint64_t geometry_hash(const litryn_line_geometry *g)
{
    litryn_line_geometry_reader r;
    uint64_t h = 0;
    if (litryn_line_geometry_read(g, &r) != LITRYN_OK)
    {
        return 0;
    }
    for (size_t i = 0; i < r.composed.line_count; ++i)
    {
        litryn_line_geometry_line line;
        if (litryn_line_geometry_line_at(&r, i, &line) != LITRYN_OK)
        {
            return 0;
        }
        h = bytes(h, &line, sizeof(line));
    }
    for (size_t i = 0; i < r.composed.paragraph_count; ++i)
    {
        litryn_line_geometry_space space;
        if (litryn_line_geometry_space_at(&r, i, &space) != LITRYN_OK)
        {
            return 0;
        }
        h = bytes(h, &space, sizeof(space));
    }
    return h;
}

static uint64_t lower_snapshot(const litryn_line_compose_view *cv, const chain *c)
{
    uint64_t h = hash(snapshot(cv, &c->jv), expansion_snapshot(&c->ev));
#define S(v, f, n) h = bytes(h, (v).f, (v).n * sizeof(*(v).f))
    /* Unadjusted lines live in the expansion snapshot above. */
    h = hash(h, c->tv.line_count);
    h = hash(h, c->tv.overfull_lines);
    if (c->tv.lines)
    {
        S(c->tv, lines, line_count);
    }
    S(c->tv, opportunities, opportunity_count);
    S(c->tv, adjustments, adjustment_count);
    S(c->pv, lines, line_count);
    h = hash(h, geometry_hash(c->g));
#undef S
    return h;
}

#endif
