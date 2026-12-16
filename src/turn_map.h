#ifndef LITRYN_TURN_MAP_H
#define LITRYN_TURN_MAP_H
#include "litryn/result.h"
#include <stdint.h>

/* The one arithmetic a turned glyph and its caret stand by (litryn_glyph_turn): Q31.32 products
 * truncated toward zero, shared by glyph geometry, inspection capture and the editing index so a
 * caret edge and a glyph turned by the same turn agree to the unit. Header-only: the inspection
 * module links no geometry. */

/* t * u / 2^32, truncated toward zero; LIMIT past int64. */
static inline litryn_result litryn_turn_product(int64_t t, int64_t u, int64_t *out)
{
    const uint64_t a = t < 0 ? 0 - (uint64_t)t : (uint64_t)t;
    const uint64_t b = u < 0 ? 0 - (uint64_t)u : (uint64_t)u;
    const uint64_t a0 = a & 0xFFFFFFFFu;
    const uint64_t a1 = a >> 32;
    const uint64_t b0 = b & 0xFFFFFFFFu;
    const uint64_t b1 = b >> 32;
    const uint64_t p00 = a0 * b0;
    const uint64_t p01 = a0 * b1;
    const uint64_t p10 = a1 * b0;
    const uint64_t p11 = a1 * b1;
    const uint64_t middle = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
    const uint64_t low = (p00 & 0xFFFFFFFFu) | (middle << 32);
    const uint64_t high = p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
    if (high >> 31)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const uint64_t q = (high << 32) | (low >> 32);
    *out = (t < 0) != (u < 0) ? -(int64_t)q : (int64_t)q;
    return LITRYN_OK;
}

/* (u, v) through the axes (a, b, c, d) a turned glyph stands in: (a u + c v, b u + d v), the
 * image of its inline axis being (a, b) and of its block axis (c, d), each product truncated. */
static inline litryn_result litryn_turn_apply(const int64_t axes[4], int64_t u, int64_t v,
                                              int64_t out[2])
{
    int64_t a;
    int64_t b;
    int64_t c;
    int64_t d;
    litryn_result r = litryn_turn_product(axes[0], u, &a);
    r = r == LITRYN_OK ? litryn_turn_product(axes[2], v, &b) : r;
    r = r == LITRYN_OK ? litryn_turn_product(axes[1], u, &c) : r;
    r = r == LITRYN_OK ? litryn_turn_product(axes[3], v, &d) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b) ||
        (d > 0 && c > INT64_MAX - d) || (d < 0 && c < INT64_MIN - d))
    {
        return LITRYN_ERROR_LIMIT;
    }
    out[0] = a + b;
    out[1] = c + d;
    return LITRYN_OK;
}

/* Where the unturned point (x, y) of a turned cluster stands: place + axes(x - anchor x,
 * y - anchor y) (litryn_glyph_turn). */
static inline litryn_result litryn_turn_point(const int64_t axes[4], const int64_t place[2],
                                              const int64_t anchor[2], int64_t x, int64_t y,
                                              int64_t out[2])
{
    if ((anchor[0] > 0 && x < INT64_MIN + anchor[0]) ||
        (anchor[0] < 0 && x > INT64_MAX + anchor[0]) ||
        (anchor[1] > 0 && y < INT64_MIN + anchor[1]) ||
        (anchor[1] < 0 && y > INT64_MAX + anchor[1]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    int64_t offset[2];
    const litryn_result r = litryn_turn_apply(axes, x - anchor[0], y - anchor[1], offset);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if ((offset[0] > 0 && place[0] > INT64_MAX - offset[0]) ||
        (offset[0] < 0 && place[0] < INT64_MIN - offset[0]) ||
        (offset[1] > 0 && place[1] > INT64_MAX - offset[1]) ||
        (offset[1] < 0 && place[1] < INT64_MIN - offset[1]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    out[0] = place[0] + offset[0];
    out[1] = place[1] + offset[1];
    return LITRYN_OK;
}

/* The bounds of a turned cluster's cell [left, right] x [top, bottom] unturned: its four corners
 * turned (litryn_turn_point), bounded outward by a unit. Inspection's region for a turned cell and
 * the packet's check of it. out: left, top, right, bottom. */
static inline litryn_result litryn_turn_bounds(const int64_t axes[4], const int64_t place[2],
                                               const int64_t anchor[2], int64_t left, int64_t top,
                                               int64_t right, int64_t bottom, int64_t out[4])
{
    const int64_t xs[2] = {left, right};
    const int64_t ys[2] = {top, bottom};
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    for (unsigned k = 0; k < 4; ++k)
    {
        int64_t at[2];
        const litryn_result r = litryn_turn_point(axes, place, anchor, xs[k & 1u], ys[k >> 1], at);
        if (r != LITRYN_OK)
        {
            return r;
        }
        box[0] = at[0] < box[0] ? at[0] : box[0];
        box[1] = at[1] < box[1] ? at[1] : box[1];
        box[2] = at[0] > box[2] ? at[0] : box[2];
        box[3] = at[1] > box[3] ? at[1] : box[3];
    }
    if (box[0] == INT64_MIN || box[1] == INT64_MIN || box[2] == INT64_MAX || box[3] == INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    out[0] = box[0] - 1;
    out[1] = box[1] - 1;
    out[2] = box[2] + 1;
    out[3] = box[3] + 1;
    return LITRYN_OK;
}

/* The mean of two points, toward negative infinity, without overflow or a shift of a negative
 * value: where two pieces of something bent onto a path meet, each having turned their shared
 * edge its own way (a bent rule's pieces, a bent paragraph box at a chord's vertex). */
static inline void litryn_turn_mean(const int64_t a[2], const int64_t b[2], int64_t out[2])
{
    for (unsigned i = 0; i < 2; ++i)
    {
        const int64_t odd = a[i] % 2 + b[i] % 2;
        out[i] = a[i] / 2 + b[i] / 2 + (odd >= 0 ? odd / 2 : (odd - 1) / 2);
    }
}
#endif
