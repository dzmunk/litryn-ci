#include "effect_raster.h"
#include "deflate.h"
#include "litryn/vector.h"
#include "pdf.h"
#include "png_header.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result status_ = (x); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* Raster coordinates: 1/64 of a sample. A path point is on the 1/65536 inch grid; 75 of those are
 * 4096 * 1200ths of an inch apart, so a grid unit is 75 "fine" units, a pixel `step` * 4096 and a
 * sample `step` * 1024: the samples sit exactly where the grid says, at every step. */
#define SUB 64
#define FINE_PER_GRID 75
#define RANGE (INT64_C(1) << 29) /* Raster coordinates kept: products of two fit 2^61. */
#define Q16 65536u

/* Floor and ceiling of a / b, b positive. */
static int64_t floor_div(int64_t a, int64_t b)
{
    const int64_t q = a / b;
    return q - (a % b != 0 && a < 0);
}

static int64_t ceil_div(int64_t a, int64_t b)
{
    const int64_t q = a / b;
    return q + (a % b != 0 && a > 0);
}

litryn_result litryn_effect_plan(const int64_t bounds[4], int64_t blur, litryn_effect_grid *out)
{
    if (!bounds || !out || blur <= 0 || bounds[0] > bounds[2] || bounds[1] > bounds[3])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (blur > (INT64_C(256) << 32))
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* A pixel is blur / 4, rounded half up to 1/1200 inch, within its bounds. */
    const litryn_u64 b = (litryn_u64)blur;
    litryn_u64 step = (b * 300u + (UINT64_C(1) << 31)) >> 32;
    step = step < LITRYN_EFFECT_STEP_MIN   ? LITRYN_EFFECT_STEP_MIN
           : step > LITRYN_EFFECT_STEP_MAX ? LITRYN_EFFECT_STEP_MAX
                                           : step;
    /* The box: SVG's d = floor(sigma * 3 sqrt(2 pi) / 4 + 1/2) for sigma = blur / 2 in pixels,
     * with 3 sqrt(2 pi) / 4 as 18799712 / 10^7 and the blur in 1/76800 inch, rounded half up. */
    const litryn_u64 fine = (b * 76800u + (UINT64_C(1) << 31)) >> 32;
    const litryn_u64 unit = step * UINT64_C(10000000);
    litryn_u64 box = (2u * fine * UINT64_C(18799712) + 128u * unit) / (256u * unit);
    box = box ? box : 1;
    /* Room for the passes: an odd box reaches (d - 1) / 2 three times, an even one 3d / 2 - 1. */
    const int64_t margin = (int64_t)(3u * (box / 2u) + 1u);
    /* The content's pixels: bounds over step / 1200 inch, outward. */
    const int64_t per = (int64_t)step << 32;
    int64_t lo[2], hi[2];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        if (bounds[axis] < -(INT64_C(1) << 44) || bounds[axis + 2] > (INT64_C(1) << 44))
        {
            return LITRYN_ERROR_LIMIT;
        }
        lo[axis] = floor_div(bounds[axis] * 1200, per) - margin;
        hi[axis] = ceil_div(bounds[axis + 2] * 1200, per) + margin;
        if (hi[axis] - lo[axis] > (int64_t)LITRYN_EFFECT_SIDE)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    *out = (litryn_effect_grid){.origin = {lo[0], lo[1]},
                                .step = (unsigned)step,
                                .box = (unsigned)box,
                                .width = (uint32_t)(hi[0] - lo[0]),
                                .height = (uint32_t)(hi[1] - lo[1])};
    return LITRYN_OK;
}

static bool grid_valid(const litryn_effect_grid *g)
{
    return g && g->step >= LITRYN_EFFECT_STEP_MIN && g->step <= LITRYN_EFFECT_STEP_MAX &&
           g->width && g->height && g->width <= LITRYN_EFFECT_SIDE &&
           g->height <= LITRYN_EFFECT_SIDE && g->box && g->box <= LITRYN_EFFECT_SIDE &&
           g->origin[0] >= -(INT64_C(1) << 24) && g->origin[0] <= (INT64_C(1) << 24) &&
           g->origin[1] >= -(INT64_C(1) << 24) && g->origin[1] <= (INT64_C(1) << 24);
}

litryn_result litryn_effect_place(const litryn_effect_grid *g, int64_t box[4])
{
    if (!grid_valid(g) || !box)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const int64_t ends[4] = {g->origin[0], g->origin[1], g->origin[0] + (int64_t)g->width,
                             g->origin[1] + (int64_t)g->height};
    for (size_t k = 0; k < 4; ++k)
    {
        /* pixels * step / 1200 inch, as Q31.32, half up: within 2^25 * 2^6 / 1200 inches. */
        const int64_t scaled = ends[k] * (int64_t)g->step;
        const int64_t whole = floor_div(scaled, 1200);
        const int64_t rest = scaled - whole * 1200;
        box[k] = whole * (INT64_C(1) << 32) + floor_div(rest * (INT64_C(1) << 32) + 600, 1200);
    }
    return LITRYN_OK;
}

/* One edge in raster coordinates, top to bottom, with the direction it was drawn. */
typedef struct raster_edge
{
    int64_t x0, y0, x1, y1;
    int dir;
} raster_edge;

/* Each item's edges, [first, first + count) of one table, and its extent in samples. */
typedef struct item_edges
{
    size_t first, count;
    int64_t top, bottom;   /* Sample rows it may cover: [top, bottom). */
    size_t open;           /* A CLOSE's OPEN. */
    litryn_affine inverse; /* An IMAGE's map back from raster space. */
} item_edges;

typedef struct content
{
    litryn_allocator a;
    litryn_vector edges; /* raster_edge */
    item_edges *items;
    size_t count;
    unsigned depth; /* Deepest nesting of OPENs. */
    int64_t samples[2];
} content;

static void content_release(content *c)
{
    litryn_vector_destroy(&c->edges);
    if (c->items)
    {
        litryn_deallocate(c->a, c->items, c->count * sizeof(*c->items), _Alignof(item_edges));
    }
}

/* A grid point (1/65536 inch) in raster coordinates along one axis: in fine units less the
 * grid's origin, over a sub-sample's step * 16 fine units, floored. */
static litryn_result to_raster(int64_t grid, int64_t origin_fine, unsigned step, int64_t *out)
{
    const int64_t v = floor_div(grid * FINE_PER_GRID - origin_fine, (int64_t)step * 16);
    if (v < -RANGE || v > RANGE)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = v;
    return LITRYN_OK;
}

/* An item's path in raster space, Q31.32: each point moved, then mapped. */
static litryn_result map_path(const litryn_effect_item *it, litryn_vector *mapped)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    litryn_vector_clear(mapped);
    TRY(litryn_vector_reserve(mapped, it->count));
    for (size_t i = 0; i < it->count; ++i)
    {
        const litryn_path_segment *s = &it->path[i];
        if ((unsigned)s->verb > LITRYN_PATH_CLOSE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_path_segment m = {.verb = s->verb};
        for (size_t k = 0; k < points[s->verb]; ++k)
        {
            if ((s->x[k] > 0 && it->dx > INT64_MAX - s->x[k]) ||
                (s->x[k] < 0 && it->dx < INT64_MIN - s->x[k]) ||
                (s->y[k] > 0 && it->dy > INT64_MAX - s->y[k]) ||
                (s->y[k] < 0 && it->dy < INT64_MIN - s->y[k]))
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_affine_apply(&it->matrix, s->x[k] + it->dx, s->y[k] + it->dy, &m.x[k],
                                    &m.y[k]));
        }
        TRY(litryn_vector_append(mapped, &m, 1));
    }
    return LITRYN_OK;
}

/* One edge in grid units (1/65536 inch, raster space) into the item's raster edges, `flip`
 * reversing its direction; horizontal ones dropped. */
static litryn_result put_edge(content *c, const litryn_effect_grid *g, const int64_t from[2],
                              const int64_t to[2], bool flip, item_edges *out)
{
    const int64_t origin[2] = {g->origin[0] * (int64_t)g->step * 4096,
                               g->origin[1] * (int64_t)g->step * 4096};
    int64_t x0, y0, x1, y1;
    TRY(to_raster(from[0], origin[0], g->step, &x0));
    TRY(to_raster(from[1], origin[1], g->step, &y0));
    TRY(to_raster(to[0], origin[0], g->step, &x1));
    TRY(to_raster(to[1], origin[1], g->step, &y1));
    if (y0 == y1)
    {
        return LITRYN_OK;
    }
    const int dir = (y0 < y1) != flip ? 1 : -1;
    const raster_edge e =
        y0 < y1 ? (raster_edge){x0, y0, x1, y1, dir} : (raster_edge){x1, y1, x0, y0, dir};
    TRY(litryn_vector_append(&c->edges, &e, 1));
    ++out->count;
    /* The rows whose centre Y = row * SUB + SUB / 2 has y0 <= Y < y1. */
    const int64_t top = ceil_div(e.y0 - SUB / 2, SUB);
    const int64_t bottom = ceil_div(e.y1 - SUB / 2, SUB);
    out->top = top < out->top ? top : out->top;
    out->bottom = bottom > out->bottom ? bottom : out->bottom;
    return LITRYN_OK;
}

static void edges_begin(const content *c, item_edges *out)
{
    out->first = c->edges.length;
    out->count = 0;
    out->top = INT64_MAX;
    out->bottom = INT64_MIN;
}

static void edges_end(item_edges *out)
{
    if (!out->count)
    {
        out->top = out->bottom = 0;
    }
}

/* An item's outline in raster space: mapped, flattened, then each edge in raster coordinates. */
static litryn_result item_outline(content *c, const litryn_effect_item *it,
                                  const litryn_effect_grid *g, litryn_vector *mapped,
                                  litryn_vector *flat, item_edges *out)
{
    litryn_vector_clear(flat);
    TRY(map_path(it, mapped));
    TRY(litryn_path_flatten(mapped->data, mapped->length, SIZE_MAX, flat));
    edges_begin(c, out);
    TRY(litryn_vector_reserve(&c->edges, c->edges.length + flat->length));
    const litryn_path_edge *f = flat->data;
    for (size_t i = 0; i < flat->length; ++i)
    {
        const int64_t from[2] = {f[i].x[0], f[i].y[0]}, to[2] = {f[i].x[1], f[i].y[1]};
        TRY(put_edge(c, g, from, to, false, out));
    }
    edges_end(out);
    return LITRYN_OK;
}

/* Strokes (litryn_effect_coverage): exact integer helpers first. */

/* a * b as two words, high and low. */
static void wide_product(litryn_u64 a, litryn_u64 b, litryn_u64 *high, litryn_u64 *low)
{
    const litryn_u64 a0 = a & 0xffffffffu, a1 = a >> 32, b0 = b & 0xffffffffu, b1 = b >> 32;
    const litryn_u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const litryn_u64 middle = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
    *low = (middle << 32) | (p00 & 0xffffffffu);
    *high = p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
}

/* a * b / c rounded half away from zero, c positive; a quotient past 2^62 is a limit. */
static litryn_result mul_div(int64_t a, int64_t b, int64_t c, int64_t *out)
{
    if (c <= 0 || a == INT64_MIN || b == INT64_MIN)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool negative = (a < 0) != (b < 0);
    litryn_u64 high, low;
    wide_product((litryn_u64)(a < 0 ? -a : a), (litryn_u64)(b < 0 ? -b : b), &high, &low);
    const litryn_u64 half = (litryn_u64)c / 2u;
    low += half;
    high += low < half;
    /* Long division, one bit at a time; the remainder stays below c < 2^63. */
    litryn_u64 quotient = 0, rest = 0;
    for (int bit = 127; bit >= 0; --bit)
    {
        rest = rest << 1 | ((bit >= 64 ? high >> (bit - 64) : low >> bit) & 1u);
        const bool take = rest >= (litryn_u64)c;
        rest -= take ? (litryn_u64)c : 0;
        if (take && (bit >= 62 || quotient >> 62))
        {
            return LITRYN_ERROR_LIMIT;
        }
        quotient = quotient << 1 | take;
    }
    *out = negative ? -(int64_t)quotient : (int64_t)quotient;
    return LITRYN_OK;
}

/* floor(sqrt(v[0]^2 + ... + v[n - 1]^2)) of Q31.32 entries, in Q31.32, exactly, from the 128-bit
 * sum; each entry below 2^48 in magnitude and n at most 4. */
static litryn_result root_of_squares(const int64_t *v, size_t n, int64_t *out)
{
    litryn_u64 low = 0, high = 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (v[i] <= -(INT64_C(1) << 48) || v[i] >= (INT64_C(1) << 48))
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_u64 magnitude = (litryn_u64)(v[i] < 0 ? -v[i] : v[i]);
        litryn_u64 h, l;
        wide_product(magnitude, magnitude, &h, &l);
        low += l;
        high += h + (low < l);
    }
    litryn_u64 below = 0, above = UINT64_C(1) << 50; /* The root is below 2^50. */
    while (above - below > 1)
    {
        const litryn_u64 middle = below + (above - below) / 2;
        litryn_u64 h, l;
        wide_product(middle, middle, &h, &l);
        if (h < high || (h == high && l <= low))
        {
            below = middle;
        }
        else
        {
            above = middle;
        }
    }
    *out = (int64_t)below;
    return LITRYN_OK;
}

/* How much `m` scales a length, Q31.32: floor(sqrt(a^2 + b^2)). */
static litryn_result map_scale(const litryn_affine *m, int64_t *out)
{
    const int64_t column[2] = {m->a, m->b};
    return root_of_squares(column, 2, out);
}

/* A Q31.32 length mapped by `m` (which keeps angles), in Q31.32: times its scale, half away from
 * zero, so a dash's length keeps its precision along a long line. */
static litryn_result mapped_length(const litryn_affine *m, int64_t length, int64_t *out)
{
    int64_t scale;
    TRY(map_scale(m, &scale));
    return mul_div(length, scale, LITRYN_AFFINE_ONE, out);
}

bool litryn_effect_round_pen(const litryn_affine *m)
{
    const int64_t near = INT64_C(1) << 8;
    const int64_t ad = m->a - m->d, bc = m->b + m->c, a_d = m->a + m->d, b_c = m->b - m->c;
    return (ad >= -near && ad <= near && bc >= -near && bc <= near) ||
           (a_d >= -near && a_d <= near && b_c >= -near && b_c <= near);
}

litryn_result litryn_effect_glyph_coordinate(uint32_t bits, int64_t *out)
{
    /* sign, 8 exponent bits, 23 fraction bits: (-1)^s 1.f 2^(e - 127), or 0.f 2^-126 at e = 0. */
    const unsigned exponent = (unsigned)(bits >> 23) & 0xffu;
    const uint32_t fraction = bits & 0x7fffffu;
    if (exponent == 0xffu)
    {
        return LITRYN_ERROR_LIMIT; /* An infinity or a NaN. */
    }
    const litryn_u64 significand = exponent ? fraction | 0x800000u : fraction;
    /* The value is significand * 2^(power), power = e - 150 (-149 at e = 0); in Q31.32 that is
     * significand * 2^(power + 32). */
    const int shift = (exponent ? (int)exponent : 1) - 150 + 32;
    litryn_u64 magnitude = 0;
    if (shift >= 0)
    {
        /* Below 2^20 design units: significand * 2^shift < 2^52. */
        if (shift >= 29 || significand >> (52 - shift))
        {
            return LITRYN_ERROR_LIMIT;
        }
        magnitude = significand << shift;
    }
    else if (shift > -26)
    {
        /* The nearest, ties away from zero. */
        magnitude = (significand + (UINT64_C(1) << (-shift - 1))) >> -shift;
    }
    *out = bits >> 31 ? -(int64_t)magnitude : (int64_t)magnitude;
    return LITRYN_OK;
}

litryn_result litryn_effect_glyph_map(int64_t size, uint32_t upem, litryn_u64 numerator,
                                      litryn_u64 denominator, const int64_t axes[4], int64_t x,
                                      int64_t y, litryn_affine *out)
{
    if (size < 0 || !upem || !numerator || !denominator || numerator > (litryn_u64)INT64_MAX ||
        denominator > (litryn_u64)INT64_MAX / upem || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    int64_t sx, sy;
    TRY(mul_div(size, (int64_t)numerator, (int64_t)(denominator * upem), &sx));
    TRY(mul_div(size, 1, (int64_t)upem, &sy));
    litryn_affine g = {.a = sx, .d = -sy, .e = x, .f = y};
    if (axes)
    {
        /* The axes' columns, the images of the inline and block axes, times diag(sx, -sy). */
        TRY(mul_div(axes[0], sx, LITRYN_AFFINE_ONE, &g.a));
        TRY(mul_div(axes[1], sx, LITRYN_AFFINE_ONE, &g.b));
        TRY(mul_div(axes[2], -sy, LITRYN_AFFINE_ONE, &g.c));
        TRY(mul_div(axes[3], -sy, LITRYN_AFFINE_ONE, &g.d));
    }
    *out = g;
    return LITRYN_OK;
}

/* One stroke being taken apart into pieces. Points are grid units in raster space. */
typedef struct stroker
{
    content *c;
    const litryn_effect_grid *g;
    item_edges *out;
    int64_t half;       /* Half the mapped width, Q31.32. */
    litryn_u64 limit16; /* The miter limit, Q16. */
    unsigned char cap, join;
    litryn_vector *disc; /* Scratch: a disc's flattened edges. */
    /* A pen the item's map does not keep round (litryn_effect_coverage): points are then in pen
     * space, the item's own coordinates scaled by `scale`, and each piece's point is mapped into
     * raster space by `pen` (the map's linear part over `scale`, its translation in grid units). */
    bool skewed;
    litryn_affine pen;
} stroker;

/* A piece's point in raster space. */
static litryn_result pen_point(const stroker *k, const int64_t in[2], int64_t out[2])
{
    if (!k->skewed)
    {
        out[0] = in[0];
        out[1] = in[1];
        return LITRYN_OK;
    }
    return litryn_affine_apply(&k->pen, in[0], in[1], &out[0], &out[1]);
}

/* A closed polygon (n at most 4), turned to the pieces' common direction (positive area in raster
 * space). */
static litryn_result piece(stroker *k, const int64_t (*points)[2], size_t n)
{
    int64_t v[4][2];
    for (size_t i = 0; i < n; ++i)
    {
        TRY(pen_point(k, points[i], v[i]));
    }
    int64_t area = 0;
    for (size_t i = 1; i + 1 < n; ++i)
    {
        /* Relative to the first point: products of piece-sized spans. */
        const int64_t ax = v[i][0] - v[0][0], ay = v[i][1] - v[0][1];
        const int64_t bx = v[i + 1][0] - v[0][0], by = v[i + 1][1] - v[0][1];
        area += ax * by - ay * bx;
    }
    if (!area)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n; ++i)
    {
        TRY(put_edge(k->c, k->g, v[i], v[(i + 1) % n], area < 0, k->out));
    }
    return LITRYN_OK;
}

/* A disc of radius half at a point: path_geometry's ellipse, flattened as a fill is. */
static litryn_result disc(stroker *k, const int64_t at[2])
{
    if (at[0] < -LITRYN_PATH_GRID_RANGE || at[0] > LITRYN_PATH_GRID_RANGE ||
        at[1] < -LITRYN_PATH_GRID_RANGE || at[1] > LITRYN_PATH_GRID_RANGE)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const int64_t x = at[0] * 65536, y = at[1] * 65536;
    litryn_path_segment e[6];
    TRY(litryn_path_ellipse_segments(x - k->half, y - k->half, x + k->half, y + k->half, e));
    litryn_vector_clear(k->disc);
    TRY(litryn_path_flatten(e, 6, SIZE_MAX, k->disc));
    /* In pen space each edge mapped, the disc then the pen's ellipse; its area about its centre. */
    litryn_path_edge *f = k->disc->data;
    int64_t centre[2];
    TRY(pen_point(k, at, centre));
    for (size_t i = 0; k->skewed && i < k->disc->length; ++i)
    {
        const int64_t from[2] = {f[i].x[0], f[i].y[0]}, to[2] = {f[i].x[1], f[i].y[1]};
        int64_t p[2], q[2];
        TRY(pen_point(k, from, p));
        TRY(pen_point(k, to, q));
        f[i] = (litryn_path_edge){.x = {p[0], q[0]}, .y = {p[1], q[1]}};
    }
    int64_t area = 0;
    for (size_t i = 0; i < k->disc->length; ++i)
    {
        area += (f[i].x[0] - centre[0]) * (f[i].y[1] - centre[1]) -
                (f[i].y[0] - centre[1]) * (f[i].x[1] - centre[0]);
    }
    for (size_t i = 0; area && i < k->disc->length; ++i)
    {
        const int64_t from[2] = {f[i].x[0], f[i].y[0]}, to[2] = {f[i].x[1], f[i].y[1]};
        TRY(put_edge(k->c, k->g, from, to, area < 0, k->out));
    }
    return LITRYN_OK;
}

/* An edge's unit normal (-dy, dx) / length at 2^30, and its offset half the width long. */
static litryn_result normal(const stroker *k, const int64_t p[2], const int64_t q[2],
                            int64_t unit[2], int64_t offset[2])
{
    const int64_t dx = q[0] - p[0], dy = q[1] - p[1];
    int64_t length;
    TRY(litryn_path_chord_length(dx, dy, &length));
    if (!length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(mul_div(-dy, INT64_C(1) << 46, length, &unit[0]));
    TRY(mul_div(dx, INT64_C(1) << 46, length, &unit[1]));
    TRY(mul_div(unit[0], k->half, INT64_C(1) << 46, &offset[0]));
    TRY(mul_div(unit[1], k->half, INT64_C(1) << 46, &offset[1]));
    return LITRYN_OK;
}

/* The join at v between an edge arriving along d1 and one leaving along d2. */
static litryn_result join(stroker *k, const int64_t v[2], const int64_t d1[2], const int64_t d2[2],
                          const int64_t u1[2], const int64_t o1[2], const int64_t u2[2],
                          const int64_t o2[2])
{
    const int64_t cross = d1[0] * d2[1] - d1[1] * d2[0];
    const int64_t dot = d1[0] * d2[0] + d1[1] * d2[1];
    if (k->join == 1)
    {
        return cross || dot < 0 ? disc(k, v) : LITRYN_OK;
    }
    if (!cross)
    {
        return LITRYN_OK; /* Straight on; turned right back, the bevel and the miter are nothing. */
    }
    /* The outer side: away from the turn. */
    const int64_t s = cross > 0 ? -1 : 1;
    const int64_t a[2] = {v[0] + s * o1[0], v[1] + s * o1[1]};
    const int64_t b[2] = {v[0] + s * o2[0], v[1] + s * o2[1]};
    /* 1 + cos(turn) at 2^30 is 2 cos^2(turn / 2); mitred while limit^2 cos^2(turn / 2) >= 1. */
    const int64_t together =
        (INT64_C(1) << 30) + floor_div(u1[0] * u2[0] + u1[1] * u2[1], INT64_C(1) << 30);
    litryn_u64 high = 0, low = 0;
    if (together > 0)
    {
        wide_product(k->limit16 * k->limit16, (litryn_u64)together, &high, &low);
    }
    if (k->join == 0 && (high || low >> 63))
    {
        /* The tip: v plus (o1 + o2) / (1 + cos(turn)), outward. */
        int64_t tip[2];
        for (size_t axis = 0; axis < 2; ++axis)
        {
            TRY(mul_div(s * (u1[axis] + u2[axis]), k->half, together * 65536, &tip[axis]));
            tip[axis] += v[axis];
        }
        const int64_t quad[4][2] = {{v[0], v[1]}, {a[0], a[1]}, {tip[0], tip[1]}, {b[0], b[1]}};
        return piece(k, quad, 4);
    }
    const int64_t triangle[3][2] = {{v[0], v[1]}, {a[0], a[1]}, {b[0], b[1]}};
    return piece(k, triangle, 3);
}

/* An open end at p, `o` the offset of the run's normal there taken facing out of the run: its cap.
 * A normal (-dy, dx) faces along (dx, dy) = (o.y, -o.x). */
static litryn_result cap(stroker *k, const int64_t p[2], const int64_t o[2])
{
    if (k->cap == 1)
    {
        return disc(k, p);
    }
    if (k->cap != 2)
    {
        return LITRYN_OK;
    }
    const int64_t out[2] = {o[1], -o[0]};
    const int64_t square[4][2] = {{p[0] + o[0], p[1] + o[1]},
                                  {p[0] + o[0] + out[0], p[1] + o[1] + out[1]},
                                  {p[0] - o[0] + out[0], p[1] - o[1] + out[1]},
                                  {p[0] - o[0], p[1] - o[1]}};
    return piece(k, square, 4);
}

/* One run of points (n at least 2, no two neighbours equal): its edges' rectangles, its joins, and
 * its caps or, closed (its last point its first), the join where it closes. */
static litryn_result run(stroker *k, const int64_t (*p)[2], size_t n, bool closed)
{
    int64_t first_u[2] = {0}, first_o[2] = {0}, first_d[2] = {0};
    int64_t last_u[2] = {0}, last_o[2] = {0}, last_d[2] = {0};
    for (size_t i = 0; i + 1 < n; ++i)
    {
        int64_t u[2], o[2];
        TRY(normal(k, p[i], p[i + 1], u, o));
        const int64_t d[2] = {p[i + 1][0] - p[i][0], p[i + 1][1] - p[i][1]};
        const int64_t box[4][2] = {{p[i][0] + o[0], p[i][1] + o[1]},
                                   {p[i + 1][0] + o[0], p[i + 1][1] + o[1]},
                                   {p[i + 1][0] - o[0], p[i + 1][1] - o[1]},
                                   {p[i][0] - o[0], p[i][1] - o[1]}};
        TRY(piece(k, box, 4));
        if (i)
        {
            TRY(join(k, p[i], last_d, d, last_u, last_o, u, o));
        }
        else
        {
            memcpy(first_u, u, sizeof(u));
            memcpy(first_o, o, sizeof(o));
            memcpy(first_d, d, sizeof(d));
        }
        memcpy(last_u, u, sizeof(u));
        memcpy(last_o, o, sizeof(o));
        memcpy(last_d, d, sizeof(d));
    }
    if (closed)
    {
        return join(k, p[0], last_d, first_d, last_u, last_o, first_u, first_o);
    }
    /* The start's cap faces back along the first edge, the end's on along the last. */
    const int64_t back[2] = {-first_o[0], -first_o[1]};
    TRY(cap(k, p[0], back));
    return cap(k, p[n - 1], last_o);
}

/* The points of a dash being gathered, and where the dash pattern stands. */
typedef struct dasher
{
    litryn_vector *points; /* int64_t[2] */
    const int64_t *dash;   /* Mapped, Q31.32. */
    size_t count, at;
    int64_t left; /* Of dash[at], Q31.32. */
    size_t cuts;  /* Every cut of the item: bounded as its edges are, however short its dashes. */
} dasher;

static litryn_result point(litryn_vector *points, const int64_t p[2])
{
    const int64_t (*last)[2] =
        points->length ? (const int64_t (*)[2])points->data + points->length - 1 : NULL;
    if (last && (*last)[0] == p[0] && (*last)[1] == p[1])
    {
        return LITRYN_OK;
    }
    return litryn_vector_append(points, p, 1);
}

static litryn_result flush(stroker *k, litryn_vector *points)
{
    const litryn_result r = points->length > 1
                                ? run(k, (const int64_t (*)[2])points->data, points->length, false)
                                : LITRYN_OK;
    litryn_vector_clear(points);
    return r;
}

/* One subpath's flattened edges, dashed: each dash an open run. */
static litryn_result dashes(stroker *k, dasher *d, const litryn_path_edge *f, size_t n)
{
    d->at = 0;
    d->left = d->dash[0];
    litryn_vector_clear(d->points);
    for (size_t i = 0; i < n; ++i)
    {
        const int64_t p[2] = {f[i].x[0], f[i].y[0]}, q[2] = {f[i].x[1], f[i].y[1]};
        int64_t length;
        TRY(litryn_path_chord_length(q[0] - p[0], q[1] - p[1], &length));
        int64_t done = 0; /* Along this edge, Q31.32. */
        if (!(d->at & 1u))
        {
            TRY(point(d->points, p));
        }
        while (length - done >= d->left)
        {
            if (++d->cuts > LITRYN_EFFECT_CUTS)
            {
                return LITRYN_ERROR_LIMIT;
            }
            done += d->left;
            int64_t cut[2];
            for (size_t axis = 0; axis < 2; ++axis)
            {
                TRY(mul_div(q[axis] - p[axis], done, length, &cut[axis]));
                cut[axis] += p[axis];
            }
            TRY(point(d->points, cut));
            if (!(d->at & 1u))
            {
                TRY(flush(k, d->points));
            }
            d->at = (d->at + 1) % d->count;
            d->left = d->dash[d->at];
        }
        d->left -= length - done;
        if (!(d->at & 1u))
        {
            TRY(point(d->points, q));
        }
        else
        {
            litryn_vector_clear(d->points);
        }
    }
    return !(d->at & 1u) ? flush(k, d->points) : LITRYN_OK;
}

/* A STROKE item's pieces: each subpath flattened open, then its run (or its dashes). */
static litryn_result stroke_outline(content *c, const litryn_effect_item *it,
                                    const litryn_effect_grid *g, litryn_vector *mapped,
                                    litryn_vector *flat, item_edges *out)
{
    if (it->width <= 0 || it->miter < LITRYN_AFFINE_ONE || it->miter > (INT64_C(1000) << 32) ||
        it->cap > 2 || it->join > 2 || (it->dash_count && !it->dash) || (it->dash_count & 1u))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    stroker k = {.c = c,
                 .g = g,
                 .out = out,
                 .limit16 = (litryn_u64)it->miter >> 16,
                 .cap = it->cap,
                 .join = it->join,
                 .skewed = !litryn_effect_round_pen(&it->matrix)};
    /* A pen the map skews or scales unevenly is stroked round in pen space, the item's own
     * coordinates scaled by s = sqrt(a^2 + b^2 + c^2 + d^2), and each piece mapped by the map over
     * s, which shortens no length by more than s does (its norm is at most 1): the pieces are the
     * item's own stroke mapped, as PDF and SVG stroke under a skewing map, and flattening's error
     * stays within its bound. */
    litryn_effect_item pen_item = *it;
    if (k.skewed)
    {
        const int64_t linear[4] = {it->matrix.a, it->matrix.b, it->matrix.c, it->matrix.d};
        int64_t scale;
        TRY(root_of_squares(linear, 4, &scale));
        if (scale <= 0)
        {
            return LITRYN_ERROR_LIMIT;
        }
        for (size_t i = 0; i < 4; ++i)
        {
            int64_t *entry = i == 0 ? &k.pen.a : i == 1 ? &k.pen.b : i == 2 ? &k.pen.c : &k.pen.d;
            TRY(mul_div(linear[i], LITRYN_AFFINE_ONE, scale, entry));
        }
        /* The translation in grid units (1/65536 inch), half away from zero. */
        TRY(mul_div(it->matrix.e, 1, 65536, &k.pen.e));
        TRY(mul_div(it->matrix.f, 1, 65536, &k.pen.f));
        pen_item.matrix = (litryn_affine){.a = scale, .d = scale};
    }
    const litryn_affine *m = &pen_item.matrix;
    int64_t width;
    TRY(mapped_length(m, it->width, &width));
    k.half = width / 2;
    for (size_t i = 0; i < it->dash_count; ++i)
    {
        if (it->dash[i] <= 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    TRY(map_path(&pen_item, mapped));
    edges_begin(c, out);
    litryn_vector disc_edges = {0}, points = {0}, sub = {0}, dash = {0};
    litryn_result r = litryn_vector_init(&dash, c->a, sizeof(int64_t), _Alignof(int64_t));
    r = r == LITRYN_OK ? litryn_vector_reserve(&dash, it->dash_count) : r;
    for (size_t i = 0; r == LITRYN_OK && i < it->dash_count; ++i)
    {
        int64_t length = 0;
        r = mapped_length(m, it->dash[i], &length);
        /* One too short to follow is refused. */
        r = r == LITRYN_OK && length <= 0 ? LITRYN_ERROR_LIMIT : r;
        r = r == LITRYN_OK ? litryn_vector_append(&dash, &length, 1) : r;
    }
    dasher d = {.count = it->dash_count, .dash = dash.data};
    r = r == LITRYN_OK ? litryn_vector_init(&disc_edges, c->a, sizeof(litryn_path_edge),
                                            _Alignof(litryn_path_edge))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&points, c->a, 2 * sizeof(int64_t), _Alignof(int64_t))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&sub, c->a, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    k.disc = &disc_edges;
    d.points = &points;
    const litryn_path_segment *s = mapped->data;
    const size_t n = mapped->length;
    int64_t start[2] = {0, 0};
    for (size_t i = 0; r == LITRYN_OK && i < n;)
    {
        /* One subpath: a move (or the last start, after a close), then up to the next move or
         * through a close. */
        litryn_vector_clear(&sub);
        litryn_path_segment head = {.verb = LITRYN_PATH_MOVE, .x = {start[0]}, .y = {start[1]}};
        if (s[i].verb == LITRYN_PATH_MOVE)
        {
            head = s[i++];
        }
        start[0] = head.x[0];
        start[1] = head.y[0];
        r = litryn_vector_append(&sub, &head, 1);
        while (r == LITRYN_OK && i < n && s[i].verb != LITRYN_PATH_MOVE)
        {
            r = litryn_vector_append(&sub, &s[i], 1);
            if (s[i++].verb == LITRYN_PATH_CLOSE)
            {
                break;
            }
        }
        bool closed = false;
        litryn_vector_clear(flat);
        r = r == LITRYN_OK ? litryn_path_flatten_open(sub.data, sub.length, SIZE_MAX, flat, &closed)
                           : r;
        const litryn_path_edge *f = flat->data;
        const size_t edges = r == LITRYN_OK ? flat->length : 0;
        if (!edges)
        {
            continue; /* No length: nothing. */
        }
        if (d.count)
        {
            r = dashes(&k, &d, f, edges);
            continue;
        }
        litryn_vector_clear(&points);
        const int64_t first[2] = {f[0].x[0], f[0].y[0]};
        r = point(&points, first);
        for (size_t e = 0; r == LITRYN_OK && e < edges; ++e)
        {
            const int64_t to[2] = {f[e].x[1], f[e].y[1]};
            r = point(&points, to);
        }
        /* Closed where it ends at its start: that point is then the join's, not a cap's. */
        const int64_t (*pts)[2] = (const int64_t (*)[2])points.data;
        const size_t count = points.length;
        const bool round =
            closed && count > 2 && pts[count - 1][0] == pts[0][0] && pts[count - 1][1] == pts[0][1];
        r = r == LITRYN_OK && count > 1 ? run(&k, pts, count, round) : r;
    }
    litryn_vector_destroy(&disc_edges);
    litryn_vector_destroy(&points);
    litryn_vector_destroy(&sub);
    litryn_vector_destroy(&dash);
    edges_end(out);
    return r;
}

/* An IMAGE checked, and its map back. */
static litryn_result image_prepare(const litryn_effect_item *it, item_edges *out)
{
    if (!it->pixels || !it->pixel_width || !it->pixel_height || it->pixel_width > 65536u ||
        it->pixel_height > 65536u || it->place[0] >= it->place[2] || it->place[1] >= it->place[3] ||
        it->place[0] < -(INT64_C(1) << 44) || it->place[2] > (INT64_C(1) << 44) ||
        it->place[1] < -(INT64_C(1) << 44) || it->place[3] > (INT64_C(1) << 44))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_affine_invert(&it->matrix, &out->inverse);
}

/* The alpha, Q16, of an IMAGE at sample (sx, sy) of the grid. */
static uint32_t image_alpha(const litryn_effect_item *it, const item_edges *e,
                            const litryn_effect_grid *g, int64_t sx, int64_t sy)
{
    /* The sample's point in fine units (litryn_effect_coverage), then Q31.32 inches, floored. */
    const int64_t per = (int64_t)g->step * 1024;
    const int64_t fine[2] = {(g->origin[0] * 4 + sx) * per + per / 2,
                             (g->origin[1] * 4 + sy) * per + per / 2};
    const int64_t at[2] = {floor_div(fine[0] * 65536, FINE_PER_GRID),
                           floor_div(fine[1] * 65536, FINE_PER_GRID)};
    int64_t x, y;
    if (litryn_affine_apply(&e->inverse, at[0], at[1], &x, &y) != LITRYN_OK)
    {
        return 0;
    }
    const int64_t width = it->place[2] - it->place[0], height = it->place[3] - it->place[1];
    x -= it->place[0];
    y -= it->place[1];
    if (x < 0 || y < 0 || x >= width || y >= height)
    {
        return 0;
    }
    /* The pixel shown there: the picture as shown is the samples turned by the orientation, its
     * columns the stored rows for 5 to 8. Products below 2^45 * 2^16 = 2^61. */
    const unsigned o = it->orientation;
    const int64_t w = it->pixel_width, h = it->pixel_height;
    const int64_t shown_column = floor_div(x * (o >= 5 ? h : w), width);
    const int64_t shown_row = floor_div(y * (o >= 5 ? w : h), height);
    int64_t column = shown_column, row = shown_row;
    switch (o)
    {
        case 2:
            column = w - 1 - shown_column;
            break;
        case 3:
            column = w - 1 - shown_column;
            row = h - 1 - shown_row;
            break;
        case 4:
            row = h - 1 - shown_row;
            break;
        case 5:
            column = shown_row;
            row = shown_column;
            break;
        case 6:
            column = shown_row;
            row = h - 1 - shown_column;
            break;
        case 7:
            column = w - 1 - shown_row;
            row = h - 1 - shown_column;
            break;
        case 8:
            column = w - 1 - shown_row;
            row = shown_column;
            break;
        default:
            break;
    }
    const unsigned a = it->pixels[((size_t)row * it->pixel_width + (size_t)column) * 4 + 3];
    return (uint32_t)(((litryn_u64)a * Q16 + 127u) / 255u);
}

/* Items checked for nesting, and every outline in raster coordinates. */
static litryn_result content_build(litryn_allocator a, const litryn_effect_item *items,
                                   size_t count, const litryn_effect_grid *g, content *c)
{
    *c = (content){
        .a = a, .count = count, .samples = {(int64_t)g->width * 4, (int64_t)g->height * 4}};
    unsigned depth = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_effect_item *it = &items[i];
        if ((it->op != LITRYN_EFFECT_CLOSE && it->count && !it->path) ||
            ((it->op == LITRYN_EFFECT_STROKE || it->op == LITRYN_EFFECT_IMAGE) && !it->count) ||
            (it->op == LITRYN_EFFECT_FILL && !it->count) ||
            (it->op == LITRYN_EFFECT_OPEN &&
             (it->opacity < 0 || it->opacity > LITRYN_AFFINE_ONE)) ||
            (it->op == LITRYN_EFFECT_MASK && (it->count || it->clipped)) ||
            (it->masked && it->op != LITRYN_EFFECT_OPEN) || (unsigned)it->op > LITRYN_EFFECT_MASK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (it->op == LITRYN_EFFECT_OPEN || it->op == LITRYN_EFFECT_MASK)
        {
            ++depth;
            c->depth = depth > c->depth ? depth : c->depth;
        }
        else if (it->op == LITRYN_EFFECT_CLOSE)
        {
            if (!depth)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            --depth;
        }
    }
    if (depth || count > SIZE_MAX / sizeof(item_edges))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_init(&c->edges, a, sizeof(raster_edge), _Alignof(raster_edge)));
    void *memory = NULL;
    litryn_result r =
        count ? litryn_allocate(a, count * sizeof(item_edges), _Alignof(item_edges), &memory)
              : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        content_release(c);
        return r;
    }
    c->items = memory;
    if (c->items)
    {
        memset(c->items, 0, count * sizeof(item_edges));
    }
    /* Each CLOSE's OPEN: the nearest unmatched one before it. */
    for (size_t i = 0; i < count; ++i)
    {
        if (items[i].op != LITRYN_EFFECT_CLOSE)
        {
            continue;
        }
        size_t open = i;
        for (unsigned nested = 0;;)
        {
            --open;
            if (items[open].op == LITRYN_EFFECT_CLOSE)
            {
                ++nested;
            }
            else if ((items[open].op == LITRYN_EFFECT_OPEN ||
                      items[open].op == LITRYN_EFFECT_MASK) &&
                     !nested--)
            {
                break;
            }
        }
        c->items[i].open = open;
        /* A mask's body is the alpha of the OPEN right after it, and only a masked OPEN has one. */
        const bool body = items[open].op == LITRYN_EFFECT_MASK;
        const bool next = i + 1 < count && items[i + 1].masked;
        if (body != next)
        {
            content_release(c);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (items[i].masked && (!i || items[i - 1].op != LITRYN_EFFECT_CLOSE))
        {
            content_release(c);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_vector mapped = {0}, flat = {0};
    r = litryn_vector_init(&mapped, a, sizeof(litryn_path_segment), _Alignof(litryn_path_segment));
    r = r == LITRYN_OK
            ? litryn_vector_init(&flat, a, sizeof(litryn_path_edge), _Alignof(litryn_path_edge))
            : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        if (items[i].op == LITRYN_EFFECT_FILL ||
            (items[i].op == LITRYN_EFFECT_OPEN && items[i].clipped))
        {
            r = item_outline(c, &items[i], g, &mapped, &flat, &c->items[i]);
        }
        else if (items[i].op == LITRYN_EFFECT_STROKE)
        {
            r = stroke_outline(c, &items[i], g, &mapped, &flat, &c->items[i]);
        }
        else if (items[i].op == LITRYN_EFFECT_IMAGE)
        {
            r = image_prepare(&items[i], &c->items[i]);
            r = r == LITRYN_OK ? item_outline(c, &items[i], g, &mapped, &flat, &c->items[i]) : r;
        }
    }
    litryn_vector_destroy(&mapped);
    litryn_vector_destroy(&flat);
    if (r != LITRYN_OK)
    {
        content_release(c);
    }
    return r;
}

/* Q16 compositing: a child's alpha through its scope's clip and opacity, and source-over. */
static uint32_t scoped(uint32_t child, bool inside, uint32_t opacity)
{
    return inside ? (uint32_t)(((litryn_u64)child * opacity + Q16 / 2) >> 16) : 0;
}

/* A scope's alpha through its mask's alpha, both Q16. */
static uint32_t masked(uint32_t child, uint32_t mask)
{
    return (uint32_t)(((litryn_u64)child * mask + Q16 / 2) >> 16);
}

static uint32_t over(uint32_t below, uint32_t above)
{
    return below + (uint32_t)(((litryn_u64)above * (Q16 - below) + Q16 / 2) >> 16);
}

static uint32_t opacity16(int64_t opacity)
{
    const litryn_u64 o = ((litryn_u64)opacity + (UINT64_C(1) << 15)) >> 16;
    return o > Q16 ? Q16 : (uint32_t)o;
}

static bool inside_winding(int32_t winding, bool even_odd)
{
    return even_odd ? (winding & 1) != 0 : winding != 0;
}

/* A pixel's alpha from its 16 samples' Q16 sum, half up. */
static unsigned char pixel_alpha(litryn_u64 sum)
{
    return (unsigned char)((sum * 255u + (UINT64_C(1) << 19)) >> 20);
}

/* One row's samples' winding for one item: wind[i] for i in [*lo, *hi), zero elsewhere. `diff`
 * is samples + 1 zeros and is zero again on return. */
static void row_winding(const content *c, const item_edges *e, int64_t row, int32_t *diff,
                        int32_t *wind, int64_t *lo, int64_t *hi)
{
    const raster_edge *edges = (const raster_edge *)c->edges.data + e->first;
    const int64_t y = row * SUB + SUB / 2;
    const int64_t samples = c->samples[0];
    int64_t first = samples, last = 0;
    for (size_t k = 0; k < e->count; ++k)
    {
        const raster_edge *d = &edges[k];
        if (y < d->y0 || y >= d->y1)
        {
            continue;
        }
        /* Samples left of the crossing: x_s = s * SUB + SUB / 2 < x0 + (y - y0) dx / dy. */
        const int64_t dy = d->y1 - d->y0;
        const int64_t n = d->x0 * dy + (y - d->y0) * (d->x1 - d->x0);
        int64_t left = ceil_div(ceil_div(n, dy) - SUB / 2, SUB);
        left = left < 0 ? 0 : left > samples ? samples : left;
        /* A sample left of every crossing winds their sum, zero for closed outlines: so each
         * crossing takes its direction away from the samples at and after it. */
        diff[left] -= d->dir;
        last = left > last ? left : last;
        first = left < first ? left : first;
    }
    /* Only [first, last) can be inside. */
    if (first > last)
    {
        first = last = 0;
    }
    *lo = first;
    *hi = last;
    int32_t w = 0;
    for (int64_t s = first; s < last; ++s)
    {
        w += diff[s];
        diff[s] = 0;
        wind[s] = w;
    }
    diff[last] = 0;
}

litryn_result litryn_effect_coverage(litryn_allocator a, const litryn_effect_item *items,
                                     size_t count, const litryn_effect_grid *g,
                                     unsigned char *alpha)
{
    if ((!items && count) || !grid_valid(g) || !alpha)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    content c;
    TRY(content_build(a, items, count, g, &c));
    const size_t samples = (size_t)c.samples[0];
    const size_t layers = (size_t)c.depth + 1;
    /* Rows of Q16 samples, one per open scope and the base, and as many for masks (a mask's body
     * closed at a depth is the alpha of the scope opened next at that depth); winding scratch;
     * pixel sums. */
    if (layers > SIZE_MAX / 2 / sizeof(uint32_t) / samples ||
        2 * layers * samples * sizeof(uint32_t) >
            SIZE_MAX - (2 * samples + 1) * sizeof(int32_t) - (size_t)g->width * sizeof(litryn_u64))
    {
        content_release(&c);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    const size_t bytes = 2 * layers * samples * sizeof(uint32_t) +
                         (2 * samples + 1) * sizeof(int32_t) +
                         (size_t)g->width * sizeof(litryn_u64);
    void *memory = NULL;
    litryn_result r = litryn_allocate(a, bytes, _Alignof(litryn_u64), &memory);
    if (r != LITRYN_OK)
    {
        content_release(&c);
        return r;
    }
    litryn_u64 *sums = memory;
    uint32_t *rows = (uint32_t *)(sums + g->width);
    uint32_t *masks = rows + layers * samples;
    int32_t *wind = (int32_t *)(masks + layers * samples);
    int32_t *diff = wind + samples;
    memset(diff, 0, (samples + 1) * sizeof(int32_t));
    for (uint32_t py = 0; py < g->height; ++py)
    {
        memset(sums, 0, (size_t)g->width * sizeof(litryn_u64));
        for (int64_t row = (int64_t)py * 4; row < (int64_t)py * 4 + 4; ++row)
        {
            unsigned depth = 0;
            memset(rows, 0, samples * sizeof(uint32_t));
            for (size_t i = 0; i < count; ++i)
            {
                const litryn_effect_item *it = &items[i];
                const item_edges *e = &c.items[i];
                if (it->op == LITRYN_EFFECT_OPEN || it->op == LITRYN_EFFECT_MASK)
                {
                    ++depth;
                    memset(rows + depth * samples, 0, samples * sizeof(uint32_t));
                    continue;
                }
                uint32_t *top = rows + depth * samples;
                if (it->op == LITRYN_EFFECT_FILL || it->op == LITRYN_EFFECT_STROKE)
                {
                    if (row < e->top || row >= e->bottom)
                    {
                        continue;
                    }
                    int64_t lo, hi;
                    row_winding(&c, e, row, diff, wind, &lo, &hi);
                    const bool even_odd = it->op == LITRYN_EFFECT_FILL && it->even_odd;
                    for (int64_t s = lo; s < hi; ++s)
                    {
                        top[s] = inside_winding(wind[s], even_odd) ? Q16 : top[s];
                    }
                    continue;
                }
                if (it->op == LITRYN_EFFECT_IMAGE)
                {
                    if (row < e->top || row >= e->bottom)
                    {
                        continue;
                    }
                    int64_t lo, hi;
                    row_winding(&c, e, row, diff, wind, &lo, &hi);
                    for (int64_t s = lo; s < hi; ++s)
                    {
                        top[s] = wind[s] ? over(top[s], image_alpha(it, e, g, s, row)) : top[s];
                    }
                    continue;
                }
                const size_t open = e->open;
                const litryn_effect_item *scope = &items[open];
                if (scope->op == LITRYN_EFFECT_MASK)
                {
                    memcpy(masks + depth * samples, top, samples * sizeof(uint32_t));
                    --depth;
                    continue;
                }
                const uint32_t *mask = scope->masked ? masks + depth * samples : NULL;
                const uint32_t o = opacity16(scope->opacity);
                uint32_t *below = top - samples;
                int64_t lo = 0, hi = (int64_t)samples;
                if (scope->clipped)
                {
                    lo = hi = 0;
                    const item_edges *clip = &c.items[open];
                    if (clip->count && row >= clip->top && row < clip->bottom)
                    {
                        row_winding(&c, clip, row, diff, wind, &lo, &hi);
                    }
                }
                for (int64_t s = lo; s < hi; ++s)
                {
                    const bool in = !scope->clipped || inside_winding(wind[s], scope->even_odd);
                    const uint32_t child = mask ? masked(top[s], mask[s]) : top[s];
                    below[s] = over(below[s], scoped(child, in, o));
                }
                --depth;
            }
            for (size_t s = 0; s < samples; ++s)
            {
                sums[s / 4] += rows[s];
            }
        }
        for (uint32_t px = 0; px < g->width; ++px)
        {
            alpha[(size_t)py * g->width + px] = pixel_alpha(sums[px]);
        }
    }
    litryn_deallocate(a, memory, bytes, _Alignof(litryn_u64));
    content_release(&c);
    return LITRYN_OK;
}

/* Whether one sample is inside an item's outline, by the sign of each edge's cross product. */
static bool sample_inside(const content *c, const item_edges *e, bool even_odd, int64_t x,
                          int64_t y)
{
    const raster_edge *edges = (const raster_edge *)c->edges.data + e->first;
    int32_t winding = 0;
    for (size_t k = 0; k < e->count; ++k)
    {
        const raster_edge *d = &edges[k];
        if (y >= d->y0 && y < d->y1 &&
            (d->x1 - d->x0) * (y - d->y0) - (d->y1 - d->y0) * (x - d->x0) > 0)
        {
            winding += d->dir;
        }
    }
    return inside_winding(winding, even_odd);
}

litryn_result litryn_effect_coverage_reference(litryn_allocator a, const litryn_effect_item *items,
                                               size_t count, const litryn_effect_grid *g,
                                               unsigned char *alpha)
{
    if ((!items && count) || !grid_valid(g) || !alpha)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    content c;
    TRY(content_build(a, items, count, g, &c));
    const size_t layers = (size_t)c.depth + 1;
    void *memory = NULL;
    litryn_result r =
        litryn_allocate(a, 2 * layers * sizeof(uint32_t), _Alignof(uint32_t), &memory);
    if (r != LITRYN_OK)
    {
        content_release(&c);
        return r;
    }
    uint32_t *stack = memory, *mask_at = stack + layers;
    for (uint32_t py = 0; py < g->height; ++py)
    {
        for (uint32_t px = 0; px < g->width; ++px)
        {
            litryn_u64 sum = 0;
            for (unsigned sy = 0; sy < 4; ++sy)
            {
                for (unsigned sx = 0; sx < 4; ++sx)
                {
                    const int64_t x = ((int64_t)px * 4 + sx) * SUB + SUB / 2;
                    const int64_t y = ((int64_t)py * 4 + sy) * SUB + SUB / 2;
                    unsigned depth = 0;
                    stack[0] = 0;
                    for (size_t i = 0; i < count; ++i)
                    {
                        const litryn_effect_item *it = &items[i];
                        if (it->op == LITRYN_EFFECT_OPEN || it->op == LITRYN_EFFECT_MASK)
                        {
                            stack[++depth] = 0;
                        }
                        else if (it->op == LITRYN_EFFECT_IMAGE)
                        {
                            const int64_t sxi = (int64_t)px * 4 + sx, syi = (int64_t)py * 4 + sy;
                            if (sample_inside(&c, &c.items[i], false, x, y))
                            {
                                stack[depth] =
                                    over(stack[depth], image_alpha(it, &c.items[i], g, sxi, syi));
                            }
                        }
                        else if (it->op == LITRYN_EFFECT_FILL || it->op == LITRYN_EFFECT_STROKE)
                        {
                            if (sample_inside(&c, &c.items[i],
                                              it->op == LITRYN_EFFECT_FILL && it->even_odd, x, y))
                            {
                                stack[depth] = Q16;
                            }
                        }
                        else
                        {
                            const size_t open = c.items[i].open;
                            const litryn_effect_item *scope = &items[open];
                            if (scope->op == LITRYN_EFFECT_MASK)
                            {
                                mask_at[depth] = stack[depth];
                                --depth;
                                continue;
                            }
                            const bool in = !scope->clipped || sample_inside(&c, &c.items[open],
                                                                             scope->even_odd, x, y);
                            const uint32_t child =
                                scope->masked ? masked(stack[depth], mask_at[depth]) : stack[depth];
                            stack[depth - 1] = over(stack[depth - 1],
                                                    scoped(child, in, opacity16(scope->opacity)));
                            --depth;
                        }
                    }
                    sum += stack[0];
                }
            }
            alpha[(size_t)py * g->width + px] = pixel_alpha(sum);
        }
    }
    litryn_deallocate(a, memory, 2 * layers * sizeof(uint32_t), _Alignof(uint32_t));
    content_release(&c);
    return LITRYN_OK;
}

/* The three passes' windows: each output averages [i - lead, i - lead + size). */
static void passes(unsigned box, unsigned size[3], unsigned lead[3])
{
    if (box % 2)
    {
        for (size_t k = 0; k < 3; ++k)
        {
            size[k] = box;
            lead[k] = (box - 1) / 2;
        }
        return;
    }
    size[0] = size[1] = box;
    size[2] = box + 1;
    lead[0] = box / 2;
    lead[1] = box / 2 - 1;
    lead[2] = box / 2;
}

/* One pass over n values `stride` apart, from `in` (contiguous) into `out` (contiguous). */
static void box_pass(const unsigned char *in, unsigned char *out, size_t n, unsigned size,
                     unsigned lead, bool reference)
{
    const int64_t count = (int64_t)n;
    int64_t sum = 0;
    if (!reference)
    {
        for (int64_t j = -(int64_t)lead; j < (int64_t)size - (int64_t)lead; ++j)
        {
            sum += j >= 0 && j < count ? in[j] : 0;
        }
    }
    for (int64_t i = 0; i < count; ++i)
    {
        const int64_t start = i - (int64_t)lead;
        if (reference)
        {
            sum = 0;
            for (int64_t j = start; j < start + (int64_t)size; ++j)
            {
                sum += j >= 0 && j < count ? in[j] : 0;
            }
        }
        out[i] = (unsigned char)((sum + size / 2) / size);
        if (!reference)
        {
            const int64_t enter = start + (int64_t)size;
            sum += (enter < count ? in[enter] : 0) - (start >= 0 ? in[start] : 0);
        }
    }
}

static litryn_result blur(litryn_allocator a, const litryn_effect_grid *g, unsigned char *alpha,
                          bool reference)
{
    if (!grid_valid(g) || !alpha)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (g->box == 1)
    {
        return LITRYN_OK;
    }
    unsigned size[3], lead[3];
    passes(g->box, size, lead);
    const size_t longest = g->width > g->height ? g->width : g->height;
    void *memory = NULL;
    TRY(litryn_allocate(a, 2 * longest, 1, &memory));
    unsigned char *line = memory;
    unsigned char *next = line + longest;
    for (int axis = 0; axis < 2; ++axis)
    {
        const size_t n = axis ? g->height : g->width;
        const size_t lines = axis ? g->width : g->height;
        const size_t step = axis ? g->width : 1;
        const size_t across = axis ? 1 : g->width;
        for (size_t l = 0; l < lines; ++l)
        {
            unsigned char *at = alpha + l * across;
            for (size_t i = 0; i < n; ++i)
            {
                line[i] = at[i * step];
            }
            for (size_t k = 0; k < 3; ++k)
            {
                box_pass(line, next, n, size[k], lead[k], reference);
                unsigned char *swap = line;
                line = next;
                next = swap;
            }
            for (size_t i = 0; i < n; ++i)
            {
                at[i * step] = line[i];
            }
        }
    }
    /* Three swaps per line leave the halves exchanged: the allocation starts at the lower. */
    litryn_deallocate(a, line < next ? line : next, 2 * longest, 1);
    return LITRYN_OK;
}

litryn_result litryn_effect_blur(litryn_allocator a, const litryn_effect_grid *g,
                                 unsigned char *alpha)
{
    return blur(a, g, alpha, false);
}

litryn_result litryn_effect_blur_reference(litryn_allocator a, const litryn_effect_grid *g,
                                           unsigned char *alpha)
{
    return blur(a, g, alpha, true);
}

/* PNG: chunks closed by CRC-32 (ISO 3309), the rows a zlib stream (RFC 1950) by core's deflate
 * (deflate.h). An effect is one paint at many alphas, so its PNG is indexed: palette entry i is
 * the paint, its tRNS alpha i, for i up to the largest alpha, and each pixel's index is its alpha;
 * each row filtered (litryn_png_filter_row). It decodes to the straight-alpha RGBA the effect
 * paints, with a quarter of RGBA's bytes through the compressor. */
/* Bytes appended as they are made, the room doubled as it fills. */
typedef struct png_buffer
{
    litryn_allocator a;
    unsigned char *data;
    size_t length, capacity;
} png_buffer;

static litryn_result buffer_append(void *context, const unsigned char *bytes, size_t count)
{
    png_buffer *b = context;
    if (count > b->capacity - b->length)
    {
        size_t capacity = b->capacity ? b->capacity : 4096;
        while (capacity - b->length < count)
        {
            if (capacity > SIZE_MAX / 2)
            {
                return LITRYN_ERROR_OUT_OF_MEMORY;
            }
            capacity *= 2;
        }
        void *grown = NULL;
        TRY(litryn_allocate(b->a, capacity, 1, &grown));
        if (b->length)
        {
            memcpy(grown, b->data, b->length);
        }
        if (b->data)
        {
            litryn_deallocate(b->a, b->data, b->capacity, 1);
        }
        b->data = grown;
        b->capacity = capacity;
    }
    memcpy(b->data + b->length, bytes, count);
    b->length += count;
    return LITRYN_OK;
}

static void buffer_release(png_buffer *b)
{
    if (b->data)
    {
        litryn_deallocate(b->a, b->data, b->capacity, 1);
    }
    *b = (png_buffer){.a = b->a};
}

static void put32(unsigned char *at, uint32_t v)
{
    at[0] = (unsigned char)(v >> 24);
    at[1] = (unsigned char)(v >> 16);
    at[2] = (unsigned char)(v >> 8);
    at[3] = (unsigned char)v;
}

static uint32_t get32(const unsigned char *at)
{
    return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

/* One chunk at `at`: its length, type, `length` bytes of data and its CRC. Returns its end. */
static unsigned char *chunk_put(unsigned char *at, const char type[4], const unsigned char *data,
                                size_t length)
{
    put32(at, (uint32_t)length);
    memcpy(at + 4, type, 4);
    if (length)
    {
        memcpy(at + 8, data, length);
    }
    put32(at + 8 + length, litryn_png_crc(0, at + 4, length + 4));
    return at + 12 + length;
}

static bool image_valid(uint32_t width, uint32_t height, const unsigned rgb[3], int64_t opacity,
                        size_t chunk)
{
    return rgb && width && height && width <= LITRYN_EFFECT_SIDE && height <= LITRYN_EFFECT_SIDE &&
           rgb[0] <= 255 && rgb[1] <= 255 && rgb[2] <= 255 && opacity >= 0 &&
           opacity <= LITRYN_AFFINE_ONE && chunk && chunk <= LITRYN_EFFECT_IDAT;
}

/* The PNG around its zlib stream `z`: signature, IHDR, the palette of `entries` and their tRNS,
 * the stream in IDAT chunks of at most `chunk` bytes, IEND; allocated at its exact size. */
static litryn_result image_assemble(litryn_allocator a, const png_buffer *z, uint32_t width,
                                    uint32_t height, const unsigned rgb[3], size_t entries,
                                    size_t chunk, litryn_effect_pixels *out)
{
    const litryn_u64 chunks = ((litryn_u64)z->length + chunk - 1) / chunk;
    const litryn_u64 size =
        8 + 25 + 12 + 3 * (litryn_u64)entries + 12 + entries + 12 * chunks + z->length + 12;
    if (size > SIZE_MAX)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    unsigned char *png = NULL;
    TRY(litryn_allocate(a, (size_t)size, 1, (void **)&png));
    static const unsigned char signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    memcpy(png, signature, 8);
    /* 8 bits, indexed; deflate, adaptive filters, not interlaced. */
    unsigned char header[13] = {0, 0, 0, 0, 0, 0, 0, 0, 8, 3, 0, 0, 0};
    put32(header, width);
    put32(header + 4, height);
    unsigned char *at = chunk_put(png + 8, "IHDR", header, 13);
    unsigned char table[3 * 256], alphas[256];
    for (size_t i = 0; i < entries; ++i)
    {
        table[3 * i] = (unsigned char)rgb[0];
        table[3 * i + 1] = (unsigned char)rgb[1];
        table[3 * i + 2] = (unsigned char)rgb[2];
        alphas[i] = (unsigned char)i;
    }
    at = chunk_put(at, "PLTE", table, 3 * entries);
    at = chunk_put(at, "tRNS", alphas, entries);
    for (size_t from = 0; from < z->length; from += chunk)
    {
        at = chunk_put(at, "IDAT", z->data + from,
                       z->length - from < chunk ? z->length - from : chunk);
    }
    at = chunk_put(at, "IEND", NULL, 0);
    *out = (litryn_effect_pixels){.png = png, .png_bytes = (size_t)size};
    return LITRYN_OK;
}

/* The PNG of `alpha` times `opacity` in the paint `rgb`: each row's indices (alphas) filtered and
 * compressed as it is made, then the chunks around the stream. */
static litryn_result image_encode(litryn_allocator a, const unsigned char *alpha, uint32_t width,
                                  uint32_t height, const unsigned rgb[3], int64_t opacity,
                                  size_t chunk, litryn_effect_pixels *out)
{
    const size_t length = width; /* An index a pixel. */
    const uint32_t o = opacity16(opacity);
    png_buffer z = {.a = a};
    void *memory = NULL;
    TRY(litryn_allocate(a, 4 * (length + 1), 1, &memory));
    unsigned char *above = memory, *row = above + length + 1, *trial = row + length + 1,
                  *best = trial + length + 1;
    memset(above, 0, length);
    litryn_deflate *d = NULL;
    const litryn_u64 streamed = ((litryn_u64)length + 1) * height;
    litryn_result r = litryn_deflate_create(a, LITRYN_DEFLATE_COMPRESS,
                                            streamed < SIZE_MAX ? (size_t)streamed : SIZE_MAX, &d);
    unsigned most = 0;
    for (uint32_t y = 0; r == LITRYN_OK && y < height; ++y)
    {
        const unsigned char *in = alpha + (size_t)y * width;
        for (size_t x = 0; x < width; ++x)
        {
            const unsigned char v = (unsigned char)(((litryn_u64)in[x] * o + Q16 / 2) >> 16);
            most = v > most ? v : most;
            row[x] = v;
        }
        litryn_png_filter_row(row, above, length, 1, trial, best);
        r = litryn_deflate_write(d, best, length + 1, y + 1 == height, buffer_append, &z);
        unsigned char *swap = above;
        above = row;
        row = swap;
    }
    litryn_deflate_destroy(d);
    litryn_deallocate(a, memory, 4 * (length + 1), 1);
    r = r == LITRYN_OK ? image_assemble(a, &z, width, height, rgb, most + 1, chunk, out) : r;
    buffer_release(&z);
    return r;
}

litryn_result litryn_effect_image_chunked(litryn_allocator a, const unsigned char *alpha,
                                          uint32_t width, uint32_t height, const unsigned rgb[3],
                                          int64_t opacity, size_t chunk, litryn_effect_pixels *out)
{
    if (!alpha || !out || !image_valid(width, height, rgb, opacity, chunk))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_effect_pixels){0};
    return image_encode(a, alpha, width, height, rgb, opacity, chunk, out);
}

void litryn_effect_pixels_release(litryn_allocator a, litryn_effect_pixels *p)
{
    if (p && p->png)
    {
        litryn_deallocate(a, p->png, p->png_bytes, 1);
    }
    if (p)
    {
        *p = (litryn_effect_pixels){0};
    }
}

/* PNG's five filters undone in place over rows of `length` bytes, a byte a pixel, after their type
 * bytes, each against the row before it, already restored. */
static bool unfilter(unsigned char *raw, size_t length, uint32_t height)
{
    for (uint32_t y = 0; y < height; ++y)
    {
        unsigned char *row = raw + (size_t)y * (length + 1);
        const unsigned char *above = y ? row - length : NULL;
        const unsigned type = row[0];
        if (type > 4)
        {
            return false;
        }
        ++row;
        for (size_t i = 0; i < length; ++i)
        {
            const unsigned a = i ? row[i - 1] : 0;
            const unsigned b = above ? above[i] : 0;
            const unsigned c = above && i ? above[i - 1] : 0;
            const int p = (int)a + (int)b - (int)c;
            const int pa = p > (int)a ? p - (int)a : (int)a - p;
            const int pb = p > (int)b ? p - (int)b : (int)b - p;
            const int pc = p > (int)c ? p - (int)c : (int)c - p;
            const unsigned predicted = type == 0              ? 0
                                       : type == 1            ? a
                                       : type == 2            ? b
                                       : type == 3            ? (a + b) / 2
                                       : pa <= pb && pa <= pc ? a
                                       : pb <= pc             ? b
                                                              : c;
            row[i] = (unsigned char)(row[i] + predicted);
        }
    }
    return true;
}

/* An effect image's chunks, read from their headers alone: IHDR (this width and height, 8 bits,
 * indexed), the palette and its alphas, and the IDAT chunks, the first at `idat`. */
typedef struct effect_chunks
{
    const unsigned char *table, *alphas, *idat;
    size_t entries, alpha_count, idat_bytes, idats;
} effect_chunks;

static litryn_result chunks_read(const litryn_effect_pixels *p, uint32_t width, uint32_t height,
                                 effect_chunks *c)
{
    static const unsigned char signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    *c = (effect_chunks){0};
    if (!p || !p->png || !width || !height || width > LITRYN_EFFECT_SIDE ||
        height > LITRYN_EFFECT_SIDE || p->png_bytes < 8 || memcmp(p->png, signature, 8))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool header = false;
    for (size_t at = 8; at < p->png_bytes;)
    {
        if (p->png_bytes - at < 12 || get32(p->png + at) > p->png_bytes - at - 12)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t length = get32(p->png + at);
        const unsigned char *type = p->png + at + 4, *data = p->png + at + 8;
        if (!memcmp(type, "IHDR", 4))
        {
            static const unsigned char rest[3] = {0, 0, 0};
            header = length == 13 && get32(data) == width && get32(data + 4) == height &&
                     data[8] == 8 && data[9] == 3 && !memcmp(data + 10, rest, 3);
        }
        else if (!memcmp(type, "PLTE", 4))
        {
            c->table = data;
            c->entries = length / 3;
        }
        else if (!memcmp(type, "tRNS", 4))
        {
            c->alphas = data;
            c->alpha_count = length;
        }
        else if (!memcmp(type, "IDAT", 4))
        {
            c->idat = c->idats ? c->idat : data;
            c->idat_bytes += length;
            ++c->idats;
        }
        at += 12 + length;
    }
    return header && c->idats && c->entries && c->alpha_count <= c->entries
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_effect_pixels_paint(const litryn_effect_pixels *p, uint32_t width,
                                         uint32_t height, unsigned rgb[3])
{
    effect_chunks c;
    if (!rgb)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(chunks_read(p, width, height, &c));
    bool shaped = c.entries <= 256 && c.alpha_count == c.entries;
    for (size_t i = 0; shaped && i < c.entries; ++i)
    {
        shaped = !memcmp(c.table + 3 * i, c.table, 3) && c.alphas[i] == i;
    }
    if (!shaped)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; k < 3; ++k)
    {
        rgb[k] = c.table[k];
    }
    return LITRYN_OK;
}

litryn_result litryn_effect_pixels_decode(litryn_allocator a, const litryn_effect_pixels *p,
                                          uint32_t width, uint32_t height, unsigned char **rgba)
{
    if (!rgba)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *rgba = NULL;
    effect_chunks c;
    TRY(chunks_read(p, width, height, &c));
    const unsigned char *table = c.table, *alphas = c.alphas, *idat = c.idat;
    const size_t entries = c.entries, alpha_count = c.alpha_count, idat_bytes = c.idat_bytes,
                 idats = c.idats;
    const litryn_u64 raw_bytes = ((litryn_u64)width + 1) * height;
    const litryn_u64 pixel_bytes = (litryn_u64)width * height * 4;
    if (raw_bytes > SIZE_MAX || pixel_bytes > SIZE_MAX)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    /* The stream whole: in place when it is one chunk, else gathered. */
    void *gathered = NULL;
    if (idats > 1)
    {
        TRY(litryn_allocate(a, idat_bytes, 1, &gathered));
        size_t made = 0;
        for (size_t at = 8; at < p->png_bytes; at += 12 + get32(p->png + at))
        {
            if (!memcmp(p->png + at + 4, "IDAT", 4))
            {
                memcpy((unsigned char *)gathered + made, p->png + at + 8, get32(p->png + at));
                made += get32(p->png + at);
            }
        }
        idat = gathered;
    }
    void *raw = NULL, *pixels = NULL;
    litryn_result r = litryn_allocate(a, (size_t)raw_bytes, 1, &raw);
    size_t written = 0;
    /* Any stream but one of exactly these rows is no effect image of this size. */
    r = r == LITRYN_OK && (litryn_pdf_inflate(idat, idat_bytes, raw, (size_t)raw_bytes, &written) !=
                               LITRYN_OK ||
                           written != raw_bytes || !unfilter(raw, width, height))
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : r;
    r = r == LITRYN_OK ? litryn_allocate(a, (size_t)pixel_bytes, 1, &pixels) : r;
    for (uint32_t y = 0; r == LITRYN_OK && y < height; ++y)
    {
        const unsigned char *in = (const unsigned char *)raw + (size_t)y * ((size_t)width + 1) + 1;
        unsigned char *to = (unsigned char *)pixels + (size_t)y * width * 4;
        for (size_t x = 0; x < width; ++x)
        {
            if (in[x] >= entries)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            memcpy(to + 4 * x, table + 3 * (size_t)in[x], 3);
            to[4 * x + 3] = in[x] < alpha_count ? alphas[in[x]] : 255;
        }
    }
    if (raw)
    {
        litryn_deallocate(a, raw, (size_t)raw_bytes, 1);
    }
    if (gathered)
    {
        litryn_deallocate(a, gathered, idat_bytes, 1);
    }
    if (r != LITRYN_OK && pixels)
    {
        litryn_deallocate(a, pixels, (size_t)pixel_bytes, 1);
        pixels = NULL;
    }
    *rgba = pixels;
    return r;
}

litryn_result litryn_effect_render(litryn_allocator a, const litryn_effect_item *items,
                                   size_t count, const litryn_effect_grid *g, const unsigned rgb[3],
                                   int64_t opacity, litryn_effect_pixels *out)
{
    if (!grid_valid(g) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((litryn_u64)g->width * g->height > SIZE_MAX)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (!image_valid(g->width, g->height, rgb, opacity, LITRYN_EFFECT_IDAT))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The alpha plane first: past the memory there is, nothing is computed. */
    *out = (litryn_effect_pixels){0};
    const size_t pixels = (size_t)g->width * g->height;
    void *memory = NULL;
    TRY(litryn_allocate(a, pixels, 1, &memory));
    unsigned char *alpha = memory;
    litryn_result r = litryn_effect_coverage(a, items, count, g, alpha);
    r = r == LITRYN_OK ? litryn_effect_blur(a, g, alpha) : r;
    r = r == LITRYN_OK
            ? image_encode(a, alpha, g->width, g->height, rgb, opacity, LITRYN_EFFECT_IDAT, out)
            : r;
    if (memory)
    {
        litryn_deallocate(a, memory, pixels, 1);
    }
    return r;
}

litryn_result litryn_effect_render_feather(litryn_allocator a, const litryn_effect_item *items,
                                           size_t count, const litryn_effect_grid *g,
                                           litryn_effect_pixels *out)
{
    if (!grid_valid(g) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((litryn_u64)g->width * g->height > SIZE_MAX)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    static const unsigned white[3] = {255, 255, 255};
    if (!image_valid(g->width, g->height, white, LITRYN_AFFINE_ONE, LITRYN_EFFECT_IDAT))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The alpha plane first, as litryn_effect_render's. */
    *out = (litryn_effect_pixels){0};
    const size_t pixels = (size_t)g->width * g->height;
    void *memory = NULL;
    TRY(litryn_allocate(a, pixels, 1, &memory));
    unsigned char *alpha = memory;
    litryn_result r = litryn_effect_coverage(a, items, count, g, alpha);
    r = r == LITRYN_OK ? litryn_effect_blur(a, g, alpha) : r;
    for (size_t i = 0; r == LITRYN_OK && i < pixels; ++i)
    {
        alpha[i] = alpha[i] > 127 ? (unsigned char)(2 * alpha[i] - 255) : 0;
    }
    r = r == LITRYN_OK ? image_encode(a, alpha, g->width, g->height, white, LITRYN_AFFINE_ONE,
                                      LITRYN_EFFECT_IDAT, out)
                       : r;
    if (memory)
    {
        litryn_deallocate(a, memory, pixels, 1);
    }
    return r;
}
