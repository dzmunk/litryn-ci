#include "affine.h"
#include "layout_unit.h"
#include "path_geometry.h"
#include "test.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Independent oracles: rotation against libm, and booleans against a direct winding count over
 * the operands' flattened polygons, sampled on a grid. Neither shares code with the module. */

#define IN(n) ((litryn_layout_unit)((n) * 4294967296.0))

static bool rotations_match_libm(void)
{
    static const struct
    {
        unsigned long long numerator, denominator;
        bool negative;
        double degrees;
    } cases[] = {{0, 1, false, 0},       {90, 1, false, 90},           {180, 1, false, 180},
                 {270, 1, false, 270},   {360, 1, false, 0},           {30, 1, false, 30},
                 {45, 1, false, 45},     {15, 1, true, -15},           {1, 3, false, 1.0 / 3},
                 {721, 2, false, 360.5}, {89999, 1000, false, 89.999}, {60, 1, false, 60}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        int64_t s, c;
        CHECK(litryn_affine_sincos(cases[i].numerator, cases[i].denominator, cases[i].negative, &s,
                                   &c) == LITRYN_OK);
        const double radians = cases[i].degrees * 3.14159265358979323846 / 180;
        CHECK(fabs((double)s / 4294967296.0 - sin(radians)) < 1e-9);
        CHECK(fabs((double)c / 4294967296.0 - cos(radians)) < 1e-9);
    }
    int64_t s, c;
    CHECK(litryn_affine_sincos(90, 1, false, &s, &c) == LITRYN_OK);
    CHECK(s == LITRYN_AFFINE_ONE && c == 0);
    CHECK(litryn_affine_sincos(30, 1, false, &s, &c) == LITRYN_OK);
    CHECK(s == LITRYN_AFFINE_ONE / 2);
    CHECK(litryn_affine_sincos(1, 0, false, &s, &c) == LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

static bool compose_keeps_the_origin_fixed(void)
{
    int64_t s, c;
    CHECK(litryn_affine_sincos(37, 1, false, &s, &c) == LITRYN_OK);
    const litryn_affine_parts parts = {.translate = {IN(1), IN(2)},
                                       .origin = {IN(3), IN(4)},
                                       .sine = s,
                                       .cosine = c,
                                       .scale = {IN(1.5), IN(0.5)}};
    litryn_affine m;
    CHECK(litryn_affine_compose(&parts, &m) == LITRYN_OK);
    litryn_layout_unit x, y;
    CHECK(litryn_affine_apply(&m, IN(3), IN(4), &x, &y) == LITRYN_OK);
    /* The origin maps to origin + translate, whatever the rotation and scale. */
    CHECK(llabs(x - IN(4)) < 4 && llabs(y - IN(6)) < 4);
    /* Clockwise on the page: +x turns toward +y. */
    CHECK(litryn_affine_apply(&m, IN(4), IN(4), &x, &y) == LITRYN_OK);
    CHECK(x > IN(4) && y > IN(6));
    litryn_affine identity = litryn_affine_identity(), both;
    CHECK(litryn_affine_multiply(&identity, &m, &both) == LITRYN_OK);
    CHECK(!memcmp(&both, &m, sizeof(m)));
    CHECK(litryn_affine_is_identity(&identity) && !litryn_affine_is_identity(&m));
    litryn_affine_parts flat = parts;
    flat.scale[0] = 0;
    CHECK(litryn_affine_compose(&flat, &m) == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_affine huge = {INT64_MAX, 0, 0, INT64_MAX, 0, 0};
    CHECK(litryn_affine_multiply(&huge, &huge, &both) == LITRYN_ERROR_LIMIT);
    return true;
}

static litryn_vector path_vector(void)
{
    litryn_vector v = {0};
    (void)litryn_vector_init(&v, litryn_allocator_system(), sizeof(litryn_path_segment),
                             _Alignof(litryn_path_segment));
    return v;
}

/* Oracle: a segment-by-segment winding count, in doubles, over a dense flattening. */
static int oracle_winding(const litryn_path_segment *segments, size_t count, double px, double py)
{
    int winding = 0;
    double sx = 0, sy = 0, cx = 0, cy = 0;
#define UNIT(v) ((double)(v) / 4294967296.0)
#define EDGE(ax, ay, bx, by) \
    do \
    { \
        const double ax_ = (ax), ay_ = (ay), bx_ = (bx), by_ = (by); \
        if ((ay_ <= py) != (by_ <= py)) \
        { \
            const double t_ = (py - ay_) / (by_ - ay_); \
            if (ax_ + t_ * (bx_ - ax_) > px) \
            { \
                winding += by_ > ay_ ? 1 : -1; \
            } \
        } \
    } while (0)
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_path_segment *s = &segments[i];
        switch (s->verb)
        {
            case LITRYN_PATH_MOVE:
                sx = cx = UNIT(s->x[0]);
                sy = cy = UNIT(s->y[0]);
                break;
            case LITRYN_PATH_LINE:
                EDGE(cx, cy, UNIT(s->x[0]), UNIT(s->y[0]));
                cx = UNIT(s->x[0]);
                cy = UNIT(s->y[0]);
                break;
            case LITRYN_PATH_QUAD:
            case LITRYN_PATH_CUBIC:
            {
                double lx = cx, ly = cy;
                const bool cubic = s->verb == LITRYN_PATH_CUBIC;
                for (int k = 1; k <= 512; ++k)
                {
                    const double t = k / 512.0, u = 1 - t;
                    double nx, ny;
                    if (cubic)
                    {
                        nx = u * u * u * cx + 3 * u * u * t * UNIT(s->x[0]) +
                             3 * u * t * t * UNIT(s->x[1]) + t * t * t * UNIT(s->x[2]);
                        ny = u * u * u * cy + 3 * u * u * t * UNIT(s->y[0]) +
                             3 * u * t * t * UNIT(s->y[1]) + t * t * t * UNIT(s->y[2]);
                    }
                    else
                    {
                        nx = u * u * cx + 2 * u * t * UNIT(s->x[0]) + t * t * UNIT(s->x[1]);
                        ny = u * u * cy + 2 * u * t * UNIT(s->y[0]) + t * t * UNIT(s->y[1]);
                    }
                    EDGE(lx, ly, nx, ny);
                    lx = nx;
                    ly = ny;
                }
                cx = lx;
                cy = ly;
                break;
            }
            case LITRYN_PATH_CLOSE:
                EDGE(cx, cy, sx, sy);
                cx = sx;
                cy = sy;
                break;
        }
    }
    return winding;
}

static bool oracle_near_edge(const litryn_path_segment *segments, size_t count, double px,
                             double py)
{
    /* Disagreement within the flattening tolerance of a boundary is expected: probe around. */
    const double d = 0.002;
    const int w = oracle_winding(segments, count, px, py) != 0;
    return (oracle_winding(segments, count, px + d, py) != 0) != w ||
           (oracle_winding(segments, count, px - d, py) != 0) != w ||
           (oracle_winding(segments, count, px, py + d) != 0) != w ||
           (oracle_winding(segments, count, px, py - d) != 0) != w;
}

static bool agrees(litryn_path_combine_kind kind, const litryn_path_operand *ops, size_t count)
{
    litryn_vector out = path_vector();
    litryn_path_limits limits = {.segments = 4096, .work = 64000000};
    CHECK(litryn_path_combine(kind, ops, count, &limits, &out) == LITRYN_OK);
    const litryn_path_segment *r = out.data;
    size_t compared = 0;
    for (double y = -0.4137; y < 6.5; y += 0.1173)
    {
        for (double x = -0.3911; x < 6.5; x += 0.1091)
        {
            bool near = oracle_near_edge(r, out.length, x, y);
            bool any = false, all = true, others = false;
            for (size_t i = 0; i < count; ++i)
            {
                const int w = oracle_winding(ops[i].segments, ops[i].count, x, y);
                const bool inside = w != 0;
                near = near || oracle_near_edge(ops[i].segments, ops[i].count, x, y);
                any = any || inside;
                all = all && inside;
                others = others || (i && inside);
            }
            if (near)
            {
                continue;
            }
            const int first = oracle_winding(ops[0].segments, ops[0].count, x, y);
            const bool first_inside = first != 0;
            const bool expected = kind == LITRYN_PATH_UNION       ? any
                                  : kind == LITRYN_PATH_INTERSECT ? all
                                                                  : first_inside && !others;
            const bool actual = oracle_winding(r, out.length, x, y) != 0;
            CHECK(expected == actual);
            ++compared;
        }
    }
    CHECK(compared > 1000);
    litryn_vector_destroy(&out);
    return true;
}

static bool booleans_match_the_winding_oracle(void)
{
    litryn_vector a = path_vector(), b = path_vector(), c = path_vector(), d = path_vector();
    CHECK(litryn_path_rectangle(IN(1), IN(1), IN(4), IN(4), &a) == LITRYN_OK);
    CHECK(litryn_path_ellipse(IN(2), IN(2), IN(6), IN(5), &b) == LITRYN_OK);
    /* A self-intersecting star: its centre winds twice, and non-zero fills it. */
    static const int star[5][2] = {{6, 0}, {9, 10}, {1, 4}, {11, 4}, {3, 10}};
    for (size_t i = 0; i <= 5; ++i)
    {
        const litryn_path_segment segment = {.verb = i == 5 ? LITRYN_PATH_CLOSE
                                                     : i    ? LITRYN_PATH_LINE
                                                            : LITRYN_PATH_MOVE,
                                             .x = {i == 5 ? 0 : IN(star[i][0]) / 2},
                                             .y = {i == 5 ? 0 : IN(star[i][1]) / 2}};
        CHECK(litryn_vector_append(&c, &segment, 1) == LITRYN_OK);
    }
    /* Shares edges and a corner with the first rectangle. */
    CHECK(litryn_path_rectangle(IN(1), IN(1), IN(2), IN(4), &d) == LITRYN_OK);
    const litryn_path_operand A = {a.data, a.length}, B = {b.data, b.length},
                              S = {c.data, c.length}, D = {d.data, d.length};
    const litryn_path_combine_kind kinds[] = {LITRYN_PATH_UNION, LITRYN_PATH_INTERSECT,
                                              LITRYN_PATH_SUBTRACT};
    for (size_t k = 0; k < 3; ++k)
    {
        const litryn_path_operand pairs[][2] = {{A, B}, {B, A}, {A, D}, {A, S}, {S, B}};
        for (size_t p = 0; p < 5; ++p)
        {
            CHECK(agrees(kinds[k], pairs[p], 2));
        }
        const litryn_path_operand three[] = {A, B, S};
        CHECK(agrees(kinds[k], three, 3));
    }
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_vector_destroy(&c);
    litryn_vector_destroy(&d);
    return true;
}

static bool exact_cases(void)
{
    litryn_vector a = path_vector(), b = path_vector(), out = path_vector();
    CHECK(litryn_path_rectangle(IN(0), IN(0), IN(2), IN(2), &a) == LITRYN_OK);
    CHECK(litryn_path_rectangle(IN(1), IN(1), IN(3), IN(3), &b) == LITRYN_OK);
    const litryn_path_operand ops[] = {{a.data, a.length}, {b.data, b.length}};
    litryn_path_limits limits = {.segments = 64, .work = 100000};
    CHECK(litryn_path_combine(LITRYN_PATH_INTERSECT, ops, 2, &limits, &out) == LITRYN_OK);
    litryn_layout_unit box[4];
    CHECK(litryn_path_bounds(out.data, out.length, box));
    CHECK(box[0] == IN(1) && box[1] == IN(1) && box[2] == IN(2) && box[3] == IN(2));
    CHECK(out.length == 5); /* One ring of four corners. */
    /* Disjoint intersection is empty: nothing appended. */
    litryn_vector_clear(&b);
    CHECK(litryn_path_rectangle(IN(5), IN(5), IN(6), IN(6), &b) == LITRYN_OK);
    const litryn_path_operand apart[] = {{a.data, a.length}, {b.data, b.length}};
    litryn_vector_clear(&out);
    limits.work = 100000;
    CHECK(litryn_path_combine(LITRYN_PATH_INTERSECT, apart, 2, &limits, &out) == LITRYN_OK);
    CHECK(!out.length);
    /* A rectangle minus itself, and exhausted work and range, append nothing. */
    const litryn_path_operand self[] = {{a.data, a.length}, {a.data, a.length}};
    limits.work = 100000;
    CHECK(litryn_path_combine(LITRYN_PATH_SUBTRACT, self, 2, &limits, &out) == LITRYN_OK);
    CHECK(!out.length);
    limits.work = 2;
    CHECK(litryn_path_combine(LITRYN_PATH_UNION, ops, 2, &limits, &out) == LITRYN_ERROR_LIMIT);
    CHECK(!out.length);
    litryn_vector_clear(&b);
    CHECK(litryn_path_rectangle(IN(0), IN(0), IN(5000), IN(1), &b) == LITRYN_OK);
    const litryn_path_operand far[] = {{a.data, a.length}, {b.data, b.length}};
    limits.work = 100000;
    CHECK(litryn_path_combine(LITRYN_PATH_UNION, far, 2, &limits, &out) == LITRYN_ERROR_LIMIT);
    litryn_path_limits few = {.segments = 3, .work = 100000};
    CHECK(litryn_path_combine(LITRYN_PATH_UNION, ops, 2, &few, &out) == LITRYN_ERROR_LIMIT);
    CHECK(!out.length);
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_vector_destroy(&out);
    return true;
}

static bool allocation_failures_leave_output_alone(void)
{
    litryn_vector a = path_vector(), b = path_vector();
    CHECK(litryn_path_rectangle(IN(0), IN(0), IN(2), IN(2), &a) == LITRYN_OK);
    CHECK(litryn_path_ellipse(IN(1), IN(1), IN(3), IN(3), &b) == LITRYN_OK);
    const litryn_path_operand ops[] = {{a.data, a.length}, {b.data, b.length}};
    for (size_t fail = 0;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail + 1};
        litryn_vector out = {0};
        CHECK(litryn_vector_init(&out, test_allocator_make(&state), sizeof(litryn_path_segment),
                                 _Alignof(litryn_path_segment)) == LITRYN_OK);
        litryn_path_limits limits = {.segments = 4096, .work = 1000000};
        const litryn_result r = litryn_path_combine(LITRYN_PATH_UNION, ops, 2, &limits, &out);
        const bool ok = r == LITRYN_OK;
        CHECK(ok || (r == LITRYN_ERROR_OUT_OF_MEMORY && !out.length));
        litryn_vector_destroy(&out);
        CHECK(!state.live_count);
        if (ok)
        {
            break;
        }
    }
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    return true;
}

/* Rounded corners (LANGUAGE_12 §5): each a quarter circle as one cubic whose handles are the
 * radius times kappa, edges of no length and corners of no radius left out, radii clamped to half
 * the shorter side, and the whole exact under translation. */
static bool rounded_rectangles(void)
{
    litryn_path_segment s[10];
    size_t count = 0;
    /* A quarter inch times 4/3 tan(pi / 8), against libm: 593011234.65 units, rounded once. */
    const litryn_layout_unit r = IN(0.25),
                             k = (litryn_layout_unit)floor(
                                 4.0 / 3.0 * tan(atan(1.0) / 2.0) * (double)IN(0.25) + 0.5);
    const litryn_layout_unit even[4] = {r, r, r, r};
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), even, s, &count) ==
              LITRYN_OK &&
          count == 10);
    CHECK(s[0].verb == LITRYN_PATH_MOVE && s[0].x[0] == IN(1.25) && s[0].y[0] == IN(1));
    CHECK(s[1].verb == LITRYN_PATH_LINE && s[1].x[0] == IN(2.75) && s[1].y[0] == IN(1));
    /* The top-right arc: from (2.75, 1) to (3, 1.25), its handles kappa r along each tangent. */
    CHECK(s[2].verb == LITRYN_PATH_CUBIC && s[2].x[0] == IN(2.75) + k && s[2].y[0] == IN(1) &&
          s[2].x[1] == IN(3) && s[2].y[1] == IN(1.25) - k && s[2].x[2] == IN(3) &&
          s[2].y[2] == IN(1.25));
    CHECK(s[8].verb == LITRYN_PATH_CUBIC && s[8].x[2] == IN(1.25) && s[8].y[2] == IN(1) &&
          s[9].verb == LITRYN_PATH_CLOSE);
    /* No radius anywhere is the plain rectangle's five segments. */
    const litryn_layout_unit none[4] = {0, 0, 0, 0};
    litryn_path_segment plain[5];
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), none, s, &count) ==
              LITRYN_OK &&
          count == 5);
    CHECK(litryn_path_rectangle_segments(IN(1), IN(1), IN(3), IN(2), plain) == LITRYN_OK &&
          !memcmp(s, plain, sizeof(plain)));
    /* Half the shorter side: the short edges vanish, two arcs meet; one corner alone. */
    litryn_layout_unit big[4] = {IN(9), IN(9), IN(9), IN(9)};
    litryn_path_corners_clamp(IN(2), IN(1), big);
    CHECK(big[0] == IN(0.5) && big[3] == IN(0.5));
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), big, s, &count) ==
              LITRYN_OK &&
          count == 8 && s[2].verb == LITRYN_PATH_CUBIC && s[3].verb == LITRYN_PATH_CUBIC &&
          s[4].verb == LITRYN_PATH_LINE);
    const litryn_layout_unit one[4] = {0, 0, r, 0};
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), one, s, &count) ==
              LITRYN_OK &&
          count == 6 && s[3].verb == LITRYN_PATH_CUBIC && s[4].verb == LITRYN_PATH_LINE &&
          s[4].x[0] == IN(1) && s[4].y[0] == IN(2) && s[5].verb == LITRYN_PATH_CLOSE);
    /* Moving the box by whole units moves every point by them. */
    litryn_path_segment moved[10];
    size_t moved_count = 0;
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), even, s, &count) ==
              LITRYN_OK &&
          litryn_path_rounded_rectangle_segments(IN(1) + 7, IN(1) - 3, IN(3) + 7, IN(2) - 3, even,
                                                 moved, &moved_count) == LITRYN_OK &&
          moved_count == count);
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t p = 0; p < 3; ++p)
        {
            CHECK(s[i].verb == moved[i].verb &&
                  (s[i].verb == LITRYN_PATH_CLOSE ||
                   (moved[i].x[p] - s[i].x[p] == (s[i].x[p] || moved[i].x[p] ? 7 : 0) &&
                    moved[i].y[p] - s[i].y[p] == (s[i].y[p] || moved[i].y[p] ? -3 : 0))));
        }
    }
    /* A radius past half the shorter side, or negative, is the caller's to clamp. */
    const litryn_layout_unit wrong[4] = {IN(0.75), 0, 0, 0}, negative[4] = {-1, 0, 0, 0};
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), wrong, s, &count) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), negative, s, &count) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    puts("PASS rounded rectangles: quarter circles from kappa, clamped radii, exact translation");
    return true;
}

static bool same_segment(const litryn_path_segment *a, const litryn_path_segment *b)
{
    bool same = a->verb == b->verb;
    for (size_t p = 0; p < 3; ++p)
    {
        same = same && a->x[p] == b->x[p] && a->y[p] == b->y[p];
    }
    return same;
}

/* A box broken at one edge (a paragraph box across columns, LANGUAGE_12 §6): the rounded outline
 * open there, from the open edge's end round to its start, each corner that closes the same arc as
 * the closed outline's; the open edge's corners must be square. */
static bool rounded_open_outlines(void)
{
    litryn_path_segment closed[10], open[8];
    size_t closed_count = 0, open_count = 0;
    const litryn_layout_unit r = IN(0.25);
    const litryn_layout_unit below[4] = {0, 0, r, r}, above[4] = {r, r, 0, 0};
    /* Open at the top: down the right edge, round the bottom corners, up the left edge. */
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), below, closed,
                                                 &closed_count) == LITRYN_OK &&
          litryn_path_rounded_open_segments(IN(1), IN(1), IN(3), IN(2), below, true, open,
                                            &open_count) == LITRYN_OK &&
          open_count == 6);
    CHECK(open[0].verb == LITRYN_PATH_MOVE && open[0].x[0] == IN(3) && open[0].y[0] == IN(1));
    CHECK(open[1].verb == LITRYN_PATH_LINE && open[1].x[0] == IN(3) && open[1].y[0] == IN(1.75));
    CHECK(open[5].verb == LITRYN_PATH_LINE && open[5].x[0] == IN(1) && open[5].y[0] == IN(1));
    size_t arcs = 0;
    for (size_t i = 0; i < open_count; ++i)
    {
        for (size_t j = 0; open[i].verb == LITRYN_PATH_CUBIC && j < closed_count; ++j)
        {
            arcs += same_segment(&open[i], &closed[j]);
        }
    }
    CHECK(arcs == 2);
    /* Open at the bottom: up the left edge, round the top corners, down the right edge. */
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), above, closed,
                                                 &closed_count) == LITRYN_OK &&
          litryn_path_rounded_open_segments(IN(1), IN(1), IN(3), IN(2), above, false, open,
                                            &open_count) == LITRYN_OK &&
          open_count == 6 && open[0].x[0] == IN(1) && open[0].y[0] == IN(2) &&
          open[1].y[0] == IN(1.25) && open[5].x[0] == IN(3) && open[5].y[0] == IN(2));
    arcs = 0;
    for (size_t i = 0; i < open_count; ++i)
    {
        for (size_t j = 0; open[i].verb == LITRYN_PATH_CUBIC && j < closed_count; ++j)
        {
            arcs += same_segment(&open[i], &closed[j]);
        }
    }
    CHECK(arcs == 2);
    /* A rounded corner on the open edge, or a radius past half the shorter side, refuses. */
    CHECK(litryn_path_rounded_open_segments(IN(1), IN(1), IN(3), IN(2), above, true, open,
                                            &open_count) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_path_rounded_open_segments(IN(1), IN(1), IN(3), IN(2), below, false, open,
                                            &open_count) == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_layout_unit wide[4] = {0, 0, IN(0.75), 0};
    CHECK(litryn_path_rounded_open_segments(IN(1), IN(1), IN(3), IN(2), wide, true, open,
                                            &open_count) == LITRYN_ERROR_INVALID_ARGUMENT);
    puts(
        "PASS rounded outlines open at a break: the closed outline's arcs, the open edge left out");
    return true;
}

/* One rounded corner's arc (an edge's line on a rounded box, LANGUAGE_12 §5): each corner's whole
 * arc is the rounded rectangle's, about its centre; its halves meet at one middle on the corner's
 * diagonal, within a unit of the exact split, and reproduce the arc's ends; translation is exact.
 */
static bool corner_arcs(void)
{
    const litryn_layout_unit r = IN(0.25);
    const litryn_layout_unit even[4] = {r, r, r, r};
    litryn_path_segment rounded[10];
    size_t count = 0;
    CHECK(litryn_path_rounded_rectangle_segments(IN(1), IN(1), IN(3), IN(2), even, rounded,
                                                 &count) == LITRYN_OK &&
          count == 10);
    /* Corner c's arc in the closed outline: top-right, bottom-right, bottom-left, top-left. */
    static const size_t at[4] = {8, 2, 4, 6};
    const litryn_layout_unit centre[4][2] = {
        {IN(1.25), IN(1.25)}, {IN(2.75), IN(1.25)}, {IN(2.75), IN(1.75)}, {IN(1.25), IN(1.75)}};
    for (unsigned c = 0; c < 4; ++c)
    {
        litryn_path_segment whole, halves[2], moved[2];
        CHECK(litryn_path_corner_arc(centre[c][0], centre[c][1], r, c, false, &whole) ==
                  LITRYN_OK &&
              same_segment(&whole, &rounded[at[c]]));
        CHECK(litryn_path_corner_arc(centre[c][0], centre[c][1], r, c, true, halves) == LITRYN_OK);
        CHECK(halves[0].verb == LITRYN_PATH_CUBIC && halves[1].verb == LITRYN_PATH_CUBIC &&
              halves[1].x[2] == whole.x[2] && halves[1].y[2] == whole.y[2]);
        /* The middle: half a quarter turn round, on the diagonal, r / sqrt(2) from the centre. */
        const double reach = (double)r / sqrt(2.0);
        const double dx = (double)(halves[0].x[2] - centre[c][0]),
                     dy = (double)(halves[0].y[2] - centre[c][1]);
        CHECK(fabs(fabs(dx) - reach) < 2.0 && fabs(fabs(dy) - reach) < 2.0);
        CHECK((dx < 0) == (c == 0 || c == 3) && (dy < 0) == (c < 2));
        /* Each half is the arc's own: the first's handle on the arc's first tangent. */
        const litryn_path_segment *before = c == 0 ? &rounded[7] : &rounded[at[c] - 1];
        const size_t end = before->verb == LITRYN_PATH_CUBIC ? 2 : 0;
        CHECK((halves[0].x[0] == before->x[end] || halves[0].y[0] == before->y[end]));
        CHECK(litryn_path_corner_arc(centre[c][0] + 7, centre[c][1] - 3, r, c, true, moved) ==
              LITRYN_OK);
        for (size_t h = 0; h < 2; ++h)
        {
            for (size_t p = 0; p < 3; ++p)
            {
                CHECK(moved[h].x[p] - halves[h].x[p] == 7 && moved[h].y[p] - halves[h].y[p] == -3);
            }
        }
    }
    litryn_path_segment out[2];
    CHECK(litryn_path_corner_arc(0, 0, 0, 0, false, out) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_path_corner_arc(0, 0, r, 4, false, out) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_path_corner_arc(INT64_C(1) << 59, 0, r, 0, true, out) == LITRYN_ERROR_LIMIT);
    puts("PASS corner arcs: a rounded rectangle's corner, split at its middle on the diagonal");
    return true;
}

/* The flattening a raster reads: edges on the grid, each outline closed, curves within the
 * tolerance of the curve, a limit leaving the edges as they were. */
static bool flattened_edges(void)
{
    litryn_vector edges;
    CHECK(litryn_vector_init(&edges, litryn_allocator_system(), sizeof(litryn_path_edge),
                             _Alignof(litryn_path_edge)) == LITRYN_OK);
    litryn_path_segment r[5];
    CHECK(litryn_path_rectangle_segments(IN(1), IN(2), IN(3), IN(2.5), r) == LITRYN_OK);
    /* An open outline (no CLOSE) is closed too. */
    CHECK(litryn_path_flatten(r, 4, 100, &edges) == LITRYN_OK && edges.length == 4);
    const litryn_path_edge *e = edges.data;
    CHECK(e[0].x[0] == 65536 && e[0].y[0] == 2 * 65536 && e[0].x[1] == 3 * 65536 &&
          e[3].x[1] == 65536 && e[3].y[1] == 2 * 65536);
    /* An ellipse: every point within the tolerance of the true ellipse, end to end. */
    litryn_path_segment ellipse[6];
    CHECK(litryn_path_ellipse_segments(0, 0, IN(2), IN(1), ellipse) == LITRYN_OK);
    litryn_vector_clear(&edges);
    CHECK(litryn_path_flatten(ellipse, 6, 100000, &edges) == LITRYN_OK && edges.length > 16);
    e = edges.data;
    for (size_t k = 0; k < edges.length; ++k)
    {
        const double x = (double)e[k].x[0] / 65536.0 - 1, y = (double)e[k].y[0] / 65536.0 - 0.5;
        CHECK(fabs(sqrt(x * x + y * y * 4) - 1) < 0.002);
        CHECK(e[k].x[1] == e[(k + 1) % edges.length].x[0] &&
              e[k].y[1] == e[(k + 1) % edges.length].y[0]);
    }
    const size_t kept = edges.length;
    CHECK(litryn_path_flatten(ellipse, 6, kept + 3, &edges) == LITRYN_ERROR_LIMIT &&
          edges.length == kept);
    litryn_vector_destroy(&edges);
    puts("PASS flattened edges: closed outlines on the grid, within tolerance, limits atomic");
    return true;
}

/* The extremes of a one-axis Bezier by its derivative's roots in long double: the oracle. */
static void oracle_extremes(const double *p, size_t n, long double *low, long double *high)
{
    long double a = 0, b = 0, c = 0; /* The derivative, a t^2 + b t + c. */
    if (n == 4)
    {
        a = 3.0L * (-(long double)p[0] + 3.0L * p[1] - 3.0L * p[2] + p[3]);
        b = 6.0L * ((long double)p[0] - 2.0L * p[1] + p[2]);
        c = 3.0L * ((long double)p[1] - p[0]);
    }
    else
    {
        b = 2.0L * ((long double)p[0] - 2.0L * p[1] + p[2]);
        c = 2.0L * ((long double)p[1] - p[0]);
    }
    long double roots[2];
    size_t found = 0;
    if (fabsl(a) < 1e-9L)
    {
        if (fabsl(b) > 1e-9L)
        {
            roots[found++] = -c / b;
        }
    }
    else
    {
        const long double d = b * b - 4 * a * c;
        if (d >= 0)
        {
            roots[found++] = (-b + sqrtl(d)) / (2 * a);
            roots[found++] = (-b - sqrtl(d)) / (2 * a);
        }
    }
    *low = *high = p[0] < p[n - 1] ? p[0] : p[n - 1];
    *high = p[0] > p[n - 1] ? p[0] : p[n - 1];
    for (size_t k = 0; k < found; ++k)
    {
        const long double t = roots[k], u = 1 - t;
        if (t <= 0 || t >= 1)
        {
            continue;
        }
        const long double v = n == 4 ? u * u * u * p[0] + 3 * u * u * t * p[1] +
                                           3 * u * t * t * p[2] + t * t * t * p[3]
                                     : u * u * p[0] + 2 * u * t * p[1] + t * t * p[2];
        *low = v < *low ? v : *low;
        *high = v > *high ? v : *high;
    }
}

/* A curve's box is its extremes, never inside them and at most three units outside, against the
 * root oracle over random quads and cubics, near and far from the origin; handles within the ends,
 * as an ellipse's, leave the box exact. */
static bool curve_bounds_match_the_extremes(void)
{
    uint64_t seed = 0x9e3779b97f4a7c15u;
    for (size_t trial = 0; trial < 20000; ++trial)
    {
        litryn_path_segment path[2] = {{.verb = LITRYN_PATH_MOVE}, {0}};
        const bool cubic = trial % 2;
        path[1].verb = cubic ? LITRYN_PATH_CUBIC : LITRYN_PATH_QUAD;
        const unsigned bits = trial % 3 == 0 ? 20u : trial % 3 == 1 ? 34u : 44u;
        double px[4], py[4];
        for (size_t k = 0; k < (cubic ? 4u : 3u); ++k)
        {
            int64_t v[2];
            for (size_t axis = 0; axis < 2; ++axis)
            {
                seed = seed * 6364136223846793005u + 1442695040888963407u;
                v[axis] = (int64_t)(seed >> (64 - bits)) - (INT64_C(1) << (bits - 1));
            }
            if (k == 0)
            {
                path[0].x[0] = v[0];
                path[0].y[0] = v[1];
            }
            else
            {
                path[1].x[k - 1] = v[0];
                path[1].y[k - 1] = v[1];
            }
            px[k] = (double)v[0];
            py[k] = (double)v[1];
        }
        int64_t box[4];
        CHECK(litryn_path_bounds(path, 2, box));
        long double lo[2], hi[2];
        oracle_extremes(px, cubic ? 4 : 3, &lo[0], &hi[0]);
        oracle_extremes(py, cubic ? 4 : 3, &lo[1], &hi[1]);
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const long double slack = 1e-3L;        /* The oracle's own rounding. */
            const long double over = cubic ? 3 : 1; /* A quadratic's only rounded outward. */
            if (!((long double)box[axis] <= lo[axis] + slack &&
                  (long double)box[axis] >= lo[axis] - over - slack &&
                  (long double)box[axis + 2] >= hi[axis] - slack &&
                  (long double)box[axis + 2] <= hi[axis] + over + slack))
            {
                fprintf(stderr, "trial %zu axis %zu: %lld..%lld, oracle %.3Lf..%.3Lf\n", trial,
                        axis, (long long)box[axis], (long long)box[axis + 2], lo[axis], hi[axis]);
                return false;
            }
        }
    }
    /* A symmetric arc: its apex, half its handle's height, not the handle; a quadratic's exactly.
     */
    const int64_t I = INT64_C(1) << 32;
    const litryn_path_segment arc[2] = {
        {.verb = LITRYN_PATH_MOVE, .x = {0}, .y = {0}},
        {.verb = LITRYN_PATH_QUAD, .x = {I, 2 * I}, .y = {2 * I, 0}}};
    int64_t box[4];
    CHECK(litryn_path_bounds(arc, 2, box));
    CHECK(box[0] == 0 && box[1] == 0 && box[2] == 2 * I && box[3] == I);
    /* An ellipse's handles lie on its box: exact. */
    litryn_path_segment ring[6];
    CHECK(litryn_path_ellipse_segments(-3 * I, I, 5 * I, 2 * I, ring) == LITRYN_OK);
    CHECK(litryn_path_bounds(ring, 6, box));
    CHECK(box[0] == -3 * I && box[1] == I && box[2] == 5 * I && box[3] == 2 * I);
    puts("PASS curve bounds: each curve's extremes, never inside; a quadratic's within a unit, a "
         "cubic's within three");
    return true;
}

int main(void)
{
    return flattened_edges() && rotations_match_libm() && compose_keeps_the_origin_fixed() &&
                   booleans_match_the_winding_oracle() && exact_cases() &&
                   allocation_failures_leave_output_alone() && rounded_rectangles() &&
                   rounded_open_outlines() && corner_arcs() && curve_bounds_match_the_extremes()
               ? 0
               : 1;
}
