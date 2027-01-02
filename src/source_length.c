/* The lengths the editor writes (source_length.h). */
#include "source_length.h"
#include "integer_ratio.h"
#include "parser_cursor.h"
#include "publishing.h"
#include "source_form.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result try_result = (expression); \
        if (try_result != LITRYN_OK) \
        { \
            return try_result; \
        } \
    } while (0)

/* Units per inch as a ratio, by LITRYN_PUBLISHING_UNIT_*: in 1, mm 127/5, cm 127/50, pt 72, pc 6.
 */
static const unsigned long long per[][2] = {{1, 1}, {1, 1}, {127, 5}, {127, 50}, {72, 1}, {6, 1}};
static const char *const unit_names[] = {"in", "in", "mm", "cm", "pt", "pc"};

/* Each unit's step in inches: 0.01in, 0.5mm, 0.05cm, 1pt and 0.1pc. */
static const litryn_u64 steps[][2] = {{1, 100}, {1, 100}, {5, 254}, {5, 254}, {1, 72}, {1, 60}};

enum
{
    TYPED_PLACES = 6, /* A person's own decimal, as they wrote it. */
    SHORT_PLACES = 4  /* One the editor writes in the unit the call uses. */
};

static unsigned long long gcd_ull(unsigned long long a, unsigned long long b)
{
    while (b)
    {
        const unsigned long long t = a % b;
        a = b;
        b = t;
    }
    return a;
}

int litryn_form_decimal(char *out, size_t size, const char *prefix, const char *sign,
                        unsigned long long n, unsigned long long d, unsigned unit, unsigned places)
{
    if (!d || unit >= sizeof(unit_names) / sizeof(unit_names[0]))
    {
        return -2;
    }
    unsigned long long a = per[unit][0];
    unsigned long long b = per[unit][1];
    unsigned long long g = gcd_ull(n, b);
    n /= g ? g : 1;
    b /= g ? g : 1;
    g = gcd_ull(a, d);
    a /= g;
    d /= g;
    if ((a && n > ULLONG_MAX / a) || (b && d > ULLONG_MAX / b))
    {
        return -2;
    }
    n *= a;
    d *= b;
    g = gcd_ull(n, d);
    if (g > 1)
    {
        n /= g;
        d /= g;
    }
    if (!d)
    {
        return -2;
    }
    /* d terminates in base ten within `places` digits exactly when scale is a multiple of it. */
    unsigned long long scale = 1;
    unsigned digits = 0;
    while (scale % d && digits < places && scale <= ULLONG_MAX / 10)
    {
        scale *= 10;
        ++digits;
    }
    if (scale % d || n % d > ULLONG_MAX / (scale / d))
    {
        return -2;
    }
    if (!digits)
    {
        return snprintf(out, size, "%s%s%llu%s", prefix, sign, n / d, unit_names[unit]);
    }
    return snprintf(out, size, "%s%s%llu.%0*llu%s", prefix, sign, n / d, (int)digits,
                    n % d * (scale / d), unit_names[unit]);
}

/* `value` as the first decimal it has: of the unit typed in, of its call's own, else of points,
 * millimetres or inches; -2 where it has none. */
static int plain_decimal(char *out, size_t size, litryn_quantity_length value, unsigned typed,
                         unsigned own)
{
    const unsigned order[][2] = {{typed, TYPED_PLACES},
                                 {own, SHORT_PLACES},
                                 {LITRYN_PUBLISHING_UNIT_PT, 4},
                                 {LITRYN_PUBLISHING_UNIT_MM, 3},
                                 {LITRYN_PUBLISHING_UNIT_IN, 9}};
    const char *const sign = value.absolute.negative && value.absolute.numerator ? "-" : "";
    int n = -2;
    for (size_t i = 0; n == -2 && i < sizeof(order) / sizeof(order[0]); ++i)
    {
        n = order[i][0] != LITRYN_PUBLISHING_UNIT_DERIVED
                ? litryn_form_decimal(out, size, "", sign, value.absolute.numerator,
                                      value.absolute.denominator, order[i][0], order[i][1])
                : -2;
    }
    return n;
}

litryn_result litryn_form_length(char *out, size_t size, litryn_quantity_length value,
                                 unsigned typed, unsigned own)
{
    const litryn_quantity_rational at = value.absolute;
    if (value.em.numerator || !at.denominator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    int n = plain_decimal(out, size, value, typed, own);
    if (n == -2)
    {
        n = snprintf(out, size, "%s%lluin / %llu", at.negative && at.numerator ? "-" : "",
                     (unsigned long long)at.numerator, (unsigned long long)at.denominator);
    }
    return n < 0 || (size_t)n >= size ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}

/* The unit of the first length written in `at` with one of its own, else DERIVED. */
static unsigned first_unit(const litryn_source *source, litryn_u64 revision,
                           litryn_authored_origin at)
{
    litryn_parser_cursor c;
    const size_t end = at.start + at.length;
    if (at.source_entry || !at.length ||
        litryn_parser_cursor_init(source, revision, &c) != LITRYN_OK ||
        litryn_parser_cursor_seek(&c, at.start) != LITRYN_OK)
    {
        return LITRYN_PUBLISHING_UNIT_DERIVED;
    }
    c.code = true;
    c.length = end < c.length ? end : c.length;
    while (c.position < c.length)
    {
        if (litryn_form_pass(&c))
        {
            continue;
        }
        size_t digits = 0;
        for (int byte = litryn_parser_peek(&c, 0); (byte >= '0' && byte <= '9') || byte == '.';
             byte = litryn_parser_peek(&c, ++digits))
        {
        }
        for (unsigned unit = LITRYN_PUBLISHING_UNIT_IN;
             digits && unit < LITRYN_PUBLISHING_UNIT_COUNT; ++unit)
        {
            const int after = litryn_parser_peek(&c, digits + 2);
            if (litryn_parser_peek(&c, digits) == unit_names[unit][0] &&
                litryn_parser_peek(&c, digits + 1) == unit_names[unit][1] &&
                !litryn_parser_name_continues(after, litryn_parser_peek(&c, digits + 3)))
            {
                return unit;
            }
        }
        litryn_parser_advance(&c, digits ? digits : 1);
    }
    return LITRYN_PUBLISHING_UNIT_DERIVED;
}

litryn_result litryn_form_share(char *out, size_t size, litryn_quantity_rational share,
                                litryn_quantity_length before, litryn_quantity_length width)
{
    litryn_quantity_outcome outcome;
    litryn_quantity now;
    litryn_result r = litryn_quantity_binary(
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = width},
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = before},
        LITRYN_AUTHORED_OPERATOR_DIVIDE, &outcome, &now);
    if (r == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED)
    {
        r = litryn_quantity_binary(
            (litryn_quantity){.kind = LITRYN_QUANTITY_RATIO, .as.ratio = share}, now,
            LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &now);
    }
    litryn_u64 percent = 0;
    litryn_u64 rest = 0;
    if (r == LITRYN_OK)
    {
        r = outcome == LITRYN_QUANTITY_EVALUATED
                ? litryn_integer_product_ratio(now.as.ratio.numerator, 100,
                                               now.as.ratio.denominator, &percent, &rest)
                : LITRYN_ERROR_LIMIT;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    percent += rest >= now.as.ratio.denominator - rest;
    percent = percent < 1 ? 1 : percent > 100 ? 100 : percent;
    (void)snprintf(out, size, "%u%%", (unsigned)percent);
    return LITRYN_OK;
}

unsigned litryn_form_unit(const litryn_source *source, litryn_u64 revision,
                          litryn_authored_origin value, litryn_authored_origin list)
{
    return litryn_form_unit_or(source, revision, value, list, LITRYN_PUBLISHING_UNIT_PT);
}

unsigned litryn_form_unit_or(const litryn_source *source, litryn_u64 revision,
                             litryn_authored_origin value, litryn_authored_origin list,
                             unsigned otherwise)
{
    unsigned unit = first_unit(source, revision, value);
    unit = unit != LITRYN_PUBLISHING_UNIT_DERIVED ? unit : first_unit(source, revision, list);
    return unit != LITRYN_PUBLISHING_UNIT_DERIVED ? unit : otherwise;
}

unsigned litryn_form_new_unit(litryn_form_given given)
{
    /* The page rulers show millimetres, even when the paper itself was given in inches. */
    return given == LITRYN_FORM_DRAGGED ? LITRYN_PUBLISHING_UNIT_MM : LITRYN_PUBLISHING_UNIT_PT;
}

/* `count` of `parts` parts of a step of `unit`, a negative number of them where asked. */
static litryn_result parted(unsigned unit, litryn_u64 count, unsigned parts, bool negative,
                            litryn_quantity_length *out)
{
    if (count > UINT64_MAX / steps[unit][0])
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_quantity value;
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_scalar(count * steps[unit][0], steps[unit][1] * parts, negative && count,
                               &outcome, &value));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_quantity_length){.absolute = value.as.scalar, .em = {0, 1, false}};
    return LITRYN_OK;
}

static litryn_result stepped(unsigned unit, litryn_u64 count, bool negative,
                             litryn_quantity_length *out)
{
    return parted(unit, count, 1, negative, out);
}

/* The whole steps of `unit` in `value`, by size alone, and what is left of one: `rest` of `whole`.
 */
static litryn_result in_steps(unsigned unit, litryn_quantity_length value, litryn_u64 *count,
                              litryn_u64 *rest, litryn_u64 *whole)
{
    const litryn_u64 d = value.absolute.denominator;
    if (!d || d > UINT64_MAX / steps[unit][0])
    {
        return LITRYN_ERROR_LIMIT;
    }
    *whole = d * steps[unit][0];
    return litryn_integer_product_ratio(value.absolute.numerator, steps[unit][1], *whole, count,
                                        rest);
}

/* The steps of `unit` nearest `value`, by size alone, a half counting whole. */
static litryn_result nearest(unsigned unit, litryn_quantity_length value, litryn_u64 *count)
{
    litryn_u64 rest = 0;
    litryn_u64 whole = 0;
    TRY(in_steps(unit, value, count, &rest, &whole));
    *count += rest >= whole - rest && *count < UINT64_MAX;
    return LITRYN_OK;
}

litryn_result litryn_form_steps(unsigned unit, litryn_u64 count, litryn_quantity_length *out)
{
    return stepped(unit, count, false, out);
}

litryn_result litryn_form_step_count(unsigned unit, litryn_quantity_length value, bool up,
                                     litryn_u64 *count)
{
    litryn_u64 rest = 0;
    litryn_u64 whole = 0;
    TRY(in_steps(unit, value, count, &rest, &whole));
    *count += up && rest && *count < UINT64_MAX;
    return LITRYN_OK;
}

/* a + b, or a - b. */
static litryn_result summed(litryn_quantity_length a, litryn_quantity_length b, bool less,
                            litryn_quantity_length *out)
{
    litryn_quantity_outcome outcome;
    litryn_quantity sum;
    TRY(litryn_quantity_binary(
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
        less ? LITRYN_AUTHORED_OPERATOR_SUBTRACT : LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = sum.as.length;
    return LITRYN_OK;
}

/* Whether `value` is a decimal of `unit` with at most `places` digits after its point. */
static bool is_decimal(litryn_quantity_length value, unsigned unit, unsigned places)
{
    char text[64];
    return litryn_form_decimal(text, sizeof(text), "", "", value.absolute.numerator,
                               value.absolute.denominator, unit, places) >= 0;
}

bool litryn_form_fits(litryn_quantity_length value, unsigned unit)
{
    return is_decimal(value, unit, TYPED_PLACES);
}

litryn_result litryn_form_cover(unsigned unit, litryn_quantity_length *value)
{
    enum
    {
        PARTS = 10
    };

    char text[64];
    if (!value->absolute.denominator || value->em.numerator || value->absolute.negative ||
        plain_decimal(text, sizeof(text), *value, LITRYN_PUBLISHING_UNIT_DERIVED, unit) != -2)
    {
        return LITRYN_OK;
    }
    litryn_u64 count = 0;
    litryn_u64 rest = 0;
    if (value->absolute.denominator > UINT64_MAX / steps[unit][0] ||
        litryn_integer_product_ratio(value->absolute.numerator, steps[unit][1] * PARTS,
                                     value->absolute.denominator * steps[unit][0], &count,
                                     &rest) != LITRYN_OK)
    {
        return LITRYN_OK; /* Past counting: its quotient holds it. */
    }
    return parted(unit, count + (rest != 0), PARTS, false, value);
}

litryn_result litryn_form_settle(litryn_form_given given, unsigned unit,
                                 const litryn_quantity_length *before, bool positive,
                                 litryn_quantity_length *value)
{
    if (given == LITRYN_FORM_EXACT || (before && litryn_quantity_length_same(*before, *value)))
    {
        return LITRYN_OK;
    }
    if (given >= LITRYN_FORM_GIVEN_COUNT || unit == LITRYN_PUBLISHING_UNIT_DERIVED ||
        unit >= LITRYN_PUBLISHING_UNIT_COUNT || value->em.numerator ||
        (before && before->em.numerator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity_length written = *value;
    litryn_quantity_length change = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_u64 count = 0;
    if (before)
    {
        TRY(summed(*value, *before, true, &change));
        TRY(nearest(unit, change, &count));
        if (!count && given == LITRYN_FORM_DRAGGED)
        {
            *value = *before;
            return LITRYN_OK;
        }
        if (given == LITRYN_FORM_NUDGED)
        {
            TRY(stepped(unit, count ? count : 1, change.absolute.negative, &change));
            TRY(summed(*before, change, false, &written));
        }
    }
    if (given != LITRYN_FORM_NUDGED || !before || !is_decimal(written, unit, TYPED_PLACES))
    {
        TRY(nearest(unit, written, &count));
        TRY(stepped(unit, count, written.absolute.negative, &written));
    }
    if (given == LITRYN_FORM_REACHED && before)
    {
        litryn_quantity_length left;
        TRY(summed(*value, written, true, &left));
        if (left.absolute.numerator && left.absolute.negative == change.absolute.negative)
        {
            TRY(stepped(unit, 1, change.absolute.negative, &left));
            TRY(summed(written, left, false, &written));
        }
    }
    if (positive && (written.absolute.negative || !written.absolute.numerator))
    {
        TRY(stepped(unit, 1, false, &written));
    }
    *value = written;
    return LITRYN_OK;
}

/* One side of the box, `k` its start and k + 2 its size. */
static litryn_result settle_side(const litryn_form_box *how, size_t k,
                                 litryn_quantity_length box[4])
{
    const litryn_form_given given = how->given;
    const litryn_quantity_length *const from = how->before[k];
    const litryn_quantity_length *const had = how->before[k + 2];
    const unsigned unit = how->units[k + 2];
    const bool positive = !how->run;
    litryn_quantity_length *const at = &box[k];
    litryn_quantity_length *const size = &box[k + 2];
    if (unit == LITRYN_PUBLISHING_UNIT_DERIVED || (had && litryn_quantity_length_same(*had, *size)))
    {
        return litryn_form_settle(given, how->units[k], from, false, at);
    }
    if (from && litryn_quantity_length_same(*from, *at))
    {
        return litryn_form_settle(given, unit, had, positive, size);
    }
    litryn_quantity_length end;
    litryn_quantity_length ended = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    TRY(summed(*at, *size, false, &end));
    if (from && had)
    {
        TRY(summed(*from, *had, false, &ended));
    }
    litryn_quantity_length kept = *size;
    if (!from || !had)
    {
        /* Made anew: both its edges where they were pointed at. */
        TRY(litryn_form_settle(given, how->units[k], from, false, at));
        TRY(litryn_form_settle(given, unit, NULL, false, &end));
        TRY(summed(end, *at, true, &kept));
    }
    else if (litryn_quantity_length_same(end, ended) || litryn_quantity_length_same(end, *from))
    {
        /* Its far edge stands, or the change went through it to end at its near one. */
        TRY(litryn_form_settle(given, how->units[k], from, false, at));
        TRY(summed(end, *at, true, &kept));
    }
    else
    {
        litryn_quantity_length grown;
        litryn_quantity_length moved;
        TRY(summed(end, ended, true, &grown));
        TRY(summed(*from, *at, true, &moved));
        const bool centred = litryn_quantity_length_same(grown, moved);
        const bool through = litryn_quantity_length_same(*at, ended) &&
                             is_decimal(ended, how->units[k], TYPED_PLACES);
        TRY(through ? LITRYN_OK : litryn_form_settle(given, how->units[k], from, false, at));
        if (centred)
        {
            /* About its centre: as far out on each side as its start went. */
            TRY(summed(*from, *at, true, &moved));
            TRY(summed(moved, moved, false, &moved));
            TRY(summed(*had, moved, false, &kept));
        }
        else
        {
            TRY(litryn_form_settle(LITRYN_FORM_DRAGGED, unit, NULL, positive, &kept));
        }
    }
    if (!is_decimal(kept, unit, SHORT_PLACES) ||
        (positive && (kept.absolute.negative || !kept.absolute.numerator)))
    {
        TRY(litryn_form_settle(LITRYN_FORM_DRAGGED, unit, NULL, positive, &kept));
    }
    *size = kept;
    return LITRYN_OK;
}

litryn_result litryn_form_settle_box(const litryn_form_box *how, litryn_quantity_length box[4])
{
    litryn_quantity_length written[4];
    memcpy(written, box, sizeof(written));
    for (size_t k = 0; k < 2 && how->given != LITRYN_FORM_EXACT; ++k)
    {
        TRY(settle_side(how, k, written));
    }
    memcpy(box, written, sizeof(written));
    return LITRYN_OK;
}
