#ifndef LITRYN_AFFINE_H
#define LITRYN_AFFINE_H
#include "litryn/result.h"
#include "litryn/types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A 2D affine map in Q31.32 coefficients:
 *   x' = a x + c y + e
 *   y' = b x + d y + f
 * Integer arithmetic only, so every host derives the same bits. */
typedef struct litryn_affine
{
    int64_t a, b, c, d, e, f;
} litryn_affine;

#define LITRYN_AFFINE_ONE (INT64_C(1) << 32)

litryn_affine litryn_affine_identity(void);
bool litryn_affine_is_identity(const litryn_affine *);
/* a, b, c and d are the identity's: the map only translates. */
bool litryn_affine_is_translation(const litryn_affine *);

/* left * right: right applies first. Overflow is LITRYN_ERROR_LIMIT; *out is unchanged on failure.
 */
litryn_result litryn_affine_multiply(const litryn_affine *left, const litryn_affine *right,
                                     litryn_affine *out);
litryn_result litryn_affine_apply(const litryn_affine *, int64_t x, int64_t y, int64_t *out_x,
                                  int64_t *out_y);

/* Sine and cosine of an exact rational angle in degrees, in Q31.32, ties-even, from one fixed
 * integer series. Multiples of 90 are exact. No floating point. */
litryn_result litryn_affine_sincos(litryn_u64 numerator, litryn_u64 denominator, bool negative,
                                   int64_t *sine, int64_t *cosine);

/* The tangent of an exact rational angle in degrees, below 90 in magnitude: its sine over its
 * cosine (litryn_affine_sincos), Q31.32, ties-even. No floating point. */
litryn_result litryn_affine_tangent(litryn_u64 numerator, litryn_u64 denominator, bool negative,
                                    int64_t *out);

/* The group transform of PUBLISHING: T(translate) * T(origin) * R(rotate) * K(skew) * S(scale) *
 * T(-origin), K = [[1, skew[0]], [skew[1], 1]] (x' = x + skew[0] y, y' = skew[1] x + y).
 * Lengths are materialized Q31.32. Scales are nonzero Q31.32; a negative one reflects. */
typedef struct litryn_affine_parts
{
    int64_t translate[2], origin[2];
    int64_t sine, cosine, scale[2];
    /* A shear between the turn and the scale: x gains skew[0] y and y gains skew[1] x (Q31.32);
     * zero for none. */
    int64_t skew[2];
} litryn_affine_parts;

litryn_result litryn_affine_compose(const litryn_affine_parts *, litryn_affine *out);

/* The determinant of the linear part, Q31.32, and the inverse map. A singular map or one outside
 * Q31.32 is LITRYN_ERROR_LIMIT; *out is unchanged on failure. */
litryn_result litryn_affine_determinant(const litryn_affine *, int64_t *out);
litryn_result litryn_affine_invert(const litryn_affine *, litryn_affine *out);
#endif
