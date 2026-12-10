#include "color_value.h"
#include "authored_value.h"
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

bool litryn_color_builtin(const char *name, litryn_u32 *rgb, litryn_ink *ink)
{
    /* black is K100; white and paper no ink; registration every ink. */
    static const struct
    {
        const char *name;
        litryn_u32 rgb;
        litryn_ink ink;
    } builtins[] = {
        {"black",
         0x000000u,
         {.space = LITRYN_INK_CMYK, .flags = LITRYN_INK_BLACK, .value = {0, 0, 0, LITRYN_INK_ONE}}},
        {"white", 0xffffffu, {.space = LITRYN_INK_CMYK, .flags = LITRYN_INK_BLANK}},
        {"paper", 0xffffffu, {.space = LITRYN_INK_CMYK, .flags = LITRYN_INK_BLANK}},
        {"registration", 0, {.space = LITRYN_INK_REGISTRATION, .value = {LITRYN_INK_ONE}}}};

    for (size_t i = 0; i < sizeof(builtins) / sizeof(*builtins); ++i)
    {
        if (!strcmp(name, builtins[i].name))
        {
            if (rgb)
            {
                *rgb = builtins[i].rgb;
            }
            if (ink)
            {
                *ink = builtins[i].ink;
            }
            return true;
        }
    }
    return false;
}

/* One unqualified name's bytes, NUL-terminated; empty when it does not fit or is qualified. */
static litryn_result name_text(const litryn_authored_result *authored, const litryn_source *source,
                               litryn_source_id id, litryn_authored_handle h, char out[64])
{
    out[0] = 0;
    litryn_authored_name name;
    size_t segments = 0;
    litryn_authored_origin origin;
    TRY(litryn_authored_result_name(authored, h, &name));
    TRY(litryn_authored_result_name_segment_count(authored, name, &segments));
    if (segments != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment(authored, name, 0, &origin));
    if (origin.length >= 64)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(authored, &origin, id, source, out));
    out[origin.length] = 0;
    return LITRYN_OK;
}

typedef struct reader
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *authored;
    const litryn_color_names *colors;
    const litryn_quantity_names *numbers;
    litryn_flow_budget *budget;
} reader;

/* A whole number 0-255, or a fraction 0%-100% as a share of 255 (`*share` set). */
static litryn_result number_of(const reader *r, litryn_authored_handle h, bool ratio,
                               litryn_u64 *numerator, litryn_u64 *denominator, bool *valid)
{
    *valid = false;
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate_named(r->allocator, r->source, r->id, r->authored, h, r->numbers,
                                       r->budget, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_OK;
    }
    const litryn_quantity_rational v = ratio ? q.value.as.ratio : q.value.as.scalar;
    if ((ratio ? q.value.kind != LITRYN_QUANTITY_RATIO : q.value.kind != LITRYN_QUANTITY_SCALAR) ||
        v.negative || !v.denominator)
    {
        return LITRYN_OK;
    }
    if (ratio ? v.numerator > v.denominator : v.denominator != 1 || v.numerator > 255)
    {
        return LITRYN_OK;
    }
    *numerator = v.numerator;
    *denominator = v.denominator;
    *valid = true;
    return LITRYN_OK;
}

/* `value` (at most 2 * LITRYN_INK_ONE) times numerator / denominator (at most one), exactly,
 * rounded once to the nearest whole, halves up: long division a bit of `value` at a time keeps
 * every intermediate below the denominator, so any exact amount is admitted. False for none. */
static bool scaled(litryn_u64 value, litryn_u64 numerator, litryn_u64 denominator, litryn_u64 *out)
{
    if (!denominator || numerator > denominator || value > 2u * LITRYN_INK_ONE)
    {
        return false;
    }
    const litryn_u64 rest = numerator % denominator;
    litryn_u64 quotient = numerator / denominator ? value : 0, part = 0, remainder = 0;
    for (int bit = 15; bit >= 0; --bit)
    {
        part <<= 1;
        if (remainder >= denominator - remainder)
        {
            remainder -= denominator - remainder;
            ++part;
        }
        else
        {
            remainder += remainder;
        }
        if ((value >> bit) & 1u)
        {
            if (remainder >= denominator - rest)
            {
                remainder -= denominator - rest;
                ++part;
            }
            else
            {
                remainder += rest;
            }
        }
    }
    *out = quotient + part + (remainder >= denominator - remainder);
    return true;
}

static litryn_u64 gcd(litryn_u64 a, litryn_u64 b)
{
    while (b)
    {
        const litryn_u64 t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* A rational as a whole number of 1/`unit`ths, when it is one exactly. */
static bool exact_units(litryn_quantity_rational v, litryn_u64 unit, litryn_u64 *out)
{
    const litryn_u64 common = v.denominator ? gcd(v.numerator, v.denominator) : 0;
    if (!common || unit % (v.denominator / common))
    {
        return false;
    }
    const litryn_u64 numerator = v.numerator / common, step = unit / (v.denominator / common);
    if (numerator > UINT64_MAX / step)
    {
        return false;
    }
    *out = numerator * step;
    return true;
}

/* A share from 0% to 100% as authored: a whole number of hundredths of a percent; a finer share
 * refuses rather than rounds. */
static litryn_result share_of(const reader *r, litryn_authored_handle h, litryn_u16 *out,
                              bool *valid)
{
    *valid = false;
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate_named(r->allocator, r->source, r->id, r->authored, h, r->numbers,
                                       r->budget, &q));
    const litryn_quantity_rational v = q.value.as.ratio;
    litryn_u64 units = 0;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_RATIO ||
        v.negative || !exact_units(v, LITRYN_INK_ONE, &units) || units > LITRYN_INK_ONE)
    {
        return LITRYN_OK;
    }
    *out = (litryn_u16)units;
    *valid = true;
    return LITRYN_OK;
}

/* A Lab coordinate as authored, a plain number from `low` to `high` in whole hundredths; a finer
 * one refuses rather than rounds. */
static litryn_result lab_of(const reader *r, litryn_authored_handle h, litryn_i64 low,
                            litryn_i64 high, litryn_i64 *out, bool *valid)
{
    *valid = false;
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate_named(r->allocator, r->source, r->id, r->authored, h, r->numbers,
                                       r->budget, &q));
    const litryn_quantity_rational v = q.value.as.scalar;
    litryn_u64 hundredths = 0;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
        !exact_units(v, 100, &hundredths) ||
        hundredths > (litryn_u64)(v.negative ? -low : high) * 100u)
    {
        return LITRYN_OK;
    }
    *out = v.negative ? -(litryn_i64)hundredths : (litryn_i64)hundredths;
    *valid = true;
    return LITRYN_OK;
}

static litryn_result evaluate(const reader *r, litryn_authored_handle value, unsigned depth,
                              litryn_color_evaluation *out);

/* Matches a record's keys to `names` (count of them): slot[i] is key i's name's index. */
static bool keys_are(char keys[][64], size_t count, const char *const *names, size_t slot[])
{
    unsigned seen = 0;
    for (size_t i = 0; i < count; ++i)
    {
        size_t k = 0;
        while (k < count && strcmp(keys[i], names[k]))
        {
            ++k;
        }
        if (k == count || (seen & (1u << k)))
        {
            return false;
        }
        seen |= 1u << k;
        slot[i] = k;
    }
    return true;
}

static litryn_result spot_record(const reader *r, litryn_authored_handle record,
                                 litryn_authored_handle name, litryn_authored_handle fallback,
                                 unsigned depth, litryn_spot_ink *ink, litryn_color_evaluation *out)
{
    *ink = (litryn_spot_ink){0};
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, name, &n));
    out->outcome = LITRYN_COLOR_INVALID;
    out->at = name;
    if (n.issue_count || n.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        return LITRYN_OK;
    }
    litryn_vector bytes;
    litryn_vector_init(&bytes, r->allocator, 1, 1);
    bool valid = false;
    size_t spelled = 0;
    litryn_result status = litryn_authored_decode_string(r->source, r->id, r->authored, name,
                                                         r->budget, &bytes, &spelled, &valid);
    if (status == LITRYN_OK && valid && bytes.length && bytes.length < LITRYN_INK_NAME_BYTES &&
        !memchr(bytes.data, 0, bytes.length))
    {
        memcpy(ink->name, bytes.data, bytes.length);
        valid = strcmp(ink->name, "All") && strcmp(ink->name, "None");
    }
    else
    {
        valid = false;
    }
    litryn_vector_destroy(&bytes);
    TRY(status);
    if (!valid)
    {
        return LITRYN_OK;
    }
    out->at = record;
    if (!litryn_authored_handle_is_valid(fallback))
    {
        return LITRYN_OK;
    }
    litryn_color_evaluation base = {0};
    TRY(evaluate(r, fallback, depth + 1, &base));
    if (base.outcome != LITRYN_COLOR_EVALUATED || base.ink.space != LITRYN_INK_CMYK)
    {
        out->at = base.outcome == LITRYN_COLOR_INVALID ? base.at : fallback;
        return LITRYN_OK;
    }
    memcpy(ink->fallback, base.ink.value, sizeof(ink->fallback));
    out->outcome = LITRYN_COLOR_EVALUATED;
    return LITRYN_OK;
}

/* `(r:, g:, b:)`, `(gray: p)`, `(c:, m:, y:, k:)`, `(l:, a:, b:)` or a spot's record. */
static litryn_result record(const reader *r, litryn_authored_handle value,
                            const litryn_authored_node_info *n, unsigned depth,
                            litryn_color_evaluation *out)
{
    char keys[4][64];
    litryn_authored_handle values[4];
    if (!n->entry_count || n->entry_count > 4)
    {
        out->outcome = LITRYN_COLOR_NOT_COLOR;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n->entry_count; ++i)
    {
        litryn_authored_entry field, bound;
        TRY(litryn_authored_result_entry(r->authored, value, i, &field));
        TRY(name_text(r->authored, r->source, r->id, field.target, keys[i]));
        TRY(litryn_authored_result_entry(r->authored, field.target, 0, &bound));
        values[i] = bound.target;
    }
    static const char *const rgb_keys[] = {"r", "g", "b"}, *const lab_keys[] = {"l", "a", "b"},
                             *const cmyk_keys[] = {"c", "m", "y", "k"},
                             *const spot_keys[] = {"spot", "fallback"},
                             *const gray_keys[] = {"gray"};
    size_t slot[4] = {0};
    const bool rgb = n->entry_count == 3 && keys_are(keys, 3, rgb_keys, slot);
    const bool lab = !rgb && n->entry_count == 3 && keys_are(keys, 3, lab_keys, slot);
    const bool cmyk = n->entry_count == 4 && keys_are(keys, 4, cmyk_keys, slot);
    const bool gray = n->entry_count == 1 && keys_are(keys, 1, gray_keys, slot);
    /* A spot names its ink first or its fallback first; one without a fallback is no spot. */
    const bool spot = (n->entry_count == 2 && keys_are(keys, 2, spot_keys, slot)) ||
                      (n->entry_count == 1 && !strcmp(keys[0], "spot"));
    if (!rgb && !lab && !cmyk && !gray && !spot)
    {
        out->outcome = LITRYN_COLOR_NOT_COLOR;
        return LITRYN_OK;
    }
    litryn_authored_handle ordered[4];
    for (size_t i = 0; i < n->entry_count; ++i)
    {
        ordered[slot[i]] = values[i];
    }
    out->outcome = LITRYN_COLOR_INVALID;
    out->at = value;
    if (spot)
    {
        litryn_spot_ink ink;
        TRY(spot_record(r, value, ordered[0],
                        n->entry_count == 2 ? ordered[1] : litryn_authored_handle_null(), depth,
                        &ink, out));
        if (out->outcome != LITRYN_COLOR_EVALUATED)
        {
            return LITRYN_OK;
        }
        /* Its ink is the document's of that name, which has this fallback. */
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = value;
        litryn_u32 index = 0;
        litryn_u16 fallback[4];
        bool found = false;
        if (r->colors && r->colors->spot)
        {
            TRY(r->colors->spot(r->colors->user, ink.name, &index, fallback, &found));
        }
        if (!found || memcmp(fallback, ink.fallback, sizeof(fallback)))
        {
            return LITRYN_OK;
        }
        out->ink = (litryn_ink){.space = LITRYN_INK_SPOT, .spot = index, .value = {LITRYN_INK_ONE}};
        out->rgb = litryn_ink_preview(&out->ink, fallback);
        out->outcome = LITRYN_COLOR_EVALUATED;
        return LITRYN_OK;
    }
    if (gray || cmyk)
    {
        litryn_ink ink = {.space = gray ? LITRYN_INK_GRAY : LITRYN_INK_CMYK};
        for (size_t i = 0; i < n->entry_count; ++i)
        {
            bool valid = false;
            TRY(share_of(r, ordered[i], &ink.value[i], &valid));
            if (!valid)
            {
                out->at = ordered[i];
                return LITRYN_OK;
            }
        }
        out->ink = ink;
        out->rgb = litryn_ink_preview(&ink, NULL);
        out->outcome = LITRYN_COLOR_EVALUATED;
        return LITRYN_OK;
    }
    if (lab)
    {
        litryn_ink ink = {.space = LITRYN_INK_LAB};
        static const litryn_i64 low[] = {0, -128, -128}, high[] = {100, 127, 127};
        for (size_t i = 0; i < 3; ++i)
        {
            litryn_i64 v = 0;
            bool valid = false;
            TRY(lab_of(r, ordered[i], low[i], high[i], &v, &valid));
            if (!valid)
            {
                out->at = ordered[i];
                return LITRYN_OK;
            }
            ink.value[i] = (litryn_u16)(i ? v + LITRYN_INK_LAB_OFFSET : v);
        }
        out->ink = ink;
        out->rgb = litryn_ink_preview(&ink, NULL);
        out->outcome = LITRYN_COLOR_EVALUATED;
        return LITRYN_OK;
    }
    litryn_u32 channels = 0;
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_u64 numerator = 0, denominator = 1;
        bool valid = false;
        TRY(number_of(r, ordered[i], false, &numerator, &denominator, &valid));
        if (!valid)
        {
            out->at = ordered[i];
            return LITRYN_OK;
        }
        channels |= (litryn_u32)numerator << (16 - 8 * i);
    }
    out->rgb = channels;
    out->literal = true;
    out->outcome = LITRYN_COLOR_EVALUATED;
    return LITRYN_OK;
}

/* That share of an ink, its flags gone: each channel of grey and CMYK, a spot's or registration's
 * tint, towards white in Lab. False past the arithmetic's reach. */
static bool tinted(litryn_ink *ink, litryn_u64 numerator, litryn_u64 denominator)
{
    litryn_u64 kept = 0;
    ink->flags = 0;
    switch (ink->space)
    {
        case LITRYN_INK_LAB:
            if (!scaled(LITRYN_INK_ONE - ink->value[0], numerator, denominator, &kept))
            {
                return false;
            }
            ink->value[0] = (litryn_u16)(LITRYN_INK_ONE - kept);
            for (size_t i = 1; i < 3; ++i)
            {
                const bool negative = ink->value[i] < LITRYN_INK_LAB_OFFSET;
                const litryn_u64 magnitude =
                    negative ? LITRYN_INK_LAB_OFFSET - ink->value[i]
                             : (litryn_u64)ink->value[i] - LITRYN_INK_LAB_OFFSET;
                if (!scaled(magnitude, numerator, denominator, &kept))
                {
                    return false;
                }
                ink->value[i] = (litryn_u16)(negative ? LITRYN_INK_LAB_OFFSET - kept
                                                      : LITRYN_INK_LAB_OFFSET + kept);
            }
            return true;
        case LITRYN_INK_CMYK:
            for (size_t i = 1; i < 4; ++i)
            {
                if (!scaled(ink->value[i], numerator, denominator, &kept))
                {
                    return false;
                }
                ink->value[i] = (litryn_u16)kept;
            }
            /* The first channel, as grey's, spot's and registration's one. */
            /* fall through */
        default:
            if (!scaled(ink->value[0], numerator, denominator, &kept))
            {
                return false;
            }
            ink->value[0] = (litryn_u16)kept;
            return true;
    }
}

/* `\tint(colour, amount: p)`: that share of the colour's ink. */
static litryn_result tint(const reader *r, litryn_authored_handle value,
                          const litryn_authored_node_info *n, unsigned depth,
                          litryn_color_evaluation *out)
{
    litryn_authored_handle color = litryn_authored_handle_null(),
                           amount = litryn_authored_handle_null();
    for (size_t i = 0; i < n->entry_count; ++i)
    {
        litryn_authored_entry e, bound;
        litryn_authored_node_info a;
        TRY(litryn_authored_result_entry(r->authored, value, i, &e));
        TRY(litryn_authored_result_node(r->authored, e.target, &a));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || a.entry_count != 1)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = e.target;
            return LITRYN_OK;
        }
        TRY(litryn_authored_result_entry(r->authored, e.target, 0, &bound));
        char key[64] = {0};
        if (a.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name_text(r->authored, r->source, r->id, e.target, key));
        }
        if (a.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && i == 0)
        {
            color = bound.target;
        }
        else if (!strcmp(key, "amount") && !litryn_authored_handle_is_valid(amount))
        {
            amount = bound.target;
        }
        else
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = e.target;
            return LITRYN_OK;
        }
    }
    if (!litryn_authored_handle_is_valid(color) || !litryn_authored_handle_is_valid(amount))
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = value;
        return LITRYN_OK;
    }
    litryn_color_evaluation base = {0};
    TRY(evaluate(r, color, depth + 1, &base));
    if (base.outcome != LITRYN_COLOR_EVALUATED)
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = base.outcome == LITRYN_COLOR_INVALID ? base.at : color;
        return LITRYN_OK;
    }
    litryn_u64 numerator = 0, denominator = 1;
    bool valid = false;
    TRY(number_of(r, amount, true, &numerator, &denominator, &valid));
    litryn_ink ink = base.ink;
    if (!valid || (ink.space != LITRYN_INK_RGB && !tinted(&ink, numerator, denominator)))
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = amount;
        return LITRYN_OK;
    }
    out->ink = ink;
    if (ink.space == LITRYN_INK_SPOT)
    {
        /* Its preview is its fallback's at the new tint. */
        litryn_u32 index = ink.spot;
        litryn_u16 fallback[4] = {0};
        bool found = false;
        if (r->colors && r->colors->spot)
        {
            TRY(r->colors->spot(r->colors->user, NULL, &index, fallback, &found));
        }
        if (!found)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = color;
            return LITRYN_OK;
        }
        out->rgb = litryn_ink_preview(&ink, fallback);
    }
    else if (ink.space != LITRYN_INK_RGB)
    {
        out->rgb = litryn_ink_preview(&ink, NULL);
    }
    else
    {
        litryn_u32 rgb = 0;
        for (unsigned shift = 0; shift <= 16; shift += 8)
        {
            litryn_u64 kept = 0;
            (void)scaled(255u - ((base.rgb >> shift) & 0xffu), numerator, denominator, &kept);
            rgb |= (litryn_u32)(255u - kept) << shift;
        }
        out->rgb = rgb;
    }
    out->outcome = LITRYN_COLOR_EVALUATED;
    return LITRYN_OK;
}

static litryn_result evaluate(const reader *r, litryn_authored_handle value, unsigned depth,
                              litryn_color_evaluation *out)
{
    *out = (litryn_color_evaluation){.outcome = LITRYN_COLOR_NOT_COLOR, .at = value};
    if (depth > 8)
    {
        out->outcome = LITRYN_COLOR_INVALID;
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, value, &n));
    if (n.issue_count)
    {
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_RECORD)
    {
        return record(r, value, &n, depth, out);
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        if (r->colors)
        {
            bool found = false;
            TRY(r->colors->resolve(r->colors->user, value, &out->rgb, &out->ink, &found));
            if (found)
            {
                out->outcome = LITRYN_COLOR_EVALUATED;
                return LITRYN_OK;
            }
        }
        char name[64];
        TRY(name_text(r->authored, r->source, r->id, value, name));
        if (litryn_color_builtin(name, &out->rgb, &out->ink))
        {
            out->outcome = LITRYN_COLOR_EVALUATED;
        }
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        char name[64];
        TRY(name_text(r->authored, r->source, r->id, value, name));
        if (!strcmp(name, "tint"))
        {
            return tint(r, value, &n, depth, out);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_color_evaluate(litryn_allocator allocator, const litryn_source *source,
                                    litryn_source_id id, const litryn_authored_result *authored,
                                    litryn_authored_handle value, const litryn_color_names *colors,
                                    const litryn_quantity_names *numbers,
                                    litryn_flow_budget *budget, litryn_color_evaluation *out)
{
    if (!source || !authored || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const reader r = {.allocator = allocator,
                      .source = source,
                      .id = id,
                      .authored = authored,
                      .colors = colors,
                      .numbers = numbers,
                      .budget = budget};
    return evaluate(&r, value, 0, out);
}

litryn_result litryn_spot_evaluate(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   litryn_authored_handle value, const litryn_color_names *colors,
                                   const litryn_quantity_names *numbers, litryn_flow_budget *budget,
                                   litryn_spot_ink *ink, litryn_color_evaluation *out)
{
    if (!source || !authored || !ink || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_color_evaluation){.outcome = LITRYN_COLOR_NOT_COLOR, .at = value};
    *ink = (litryn_spot_ink){0};
    const reader r = {.allocator = allocator,
                      .source = source,
                      .id = id,
                      .authored = authored,
                      .colors = colors,
                      .numbers = numbers,
                      .budget = budget};
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, value, &n));
    if (n.issue_count || n.kind != LITRYN_AUTHORED_RECORD || !n.entry_count || n.entry_count > 2)
    {
        return LITRYN_OK;
    }
    char keys[2][64];
    litryn_authored_handle values[2];
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry field, bound;
        TRY(litryn_authored_result_entry(authored, value, i, &field));
        TRY(name_text(authored, source, id, field.target, keys[i]));
        TRY(litryn_authored_result_entry(authored, field.target, 0, &bound));
        values[i] = bound.target;
    }
    static const char *const spot_keys[] = {"spot", "fallback"};
    size_t slot[2] = {0};
    if (!(n.entry_count == 2 ? keys_are(keys, 2, spot_keys, slot) : !strcmp(keys[0], "spot")))
    {
        return LITRYN_OK;
    }
    litryn_authored_handle ordered[2] = {values[0], litryn_authored_handle_null()};
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        ordered[slot[i]] = values[i];
    }
    return spot_record(&r, value, ordered[0], ordered[1], 0, ink, out);
}

/* Whether an ink is grey: grey, black-only CMYK (the built-in black and white and their tints) or
 * registration, which an sRGB gradient takes as its preview. */
static bool achromatic(const litryn_ink *ink)
{
    return ink->space == LITRYN_INK_GRAY || ink->space == LITRYN_INK_REGISTRATION ||
           (ink->space == LITRYN_INK_CMYK && !ink->value[0] && !ink->value[1] && !ink->value[2]);
}

/* Puts every stop of a gradient in one space (litryn_gradient): false with *wrong the first stop
 * in another. */
static bool one_space(litryn_gradient *g, size_t *wrong)
{
    const unsigned neutral = LITRYN_INK_BLACK | LITRYN_INK_BLANK;
    /* The gradient's space: sRGB if any stop is; else Lab; else a spot's or registration's;
     * else CMYK, or grey among greys alone. */
    bool rgb = false, lab = false, cmyk = false, gray = false;
    size_t separation = SIZE_MAX;
    for (size_t i = 0; i < g->count; ++i)
    {
        const litryn_ink *ink = &g->ink[i];
        rgb = rgb || ink->space == LITRYN_INK_RGB;
        lab = lab || ink->space == LITRYN_INK_LAB;
        cmyk = cmyk || (ink->space == LITRYN_INK_CMYK && !(ink->flags & neutral));
        gray = gray || ink->space == LITRYN_INK_GRAY;
        if ((ink->space == LITRYN_INK_SPOT || ink->space == LITRYN_INK_REGISTRATION) &&
            separation == SIZE_MAX)
        {
            separation = i;
        }
    }
    const litryn_ink lead = separation == SIZE_MAX ? (litryn_ink){0} : g->ink[separation];
    const unsigned char space = rgb                      ? LITRYN_INK_RGB
                                : lab                    ? LITRYN_INK_LAB
                                : separation != SIZE_MAX ? lead.space
                                : gray && !cmyk          ? LITRYN_INK_GRAY
                                                         : LITRYN_INK_CMYK;
    for (size_t i = 0; i < g->count; ++i)
    {
        litryn_ink *ink = &g->ink[i];
        const bool black = ink->flags & LITRYN_INK_BLACK;
        if (space == LITRYN_INK_RGB && (ink->flags & neutral || achromatic(ink)))
        {
            *ink = (litryn_ink){0}; /* Its preview, which the stop's sRGB already is. */
        }
        else if (ink->flags & neutral)
        {
            /* A built-in black or no ink, in the gradient's space. */
            switch (space)
            {
                case LITRYN_INK_GRAY:
                    *ink = (litryn_ink){.space = LITRYN_INK_GRAY,
                                        .value = {black ? LITRYN_INK_ONE : 0}};
                    break;
                case LITRYN_INK_LAB:
                    *ink = (litryn_ink){.space = LITRYN_INK_LAB,
                                        .value = {black ? 0 : LITRYN_INK_ONE, LITRYN_INK_LAB_OFFSET,
                                                  LITRYN_INK_LAB_OFFSET}};
                    break;
                case LITRYN_INK_SPOT:
                case LITRYN_INK_REGISTRATION:
                    if (black)
                    {
                        *wrong = i;
                        return false;
                    }
                    *ink = (litryn_ink){.space = lead.space, .spot = lead.spot};
                    break;
                default:
                    ink->flags = 0;
                    break;
            }
        }
        else if (space == LITRYN_INK_CMYK && ink->space == LITRYN_INK_GRAY)
        {
            /* Grey is black ink: K at that share. */
            *ink = (litryn_ink){.space = LITRYN_INK_CMYK, .value = {0, 0, 0, ink->value[0]}};
        }
        if (ink->space != space ||
            ((space == LITRYN_INK_SPOT || space == LITRYN_INK_REGISTRATION) &&
             ink->spot != lead.spot))
        {
            *wrong = i;
            return false;
        }
    }
    return true;
}

/* The stops' list: colours evenly spaced, or every one an `(at:, color:)` record. */
static litryn_result stops(const reader *r, litryn_authored_handle list, litryn_gradient *g,
                           litryn_color_evaluation *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, list, &n));
    if (n.kind != LITRYN_AUTHORED_SEQUENCE || n.entry_count < 2 ||
        n.entry_count > LITRYN_GRADIENT_STOPS)
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = list;
        return LITRYN_OK;
    }
    g->count = n.entry_count;
    size_t placed = 0;
    litryn_authored_handle written[LITRYN_GRADIENT_STOPS];
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry item;
        TRY(litryn_authored_result_entry(r->authored, list, i, &item));
        litryn_authored_node_info e;
        TRY(litryn_authored_result_node(r->authored, item.target, &e));
        litryn_authored_handle color = item.target;
        g->at[i] = (litryn_quantity_rational){.numerator = i, .denominator = n.entry_count - 1};
        char first[64] = {0};
        if (e.kind == LITRYN_AUTHORED_RECORD && e.entry_count == 2)
        {
            litryn_authored_entry field;
            TRY(litryn_authored_result_entry(r->authored, item.target, 0, &field));
            TRY(name_text(r->authored, r->source, r->id, field.target, first));
        }
        if (!strcmp(first, "at") || !strcmp(first, "color"))
        {
            /* `(at: 30%, color: sand)`, in either order. */
            litryn_authored_handle at = litryn_authored_handle_null();
            color = litryn_authored_handle_null();
            for (size_t k = 0; k < 2; ++k)
            {
                litryn_authored_entry field, bound;
                char key[64];
                TRY(litryn_authored_result_entry(r->authored, item.target, k, &field));
                TRY(name_text(r->authored, r->source, r->id, field.target, key));
                TRY(litryn_authored_result_entry(r->authored, field.target, 0, &bound));
                if (!strcmp(key, "at") && !litryn_authored_handle_is_valid(at))
                {
                    at = bound.target;
                }
                else if (!strcmp(key, "color") && !litryn_authored_handle_is_valid(color))
                {
                    color = bound.target;
                }
            }
            litryn_u64 numerator = 0, denominator = 1;
            bool valid =
                litryn_authored_handle_is_valid(at) && litryn_authored_handle_is_valid(color);
            if (valid)
            {
                TRY(number_of(r, at, true, &numerator, &denominator, &valid));
            }
            if (!valid)
            {
                out->outcome = LITRYN_COLOR_INVALID;
                out->at = item.target;
                return LITRYN_OK;
            }
            g->at[i] =
                (litryn_quantity_rational){.numerator = numerator, .denominator = denominator};
            ++placed;
        }
        litryn_color_evaluation c = {0};
        TRY(evaluate(r, color, 1, &c));
        if (c.outcome != LITRYN_COLOR_EVALUATED)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = c.outcome == LITRYN_COLOR_INVALID ? c.at : color;
            return LITRYN_OK;
        }
        g->rgb[i] = c.rgb;
        g->ink[i] = c.ink;
        written[i] = item.target;
    }
    size_t wrong = 0;
    if (!one_space(g, &wrong))
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = written[wrong];
        return LITRYN_OK;
    }
    /* Positions are all written or all even, and never go back. */
    for (size_t i = 1; placed == n.entry_count && i < n.entry_count; ++i)
    {
        const litryn_quantity_rational a = g->at[i - 1], b = g->at[i];
        if (a.numerator * b.denominator > b.numerator * a.denominator)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = list;
            return LITRYN_OK;
        }
    }
    if (placed && placed != n.entry_count)
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = list;
        return LITRYN_OK;
    }
    out->outcome = LITRYN_COLOR_EVALUATED;
    return LITRYN_OK;
}

litryn_result litryn_gradient_evaluate(litryn_allocator allocator, const litryn_source *source,
                                       litryn_source_id id, const litryn_authored_result *authored,
                                       litryn_authored_handle value,
                                       const litryn_gradient_names *gradients,
                                       const litryn_color_names *colors,
                                       const litryn_quantity_names *numbers,
                                       litryn_flow_budget *budget, litryn_gradient *gradient,
                                       litryn_color_evaluation *out)
{
    if (!source || !authored || !gradient || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_color_evaluation){.outcome = LITRYN_COLOR_NOT_COLOR, .at = value};
    *gradient = (litryn_gradient){0};
    const reader r = {.allocator = allocator,
                      .source = source,
                      .id = id,
                      .authored = authored,
                      .colors = colors,
                      .numbers = numbers,
                      .budget = budget};
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, value, &n));
    if (n.issue_count)
    {
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        bool found = false;
        if (gradients)
        {
            TRY(gradients->resolve(gradients->user, value, gradient, &found));
        }
        out->outcome = found ? LITRYN_COLOR_EVALUATED : LITRYN_COLOR_NOT_COLOR;
        return LITRYN_OK;
    }
    char name[64];
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    TRY(name_text(authored, source, id, value, name));
    const bool linear = !strcmp(name, "linear-gradient");
    if (!linear && strcmp(name, "radial-gradient"))
    {
        return LITRYN_OK;
    }
    gradient->radial = !linear;
    gradient->angle = (litryn_quantity_rational){.numerator = 0, .denominator = 1};
    litryn_authored_handle list = litryn_authored_handle_null(),
                           angle = litryn_authored_handle_null();
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e, bound;
        litryn_authored_node_info a;
        TRY(litryn_authored_result_entry(authored, value, i, &e));
        TRY(litryn_authored_result_node(authored, e.target, &a));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || a.entry_count != 1)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = e.target;
            return LITRYN_OK;
        }
        TRY(litryn_authored_result_entry(authored, e.target, 0, &bound));
        char key[64] = {0};
        if (a.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name_text(authored, source, id, e.target, key));
        }
        if (a.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && i == 0)
        {
            list = bound.target;
        }
        else if (linear && !strcmp(key, "angle") && !litryn_authored_handle_is_valid(angle))
        {
            angle = bound.target;
        }
        else
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = e.target;
            return LITRYN_OK;
        }
    }
    if (!litryn_authored_handle_is_valid(list))
    {
        out->outcome = LITRYN_COLOR_INVALID;
        return LITRYN_OK;
    }
    if (litryn_authored_handle_is_valid(angle))
    {
        litryn_quantity_evaluation q;
        TRY(litryn_quantity_evaluate_named(allocator, source, id, authored, angle, numbers, budget,
                                           &q));
        litryn_quantity_rational magnitude = q.value.as.angle;
        magnitude.negative = false;
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_ANGLE ||
            magnitude.numerator > 360u * magnitude.denominator)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = angle;
            return LITRYN_OK;
        }
        gradient->angle = q.value.as.angle;
    }
    return stops(&r, list, gradient, out);
}

static const char *const line_parts[LITRYN_LINE_PARTS] = {"paint", "width", "dash", "cap",   "join",
                                                          "align", "start", "end",  "offset"};

const char *litryn_line_part_name(size_t index)
{
    return index < LITRYN_LINE_PARTS ? line_parts[index] : NULL;
}

/* An absolute length: positive, or (`signed_`) of either sign. */
static litryn_result line_length(const reader *r, litryn_authored_handle h, bool signed_,
                                 litryn_quantity_length *out, bool *valid)
{
    *valid = false;
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate_named(r->allocator, r->source, r->id, r->authored, h, r->numbers,
                                       r->budget, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH ||
        q.value.as.length.em.numerator ||
        (!signed_ &&
         (q.value.as.length.absolute.negative || !q.value.as.length.absolute.numerator)))
    {
        return LITRYN_OK;
    }
    *out = q.value.as.length;
    *valid = true;
    return LITRYN_OK;
}

/* One of a part's words, its index in `words`; `none`, the language's sentinel, as the word. */
static litryn_result line_word(const reader *r, litryn_authored_handle h, const char *const *words,
                               size_t count, unsigned char *out, bool *valid)
{
    *valid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    char spelled[64] = {0};
    if (n.issue_count)
    {
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel = 0;
        TRY(litryn_authored_result_scalar(r->authored, h, &sentinel));
        if (sentinel == LITRYN_AUTHORED_SENTINEL_NONE)
        {
            strcpy(spelled, "none");
        }
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(name_text(r->authored, r->source, r->id, h, spelled));
    }
    for (size_t i = 0; spelled[0] && i < count; ++i)
    {
        if (!strcmp(spelled, words[i]))
        {
            *out = (unsigned char)i;
            *valid = true;
        }
    }
    return LITRYN_OK;
}

/* `[3pt, 2pt]`: positive lengths, on and off alternately, at most LITRYN_LINE_DASHES; `[]` is
 * solid. */
static litryn_result line_dash(const reader *r, litryn_authored_handle h, litryn_line_value *line,
                               bool *valid)
{
    *valid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    if (n.issue_count || n.kind != LITRYN_AUTHORED_SEQUENCE || n.entry_count > LITRYN_LINE_DASHES)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry item;
        TRY(litryn_authored_result_entry(r->authored, h, i, &item));
        bool length = false;
        TRY(line_length(r, item.target, false, &line->dash[i], &length));
        if (!length)
        {
            return LITRYN_OK;
        }
    }
    line->dash_count = n.entry_count;
    *valid = true;
    return LITRYN_OK;
}

litryn_result litryn_line_evaluate(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   litryn_authored_handle value, unsigned accepted,
                                   const litryn_line_names *lines,
                                   const litryn_quantity_names *numbers, litryn_flow_budget *budget,
                                   litryn_line_value *line, litryn_line_evaluation *out)
{
    if (!source || !authored || !line || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_line_evaluation){.outcome = LITRYN_LINE_NOT_LINE, .at = value};
    *line = (litryn_line_value){0};
    for (size_t i = 0; i < LITRYN_LINE_PARTS; ++i)
    {
        out->bindings[i] = out->values[i] = litryn_authored_handle_null();
    }
    const reader r = {.allocator = allocator,
                      .source = source,
                      .id = id,
                      .authored = authored,
                      .numbers = numbers,
                      .budget = budget};
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, value, &n));
    if (n.issue_count)
    {
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        bool found = false;
        if (lines)
        {
            TRY(lines->resolve(lines->user, value, line, &found));
        }
        out->outcome = found ? LITRYN_LINE_EVALUATED : LITRYN_LINE_NOT_LINE;
        out->named = found;
        return LITRYN_OK;
    }
    if (n.kind != LITRYN_AUTHORED_RECORD || !n.entry_count)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry field, bound;
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_entry(authored, value, i, &field));
        TRY(litryn_authored_result_node(authored, field.target, &binding));
        char key[64] = {0};
        if (binding.kind == LITRYN_AUTHORED_BINDING && binding.entry_count == 1)
        {
            TRY(name_text(authored, source, id, field.target, key));
        }
        size_t part = 0;
        while (part < LITRYN_LINE_PARTS && strcmp(key, line_parts[part]))
        {
            ++part;
        }
        if (part == LITRYN_LINE_PARTS)
        {
            /* A record that does not start with a part is no line: a colour, perhaps. */
            if (i)
            {
                out->outcome = LITRYN_LINE_UNKNOWN_PART;
                out->at = field.target;
            }
            return LITRYN_OK;
        }
        if (litryn_authored_handle_is_valid(out->bindings[part]))
        {
            out->outcome = LITRYN_LINE_REPEATED_PART;
            out->at = field.target;
            return LITRYN_OK;
        }
        TRY(litryn_authored_result_entry(authored, field.target, 0, &bound));
        out->bindings[part] = field.target;
        out->values[part] = bound.target;
    }
    /* Every part is a line's: each is one the option accepts, and well formed. */
    static const char *const caps[] = {"butt", "round", "square"};
    static const char *const joins[] = {"miter", "round", "bevel"};
    static const char *const aligns[] = {"center", "inside", "outside"};
    static const char *const heads[] = {"none", "arrow", "triangle", "circle", "bar"};
    for (size_t part = 0; part < LITRYN_LINE_PARTS; ++part)
    {
        const litryn_authored_handle h = out->values[part];
        if (!litryn_authored_handle_is_valid(h))
        {
            continue;
        }
        if (!(accepted & (1u << part)))
        {
            out->outcome = LITRYN_LINE_REFUSED_PART;
            out->at = out->bindings[part];
            return LITRYN_OK;
        }
        bool valid = true;
        switch (1u << part)
        {
            case LITRYN_LINE_WIDTH:
                TRY(line_length(&r, h, false, &line->width, &valid));
                break;
            case LITRYN_LINE_OFFSET:
                TRY(line_length(&r, h, true, &line->offset, &valid));
                break;
            case LITRYN_LINE_DASH:
                TRY(line_dash(&r, h, line, &valid));
                break;
            case LITRYN_LINE_CAP:
                TRY(line_word(&r, h, caps, 3, &line->cap, &valid));
                break;
            case LITRYN_LINE_JOIN:
                TRY(line_word(&r, h, joins, 3, &line->join, &valid));
                break;
            case LITRYN_LINE_ALIGN:
                TRY(line_word(&r, h, aligns, 3, &line->align, &valid));
                break;
            case LITRYN_LINE_START:
                TRY(line_word(&r, h, heads, 5, &line->start, &valid));
                break;
            case LITRYN_LINE_END:
                TRY(line_word(&r, h, heads, 5, &line->end, &valid));
                break;
            default: /* The paint, which its own reader reads. */
                break;
        }
        if (!valid)
        {
            out->outcome = LITRYN_LINE_INVALID_PART;
            out->at = h;
            return LITRYN_OK;
        }
        line->written |= 1u << part;
    }
    out->outcome = LITRYN_LINE_EVALUATED;
    return LITRYN_OK;
}
