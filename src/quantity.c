#include "quantity.h"
#include "litryn/vector.h"
#include "source_cursor.h"

#include <stdint.h>
#include <string.h>

static litryn_u64 gcd(litryn_u64 a, litryn_u64 b)
{
    while (b != 0)
    {
        const litryn_u64 remainder = a % b;
        a = b;
        b = remainder;
    }
    return a;
}

static bool multiply(litryn_u64 a, litryn_u64 b, litryn_u64 *out)
{
    if (b != 0 && a > UINT64_MAX / b)
    {
        return false;
    }
    *out = a * b;
    return true;
}

/* Portable two-limb intermediates. These are not additional semantic values.
 * Cross-products and sums are reduced before testing the 64-bit value bound. */
typedef struct wide
{
    litryn_u64 high;
    litryn_u64 low;
} wide;

static wide product(litryn_u64 a, litryn_u64 b)
{
    const litryn_u64 mask = UINT32_MAX;
    const litryn_u64 al = a & mask;
    const litryn_u64 ah = a >> 32;
    const litryn_u64 bl = b & mask;
    const litryn_u64 bh = b >> 32;
    const litryn_u64 base = al * bl;
    const litryn_u64 middle = ah * bl + (base >> 32);
    const litryn_u64 next = al * bh + (middle & mask);
    return (wide){.high = ah * bh + (middle >> 32) + (next >> 32),
                  .low = (next << 32) | (base & mask)};
}

static int wide_compare(wide a, wide b)
{
    if (a.high != b.high)
    {
        return a.high < b.high ? -1 : 1;
    }
    return a.low == b.low ? 0 : a.low < b.low ? -1 : 1;
}

/* Bit division avoids a wider C integer. Unsigned limb subtraction deliberately
 * handles the carried remainder modulo 2^64, yielding a remainder < divisor. */
static wide wide_divide(wide value, litryn_u64 divisor, litryn_u64 *remainder)
{
    if (value.high == 0)
    {
        /* One limb, as nearly every length is: the machine's own division. */
        *remainder = value.low % divisor;
        return (wide){.high = 0, .low = value.low / divisor};
    }
    wide quotient = {0};
    litryn_u64 rest = 0;
    for (unsigned i = 128; i-- > 0;)
    {
        const litryn_u64 bit = i >= 64 ? (value.high >> (i - 64)) & 1 : (value.low >> i) & 1;
        const bool carry = (rest >> 63) != 0;
        rest = (rest << 1) | bit;
        if (carry || rest >= divisor)
        {
            rest -= divisor;
            if (i >= 64)
            {
                quotient.high |= UINT64_C(1) << (i - 64);
            }
            else
            {
                quotient.low |= UINT64_C(1) << i;
            }
        }
    }
    *remainder = rest;
    return quotient;
}

static bool rational_valid(litryn_quantity_rational value)
{
    /* A whole number or zero needs no division to know it is in lowest terms. */
    if (value.denominator == 1)
    {
        return value.numerator != 0 || !value.negative;
    }
    return value.denominator != 0 && value.numerator != 0 &&
           gcd(value.numerator, value.denominator) == 1;
}

static bool rational_equal(litryn_quantity_rational a, litryn_quantity_rational b)
{
    return a.numerator == b.numerator && a.denominator == b.denominator && a.negative == b.negative;
}

static int rational_compare(litryn_quantity_rational a, litryn_quantity_rational b)
{
    if (a.negative != b.negative)
    {
        return a.negative ? -1 : 1;
    }
    const int order =
        wide_compare(product(a.numerator, b.denominator), product(b.numerator, a.denominator));
    return a.negative ? -order : order;
}

static litryn_quantity_rational zero(void)
{
    return (litryn_quantity_rational){.denominator = 1};
}

static litryn_quantity_rational negate(litryn_quantity_rational value)
{
    if (value.numerator != 0)
    {
        value.negative = !value.negative;
    }
    return value;
}

static bool length_valid(litryn_quantity_length value)
{
    return rational_valid(value.absolute) && rational_valid(value.em);
}

static bool valid(litryn_quantity value)
{
    switch (value.kind)
    {
        case LITRYN_QUANTITY_SCALAR:
            return rational_valid(value.as.scalar);
        case LITRYN_QUANTITY_LENGTH:
            return length_valid(value.as.length);
        case LITRYN_QUANTITY_RATIO:
            return rational_valid(value.as.ratio);
        case LITRYN_QUANTITY_ANGLE:
            return rational_valid(value.as.angle);
    }
    return false;
}

bool litryn_quantity_length_valid(litryn_quantity_length value)
{
    return length_valid(value);
}

litryn_result litryn_quantity_equal(litryn_quantity left, litryn_quantity right, bool *out_equal)
{
    if (out_equal == NULL || !valid(left) || !valid(right))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool equal = false;
    if (left.kind == right.kind)
    {
        if (left.kind == LITRYN_QUANTITY_SCALAR)
        {
            equal = rational_equal(left.as.scalar, right.as.scalar);
        }
        else if (left.kind == LITRYN_QUANTITY_RATIO)
        {
            equal = rational_equal(left.as.ratio, right.as.ratio);
        }
        else if (left.kind == LITRYN_QUANTITY_ANGLE)
        {
            equal = rational_equal(left.as.angle, right.as.angle);
        }
        else
        {
            equal = rational_equal(left.as.length.absolute, right.as.length.absolute) &&
                    rational_equal(left.as.length.em, right.as.length.em);
        }
    }
    *out_equal = equal;
    return LITRYN_OK;
}

litryn_result litryn_quantity_compare(litryn_quantity left, litryn_quantity right,
                                      litryn_quantity_order *out)
{
    if (out == NULL || !valid(left) || !valid(right))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity_order result = {.outcome = LITRYN_QUANTITY_EVALUATED};
    if (left.kind != right.kind)
    {
        result.outcome = LITRYN_QUANTITY_TYPE_ERROR;
    }
    else if (left.kind == LITRYN_QUANTITY_SCALAR)
    {
        result.order = rational_compare(left.as.scalar, right.as.scalar);
    }
    else if (left.kind == LITRYN_QUANTITY_RATIO)
    {
        result.order = rational_compare(left.as.ratio, right.as.ratio);
    }
    else if (left.kind == LITRYN_QUANTITY_ANGLE)
    {
        result.order = rational_compare(left.as.angle, right.as.angle);
    }
    else if (!rational_equal(left.as.length.em, right.as.length.em))
    {
        result.outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
    }
    else
    {
        result.order = rational_compare(left.as.length.absolute, right.as.length.absolute);
    }
    *out = result;
    return LITRYN_OK;
}

/* value / divisor to the nearest 2^-32, halves up: OVERFLOW from 2^32 on. */
static litryn_quantity_outcome nearest(wide value, litryn_u64 divisor, bool negative,
                                       litryn_quantity_rational *out)
{
    if (value.high >> 32 || divisor == 0)
    {
        return LITRYN_QUANTITY_OVERFLOW;
    }
    litryn_u64 rest;
    wide parts = {.high = value.high << 32 | value.low >> 32, .low = value.low << 32};
    parts = wide_divide(parts, divisor, &rest);
    parts.low += rest >= divisor - rest ? 1u : 0u;
    if (parts.high || parts.low == 0)
    {
        *out = zero();
        return parts.high ? LITRYN_QUANTITY_OVERFLOW : LITRYN_QUANTITY_EVALUATED;
    }
    const litryn_u64 common = gcd(parts.low, LITRYN_QUANTITY_FINEST);
    *out = (litryn_quantity_rational){.numerator = parts.low / common,
                                      .denominator = LITRYN_QUANTITY_FINEST / common,
                                      .negative = negative};
    return LITRYN_QUANTITY_EVALUATED;
}

/* As it is, or the nearest 1/LITRYN_QUANTITY_FINEST where its denominator is past that. */
static litryn_quantity_rational shortened(litryn_quantity_rational value)
{
    litryn_quantity_rational near = value;
    return value.denominator > LITRYN_QUANTITY_FINEST &&
                   nearest((wide){.low = value.numerator}, value.denominator, value.negative,
                           &near) == LITRYN_QUANTITY_EVALUATED
               ? near
               : value;
}

static litryn_quantity_outcome add_exact(litryn_quantity_rational a, litryn_quantity_rational b,
                                         litryn_quantity_rational *out)
{
    /* Zero adds nothing: a length's em part, most often. */
    if (a.numerator == 0 || b.numerator == 0)
    {
        *out = a.numerator == 0 ? b : a;
        return LITRYN_QUANTITY_EVALUATED;
    }
    const litryn_u64 common = gcd(a.denominator, b.denominator);
    const wide x = product(a.numerator, b.denominator / common);
    const wide y = product(b.numerator, a.denominator / common);
    wide sum;
    bool negative = a.negative;
    if (a.negative == b.negative)
    {
        sum.low = x.low + y.low;
        const litryn_u64 carry = sum.low < x.low ? 1 : 0;
        sum.high = x.high + y.high;
        if (sum.high < x.high || sum.high > UINT64_MAX - carry)
        {
            /* A 129-bit sum divided by common (at most 64 bits) cannot fit. */
            return LITRYN_QUANTITY_OVERFLOW;
        }
        sum.high += carry;
    }
    else
    {
        const bool reverse = wide_compare(x, y) < 0;
        const wide large = reverse ? y : x;
        const wide small = reverse ? x : y;
        sum.low = large.low - small.low;
        sum.high = large.high - small.high - (large.low < small.low ? 1u : 0u);
        negative = reverse ? b.negative : a.negative;
    }
    litryn_u64 remainder;
    (void)wide_divide(sum, common, &remainder);
    const litryn_u64 reduction = gcd(common, remainder);
    const wide numerator = wide_divide(sum, reduction, &remainder);
    litryn_u64 denominator;
    if (numerator.high != 0 ||
        !multiply(a.denominator / common, b.denominator / reduction, &denominator))
    {
        return LITRYN_QUANTITY_OVERFLOW;
    }
    *out = (litryn_quantity_rational){.numerator = numerator.low,
                                      .denominator = denominator,
                                      .negative = numerator.low != 0 && negative};
    return LITRYN_QUANTITY_EVALUATED;
}

/* Exact where the fraction holds it, else of each to the nearest 2^-32. */
static litryn_quantity_outcome add(litryn_quantity_rational a, litryn_quantity_rational b,
                                   litryn_quantity_rational *out)
{
    litryn_quantity_outcome outcome = add_exact(a, b, out);
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        outcome = nearest((wide){.low = a.numerator}, a.denominator, a.negative, &a);
        outcome = outcome == LITRYN_QUANTITY_EVALUATED
                      ? nearest((wide){.low = b.numerator}, b.denominator, b.negative, &b)
                      : outcome;
        outcome = outcome == LITRYN_QUANTITY_EVALUATED ? add_exact(a, b, out) : outcome;
    }
    return outcome;
}

/* Exact where the fraction holds it, else to the nearest 2^-32. */
static litryn_quantity_outcome scale(litryn_quantity_rational a, litryn_quantity_rational b,
                                     bool divide, litryn_quantity_rational *out)
{
    if (divide)
    {
        if (b.numerator == 0)
        {
            return LITRYN_QUANTITY_DIVIDE_BY_ZERO;
        }
        const litryn_u64 swap = b.numerator;
        b.numerator = b.denominator;
        b.denominator = swap;
    }
    const litryn_u64 first = gcd(a.numerator, b.denominator);
    const litryn_u64 second = gcd(b.numerator, a.denominator);
    if (first == 0 || second == 0)
    {
        return LITRYN_QUANTITY_DIVIDE_BY_ZERO; /* A rational with a zero denominator. */
    }
    wide numerator = product(a.numerator / first, b.numerator / second);
    wide denominator = product(a.denominator / second, b.denominator / first);
    const bool negative = (numerator.high || numerator.low) && a.negative != b.negative;
    if (numerator.high || denominator.high)
    {
        /* What is halved away is less than 2^-62 of either. */
        while (denominator.high)
        {
            denominator.low = denominator.low >> 1 | denominator.high << 63;
            denominator.high >>= 1;
            numerator.low = numerator.low >> 1 | numerator.high << 63;
            numerator.high >>= 1;
        }
        return nearest(numerator, denominator.low, negative, out);
    }
    *out = (litryn_quantity_rational){
        .numerator = numerator.low, .denominator = denominator.low, .negative = negative};
    return LITRYN_QUANTITY_EVALUATED;
}

litryn_quantity litryn_quantity_shorten(litryn_quantity value)
{
    if (value.kind == LITRYN_QUANTITY_LENGTH)
    {
        value.as.length.absolute = shortened(value.as.length.absolute);
        value.as.length.em = shortened(value.as.length.em);
    }
    else if (value.kind == LITRYN_QUANTITY_SCALAR)
    {
        value.as.scalar = shortened(value.as.scalar);
    }
    return value;
}

litryn_quantity_outcome litryn_quantity_admit(litryn_quantity *value)
{
    if (value->kind != LITRYN_QUANTITY_LENGTH)
    {
        return LITRYN_QUANTITY_EVALUATED;
    }
    *value = litryn_quantity_shorten(*value);
    const litryn_quantity_rational parts[] = {value->as.length.absolute, value->as.length.em};
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_u64 whole = parts[i].numerator / parts[i].denominator;
        if (whole > LITRYN_QUANTITY_LARGEST ||
            (whole == LITRYN_QUANTITY_LARGEST && parts[i].numerator % parts[i].denominator))
        {
            return LITRYN_QUANTITY_OVERFLOW;
        }
    }
    return LITRYN_QUANTITY_EVALUATED;
}

litryn_result litryn_quantity_resolve_em(litryn_quantity_length value, litryn_quantity_length basis,
                                         litryn_quantity_outcome *out_outcome,
                                         litryn_quantity_length *out_length)
{
    if (out_outcome == NULL || out_length == NULL || !length_valid(value) || !length_valid(basis))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
    litryn_quantity_rational relative_value;
    litryn_quantity_rational absolute;
    if (basis.em.numerator == 0)
    {
        outcome = scale(value.em, basis.absolute, false, &relative_value);
        if (outcome == LITRYN_QUANTITY_EVALUATED)
        {
            outcome = add(value.absolute, relative_value, &absolute);
        }
    }
    if (outcome == LITRYN_QUANTITY_EVALUATED)
    {
        *out_length = (litryn_quantity_length){.absolute = shortened(absolute), .em = zero()};
    }
    *out_outcome = outcome;
    return LITRYN_OK;
}

/* Tests a*b == c*d without requiring either product to fit a semantic fraction.
 * Cancel all cross factors; equal positive products leave only ones. */
static bool products_equal(litryn_quantity_rational a, litryn_quantity_rational b,
                           litryn_quantity_rational c, litryn_quantity_rational d)
{
    const bool left_zero = a.numerator == 0 || b.numerator == 0;
    const bool right_zero = c.numerator == 0 || d.numerator == 0;
    if (left_zero || right_zero)
    {
        return left_zero == right_zero;
    }
    if ((a.negative != b.negative) != (c.negative != d.negative))
    {
        return false;
    }
    litryn_u64 left[] = {a.numerator, b.numerator, c.denominator, d.denominator};
    litryn_u64 right[] = {c.numerator, d.numerator, a.denominator, b.denominator};
    for (size_t i = 0; i < 4; ++i)
    {
        for (size_t j = 0; j < 4; ++j)
        {
            const litryn_u64 common = gcd(left[i], right[j]);
            left[i] /= common;
            right[j] /= common;
        }
    }
    for (size_t i = 0; i < 4; ++i)
    {
        if (left[i] != 1 || right[i] != 1)
        {
            return false;
        }
    }
    return true;
}

static litryn_quantity_outcome length_quotient(litryn_quantity_length a, litryn_quantity_length b,
                                               litryn_quantity_rational *out)
{
    if (b.absolute.numerator == 0 && b.em.numerator == 0)
    {
        return LITRYN_QUANTITY_DIVIDE_BY_ZERO;
    }
    if (!products_equal(a.absolute, b.em, a.em, b.absolute))
    {
        return LITRYN_QUANTITY_CONTEXT_REQUIRED;
    }
    return b.absolute.numerator != 0 ? scale(a.absolute, b.absolute, true, out)
                                     : scale(a.em, b.em, true, out);
}

static litryn_quantity_length negate_length(litryn_quantity_length value)
{
    return (litryn_quantity_length){.absolute = negate(value.absolute), .em = negate(value.em)};
}

static litryn_quantity negative(litryn_quantity value)
{
    switch (value.kind)
    {
        case LITRYN_QUANTITY_SCALAR:
            value.as.scalar = negate(value.as.scalar);
            break;
        case LITRYN_QUANTITY_RATIO:
            value.as.ratio = negate(value.as.ratio);
            break;
        case LITRYN_QUANTITY_ANGLE:
            value.as.angle = negate(value.as.angle);
            break;
        case LITRYN_QUANTITY_LENGTH:
            value.as.length = negate_length(value.as.length);
            break;
    }
    return value;
}

static litryn_quantity_outcome length_add(litryn_quantity_length a, litryn_quantity_length b,
                                          litryn_quantity_length *out)
{
    litryn_quantity_outcome outcome = add(a.absolute, b.absolute, &out->absolute);
    return outcome == LITRYN_QUANTITY_EVALUATED ? add(a.em, b.em, &out->em) : outcome;
}

static litryn_quantity_outcome length_scale(litryn_quantity_length a, litryn_quantity_rational b,
                                            bool divide, litryn_quantity_length *out)
{
    litryn_quantity_outcome outcome = scale(a.absolute, b, divide, &out->absolute);
    return outcome == LITRYN_QUANTITY_EVALUATED ? scale(a.em, b, divide, &out->em) : outcome;
}

static litryn_quantity_outcome binary(litryn_quantity a, litryn_quantity b,
                                      litryn_authored_operator op, litryn_quantity *out)
{
    if (op == LITRYN_AUTHORED_OPERATOR_ADD || op == LITRYN_AUTHORED_OPERATOR_SUBTRACT)
    {
        if (op == LITRYN_AUTHORED_OPERATOR_SUBTRACT)
        {
            b = negative(b);
        }
        /* Only like kinds add (LANGUAGE §12): a length plus a percentage is a type error. */
        if (a.kind != b.kind)
        {
            return LITRYN_QUANTITY_TYPE_ERROR;
        }
        out->kind = a.kind;
        switch (a.kind)
        {
            case LITRYN_QUANTITY_SCALAR:
                return add(a.as.scalar, b.as.scalar, &out->as.scalar);
            case LITRYN_QUANTITY_LENGTH:
                return length_add(a.as.length, b.as.length, &out->as.length);
            case LITRYN_QUANTITY_RATIO:
                return add(a.as.ratio, b.as.ratio, &out->as.ratio);
            case LITRYN_QUANTITY_ANGLE:
                return add(a.as.angle, b.as.angle, &out->as.angle);
        }
        return LITRYN_QUANTITY_INVALID_VALUE;
    }
    const bool divide = op == LITRYN_AUTHORED_OPERATOR_DIVIDE;
    if (divide && a.kind == LITRYN_QUANTITY_LENGTH && b.kind == LITRYN_QUANTITY_LENGTH)
    {
        out->kind = LITRYN_QUANTITY_SCALAR;
        return length_quotient(a.as.length, b.as.length, &out->as.scalar);
    }
    if (divide && a.kind == LITRYN_QUANTITY_ANGLE && b.kind == LITRYN_QUANTITY_ANGLE)
    {
        out->kind = LITRYN_QUANTITY_SCALAR;
        return scale(a.as.angle, b.as.angle, true, &out->as.scalar);
    }
    if (!divide && op != LITRYN_AUTHORED_OPERATOR_MULTIPLY)
    {
        return LITRYN_QUANTITY_INVALID_VALUE;
    }
    if (!divide && (a.kind == LITRYN_QUANTITY_SCALAR ||
                    (a.kind == LITRYN_QUANTITY_RATIO && b.kind == LITRYN_QUANTITY_LENGTH)))
    {
        const litryn_quantity swap = a;
        a = b;
        b = swap;
    }
    if (!divide && a.kind == LITRYN_QUANTITY_LENGTH && b.kind == LITRYN_QUANTITY_RATIO)
    {
        /* A percentage times a length is a length (LANGUAGE §12): `50% * 10cm` is 5cm. */
        out->kind = LITRYN_QUANTITY_LENGTH;
        return length_scale(a.as.length, b.as.ratio, false, &out->as.length);
    }
    if (b.kind != LITRYN_QUANTITY_SCALAR)
    {
        return LITRYN_QUANTITY_TYPE_ERROR;
    }
    out->kind = a.kind;
    switch (a.kind)
    {
        case LITRYN_QUANTITY_SCALAR:
            return scale(a.as.scalar, b.as.scalar, divide, &out->as.scalar);
        case LITRYN_QUANTITY_RATIO:
            return scale(a.as.ratio, b.as.scalar, divide, &out->as.ratio);
        case LITRYN_QUANTITY_ANGLE:
            return scale(a.as.angle, b.as.scalar, divide, &out->as.angle);
        case LITRYN_QUANTITY_LENGTH:
            return length_scale(a.as.length, b.as.scalar, divide, &out->as.length);
    }
    return LITRYN_QUANTITY_INVALID_VALUE;
}

/* A finite decimal with trailing zeroes removed can cancel powers of 2 OR 5,
 * never both. With 64-bit reduced fields and this unit catalog, a representable
 * literal's coefficient needs fewer than 256 bits (including unit cancellation).
 * Eight base-2^32 limbs therefore suffice even when the raw coefficient exceeds
 * uint64_t. This is bounded literal scratch, not an arbitrary-precision value API. */
typedef struct coefficient
{
    litryn_u32 limb[8];
} coefficient;

static bool coefficient_digit(coefficient *value, unsigned digit)
{
    litryn_u64 carry = digit;
    for (size_t i = 0; i < 8; ++i)
    {
        const litryn_u64 next = (litryn_u64)value->limb[i] * 10 + carry;
        value->limb[i] = (litryn_u32)next;
        carry = next >> 32;
    }
    return carry == 0;
}

static unsigned coefficient_remainder(const coefficient *value, unsigned divisor)
{
    litryn_u64 remainder = 0;
    for (size_t i = 8; i-- > 0;)
    {
        remainder = ((remainder << 32) | value->limb[i]) % divisor;
    }
    return (unsigned)remainder;
}

static void coefficient_divide(coefficient *value, unsigned divisor)
{
    litryn_u64 remainder = 0;
    for (size_t i = 8; i-- > 0;)
    {
        const litryn_u64 part = (remainder << 32) | value->limb[i];
        value->limb[i] = (litryn_u32)(part / divisor);
        remainder = part % divisor;
    }
}

/* One decoder reads source pieces through a cursor or one caller byte span. */
typedef struct spelling
{
    litryn_source_cursor cursor;
    const unsigned char *flat;
    size_t remaining;
} spelling;

static unsigned peek(const spelling *input)
{
    if (input->remaining == 0)
    {
        return 0;
    }
    if (input->flat != NULL)
    {
        return input->flat[0];
    }
    const unsigned char *bytes;
    size_t length;
    return litryn_source_cursor_span(&input->cursor, &bytes, &length) ? bytes[0] : 0;
}

static unsigned take(spelling *input)
{
    const unsigned byte = peek(input);
    if (input->remaining != 0)
    {
        if (input->flat != NULL)
        {
            ++input->flat;
        }
        else
        {
            litryn_source_cursor_advance(&input->cursor, 1);
        }
        --input->remaining;
    }
    return byte;
}

static bool digit(unsigned byte)
{
    return byte >= '0' && byte <= '9';
}

typedef struct unit
{
    const char *name;
    unsigned numerator;
    unsigned denominator;
} unit;

static const unit units[] = {
    [LITRYN_QUANTITY_PT] = {.name = "pt", .numerator = 1, .denominator = 72},
    [LITRYN_QUANTITY_PC] = {.name = "pc", .numerator = 1, .denominator = 6},
    [LITRYN_QUANTITY_INCH] = {.name = "in", .numerator = 1, .denominator = 1},
    [LITRYN_QUANTITY_CM] = {.name = "cm", .numerator = 50, .denominator = 127},
    [LITRYN_QUANTITY_MM] = {.name = "mm", .numerator = 5, .denominator = 127},
    [LITRYN_QUANTITY_EM] = {.name = "em", .numerator = 1, .denominator = 1}};

static litryn_quantity from_literal(litryn_quantity_rational number, litryn_quantity_kind kind,
                                    bool em)
{
    litryn_quantity value = {.kind = kind};
    if (kind == LITRYN_QUANTITY_SCALAR)
    {
        value.as.scalar = number;
    }
    else if (kind == LITRYN_QUANTITY_RATIO)
    {
        value.as.ratio = number;
    }
    else if (kind == LITRYN_QUANTITY_ANGLE)
    {
        value.as.angle = number;
    }
    else
    {
        value.as.length =
            (litryn_quantity_length){.absolute = em ? zero() : number, .em = em ? number : zero()};
    }
    return value;
}

bool litryn_quantity_is_valid(litryn_quantity value)
{
    return valid(value);
}

litryn_result litryn_quantity_scalar(litryn_u64 numerator, litryn_u64 denominator, bool sign,
                                     litryn_quantity_outcome *outcome, litryn_quantity *out)
{
    if (outcome == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (denominator == 0)
    {
        *outcome = LITRYN_QUANTITY_DIVIDE_BY_ZERO;
        return LITRYN_OK;
    }
    const litryn_u64 factor = gcd(numerator, denominator);
    *out = from_literal((litryn_quantity_rational){.numerator = numerator / factor,
                                                   .denominator = denominator / factor,
                                                   .negative = sign && numerator != 0},
                        LITRYN_QUANTITY_SCALAR, false);
    *outcome = LITRYN_QUANTITY_EVALUATED;
    return LITRYN_OK;
}

litryn_result litryn_quantity_from_unit(litryn_quantity magnitude, litryn_quantity_unit unit_id,
                                        litryn_quantity_outcome *outcome, litryn_quantity *out)
{
    if (outcome == NULL || out == NULL || !valid(magnitude) || unit_id < LITRYN_QUANTITY_PT ||
        unit_id > LITRYN_QUANTITY_PERCENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (magnitude.kind != LITRYN_QUANTITY_SCALAR)
    {
        *outcome = LITRYN_QUANTITY_TYPE_ERROR;
        return LITRYN_OK;
    }
    const bool ratio = unit_id >= LITRYN_QUANTITY_UNIT_RATIO;
    const litryn_quantity_rational factor =
        ratio ? (litryn_quantity_rational){.numerator = 1,
                                           .denominator =
                                               unit_id == LITRYN_QUANTITY_PERCENT ? 100 : 1}
              : (litryn_quantity_rational){.numerator = units[unit_id].numerator,
                                           .denominator = units[unit_id].denominator};
    litryn_quantity_rational value;
    *outcome = scale(magnitude.as.scalar, factor, false, &value);
    if (*outcome == LITRYN_QUANTITY_EVALUATED)
    {
        *out = from_literal(value, ratio ? LITRYN_QUANTITY_RATIO : LITRYN_QUANTITY_LENGTH,
                            unit_id == LITRYN_QUANTITY_EM);
    }
    return LITRYN_OK;
}

litryn_result litryn_quantity_negate(litryn_quantity value, litryn_quantity *out)
{
    if (out == NULL || !valid(value))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = negative(value);
    return LITRYN_OK;
}

litryn_result litryn_quantity_binary(litryn_quantity left, litryn_quantity right,
                                     litryn_authored_operator operation,
                                     litryn_quantity_outcome *outcome, litryn_quantity *out)
{
    if (outcome == NULL || out == NULL || !valid(left) || !valid(right) ||
        (operation != LITRYN_AUTHORED_OPERATOR_ADD &&
         operation != LITRYN_AUTHORED_OPERATOR_SUBTRACT &&
         operation != LITRYN_AUTHORED_OPERATOR_MULTIPLY &&
         operation != LITRYN_AUTHORED_OPERATOR_DIVIDE))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity staged;
    *outcome = binary(left, right, operation, &staged);
    if (*outcome == LITRYN_QUANTITY_EVALUATED)
    {
        *out = staged;
    }
    return LITRYN_OK;
}

typedef struct decimal_number
{
    coefficient value;
    size_t fractional, trailing;
    bool negative, nonzero, overflow;
} decimal_number;

/* Sign, digits and an optional fraction; a following letter is left for the caller, as a unit
 * (`1e3` is the number 1 in an unknown unit `e3`). */
static bool decimal_read(spelling *input, decimal_number *n)
{
    *n = (decimal_number){.negative = peek(input) == '-'};
    if (peek(input) == '+' || n->negative)
    {
        (void)take(input);
    }
    if (!digit(peek(input)))
    {
        return false;
    }
    bool fraction = false;
    while (digit(peek(input)) || (!fraction && peek(input) == '.'))
    {
        if (peek(input) == '.')
        {
            fraction = true;
            (void)take(input);
            if (!digit(peek(input)))
            {
                return false;
            }
            continue;
        }
        const unsigned number = take(input) - '0';
        if (fraction)
        {
            ++n->fractional;
        }
        if (number == 0)
        {
            if (n->nonzero)
            {
                ++n->trailing;
            }
        }
        else
        {
            n->nonzero = true;
            while (n->trailing != 0 && !n->overflow)
            {
                n->overflow = !coefficient_digit(&n->value, 0);
                --n->trailing;
            }
            n->trailing = 0;
            if (!n->overflow)
            {
                n->overflow = !coefficient_digit(&n->value, number);
            }
        }
    }
    return true;
}

typedef struct literal_unit
{
    unsigned numerator, denominator;
    litryn_quantity_kind kind;
    bool em;
} literal_unit;

/* The one catalog lookup: authored suffixes and explicit decimal units agree. */
static litryn_quantity_outcome unit_named(const char *name, literal_unit *out)
{
    static const char *const contextual[] = {"ex", "ch", "rem",  "lh",  "rlh",
                                             "vw", "vh", "vmin", "vmax"};
    /* An angle in degrees (LANGUAGE §12): its own kind, which only an angle's field takes. */
    if (strcmp(name, "deg") == 0)
    {
        *out = (literal_unit){.numerator = 1, .denominator = 1, .kind = LITRYN_QUANTITY_ANGLE};
        return LITRYN_QUANTITY_EVALUATED;
    }
    for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); ++i)
    {
        if (strcmp(name, units[i].name) == 0)
        {
            *out = (literal_unit){.numerator = units[i].numerator,
                                  .denominator = units[i].denominator,
                                  .kind = LITRYN_QUANTITY_LENGTH,
                                  .em = strcmp(name, "em") == 0};
            return LITRYN_QUANTITY_EVALUATED;
        }
    }
    for (size_t i = 0; i < sizeof(contextual) / sizeof(contextual[0]); ++i)
    {
        if (strcmp(name, contextual[i]) == 0)
        {
            return LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED;
        }
    }
    return LITRYN_QUANTITY_UNKNOWN_UNIT;
}

/* Cancels unit factors in the wide coefficient: this deliberately does not pass
 * through a bounded Scalar, so small physical decimals remain representable. */
static litryn_quantity_outcome decimal_value(decimal_number n, literal_unit scale_unit,
                                             litryn_quantity *out)
{
    if (!n.nonzero)
    {
        *out = from_literal(zero(), scale_unit.kind, scale_unit.em);
        return LITRYN_QUANTITY_EVALUATED;
    }
    if (n.overflow)
    {
        return LITRYN_QUANTITY_OVERFLOW;
    }
    const bool power_negative = n.fractional > n.trailing;
    const size_t power = power_negative ? n.fractional - n.trailing : n.trailing - n.fractional;
    if (power > 256)
    {
        return LITRYN_QUANTITY_OVERFLOW;
    }
    coefficient value = n.value;
    const unsigned reduction = (unsigned)gcd(coefficient_remainder(&value, scale_unit.denominator),
                                             scale_unit.denominator);
    coefficient_divide(&value, reduction);
    size_t twos = power;
    size_t fives = power;
    litryn_u64 numerator_factor = scale_unit.numerator;
    litryn_u64 denominator = scale_unit.denominator / reduction;
    for (unsigned factor = 2; factor <= 5; factor += 3)
    {
        size_t *count = factor == 2 ? &twos : &fives;
        if (power_negative)
        {
            while (*count != 0 && coefficient_remainder(&value, factor) == 0)
            {
                coefficient_divide(&value, factor);
                --*count;
            }
            while (*count != 0 && numerator_factor % factor == 0)
            {
                numerator_factor /= factor;
                --*count;
            }
            while (*count != 0)
            {
                if (!multiply(denominator, factor, &denominator))
                {
                    return LITRYN_QUANTITY_OVERFLOW;
                }
                --*count;
            }
        }
        else
        {
            while (*count != 0 && denominator % factor == 0)
            {
                denominator /= factor;
                --*count;
            }
        }
    }
    for (size_t i = 2; i < 8; ++i)
    {
        if (value.limb[i] != 0)
        {
            return LITRYN_QUANTITY_OVERFLOW;
        }
    }
    litryn_u64 numerator = ((litryn_u64)value.limb[1] << 32) | value.limb[0];
    if (!multiply(numerator, numerator_factor, &numerator))
    {
        return LITRYN_QUANTITY_OVERFLOW;
    }
    if (!power_negative)
    {
        for (unsigned factor = 2; factor <= 5; factor += 3)
        {
            size_t count = factor == 2 ? twos : fives;
            while (count-- != 0)
            {
                if (!multiply(numerator, factor, &numerator))
                {
                    return LITRYN_QUANTITY_OVERFLOW;
                }
            }
        }
    }
    *out = from_literal((litryn_quantity_rational){.numerator = numerator,
                                                   .denominator = denominator,
                                                   .negative = n.negative},
                        scale_unit.kind, scale_unit.em);
    return LITRYN_QUANTITY_EVALUATED;
}

static litryn_quantity_outcome literal(const litryn_source *source, litryn_authored_origin origin,
                                       litryn_authored_number_info info, litryn_quantity *out,
                                       bool *contextual_units)
{
    spelling input = {.remaining = origin.length};
    if (litryn_source_cursor_seek(source, origin.start, &input.cursor) != LITRYN_OK)
    {
        return LITRYN_QUANTITY_INVALID_VALUE;
    }
    decimal_number number;
    if (!decimal_read(&input, &number))
    {
        return LITRYN_QUANTITY_INVALID_VALUE;
    }
    literal_unit scale_unit = {.numerator = 1, .denominator = 1, .kind = LITRYN_QUANTITY_SCALAR};
    if (info.category == LITRYN_AUTHORED_NUMBER_PERCENTAGE)
    {
        if (take(&input) != '%' || input.remaining != 0)
        {
            return LITRYN_QUANTITY_INVALID_VALUE;
        }
        scale_unit.kind = LITRYN_QUANTITY_RATIO;
        scale_unit.denominator = 100;
        *contextual_units = true;
    }
    else if (info.category == LITRYN_AUTHORED_NUMBER_QUANTITY)
    {
        char name[6] = {0};
        if (input.remaining == 0)
        {
            return LITRYN_QUANTITY_INVALID_VALUE;
        }
        if (input.remaining >= sizeof(name))
        {
            return LITRYN_QUANTITY_UNKNOWN_UNIT;
        }
        size_t index = 0;
        while (input.remaining != 0)
        {
            name[index++] = (char)take(&input);
        }
        const litryn_quantity_outcome named = unit_named(name, &scale_unit);
        if (named != LITRYN_QUANTITY_EVALUATED)
        {
            return named;
        }
        *contextual_units = *contextual_units || scale_unit.em;
    }
    else if (input.remaining != 0 || (info.category != LITRYN_AUTHORED_NUMBER_INTEGER &&
                                      info.category != LITRYN_AUTHORED_NUMBER_DECIMAL))
    {
        return LITRYN_QUANTITY_INVALID_VALUE;
    }
    return decimal_value(number, scale_unit, out);
}

litryn_result litryn_quantity_decimal(const unsigned char *bytes, size_t length,
                                      const unsigned char *unit_name, size_t unit_length,
                                      litryn_quantity_outcome *outcome, litryn_quantity *out)
{
    if (outcome == NULL || out == NULL || (bytes == NULL && length != 0) ||
        (unit_name == NULL && unit_length != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    spelling input = {.flat = bytes, .remaining = length};
    decimal_number number;
    if (length == 0 || !decimal_read(&input, &number) || input.remaining != 0)
    {
        *outcome = LITRYN_QUANTITY_INVALID_VALUE;
        return LITRYN_OK;
    }
    literal_unit scale_unit = {.numerator = 1, .denominator = 1, .kind = LITRYN_QUANTITY_SCALAR};
    if (unit_name != NULL)
    {
        char name[6] = {0};
        if (unit_length == 0 || unit_length >= sizeof(name) ||
            memchr(unit_name, 0, unit_length) != NULL)
        {
            *outcome = LITRYN_QUANTITY_UNKNOWN_UNIT;
            return LITRYN_OK;
        }
        memcpy(name, unit_name, unit_length);
        if (strcmp(name, "%") == 0)
        {
            scale_unit.kind = LITRYN_QUANTITY_RATIO;
            scale_unit.denominator = 100;
        }
        else
        {
            *outcome = unit_named(name, &scale_unit);
            if (*outcome != LITRYN_QUANTITY_EVALUATED)
            {
                return LITRYN_OK;
            }
        }
    }
    litryn_quantity staged;
    *outcome = decimal_value(number, scale_unit, &staged);
    if (*outcome == LITRYN_QUANTITY_EVALUATED)
    {
        *out = staged;
    }
    return LITRYN_OK;
}

/* Where the number `node` is written, with its unit. */
static litryn_result number_origin(const litryn_authored_result *authored,
                                   litryn_authored_handle node, size_t count,
                                   litryn_authored_origin *out)
{
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_result status = litryn_authored_result_origin(authored, node, i, out);
        if (status != LITRYN_OK || out->role == LITRYN_AUTHORED_ORIGIN_VALUE)
        {
            return status;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

typedef struct frame
{
    litryn_authored_handle node;
    litryn_authored_operator op;
    size_t operands;
    size_t next;
    litryn_quantity left;
} frame;

litryn_result litryn_quantity_evaluate(litryn_allocator allocator, const litryn_source *source,
                                       litryn_source_id source_id,
                                       const litryn_authored_result *authored,
                                       litryn_authored_handle expression,
                                       litryn_flow_budget *budget, litryn_quantity_evaluation *out)
{
    return litryn_quantity_evaluate_named(allocator, source, source_id, authored, expression, NULL,
                                          budget, out);
}

litryn_result litryn_quantity_evaluate_named(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id source_id,
    const litryn_authored_result *authored, litryn_authored_handle expression,
    const litryn_quantity_names *names, litryn_flow_budget *budget, litryn_quantity_evaluation *out)
{
    if (out == NULL || source == NULL || authored == NULL || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity_evaluation result = {
        .outcome = LITRYN_QUANTITY_INVALID_VALUE, .authored = authored, .expression = expression};
    litryn_result status = litryn_authored_result_whole(authored, expression, &result.origin);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_result_validate_source(authored, result.origin.source_entry, source_id,
                                                    source);
    if (status == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* An expression in an included file's bytes reads that file (LANGUAGE §7). */
        source = litryn_authored_result_origin_source(authored, &result.origin, source_id, source);
        status = source ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_result_source(authored, result.origin.source_entry, &result.source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_vector stack;
    status = litryn_vector_init(&stack, allocator, sizeof(frame), _Alignof(frame));
    if (status != LITRYN_OK)
    {
        return status;
    }
    frame current = {.node = expression};
    status = litryn_vector_append(&stack, &current, 1);
    litryn_quantity value = {0};
    bool finished = false;
    while (status == LITRYN_OK && stack.length != 0)
    {
        if (stack.length > result.stack_peak)
        {
            result.stack_peak = stack.length;
        }
        frame *top = &((frame *)stack.data)[stack.length - 1];
        if (finished)
        {
            if (top->operands == 1)
            {
                if (top->op == LITRYN_AUTHORED_OPERATOR_NEGATIVE)
                {
                    value = negative(value);
                }
            }
            else if (top->next == 1)
            {
                top->left = value;
                finished = false;
            }
            else
            {
                result.outcome = binary(top->left, value, top->op, &value);
                if (result.outcome != LITRYN_QUANTITY_EVALUATED)
                {
                    break;
                }
            }
            if (finished)
            {
                --stack.length;
                continue;
            }
        }
        if (top->next == 0)
        {
            status = litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1);
            if (status != LITRYN_OK)
            {
                break;
            }
            litryn_authored_node_info info;
            status = litryn_authored_result_node(authored, top->node, &info);
            if (status != LITRYN_OK)
            {
                break;
            }
            ++result.nodes_visited;
            if (info.kind == LITRYN_AUTHORED_SYMBOL && names && info.flags == 0)
            {
                bool contextual = false;
                result.outcome = LITRYN_QUANTITY_INVALID_VALUE;
                status =
                    names->resolve(names->user, top->node, &result.outcome, &value, &contextual);
                if (status != LITRYN_OK || result.outcome != LITRYN_QUANTITY_EVALUATED)
                {
                    break;
                }
                result.contextual_units |= contextual;
                --stack.length;
                finished = true;
                continue;
            }
            if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && names && names->call &&
                info.flags == 0)
            {
                bool contextual = false;
                result.outcome = LITRYN_QUANTITY_INVALID_VALUE;
                status = names->call(names->user, top->node, &result.outcome, &value, &contextual);
                if (status != LITRYN_OK || result.outcome != LITRYN_QUANTITY_EVALUATED)
                {
                    break;
                }
                result.contextual_units |= contextual;
                --stack.length;
                finished = true;
                continue;
            }
            if (info.flags != 0 || info.child_count != 0 || info.reference_count != 0)
            {
                result.outcome = LITRYN_QUANTITY_INVALID_VALUE;
                break;
            }
            if (info.kind == LITRYN_AUTHORED_NUMBER_LITERAL && info.entry_count == 0)
            {
                litryn_authored_number_info number;
                litryn_authored_origin origin;
                status = litryn_authored_result_number(authored, top->node, &number);
                if (status == LITRYN_OK)
                {
                    status = number_origin(authored, top->node, info.origin_count, &origin);
                }
                if (status != LITRYN_OK)
                {
                    break;
                }
                if (origin.source_entry != result.origin.source_entry ||
                    origin.start > result.source.length ||
                    origin.length > result.source.length - origin.start)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                status = litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_BYTES, origin.length);
                if (status != LITRYN_OK)
                {
                    break;
                }
                result.spelling_bytes += origin.length;
                result.outcome = literal(source, origin, number, &value, &result.contextual_units);
                if (result.outcome != LITRYN_QUANTITY_EVALUATED)
                {
                    break;
                }
                --stack.length;
                finished = true;
                continue;
            }
            top->operands = info.kind == LITRYN_AUTHORED_UNARY    ? 1u
                            : info.kind == LITRYN_AUTHORED_BINARY ? 2u
                                                                  : 0u;
            if (top->operands == 0 || info.entry_count != top->operands)
            {
                result.outcome = LITRYN_QUANTITY_INVALID_VALUE;
                break;
            }
            status = litryn_authored_result_operator(authored, top->node, &top->op);
            if (status != LITRYN_OK)
            {
                break;
            }
            if ((top->operands == 1 && top->op != LITRYN_AUTHORED_OPERATOR_POSITIVE &&
                 top->op != LITRYN_AUTHORED_OPERATOR_NEGATIVE) ||
                (top->operands == 2 && (top->op < LITRYN_AUTHORED_OPERATOR_ADD ||
                                        top->op > LITRYN_AUTHORED_OPERATOR_DIVIDE)))
            {
                result.outcome = LITRYN_QUANTITY_INVALID_VALUE;
                break;
            }
        }
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(authored, top->node, top->next++, &entry);
        if (status != LITRYN_OK)
        {
            break;
        }
        if (entry.kind != LITRYN_AUTHORED_ENTRY_OPERAND)
        {
            result.outcome = LITRYN_QUANTITY_INVALID_VALUE;
            break;
        }
        if (budget != NULL && stack.length >= budget->max_depth)
        {
            budget->exceeded = LITRYN_FLOW_LIMIT_DEPTH;
            status = LITRYN_ERROR_LIMIT;
            break;
        }
        current = (frame){.node = entry.target};
        status = litryn_vector_append(&stack, &current, 1);
    }
    litryn_vector_destroy(&stack);
    if (status == LITRYN_OK)
    {
        if (result.outcome == LITRYN_QUANTITY_EVALUATED)
        {
            result.outcome = litryn_quantity_admit(&value);
        }
        if (result.outcome == LITRYN_QUANTITY_EVALUATED)
        {
            result.value = value;
        }
        *out = result;
    }
    return status;
}
