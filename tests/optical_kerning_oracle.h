#ifndef LITRYN_TEST_OPTICAL_KERNING_ORACLE_H
#define LITRYN_TEST_OPTICAL_KERNING_ORACLE_H
#include "optical_kerning.h"
#include <stdint.h>
#include <string.h>

/* An independent slow reference for `kerning: optical` (optical_kerning.h): curves flattened by de
 * Casteljau's construction rather than Bernstein sums, each crossing's floor and ceiling found by
 * stepping through whole units and comparing exact products, and the pair measured row by row from
 * its definition. Only the method's statement is shared with the production code. */
typedef enum
{
    ORACLE_MOVE,
    ORACLE_LINE,
    ORACLE_QUADRATIC,
    ORACLE_CUBIC,
    ORACLE_CLOSE
} oracle_kind;

typedef struct oracle_segment
{
    oracle_kind kind;
    long long p[6]; /* control points then end point, design units */
} oracle_segment;

typedef struct oracle_state
{
    litryn_optical_profile profile;
    unsigned upem;
} oracle_state;

/* Is the exact crossing x = X/4096 at least f (whole units)? X solves
 * (X - x0)(y1 - y0) = (h - y0)(x1 - x0) on the 1/4096 grid. */
static int oracle_at_least(long long f, long long x0, long long y0, long long x1, long long y1,
                           long long h)
{
    const long long dy = y1 - y0;
    const long long lhs = (f * 4096 - x0) * dy;
    const long long rhs = (h - y0) * (x1 - x0);
    return dy > 0 ? rhs >= lhs : rhs <= lhs;
}

static int oracle_at_most(long long f, long long x0, long long y0, long long x1, long long y1,
                          long long h)
{
    const long long dy = y1 - y0;
    const long long lhs = (f * 4096 - x0) * dy;
    const long long rhs = (h - y0) * (x1 - x0);
    return dy > 0 ? rhs <= lhs : rhs >= lhs;
}

static void oracle_record(oracle_state *s, int k, long long left, long long right)
{
    const uint32_t bit = UINT32_C(1) << k;
    if (!(s->profile.rows & bit) || left < s->profile.left[k])
        s->profile.left[k] = (litryn_i32)left;
    if (!(s->profile.rows & bit) || right > s->profile.right[k])
        s->profile.right[k] = (litryn_i32)right;
    s->profile.rows |= bit;
}

/* Grid points (1/4096 units). */
static void oracle_edge(oracle_state *s, long long x0, long long y0, long long x1, long long y1)
{
    for (int k = 0; k < LITRYN_OPTICAL_ROWS; ++k)
    {
        /* Row k: (2k + 1)/64 em, on the grid. */
        const long long h = (long long)(2 * k + 1) * s->upem * 4096 / 64;
        if (h < (y0 < y1 ? y0 : y1) || h > (y0 < y1 ? y1 : y0))
            continue;
        if (y0 == y1)
        {
            long long lo = x0 < x1 ? x0 : x1, hi = x0 < x1 ? x1 : x0;
            long long f = lo / 4096 - 2, c = hi / 4096 + 2;
            while ((f + 1) * 4096 <= lo)
                ++f;
            while ((c - 1) * 4096 >= hi)
                --c;
            oracle_record(s, k, f, c);
            continue;
        }
        long long lo = (x0 < x1 ? x0 : x1) / 4096 - 2, hi = (x0 < x1 ? x1 : x0) / 4096 + 2;
        long long f = lo;
        while (oracle_at_least(f + 1, x0, y0, x1, y1, h))
            ++f;
        long long c = hi;
        while (oracle_at_most(c - 1, x0, y0, x1, y1, h))
            --c;
        oracle_record(s, k, f, c);
    }
}

static long long oracle_lerp(long long a, long long b, long long i)
{
    return a * (16 - i) + b * i; /* scale grows by 16 */
}

static void oracle_profile(const oracle_segment *segments, size_t count, unsigned upem,
                           litryn_optical_profile *out)
{
    oracle_state s = {.upem = upem};
    long long x = 0, y = 0, sx = 0, sy = 0;
    int open = 0, beyond = upem < 16 || upem > 16384;
    for (size_t n = 0; n <= count; ++n)
    {
        const oracle_segment *g = n < count ? &segments[n] : NULL;
        const int closing = g == NULL || g->kind == ORACLE_MOVE || g->kind == ORACLE_CLOSE;
        if (closing)
        {
            if (open && !beyond && (x != sx || y != sy))
                oracle_edge(&s, x * 4096, y * 4096, sx * 4096, sy * 4096);
            x = sx;
            y = sy;
            open = 0;
            if (g && g->kind == ORACLE_MOVE)
            {
                x = sx = g->p[0];
                y = sy = g->p[1];
                open = 1;
            }
        }
        if (g == NULL || closing)
        {
            if (g)
                for (int i = 0; i < 2 && g->kind == ORACLE_MOVE; ++i)
                    beyond |= g->p[i] < -65536 || g->p[i] > 65536;
            continue;
        }
        const int points = g->kind == ORACLE_LINE ? 1 : g->kind == ORACLE_QUADRATIC ? 2 : 3;
        for (int i = 0; i < 2 * points; ++i)
            beyond |= g->p[i] < -65536 || g->p[i] > 65536;
        if (!beyond)
        {
            if (g->kind == ORACLE_LINE)
                oracle_edge(&s, x * 4096, y * 4096, g->p[0] * 4096, g->p[1] * 4096);
            else
            {
                long long px = x * 4096, py = y * 4096;
                for (long long i = 1; i <= 16; ++i)
                {
                    long long qx, qy;
                    if (g->kind == ORACLE_QUADRATIC)
                    {
                        /* Two levels (scale 256), then onto the grid. */
                        qx = oracle_lerp(oracle_lerp(x, g->p[0], i),
                                         oracle_lerp(g->p[0], g->p[2], i), i) *
                             16;
                        qy = oracle_lerp(oracle_lerp(y, g->p[1], i),
                                         oracle_lerp(g->p[1], g->p[3], i), i) *
                             16;
                    }
                    else
                    {
                        const long long ax = oracle_lerp(x, g->p[0], i),
                                        bx = oracle_lerp(g->p[0], g->p[2], i),
                                        cx = oracle_lerp(g->p[2], g->p[4], i);
                        const long long ay = oracle_lerp(y, g->p[1], i),
                                        by = oracle_lerp(g->p[1], g->p[3], i),
                                        cy = oracle_lerp(g->p[3], g->p[5], i);
                        qx = oracle_lerp(oracle_lerp(ax, bx, i), oracle_lerp(bx, cx, i), i);
                        qy = oracle_lerp(oracle_lerp(ay, by, i), oracle_lerp(by, cy, i), i);
                    }
                    oracle_edge(&s, px, py, qx, qy);
                    px = qx;
                    py = qy;
                }
            }
        }
        x = g->p[2 * points - 2];
        y = g->p[2 * points - 1];
        open = 1;
    }
    if (beyond)
        memset(&s.profile, 0, sizeof(s.profile));
    *out = s.profile;
}

static long long oracle_floor(long long n, long long d)
{
    long long q = 0;
    while (q * d > n)
        --q;
    while ((q + 1) * d <= n)
        ++q;
    return q;
}

/* The pair's move from its definition. */
static long long oracle_pair(const litryn_optical_profile *a, long long advance,
                             const litryn_optical_profile *b, unsigned upem)
{
    if (upem < 16 || upem > 16384 || advance < -65536 || advance > 65536)
        return 0;
    const long long em = upem, limit = em / 20, target = oracle_floor(em * 150, 1000);
    int ink_a = 0, ink_b = 0;
    long long right = INT64_MIN, left = INT64_MAX;
    for (int k = 0; k < 16; ++k)
    {
        if (a->rows >> k & 1)
        {
            ++ink_a;
            right = a->right[k] > right ? a->right[k] : right;
        }
        if (b->rows >> k & 1)
        {
            ++ink_b;
            left = b->left[k] < left ? b->left[k] : left;
        }
    }
    if (ink_a < 8 || ink_b < 8)
        return 0;
    long long total = 16 * (advance - right + left);
    for (int k = 0; k < 16; ++k)
    {
        long long da = a->rows >> k & 1 ? right - a->right[k] : limit;
        long long db = b->rows >> k & 1 ? b->left[k] - left : limit;
        total += (da < limit ? da : limit) + (db < limit ? db : limit);
    }
    long long move = target - oracle_floor(total, 16);
    long long low = -(em / 10);
    for (int k = 0; k < 32; ++k)
    {
        if ((a->rows & b->rows) >> k & 1)
        {
            const long long gap = advance - a->right[k] + b->left[k];
            const long long need = (k < 16 ? em / 50 : target * 3 / 4) - gap;
            if (need < 0 && need > low)
                low = need;
            if (need >= 0 && low < 0)
                low = 0;
        }
    }
    if (move < low)
        move = low;
    if (move > em / 20)
        move = em / 20;
    return move;
}

/* The production builder fed the same segments. */
static inline void oracle_build(const oracle_segment *segments, size_t count, unsigned upem,
                                litryn_optical_profile *out)
{
    litryn_optical_outline o;
    litryn_optical_outline_begin(&o, upem);
    for (size_t i = 0; i < count; ++i)
    {
        const long long *p = segments[i].p;
        switch (segments[i].kind)
        {
            case ORACLE_MOVE:
                litryn_optical_outline_move(&o, p[0], p[1]);
                break;
            case ORACLE_LINE:
                litryn_optical_outline_line(&o, p[0], p[1]);
                break;
            case ORACLE_QUADRATIC:
                litryn_optical_outline_quadratic(&o, p[0], p[1], p[2], p[3]);
                break;
            case ORACLE_CUBIC:
                litryn_optical_outline_cubic(&o, p[0], p[1], p[2], p[3], p[4], p[5]);
                break;
            case ORACLE_CLOSE:
                litryn_optical_outline_close(&o);
                break;
        }
    }
    litryn_optical_outline_end(&o, out);
}
#endif
