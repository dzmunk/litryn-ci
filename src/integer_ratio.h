#ifndef LITRYN_INTEGER_RATIO_H
#define LITRYN_INTEGER_RATIO_H
#include "litryn/result.h"
#include "litryn/types.h"
/* The exponent of a power of two 2^e is exponents[(2^e * FACTOR) >> 58], by de Bruijn
 * multiplication: no division and no loop. */
#define LITRYN_POWER_EXPONENT_FACTOR UINT64_C(0x022fdd63cc95386d)
extern const unsigned char litryn_power_exponents[64];

/* litryn_integer_product_ratio for a product larger than UINT64_MAX, after checking the
 * divisor and both outputs. */
litryn_result litryn_integer_wide_ratio(litryn_u64 a, litryn_u64 b, litryn_u64 d,
                                        litryn_u64 *quotient, litryn_u64 *remainder);

/* floor(a*b/d) and exact remainder using portable 64-bit arithmetic. Given d>0 and distinct
 * outputs, overflow leaves both outputs unchanged, as do invalid arguments. Check whether
 * the product fits one limb once. For a divisor that is a power of two (as most fonts'
 * units per em are), division then takes a shift and a mask. */
static inline litryn_result litryn_integer_product_ratio(litryn_u64 a, litryn_u64 b, litryn_u64 d,
                                                         litryn_u64 *quotient,
                                                         litryn_u64 *remainder)
{
    if (!d || !quotient || !remainder || quotient == remainder)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (a && b > UINT64_MAX / a)
    {
        return litryn_integer_wide_ratio(a, b, d, quotient, remainder);
    }
    const litryn_u64 product = a * b;
    if ((d & (d - 1)) == 0)
    {
        *quotient = product >> litryn_power_exponents[(d * LITRYN_POWER_EXPONENT_FACTOR) >> 58];
        *remainder = product & (d - 1);
        return LITRYN_OK;
    }
    *quotient = product / d;
    *remainder = product % d;
    return LITRYN_OK;
}
#endif
