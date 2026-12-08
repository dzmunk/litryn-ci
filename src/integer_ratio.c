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

/* Quotient/remainder decomposition and 64 modular doubling steps avoid a wide
 * product. Subtractions form modular sums without overflowing either operand. */
litryn_result litryn_integer_product_ratio(litryn_u64 a, litryn_u64 b, litryn_u64 d,
                                           litryn_u64 *quotient, litryn_u64 *remainder)
{
    if (!d || !quotient || !remainder || quotient == remainder)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Most layout products (design metrics, ppm and badness ratios) fit in one
     * limb. The checked product has the same Euclidean quotient/remainder as
     * the modular fallback, with no rounding or change to overflow behavior. */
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
    litryn_u64 whole = a / d;
    a %= d;
    if (whole != 0 && b > UINT64_MAX / whole)
    {
        return LITRYN_ERROR_LIMIT;
    }
    whole *= b;
    litryn_u64 q = 0;
    litryn_u64 r = 0;
    for (unsigned bit = 64; bit != 0; --bit)
    {
        unsigned carry = 0;
        if (r >= d - r)
        {
            r -= d - r;
            carry = 1;
        }
        else
        {
            r += r;
        }
        if (((b >> (bit - 1)) & 1U) != 0)
        {
            if (r >= d - a)
            {
                r -= d - a;
                ++carry;
            }
            else
            {
                r += a;
            }
        }
        if (q > (UINT64_MAX - carry) / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        q = q * 2 + carry;
    }
    if (q > UINT64_MAX - whole)
    {
        return LITRYN_ERROR_LIMIT;
    }
    q += whole;
    *quotient = q;
    *remainder = r;
    return LITRYN_OK;
}
