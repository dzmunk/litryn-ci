#include "affine.h"
#include "layout_unit.h"

litryn_affine litryn_affine_identity(void)
{
    return (litryn_affine){LITRYN_AFFINE_ONE, 0, 0, LITRYN_AFFINE_ONE, 0, 0};
}

bool litryn_affine_is_translation(const litryn_affine *m)
{
    return m->a == LITRYN_AFFINE_ONE && !m->b && !m->c && m->d == LITRYN_AFFINE_ONE;
}

bool litryn_affine_is_identity(const litryn_affine *m)
{
    return litryn_affine_is_translation(m) && !m->e && !m->f;
}

/* Magnitude product as high and low 64-bit words, by 32-bit limbs: C17 has no wider integer. */
static void wide_product(uint64_t x, uint64_t y, uint64_t *high, uint64_t *low)
{
    const uint64_t x0 = x & 0xffffffffu;
    const uint64_t x1 = x >> 32;
    const uint64_t y0 = y & 0xffffffffu;
    const uint64_t y1 = y >> 32;
    const uint64_t p00 = x0 * y0;
    const uint64_t p01 = x0 * y1;
    const uint64_t p10 = x1 * y0;
    const uint64_t p11 = x1 * y1;
    const uint64_t middle = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
    *low = (p00 & 0xffffffffu) | (middle << 32);
    *high = p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
}

static uint64_t magnitude(int64_t value)
{
    return value < 0 ? UINT64_C(0) - (uint64_t)value : (uint64_t)value;
}

/* x * y >> fraction bits with one ties-even rounding, on magnitudes then sign. */
static litryn_result fixed_product(int64_t x, int64_t y, unsigned fraction, int64_t *out)
{
    uint64_t high;
    uint64_t low;
    wide_product(magnitude(x), magnitude(y), &high, &low);
    const uint64_t half = UINT64_C(1) << (fraction - 1);
    const uint64_t rest = low & ((UINT64_C(1) << fraction) - 1);
    if (high >> fraction)
    {
        return LITRYN_ERROR_LIMIT;
    }
    uint64_t value = (high << (64 - fraction)) | (low >> fraction);
    if (rest > half || (rest == half && (value & 1)))
    {
        if (value == UINT64_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++value;
    }
    const bool negative = (x < 0) != (y < 0);
    if (value > (negative ? UINT64_C(1) << 63 : (UINT64_C(1) << 63) - 1))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = negative ? (int64_t)(UINT64_C(0) - value) : (int64_t)value;
    return LITRYN_OK;
}

static litryn_result checked_add(int64_t x, int64_t y, int64_t *out)
{
    if ((y > 0 && x > INT64_MAX - y) || (y < 0 && x < INT64_MIN - y))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = x + y;
    return LITRYN_OK;
}

#define TRY(x) \
    do \
    { \
        litryn_result status_ = (x); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

static litryn_result dot(int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t *out)
{
    int64_t p;
    int64_t q;
    TRY(fixed_product(x0, y0, 32, &p));
    TRY(fixed_product(x1, y1, 32, &q));
    return checked_add(p, q, out);
}

litryn_result litryn_affine_multiply(const litryn_affine *l, const litryn_affine *r,
                                     litryn_affine *out)
{
    if (!l || !r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_affine m;
    TRY(dot(l->a, r->a, l->c, r->b, &m.a));
    TRY(dot(l->b, r->a, l->d, r->b, &m.b));
    TRY(dot(l->a, r->c, l->c, r->d, &m.c));
    TRY(dot(l->b, r->c, l->d, r->d, &m.d));
    TRY(dot(l->a, r->e, l->c, r->f, &m.e));
    TRY(dot(l->b, r->e, l->d, r->f, &m.f));
    TRY(checked_add(m.e, l->e, &m.e));
    TRY(checked_add(m.f, l->f, &m.f));
    *out = m;
    return LITRYN_OK;
}

litryn_result litryn_affine_apply(const litryn_affine *m, litryn_layout_unit x,
                                  litryn_layout_unit y, litryn_layout_unit *out_x,
                                  litryn_layout_unit *out_y)
{
    if (!m || !out_x || !out_y)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    int64_t a;
    int64_t b;
    TRY(dot(m->a, x, m->c, y, &a));
    TRY(dot(m->b, x, m->d, y, &b));
    TRY(checked_add(a, m->e, &a));
    TRY(checked_add(b, m->f, &b));
    *out_x = a;
    *out_y = b;
    return LITRYN_OK;
}

/* The series run in Q2.61 on [0, 45] degrees, where the terms shrink quickly. */
#define SERIES_FRACTION 61u
#define SERIES_ONE (INT64_C(1) << SERIES_FRACTION)

/* pi / 180 in Q2.61, round(pi / 180 * 2^61). */
#define SERIES_DEGREE INT64_C(40244552544872905)

static litryn_result series(int64_t radians, bool cosine, int64_t *out)
{
    int64_t square;
    TRY(fixed_product(radians, radians, SERIES_FRACTION, &square));
    int64_t term = cosine ? SERIES_ONE : radians;
    int64_t sum = term;
    /* Alternating terms, x^n / n!, until they vanish at this precision. Bounded by the range. */
    for (int64_t n = cosine ? 1 : 2; n < 40 && term; n += 2)
    {
        TRY(fixed_product(term, square, SERIES_FRACTION, &term));
        term = -(term / (n * (n + 1)));
        TRY(checked_add(sum, term, &sum));
    }
    *out = sum;
    return LITRYN_OK;
}

static int64_t series_to_fixed(int64_t value)
{
    /* Q2.61 to Q31.32: ties-even on the magnitude. */
    const unsigned drop = SERIES_FRACTION - 32;
    const uint64_t m = magnitude(value);
    const uint64_t half = UINT64_C(1) << (drop - 1);
    const uint64_t rest = m & ((UINT64_C(1) << drop) - 1);
    uint64_t q = m >> drop;
    if (rest > half || (rest == half && (q & 1)))
    {
        ++q;
    }
    return value < 0 ? -(int64_t)q : (int64_t)q;
}

litryn_result litryn_affine_sincos(litryn_u64 numerator, litryn_u64 denominator, bool negative,
                                   int64_t *sine, int64_t *cosine)
{
    if (!denominator || !sine || !cosine)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Whole quadrants come off exactly; what remains is an exact fraction of 90 degrees. */
    const litryn_u64 quarter = denominator <= UINT64_MAX / 90 ? denominator * 90 : 0;
    if (!quarter)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned quadrant = (unsigned)((numerator / quarter) % 4);
    litryn_u64 rest = numerator % quarter;
    int64_t s = 0;
    int64_t c = LITRYN_AFFINE_ONE;
    if (rest)
    {
        /* rest/denominator degrees, reflected about 45 so the series always sees at most 45. */
        const bool reflected = rest > quarter - rest;
        const litryn_u64 reduced = reflected ? quarter - rest : rest;
        litryn_layout_unit whole;
        /* reduced / denominator degrees in Q2.61 radians: (reduced * degree) / denominator.
         * reduced <= 45 * denominator, so the quotient is at most 45 * degree. */
        TRY(litryn_layout_scale_ratio(SERIES_DEGREE, reduced, denominator, &whole));
        int64_t ss;
        int64_t cc;
        TRY(series(whole, false, &ss));
        TRY(series(whole, true, &cc));
        s = series_to_fixed(reflected ? cc : ss);
        c = series_to_fixed(reflected ? ss : cc);
    }
    for (; quadrant; --quadrant)
    {
        const int64_t turned = s;
        s = c;
        c = -turned;
    }
    *sine = negative ? -s : s;
    *cosine = c;
    return LITRYN_OK;
}

static litryn_result place_origin(const litryn_affine_parts *p, litryn_affine *shape,
                                  litryn_affine *out);

litryn_result litryn_affine_compose(const litryn_affine_parts *p, litryn_affine *out)
{
    if (!p || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!p->scale[0] || !p->scale[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_affine shape = {0, 0, 0, 0, 0, 0};
    if (!p->skew[0] && !p->skew[1])
    {
        TRY(fixed_product(p->cosine, p->scale[0], 32, &shape.a));
        TRY(fixed_product(p->sine, p->scale[0], 32, &shape.b));
        TRY(fixed_product(p->sine, p->scale[1], 32, &shape.c));
        shape.c = -shape.c;
        TRY(fixed_product(p->cosine, p->scale[1], 32, &shape.d));
        return place_origin(p, &shape, out);
    }
    /* R K, each column then times its scale: (cos - sin k1, sin + cos k1) and
     * (cos k0 - sin, sin k0 + cos). */
    int64_t turned[4], product;
    TRY(fixed_product(p->sine, p->skew[1], 32, &product));
    TRY(checked_add(p->cosine, -product, &turned[0]));
    TRY(fixed_product(p->cosine, p->skew[1], 32, &product));
    TRY(checked_add(p->sine, product, &turned[1]));
    TRY(fixed_product(p->cosine, p->skew[0], 32, &product));
    TRY(checked_add(product, -p->sine, &turned[2]));
    TRY(fixed_product(p->sine, p->skew[0], 32, &product));
    TRY(checked_add(product, p->cosine, &turned[3]));
    TRY(fixed_product(turned[0], p->scale[0], 32, &shape.a));
    TRY(fixed_product(turned[1], p->scale[0], 32, &shape.b));
    TRY(fixed_product(turned[2], p->scale[1], 32, &shape.c));
    TRY(fixed_product(turned[3], p->scale[1], 32, &shape.d));
    return place_origin(p, &shape, out);
}

/* The translation that keeps the origin fixed under the linear part, then the move. */
static litryn_result place_origin(const litryn_affine_parts *p, litryn_affine *shape,
                                  litryn_affine *out)
{
    /* e = translate + origin - (linear * origin), so the origin stays fixed under R and S. */
    int64_t moved_x;
    int64_t moved_y;
    TRY(dot(shape->a, p->origin[0], shape->c, p->origin[1], &moved_x));
    TRY(dot(shape->b, p->origin[0], shape->d, p->origin[1], &moved_y));
    if (moved_x == INT64_MIN || moved_y == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(checked_add(p->translate[0], p->origin[0], &shape->e));
    TRY(checked_add(shape->e, -moved_x, &shape->e));
    TRY(checked_add(p->translate[1], p->origin[1], &shape->f));
    TRY(checked_add(shape->f, -moved_y, &shape->f));
    *out = *shape;
    return LITRYN_OK;
}

litryn_result litryn_affine_determinant(const litryn_affine *m, int64_t *out)
{
    if (!m || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (m->c == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return dot(m->a, m->d, m->b, -m->c, out);
}

/* numerator / denominator in Q31.32, ties-even, by binary long division of the 96-bit dividend. */
static litryn_result fixed_quotient(int64_t numerator, int64_t denominator, int64_t *out)
{
    const uint64_t divisor = magnitude(denominator);
    const uint64_t dividend = magnitude(numerator);
    uint64_t quotient = 0;
    uint64_t remainder = 0;
    for (unsigned bit = 96; bit-- > 0;)
    {
        const uint64_t next = bit >= 32 ? (dividend >> (bit - 32)) & 1u : 0u;
        /* The remainder is below the divisor, which is at most 2^63, so this cannot overflow. */
        remainder = remainder << 1 | next;
        if (quotient >> 63)
        {
            return LITRYN_ERROR_LIMIT;
        }
        quotient <<= 1;
        if (remainder >= divisor)
        {
            remainder -= divisor;
            quotient |= 1u;
        }
    }
    if (remainder > divisor - remainder || (remainder == divisor - remainder && (quotient & 1u)))
    {
        ++quotient;
    }
    if (quotient > (uint64_t)INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const int64_t value = (int64_t)quotient;
    *out = (numerator < 0) != (denominator < 0) ? -value : value;
    return LITRYN_OK;
}

litryn_result litryn_affine_tangent(litryn_u64 numerator, litryn_u64 denominator, bool negative,
                                    int64_t *out)
{
    if (out == NULL || denominator == 0 || numerator / denominator >= 90)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    int64_t sine;
    int64_t cosine;
    litryn_result status = litryn_affine_sincos(numerator, denominator, negative, &sine, &cosine);
    if (status == LITRYN_OK && cosine <= 0)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    return status == LITRYN_OK ? fixed_quotient(sine, cosine, out) : status;
}

litryn_result litryn_affine_invert(const litryn_affine *m, litryn_affine *out)
{
    if (!m || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (m->a == INT64_MIN || m->b == INT64_MIN || m->c == INT64_MIN || m->d == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    int64_t det = 0;
    TRY(litryn_affine_determinant(m, &det));
    if (!det)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_affine inverse;
    TRY(fixed_quotient(m->d, det, &inverse.a));
    TRY(fixed_quotient(-m->b, det, &inverse.b));
    TRY(fixed_quotient(-m->c, det, &inverse.c));
    TRY(fixed_quotient(m->a, det, &inverse.d));
    int64_t x = 0;
    int64_t y = 0;
    TRY(dot(inverse.a, m->e, inverse.c, m->f, &x));
    TRY(dot(inverse.b, m->e, inverse.d, m->f, &y));
    if (x == INT64_MIN || y == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    inverse.e = -x;
    inverse.f = -y;
    *out = inverse;
    return LITRYN_OK;
}
