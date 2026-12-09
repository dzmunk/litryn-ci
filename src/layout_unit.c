#include "layout_unit.h"
#include "integer_ratio.h"

static litryn_result rounded_product(litryn_u64 a, litryn_u64 b, litryn_u64 d, litryn_u64 limit,
                                     litryn_u64 *out)
{
    litryn_u64 q;
    litryn_u64 r;
    litryn_result status = litryn_integer_product_ratio(a, b, d, &q, &r);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (q > limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (r > d - r || (r == d - r && (q & 1U) != 0))
    {
        if (q == limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++q;
    }
    *out = q;
    return LITRYN_OK;
}

litryn_result litryn_layout_from_length(litryn_quantity_length length, litryn_layout_unit *out)
{
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Validity first and once: an em term or a non-canonical coefficient refuses. This runs for
     * every measured fragment. */
    if (length.em.numerator != 0 || length.absolute.negative || length.absolute.numerator == 0 ||
        !litryn_quantity_length_valid(length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 result;
    const litryn_result status =
        rounded_product(length.absolute.numerator, (litryn_u64)LITRYN_LAYOUT_ONE_INCH,
                        length.absolute.denominator, INT64_MAX, &result);
    if (status == LITRYN_OK)
    {
        *out = (litryn_layout_unit)result;
    }
    return status;
}

litryn_result litryn_layout_from_span(litryn_quantity_length start, litryn_quantity_length end,
                                      litryn_layout_unit *origin, litryn_layout_unit *advance)
{
    if (origin == NULL || advance == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit a = 0;
    litryn_layout_unit z = 0;
    if (start.absolute.numerator != 0 || start.em.numerator != 0)
    {
        const litryn_result status = litryn_layout_from_length(start, &a);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (end.absolute.numerator != 0 || end.em.numerator != 0)
    {
        const litryn_result status = litryn_layout_from_length(end, &z);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (z < a)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *origin = a;
    *advance = z - a;
    return LITRYN_OK;
}

litryn_result litryn_layout_shift(litryn_quantity_length size, litryn_quantity_rational shift,
                                  litryn_layout_unit *out)
{
    if (out == NULL || (shift.numerator != 0 && shift.denominator == 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (shift.numerator == 0)
    {
        *out = 0;
        return LITRYN_OK;
    }
    litryn_quantity ratio;
    litryn_quantity product;
    litryn_quantity_outcome outcome;
    litryn_result status =
        litryn_quantity_scalar(shift.numerator, shift.denominator, false, &outcome, &ratio);
    if (status == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED)
    {
        status = litryn_quantity_binary(
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = size}, ratio,
            LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &product);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (outcome != LITRYN_QUANTITY_EVALUATED || product.kind != LITRYN_QUANTITY_LENGTH)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_layout_unit magnitude;
    status = litryn_layout_from_length(product.as.length, &magnitude);
    if (status == LITRYN_OK)
    {
        *out = shift.negative ? -magnitude : magnitude;
    }
    return status;
}

litryn_result litryn_layout_scale_design(int64_t metric, litryn_layout_unit size,
                                         litryn_u32 units_per_em, litryn_layout_unit *out)
{
    if (out == NULL || size < 0 || units_per_em == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool negative = metric < 0;
    litryn_u64 magnitude = negative ? (litryn_u64)(-(metric + 1)) + 1 : (litryn_u64)metric;
    litryn_u64 limit = (litryn_u64)INT64_MAX + (negative ? 1U : 0U);
    litryn_u64 result;
    litryn_result status =
        rounded_product(magnitude, (litryn_u64)size, units_per_em, limit, &result);
    if (status == LITRYN_OK)
    {
        *out = !negative                             ? (int64_t)result
               : result == (litryn_u64)INT64_MAX + 1 ? INT64_MIN
                                                     : -(int64_t)result;
    }
    return status;
}

litryn_result litryn_layout_scale_advance(int64_t advance, litryn_layout_unit size,
                                          litryn_u32 units_per_em, litryn_layout_unit *out)
{
    return litryn_layout_scale_design(advance, size, units_per_em, out);
}

litryn_result litryn_layout_scale_ratio(litryn_layout_unit value, litryn_u64 numerator,
                                        litryn_u64 denominator, litryn_layout_unit *out)
{
    if (!out || !denominator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool negative = value < 0;
    litryn_u64 magnitude = negative ? (litryn_u64)(-(value + 1)) + 1 : (litryn_u64)value;
    litryn_u64 result;
    litryn_u64 limit = (litryn_u64)INT64_MAX + (negative ? 1U : 0U);
    litryn_result status = rounded_product(magnitude, numerator, denominator, limit, &result);
    if (status == LITRYN_OK)
    {
        *out = !negative                             ? (int64_t)result
               : result == (litryn_u64)INT64_MAX + 1 ? INT64_MIN
                                                     : -(int64_t)result;
    }
    return status;
}

litryn_result litryn_layout_grid_place(litryn_layout_unit increment, litryn_layout_unit start,
                                       litryn_layout_unit tolerance, litryn_layout_unit origin,
                                       litryn_layout_unit used, litryn_layout_unit above,
                                       litryn_layout_unit *out)
{
    if (!out || increment <= 0 || start < 0 || tolerance < 0 || origin < 0 || used < 0 ||
        above < 0 || origin > INT64_MAX - used || origin + used > INT64_MAX - above)
    {
        return increment <= 0 || !out || tolerance < 0 ? LITRYN_ERROR_INVALID_ARGUMENT
                                                       : LITRYN_ERROR_LIMIT;
    }
    const litryn_layout_unit slack = used < tolerance ? used : tolerance;
    const litryn_layout_unit lowest = origin + used + above - slack;
    litryn_layout_unit line = start;
    if (lowest > start)
    {
        const litryn_layout_unit steps =
            (lowest - start) / increment + ((lowest - start) % increment != 0);
        if (steps > (INT64_MAX - start) / increment)
        {
            return LITRYN_ERROR_LIMIT;
        }
        line = start + steps * increment;
    }
    /* At the region's top the slack is zero, so the line is never above it. */
    *out = line - origin - above;
    return LITRYN_OK;
}
