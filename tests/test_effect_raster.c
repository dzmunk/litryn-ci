#include "effect_raster.h"
#include "pdf.h"
#include "resource_digest.h"
#include "test.h"
#ifdef LITRYN_TEST_ZLIB
#include <zlib.h>
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The effect raster (effect_raster.h): the grid's resolution and box from the blur, coverage
 * against its oracle (every sample tested on its own against every edge) on shapes, rules, clips,
 * nesting, transforms and seeded random outlines, exact pixels where the answer is known, the
 * blur against its oracle (every pass summed afresh) for every box size, the PNG read back byte
 * for byte, refusals, every allocation failing in turn, and a pinned digest of one rendered
 * effect, which every host (native and Wasm) must reproduce. */

#define IN(v) ((int64_t)((v) * 4294967296.0)) /* inches, Q31.32 */
#define ONE LITRYN_AFFINE_ONE

static litryn_affine identity(void)
{
    return litryn_affine_identity();
}

static void rectangle(litryn_path_segment out[5], double l, double t, double r, double b)
{
    CHECK(litryn_path_rectangle_segments(IN(l), IN(t), IN(r), IN(b), out) == LITRYN_OK);
}

static litryn_effect_item fill(const litryn_path_segment *p, size_t n, bool even_odd)
{
    return (litryn_effect_item){.op = LITRYN_EFFECT_FILL,
                                .matrix = identity(),
                                .path = p,
                                .count = n,
                                .even_odd = even_odd};
}

static litryn_effect_item open_scope(const litryn_path_segment *clip, size_t n, bool clipped,
                                     bool even_odd, double opacity)
{
    return (litryn_effect_item){.op = LITRYN_EFFECT_OPEN,
                                .matrix = identity(),
                                .path = clip,
                                .count = n,
                                .clipped = clipped,
                                .even_odd = even_odd,
                                .opacity = (int64_t)(opacity * 4294967296.0)};
}

static const litryn_effect_item close_scope = {.op = LITRYN_EFFECT_CLOSE};

/* A grid with no blur room: `width` by `height` pixels of `step`/1200 in from `origin`. */
static litryn_effect_grid grid(int64_t x, int64_t y, unsigned step, uint32_t w, uint32_t h,
                               unsigned box)
{
    return (litryn_effect_grid){
        .origin = {x, y}, .step = step, .box = box, .width = w, .height = h};
}

/* Coverage by both, which agree byte for byte; returned in `out`. */
static void covered(const litryn_effect_item *items, size_t count, const litryn_effect_grid *g,
                    unsigned char *out)
{
    const size_t n = (size_t)g->width * g->height;
    unsigned char *reference = malloc(n);
    CHECK(reference);
    test_allocator_state s1 = {0}, s2 = {0};
    CHECK(litryn_effect_coverage(test_allocator_make(&s1), items, count, g, out) == LITRYN_OK);
    CHECK(litryn_effect_coverage_reference(test_allocator_make(&s2), items, count, g, reference) ==
          LITRYN_OK);
    CHECK(!memcmp(out, reference, n));
    CHECK(!s1.live_count && !s2.live_count && !s1.metadata_error && !s2.metadata_error);
    free(reference);
}

static void plan_checks(void)
{
    /* 1mm: a pixel of 12/1200 in (blur / 4 is 11.8), sigma 1.9685 pixels, box 4. */
    const int64_t content[4] = {IN(1), IN(1), IN(2), IN(1.5)};
    const int64_t mm = (int64_t)((double)ONE / 25.4);
    litryn_effect_grid g;
    CHECK(litryn_effect_plan(content, mm, &g) == LITRYN_OK);
    CHECK(g.step == 12 && g.box == 4);
    /* 100 px per inch: content 100 by 50, and 3 * 2 + 1 more on each side. */
    CHECK(g.origin[0] == 100 - 7 && g.origin[1] == 100 - 7 && g.width == 114 && g.height == 64);
    int64_t box[4];
    CHECK(litryn_effect_place(&g, box) == LITRYN_OK);
    /* Each edge is the nearest unit to its exact place: 93/100 in, 207/100 in. */
    CHECK(llabs(box[0] - (int64_t)(0.93 * 4294967296.0 + 0.5)) <= 1);
    CHECK(llabs(box[2] - (int64_t)(2.07 * 4294967296.0 + 0.5)) <= 1);
    CHECK(llabs(box[3] - (int64_t)(1.57 * 4294967296.0 + 0.5)) <= 1);
    /* A fine blur keeps 1/300 in; a wide one 33/1200 in. */
    CHECK(litryn_effect_plan(content, IN(0.001), &g) == LITRYN_OK && g.step == 4 && g.box == 1);
    CHECK(litryn_effect_plan(content, IN(1), &g) == LITRYN_OK && g.step == 33);
    /* sigma = 0.5in / (33/1200in) = 18.18 px: box floor(18.18 * 1.87997 + 0.5) = 34. */
    CHECK(g.box == 34);
    /* Odd and even boxes both come about. */
    bool odd = false, even = false;
    for (int k = 1; k < 200; ++k)
    {
        CHECK(litryn_effect_plan(content, IN(0.01 * k), &g) == LITRYN_OK);
        odd = odd || g.box % 2;
        even = even || !(g.box % 2);
    }
    CHECK(odd && even);
    /* Refusals: no blur, a negative one, past 256in, past the side, a box turned inside out. */
    litryn_effect_grid kept = g;
    CHECK(litryn_effect_plan(content, 0, &g) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_effect_plan(content, -mm, &g) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_effect_plan(content, IN(257), &g) == LITRYN_ERROR_LIMIT);
    const int64_t thin[4] = {0, 0, IN(700), IN(0.1)}; /* 70000 px across */
    CHECK(litryn_effect_plan(thin, mm, &g) == LITRYN_ERROR_LIMIT);
    const int64_t backward[4] = {IN(2), 0, IN(1), IN(1)};
    CHECK(litryn_effect_plan(backward, mm, &g) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&g, &kept, sizeof(g)));
    /* No count of pixels: 3000 x 3000 px at 1mm, a Letter page at the finest step (2550 x 3300 px
     * and the blur's room), and 65536 px on a side exactly. */
    const int64_t wide[4] = {0, 0, IN(30), IN(30)};
    CHECK(litryn_effect_plan(wide, mm, &g) == LITRYN_OK && g.width > 3000 && g.height > 3000);
    const int64_t letter[4] = {0, 0, IN(8.5), IN(11)};
    CHECK(litryn_effect_plan(letter, IN(0.01), &g) == LITRYN_OK && g.step == 4 &&
          g.width == 2550 + 2 * (3 * (g.box / 2) + 1) &&
          g.height == 3300 + 2 * (3 * (g.box / 2) + 1));
    const int64_t edge[4] = {0, 0, IN(218.4), IN(0.1)};
    CHECK(litryn_effect_plan(edge, IN(0.001), &g) == LITRYN_OK && g.width <= LITRYN_EFFECT_SIDE &&
          g.width > 65500);
    const int64_t past[4] = {0, 0, IN(218.5), IN(0.1)};
    CHECK(litryn_effect_plan(past, IN(0.001), &g) == LITRYN_ERROR_LIMIT);
}

static void exact_checks(void)
{
    /* 1/100 in pixels (step 12). A rectangle on pixel edges: 255 inside, 0 outside. */
    litryn_effect_grid g = grid(0, 0, 12, 8, 6, 1);
    litryn_path_segment r[5];
    rectangle(r, 0.02, 0.01, 0.05, 0.04);
    const litryn_effect_item one = fill(r, 5, false);
    unsigned char a[48];
    covered(&one, 1, &g, a);
    for (int y = 0; y < 6; ++y)
    {
        for (int x = 0; x < 8; ++x)
        {
            CHECK(a[y * 8 + x] == (x >= 2 && x < 5 && y >= 1 && y < 4 ? 255 : 0));
        }
    }
    /* Half a pixel across: 8 of 16 samples, 127.5 rounded up. */
    rectangle(r, 0.02, 0.01, 0.025, 0.02);
    covered(&one, 1, &g, a);
    CHECK(a[1 * 8 + 2] == 128 && a[1 * 8 + 3] == 0 && a[2 * 8 + 2] == 0);
    /* A quarter: 4 samples, 63.75 to 64. */
    rectangle(r, 0.02, 0.01, 0.025, 0.015);
    covered(&one, 1, &g, a);
    CHECK(a[1 * 8 + 2] == 64);
    /* The grid's origin moves the content. */
    g.origin[0] = 1;
    rectangle(r, 0.02, 0.01, 0.05, 0.04);
    covered(&one, 1, &g, a);
    CHECK(a[1 * 8 + 0] == 0 && a[1 * 8 + 1] == 255 && a[1 * 8 + 3] == 255 && a[1 * 8 + 4] == 0);
    g.origin[0] = 0;
    /* A scope at half opacity: 50% of 255 is 128; two overlapping halves 75%: 191. */
    litryn_path_segment r2[5];
    rectangle(r, 0.0, 0.0, 0.04, 0.06);
    rectangle(r2, 0.02, 0.0, 0.08, 0.06);
    const litryn_effect_item halves[] = {
        open_scope(NULL, 0, false, false, 0.5), fill(r, 5, false),  close_scope,
        open_scope(NULL, 0, false, false, 0.5), fill(r2, 5, false), close_scope};
    covered(halves, 6, &g, a);
    CHECK(a[0] == 128 && a[3] == 191 && a[7] == 128);
    /* In one scope the two are one opaque union, then halved. */
    const litryn_effect_item union_[] = {open_scope(NULL, 0, false, false, 0.5), fill(r, 5, false),
                                         fill(r2, 5, false), close_scope};
    covered(union_, 4, &g, a);
    CHECK(a[0] == 128 && a[3] == 128 && a[7] == 128);
    /* A clip with no outline clips everything; a clip to the left half keeps the left half. */
    const litryn_effect_item none[] = {open_scope(NULL, 0, true, false, 1), fill(r, 5, false),
                                       close_scope};
    covered(none, 3, &g, a);
    for (int k = 0; k < 48; ++k)
    {
        CHECK(!a[k]);
    }
    litryn_path_segment c[5];
    rectangle(c, 0.0, 0.0, 0.03, 0.06);
    const litryn_effect_item clipped[] = {open_scope(c, 5, true, false, 1), fill(r2, 5, false),
                                          close_scope};
    covered(clipped, 3, &g, a);
    CHECK(a[1] == 0 && a[2] == 255 && a[3] == 0 && a[5] == 0);
}

/* A pentagram: its centre is inside non-zero and outside even-odd. */
static size_t star(litryn_path_segment *out, double cx, double cy, double radius)
{
    static const double x[5] = {0, 0.951057, 0.587785, -0.587785, -0.951057};
    static const double y[5] = {-1, -0.309017, 0.809017, 0.809017, -0.309017};
    static const int order[5] = {0, 2, 4, 1, 3};
    for (int k = 0; k < 5; ++k)
    {
        out[k] = (litryn_path_segment){.verb = k ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE,
                                       .x = {IN(cx + radius * x[order[k]])},
                                       .y = {IN(cy + radius * y[order[k]])}};
    }
    out[5] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
    return 6;
}

static void shape_checks(void)
{
    litryn_effect_grid g = grid(-3, -2, 12, 40, 32, 1);
    unsigned char a[40 * 32];
    litryn_path_segment s[6];
    star(s, 0.15, 0.12, 0.12);
    const litryn_effect_item nonzero = fill(s, 6, false), evenodd = fill(s, 6, true);
    covered(&nonzero, 1, &g, a);
    const size_t centre = (size_t)(12 + 2) * 40 + (15 + 3);
    CHECK(a[centre] == 255);
    covered(&evenodd, 1, &g, a);
    CHECK(a[centre] == 0);
    /* Ellipses (cubics), rounded rectangles, quadratics, through rotations and scales. */
    litryn_path_segment e[6];
    CHECK(litryn_path_ellipse_segments(IN(0.01), IN(0.02), IN(0.31), IN(0.25), e) == LITRYN_OK);
    litryn_path_segment rr[10];
    size_t rr_count = 0;
    const int64_t radius[4] = {IN(0.03), IN(0), IN(0.05), IN(0.01)};
    CHECK(litryn_path_rounded_rectangle_segments(IN(0.05), IN(0.03), IN(0.3), IN(0.2), radius, rr,
                                                 &rr_count) == LITRYN_OK);
    const litryn_path_segment quad[] = {
        {.verb = LITRYN_PATH_MOVE, .x = {IN(0.02)}, .y = {IN(0.28)}},
        {.verb = LITRYN_PATH_QUAD, .x = {IN(0.15), IN(0.3)}, .y = {IN(-0.05), IN(0.28)}},
        {.verb = LITRYN_PATH_CLOSE}};
    int64_t sine, cosine;
    CHECK(litryn_affine_sincos(30, 1, false, &sine, &cosine) == LITRYN_OK);
    const litryn_affine rotated = {cosine, sine, -sine, cosine, IN(0.1), IN(-0.05)};
    const litryn_affine squeezed = {ONE / 2, 0, IN(0.1), ONE + ONE / 3, IN(0.05), IN(0.01)};
    const litryn_affine maps[] = {identity(), rotated, squeezed};
    for (size_t m = 0; m < 3; ++m)
    {
        litryn_effect_item items[] = {
            fill(e, 6, false),
            open_scope(rr, rr_count, true, false, 0.6),
            fill(quad, 3, false),
            fill(s, 6, true),
            open_scope(e, 6, true, true, 0.3),
            fill(rr, rr_count, false),
            close_scope,
            close_scope,
        };
        for (size_t k = 0; k < sizeof(items) / sizeof(items[0]); ++k)
        {
            items[k].matrix = maps[m];
            items[k].dx = k % 2 ? IN(0.004) : 0;
        }
        covered(items, sizeof(items) / sizeof(items[0]), &g, a);
        bool inked = false, clear = false, partial = false;
        for (size_t k = 0; k < sizeof(a); ++k)
        {
            inked = inked || a[k] == 255;
            clear = clear || !a[k];
            partial = partial || (a[k] && a[k] < 255);
        }
        CHECK(inked && clear && partial);
    }
}

/* Masks: a scope's alpha times its mask's body's (an alpha soft mask), against the oracle. A
 * rectangle through an opaque ellipse's mask is that ellipse exactly; a mask at half opacity
 * halves; masks nest inside a body and inside a masked scope; a mask that is not followed by its
 * masked scope, or a masked scope with no mask before it, is refused. */
static void mask_checks(void)
{
    litryn_effect_grid g = grid(-2, -2, 12, 36, 30, 1);
    unsigned char a[36 * 30], b[36 * 30];
    litryn_path_segment r[5], e[6], small[5];
    rectangle(r, 0.0, 0.0, 0.3, 0.25);
    rectangle(small, 0.05, 0.05, 0.2, 0.15);
    CHECK(litryn_path_ellipse_segments(IN(0.0), IN(0.0), IN(0.3), IN(0.25), e) == LITRYN_OK);
    const litryn_effect_item mask = {.op = LITRYN_EFFECT_MASK};
    litryn_effect_item masked = open_scope(NULL, 0, false, false, 1.0);
    masked.masked = true;
    const litryn_effect_item through[] = {mask,   fill(e, 6, false), close_scope,
                                          masked, fill(r, 5, false), close_scope};
    covered(through, 6, &g, a);
    const litryn_effect_item direct = fill(e, 6, false);
    covered(&direct, 1, &g, b);
    CHECK(!memcmp(a, b, sizeof(a)));
    /* The body at half opacity halves the alpha; the masked scope's own opacity multiplies. */
    const litryn_effect_item half[] = {mask,
                                       open_scope(NULL, 0, false, false, 0.5),
                                       fill(e, 6, false),
                                       close_scope,
                                       close_scope,
                                       masked,
                                       fill(r, 5, false),
                                       close_scope};
    covered(half, 8, &g, a);
    const size_t centre = (size_t)(12 + 2) * 36 + (15 + 2);
    CHECK(a[centre] == 128);
    /* Nested: a masked scope inside a mask's body, and inside a masked scope, with clips and
     * transforms; both agree with the oracle. */
    int64_t sine, cosine;
    CHECK(litryn_affine_sincos(20, 1, false, &sine, &cosine) == LITRYN_OK);
    const litryn_affine turned = {cosine, sine, -sine, cosine, IN(0.02), IN(-0.01)};
    litryn_effect_item nested[] = {mask,
                                   mask,
                                   fill(small, 5, false),
                                   close_scope,
                                   masked,
                                   fill(e, 6, false),
                                   close_scope,
                                   fill(small, 5, true),
                                   close_scope,
                                   masked,
                                   open_scope(e, 6, true, false, 0.7),
                                   mask,
                                   fill(r, 5, false),
                                   close_scope,
                                   masked,
                                   fill(r, 5, false),
                                   close_scope,
                                   close_scope,
                                   close_scope};
    for (size_t k = 0; k < sizeof(nested) / sizeof(nested[0]); ++k)
    {
        nested[k].matrix = k % 3 ? turned : identity();
    }
    covered(nested, sizeof(nested) / sizeof(nested[0]), &g, a);
    bool inked = false, clear = false;
    for (size_t k = 0; k < sizeof(a); ++k)
    {
        inked = inked || a[k] > 100;
        clear = clear || !a[k];
    }
    CHECK(inked && clear);
    /* Malformed: a body with no masked scope after it, a masked scope after no body, a masked
     * scope after a plain scope's close, a mask with an outline. */
    const litryn_effect_item lone[] = {mask, fill(e, 6, false), close_scope, fill(r, 5, false)};
    const litryn_effect_item orphan[] = {masked, fill(r, 5, false), close_scope};
    const litryn_effect_item after[] = {open_scope(NULL, 0, false, false, 1.0), close_scope, masked,
                                        fill(r, 5, false), close_scope};
    litryn_effect_item outlined = mask;
    outlined.path = r;
    outlined.count = 5;
    const litryn_effect_item shaped[] = {outlined, close_scope, masked, close_scope};

    const struct
    {
        const litryn_effect_item *items;
        size_t count;
    } bad[] = {{lone, 4}, {orphan, 3}, {after, 5}, {shaped, 4}};

    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); ++k)
    {
        CHECK(litryn_effect_coverage(litryn_allocator_system(), bad[k].items, bad[k].count, &g,
                                     a) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_effect_coverage_reference(litryn_allocator_system(), bad[k].items,
                                               bad[k].count, &g,
                                               a) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
}

static uint64_t state = UINT64_C(0x9e3779b97f4a7c15);

static uint64_t next(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static void random_checks(void)
{
    /* Random polygons, some edges on sample rows and columns, random rules, scopes and grids. */
    for (int round = 0; round < 60; ++round)
    {
        const unsigned step = 4 + (unsigned)(next() % 30);
        litryn_effect_grid g = grid((int64_t)(next() % 7) - 3, (int64_t)(next() % 7) - 3, step,
                                    5 + (uint32_t)(next() % 20), 5 + (uint32_t)(next() % 20), 1);
        const double pixel = step / 1200.0;
        litryn_path_segment polygons[4][12];
        size_t sizes[4];
        for (int p = 0; p < 4; ++p)
        {
            const size_t corners = 3 + (size_t)(next() % 8);
            for (size_t k = 0; k < corners; ++k)
            {
                /* Some points on the sample lattice exactly. */
                double x =
                    (double)(next() % 1000) / 1000.0 * (g.width + 4) - 2 + (double)g.origin[0];
                double y =
                    (double)(next() % 1000) / 1000.0 * (g.height + 4) - 2 + (double)g.origin[1];
                if (next() % 3 == 0)
                {
                    x = (double)(int64_t)(x * 8) / 8;
                    y = (double)(int64_t)(y * 8) / 8;
                }
                polygons[p][k] =
                    (litryn_path_segment){.verb = k ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE,
                                          .x = {IN(x * pixel)},
                                          .y = {IN(y * pixel)}};
            }
            polygons[p][corners] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
            sizes[p] = corners + 1;
        }
        litryn_effect_item items[12];
        size_t n = 0;
        for (int p = 0; p < 4; ++p)
        {
            if (next() % 2)
            {
                const bool clipped = next() % 2, rule = next() % 2;
                items[n++] = open_scope(polygons[p], sizes[p], clipped, rule,
                                        (double)(next() % 101) / 100.0);
                items[n++] = fill(polygons[(p + 1) % 4], sizes[(p + 1) % 4], next() % 2);
                items[n++] = close_scope;
            }
            else
            {
                items[n++] = fill(polygons[p], sizes[p], next() % 2);
            }
        }
        unsigned char a[24 * 24];
        covered(items, n, &g, a);
    }
}

static void blur_checks(void)
{
    /* Every box from 1 to 13, odd and even, on random alpha and a sharp square. */
    for (unsigned box = 1; box <= 13; ++box)
    {
        for (int round = 0; round < 4; ++round)
        {
            const uint32_t w = 3 + (uint32_t)(next() % 40), h = 3 + (uint32_t)(next() % 40);
            const litryn_effect_grid g = grid(0, 0, 12, w, h, box);
            unsigned char *fast = malloc((size_t)w * h), *slow = malloc((size_t)w * h);
            CHECK(fast && slow);
            for (size_t k = 0; k < (size_t)w * h; ++k)
            {
                fast[k] =
                    round == 0 ? (unsigned char)(next() & 255)
                    : (k % w > w / 4 && k % w < 3 * w / 4 && k / w > h / 4 && k / w < 3 * h / 4)
                        ? 255
                        : 0;
            }
            memcpy(slow, fast, (size_t)w * h);
            test_allocator_state s1 = {0}, s2 = {0};
            CHECK(litryn_effect_blur(test_allocator_make(&s1), &g, fast) == LITRYN_OK);
            CHECK(litryn_effect_blur_reference(test_allocator_make(&s2), &g, slow) == LITRYN_OK);
            CHECK(!memcmp(fast, slow, (size_t)w * h));
            CHECK(!s1.live_count && !s2.live_count);
            free(fast);
            free(slow);
        }
    }
    /* A wide uniform field keeps 255 at its middle; one pixel spreads to sum near 255 * 1. */
    const litryn_effect_grid g = grid(0, 0, 12, 41, 41, 5);
    unsigned char a[41 * 41];
    memset(a, 255, sizeof(a));
    CHECK(litryn_effect_blur(litryn_allocator_system(), &g, a) == LITRYN_OK);
    CHECK(a[20 * 41 + 20] == 255 && a[0] < 255);
    memset(a, 0, sizeof(a));
    a[20 * 41 + 20] = 255;
    CHECK(litryn_effect_blur(litryn_allocator_system(), &g, a) == LITRYN_OK);
    /* Symmetric about the centre on each axis (an odd box is centred); rounding after each pass
     * makes rows and columns differ, so not about the diagonal. */
    for (int y = 0; y < 41; ++y)
    {
        for (int x = 0; x < 41; ++x)
        {
            CHECK(a[y * 41 + x] == a[(40 - y) * 41 + x] && a[y * 41 + x] == a[y * 41 + 40 - x]);
        }
    }
}

/* CRC-32 bit by bit, and a stored zlib stream read back. */
static uint32_t crc_bits(const unsigned char *p, size_t n)
{
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; ++i)
    {
        c ^= p[i];
        for (int k = 0; k < 8; ++k)
        {
            c = c & 1u ? (c >> 1) ^ 0xedb88320u : c >> 1;
        }
    }
    return ~c;
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

#ifdef LITRYN_TEST_ZLIB
/* The pinned zlib is built without allocators of its own. */
static voidpf zlib_alloc(voidpf opaque, uInt items, uInt size)
{
    (void)opaque;
    return calloc(items, size);
}

static void zlib_free(voidpf opaque, voidpf address)
{
    (void)opaque;
    free(address);
}
#endif

/* An effect's PNG read back by PNG's rules: chunks with their CRCs, IHDR (8 bits, indexed), a
 * palette of the paint whose tRNS alphas are the indices, one zlib stream across every IDAT
 * (`idats` of them, each at most `chunk` bytes), IEND. The stream inflated by core's inflater
 * (and, where the test has it, by zlib), the rows unfiltered here, each index taken through the
 * palette: the RGBA it shows, which core's own decoding must equal. The caller frees it. */
static unsigned char *png_read_back_chunked(const litryn_effect_pixels *px, uint32_t *width,
                                            uint32_t *height, size_t chunk, size_t idats)
{
    const unsigned char *p = px->png;
    static const unsigned char signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    CHECK(px->png_bytes > 8 + 12 * 5 && !memcmp(p, signature, 8));
    size_t at = 8;
    unsigned char *zlib = malloc(px->png_bytes);
    CHECK(zlib);
    size_t z = 0, seen = 0, entries = 0;
    uint32_t w = 0, h = 0;
    unsigned char palette[3 * 256];
    int chunks = 0;
    bool ended = false;
    while (at < px->png_bytes)
    {
        CHECK(!ended);
        const uint32_t length = be32(p + at);
        CHECK(at + 12 + length <= px->png_bytes);
        CHECK(crc_bits(p + at + 4, length + 4) == be32(p + at + 8 + length));
        const unsigned char *data = p + at + 8;
        if (!memcmp(p + at + 4, "IHDR", 4))
        {
            CHECK(chunks == 0 && length == 13);
            w = be32(data);
            h = be32(data + 4);
            CHECK(data[8] == 8 && data[9] == 3 && !data[10] && !data[11] && !data[12]);
        }
        else if (!memcmp(p + at + 4, "PLTE", 4))
        {
            CHECK(chunks == 1 && length && length % 3 == 0 && length <= 3 * 256);
            entries = length / 3;
            memcpy(palette, data, length);
            for (size_t i = 1; i < entries; ++i)
            {
                CHECK(!memcmp(palette + 3 * i, palette, 3)); /* One paint. */
            }
        }
        else if (!memcmp(p + at + 4, "tRNS", 4))
        {
            CHECK(chunks == 2 && length == entries);
            for (size_t i = 0; i < length; ++i)
            {
                CHECK(data[i] == i);
            }
        }
        else if (!memcmp(p + at + 4, "IDAT", 4))
        {
            CHECK(chunks == (int)seen + 3 && length && length <= chunk);
            memcpy(zlib + z, data, length);
            z += length;
            ++seen;
        }
        else
        {
            CHECK(!memcmp(p + at + 4, "IEND", 4) && !length && at + 12 == px->png_bytes);
            ended = true;
        }
        at += 12 + length;
        ++chunks;
    }
    CHECK(ended && seen == idats && entries);
    CHECK((zlib[0] & 15) == 8 && (zlib[0] * 256 + zlib[1]) % 31 == 0);
    const size_t want = ((size_t)w + 1) * h;
    unsigned char *raw = malloc(want);
    CHECK(raw);
    size_t got = 0;
    CHECK(litryn_pdf_inflate(zlib, z, raw, want, &got) == LITRYN_OK && got == want);
#ifdef LITRYN_TEST_ZLIB
    unsigned char *again = malloc(want + 1);
    CHECK(again);
    z_stream inflater = {.zalloc = zlib_alloc, .zfree = zlib_free};
    CHECK(inflateInit(&inflater) == Z_OK);
    inflater.next_in = zlib;
    inflater.avail_in = (uInt)z;
    inflater.next_out = again;
    inflater.avail_out = (uInt)(want + 1);
    CHECK(inflate(&inflater, Z_FINISH) == Z_STREAM_END && inflater.total_out == want);
    CHECK(inflateEnd(&inflater) == Z_OK && !memcmp(again, raw, want));
    free(again);
#endif
    unsigned char *rgba = malloc((size_t)w * h * 4);
    CHECK(rgba);
    for (uint32_t y = 0; y < h; ++y)
    {
        unsigned char *row = raw + y * ((size_t)w + 1);
        const unsigned char *above = y ? row - w : NULL;
        CHECK(row[0] <= 4);
        for (size_t x = 0; x < w; ++x)
        {
            const int a = x ? row[x] : 0; /* row[1 + x - 1] */
            const int b = above ? above[x] : 0;
            const int c = above && x ? above[x - 1] : 0;
            const int e = a + b - c, ea = abs(e - a), eb = abs(e - b), ec = abs(e - c);
            const int predicted = row[0] == 0            ? 0
                                  : row[0] == 1          ? a
                                  : row[0] == 2          ? b
                                  : row[0] == 3          ? (a + b) / 2
                                  : ea <= eb && ea <= ec ? a
                                  : eb <= ec             ? b
                                                         : c;
            row[1 + x] = (unsigned char)(row[1 + x] + predicted);
            CHECK(row[1 + x] < entries);
            memcpy(rgba + 4 * (y * (size_t)w + x), palette, 3);
            rgba[4 * (y * (size_t)w + x) + 3] = row[1 + x];
        }
    }
    free(raw);
    free(zlib);
    /* Core's decoding for a reader of pixels: the same RGBA. */
    unsigned char *core = NULL;
    CHECK(litryn_effect_pixels_decode(litryn_allocator_system(), px, w, h, &core) == LITRYN_OK);
    CHECK(!memcmp(core, rgba, (size_t)w * h * 4));
    litryn_deallocate(litryn_allocator_system(), core, (size_t)w * h * 4, 1);
    CHECK(litryn_effect_pixels_decode(litryn_allocator_system(), px, w + 1, h, &core) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !core);
    /* Its paint read from the chunks alone (PDF's route): the palette's one colour; and, since
     * each index is its alpha (tRNS above), the rows read as grey are the alpha shown. */
    unsigned paint[3] = {0};
    CHECK(litryn_effect_pixels_paint(px, w, h, paint) == LITRYN_OK && paint[0] == palette[0] &&
          paint[1] == palette[1] && paint[2] == palette[2]);
    CHECK(litryn_effect_pixels_paint(px, w, h + 1, paint) == LITRYN_ERROR_INVALID_ARGUMENT);
    *width = w;
    *height = h;
    return rgba;
}

static unsigned char *png_read_back(const litryn_effect_pixels *px, uint32_t w, uint32_t h)
{
    uint32_t width = 0, height = 0;
    unsigned char *rgba = png_read_back_chunked(px, &width, &height, LITRYN_EFFECT_IDAT, 1);
    CHECK(width == w && height == h);
    return rgba;
}

static void hex_of(const unsigned char digest[32], char hex[65])
{
    for (int k = 0; k < 32; ++k)
    {
        snprintf(hex + 2 * k, 3, "%02x", digest[k]);
    }
}

/* What an effect paints, pinned twice: its pixels, as the SHA-256 of the PNG the raster wrote
 * before its PNGs were compressed (RGBA rows, filter 0, stored blocks of 65,535 bytes in one IDAT),
 * made here from the decoded RGBA, so that every pixel is the one pinned then; and its PNG's own
 * bytes, the compressor's output on every host. */
static void pinned_png(const litryn_effect_pixels *px, const char *label, const char *pixels_pin,
                       const char *png_pin)
{
    uint32_t w = 0, h = 0;
    unsigned char *rgba = png_read_back_chunked(px, &w, &h, LITRYN_EFFECT_IDAT, 1);
    const size_t raw = ((size_t)w * 4 + 1) * h, blocks = (raw + 65534) / 65535;
    const size_t idat = 2 + blocks * 5 + raw + 4, size = 8 + 25 + 12 + idat + 12;
    unsigned char *png = malloc(size), *q = png;
    CHECK(png);
    static const unsigned char head[16] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
                                           0,    0,   0,   13,  'I',  'H',  'D',  'R'};
    memcpy(q, head, 16);
    q += 16;
    const unsigned char form[13] = {(unsigned char)(w >> 24),
                                    (unsigned char)(w >> 16),
                                    (unsigned char)(w >> 8),
                                    (unsigned char)w,
                                    (unsigned char)(h >> 24),
                                    (unsigned char)(h >> 16),
                                    (unsigned char)(h >> 8),
                                    (unsigned char)h,
                                    8,
                                    6,
                                    0,
                                    0,
                                    0};
    memcpy(q, form, 13);
    q += 13;
    uint32_t crc = crc_bits(png + 12, 17);
    for (int k = 24; k >= 0; k -= 8)
    {
        *q++ = (unsigned char)(crc >> k);
    }
    unsigned char *chunk = q;
    for (int k = 24; k >= 0; k -= 8)
    {
        *q++ = (unsigned char)(idat >> k);
    }
    memcpy(q, "IDAT", 4);
    q += 4;
    *q++ = 0x78;
    *q++ = 0x01;
    uint32_t s1 = 1, s2 = 0;
    for (size_t b = 0, written = 0; b < blocks; ++b)
    {
        const size_t n = raw - written < 65535 ? raw - written : 65535;
        const unsigned char stored[5] = {b + 1 == blocks, (unsigned char)n, (unsigned char)(n >> 8),
                                         (unsigned char)~n, (unsigned char)(~n >> 8)};
        memcpy(q, stored, 5);
        q += 5;
        for (size_t i = written; i < written + n; ++i)
        {
            const size_t column = i % ((size_t)w * 4 + 1), row = i / ((size_t)w * 4 + 1);
            *q = column ? rgba[row * w * 4 + column - 1] : 0;
            s1 = (s1 + *q++) % 65521u;
            s2 = (s2 + s1) % 65521u;
        }
        written += n;
    }
    const uint32_t adler = s2 << 16 | s1;
    for (int k = 24; k >= 0; k -= 8)
    {
        *q++ = (unsigned char)(adler >> k);
    }
    crc = crc_bits(chunk + 4, idat + 4);
    for (int k = 24; k >= 0; k -= 8)
    {
        *q++ = (unsigned char)(crc >> k);
    }
    static const unsigned char end[12] = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82};
    memcpy(q, end, 12);
    q += 12;
    CHECK((size_t)(q - png) == size);
    unsigned char digest[32];
    char hex[65];
    CHECK(litryn_resource_digest(png, size, digest) == LITRYN_OK);
    hex_of(digest, hex);
    if (strcmp(hex, pixels_pin))
    {
        fprintf(stderr, "%s pixels digest %s\n", label, hex);
        CHECK(!strcmp(hex, pixels_pin));
    }
    CHECK(litryn_resource_digest(px->png, px->png_bytes, digest) == LITRYN_OK);
    hex_of(digest, hex);
    if (strcmp(hex, png_pin))
    {
        fprintf(stderr, "%s PNG digest %s\n", label, hex);
        CHECK(!strcmp(hex, png_pin));
    }
    free(png);
    free(rgba);
}

/* No count of edges: a rectangle whose vertical sides are cut into 2^20 + 2 collinear edges covers
 * what the rectangle covers, byte for byte. */
static void edge_count_checks(void)
{
    const size_t half = ((size_t)1 << 19) + 1;
    litryn_path_segment *path = malloc((2 * half + 3) * sizeof(*path));
    CHECK(path);
    const int64_t l = IN(0.02), r = IN(0.05), t = IN(0.01), b = IN(0.04);
    size_t n = 0;
    path[n++] = (litryn_path_segment){.verb = LITRYN_PATH_MOVE, .x = {l}, .y = {t}};
    for (size_t k = 1; k <= half; ++k)
    {
        path[n++] = (litryn_path_segment){
            .verb = LITRYN_PATH_LINE, .x = {l}, .y = {t + (b - t) / (int64_t)half * (int64_t)k}};
    }
    path[n - 1].y[0] = b;
    path[n++] = (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {r}, .y = {b}};
    for (size_t k = 1; k <= half; ++k)
    {
        path[n++] = (litryn_path_segment){
            .verb = LITRYN_PATH_LINE, .x = {r}, .y = {b - (b - t) / (int64_t)half * (int64_t)k}};
    }
    path[n - 1].y[0] = t;
    path[n++] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
    litryn_path_segment plain[5];
    rectangle(plain, 0.02, 0.01, 0.05, 0.04);
    const litryn_effect_grid g = grid(0, 0, 12, 8, 6, 1);
    const litryn_effect_item many = fill(path, n, false), one = fill(plain, 5, false);
    unsigned char a[48], want[48];
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &many, 1, &g, a) == LITRYN_OK);
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &one, 1, &g, want) == LITRYN_OK);
    CHECK(!memcmp(a, want, sizeof(a)));
    free(path);
}

static void image_checks(void)
{
    /* A small image and one past one stored block (65535 bytes). */
    const uint32_t sizes[2][2] = {{7, 3}, {200, 90}};
    for (int k = 0; k < 2; ++k)
    {
        const uint32_t w = sizes[k][0], h = sizes[k][1];
        unsigned char *alpha = malloc((size_t)w * h);
        CHECK(alpha);
        for (size_t i = 0; i < (size_t)w * h; ++i)
        {
            alpha[i] = (unsigned char)(i * 37);
        }
        const unsigned rgb[3] = {10, 200, 255};
        litryn_effect_pixels px;
        CHECK(litryn_effect_image_chunked(litryn_allocator_system(), alpha, w, h, rgb, ONE * 3 / 4,
                                          LITRYN_EFFECT_IDAT, &px) == LITRYN_OK);
        /* What it shows, against the paint and each alpha times the opacity made here. */
        unsigned char *rgba = png_read_back(&px, w, h);
        unsigned most = 0;
        for (size_t i = 0; i < (size_t)w * h; ++i)
        {
            CHECK(rgba[4 * i] == 10 && rgba[4 * i + 1] == 200 && rgba[4 * i + 2] == 255);
            CHECK(rgba[4 * i + 3] == (alpha[i] * 49152u + 32768u) >> 16);
            most = rgba[4 * i + 3] > most ? rgba[4 * i + 3] : most;
        }
        /* The palette ends at the largest alpha: 8 + 25, PLTE and tRNS, one IDAT, IEND. */
        CHECK(be32(px.png + 33) == 3 * (most + 1) &&
              be32(px.png + 33 + 12 + 3 * (most + 1)) == most + 1);
        const size_t stream =
            px.png_bytes - 8 - 25 - (12 + 3 * (most + 1)) - (12 + most + 1) - 12 - 12;
        /* The stream cut into IDAT chunks of any size decodes to the same pixels: the same
         * stream, in as many chunks as it needs. */
        const size_t cuts[] = {1, 7, 1000, 65540, stream - 1, stream};
        for (size_t c = 0; c < sizeof(cuts) / sizeof(cuts[0]); ++c)
        {
            litryn_effect_pixels cut;
            CHECK(litryn_effect_image_chunked(litryn_allocator_system(), alpha, w, h, rgb,
                                              ONE * 3 / 4, cuts[c], &cut) == LITRYN_OK);
            const size_t idats = (stream + cuts[c] - 1) / cuts[c];
            CHECK(cut.png_bytes == px.png_bytes + 12 * (idats - 1));
            uint32_t cut_w = 0, cut_h = 0;
            unsigned char *cut_rgba = png_read_back_chunked(&cut, &cut_w, &cut_h, cuts[c], idats);
            CHECK(cut_w == w && cut_h == h && !memcmp(cut_rgba, rgba, (size_t)w * h * 4));
            free(cut_rgba);
            if (idats == 1)
            {
                CHECK(!memcmp(cut.png, px.png, px.png_bytes));
            }
            litryn_effect_pixels_release(litryn_allocator_system(), &cut);
        }
        free(rgba);
        litryn_effect_pixels_release(litryn_allocator_system(), &px);
        CHECK(!px.png && !px.png_bytes);
        free(alpha);
    }
    unsigned char alpha[4] = {0};
    const unsigned bad[3] = {256, 0, 0}, rgb[3] = {0, 0, 0};
    litryn_effect_pixels px = {0};
    CHECK(litryn_effect_image_chunked(litryn_allocator_system(), alpha, 2, 2, bad, ONE,
                                      LITRYN_EFFECT_IDAT, &px) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_effect_image_chunked(litryn_allocator_system(), alpha, 2, 2, rgb, ONE + 1,
                                      LITRYN_EFFECT_IDAT, &px) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_effect_image_chunked(litryn_allocator_system(), alpha, 0, 2, rgb, ONE,
                                      LITRYN_EFFECT_IDAT, &px) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_effect_image_chunked(litryn_allocator_system(), alpha, 2, 2, rgb, ONE, 0, &px) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_effect_image_chunked(litryn_allocator_system(), alpha, 2, 2, rgb, ONE,
                                      LITRYN_EFFECT_IDAT + 1,
                                      &px) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!px.png);
}

static void refusal_checks(void)
{
    litryn_effect_grid g = grid(0, 0, 12, 4, 4, 1);
    unsigned char a[16];
    memset(a, 7, sizeof(a));
    litryn_path_segment r[5];
    rectangle(r, 0, 0, 0.01, 0.01);
    /* Unbalanced scopes, a fill with no outline, an opacity past one, a bad grid. */
    const litryn_effect_item open_only[] = {open_scope(NULL, 0, false, false, 1),
                                            fill(r, 5, false)};
    CHECK(litryn_effect_coverage(litryn_allocator_system(), open_only, 2, &g, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_effect_item close_only[] = {close_scope};
    CHECK(litryn_effect_coverage(litryn_allocator_system(), close_only, 1, &g, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_effect_item empty = fill(r, 0, false);
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &empty, 1, &g, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_effect_item past[] = {open_scope(NULL, 0, false, false, 1.5), close_scope};
    CHECK(litryn_effect_coverage(litryn_allocator_system(), past, 2, &g, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_effect_grid bad = g;
    bad.step = 3;
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &empty, 0, &bad, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    bad = g;
    bad.box = 0;
    CHECK(litryn_effect_blur(litryn_allocator_system(), &bad, a) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Geometry 7333 inches from a fine grid is beyond the raster's reach; failure keeps alpha. */
    litryn_path_segment far[5];
    rectangle(far, 4000, 0, 4000.5, 0.01);
    const litryn_effect_item away = fill(far, 5, false);
    bad = grid(-1000000, 0, 4, 4, 4, 1);
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &away, 1, &bad, a) ==
          LITRYN_ERROR_LIMIT);
    for (int k = 0; k < 16; ++k)
    {
        CHECK(a[k] == 7);
    }
    /* No content: nothing is covered. */
    CHECK(litryn_effect_coverage(litryn_allocator_system(), NULL, 0, &g, a) == LITRYN_OK);
    for (int k = 0; k < 16; ++k)
    {
        CHECK(!a[k]);
    }
}

/* One effect drawn whole: a rounded card with an ellipse cut by an even-odd clip, a 1mm blur. */
static void pinned_render(litryn_allocator a, litryn_effect_pixels *out, litryn_result *r)
{
    static litryn_path_segment card[10], hole[6];
    static size_t card_count;
    const int64_t radius[4] = {IN(0.05), IN(0.05), IN(0.05), IN(0.05)};
    CHECK(litryn_path_rounded_rectangle_segments(IN(0.2), IN(0.2), IN(0.8), IN(0.6), radius, card,
                                                 &card_count) == LITRYN_OK);
    CHECK(litryn_path_ellipse_segments(IN(0.6), IN(0.4), IN(1.0), IN(0.8), hole) == LITRYN_OK);
    int64_t sine, cosine;
    CHECK(litryn_affine_sincos(15, 1, false, &sine, &cosine) == LITRYN_OK);
    litryn_effect_item items[] = {open_scope(NULL, 0, false, false, 1),
                                  fill(card, card_count, false),
                                  open_scope(hole, 6, true, true, 0.5),
                                  fill(hole, 6, false),
                                  close_scope,
                                  close_scope};
    items[3].matrix = (litryn_affine){cosine, sine, -sine, cosine, IN(0.1), 0};
    const int64_t content[4] = {IN(0.2), IN(0.2), IN(1.1), IN(0.9)};
    litryn_effect_grid g;
    CHECK(litryn_effect_plan(content, (int64_t)((double)ONE / 25.4), &g) == LITRYN_OK);
    const unsigned rgb[3] = {0, 0, 0};
    *r =
        litryn_effect_render(a, items, sizeof(items) / sizeof(items[0]), &g, rgb, ONE * 3 / 4, out);
}

static void pinned_checks(void)
{
    litryn_effect_pixels px;
    litryn_result r;
    pinned_render(litryn_allocator_system(), &px, &r);
    CHECK(r == LITRYN_OK);
    pinned_png(&px, "effect", "bf24b9aee32280b30b7ec778adedb7e8e0862cc31bcb609e43d9a23c77f3390b",
               "5c795873520a48bd938c430e64b88f62f041aaca0ec796965206040dfa476886");
    litryn_effect_pixels_release(litryn_allocator_system(), &px);
    /* Every allocation failing in turn: refused, nothing left allocated. */
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        const litryn_allocator a = test_allocator_make(&failing);
        pinned_render(a, &px, &r);
        if (r == LITRYN_OK)
        {
            litryn_effect_pixels_release(a, &px);
            CHECK(!failing.live_count && fail > 4);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !failing.live_count && !failing.metadata_error);
    }
    /* Its decoding for a reader of pixels: every allocation failing in turn refused, nothing left
     * allocated; a damaged stream or a size it does not have refused alike. */
    pinned_render(litryn_allocator_system(), &px, &r);
    CHECK(r == LITRYN_OK);
    const uint32_t w = be32(px.png + 16), h = be32(px.png + 20);
    unsigned char *rgba = NULL;
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        const litryn_allocator a = test_allocator_make(&failing);
        r = litryn_effect_pixels_decode(a, &px, w, h, &rgba);
        if (r == LITRYN_OK)
        {
            litryn_deallocate(a, rgba, (size_t)w * h * 4, 1);
            CHECK(!failing.live_count && fail > 2);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !rgba && !failing.live_count);
    }
    CHECK(litryn_effect_pixels_decode(litryn_allocator_system(), &px, w, h - 1, &rgba) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !rgba);
    px.png[px.png_bytes - 20] ^= 0x55; /* In the stream's last bytes: its Adler-32. */
    CHECK(litryn_effect_pixels_decode(litryn_allocator_system(), &px, w, h, &rgba) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !rgba);
    px.png_bytes -= 13; /* A chunk cut short. */
    CHECK(litryn_effect_pixels_decode(litryn_allocator_system(), &px, w, h, &rgba) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !rgba);
    unsigned paint[3];
    CHECK(litryn_effect_pixels_paint(&px, w, h, paint) == LITRYN_ERROR_INVALID_ARGUMENT);
    px.png_bytes += 13;
    /* Its paint is read only from a palette of one colour whose entry i has alpha i: another
     * colour in an entry, or an alpha not its index, is no effect image (PDF would show other
     * pixels than its stream's rows as alpha). */
    const size_t entries = be32(px.png + 33) / 3;
    CHECK(litryn_effect_pixels_paint(&px, w, h, paint) == LITRYN_OK && entries > 1);
    px.png[41 + 3 * (entries - 1)] ^= 1; /* The last entry's red. */
    CHECK(litryn_effect_pixels_paint(&px, w, h, paint) == LITRYN_ERROR_INVALID_ARGUMENT);
    px.png[41 + 3 * (entries - 1)] ^= 1;
    unsigned char *alphas = px.png + 33 + 12 + 3 * entries + 8;
    CHECK(!memcmp(alphas - 4, "tRNS", 4));
    alphas[entries - 1] ^= 1;
    CHECK(litryn_effect_pixels_paint(&px, w, h, paint) == LITRYN_ERROR_INVALID_ARGUMENT);
    alphas[entries - 1] ^= 1;
    CHECK(litryn_effect_pixels_paint(&px, w, h, paint) == LITRYN_OK);
    litryn_effect_pixels_release(litryn_allocator_system(), &px);
}

/* Strokes on every host: mitred, bevelled past the limit, round and dashed, square-capped, under a
 * turn, rendered as a shadow; the Wasm ctest must reproduce the same digest. */
static void pinned_strokes(void)
{
    litryn_path_segment zig[5] = {{.verb = LITRYN_PATH_MOVE, .x = {IN(0.1)}, .y = {IN(0.2)}},
                                  {.verb = LITRYN_PATH_LINE, .x = {IN(0.5)}, .y = {IN(0.3)}},
                                  {.verb = LITRYN_PATH_LINE, .x = {IN(0.2)}, .y = {IN(0.35)}},
                                  {.verb = LITRYN_PATH_LINE, .x = {IN(0.6)}, .y = {IN(0.6)}},
                                  {.verb = LITRYN_PATH_LINE, .x = {IN(0.3)}, .y = {IN(0.7)}}};
    litryn_path_segment ring[6];
    CHECK(litryn_path_ellipse_segments(IN(0.5), IN(0.1), IN(0.9), IN(0.5), ring) == LITRYN_OK);
    int64_t sine, cosine;
    CHECK(litryn_affine_sincos(20, 1, false, &sine, &cosine) == LITRYN_OK);
    litryn_effect_item items[2] = {{.op = LITRYN_EFFECT_STROKE,
                                    .matrix = identity(),
                                    .path = zig,
                                    .count = 5,
                                    .width = IN(0.03),
                                    .miter = 4 * ONE,
                                    .cap = 2},
                                   {.op = LITRYN_EFFECT_STROKE,
                                    .matrix = {cosine, sine, -sine, cosine, IN(0.1), 0},
                                    .path = ring,
                                    .count = 6,
                                    .width = IN(0.02),
                                    .miter = 4 * ONE,
                                    .cap = 1,
                                    .join = 1,
                                    .dash_count = 2,
                                    .dash = (const int64_t[]){IN(0.05), IN(0.03)}}};
    const int64_t content[4] = {IN(0), IN(0), IN(1.1), IN(0.9)};
    litryn_effect_grid g;
    CHECK(litryn_effect_plan(content, (int64_t)((double)ONE / 25.4), &g) == LITRYN_OK);
    const unsigned rgb[3] = {20, 40, 60};
    litryn_effect_pixels px;
    CHECK(litryn_effect_render(litryn_allocator_system(), items, 2, &g, rgb, ONE, &px) ==
          LITRYN_OK);
    /* The same zigzag through a map that skews its pen, round-joined: pinned too. */
    litryn_effect_item skewed = items[0];
    skewed.matrix = (litryn_affine){.a = ONE, .c = ONE / 3, .d = ONE * 3 / 4, .e = IN(0.05)};
    skewed.join = 1;
    skewed.cap = 1;
    litryn_effect_pixels skewed_px;
    CHECK(litryn_effect_render(litryn_allocator_system(), &skewed, 1, &g, rgb, ONE, &skewed_px) ==
          LITRYN_OK);
    pinned_png(&skewed_px, "skewed stroke",
               "1956e636e823738d0e76751d403493d94f7383ff97b3fc4aab608868ee2353b6",
               "12901b50fd36cc9371271e898b9e483c339171fa7e4e6863f94217559de4cba7");
    litryn_effect_pixels_release(litryn_allocator_system(), &skewed_px);
    pinned_png(&px, "stroke", "aab7e0036a4aede5e3a6a76da15a370ca2f6a05d9250a09c36be6e4f7e9e097e",
               "348d552e5ccad4f6288d2676d33ceabb439a8c1b094459740388c99de0103041");
    litryn_effect_pixels_release(litryn_allocator_system(), &px);
}

/* Glyph outlines (litryn_effect_glyph_coordinate, litryn_effect_glyph_map): the provider's binary32
 * coordinates read from their bits, the map that sets a glyph, and a pinned digest of two recorded
 * outlines, so every host reads text alike. */
typedef enum glyph_verb
{
    GM,
    GL,
    GQ,
    GC,
    GZ
} glyph_verb;

typedef struct glyph_row
{
    glyph_verb verb;
    uint32_t bits[6];
} glyph_row;

/* HarfBuzz's draw of 'e' in Tinos Regular (glyf, upem 2048: quadratics, halves where on-curve
 * points are implied) and in Source Serif 4 Regular (CFF, upem 1000: cubics), as recorded. */
static const glyph_row tinos_e[] = {
    {GM, {0x43820000, 0x43ec8000}},                         /* 260 473*/
    {GL, {0x43820000, 0x43e38000}},                         /* 260 455*/
    {GQ, {0x43820000, 0x439e8000, 0x43914000, 0x43708000}}, /* 260 317 290.5 240.5*/
    {GQ, {0x43a08000, 0x43240000, 0x43c04000, 0x42f80000}}, /* 321 164 384.5 124*/
    {GQ, {0x43e00000, 0x42a80000, 0x4409c000, 0x42a80000}}, /* 448 84 551 84*/
    {GQ, {0x44174000, 0x42a80000, 0x4429c000, 0x42ba0000}}, /* 605 84 679 93*/
    {GQ, {0x443c4000, 0x42cc0000, 0x44484000, 0x42e20000}}, /* 753 102 801 113*/
    {GL, {0x44484000, 0x42640000}},                         /* 801 57*/
    {GQ, {0x443c4000, 0x41d00000, 0x4427a000, 0x40400000}}, /* 753 26 670.5 3*/
    {GQ, {0x44130000, 0xc1a00000, 0x43fb0000, 0xc1a00000}}, /* 588 -20 502 -20*/
    {GQ, {0x438d8000, 0xc1a00000, 0x43358000, 0x42c40000}}, /* 283 -20 181.5 98*/
    {GQ, {0x42a00000, 0x43580000, 0x42a00000, 0x43ee8000}}, /* 80 216 80 477*/
    {GQ, {0x42a00000, 0x4434c000, 0x43370000, 0x44530000}}, /* 80 723 183 844*/
    {GQ, {0x438f0000, 0x44714000, 0x43ee8000, 0x44714000}}, /* 286 965 477 965*/
    {GQ, {0x44518000, 0x44714000, 0x44518000, 0x440ac000}}, /* 838 965 838 555*/
    {GL, {0x44518000, 0x43ec8000}},                         /* 838 473*/
    {GL, {0x43820000, 0x43ec8000}},                         /* 260 473*/
    {GZ, {0}},
    {GM, {0x43ee8000, 0x445d4000}},                         /* 477 885*/
    {GQ, {0x43ba8000, 0x445d4000, 0x439ec000, 0x44484000}}, /* 373 885 317.5 801*/
    {GQ, {0x43830000, 0x44334000, 0x43830000, 0x440a4000}}, /* 262 717 262 553*/
    {GL, {0x44260000, 0x440a4000}},                         /* 664 553*/
    {GQ, {0x44260000, 0x44370000, 0x441a8000, 0x444a2000}}, /* 664 732 618 808.5*/
    {GQ, {0x440f0000, 0x445d4000, 0x43ee8000, 0x445d4000}}, /* 572 885 477 885*/
    {GZ, {0}},
};
static const glyph_row serif_e[] = {
    {GM, {0x43890000, 0x43dd0000}}, /* 274 442*/
    {GC,
     {0x43a90000, 0x43dd0000, 0x43bd0000, 0x43c98000, 0x43bd0000,
      0x43a70000}}, /* 338 442 378 403 378 334*/
    {GC,
     {0x43bd0000, 0x43988000, 0x43b78000, 0x438d0000, 0x439c8000,
      0x438d0000}},                 /* 378 305 367 282 313 282*/
    {GL, {0x43070000, 0x438d0000}}, /* 135 282*/
    {GC,
     {0x43130000, 0x43c70000, 0x43540000, 0x43dd0000, 0x43890000,
      0x43dd0000}}, /* 147 398 212 442 274 442*/
    {GZ, {0}},
    {GM, {0x438a8000, 0xc1500000}}, /* 277 -13*/
    {GC,
     {0x43bd8000, 0xc1500000, 0x43d60000, 0x41f80000, 0x43ea8000,
      0x42c80000}},                 /* 379 -13 428 31 469 100*/
    {GL, {0x43e00000, 0x42ea0000}}, /* 448 117*/
    {GC,
     {0x43cc0000, 0x428e0000, 0x43b50000, 0x42500000, 0x43960000,
      0x42500000}}, /* 408 71 362 52 300 52*/
    {GC,
     {0x43450000, 0x42500000, 0x43070000, 0x42ea0000, 0x43050000,
      0x43700000}},                 /* 197 52 135 117 133 240*/
    {GL, {0x43e30000, 0x43700000}}, /* 454 240*/
    {GC,
     {0x43e50000, 0x437d0000, 0x43e68000, 0x43888000, 0x43e68000,
      0x43940000}}, /* 458 253 461 273 461 296*/
    {GC,
     {0x43e68000, 0x43d08000, 0x43bd8000, 0x43f40000, 0x43890000,
      0x43f40000}}, /* 461 417 379 488 274 488*/
    {GC,
     {0x43150000, 0x43f40000, 0x42340000, 0x43c10000, 0x42340000,
      0x43680000}}, /* 149 488 45 386 45 232*/
    {GC,
     {0x42340000, 0x429c0000, 0x43080000, 0xc1500000, 0x438a8000,
      0xc1500000}}, /* 45 78 136 -13 277 -13*/
    {GZ, {0}},
};

/* A recorded outline as segments, each coordinate through litryn_effect_glyph_coordinate. */
static size_t glyph_segments(const glyph_row *rows, size_t n, litryn_path_segment *out)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    static const litryn_path_verb verbs[] = {LITRYN_PATH_MOVE, LITRYN_PATH_LINE, LITRYN_PATH_QUAD,
                                             LITRYN_PATH_CUBIC, LITRYN_PATH_CLOSE};
    for (size_t i = 0; i < n; ++i)
    {
        out[i] = (litryn_path_segment){.verb = verbs[rows[i].verb]};
        for (size_t k = 0; k < points[rows[i].verb]; ++k)
        {
            CHECK(litryn_effect_glyph_coordinate(rows[i].bits[2 * k], &out[i].x[k]) == LITRYN_OK);
            CHECK(litryn_effect_glyph_coordinate(rows[i].bits[2 * k + 1], &out[i].y[k]) ==
                  LITRYN_OK);
        }
    }
    return n;
}

static uint32_t float_bits(float f)
{
    uint32_t b;
    memcpy(&b, &f, sizeof(b));
    return b;
}

static void glyph_checks(void)
{
    /* Each coordinate exactly, where it is a multiple of 2^-32; ties away from zero below. */
    static const struct
    {
        float value;
        int64_t want;
    } exact[] = {{0.0f, 0},
                 {1.0f, ONE},
                 {-1.5f, -3 * (ONE / 2)},
                 {290.5f, 581 * (ONE / 2)},
                 {-20.0f, -20 * ONE},
                 {312.25390625f, 312 * ONE + 65 * (ONE / 256)}, /* A 16.16 CFF number. */
                 {0x1p-9f, ONE / 512},
                 {0x1.fffffep-10f, 8388608}, /* (2^24 - 1) / 2 just below 2^-9: away. */
                 {1048575.9375f, 1048575 * ONE + 15 * (ONE / 16)}, /* Just below 2^20. */
                 {0x1p-32f, 1},
                 {0x1p-33f, 1}, /* A half: away from zero. */
                 {-0x1p-33f, -1},
                 {0x1p-34f, 0},
                 {0x1.8p-33f, 1}, /* Three quarters. */
                 {0x1.4p-32f, 1}, /* One and a quarter. */
                 {0x1.8p-32f, 2}, /* One and a half. */
                 {0x1p-149f, 0}}; /* The smallest subnormal. */

    for (size_t i = 0; i < sizeof(exact) / sizeof(exact[0]); ++i)
    {
        int64_t v = 12345;
        CHECK(litryn_effect_glyph_coordinate(float_bits(exact[i].value), &v) == LITRYN_OK);
        if (v != exact[i].want)
        {
            fprintf(stderr, "glyph coordinate %a: %lld\n", (double)exact[i].value, (long long)v);
            CHECK(v == exact[i].want);
        }
        /* The same as the nearest multiple of 2^-32 in binary64, which holds every one. */
        const double scaled = (double)exact[i].value * 4294967296.0;
        const double nearest = scaled < 0 ? -floor(-scaled + 0.5) : floor(scaled + 0.5);
        CHECK((double)v == nearest);
    }
    const float refused[] = {1048576.0f, -1048576.0f, 1e30f, INFINITY, -INFINITY, NAN};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        int64_t v = 7;
        CHECK(litryn_effect_glyph_coordinate(float_bits(refused[i]), &v) == LITRYN_ERROR_LIMIT &&
              v == 7);
    }
    /* Seeded random finite values: against binary64, which holds each product exactly. */
    uint32_t seed = 12345u;
    for (int i = 0; i < 100000; ++i)
    {
        seed = seed * 1664525u + 1013904223u;
        const uint32_t bits = seed;
        float f;
        memcpy(&f, &bits, sizeof(f));
        int64_t v = 0;
        const litryn_result r = litryn_effect_glyph_coordinate(bits, &v);
        if (!isfinite(f) || fabsf(f) >= 1048576.0f)
        {
            CHECK(r == LITRYN_ERROR_LIMIT);
            continue;
        }
        CHECK(r == LITRYN_OK);
        const double scaled = (double)f * 4294967296.0;
        const double nearest = scaled < 0 ? -floor(-scaled + 0.5) : floor(scaled + 0.5);
        CHECK((double)v == nearest);
    }

    /* The map: sx, sy and the turn's products, each rounded half away from zero. */
    litryn_affine m;
    CHECK(litryn_effect_glyph_map(ONE, 1000, 1, 1, NULL, IN(1), IN(2), &m) == LITRYN_OK);
    CHECK(m.a == 4294967 && m.b == 0 && m.c == 0 && m.d == -4294967 && m.e == IN(1) &&
          m.f == IN(2)); /* 2^32 / 1000 = 4294967.296 */
    CHECK(litryn_effect_glyph_map(ONE / 2, 2048, 3, 2, NULL, 0, 0, &m) == LITRYN_OK);
    CHECK(m.a == 3 * (ONE / 2) / 4096 && m.d == -(ONE / 2) / 2048);
    const int64_t quarter[4] = {0, ONE, -ONE, 0}; /* Inline axis down, block axis left. */
    CHECK(litryn_effect_glyph_map(ONE, 1000, 1, 1, quarter, 0, 0, &m) == LITRYN_OK);
    CHECK(m.a == 0 && m.b == 4294967 && m.c == 4294967 && m.d == 0);
    CHECK(
        litryn_effect_glyph_map(-1, 1000, 1, 1, NULL, 0, 0, &m) == LITRYN_ERROR_INVALID_ARGUMENT &&
        litryn_effect_glyph_map(ONE, 0, 1, 1, NULL, 0, 0, &m) == LITRYN_ERROR_INVALID_ARGUMENT &&
        litryn_effect_glyph_map(ONE, 1000, 0, 1, NULL, 0, 0, &m) == LITRYN_ERROR_INVALID_ARGUMENT);

    /* A square glyph a whole em high, set at 1 inch on the baseline at (0.25, 1.25): exactly the
     * square from (0.25, 0.25) to (1.25, 1.25), as a fill of it covers. */
    const glyph_row square[] = {{GM, {float_bits(0), float_bits(0)}},
                                {GL, {float_bits(1000), float_bits(0)}},
                                {GL, {float_bits(1000), float_bits(1000)}},
                                {GL, {float_bits(0), float_bits(1000)}},
                                {GZ, {0}}};
    litryn_path_segment glyph[5], box[5];
    glyph_segments(square, 5, glyph);
    litryn_effect_item set = fill(glyph, 5, false);
    CHECK(litryn_effect_glyph_map(ONE, 1024, 1, 1, NULL, IN(0.25), IN(1.25), &set.matrix) ==
          LITRYN_OK);
    /* 1000 of 1024 units: 0.9765625 in, exact. */
    rectangle(box, 0.25, 1.25 - 0.9765625, 0.25 + 0.9765625, 1.25);
    const litryn_effect_item plain = fill(box, 5, false);
    const litryn_effect_grid g = grid(IN(0), IN(0), 12, 150, 150, 1);
    unsigned char *a = malloc(150 * 150), *b = malloc(150 * 150);
    CHECK(a && b);
    covered(&set, 1, &g, a);
    covered(&plain, 1, &g, b);
    CHECK(!memcmp(a, b, 150 * 150));
    free(a);
    free(b);
    puts("PASS glyphs: provider coordinates from their bits, exactly and ties away, against "
         "binary64; "
         "the map that sets a glyph; an em square as its fill");
}

/* Two recorded glyphs at 36 pt, one upright, one turned 20 degrees and widened by 1003/1000,
 * glowing at 0.5mm: the Wasm ctest must reproduce the same digest. */
static void pinned_glyphs(void)
{
    litryn_path_segment e1[sizeof(tinos_e) / sizeof(tinos_e[0])];
    litryn_path_segment e2[sizeof(serif_e) / sizeof(serif_e[0])];
    const size_t n1 = glyph_segments(tinos_e, sizeof(tinos_e) / sizeof(tinos_e[0]), e1);
    const size_t n2 = glyph_segments(serif_e, sizeof(serif_e) / sizeof(serif_e[0]), e2);
    int64_t sine, cosine;
    CHECK(litryn_affine_sincos(20, 1, false, &sine, &cosine) == LITRYN_OK);
    const int64_t turn[4] = {cosine, sine, -sine, cosine};
    litryn_effect_item items[2] = {fill(e1, n1, false), fill(e2, n2, false)};
    CHECK(litryn_effect_glyph_map(ONE / 2, 2048, 1, 1, NULL, IN(0.1), IN(0.6), &items[0].matrix) ==
          LITRYN_OK);
    CHECK(litryn_effect_glyph_map(ONE / 2, 1000, 1003, 1000, turn, IN(0.45), IN(0.55),
                                  &items[1].matrix) == LITRYN_OK);
    /* Coverage against its oracle first. */
    const litryn_effect_grid exact = grid(IN(0), IN(0), 12, 90, 80, 1);
    unsigned char *alpha = malloc(90 * 80);
    CHECK(alpha);
    covered(items, 2, &exact, alpha);
    size_t inked = 0;
    for (size_t i = 0; i < 90 * 80; ++i)
    {
        inked += alpha[i] != 0;
    }
    CHECK(inked > 200);
    free(alpha);
    const int64_t content[4] = {IN(0), IN(0), IN(0.8), IN(0.7)};
    litryn_effect_grid g;
    CHECK(litryn_effect_plan(content, (int64_t)((double)ONE / 50.8), &g) == LITRYN_OK);
    const unsigned rgb[3] = {255, 200, 60};
    litryn_effect_pixels px;
    CHECK(litryn_effect_render(litryn_allocator_system(), items, 2, &g, rgb, ONE, &px) ==
          LITRYN_OK);
    pinned_png(&px, "glyph", "7d8ebe6b648a902d8653dfd2c7a0c5d034a3d7041fff7b03d78881d086ee4919",
               "c43d4f12f797bf00d7a9aa37e685cfab4755f950303769aba8e6927e7f0aea4b");
    litryn_effect_pixels_release(litryn_allocator_system(), &px);
    puts("PASS pinned glyphs: two recorded outlines, quadratic and cubic, upright and turned");
}

/* A feather: opaque well inside, nothing at the content's edge and beyond, 2a - 255 of the
 * blurred coverage between. */
static void feather_checks(void)
{
    litryn_path_segment r[5];
    rectangle(r, 0.5, 0.5, 1.5, 1.0);
    const litryn_effect_item one = fill(r, 5, false);
    const int64_t content[4] = {IN(0.5), IN(0.5), IN(1.5), IN(1.0)};
    litryn_effect_grid g;
    CHECK(litryn_effect_plan(content, IN(0.1), &g) == LITRYN_OK);
    litryn_effect_pixels px;
    CHECK(litryn_effect_render_feather(litryn_allocator_system(), &one, 1, &g, &px) == LITRYN_OK);
    unsigned char *alpha = malloc((size_t)g.width * g.height);
    CHECK(alpha);
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &one, 1, &g, alpha) == LITRYN_OK);
    CHECK(litryn_effect_blur(litryn_allocator_system(), &g, alpha) == LITRYN_OK);
    unsigned char *rgba = png_read_back(&px, g.width, g.height);
    for (size_t i = 0; i < (size_t)g.width * g.height; ++i)
    {
        const unsigned want = alpha[i] > 127 ? 2u * alpha[i] - 255u : 0u;
        CHECK(rgba[4 * i] == 255 && rgba[4 * i + 1] == 255 && rgba[4 * i + 2] == 255 &&
              rgba[4 * i + 3] == want);
    }
    const size_t middle = (size_t)(g.height / 2) * g.width + g.width / 2;
    CHECK(rgba[4 * middle + 3] == 255 && !rgba[3]);
    free(rgba);
    litryn_effect_pixels_release(litryn_allocator_system(), &px);
    free(alpha);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        const litryn_allocator a = test_allocator_make(&failing);
        const litryn_result result = litryn_effect_render_feather(a, &one, 1, &g, &px);
        if (result == LITRYN_OK)
        {
            litryn_effect_pixels_release(a, &px);
            CHECK(!failing.live_count);
            break;
        }
        CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY && !failing.live_count);
    }
}

/* Strokes against a brute-force oracle: every sample tested in floating point against the stroke
 * as PDF defines it (each edge's rectangle, the outer join, the caps, the dashes), on polylines
 * whose ideal stroke this restates independently. A sample within `band` of the ideal boundary may
 * go either way (offsets round to 1/65536 inch and discs flatten within 1/4096 inch); every other
 * one must agree, so each pixel's count of inside samples lies between the oracle's sure ones and
 * its sure ones plus its unsure ones. */
typedef struct ideal
{
    double x[16], y[16]; /* The polyline, in raster space (inches). */
    size_t n;
    bool closed;
    double half, limit;
    int cap, join;
    double dash[4];
    size_t dashes;
} ideal;

static double cross2(double ax, double ay, double bx, double by)
{
    return ax * by - ay * bx;
}

/* Inside a convex polygon whatever its turning. */
static bool in_convex(const double (*v)[2], size_t n, double px, double py)
{
    int sign = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const double c = cross2(v[(i + 1) % n][0] - v[i][0], v[(i + 1) % n][1] - v[i][1],
                                px - v[i][0], py - v[i][1]);
        const int s = c > 0 ? 1 : c < 0 ? -1 : 0;
        if (s && sign && s != sign)
        {
            return false;
        }
        sign = s ? s : sign;
    }
    return true;
}

/* One run (an open or closed polyline of points) of the ideal stroke. */
static bool in_run(const ideal *d, const double (*p)[2], size_t n, bool closed, double px,
                   double py)
{
    const double h = d->half;
    for (size_t i = 0; i + 1 < n; ++i)
    {
        const double dx = p[i + 1][0] - p[i][0], dy = p[i + 1][1] - p[i][1];
        const double l = sqrt(dx * dx + dy * dy);
        const double t = ((px - p[i][0]) * dx + (py - p[i][1]) * dy) / l;
        const double off = cross2(dx, dy, px - p[i][0], py - p[i][1]) / l;
        if (t >= 0 && t <= l && fabs(off) <= h)
        {
            return true;
        }
    }
    /* Joins: at each inner point, and at the start of a closed run. */
    for (size_t i = closed ? 0 : 1; i + 1 < n + (closed ? 0 : 0) && i < n - 1; ++i)
    {
        const size_t a = i ? i - 1 : n - 2, b = i;
        const double *v = p[i];
        const double d1x = p[a + 1][0] - p[a][0], d1y = p[a + 1][1] - p[a][1];
        const double d2x = p[b + 1][0] - p[b][0], d2y = p[b + 1][1] - p[b][1];
        const double l1 = sqrt(d1x * d1x + d1y * d1y), l2 = sqrt(d2x * d2x + d2y * d2y);
        const double c = cross2(d1x, d1y, d2x, d2y), dot = d1x * d2x + d1y * d2y;
        if (d->join == 1)
        {
            if ((px - v[0]) * (px - v[0]) + (py - v[1]) * (py - v[1]) <= h * h)
            {
                return true;
            }
            continue;
        }
        if (c == 0)
        {
            continue;
        }
        const double s = c > 0 ? -1 : 1;
        const double o1[2] = {s * -d1y / l1 * h, s * d1x / l1 * h};
        const double o2[2] = {s * -d2y / l2 * h, s * d2x / l2 * h};
        const double cosine = dot / (l1 * l2);
        const double half_cos = sqrt((1 + cosine) / 2);
        if (d->join == 0 && half_cos > 0 && 1 / half_cos <= d->limit)
        {
            const double k = h / (half_cos * half_cos) / 2 / h;
            const double tip[2] = {v[0] + (o1[0] + o2[0]) * k, v[1] + (o1[1] + o2[1]) * k};
            const double quad[4][2] = {{v[0], v[1]},
                                       {v[0] + o1[0], v[1] + o1[1]},
                                       {tip[0], tip[1]},
                                       {v[0] + o2[0], v[1] + o2[1]}};
            /* The quadrilateral is convex: a kite. */
            if (in_convex(quad, 4, px, py))
            {
                return true;
            }
            continue;
        }
        const double tri[3][2] = {
            {v[0], v[1]}, {v[0] + o1[0], v[1] + o1[1]}, {v[0] + o2[0], v[1] + o2[1]}};
        if (in_convex(tri, 3, px, py))
        {
            return true;
        }
    }
    if (closed)
    {
        return false;
    }
    for (int end = 0; end < 2; ++end)
    {
        const double *e = end ? p[n - 1] : p[0];
        const double *f = end ? p[n - 2] : p[1];
        const double dx = e[0] - f[0], dy = e[1] - f[1], l = sqrt(dx * dx + dy * dy);
        if (d->cap == 1 && (px - e[0]) * (px - e[0]) + (py - e[1]) * (py - e[1]) <= h * h)
        {
            return true;
        }
        if (d->cap == 2)
        {
            const double t = ((px - e[0]) * dx + (py - e[1]) * dy) / l;
            const double off = cross2(dx, dy, px - e[0], py - e[1]) / l;
            if (t >= 0 && t <= h && fabs(off) <= h)
            {
                return true;
            }
        }
    }
    return false;
}

static bool in_ideal(const ideal *d, double px, double py)
{
    double p[17][2];
    for (size_t i = 0; i < d->n; ++i)
    {
        p[i][0] = d->x[i];
        p[i][1] = d->y[i];
    }
    size_t n = d->n;
    if (d->closed)
    {
        p[n][0] = d->x[0];
        p[n][1] = d->y[0];
        ++n;
    }
    bool inside = false;
    if (!d->dashes)
    {
        inside = in_run(d, (const double (*)[2])p, n, d->closed, px, py);
    }
    else
    {
        /* Each dash an open run: the polyline cut by length from its start. */
        double run_points[64][2];
        size_t count = 0, at = 0;
        double left = d->dash[0];
        for (size_t i = 0; i + 1 < n && !inside; ++i)
        {
            const double dx = p[i + 1][0] - p[i][0], dy = p[i + 1][1] - p[i][1];
            const double l = sqrt(dx * dx + dy * dy);
            double done = 0;
            if (!(at & 1u) && count < 64)
            {
                run_points[count][0] = p[i][0];
                run_points[count++][1] = p[i][1];
            }
            while (l - done >= left)
            {
                done += left;
                if (!(at & 1u))
                {
                    run_points[count][0] = p[i][0] + dx * done / l;
                    run_points[count++][1] = p[i][1] + dy * done / l;
                    inside =
                        inside || in_run(d, (const double (*)[2])run_points, count, false, px, py);
                }
                count = 0;
                if (at & 1u)
                {
                    run_points[count][0] = p[i][0] + dx * done / l;
                    run_points[count++][1] = p[i][1] + dy * done / l;
                }
                at = (at + 1) % d->dashes;
                left = d->dash[at];
            }
            left -= l - done;
        }
        if (!(at & 1u) && count)
        {
            run_points[count][0] = p[n - 1][0];
            run_points[count++][1] = p[n - 1][1];
            inside = inside || in_run(d, (const double (*)[2])run_points, count, false, px, py);
        }
    }
    return inside;
}

/* The ideal's stroke item: its polyline mapped back through `m`'s inverse is the item's own path;
 * here `m` scales by `scale` and turns by `degrees` about the origin. */
static void stroke_against_oracle(const ideal *d, double scale, double degrees, unsigned step,
                                  uint32_t w, uint32_t h, int64_t left)
{
    const double r = degrees * 3.14159265358979323846 / 180;
    const double a = scale * cos(r), b = scale * sin(r);
    const litryn_affine m = {.a = IN(a), .b = IN(b), .c = -IN(b), .d = IN(a)};
    litryn_path_segment path[18];
    size_t count = 0;
    for (size_t i = 0; i < d->n; ++i)
    {
        /* Inverse of a rotation and scale. */
        const double x = (a * d->x[i] + b * d->y[i]) / (scale * scale);
        const double y = (-b * d->x[i] + a * d->y[i]) / (scale * scale);
        path[count++] = (litryn_path_segment){
            .verb = i ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE, .x = {IN(x)}, .y = {IN(y)}};
    }
    if (d->closed)
    {
        path[count++] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
    }
    litryn_effect_item it = {.op = LITRYN_EFFECT_STROKE,
                             .matrix = m,
                             .path = path,
                             .count = count,
                             .width = IN(2 * d->half / scale),
                             .miter = IN(d->limit),
                             .cap = (unsigned char)d->cap,
                             .join = (unsigned char)d->join,
                             .dash_count = d->dashes};
    int64_t dash[16];
    CHECK(d->dashes <= 16);
    for (size_t k = 0; k < d->dashes; ++k)
    {
        dash[k] = IN(d->dash[k] / scale);
    }
    it.dash = dash;
    /* The ideal uses the item's own numbers, so their rounding is not the stroker's. */
    const litryn_effect_grid g = grid(left, 0, step, w, h, 1);
    unsigned char *alpha = malloc((size_t)w * h);
    CHECK(alpha);
    covered(&it, 1, &g, alpha);
    const double band = 1.0 / 2048, sample = step / 1200.0 / 4;
    double around[8][2];
    for (int k = 0; k < 8; ++k)
    {
        around[k][0] = band * cos(k * 3.14159265358979323846 / 4);
        around[k][1] = band * sin(k * 3.14159265358979323846 / 4);
    }
    size_t inside_pixels = 0;
    for (uint32_t py = 0; py < h; ++py)
    {
        for (uint32_t px = 0; px < w; ++px)
        {
            unsigned sure = 0, unsure = 0;
            for (unsigned sy = 0; sy < 4; ++sy)
            {
                for (unsigned sx = 0; sx < 4; ++sx)
                {
                    const double x = ((double)(px + left) * 4 + sx + 0.5) * sample;
                    const double y = (py * 4 + sy + 0.5) * sample;
                    /* Far from every edge: surely outside. */
                    double nearest = 1e9;
                    for (size_t i = 0; i < d->n; ++i)
                    {
                        const size_t j = (i + 1) % d->n;
                        const double ex = d->x[j] - d->x[i], ey = d->y[j] - d->y[i];
                        const double l2 = ex * ex + ey * ey;
                        double t = ((x - d->x[i]) * ex + (y - d->y[i]) * ey) / l2;
                        t = t < 0 ? 0 : t > 1 ? 1 : t;
                        const double qx = d->x[i] + t * ex - x, qy = d->y[i] + t * ey - y;
                        nearest = fmin(nearest, sqrt(qx * qx + qy * qy));
                    }
                    if (nearest > d->half * (d->limit + 2) + 2 * band)
                    {
                        continue;
                    }
                    const bool in = in_ideal(d, x, y);
                    bool same = true;
                    for (int k = 0; k < 8 && same; ++k)
                    {
                        same = in_ideal(d, x + around[k][0], y + around[k][1]) == in;
                    }
                    sure += same && in;
                    unsure += !same;
                }
            }
            /* The pixel's count of inside samples, from its alpha. */
            const unsigned value = alpha[py * w + px];
            unsigned got = 17;
            for (unsigned k = 0; k <= 16; ++k)
            {
                got = (unsigned)(((uint64_t)k * 65536 * 255 + (1u << 19)) >> 20) == value ? k : got;
            }
            if (got < sure || got > sure + unsure)
            {
                fprintf(stderr, "stroke pixel %u,%u: %u inside, oracle %u sure and %u unsure\n", px,
                        py, got, sure, unsure);
            }
            CHECK(got <= 16 && got >= sure && got <= sure + unsure);
            inside_pixels += got == 16;
        }
    }
    CHECK(inside_pixels); /* Something was stroked. */
    free(alpha);
}

/* A stroke through a map that skews its pen, or scales it unevenly: the ideal is the item's own
 * stroke (round pen, in its own coordinates), and a raster sample is inside where its point mapped
 * back is inside the ideal; `m` is {a, b, c, d, e, f} as litryn_affine. A sample within `band` of
 * the ideal boundary, measured in raster space, may go either way. */
static void skewed_against_oracle(const ideal *d, const double m[6], unsigned step, uint32_t w,
                                  uint32_t h)
{
    litryn_path_segment path[18];
    size_t count = 0;
    for (size_t i = 0; i < d->n; ++i)
    {
        path[count++] = (litryn_path_segment){.verb = i ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE,
                                              .x = {IN(d->x[i])},
                                              .y = {IN(d->y[i])}};
    }
    if (d->closed)
    {
        path[count++] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
    }
    litryn_effect_item it = {.op = LITRYN_EFFECT_STROKE,
                             .matrix = {IN(m[0]), IN(m[1]), IN(m[2]), IN(m[3]), IN(m[4]), IN(m[5])},
                             .path = path,
                             .count = count,
                             .width = IN(2 * d->half),
                             .miter = IN(d->limit),
                             .cap = (unsigned char)d->cap,
                             .join = (unsigned char)d->join,
                             .dash_count = d->dashes};
    CHECK(!litryn_effect_round_pen(&it.matrix));
    int64_t dash[16];
    CHECK(d->dashes <= 16);
    for (size_t k = 0; k < d->dashes; ++k)
    {
        dash[k] = IN(d->dash[k]);
    }
    it.dash = dash;
    const litryn_effect_grid g = grid(0, 0, step, w, h, 1);
    unsigned char *alpha = malloc((size_t)w * h);
    CHECK(alpha);
    covered(&it, 1, &g, alpha);
    const double det = m[0] * m[3] - m[1] * m[2];
    const double band = 1.0 / 2048, sample = step / 1200.0 / 4;
    size_t inside_pixels = 0;
    for (uint32_t py = 0; py < h; ++py)
    {
        for (uint32_t px = 0; px < w; ++px)
        {
            unsigned sure = 0, unsure = 0;
            for (unsigned k = 0; k < 16; ++k)
            {
                const double x = ((double)px * 4 + k % 4 + 0.5) * sample;
                const double y = ((double)py * 4 + k / 4 + 0.5) * sample;
                bool in = false, same = true;
                for (int around = -1; around < 8 && same; ++around)
                {
                    const double r = around < 0 ? 0 : band, t = around * 3.14159265358979323846 / 4;
                    const double qx = x + r * cos(t) - m[4], qy = y + r * sin(t) - m[5];
                    const bool here =
                        in_ideal(d, (m[3] * qx - m[2] * qy) / det, (m[0] * qy - m[1] * qx) / det);
                    in = around < 0 ? here : in;
                    same = here == in;
                }
                sure += same && in;
                unsure += !same;
            }
            const unsigned value = alpha[py * w + px];
            unsigned got = 17;
            for (unsigned k = 0; k <= 16; ++k)
            {
                got = (unsigned)(((uint64_t)k * 65536 * 255 + (1u << 19)) >> 20) == value ? k : got;
            }
            if (got < sure || got > sure + unsure)
            {
                fprintf(stderr, "skewed pixel %u,%u: %u inside, oracle %u sure and %u unsure\n", px,
                        py, got, sure, unsure);
            }
            CHECK(got <= 16 && got >= sure && got <= sure + unsure);
            inside_pixels += got == 16;
        }
    }
    CHECK(inside_pixels);
    free(alpha);
}

static void stroke_checks(void)
{
    /* A zigzag: gentle turns mitred, the sharp one past the limit bevelled; then every join and
     * cap; a closed triangle; dashes with square caps; turned and scaled twice. */
    ideal zig = {.x = {0.1, 0.4, 0.5, 0.9, 0.35, 0.7},
                 .y = {0.2, 0.25, 0.55, 0.3, 0.45, 0.7},
                 .n = 6,
                 .half = 0.025,
                 .limit = 4};
    for (int join = 0; join < 3; ++join)
    {
        for (int cap = 0; cap < 3; ++cap)
        {
            zig.join = join;
            zig.cap = cap;
            stroke_against_oracle(&zig, 1, 0, 6, 200, 160, 0);
        }
    }
    ideal triangle = {.x = {0.2, 0.8, 0.4},
                      .y = {0.2, 0.3, 0.7},
                      .n = 3,
                      .closed = true,
                      .half = 0.03,
                      .limit = 4};
    stroke_against_oracle(&triangle, 1, 0, 6, 200, 160, 0);
    triangle.join = 1;
    stroke_against_oracle(&triangle, 1, 0, 6, 200, 160, 0);
    ideal dashed = {.x = {0.1, 0.9, 0.9},
                    .y = {0.2, 0.2, 0.7},
                    .n = 3,
                    .half = 0.02,
                    .limit = 4,
                    .cap = 2,
                    .dash = {0.13, 0.07},
                    .dashes = 2};
    stroke_against_oracle(&dashed, 1, 0, 6, 200, 160, 0);
    dashed.cap = 1;
    dashed.join = 1;
    stroke_against_oracle(&dashed, 1, 0, 6, 200, 160, 0);
    /* A thousand dashes along 15 inches: their phase must not drift. */
    ideal dotted = {.x = {0.1, 15.1},
                    .y = {0.05, 0.05},
                    .n = 2,
                    .half = 0.02,
                    .limit = 4,
                    .dash = {0.01, 0.0051},
                    .dashes = 2};
    stroke_against_oracle(&dotted, 1, 0, 33, 80, 4, 470);
    zig.join = 0;
    zig.cap = 2;
    stroke_against_oracle(&zig, 2, 30, 6, 200, 160, 0);
    stroke_against_oracle(&zig, 0.5, -45, 8, 150, 120, 0);
    /* A circle's outline, its curves flattened before stroking: a ring, within a band of 1/1024
     * inch (the flattening's 1/4096 and the mitres at its small turns). */
    litryn_path_segment circle[6];
    CHECK(litryn_path_ellipse_segments(IN(0.2), IN(0.1), IN(0.8), IN(0.7), circle) == LITRYN_OK);
    const litryn_effect_item ring = {.op = LITRYN_EFFECT_STROKE,
                                     .matrix = identity(),
                                     .path = circle,
                                     .count = 6,
                                     .width = IN(0.06),
                                     .miter = 4 * ONE};
    const litryn_effect_grid big = grid(0, 0, 6, 200, 160, 1);
    unsigned char *ring_alpha = malloc(200 * 160);
    CHECK(ring_alpha);
    covered(&ring, 1, &big, ring_alpha);
    for (uint32_t py = 0; py < 160; ++py)
    {
        for (uint32_t px = 0; px < 200; ++px)
        {
            unsigned sure = 0, unsure = 0;
            for (unsigned k = 0; k < 16; ++k)
            {
                const double x = (px * 4 + k % 4 + 0.5) * 6 / 4800.0 - 0.5;
                const double y = (py * 4 + k / 4 + 0.5) * 6 / 4800.0 - 0.4;
                const double away = fabs(sqrt(x * x + y * y) - 0.3);
                sure += away < 0.03 - 1.0 / 1024;
                unsure += fabs(away - 0.03) <= 1.0 / 1024;
            }
            unsigned got = 17;
            for (unsigned k = 0; k <= 16; ++k)
            {
                got = (unsigned)(((uint64_t)k * 65536 * 255 + (1u << 19)) >> 20) ==
                              ring_alpha[py * 200 + px]
                          ? k
                          : got;
            }
            CHECK(got <= 16 && got >= sure && got <= sure + unsure);
        }
    }
    free(ring_alpha);
    /* A rectangle's edge on whole pixels, butt: exact rows. */
    litryn_path_segment line[2] = {{.verb = LITRYN_PATH_MOVE, .x = {IN(0.02)}, .y = {IN(0.03)}},
                                   {.verb = LITRYN_PATH_LINE, .x = {IN(0.06)}, .y = {IN(0.03)}}};
    litryn_effect_item one = {.op = LITRYN_EFFECT_STROKE,
                              .matrix = identity(),
                              .path = line,
                              .count = 2,
                              .width = IN(0.02),
                              .miter = 4 * ONE};
    const litryn_effect_grid g = grid(0, 0, 12, 8, 6, 1);
    unsigned char a[48];
    covered(&one, 1, &g, a);
    for (int y = 0; y < 6; ++y)
    {
        for (int x = 0; x < 8; ++x)
        {
            CHECK(a[y * 8 + x] == (x >= 2 && x < 6 && y >= 2 && y < 4 ? 255 : 0));
        }
    }
    /* Dashes too short to follow are bounded work: past 2^20 cuts, a limit. */
    litryn_effect_item fine = one;
    static const int64_t tiny[2] = {1, 1};
    fine.dash_count = 2;
    fine.dash = tiny;
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &fine, 1, &g, a) == LITRYN_ERROR_LIMIT);
    /* A skewed or unevenly scaled pen: the item's own stroke mapped, its pen an ellipse, against
     * the oracle of that stroke mapped back; every join and cap, closed, dashed. */
    const double skew[6] = {1, 0, 0.5, 1, 0.05, 0.02}, squash[6] = {1.3, 0, 0, 0.55, 0, 0.05};
    const double turned[6] = {0.9, 0.35, -0.6, 0.7, 0.45, 0};
    zig.join = 0;
    zig.cap = 2;
    skewed_against_oracle(&zig, skew, 6, 280, 160);
    zig.join = 1;
    zig.cap = 1;
    skewed_against_oracle(&zig, squash, 6, 240, 100);
    zig.join = 2;
    zig.cap = 0;
    skewed_against_oracle(&zig, turned, 6, 240, 200);
    triangle.join = 0;
    skewed_against_oracle(&triangle, squash, 6, 240, 100);
    skewed_against_oracle(&dashed, skew, 6, 280, 160);
    /* A width of nothing, an odd dash count and a miter limit below 1 are refused. */
    litryn_effect_item bad = one;
    bad.width = 0;
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &bad, 1, &g, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    bad = one;
    static const int64_t odd[1] = {ONE};
    bad.dash_count = 1;
    bad.dash = odd;
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &bad, 1, &g, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    bad = one;
    bad.miter = ONE / 2;
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &bad, 1, &g, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    /* A reflection keeps angles: admitted. */
    bad = one;
    bad.matrix.d = -ONE;
    bad.matrix.f = IN(0.06);
    covered(&bad, 1, &g, a);
    CHECK(a[2 * 8 + 3] == 255);
    /* Every allocation failing in turn leaves nothing behind: round caps and dashes. */
    one.cap = 1;
    one.join = 1;
    const int64_t short_dash[2] = {IN(0.01), IN(0.005)};
    one.dash_count = 2;
    one.dash = short_dash;
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        const litryn_result result =
            litryn_effect_coverage(test_allocator_make(&failing), &one, 1, &g, a);
        CHECK(!failing.live_count);
        if (result == LITRYN_OK)
        {
            break;
        }
        CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    puts("PASS strokes: every join and cap, closed, dashed, turned and scaled, against a "
         "brute-force "
         "oracle; exact rows; skewed and unevenly scaled pens against their own oracle; allocation "
         "failures");
}

/* A transparent image's alpha: an image whose alpha is a known rectangle covers what a fill of
 * that rectangle covers, also turned a quarter and through a window; a uniform alpha a is a / 255
 * of every sample; the window clips; none outside the image. */
static void image_alpha_checks(void)
{
    /* 4 by 4 pixels over a 0.04-inch square at (0.02, 0.01): opaque in the top-left 2 by 2. */
    unsigned char px[4 * 4 * 4] = {0};
    for (int y = 0; y < 2; ++y)
    {
        for (int x = 0; x < 2; ++x)
        {
            px[(y * 4 + x) * 4 + 3] = 255;
        }
    }
    litryn_path_segment window[5], same[5];
    rectangle(window, 0.02, 0.01, 0.06, 0.05);
    litryn_effect_item image = {.op = LITRYN_EFFECT_IMAGE,
                                .matrix = identity(),
                                .path = window,
                                .count = 5,
                                .pixels = px,
                                .pixel_width = 4,
                                .pixel_height = 4,
                                .place = {IN(0.02), IN(0.01), IN(0.06), IN(0.05)}};
    const litryn_effect_grid g = grid(0, 0, 12, 8, 8, 1);
    unsigned char a[64], b[64];
    covered(&image, 1, &g, a);
    rectangle(same, 0.02, 0.01, 0.04, 0.03);
    const litryn_effect_item filled = fill(same, 5, false);
    covered(&filled, 1, &g, b);
    CHECK(!memcmp(a, b, 64));
    /* Turned a quarter about the origin and moved back: the same as the fill turned so. */
    const litryn_affine quarter = {0, ONE, -ONE, 0, IN(0.08), 0};
    image.matrix = quarter;
    litryn_effect_item turned = filled;
    turned.matrix = quarter;
    covered(&image, 1, &g, a);
    covered(&turned, 1, &g, b);
    CHECK(!memcmp(a, b, 64));
    /* A uniform alpha of 128: 128 in every pixel the window covers; a window of the left half. */
    for (int k = 0; k < 16; ++k)
    {
        px[k * 4 + 3] = 128;
    }
    image.matrix = identity();
    rectangle(window, 0.02, 0.01, 0.04, 0.05);
    covered(&image, 1, &g, a);
    for (int y = 0; y < 8; ++y)
    {
        for (int x = 0; x < 8; ++x)
        {
            CHECK(a[y * 8 + x] == (x >= 2 && x < 4 && y >= 1 && y < 5 ? 128 : 0));
        }
    }
    /* Under a half-opacity scope it halves. */
    const litryn_effect_item both[] = {open_scope(NULL, 0, false, false, 0.5), image, close_scope};
    covered(both, 3, &g, a);
    CHECK(a[1 * 8 + 2] == 64 && !a[0]);
    /* A window wider than the image: nothing beyond it. */
    rectangle(window, 0.0, 0.0, 0.08, 0.08);
    covered(&image, 1, &g, a);
    CHECK(!a[0] && a[1 * 8 + 2] == 128 && !a[7 * 8 + 7]);
    /* No pixels, or a singular map, refused. */
    litryn_effect_item bad = image;
    bad.pixels = NULL;
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &bad, 1, &g, a) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    bad = image;
    bad.matrix.a = bad.matrix.d = 0;
    CHECK(litryn_effect_coverage(litryn_allocator_system(), &bad, 1, &g, a) != LITRYN_OK);
    /* EXIF's orientations: stored pixels (0, 0), (1, 0), (2, 0) and (0, 1) opaque, in no two
     * orientations alike, cover the cells where each turn shows them. */
    memset(px, 0, sizeof(px));
    static const int opaque[4][2] = {{0, 0}, {1, 0}, {2, 0}, {0, 1}};
    for (int k = 0; k < 4; ++k)
    {
        px[(opaque[k][1] * 4 + opaque[k][0]) * 4 + 3] = 255;
    }
    rectangle(window, 0.02, 0.01, 0.06, 0.05);
    image.matrix = identity();
    for (unsigned o = 1; o <= 8; ++o)
    {
        image.orientation = o;
        covered(&image, 1, &g, a);
        unsigned char want[64] = {0};
        for (int k = 0; k < 4; ++k)
        {
            /* Where stored (x, y) of a 4 by 4 picture shows: mirrored, turned or transposed. */
            const int x = opaque[k][0], y = opaque[k][1];
            static const int map[9][6] = {{0},
                                          {1, 0, 0, 0, 1, 0},
                                          {-1, 0, 3, 0, 1, 0},
                                          {-1, 0, 3, 0, -1, 3},
                                          {1, 0, 0, 0, -1, 3},
                                          {0, 1, 0, 1, 0, 0},
                                          {0, -1, 3, 1, 0, 0},
                                          {0, -1, 3, -1, 0, 3},
                                          {0, 1, 0, -1, 0, 3}};
            const int *m = map[o];
            const int sx = m[0] * x + m[1] * y + m[2], sy = m[3] * x + m[4] * y + m[5];
            want[(sy + 1) * 8 + sx + 2] = 255;
        }
        CHECK(!memcmp(a, want, 64));
    }
    puts("PASS image alpha: a known rectangle as its fill, turned too; a uniform alpha, windowed, "
         "scoped; nothing beyond the image; refusals; the eight EXIF orientations");
}

int main(void)
{
    image_alpha_checks();
    stroke_checks();
    pinned_strokes();
    glyph_checks();
    pinned_glyphs();
    feather_checks();
    plan_checks();
    exact_checks();
    shape_checks();
    mask_checks();
    random_checks();
    blur_checks();
    image_checks();
    edge_count_checks();
    refusal_checks();
    pinned_checks();
    return 0;
}
