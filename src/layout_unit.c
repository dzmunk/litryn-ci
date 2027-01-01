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

litryn_result litryn_layout_exact(litryn_quantity left, litryn_quantity right,
                                  litryn_authored_operator op, litryn_quantity *out)
{
    litryn_quantity_outcome outcome;
    litryn_result result = litryn_quantity_binary(left, right, op, &outcome, out);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (outcome == LITRYN_QUANTITY_OVERFLOW)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return outcome == LITRYN_QUANTITY_EVALUATED ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_layout_coordinate(litryn_quantity q, litryn_layout_unit *out)
{
    if (q.kind != LITRYN_QUANTITY_LENGTH || !litryn_quantity_is_valid(q) ||
        q.as.length.em.numerator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool negative = q.as.length.absolute.negative;
    q.as.length.absolute.negative = false;
    litryn_layout_unit value;
    if (!q.as.length.absolute.numerator)
    {
        *out = 0;
        return LITRYN_OK;
    }
    litryn_result result = litryn_layout_from_length(q.as.length, &value);
    if (result == LITRYN_OK)
    {
        *out = negative ? -value : value;
    }
    return result;
}

litryn_result litryn_layout_endpoints(const litryn_quantity_length lengths[4], bool line,
                                      litryn_layout_unit out[4])
{
    litryn_layout_unit positions[4];
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_quantity start = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = lengths[i]};
        const litryn_quantity second = {.kind = LITRYN_QUANTITY_LENGTH,
                                        .as.length = lengths[i + 2]};
        if (!litryn_quantity_is_valid(second) || second.as.length.em.numerator ||
            (!line && (second.as.length.absolute.negative || !second.as.length.absolute.numerator)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_quantity end;
        litryn_result r = litryn_layout_exact(start, second, LITRYN_AUTHORED_OPERATOR_ADD, &end);
        if (r == LITRYN_OK)
        {
            r = litryn_layout_coordinate(start, &positions[i]);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_layout_coordinate(end, &positions[i + 2]);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    for (size_t i = 0; i < 4; ++i)
    {
        out[i] = positions[i];
    }
    return LITRYN_OK;
}

litryn_result litryn_layout_from_span(litryn_quantity_length start, litryn_quantity_length end,
                                      litryn_layout_unit *advance)
{
    if (advance == NULL)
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
    *advance = z - a;
    return LITRYN_OK;
}

/* A baseline shift of `shift` times `size` (a prose script's, litryn_typesetting_key.shift),
 * positive up: the exact product materialized once, its sign kept; zero for a zero shift. */
static litryn_result litryn_layout_shift(litryn_quantity_length size,
                                         litryn_quantity_rational shift, litryn_layout_unit *out)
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

/* A `baseline-shift` (LANGUAGE §6) of `shift` in text of `size`, positive up: its absolute part
 * plus its em part times size, the exact sum materialized once, its sign kept; zero for none. */
static litryn_result litryn_layout_baseline_shift(litryn_quantity_length size,
                                                  litryn_quantity_length shift,
                                                  litryn_layout_unit *out)
{
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (shift.absolute.numerator == 0 && shift.em.numerator == 0)
    {
        *out = 0;
        return LITRYN_OK;
    }
    litryn_quantity sum = {.kind = LITRYN_QUANTITY_LENGTH,
                           .as.length = {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_EVALUATED;
    litryn_result status = LITRYN_OK;
    if (shift.em.numerator != 0)
    {
        litryn_quantity ratio;
        status = litryn_quantity_scalar(shift.em.numerator, shift.em.denominator, shift.em.negative,
                                        &outcome, &ratio);
        if (status == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED)
        {
            status = litryn_quantity_binary(
                (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = size}, ratio,
                LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &sum);
        }
    }
    if (status == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED && shift.absolute.numerator)
    {
        const litryn_quantity absolute = {
            .kind = LITRYN_QUANTITY_LENGTH,
            .as.length = {.absolute = shift.absolute, .em = {0, 1, false}}};
        status =
            litryn_quantity_binary(sum, absolute, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (outcome != LITRYN_QUANTITY_EVALUATED || sum.kind != LITRYN_QUANTITY_LENGTH ||
        sum.as.length.em.numerator != 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (sum.as.length.absolute.numerator == 0)
    {
        *out = 0;
        return LITRYN_OK;
    }
    const bool negative = sum.as.length.absolute.negative;
    sum.as.length.absolute.negative = false;
    litryn_layout_unit magnitude;
    status = litryn_layout_from_length(sum.as.length, &magnitude);
    if (status == LITRYN_OK)
    {
        *out = negative ? -magnitude : magnitude;
    }
    return status;
}

litryn_result litryn_layout_raise(litryn_quantity_length size, litryn_quantity_rational shift,
                                  litryn_quantity_length baseline_shift, litryn_layout_unit *out)
{
    litryn_layout_unit script;
    litryn_layout_unit moved;
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_layout_shift(size, shift, &script);
    if (status == LITRYN_OK)
    {
        status = litryn_layout_baseline_shift(size, baseline_shift, &moved);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if ((moved > 0 && script > INT64_MAX - moved) || (moved < 0 && script < INT64_MIN - moved))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = script + moved;
    return LITRYN_OK;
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

litryn_quantity_length litryn_layout_length(litryn_layout_unit value)
{
    litryn_u64 numerator = (litryn_u64)value;
    litryn_u64 denominator = (litryn_u64)LITRYN_LAYOUT_ONE_INCH;
    while (numerator && !(numerator & 1u) && denominator > 1)
    {
        numerator >>= 1;
        denominator >>= 1;
    }
    return (litryn_quantity_length){.absolute = {numerator, numerator ? denominator : 1, false},
                                    .em = {0, 1, false}};
}

litryn_result litryn_layout_leading(litryn_quantity_length leading, litryn_quantity_length size,
                                    litryn_layout_unit *above, litryn_layout_unit *below)
{
    if (!above || !below)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (leading.em.numerator)
    {
        litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
        const litryn_result s = litryn_quantity_resolve_em(leading, size, &outcome, &leading);
        if (s != LITRYN_OK || outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return s != LITRYN_OK ? s : LITRYN_ERROR_LIMIT;
        }
    }
    if (!leading.absolute.numerator || leading.absolute.negative)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_layout_unit height;
    litryn_layout_unit part;
    litryn_result s = litryn_layout_from_length(leading, &height);
    s = s == LITRYN_OK ? litryn_layout_scale_ratio(height, 10, 13, &part) : s;
    if (s == LITRYN_OK)
    {
        *above = part;
        *below = height - part;
    }
    return s;
}

litryn_result litryn_layout_share(litryn_quantity_rational share, litryn_layout_unit measure,
                                  const litryn_quantity_length natural[2],
                                  litryn_quantity_length size[2])
{
    size[0] = natural[0];
    size[1] = natural[1];
    if (!share.denominator || measure <= 0)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit was[2] = {0, 0};
    litryn_layout_unit now[2] = {0, 0};
    litryn_result s = litryn_layout_from_length(natural[0], &was[0]);
    s = s == LITRYN_OK ? litryn_layout_from_length(natural[1], &was[1]) : s;
    s = s == LITRYN_OK && was[0] <= 0 ? LITRYN_ERROR_LIMIT : s;
    s = s == LITRYN_OK
            ? litryn_layout_scale_ratio(measure, share.numerator, share.denominator, &now[0])
            : s;
    now[0] = now[0] > 0 ? now[0] : 1;
    s = s == LITRYN_OK
            ? litryn_layout_scale_ratio(was[1], (litryn_u64)now[0], (litryn_u64)was[0], &now[1])
            : s;
    if (s == LITRYN_OK)
    {
        size[0] = litryn_layout_length(now[0]);
        size[1] = litryn_layout_length(now[1] > 0 ? now[1] : 1);
    }
    return s;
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
