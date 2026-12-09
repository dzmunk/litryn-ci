#include "integer_ratio.h"

/* The exponent of a power of two, by de Bruijn multiplication: no division and no loop. */
static unsigned power_exponent(litryn_u64 power)
{
    static const unsigned char exponents[64] = {
        0,  1,  2,  53, 3,  7,  54, 27, 4,  38, 41, 8,  34, 55, 48, 28, 62, 5,  39, 46, 44, 42,
        22, 9,  24, 35, 59, 56, 49, 18, 29, 11, 63, 52, 6,  26, 37, 40, 33, 47, 61, 45, 43, 21,
        23, 58, 17, 10, 51, 25, 36, 32, 60, 20, 57, 16, 50, 31, 19, 15, 30, 14, 13, 12};
    return exponents[(power * UINT64_C(0x022fdd63cc95386d)) >> 58];
}

/* a * b as a high and a low limb, from 32-bit halves. */
static void product_limbs(litryn_u64 a, litryn_u64 b, litryn_u64 *high, litryn_u64 *low)
{
    const litryn_u64 mask = UINT64_C(0xffffffff);
    const litryn_u64 a0 = a & mask, a1 = a >> 32, b0 = b & mask, b1 = b >> 32;
    const litryn_u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const litryn_u64 middle = (p00 >> 32) + (p01 & mask) + (p10 & mask);
    *low = (middle << 32) | (p00 & mask);
    *high = p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
}

/* Leading zero bits of a nonzero value, by halving. */
static unsigned leading_zeros(litryn_u64 v)
{
    unsigned n = 0;
    for (unsigned width = 32; width; width /= 2)
    {
        if (!(v >> (64 - width)))
        {
            n += width;
            v <<= width;
        }
    }
    return n;
}

/* (high, low) / v and its remainder, for high < v: long division in 32-bit digits of the
 * normalized divisor, each digit estimated from the top two and corrected at most twice (Knuth,
 * TAOCP vol. 2, 4.3.1, algorithm D). */
static litryn_u64 divide_limbs(litryn_u64 high, litryn_u64 low, litryn_u64 v, litryn_u64 *remainder)
{
    const litryn_u64 base = UINT64_C(1) << 32;
    const unsigned s = leading_zeros(v);
    v <<= s;
    const litryn_u64 vn1 = v >> 32, vn0 = v & (base - 1);
    const litryn_u64 un32 = s ? (high << s) | (low >> (64 - s)) : high;
    const litryn_u64 un10 = low << s;
    const litryn_u64 un1 = un10 >> 32, un0 = un10 & (base - 1);
    litryn_u64 q1 = un32 / vn1;
    litryn_u64 rhat = un32 - q1 * vn1;
    while (q1 >= base || q1 * vn0 > base * rhat + un1)
    {
        --q1;
        rhat += vn1;
        if (rhat >= base)
        {
            break;
        }
    }
    const litryn_u64 un21 = un32 * base + un1 - q1 * v;
    litryn_u64 q0 = un21 / vn1;
    rhat = un21 - q0 * vn1;
    while (q0 >= base || q0 * vn0 > base * rhat + un0)
    {
        --q0;
        rhat += vn1;
        if (rhat >= base)
        {
            break;
        }
    }
    *remainder = (un21 * base + un0 - q0 * v) >> s;
    return q1 * base + q0;
}

/* One limb where the product fits; otherwise the product in two limbs, divided digit by digit,
 * all in portable 64-bit arithmetic. */
litryn_result litryn_integer_product_ratio(litryn_u64 a, litryn_u64 b, litryn_u64 d,
                                           litryn_u64 *quotient, litryn_u64 *remainder)
{
    if (!d || !quotient || !remainder || quotient == remainder)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Most layout products (design metrics, ppm and badness ratios) fit in one
     * limb. The checked product has the same Euclidean quotient/remainder as
     * the two-limb division, with no rounding or change to overflow behavior. */
    /* Two factors below 2^32 cannot overflow: no division decides it. */
    if (((a >> 32) == 0 && (b >> 32) == 0) || !a || b <= UINT64_MAX / a)
    {
        const litryn_u64 product = a * b;
        /* A power-of-two divisor, such as most fonts' units per em, is a shift and a mask. */
        if ((d & (d - 1)) == 0)
        {
            *quotient = product >> power_exponent(d);
            *remainder = product & (d - 1);
            return LITRYN_OK;
        }
        *quotient = product / d;
        *remainder = product % d;
        return LITRYN_OK;
    }
    /* The product in two limbs: the quotient fits when the high limb is below d. */
    litryn_u64 high;
    litryn_u64 low;
    product_limbs(a, b, &high, &low);
    if (high >= d)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* The product overflowed one limb, so high is nonzero. */
    *quotient = divide_limbs(high, low, d, remainder);
    return LITRYN_OK;
}
