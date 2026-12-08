#ifndef LITRYN_INTEGER_RATIO_H
#define LITRYN_INTEGER_RATIO_H
#include "litryn/result.h"
#include "litryn/types.h"
/* floor(a*b/d) and exact remainder; no wide-integer extension. d>0, distinct
 * outputs; overflow or invalid arguments leave both outputs unchanged. */
litryn_result litryn_integer_product_ratio(litryn_u64 a, litryn_u64 b, litryn_u64 d,
                                           litryn_u64 *quotient, litryn_u64 *remainder);
#endif
