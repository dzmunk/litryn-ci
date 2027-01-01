#include "path_geometry.h"
#include "integer_ratio.h"
#include "layout_unit.h"
#include <stdlib.h>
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

litryn_result litryn_path_rectangle_segments(litryn_layout_unit left, litryn_layout_unit top,
                                             litryn_layout_unit right, litryn_layout_unit bottom,
                                             litryn_path_segment out[5])
{
    if (!out || left >= right || top >= bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_path_segment s[5] = {{.verb = LITRYN_PATH_MOVE, .x = {left}, .y = {top}},
                                      {.verb = LITRYN_PATH_LINE, .x = {right}, .y = {top}},
                                      {.verb = LITRYN_PATH_LINE, .x = {right}, .y = {bottom}},
                                      {.verb = LITRYN_PATH_LINE, .x = {left}, .y = {bottom}},
                                      {.verb = LITRYN_PATH_CLOSE}};
    memcpy(out, s, sizeof(s));
    return LITRYN_OK;
}

litryn_result litryn_path_rectangle(litryn_layout_unit left, litryn_layout_unit top,
                                    litryn_layout_unit right, litryn_layout_unit bottom,
                                    litryn_vector *segments)
{
    litryn_path_segment s[5];
    if (!segments)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result made = litryn_path_rectangle_segments(left, top, right, bottom, s);
    return made != LITRYN_OK ? made : litryn_vector_append(segments, s, 5);
}

/* An ellipse's handle: 2372112624 / 2^32, about 0.5523, a little more than a quarter circle's
 * 4 (sqrt(2) - 1) / 3; every ellipse is drawn with it as it always was. */
#define KAPPA UINT64_C(2372112624)

static litryn_result kappa_of(litryn_layout_unit radius, litryn_layout_unit *out)
{
    return litryn_layout_scale_ratio(radius, KAPPA, UINT64_C(1) << 32, out);
}

/* A rounded corner's handle (LANGUAGE §5): a quarter circle's 4/3 tan(pi / 8) = 4 (sqrt(2) - 1)
 * / 3 in Q0.62, so the radius times it is rounded once, to the nearest unit (ties to even). */
#define CORNER_KAPPA UINT64_C(2546963858985337603)

static litryn_result corner_kappa_of(litryn_layout_unit radius, litryn_layout_unit *out)
{
    return litryn_layout_scale_ratio(radius, CORNER_KAPPA, UINT64_C(1) << 62, out);
}

/* How long the level or upright piece from a to b is, and which way it runs. */
static int64_t piece_of(const int64_t a[2], const int64_t b[2], int64_t way[2])
{
    int64_t length = 0;
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const int64_t run = b[axis] - a[axis];
        way[axis] = run > 0 ? 1 : run < 0 ? -1 : 0;
        length += run < 0 ? -run : run;
    }
    return length;
}

litryn_result litryn_path_right_angles(const int64_t (*at)[2], size_t count, int64_t radius,
                                       litryn_path_segment *out, size_t *made)
{
    *made = 0;
    if (count < 2 || radius < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t n = 0;
    out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_MOVE};
    int64_t taken = 0; /* Of the piece at hand, by the turn before it. */
    for (size_t k = 1; k < count; ++k)
    {
        const int64_t turn[2] = {at[k][0] - at[0][0], at[k][1] - at[0][1]};
        int64_t in[2];
        int64_t on[2] = {0, 0};
        const int64_t before = piece_of(at[k - 1], at[k], in);
        int64_t round = 0;
        int64_t handle = 0;
        if (k + 1 < count)
        {
            const int64_t after = piece_of(at[k], at[k + 1], on);
            const int64_t room[2] = {k > 1 ? before / 2 : before,
                                     k + 2 < count ? after / 2 : after};
            round = radius < room[0] ? radius : room[0];
            round = round < room[1] ? round : room[1];
            TRY(corner_kappa_of(round, &handle));
        }
        if (before > taken + round)
        {
            out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_LINE,
                                             .x = {turn[0] - round * in[0]},
                                             .y = {turn[1] - round * in[1]}};
        }
        if (round)
        {
            const int64_t rest = round - handle;
            out[n++] = (litryn_path_segment){
                .verb = LITRYN_PATH_CUBIC,
                .x = {turn[0] - rest * in[0], turn[0] + rest * on[0], turn[0] + round * on[0]},
                .y = {turn[1] - rest * in[1], turn[1] + rest * on[1], turn[1] + round * on[1]}};
        }
        taken = round;
    }
    *made = n;
    return LITRYN_OK;
}

/* The part of the piece from a to b inside the box, its two ends in `in` in the piece's order. */
static litryn_result inside_part(const int64_t a[2], const int64_t b[2], const int64_t box[4],
                                 int64_t in[2][2], bool *any)
{
    const int64_t run[2] = {b[0] - a[0], b[1] - a[1]};
    const size_t major = llabs(run[1]) > llabs(run[0]) ? 1 : 0;
    const int64_t way = run[major] < 0 ? -1 : 1;
    memcpy(in[0], a, sizeof(in[0]));
    memcpy(in[1], b, sizeof(in[1]));
    *any = false;
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const bool forward = run[axis] > 0;
        const int64_t edge[2] = {forward ? box[axis] : box[axis + 2],
                                 forward ? box[axis + 2] : box[axis]};
        if (forward ? a[axis] >= edge[1] || b[axis] <= edge[0]
                    : a[axis] <= (run[axis] ? edge[1] : box[axis]) ||
                          b[axis] >= (run[axis] ? edge[0] : box[axis + 2]))
        {
            return LITRYN_OK;
        }
        for (size_t k = 0; run[axis] && k < 2; ++k)
        {
            const int64_t far = llabs(edge[k] - a[axis]);
            const bool ahead = forward ? edge[k] > a[axis] : edge[k] < a[axis];
            int64_t at[2];
            if (!ahead || far >= llabs(run[axis]))
            {
                continue;
            }
            TRY(litryn_path_between(a, b, far, llabs(run[axis]), at));
            if (k ? way * (at[major] - in[1][major]) < 0 : way * (at[major] - in[0][major]) > 0)
            {
                memcpy(in[k], at, sizeof(in[k]));
            }
        }
    }
    *any = way * (in[1][major] - in[0][major]) > 0;
    return LITRYN_OK;
}

/* Adds the path through the `count` places of `part` to what starts at `origin`. */
static litryn_result add_part(const int64_t (*part)[2], size_t count, int64_t radius,
                              const int64_t origin[2], litryn_path_segment *out, size_t *made)
{
    if (count < 2)
    {
        return LITRYN_OK;
    }
    size_t added = 0;
    TRY(litryn_path_right_angles(part, count, radius, out + *made, &added));
    for (size_t i = *made; i < *made + added; ++i)
    {
        for (size_t k = 0; k < (out[i].verb == LITRYN_PATH_CUBIC ? 3u : 1u); ++k)
        {
            out[i].x[k] += part[0][0] - origin[0];
            out[i].y[k] += part[0][1] - origin[1];
        }
    }
    *made += added;
    return LITRYN_OK;
}

litryn_result litryn_path_beside_box(const int64_t (*at)[2], size_t count, int64_t radius,
                                     const int64_t box[4], litryn_path_segment *out, size_t *made)
{
    enum
    {
        PLACES = 16
    };

    int64_t part[PLACES + 1][2];
    size_t places = 0;
    *made = 0;
    if (count < 2 || count > PLACES)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(part[places++], at[0], sizeof(part[0]));
    for (size_t k = 1; k < count; ++k)
    {
        int64_t in[2][2];
        bool any = false;
        TRY(inside_part(at[k - 1], at[k], box, in, &any));
        if (any)
        {
            if (memcmp(in[0], at[k - 1], sizeof(in[0])) != 0)
            {
                memcpy(part[places++], in[0], sizeof(part[0]));
            }
            TRY(add_part((const int64_t (*)[2])part, places, radius, at[0], out, made));
            memcpy(part[0], in[1], sizeof(part[0]));
            places = 1;
        }
        if (!any || memcmp(in[1], at[k], sizeof(in[1])) != 0)
        {
            memcpy(part[places++], at[k], sizeof(part[0]));
        }
    }
    return add_part((const int64_t (*)[2])part, places, radius, at[0], out, made);
}

litryn_result litryn_path_ellipse_segments(litryn_layout_unit left, litryn_layout_unit top,
                                           litryn_layout_unit right, litryn_layout_unit bottom,
                                           litryn_path_segment out[6])
{
    if (!out || left >= right || top >= bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((left < 0 && right > INT64_MAX + left) || (top < 0 && bottom > INT64_MAX + top))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_layout_unit rx = (right - left) / 2;
    const litryn_layout_unit ry = (bottom - top) / 2;
    const litryn_layout_unit cx = left + rx;
    const litryn_layout_unit cy = top + ry;
    litryn_layout_unit kx;
    litryn_layout_unit ky;
    TRY(kappa_of(rx, &kx));
    TRY(kappa_of(ry, &ky));
    const litryn_path_segment s[6] = {
        {.verb = LITRYN_PATH_MOVE, .x = {right}, .y = {cy}},
        {.verb = LITRYN_PATH_CUBIC, .x = {right, cx + kx, cx}, .y = {cy + ky, bottom, bottom}},
        {.verb = LITRYN_PATH_CUBIC, .x = {cx - kx, left, left}, .y = {bottom, cy + ky, cy}},
        {.verb = LITRYN_PATH_CUBIC, .x = {left, cx - kx, cx}, .y = {cy - ky, top, top}},
        {.verb = LITRYN_PATH_CUBIC, .x = {cx + kx, right, right}, .y = {top, cy - ky, cy}},
        {.verb = LITRYN_PATH_CLOSE}};
    memcpy(out, s, sizeof(s));
    return LITRYN_OK;
}

void litryn_path_corners_clamp(litryn_layout_unit width, litryn_layout_unit height,
                               litryn_layout_unit radius[4])
{
    const litryn_layout_unit shorter = width < height ? width : height;
    const litryn_layout_unit most = shorter > 0 ? shorter / 2 : 0;
    for (size_t k = 0; k < 4; ++k)
    {
        radius[k] = radius[k] < 0 ? 0 : radius[k] > most ? most : radius[k];
    }
}

litryn_result litryn_path_rounded_rectangle_segments(litryn_layout_unit left,
                                                     litryn_layout_unit top,
                                                     litryn_layout_unit right,
                                                     litryn_layout_unit bottom,
                                                     const litryn_layout_unit radius[4],
                                                     litryn_path_segment out[10], size_t *count)
{
    if (!out || !count || !radius || left >= right || top >= bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((left < 0 && right > INT64_MAX + left) || (top < 0 && bottom > INT64_MAX + top))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_layout_unit width = right - left;
    const litryn_layout_unit height = bottom - top;
    const litryn_layout_unit shorter = width < height ? width : height;
    litryn_layout_unit k[4];
    for (size_t i = 0; i < 4; ++i)
    {
        if (radius[i] < 0 || radius[i] > shorter / 2)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(corner_kappa_of(radius[i], &k[i]));
    }
    const litryn_layout_unit tl = radius[0];
    const litryn_layout_unit tr = radius[1];
    const litryn_layout_unit br = radius[2];
    const litryn_layout_unit bl = radius[3];
    /* Clockwise from the top edge's start, each corner a quarter circle as one cubic. */
    const litryn_path_segment all[9] = {
        {.verb = LITRYN_PATH_LINE, .x = {right - tr}, .y = {top}},
        {.verb = LITRYN_PATH_CUBIC,
         .x = {right - tr + k[1], right, right},
         .y = {top, top + tr - k[1], top + tr}},
        {.verb = LITRYN_PATH_LINE, .x = {right}, .y = {bottom - br}},
        {.verb = LITRYN_PATH_CUBIC,
         .x = {right, right - br + k[2], right - br},
         .y = {bottom - br + k[2], bottom, bottom}},
        {.verb = LITRYN_PATH_LINE, .x = {left + bl}, .y = {bottom}},
        {.verb = LITRYN_PATH_CUBIC,
         .x = {left + bl - k[3], left, left},
         .y = {bottom, bottom - bl + k[3], bottom - bl}},
        {.verb = LITRYN_PATH_LINE, .x = {left}, .y = {top + tl}},
        {.verb = LITRYN_PATH_CUBIC,
         .x = {left, left + tl - k[0], left + tl},
         .y = {top + tl - k[0], top, top}}};
    const litryn_layout_unit corner[4] = {tr, br, bl, tl};
    size_t n = 0;
    out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_MOVE, .x = {left + tl}, .y = {top}};
    litryn_layout_unit x = left + tl;
    litryn_layout_unit y = top;
    for (size_t i = 0; i < 8; ++i)
    {
        const litryn_path_segment *s = &all[i];
        const bool arc = s->verb == LITRYN_PATH_CUBIC;
        const size_t end = arc ? 2 : 0;
        /* An edge of no length and a corner of no radius draw nothing; the last edge, back to the
         * start, is the close's. */
        if (arc ? !corner[i / 2] : (s->x[0] == x && s->y[0] == y) || (i == 6 && !tl))
        {
            continue;
        }
        out[n++] = *s;
        x = s->x[end];
        y = s->y[end];
    }
    out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
    *count = n;
    return LITRYN_OK;
}

/* floor(n / d) for a positive d. */
static litryn_layout_unit floor_divide(litryn_layout_unit n, litryn_layout_unit d)
{
    const litryn_layout_unit q = n / d;
    return n % d && n < 0 ? q - 1 : q;
}

litryn_result litryn_path_corner_arc(litryn_layout_unit x, litryn_layout_unit y,
                                     litryn_layout_unit radius, unsigned corner, bool halves,
                                     litryn_path_segment *out)
{
    const litryn_layout_unit most = INT64_C(1) << 58;
    if (!out || corner > 3 || radius <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (radius > most || x > most || x < -most || y > most || y < -most)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_layout_unit k;
    TRY(corner_kappa_of(radius, &k));
    /* Where it starts, from the centre, and the way it then runs: each a quarter turn clockwise
     * (y down) from the corner before. */
    static const int start[4][2] = {{-1, 0}, {0, -1}, {1, 0}, {0, 1}};
    const int *s = start[corner];
    const int *t = start[(corner + 1) % 4];
    const int *u = start[(corner + 2) % 4];
    const litryn_layout_unit p[4][2] = {
        {x + radius * s[0], y + radius * s[1]},
        {x + radius * s[0] + k * t[0], y + radius * s[1] + k * t[1]},
        {x + radius * t[0] - k * u[0], y + radius * t[1] - k * u[1]},
        {x + radius * t[0], y + radius * t[1]}};
    if (!halves)
    {
        out[0] = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC,
                                       .x = {p[1][0], p[2][0], p[3][0]},
                                       .y = {p[1][1], p[2][1], p[3][1]}};
        return LITRYN_OK;
    }
    litryn_layout_unit h[5][2]; /* The first half's handles, the middle, the second's handles. */
    for (size_t a = 0; a < 2; ++a)
    {
        h[0][a] = floor_divide(p[0][a] + p[1][a], 2);
        h[1][a] = floor_divide(p[0][a] + 2 * p[1][a] + p[2][a], 4);
        h[2][a] = floor_divide(p[0][a] + 3 * p[1][a] + 3 * p[2][a] + p[3][a], 8);
        h[3][a] = floor_divide(p[1][a] + 2 * p[2][a] + p[3][a], 4);
        h[4][a] = floor_divide(p[2][a] + p[3][a], 2);
    }
    out[0] = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC,
                                   .x = {h[0][0], h[1][0], h[2][0]},
                                   .y = {h[0][1], h[1][1], h[2][1]}};
    out[1] = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC,
                                   .x = {h[3][0], h[4][0], p[3][0]},
                                   .y = {h[3][1], h[4][1], p[3][1]}};
    return LITRYN_OK;
}

litryn_result litryn_path_rounded_open_segments(litryn_layout_unit left, litryn_layout_unit top,
                                                litryn_layout_unit right, litryn_layout_unit bottom,
                                                const litryn_layout_unit radius[4], bool top_open,
                                                litryn_path_segment out[8], size_t *count)
{
    if (!out || !count || !radius || left >= right || top >= bottom ||
        (top_open ? radius[0] || radius[1] : radius[2] || radius[3]))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((left < 0 && right > INT64_MAX + left) || (top < 0 && bottom > INT64_MAX + top))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_layout_unit shorter = right - left < bottom - top ? right - left : bottom - top;
    litryn_layout_unit k[4];
    for (size_t i = 0; i < 4; ++i)
    {
        if (radius[i] < 0 || radius[i] > shorter / 2)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(corner_kappa_of(radius[i], &k[i]));
    }
    const litryn_layout_unit tl = radius[0];
    const litryn_layout_unit tr = radius[1];
    const litryn_layout_unit br = radius[2];
    const litryn_layout_unit bl = radius[3];
    size_t n = 0;
    if (top_open)
    {
        /* Down the right edge, round the bottom corners, up the left edge. */
        out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_MOVE, .x = {right}, .y = {top}};
        out[n++] =
            (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {right}, .y = {bottom - br}};
        if (br)
        {
            out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC,
                                             .x = {right, right - br + k[2], right - br},
                                             .y = {bottom - br + k[2], bottom, bottom}};
        }
        out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {left + bl}, .y = {bottom}};
        if (bl)
        {
            out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC,
                                             .x = {left + bl - k[3], left, left},
                                             .y = {bottom, bottom - bl + k[3], bottom - bl}};
        }
        out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {left}, .y = {top}};
    }
    else
    {
        /* Up the left edge, round the top corners, down the right edge. */
        out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_MOVE, .x = {left}, .y = {bottom}};
        out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {left}, .y = {top + tl}};
        if (tl)
        {
            out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC,
                                             .x = {left, left + tl - k[0], left + tl},
                                             .y = {top + tl - k[0], top, top}};
        }
        out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {right - tr}, .y = {top}};
        if (tr)
        {
            out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC,
                                             .x = {right - tr + k[1], right, right},
                                             .y = {top, top + tr - k[1], top + tr}};
        }
        out[n++] = (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {right}, .y = {bottom}};
    }
    *count = n;
    return LITRYN_OK;
}

static litryn_u64 root(litryn_u64 n)
{
    litryn_u64 r = 0;
    for (litryn_u64 bit = (litryn_u64)1 << 62; bit; bit >>= 2)
    {
        if (n >= r + bit)
        {
            n -= r + bit;
            r = (r >> 1) + bit;
        }
        else
        {
            r >>= 1;
        }
    }
    return r;
}

/* distance * part / length, rounded toward zero; |part| <= length. */
static litryn_result along(int64_t distance, int64_t part, litryn_u64 length, int64_t *out)
{
    litryn_u64 quotient = 0;
    litryn_u64 remainder = 0;
    const litryn_u64 magnitude = part < 0 ? (litryn_u64)(-part) : (litryn_u64)part;
    TRY(litryn_integer_product_ratio((litryn_u64)distance, magnitude, length, &quotient,
                                     &remainder));
    *out = part < 0 ? -(int64_t)quotient : (int64_t)quotient;
    return LITRYN_OK;
}

litryn_result litryn_path_head(unsigned kind, int64_t x, int64_t y, int64_t dx, int64_t dy,
                               int64_t width, litryn_path_segment out[6], size_t *count)
{
    const int64_t bound = INT64_C(1) << 62;
    if (!out || !count || kind < 1 || kind > 4 || width <= 0 || (!dx && !dy))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (width > bound / 16 || x < -bound || x > bound || y < -bound || y > bound || dx < -bound ||
        dx > bound || dy < -bound || dy > bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* The direction, its larger magnitude scaled into [2^29, 2^30): its length then fits. */
    int64_t ux = dx;
    int64_t uy = dy;
    const int64_t low = INT64_C(1) << 29;
    while ((ux < 0 ? -ux : ux) < low && (uy < 0 ? -uy : uy) < low)
    {
        ux *= 2;
        uy *= 2;
    }
    while ((ux < 0 ? -ux : ux) >= 2 * low || (uy < 0 ? -uy : uy) >= 2 * low)
    {
        ux /= 2;
        uy /= 2;
    }
    const litryn_u64 length = root((litryn_u64)(ux * ux) + (litryn_u64)(uy * uy));
    /* Points as multiples of the width along the direction and across it, to its left. */
    int64_t u[2][5];
    int64_t n[2][5];
    const int64_t distances[5] = {4 * width, 3 * width, 2 * width, width, width / 2};
    for (size_t k = 0; k < 5; ++k)
    {
        TRY(along(distances[k], ux, length, &u[0][k]));
        TRY(along(distances[k], uy, length, &u[1][k]));
        n[0][k] = -u[1][k];
        n[1][k] = u[0][k];
    }

    enum
    {
        FOUR,
        THREE,
        TWO,
        ONE,
        HALF
    };

#define POINT(verb_, a, b) \
    ((litryn_path_segment){.verb = (verb_), .x = {x + (a)[0] + (b)[0]}, .y = {y + (a)[1] + (b)[1]}})
    const int64_t zero[2] = {0, 0};
    const int64_t tip3[2] = {u[0][THREE], u[1][THREE]};
    const int64_t tip4[2] = {u[0][FOUR], u[1][FOUR]};
    const int64_t back[2] = {-u[0][ONE], -u[1][ONE]};
    const int64_t left[2] = {n[0][TWO], n[1][TWO]};
    const int64_t right[2] = {-n[0][TWO], -n[1][TWO]};
    const int64_t ahead[2] = {u[0][HALF], u[1][HALF]};
    const int64_t behind[2] = {-u[0][HALF], -u[1][HALF]};
    switch (kind)
    {
        case 1:
            out[0] = POINT(LITRYN_PATH_MOVE, tip3, zero);
            out[1] = POINT(LITRYN_PATH_LINE, back, left);
            out[2] = POINT(LITRYN_PATH_LINE, zero, zero);
            out[3] = POINT(LITRYN_PATH_LINE, back, right);
            out[4] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
            *count = 5;
            return LITRYN_OK;
        case 2:
            out[0] = POINT(LITRYN_PATH_MOVE, tip4, zero);
            out[1] = POINT(LITRYN_PATH_LINE, zero, left);
            out[2] = POINT(LITRYN_PATH_LINE, zero, right);
            out[3] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
            *count = 4;
            return LITRYN_OK;
        case 3:
            *count = 6;
            return litryn_path_ellipse_segments(x - 2 * width, y - 2 * width, x + 2 * width,
                                                y + 2 * width, out);
        default:
            out[0] = POINT(LITRYN_PATH_MOVE, ahead, left);
            out[1] = POINT(LITRYN_PATH_LINE, ahead, right);
            out[2] = POINT(LITRYN_PATH_LINE, behind, right);
            out[3] = POINT(LITRYN_PATH_LINE, behind, left);
            out[4] = (litryn_path_segment){.verb = LITRYN_PATH_CLOSE};
            *count = 5;
            return LITRYN_OK;
    }
#undef POINT
}

int64_t litryn_path_head_reach(unsigned kind, int64_t width)
{
    static const int64_t halves[] = {0, 6, 8, 4, 1}; /* Of a width, as litryn_path_head draws. */
    return kind < sizeof(halves) / sizeof(halves[0]) ? width / 2 * halves[kind] : 0;
}

litryn_result litryn_path_ellipse(litryn_layout_unit left, litryn_layout_unit top,
                                  litryn_layout_unit right, litryn_layout_unit bottom,
                                  litryn_vector *segments)
{
    litryn_path_segment s[6];
    if (!segments)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result made = litryn_path_ellipse_segments(left, top, right, bottom, s);
    return made != LITRYN_OK ? made : litryn_vector_append(segments, s, 6);
}

/* The largest value of a one-axis Bezier of `n` points (3 or 4), p[0] and p[n - 1] its ends: a
 * quadratic's exactly, rounded up to the unit; a cubic's up to at most three units above it and
 * never below. Branch and bound on de Casteljau halves, each
 * piece's points holding its curve: a piece whose largest point is no higher than the best end
 * reached so far is dropped, one within a sixteenth of a unit of it ends, the others split.
 * Relative to p[0] and scaled up by 2^shift (at least 8) so the halvings' rounding, at most three
 * scaled units per level over at most 56 levels, stays under a unit in all; a span too wide for
 * that, or a value beyond +-2^61, returns the largest point. */
#define CURVE_DEPTH 56
#define CURVE_RANGE (INT64_C(1) << 61)

static int64_t curve_high(const int64_t *p, size_t n)
{
    int64_t top = p[0];
    bool far = false;
    for (size_t i = 0; i < n; ++i)
    {
        top = p[i] > top ? p[i] : top;
        far = far || p[i] > CURVE_RANGE || p[i] < -CURVE_RANGE;
    }
    if (far)
    {
        return top; /* Beyond any page: its points. */
    }
    int64_t span = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const int64_t d = p[i] >= p[0] ? p[i] - p[0] : p[0] - p[i];
        span = d > span ? d : span;
    }
    const int64_t ends = p[0] > p[n - 1] ? p[0] : p[n - 1];
    if (top == ends)
    {
        return top; /* An end is highest: exact. */
    }
    if (n == 3)
    {
        /* A quadratic whose handle stands above both ends peaks at p1 - ac / (a + c), a and c
         * the handle's heights above them: exact, rounded up to the unit. */
        const litryn_u64 a = (litryn_u64)(p[1] - p[0]);
        const litryn_u64 c = (litryn_u64)(p[1] - p[2]);
        litryn_u64 q = 0;
        litryn_u64 rest = 0;
        if (litryn_integer_product_ratio(a, c, a + c, &q, &rest) == LITRYN_OK)
        {
            return p[1] - (int64_t)q;
        }
        return top;
    }
    unsigned shift = 16;
    while (shift > 8 && span > (INT64_C(1) << (60 - shift)))
    {
        --shift;
    }
    if (span > (INT64_C(1) << (60 - shift)))
    {
        return top;
    }
    const int64_t unit = INT64_C(1) << shift;

    struct piece
    {
        int64_t v[4];
        unsigned depth;
    } stack[2 * CURVE_DEPTH + 2];

    size_t used = 1;
    for (size_t i = 0; i < n; ++i)
    {
        stack[0].v[i] = (p[i] - p[0]) * unit;
    }
    stack[0].depth = 0;
    int64_t best = (p[n - 1] - p[0]) * unit > 0 ? (p[n - 1] - p[0]) * unit : 0;
    int64_t high = best;
    while (used)
    {
        const struct piece at = stack[--used];
        int64_t peak = at.v[0];
        for (size_t i = 1; i < n; ++i)
        {
            peak = at.v[i] > peak ? at.v[i] : peak;
        }
        if (peak <= best)
        {
            continue;
        }
        if (peak - best <= unit / 16 || at.depth == CURVE_DEPTH)
        {
            high = peak > high ? peak : high;
            continue;
        }
        /* Halve: the left piece's points down the triangle's left edge, the right's up its
         * right. */
        int64_t row[4][4];
        for (size_t i = 0; i < n; ++i)
        {
            row[0][i] = at.v[i];
        }
        for (size_t level = 1; level < n; ++level)
        {
            for (size_t i = 0; i + level < n; ++i)
            {
                row[level][i] = row[level - 1][i] / 2 + row[level - 1][i + 1] / 2;
            }
        }
        struct piece left = {.depth = at.depth + 1};
        struct piece right = {.depth = at.depth + 1};
        for (size_t i = 0; i < n; ++i)
        {
            left.v[i] = row[i][0];
            right.v[i] = row[n - 1 - i][i];
        }
        const int64_t middle = row[n - 1][0];
        best = middle > best ? middle : best;
        high = best > high ? best : high;
        stack[used++] = left;
        stack[used++] = right;
    }
    /* Back to units, rounded up, and one more for the halvings' rounding. */
    const int64_t whole = high / unit + (high % unit > 0) + 1;
    const int64_t result = p[0] + whole;
    return result < top ? result : top;
}

/* The smallest value, by the same reading with every value negated. */
static int64_t curve_low(const int64_t *p, size_t n)
{
    int64_t negated[4];
    int64_t bottom = p[0];
    bool far = false;
    for (size_t i = 0; i < n; ++i)
    {
        bottom = p[i] < bottom ? p[i] : bottom;
        far = far || p[i] > CURVE_RANGE || p[i] < -CURVE_RANGE;
        negated[i] = far ? 0 : -p[i];
    }
    if (far)
    {
        return bottom; /* Beyond any page: its points. */
    }
    return -curve_high(negated, n);
}

bool litryn_path_bounds(const litryn_path_segment *segments, size_t count,
                        litryn_layout_unit out[4])
{
    bool any = false;
    bool current = false;
    int64_t at[2] = {0, 0};
    int64_t start[2] = {0, 0};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_path_verb verb = segments[i].verb;
        const size_t points = verb == LITRYN_PATH_CLOSE   ? 0
                              : verb == LITRYN_PATH_CUBIC ? 3
                              : verb == LITRYN_PATH_QUAD  ? 2
                                                          : 1;
        if (verb == LITRYN_PATH_CLOSE)
        {
            at[0] = start[0];
            at[1] = start[1];
            continue;
        }
        int64_t box[4];
        if (points > 1 && current)
        {
            /* A curve from the current point: each axis's extremes, not its handles. */
            for (size_t axis = 0; axis < 2; ++axis)
            {
                const int64_t *v = axis ? segments[i].y : segments[i].x;
                const int64_t p[4] = {at[axis], v[0], v[1], points == 3 ? v[2] : 0};
                box[axis] = curve_low(p, points + 1);
                box[axis + 2] = curve_high(p, points + 1);
            }
        }
        else
        {
            /* Its points, every control point among them. */
            box[0] = box[2] = segments[i].x[0];
            box[1] = box[3] = segments[i].y[0];
            for (size_t k = 1; k < points; ++k)
            {
                const int64_t x = segments[i].x[k];
                const int64_t y = segments[i].y[k];
                box[0] = x < box[0] ? x : box[0];
                box[1] = y < box[1] ? y : box[1];
                box[2] = x > box[2] ? x : box[2];
                box[3] = y > box[3] ? y : box[3];
            }
        }
        if (!any)
        {
            memcpy(out, box, sizeof(box));
            any = true;
        }
        out[0] = box[0] < out[0] ? box[0] : out[0];
        out[1] = box[1] < out[1] ? box[1] : out[1];
        out[2] = box[2] > out[2] ? box[2] : out[2];
        out[3] = box[3] > out[3] ? box[3] : out[3];
        at[0] = segments[i].x[points - 1];
        at[1] = segments[i].y[points - 1];
        if (verb == LITRYN_PATH_MOVE)
        {
            start[0] = at[0];
            start[1] = at[1];
        }
        current = true;
    }
    return any;
}

/* Booleans ------------------------------------------------------------------------------------*/

typedef struct point
{
    int64_t x, y;
} point;

/* One directed edge of an operand: a to b. */
typedef struct edge
{
    point a, b;
    unsigned operand;
} edge;

/* A split point recorded against an edge. */
typedef struct split
{
    size_t edge;
    point at;
} split;

/* One distinct undirected piece of the arrangement, lo before hi by (y, x). delta is the net
 * directed multiplicity lo to hi, per operand. */
typedef struct piece
{
    point lo, hi;
    int32_t delta[LITRYN_PATH_MAX_OPERANDS];
} piece;

/* A boundary edge of the result, with its interior always on the same side. */
typedef struct arc
{
    point from, to;
    bool used;
} arc;

static litryn_result to_grid(litryn_layout_unit v, int64_t *out)
{
    /* Q31.32 to the grid, ties-even, on the magnitude. */
    const uint64_t magnitude = v < 0 ? UINT64_C(0) - (uint64_t)v : (uint64_t)v;
    const unsigned shift = 32 - LITRYN_PATH_GRID_SHIFT;
    const uint64_t half = UINT64_C(1) << (shift - 1);
    const uint64_t rest = magnitude & ((UINT64_C(1) << shift) - 1);
    uint64_t q = magnitude >> shift;
    if (rest > half || (rest == half && (q & 1)))
    {
        ++q;
    }
    if (q > (uint64_t)LITRYN_PATH_GRID_RANGE)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = v < 0 ? -(int64_t)q : (int64_t)q;
    return LITRYN_OK;
}

static int64_t abs64(int64_t v)
{
    return v < 0 ? -v : v;
}

static int64_t divide_rounded(int64_t numerator, int64_t denominator)
{
    /* Ties-even on the magnitude, denominator positive. */
    const int64_t magnitude = abs64(numerator);
    int64_t q = magnitude / denominator;
    const int64_t r = magnitude % denominator;
    if (r > denominator - r || (r == denominator - r && (q & 1)))
    {
        ++q;
    }
    return numerator < 0 ? -q : q;
}

/* Flattening uses uniform steps of the curve parameter. Bernstein weights sum to n^degree and
 * n is at most 256, so every sum fits in 64 bits at the grid range. */
#define MAX_CURVE_STEPS 256u

/* Where flattened edges go: an operand's edges for a boolean, or plain edges for a raster. */
typedef struct edge_sink
{
    litryn_vector *edges;
    size_t limit;
    unsigned operand;
    bool plain; /* litryn_path_edge rather than edge. */
    /* An open path's edges (litryn_path_flatten_open): no closing edge but a written \close's,
     * one subpath only; `closed` says whether its \close came. */
    bool open;
    bool closed;
} edge_sink;

static litryn_result add_edge(edge_sink *sink, point a, point b)
{
    if (a.x == b.x && a.y == b.y)
    {
        return LITRYN_OK;
    }
    if (sink->edges->length >= sink->limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (sink->plain)
    {
        const litryn_path_edge e = {{a.x, b.x}, {a.y, b.y}};
        return litryn_vector_append(sink->edges, &e, 1);
    }
    const edge e = {a, b, sink->operand};
    return litryn_vector_append(sink->edges, &e, 1);
}

static litryn_result flatten_operand(const litryn_path_operand *o, edge_sink *sink)
{
    point start = {0, 0};
    point current = {0, 0};
    /* An open path (litryn_path_flatten_open) starts at its origin, as a path written from a \to
     * does; a \move there starts it elsewhere, and a second subpath is refused. */
    bool open = sink->open;
    const size_t base = sink->edges->length;
    for (size_t i = 0; i < o->count; ++i)
    {
        const litryn_path_segment *s = &o->segments[i];
        point p[3] = {{0, 0}, {0, 0}, {0, 0}};
        const size_t points = s->verb == LITRYN_PATH_CLOSE   ? 0
                              : s->verb == LITRYN_PATH_CUBIC ? 3
                              : s->verb == LITRYN_PATH_QUAD  ? 2
                                                             : 1;
        for (size_t k = 0; k < points; ++k)
        {
            TRY(to_grid(s->x[k], &p[k].x));
            TRY(to_grid(s->y[k], &p[k].y));
        }
        switch (s->verb)
        {
            case LITRYN_PATH_MOVE:
                if (open && !sink->open)
                {
                    TRY(add_edge(sink, current, start));
                }
                start = current = p[0];
                open = true;
                if (sink->open && (sink->edges->length != base || sink->closed))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                break;
            case LITRYN_PATH_LINE:
                TRY(add_edge(sink, current, p[0]));
                current = p[0];
                break;
            case LITRYN_PATH_QUAD:
            {
                const int64_t d =
                    abs64(current.x - 2 * p[0].x + p[1].x) + abs64(current.y - 2 * p[0].y + p[1].y);
                uint64_t n = root((uint64_t)d / (UINT64_C(4) * LITRYN_PATH_FLATTEN_TOLERANCE)) + 1;
                n = n > MAX_CURVE_STEPS ? MAX_CURVE_STEPS : n;
                point previous = current;
                for (uint64_t t = 1; t <= n; ++t)
                {
                    const int64_t u = (int64_t)(n - t);
                    const int64_t v = (int64_t)t;
                    const int64_t w = (int64_t)(n * n);
                    const point q = {
                        divide_rounded(u * u * current.x + 2 * u * v * p[0].x + v * v * p[1].x, w),
                        divide_rounded(u * u * current.y + 2 * u * v * p[0].y + v * v * p[1].y, w)};
                    TRY(add_edge(sink, previous, q));
                    previous = q;
                }
                current = p[1];
                break;
            }
            case LITRYN_PATH_CUBIC:
            {
                const int64_t d0 =
                    abs64(current.x - 2 * p[0].x + p[1].x) + abs64(current.y - 2 * p[0].y + p[1].y);
                const int64_t d1 =
                    abs64(p[0].x - 2 * p[1].x + p[2].x) + abs64(p[0].y - 2 * p[1].y + p[2].y);
                const int64_t d = d0 > d1 ? d0 : d1;
                uint64_t n =
                    root((uint64_t)d * 3 / (UINT64_C(4) * LITRYN_PATH_FLATTEN_TOLERANCE)) + 1;
                n = n > MAX_CURVE_STEPS ? MAX_CURVE_STEPS : n;
                point previous = current;
                for (uint64_t t = 1; t <= n; ++t)
                {
                    const int64_t u = (int64_t)(n - t);
                    const int64_t v = (int64_t)t;
                    const int64_t w = (int64_t)(n * n * n);
                    const int64_t b0 = u * u * u;
                    const int64_t b1 = 3 * u * u * v;
                    const int64_t b2 = 3 * u * v * v;
                    const int64_t b3 = v * v * v;
                    const point q = {
                        divide_rounded(b0 * current.x + b1 * p[0].x + b2 * p[1].x + b3 * p[2].x, w),
                        divide_rounded(b0 * current.y + b1 * p[0].y + b2 * p[1].y + b3 * p[2].y,
                                       w)};
                    TRY(add_edge(sink, previous, q));
                    previous = q;
                }
                current = p[2];
                break;
            }
            case LITRYN_PATH_CLOSE:
                if (open)
                {
                    TRY(add_edge(sink, current, start));
                    current = start;
                    open = false;
                    sink->closed = sink->open;
                }
                break;
        }
        if (sink->open && sink->closed && i + 1 < o->count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Anything after its \close is another path. */
        }
    }
    if (open && !sink->open)
    {
        TRY(add_edge(sink, current, start));
    }
    return LITRYN_OK;
}

static int64_t cross(point o, point a, point b)
{
    /* Grid differences fit 2^29, so this fits in 2^59. */
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

static int sign(int64_t v)
{
    return (v > 0) - (v < 0);
}

static bool strictly_inside(point a, point b, point p)
{
    /* p is collinear with a-b: strictly between the two. */
    if (a.x != b.x)
    {
        return a.x < b.x ? (a.x < p.x && p.x < b.x) : (b.x < p.x && p.x < a.x);
    }
    return a.y < b.y ? (a.y < p.y && p.y < b.y) : (b.y < p.y && p.y < a.y);
}

static bool same(point a, point b)
{
    return a.x == b.x && a.y == b.y;
}

static litryn_result record_split(litryn_vector *splits, size_t index, point at)
{
    const split s = {index, at};
    return litryn_vector_append(splits, &s, 1);
}

/* The crossing of two segments in proper crossing, rounded ties-even to the grid. The parameter
 * is d3 / (d3 - d4) along a-b; each coordinate is one wide product over that denominator. */
static litryn_result crossing_axis(int64_t origin, int64_t extent, int64_t d3, int64_t d4,
                                   int64_t *out)
{
    const bool negative = (extent < 0) != ((d3 < 0) != (d3 - d4 < 0));
    litryn_u64 q;
    litryn_u64 r;
    const litryn_u64 denominator = (litryn_u64)abs64(d3 - d4);
    TRY(litryn_integer_product_ratio((litryn_u64)abs64(extent), (litryn_u64)abs64(d3), denominator,
                                     &q, &r));
    if (r > denominator - r || (r == denominator - r && (q & 1)))
    {
        ++q;
    }
    *out = negative ? origin - (int64_t)q : origin + (int64_t)q;
    return LITRYN_OK;
}

static litryn_result inspect_pair(const edge *p, size_t pi, const edge *q, size_t qi,
                                  litryn_vector *splits)
{
    const int64_t d1 = cross(p->a, p->b, q->a);
    const int64_t d2 = cross(p->a, p->b, q->b);
    const int64_t d3 = cross(q->a, q->b, p->a);
    const int64_t d4 = cross(q->a, q->b, p->b);
    if (!d1 && strictly_inside(p->a, p->b, q->a))
    {
        TRY(record_split(splits, pi, q->a));
    }
    if (!d2 && strictly_inside(p->a, p->b, q->b))
    {
        TRY(record_split(splits, pi, q->b));
    }
    if (!d3 && strictly_inside(q->a, q->b, p->a))
    {
        TRY(record_split(splits, qi, p->a));
    }
    if (!d4 && strictly_inside(q->a, q->b, p->b))
    {
        TRY(record_split(splits, qi, p->b));
    }
    if (sign(d1) * sign(d2) < 0 && sign(d3) * sign(d4) < 0)
    {
        point at;
        TRY(crossing_axis(p->a.x, p->b.x - p->a.x, d3, d4, &at.x));
        TRY(crossing_axis(p->a.y, p->b.y - p->a.y, d3, d4, &at.y));
        if (!same(at, p->a) && !same(at, p->b))
        {
            TRY(record_split(splits, pi, at));
        }
        if (!same(at, q->a) && !same(at, q->b))
        {
            TRY(record_split(splits, qi, at));
        }
    }
    return LITRYN_OK;
}

static int edge_by_left(const void *x, const void *y)
{
    const edge *a = x;
    const edge *b = y;
    const int64_t al = a->a.x < a->b.x ? a->a.x : a->b.x;
    const int64_t bl = b->a.x < b->b.x ? b->a.x : b->b.x;
    if (al != bl)
    {
        return al < bl ? -1 : 1;
    }
    /* A total order, so the result never depends on the host's qsort. */
    const int64_t fields[][2] = {{a->a.y, b->a.y},
                                 {a->a.x, b->a.x},
                                 {a->b.y, b->b.y},
                                 {a->b.x, b->b.x},
                                 {a->operand, b->operand}};
    for (size_t i = 0; i < 5; ++i)
    {
        if (fields[i][0] != fields[i][1])
        {
            return fields[i][0] < fields[i][1] ? -1 : 1;
        }
    }
    return 0;
}

static int split_by_position(const void *x, const void *y)
{
    const split *a = x;
    const split *b = y;
    if (a->edge != b->edge)
    {
        return a->edge < b->edge ? -1 : 1;
    }
    if (a->at.x != b->at.x)
    {
        return a->at.x < b->at.x ? -1 : 1;
    }
    if (a->at.y != b->at.y)
    {
        return a->at.y < b->at.y ? -1 : 1;
    }
    return 0;
}

/* One pass: find every crossing, then replace each edge by its pieces. *changed says it found any.
 */
static litryn_result split_pass(litryn_vector *edges, litryn_vector *splits, litryn_vector *next,
                                litryn_path_limits *limits, bool *changed)
{
    if (edges->length)
    {
        qsort(edges->data, edges->length, sizeof(edge), edge_by_left);
    }
    const edge *all = edges->data;
    litryn_vector_clear(splits);
    for (size_t i = 0; i < edges->length; ++i)
    {
        const int64_t right = all[i].a.x > all[i].b.x ? all[i].a.x : all[i].b.x;
        const int64_t top = all[i].a.y < all[i].b.y ? all[i].a.y : all[i].b.y;
        const int64_t bottom = all[i].a.y > all[i].b.y ? all[i].a.y : all[i].b.y;
        for (size_t j = i + 1; j < edges->length; ++j)
        {
            const int64_t other_left = all[j].a.x < all[j].b.x ? all[j].a.x : all[j].b.x;
            if (other_left > right)
            {
                break;
            }
            if (!limits->work)
            {
                return LITRYN_ERROR_LIMIT;
            }
            --limits->work;
            const int64_t other_top = all[j].a.y < all[j].b.y ? all[j].a.y : all[j].b.y;
            const int64_t other_bottom = all[j].a.y > all[j].b.y ? all[j].a.y : all[j].b.y;
            if (other_top > bottom || other_bottom < top)
            {
                continue;
            }
            TRY(inspect_pair(&all[i], i, &all[j], j, splits));
        }
    }
    *changed = splits->length != 0;
    if (!*changed)
    {
        return LITRYN_OK;
    }
    if (splits->length)
    {
        qsort(splits->data, splits->length, sizeof(split), split_by_position);
    }
    litryn_vector_clear(next);
    const split *list = splits->data;
    size_t at = 0;
    for (size_t i = 0; i < edges->length; ++i)
    {
        const edge e = all[i];
        const size_t first = at;
        while (at < splits->length && list[at].edge == i)
        {
            ++at;
        }
        /* Splits are sorted by (x, y), which is monotonic along the edge in one direction. */
        const bool forward = e.a.x != e.b.x ? e.a.x < e.b.x : e.a.y < e.b.y;
        edge_sink sink = {.edges = next, .limit = limits->segments * 8, .operand = e.operand};
        point previous = e.a;
        for (size_t k = first; k < at; ++k)
        {
            const point p = list[forward ? k : at - 1 - (k - first)].at;
            if (!same(p, previous))
            {
                TRY(add_edge(&sink, previous, p));
                previous = p;
            }
        }
        TRY(add_edge(&sink, previous, e.b));
    }
    /* Swap storage: the two vectors have identical element type and allocator. */
    const litryn_vector held = *edges;
    *edges = *next;
    *next = held;
    return LITRYN_OK;
}

static bool point_before(point a, point b)
{
    return a.y != b.y ? a.y < b.y : a.x < b.x;
}

static int edge_key_compare(const void *x, const void *y)
{
    const piece *a = x;
    const piece *b = y;
    if (!same(a->lo, b->lo))
    {
        return point_before(a->lo, b->lo) ? -1 : 1;
    }
    if (!same(a->hi, b->hi))
    {
        return point_before(a->hi, b->hi) ? -1 : 1;
    }
    return 0;
}

static litryn_result merge_pieces(const litryn_vector *edges, litryn_vector *pieces)
{
    litryn_vector_clear(pieces);
    TRY(litryn_vector_reserve(pieces, edges->length));
    const edge *all = edges->data;
    for (size_t i = 0; i < edges->length; ++i)
    {
        piece p = {0};
        const bool ascending = point_before(all[i].a, all[i].b);
        p.lo = ascending ? all[i].a : all[i].b;
        p.hi = ascending ? all[i].b : all[i].a;
        p.delta[all[i].operand] = ascending ? 1 : -1;
        TRY(litryn_vector_append(pieces, &p, 1));
    }
    if (pieces->length)
    {
        qsort(pieces->data, pieces->length, sizeof(piece), edge_key_compare);
    }
    piece *list = pieces->data;
    size_t out = 0;
    for (size_t i = 0; i < pieces->length; ++i)
    {
        if (out && !edge_key_compare(&list[out - 1], &list[i]))
        {
            for (size_t k = 0; k < LITRYN_PATH_MAX_OPERANDS; ++k)
            {
                list[out - 1].delta[k] += list[i].delta[k];
            }
        }
        else
        {
            list[out++] = list[i];
        }
    }
    pieces->length = out;
    return LITRYN_OK;
}

static bool combined_inside(litryn_path_combine_kind kind, size_t count, const int32_t *winding)
{
    bool any = false, all = true, others = false;
    for (size_t i = 0; i < count; ++i)
    {
        const bool inside = winding[i] != 0; /* Non-zero fill. */
        any = any || inside;
        all = all && inside;
        others = others || (i && inside);
    }
    switch (kind)
    {
        case LITRYN_PATH_UNION:
            return any;
        case LITRYN_PATH_INTERSECT:
            return all;
        case LITRYN_PATH_SUBTRACT:
            return winding[0] != 0 && !others;
    }
    return false;
}

/* Winding of each operand just to the -x side of a non-horizontal piece (or the -y side of a
 * horizontal one) at its midpoint, from an axis ray. Everything is doubled so the midpoint is
 * integral; differences then fit 2^30 and products fit 2^61. */
static litryn_result winding_before(const piece *all, size_t count, size_t self,
                                    litryn_path_limits *limits, int32_t *winding)
{
    const piece *s = &all[self];
    const bool horizontal = s->lo.y == s->hi.y;
    const point m = {s->lo.x + s->hi.x, s->lo.y + s->hi.y};
    memset(winding, 0, sizeof(int32_t) * LITRYN_PATH_MAX_OPERANDS);
    for (size_t i = 0; i < count; ++i)
    {
        if (i == self)
        {
            continue;
        }
        if (!limits->work)
        {
            return LITRYN_ERROR_LIMIT;
        }
        --limits->work;
        const piece *t = &all[i];
        const point lo = {t->lo.x * 2, t->lo.y * 2};
        const point hi = {t->hi.x * 2, t->hi.y * 2};
        int flip = 1;
        if (!horizontal)
        {
            if (lo.y == hi.y || m.y < lo.y || m.y >= hi.y)
            {
                continue;
            }
            /* lo below hi: the crossing is at smaller x when this is negative. */
            const int64_t side = (hi.x - lo.x) * (m.y - lo.y) - (hi.y - lo.y) * (m.x - lo.x);
            if (side >= 0)
            {
                continue;
            }
        }
        else
        {
            const bool increasing = lo.x < hi.x;
            const point u = increasing ? lo : hi;
            const point v = increasing ? hi : lo;
            if (u.x == v.x || m.x < u.x || m.x >= v.x)
            {
                continue;
            }
            const int64_t side = (v.y - u.y) * (m.x - u.x) - (m.y - u.y) * (v.x - u.x);
            if (side >= 0)
            {
                continue;
            }
            flip = increasing ? 1 : -1;
        }
        for (size_t k = 0; k < LITRYN_PATH_MAX_OPERANDS; ++k)
        {
            winding[k] += flip * t->delta[k];
        }
    }
    return LITRYN_OK;
}

static int arc_by_from(const void *x, const void *y)
{
    const arc *a = x;
    const arc *b = y;
    if (!same(a->from, b->from))
    {
        return point_before(a->from, b->from) ? -1 : 1;
    }
    if (!same(a->to, b->to))
    {
        return point_before(a->to, b->to) ? -1 : 1;
    }
    return 0;
}

static size_t first_arc_from(const arc *arcs, size_t count, point from)
{
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (point_before(arcs[middle].from, from))
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

static litryn_result append_ring_point(litryn_vector *out, point p, bool first, size_t base,
                                       size_t limit)
{
    if (out->length - base >= limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_path_segment s = {.verb = first ? LITRYN_PATH_MOVE : LITRYN_PATH_LINE,
                                   .x = {p.x * (INT64_C(1) << (32 - LITRYN_PATH_GRID_SHIFT))},
                                   .y = {p.y * (INT64_C(1) << (32 - LITRYN_PATH_GRID_SHIFT))}};
    return litryn_vector_append(out, &s, 1);
}

static litryn_result stitch(arc *arcs, size_t count, const litryn_path_limits *limits,
                            litryn_vector *out, litryn_vector *ring)
{
    if (count) /* qsort's pointer may not be null, even over nothing. */
    {
        qsort(arcs, count, sizeof(arc), arc_by_from);
    }
    const size_t base = out->length;
    for (size_t i = 0; i < count; ++i)
    {
        if (arcs[i].used)
        {
            continue;
        }
        litryn_vector_clear(ring);
        const point start = arcs[i].from;
        size_t at = i;
        for (;;)
        {
            arcs[at].used = true;
            TRY(litryn_vector_append(ring, &arcs[at].from, 1));
            const point to = arcs[at].to;
            if (same(to, start))
            {
                break;
            }
            size_t next = first_arc_from(arcs, count, to);
            while (next < count && same(arcs[next].from, to) && arcs[next].used)
            {
                ++next;
            }
            if (next == count || !same(arcs[next].from, to))
            {
                /* An unbalanced vertex: the snapped arrangement did not close. */
                return LITRYN_ERROR_LIMIT;
            }
            at = next;
        }
        /* Collinear runs are one edge; the first point stays, so output is stable. */
        const point *r = ring->data;
        const size_t n = ring->length;
        bool first = true;
        for (size_t k = 0; k < n; ++k)
        {
            const point previous = r[(k + n - 1) % n];
            const point next = r[(k + 1) % n];
            if (k && !cross(previous, r[k], next) &&
                ((r[k].x - previous.x) * (next.x - r[k].x) +
                 (r[k].y - previous.y) * (next.y - r[k].y)) > 0)
            {
                continue;
            }
            TRY(append_ring_point(out, r[k], first, base, limits->segments));
            first = false;
        }
        if (out->length - base >= limits->segments)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_path_segment close = {.verb = LITRYN_PATH_CLOSE};
        TRY(litryn_vector_append(out, &close, 1));
    }
    return LITRYN_OK;
}

static litryn_result combine(litryn_path_combine_kind kind, const litryn_path_operand *operands,
                             size_t count, litryn_path_limits *limits, litryn_vector *edges,
                             litryn_vector *next, litryn_vector *splits, litryn_vector *pieces,
                             litryn_vector *arcs, litryn_vector *ring, litryn_vector *out)
{
    for (size_t i = 0; i < count; ++i)
    {
        edge_sink sink = {.edges = edges, .limit = limits->segments, .operand = (unsigned)i};
        TRY(flatten_operand(&operands[i], &sink));
    }
    /* Rounded crossings can introduce further crossings, finitely many in practice. */
    bool changed = true;
    for (unsigned pass = 0; changed; ++pass)
    {
        if (pass == 8)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(split_pass(edges, splits, next, limits, &changed));
    }
    TRY(merge_pieces(edges, pieces));
    const piece *list = pieces->data;
    for (size_t i = 0; i < pieces->length; ++i)
    {
        int32_t before[LITRYN_PATH_MAX_OPERANDS];
        int32_t after[LITRYN_PATH_MAX_OPERANDS];
        TRY(winding_before(list, pieces->length, i, limits, before));
        for (size_t k = 0; k < LITRYN_PATH_MAX_OPERANDS; ++k)
        {
            after[k] = before[k] + list[i].delta[k];
        }
        const bool inside_before = combined_inside(kind, count, before);
        const bool inside_after = combined_inside(kind, count, after);
        if (inside_before == inside_after)
        {
            continue;
        }
        /* Keep the interior on one fixed side of travel: lo to hi puts the -x (or, horizontally,
         * the +y) side there. */
        const bool horizontal = list[i].lo.y == list[i].hi.y;
        const bool forward = horizontal ? inside_after : inside_before;
        arc a = {.from = forward ? list[i].lo : list[i].hi,
                 .to = forward ? list[i].hi : list[i].lo};
        TRY(litryn_vector_append(arcs, &a, 1));
    }
    return stitch(arcs->data, arcs->length, limits, out, ring);
}

litryn_result litryn_path_combine(litryn_path_combine_kind kind,
                                  const litryn_path_operand *operands, size_t count,
                                  litryn_path_limits *limits, litryn_vector *out)
{
    if (!operands || !count || count > LITRYN_PATH_MAX_OPERANDS || !limits || !out ||
        limits->segments > SIZE_MAX / 8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector edges = {0};
    litryn_vector next = {0};
    litryn_vector splits = {0};
    litryn_vector pieces = {0};
    litryn_vector arcs = {0};
    litryn_vector ring = {0};
    const litryn_allocator a = out->allocator;
    const size_t before = out->length;
    litryn_result r = litryn_vector_init(&edges, a, sizeof(edge), _Alignof(edge));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&next, a, sizeof(edge), _Alignof(edge));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&splits, a, sizeof(split), _Alignof(split));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&pieces, a, sizeof(piece), _Alignof(piece));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&arcs, a, sizeof(arc), _Alignof(arc));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&ring, a, sizeof(point), _Alignof(point));
    }
    if (r == LITRYN_OK)
    {
        r = combine(kind, operands, count, limits, &edges, &next, &splits, &pieces, &arcs, &ring,
                    out);
    }
    litryn_vector_destroy(&edges);
    litryn_vector_destroy(&next);
    litryn_vector_destroy(&splits);
    litryn_vector_destroy(&pieces);
    litryn_vector_destroy(&arcs);
    litryn_vector_destroy(&ring);
    if (r != LITRYN_OK)
    {
        out->length = before;
    }
    return r;
}

litryn_result litryn_path_flatten(const litryn_path_segment *segments, size_t count, size_t limit,
                                  litryn_vector *edges)
{
    if ((!segments && count) || !edges || edges->element_size != sizeof(litryn_path_edge))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t before = edges->length;
    const litryn_path_operand o = {segments, count};
    edge_sink sink = {.edges = edges, .limit = limit, .plain = true};
    const litryn_result r = flatten_operand(&o, &sink);
    if (r != LITRYN_OK)
    {
        edges->length = before;
    }
    return r;
}

litryn_result litryn_path_flatten_open(const litryn_path_segment *segments, size_t count,
                                       size_t limit, litryn_vector *edges, bool *closed)
{
    if ((!segments && count) || !edges || !closed ||
        edges->element_size != sizeof(litryn_path_edge))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t before = edges->length;
    const litryn_path_operand o = {segments, count};
    edge_sink sink = {.edges = edges, .limit = limit, .plain = true, .open = true};
    const litryn_result r = flatten_operand(&o, &sink);
    if (r != LITRYN_OK)
    {
        edges->length = before;
        return r;
    }
    *closed = sink.closed;
    return LITRYN_OK;
}

/* a * b as two words, high and low. */
static void wide_product(uint64_t a, uint64_t b, uint64_t *high, uint64_t *low)
{
    const uint64_t a0 = a & 0xffffffffu;
    const uint64_t a1 = a >> 32;
    const uint64_t b0 = b & 0xffffffffu;
    const uint64_t b1 = b >> 32;
    const uint64_t p00 = a0 * b0;
    const uint64_t p01 = a0 * b1;
    const uint64_t p10 = a1 * b0;
    const uint64_t p11 = a1 * b1;
    const uint64_t middle = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
    *low = (middle << 32) | (p00 & 0xffffffffu);
    *high = p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
}

litryn_result litryn_path_chord_length(int64_t dx, int64_t dy, int64_t *out)
{
    const int64_t limit = 2 * LITRYN_PATH_GRID_RANGE;
    if (!out || dx < -limit || dx > limit || dy < -limit || dy > limit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* n = dx^2 + dy^2 < 2^59; the root of n * 2^32, below 2^46, by bisection on whole words. */
    const uint64_t ax = (uint64_t)(dx < 0 ? -dx : dx);
    const uint64_t ay = (uint64_t)(dy < 0 ? -dy : dy);
    const uint64_t n = ax * ax + ay * ay;
    const uint64_t target_high = n >> 32;
    const uint64_t target_low = n << 32;
    uint64_t low = 0;
    uint64_t high = UINT64_C(1) << 46;
    while (high - low > 1)
    {
        const uint64_t middle = low + (high - low) / 2;
        uint64_t h = 0;
        uint64_t l = 0;
        wide_product(middle, middle, &h, &l);
        if (h < target_high || (h == target_high && l <= target_low))
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    *out = (int64_t)low;
    return LITRYN_OK;
}

litryn_result litryn_path_chords(const litryn_path_segment *segments, size_t count, size_t limit,
                                 int64_t x, int64_t y, litryn_vector *chords, int64_t *length,
                                 bool *closed)
{
    if (!chords || !length || !closed || chords->element_size != sizeof(litryn_path_chord))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector edges;
    TRY(litryn_vector_init(&edges, chords->allocator, sizeof(litryn_path_edge),
                           _Alignof(litryn_path_edge)));
    const size_t before = chords->length;
    bool shut = false;
    litryn_result r = litryn_path_flatten_open(segments, count, limit, &edges, &shut);
    int64_t total = 0;
    const litryn_path_edge *e = edges.data;
    for (size_t i = 0; r == LITRYN_OK && i < edges.length; ++i)
    {
        /* Grid points within the grid range and a translation within a page's: no overflow. */
        litryn_path_chord c = {.x0 = e[i].x[0] * ((int64_t)1 << LITRYN_PATH_GRID_SHIFT) + x,
                               .y0 = e[i].y[0] * ((int64_t)1 << LITRYN_PATH_GRID_SHIFT) + y,
                               .x1 = e[i].x[1] * ((int64_t)1 << LITRYN_PATH_GRID_SHIFT) + x,
                               .y1 = e[i].y[1] * ((int64_t)1 << LITRYN_PATH_GRID_SHIFT) + y,
                               .start = total};
        r = litryn_path_chord_length(e[i].x[1] - e[i].x[0], e[i].y[1] - e[i].y[0], &c.length);
        if (r == LITRYN_OK && c.length > INT64_MAX / 4 - total)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        if (r == LITRYN_OK)
        {
            total += c.length;
            r = litryn_vector_append(chords, &c, 1);
        }
    }
    litryn_vector_destroy(&edges);
    if (r != LITRYN_OK)
    {
        chords->length = before;
        return r;
    }
    *length = total;
    *closed = shut;
    return LITRYN_OK;
}

/* a * b / d for d positive, truncated toward zero. */
static litryn_result scaled(int64_t a, int64_t b, int64_t d, int64_t *out)
{
    litryn_u64 q = 0;
    litryn_u64 rest = 0;
    const litryn_u64 ma = a < 0 ? 0 - (litryn_u64)a : (litryn_u64)a;
    const litryn_u64 mb = b < 0 ? 0 - (litryn_u64)b : (litryn_u64)b;
    if (ma && mb)
    {
        TRY(litryn_integer_product_ratio(ma, mb, (litryn_u64)d, &q, &rest));
    }
    if (q > (litryn_u64)INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (a < 0) != (b < 0) ? -(int64_t)q : (int64_t)q;
    return LITRYN_OK;
}

litryn_result litryn_path_place(const litryn_path_chord *chords, size_t count, int64_t at,
                                bool reversed, int64_t place[2], int64_t turn[2])
{
    if (!chords || !count || !place || !turn || at < -(INT64_MAX / 4) || at > INT64_MAX / 4)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The chord holding `at`, the later one at a vertex: the last whose start is at most it. */
    size_t low = 0;
    size_t high = count;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (chords[middle].start <= at)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    const litryn_path_chord *c = &chords[low];
    const int64_t dx = c->x1 - c->x0;
    const int64_t dy = c->y1 - c->y0;
    const int64_t into = at - c->start;
    int64_t ox = 0;
    int64_t oy = 0;
    int64_t tx = 0;
    int64_t ty = 0;
    TRY(scaled(dx, into, c->length, &ox));
    TRY(scaled(dy, into, c->length, &oy));
    /* Its unit direction, |dx| and |dy| never above its length (the floor of their root). */
    TRY(scaled(dx, INT64_C(1) << 32, c->length, &tx));
    TRY(scaled(dy, INT64_C(1) << 32, c->length, &ty));
    place[0] = c->x0 + ox;
    place[1] = c->y0 + oy;
    turn[0] = reversed ? -tx : tx;
    turn[1] = reversed ? -ty : ty;
    return LITRYN_OK;
}

litryn_result litryn_path_length(int64_t dx, int64_t dy, int64_t *out)
{
    const int64_t limit = INT64_C(1) << 61;
    if (!out || dx < -limit || dx > limit || dy < -limit || dy > limit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* n = dx^2 + dy^2 below 2^123 in two words; its floor root, below 2^62, by bisection. */
    const uint64_t ax = (uint64_t)(dx < 0 ? -dx : dx);
    const uint64_t ay = (uint64_t)(dy < 0 ? -dy : dy);
    uint64_t xh;
    uint64_t xl;
    uint64_t yh;
    uint64_t yl;
    wide_product(ax, ax, &xh, &xl);
    wide_product(ay, ay, &yh, &yl);
    const uint64_t nl = xl + yl;
    const uint64_t nh = xh + yh + (nl < xl);
    uint64_t low = 0;
    uint64_t high = (UINT64_C(1) << 62) + 1;
    while (high - low > 1)
    {
        const uint64_t middle = low + (high - low) / 2;
        uint64_t h = 0;
        uint64_t l = 0;
        wide_product(middle, middle, &h, &l);
        if (h < nh || (h == nh && l <= nl))
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    *out = (int64_t)low;
    return LITRYN_OK;
}

litryn_result litryn_path_between(const int64_t from[2], const int64_t to[2], int64_t at,
                                  int64_t whole, int64_t out[2])
{
    if (!from || !to || !out || at < 0 || whole <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    int64_t place[2] = {0};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const int64_t limit = INT64_C(1) << 61;
        if (from[axis] < -limit || from[axis] > limit || to[axis] < -limit || to[axis] > limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(scaled(to[axis] - from[axis], at, whole, &place[axis]));
        if (place[axis] < -limit || place[axis] > limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    out[0] = from[0] + place[0];
    out[1] = from[1] + place[1];
    return LITRYN_OK;
}

litryn_result litryn_path_unit(int64_t dx, int64_t dy, int64_t out[2])
{
    int64_t length = 0;
    if (!out || (!dx && !dy))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_path_length(dx, dy, &length));
    /* Each part at most one in magnitude: the length is at least either. */
    TRY(scaled(dx, INT64_C(1) << 32, length, &out[0]));
    return scaled(dy, INT64_C(1) << 32, length, &out[1]);
}

/* No more than the distance from (x, y) to edge `e`, `length` at least its length, on the grid. */
static int64_t edge_distance(const litryn_path_edge *e, int64_t length, int64_t x, int64_t y)
{
    const int64_t ex = e->x[1] - e->x[0];
    const int64_t ey = e->y[1] - e->y[0];
    const int64_t px = x - e->x[0];
    const int64_t py = y - e->y[0];
    const int64_t along_edge = px * ex + py * ey;
    if (along_edge > 0 && along_edge < ex * ex + ey * ey)
    {
        return abs64(ex * py - ey * px) / length;
    }
    const int64_t dx = along_edge > 0 ? x - e->x[1] : px;
    const int64_t dy = along_edge > 0 ? y - e->y[1] : py;
    return (int64_t)root((litryn_u64)(dx * dx + dy * dy));
}

/* A way that keeps beside an edge no nearer than this many steps bring it has met it. */
#define MEETING_STEPS 1024u

litryn_result litryn_path_meets(const litryn_path_edge *edges, size_t count, const int64_t from[2],
                                const int64_t to[2], int64_t margin, int64_t *at, int64_t *whole)
{
    if ((!edges && count) || !from || !to || margin < 0 || !at || !whole)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    int64_t start[2] = {0};
    int64_t end[2] = {0};
    int64_t near = 0;
    for (size_t axis = 0; axis < 2; ++axis)
    {
        TRY(to_grid(from[axis], &start[axis]));
        TRY(to_grid(to[axis], &end[axis]));
    }
    TRY(to_grid(margin, &near));
    const int64_t dx = end[0] - start[0];
    const int64_t dy = end[1] - start[1];
    /* The grid's range is 2^28 each way, so every square and product below is within 2^60. */
    const int64_t length = (int64_t)root((litryn_u64)(dx * dx + dy * dy));
    int64_t best = length;
    for (size_t i = 0; i < count && length; ++i)
    {
        const int64_t ex = edges[i].x[1] - edges[i].x[0];
        const int64_t ey = edges[i].y[1] - edges[i].y[0];
        const int64_t size = (int64_t)root((litryn_u64)(ex * ex + ey * ey)) + 1;
        int64_t gone = 0;
        int64_t before = INT64_MAX;
        /* As far as the edge is away it can't be met: that far is gone at a time, until it is
         * near, or, as an edge is convex, farther than it was. */
        for (unsigned step = 0; gone < best; ++step)
        {
            const int64_t away =
                edge_distance(&edges[i], size, start[0] + divide_rounded(dx * gone, length),
                              start[1] + divide_rounded(dy * gone, length));
            if (away <= near + 1 || step == MEETING_STEPS)
            {
                best = gone;
                break;
            }
            if (step && away > before + 2 * (before / size) + 2)
            {
                break;
            }
            before = away;
            gone += away - near;
        }
    }
    *at = length ? best : 1;
    *whole = length ? length : 1;
    return LITRYN_OK;
}

/* An angle by its cosine and its sine, in 1 / ARC_ONE. */
#define ARC_ONE (INT64_C(1) << 30)

typedef struct arc_angle
{
    int64_t cosine, sine;
} arc_angle;

/* Half an angle from zero to 180 degrees: the larger of its two parts by the root, the other from
 * it, so that both keep their digits. */
static arc_angle arc_halved(arc_angle a)
{
    const bool wide = a.cosine < 0;
    const litryn_u64 part = (litryn_u64)(ARC_ONE + (wide ? -a.cosine : a.cosine));
    const int64_t larger = (int64_t)root(part * (litryn_u64)(ARC_ONE / 2));
    const int64_t smaller = divide_rounded(a.sine * (ARC_ONE / 2), larger);
    return wide ? (arc_angle){smaller, larger} : (arc_angle){larger, smaller};
}

static arc_angle arc_sum(arc_angle a, arc_angle b)
{
    return (arc_angle){divide_rounded(a.cosine * b.cosine - a.sine * b.sine, ARC_ONE),
                       divide_rounded(a.sine * b.cosine + a.cosine * b.sine, ARC_ONE)};
}

/* The cosine of 22.5 degrees. */
#define ARC_EIGHTH INT64_C(992008094)

litryn_result litryn_path_arc(const int64_t from[2], const int64_t to[2], const int64_t radius[2],
                              bool clockwise, bool longer, litryn_path_segment out[8],
                              size_t *count)
{
    const int64_t bound = INT64_C(1) << 45;
    if (!from || !to || !radius || !out || !count || radius[0] <= 0 || radius[1] <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    int64_t across[2]; /* Half the way from end to end, in radii. */
    for (size_t axis = 0; axis < 2; ++axis)
    {
        if (from[axis] < -bound || from[axis] > bound || to[axis] < -bound || to[axis] > bound ||
            radius[axis] > bound)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const int64_t way = to[axis] - from[axis];
        /* An end may stand a unit off where it was written. */
        if (abs64(way) > 2 * radius[axis] + 4)
        {
            return LITRYN_OK;
        }
        TRY(scaled(way, ARC_ONE / 2, radius[axis], &across[axis]));
    }
    const int64_t whole = ARC_ONE * ARC_ONE;
    const int64_t square = across[0] * across[0] + across[1] * across[1];
    /* Ends one diameter apart are so to within what rounding them takes. */
    if (square > whole + 4 * ARC_ONE)
    {
        return LITRYN_OK;
    }
    const int64_t sine = (int64_t)root((litryn_u64)square);
    if (!sine)
    {
        out[0] = (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {to[0]}, .y = {to[1]}};
        *count = 1;
        return LITRYN_OK;
    }
    /* Seen from the centre, the arc runs from half its angle before its middle to half after it:
     * `along` is the way from end to end, `middle` where the arc's middle stands. */
    const int64_t along[2] = {divide_rounded(across[0] * ARC_ONE, sine),
                              divide_rounded(across[1] * ARC_ONE, sine)};
    const int64_t middle[2] = {clockwise ? along[1] : -along[1], clockwise ? -along[0] : along[0]};
    const int64_t cosine = square < whole ? (int64_t)root((litryn_u64)(whole - square)) : 0;
    const arc_angle half = {longer ? -cosine : cosine, sine < ARC_ONE ? sine : ARC_ONE};
    const size_t pieces = half.cosine >= ARC_EIGHTH  ? 1
                          : half.cosine >= half.sine ? 2
                          : half.cosine >= 0         ? 4
                                                     : 8;
    /* The pieces' ends, counted from the middle one: `half` is the last. */
    arc_angle ends[5] = {{ARC_ONE, 0}};
    const size_t last = pieces > 1 ? pieces / 2 : 1;
    ends[last] = half;
    for (size_t step = last; step > 1; step /= 2)
    {
        ends[step / 2] = arc_halved(ends[step]);
    }
    if (last == 4)
    {
        ends[3] = arc_sum(ends[1], ends[2]);
    }
    /* A piece's handles are 4/3 of the tangent of a quarter of its angle. */
    const arc_angle quarter = pieces > 1 ? arc_halved(ends[1]) : half;
    const int64_t handle =
        divide_rounded(4 * quarter.sine * (ARC_ONE / 4), 3 * (ARC_ONE + quarter.cosine) / 4);
    int64_t start[2] = {0, 0};
    for (size_t i = 0; i <= pieces; ++i)
    {
        const bool before = 2 * i < pieces;
        const arc_angle a = pieces == 1 ? half : ends[before ? last - i : i - last];
        const int64_t turned = before ? -a.sine : a.sine;
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const int64_t at =
                divide_rounded(a.cosine * middle[axis] + turned * along[axis], ARC_ONE);
            const int64_t onward =
                divide_rounded(a.cosine * along[axis] - turned * middle[axis], ARC_ONE);
            const int64_t reach = divide_rounded(handle * onward, ARC_ONE);
            start[axis] = i ? start[axis] : at;
            int64_t place[3]; /* The piece's end, then the handles before and after it. */
            TRY(scaled(radius[axis], at - start[axis], ARC_ONE, &place[0]));
            TRY(scaled(radius[axis], at - reach - start[axis], ARC_ONE, &place[1]));
            TRY(scaled(radius[axis], at + reach - start[axis], ARC_ONE, &place[2]));
            if (i)
            {
                int64_t *const v = axis ? out[i - 1].y : out[i - 1].x;
                v[1] = from[axis] + place[1];
                v[2] = i == pieces ? to[axis] : from[axis] + place[0];
            }
            if (i < pieces)
            {
                int64_t *const v = axis ? out[i].y : out[i].x;
                out[i].verb = LITRYN_PATH_CUBIC;
                v[0] = from[axis] + place[2];
            }
        }
    }
    *count = pieces;
    return LITRYN_OK;
}
