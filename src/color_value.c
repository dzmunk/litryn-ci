#include "color_value.h"
#include "authored_value.h"
#include "hexadecimal.h"
#include <stdio.h>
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

#define ONE LITRYN_INK_ONE
#define RGB_COLOR {0} /* Printed as its preview. */
#define CMYK_COLOR(...) \
    { \
        .space = LITRYN_INK_CMYK, .value = {__VA_ARGS__} \
    }

/* The words first, then the release's own declarations. Black is K100; white and paper no ink;
 * registration every ink; cyan, magenta and yellow one whole ink; gray half of black. */
static const struct
{
    const char *name;
    litryn_u32 rgb; /* A CMYK colour's preview is its ink's (litryn_ink_preview). */
    litryn_ink ink;
} builtins[] = {{"black",
                 0x000000u,
                 {.space = LITRYN_INK_CMYK, .flags = LITRYN_INK_BLACK, .value = {0, 0, 0, ONE}}},
                {"white", 0xffffffu, {.space = LITRYN_INK_CMYK, .flags = LITRYN_INK_BLANK}},
                {"paper", 0xffffffu, {.space = LITRYN_INK_CMYK, .flags = LITRYN_INK_BLANK}},
                {"registration", 0, {.space = LITRYN_INK_REGISTRATION, .value = {ONE}}},
                {"red", 0xff0000u, RGB_COLOR},
                {"green", 0x00ff00u, RGB_COLOR},
                {"blue", 0x0000ffu, RGB_COLOR},
                {"cyan", 0, CMYK_COLOR(ONE, 0, 0, 0)},
                {"magenta", 0, CMYK_COLOR(0, ONE, 0, 0)},
                {"yellow", 0, CMYK_COLOR(0, 0, ONE, 0)},
                {"gray", 0, CMYK_COLOR(0, 0, 0, ONE / 2)}};

size_t litryn_color_release_at(const char *name)
{
    size_t k = 0;
    while (k < sizeof(builtins) / sizeof(*builtins) && strcmp(name, builtins[k].name))
    {
        ++k;
    }
    return k < sizeof(builtins) / sizeof(*builtins) ? k : SIZE_MAX;
}

const char *litryn_color_release_name(size_t i)
{
    return i < LITRYN_COLOR_NAMES - LITRYN_COLOR_WORDS ? builtins[LITRYN_COLOR_WORDS + i].name
                                                       : NULL;
}

static bool builtin_color(size_t k, litryn_u32 *rgb, litryn_ink *ink)
{
    if (rgb)
    {
        *rgb = k >= LITRYN_COLOR_WORDS && builtins[k].ink.space == LITRYN_INK_CMYK
                   ? litryn_ink_preview(&builtins[k].ink, NULL)
                   : builtins[k].rgb;
    }
    if (ink)
    {
        *ink = builtins[k].ink;
    }
    return true;
}

bool litryn_color_builtin(const char *name, litryn_u32 *rgb, litryn_ink *ink)
{
    const size_t k = litryn_color_release_at(name);
    return k < LITRYN_COLOR_WORDS && builtin_color(k, rgb, ink);
}

bool litryn_color_release(const char *name, litryn_u32 *rgb, litryn_ink *ink)
{
    const size_t k = litryn_color_release_at(name);
    return k != SIZE_MAX && builtin_color(k, rgb, ink);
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

/* The one value an option or a record's field is written with; null where none is written out, as
 * after `g:` in `(r: 200, g: , b: 0)` and at the comma missing from `(r: 200, g: 0 b: 0)`. */
static litryn_result written_out(const litryn_authored_result *authored,
                                 litryn_authored_handle holder, litryn_authored_handle *value)
{
    litryn_authored_node_info n;
    litryn_authored_entry bound;
    *value = litryn_authored_handle_null();
    TRY(litryn_authored_result_node(authored, holder, &n));
    if ((n.kind != LITRYN_AUTHORED_BINDING && n.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT) ||
        n.entry_count != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_entry(authored, holder, 0, &bound));
    TRY(litryn_authored_result_node(authored, bound.target, &n));
    *value = n.kind == LITRYN_AUTHORED_MISSING ? *value : bound.target;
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
    litryn_stop_table *stops; /* The table a dash's or a gradient's list is held in. */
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
    if (!denominator || numerator > denominator || value > UINT64_C(2) * LITRYN_INK_ONE)
    {
        return false;
    }
    const litryn_u64 rest = numerator % denominator;
    const litryn_u64 quotient = numerator / denominator ? value : 0;
    litryn_u64 part = 0;
    litryn_u64 remainder = 0;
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
    const litryn_u64 numerator = v.numerator / common;
    const litryn_u64 step = unit / (v.denominator / common);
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
    ink->digest = litryn_spot_digest(ink);
    out->outcome = LITRYN_COLOR_EVALUATED;
    return LITRYN_OK;
}

/* The document's spot ink of that digest, or NULL (litryn_color_names.spot). */
static const litryn_spot_ink *spot_of(const reader *r, litryn_u64 digest)
{
    return r->colors && r->colors->spot ? r->colors->spot(r->colors->user, digest) : NULL;
}

/* A colour written as its parts, `keys[i]` naming `values[i]`: `(r:, g:, b:)`, `(gray: p)`,
 * `(c:, m:, y:, k:)`, `(l:, a:, b:)` or a spot's, in a record or as a call's options (`\\color`,
 * `\\tint`). `value` is where they are written. */
static litryn_result parts(const reader *r, litryn_authored_handle value, char keys[4][64],
                           const litryn_authored_handle values[4], size_t count, unsigned depth,
                           litryn_color_evaluation *out)
{
    if (!count || count > 4)
    {
        out->outcome = LITRYN_COLOR_NOT_COLOR;
        return LITRYN_OK;
    }
    static const char *const rgb_keys[] = {"r", "g", "b"};
    static const char *const lab_keys[] = {"l", "a", "b"};
    static const char *const cmyk_keys[] = {"c", "m", "y", "k"};
    static const char *const spot_keys[] = {"spot", "fallback"};
    static const char *const gray_keys[] = {"gray"};
    size_t slot[4] = {0};
    const bool rgb = count == 3 && keys_are(keys, 3, rgb_keys, slot);
    const bool lab = !rgb && count == 3 && keys_are(keys, 3, lab_keys, slot);
    const bool cmyk = count == 4 && keys_are(keys, 4, cmyk_keys, slot);
    const bool gray = count == 1 && keys_are(keys, 1, gray_keys, slot);
    /* A spot names its ink first or its fallback first; one without a fallback is no spot. */
    const bool spot = (count == 2 && keys_are(keys, 2, spot_keys, slot)) ||
                      (count == 1 && !strcmp(keys[0], "spot"));
    if (!rgb && !lab && !cmyk && !gray && !spot)
    {
        out->outcome = LITRYN_COLOR_NOT_COLOR;
        return LITRYN_OK;
    }
    litryn_authored_handle ordered[4];
    for (size_t i = 0; i < count; ++i)
    {
        ordered[slot[i]] = values[i];
    }
    out->outcome = LITRYN_COLOR_INVALID;
    out->at = value;
    if (spot)
    {
        litryn_spot_ink ink;
        TRY(spot_record(r, value, ordered[0],
                        count == 2 ? ordered[1] : litryn_authored_handle_null(), depth, &ink, out));
        if (out->outcome != LITRYN_COLOR_EVALUATED)
        {
            return LITRYN_OK;
        }
        /* It is the document's ink of that name, which has this fallback. */
        const litryn_spot_ink *listed = spot_of(r, ink.digest);
        out->at = value;
        if (!listed || !litryn_spot_ink_equal(listed, &ink))
        {
            out->outcome = LITRYN_COLOR_INVALID;
            return LITRYN_OK;
        }
        out->ink =
            (litryn_ink){.space = LITRYN_INK_SPOT, .spot = ink.digest, .value = {LITRYN_INK_ONE}};
        out->rgb = litryn_ink_preview(&out->ink, ink.fallback);
        return LITRYN_OK;
    }
    if (gray || cmyk)
    {
        litryn_ink ink = {.space = gray ? LITRYN_INK_GRAY : LITRYN_INK_CMYK};
        for (size_t i = 0; i < count; ++i)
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
        static const litryn_i64 low[] = {0, -128, -128};
        static const litryn_i64 high[] = {100, 127, 127};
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
        litryn_u64 numerator = 0;
        litryn_u64 denominator = 1;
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

/* Field `i` of a record: its name, and its value; the name empty and the value null where none is
 * written out (written_out). */
static litryn_result field_of(const reader *r, litryn_authored_handle record, size_t i,
                              char key[64], litryn_authored_handle *value)
{
    litryn_authored_entry field;
    key[0] = 0;
    TRY(litryn_authored_result_entry(r->authored, record, i, &field));
    TRY(written_out(r->authored, field.target, value));
    return litryn_authored_handle_is_valid(*value)
               ? name_text(r->authored, r->source, r->id, field.target, key)
               : LITRYN_OK;
}

/* A colour record's fields, as parts. */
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
        TRY(field_of(r, value, i, keys[i], &values[i]));
    }
    return parts(r, value, keys, values, n->entry_count, depth, out);
}

/* The colour parts a call writes as its options (`\\color(r: 200, g: 0, b: 0){…}`,
 * `\\tint(c: 0%, m: 60%, y: 90%, k: 0%, amount: 40%)`), `skip` (or NULL) its own option, which is
 * not a part; NOT_COLOR when it writes none. A positional value or a fifth part is INVALID at it.
 */
static litryn_result call_parts(const reader *r, litryn_authored_handle call,
                                const litryn_authored_node_info *n, const char *skip,
                                unsigned depth, litryn_color_evaluation *out)
{
    char keys[4][64];
    litryn_authored_handle values[4];
    size_t count = 0;
    for (size_t i = 0; i < n->entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info a;
        TRY(litryn_authored_result_entry(r->authored, call, i, &e));
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            continue;
        }
        TRY(litryn_authored_result_node(r->authored, e.target, &a));
        char key[64] = {0};
        litryn_authored_handle value;
        TRY(written_out(r->authored, e.target, &value));
        if (e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && a.kind == LITRYN_AUTHORED_BINDING &&
            litryn_authored_handle_is_valid(value))
        {
            TRY(name_text(r->authored, r->source, r->id, e.target, key));
        }
        if (skip && !strcmp(key, skip))
        {
            continue;
        }
        if (!key[0] || count == 4)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = e.target;
            return LITRYN_OK;
        }
        memcpy(keys[count], key, sizeof(key));
        values[count++] = value;
    }
    if (!count)
    {
        out->outcome = LITRYN_COLOR_NOT_COLOR;
        return LITRYN_OK;
    }
    TRY(parts(r, call, keys, values, count, depth, out));
    if (out->outcome == LITRYN_COLOR_NOT_COLOR)
    {
        out->outcome = LITRYN_COLOR_INVALID; /* Options that are no colour's parts. */
        out->at = call;
    }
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

/* `\tint(colour, amount: p)`, or the colour written as its parts, `\tint(r: 200, g: 0, b: 0,
 * amount: p)`: that share of the colour's ink. */
static litryn_result tint(const reader *r, litryn_authored_handle value,
                          const litryn_authored_node_info *n, unsigned depth,
                          litryn_color_evaluation *out)
{
    litryn_authored_handle color = litryn_authored_handle_null();
    litryn_authored_handle amount = litryn_authored_handle_null();
    bool written_parts = false;
    for (size_t i = 0; i < n->entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_handle written;
        litryn_authored_node_info a;
        TRY(litryn_authored_result_entry(r->authored, value, i, &e));
        TRY(litryn_authored_result_node(r->authored, e.target, &a));
        TRY(written_out(r->authored, e.target, &written));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || !litryn_authored_handle_is_valid(written))
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = e.target;
            return LITRYN_OK;
        }
        char key[64] = {0};
        if (a.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name_text(r->authored, r->source, r->id, e.target, key));
        }
        if (a.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && i == 0)
        {
            color = written;
        }
        else if (!strcmp(key, "amount") && !litryn_authored_handle_is_valid(amount))
        {
            amount = written;
        }
        else if (key[0])
        {
            written_parts = true; /* A colour's part: call_parts reads them. */
        }
        else
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = e.target;
            return LITRYN_OK;
        }
    }
    if (litryn_authored_handle_is_valid(color) == written_parts ||
        !litryn_authored_handle_is_valid(amount))
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = value;
        return LITRYN_OK;
    }
    litryn_color_evaluation base = {0};
    if (written_parts)
    {
        TRY(call_parts(r, value, n, "amount", depth + 1, &base));
        color = value;
    }
    else
    {
        TRY(evaluate(r, color, depth + 1, &base));
    }
    if (base.outcome != LITRYN_COLOR_EVALUATED)
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = base.outcome == LITRYN_COLOR_INVALID ? base.at : color;
        return LITRYN_OK;
    }
    litryn_u64 numerator = 0;
    litryn_u64 denominator = 1;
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
        const litryn_spot_ink *own = spot_of(r, ink.spot);
        if (!own)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = color;
            return LITRYN_OK;
        }
        out->rgb = litryn_ink_preview(&ink, own->fallback);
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
    if (n.kind == LITRYN_AUTHORED_COLOR_LITERAL)
    {
        TRY(litryn_authored_result_scalar(r->authored, value, &out->rgb));
        out->literal = true;
        out->outcome = LITRYN_COLOR_EVALUATED;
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
        /* A reader of names has tried the release's own itself: a name it knows as something else
         * is no colour. */
        if (r->colors ? litryn_color_builtin(name, &out->rgb, &out->ink)
                      : litryn_color_release(name, &out->rgb, &out->ink))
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
        /* `\\color(r: 200, g: 0, b: 0){…}`: a colour written as its parts round its text. */
        bool body = false;
        for (size_t i = 0; i < n.entry_count && !body; ++i)
        {
            litryn_authored_entry e;
            TRY(litryn_authored_result_entry(r->authored, value, i, &e));
            body = e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT;
        }
        if (!strcmp(name, "color") && body)
        {
            return call_parts(r, value, &n, NULL, depth, out);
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

/* A spot record's name and fallback, null for one it leaves out; *spot false, both null, for any
 * other value. */
static litryn_result spot_fields(const reader *r, litryn_authored_handle value,
                                 litryn_authored_handle fields[2], bool *spot)
{
    fields[0] = fields[1] = litryn_authored_handle_null();
    *spot = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, value, &n));
    if (n.issue_count || n.kind != LITRYN_AUTHORED_RECORD || !n.entry_count || n.entry_count > 2)
    {
        return LITRYN_OK;
    }
    char keys[2][64];
    litryn_authored_handle values[2];
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        TRY(field_of(r, value, i, keys[i], &values[i]));
    }
    static const char *const spot_keys[] = {"spot", "fallback"};
    size_t slot[2] = {0};
    if (!(n.entry_count == 2 ? keys_are(keys, 2, spot_keys, slot) : !strcmp(keys[0], "spot")))
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        fields[slot[i]] = values[i];
    }
    *spot = true;
    return LITRYN_OK;
}

void litryn_color_spell(litryn_u32 rgb, char out[LITRYN_COLOR_SPELLED])
{
    (void)snprintf(out, LITRYN_COLOR_SPELLED, "#%06x", (unsigned)(rgb & 0xffffffu));
}

bool litryn_color_read(const char *text, size_t length, litryn_u32 *rgb)
{
    if (length + 1 != LITRYN_COLOR_SPELLED || text[0] != '#')
    {
        return false;
    }
    litryn_u32 value = 0;
    for (size_t i = 1; i < length; ++i)
    {
        const int digit = litryn_hexadecimal(text[i]);
        if (digit < 0)
        {
            return false;
        }
        value = value << 4 | (litryn_u32)digit;
    }
    *rgb = value;
    return true;
}

litryn_result litryn_spot_written(const litryn_source *source, litryn_source_id id,
                                  const litryn_authored_result *authored,
                                  litryn_authored_handle value, bool *spot)
{
    if (!source || !authored || !spot)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const reader r = {.source = source, .id = id, .authored = authored};
    litryn_authored_handle fields[2];
    return spot_fields(&r, value, fields, spot);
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
    litryn_authored_handle fields[2];
    bool spot = false;
    TRY(spot_fields(&r, value, fields, &spot));
    return spot ? spot_record(&r, value, fields[0], fields[1], 0, ink, out) : LITRYN_OK;
}

/* Whether an ink is grey: grey, black-only CMYK (the built-in black and white and their tints) or
 * registration, which an sRGB gradient takes as its preview. */
static bool achromatic(const litryn_ink *ink)
{
    return ink->space == LITRYN_INK_GRAY || ink->space == LITRYN_INK_REGISTRATION ||
           (ink->space == LITRYN_INK_CMYK && !ink->value[0] && !ink->value[1] && !ink->value[2]);
}

/* Puts every one of `count` stops in one space (litryn_gradient_stop): false with *wrong the
 * first stop in another. */
static bool one_space(litryn_gradient_stop *g, size_t count, size_t *wrong)
{
    const unsigned neutral = LITRYN_INK_BLACK | LITRYN_INK_BLANK;
    /* The gradient's space: sRGB if any stop is; else Lab; else a spot's or registration's;
     * else CMYK, or grey among greys alone. */
    bool rgb = false, lab = false, cmyk = false, gray = false;
    size_t separation = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_ink *ink = &g[i].ink;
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
    const litryn_ink lead = separation == SIZE_MAX ? (litryn_ink){0} : g[separation].ink;
    const unsigned char space = rgb                      ? LITRYN_INK_RGB
                                : lab                    ? LITRYN_INK_LAB
                                : separation != SIZE_MAX ? lead.space
                                : gray && !cmyk          ? LITRYN_INK_GRAY
                                                         : LITRYN_INK_CMYK;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_ink *ink = &g[i].ink;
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

/* The stops' list, read into `stops` (litryn_gradient_stop) and where each is written into
 * `written`, `n` its node: colours evenly spaced, or every one an `(at:, paint:)` record. */
static litryn_result stops_read(const reader *r, litryn_authored_handle list,
                                const litryn_authored_node_info *node, litryn_vector *stops,
                                litryn_vector *written, litryn_color_evaluation *out)
{
    const litryn_authored_node_info n = *node;
    TRY(litryn_vector_reserve(stops, n.entry_count));
    TRY(litryn_vector_reserve(written, n.entry_count));
    litryn_gradient_stop *g = stops->data;
    size_t placed = 0;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry item;
        TRY(litryn_authored_result_entry(r->authored, list, i, &item));
        litryn_authored_node_info e;
        TRY(litryn_authored_result_node(r->authored, item.target, &e));
        if (e.kind == LITRYN_AUTHORED_MISSING)
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = list;
            return LITRYN_OK;
        }
        litryn_authored_handle color = item.target;
        litryn_gradient_stop stop = {
            .at = (litryn_quantity_rational){.numerator = i, .denominator = n.entry_count - 1}};
        char first[64] = {0};
        if (e.kind == LITRYN_AUTHORED_RECORD && e.entry_count == 2)
        {
            litryn_authored_handle value;
            TRY(field_of(r, item.target, 0, first, &value));
        }
        if (!strcmp(first, "at") || !strcmp(first, "paint"))
        {
            /* `(at: 30%, paint: sand)`, in either order. */
            litryn_authored_handle at = litryn_authored_handle_null();
            color = litryn_authored_handle_null();
            for (size_t k = 0; k < 2; ++k)
            {
                char key[64];
                litryn_authored_handle value;
                TRY(field_of(r, item.target, k, key, &value));
                if (!strcmp(key, "at") && !litryn_authored_handle_is_valid(at))
                {
                    at = value;
                }
                else if (!strcmp(key, "paint") && !litryn_authored_handle_is_valid(color))
                {
                    color = value;
                }
            }
            litryn_u64 numerator = 0;
            litryn_u64 denominator = 1;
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
            stop.at =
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
        stop.rgb = c.rgb;
        stop.ink = c.ink;
        (void)litryn_vector_append(stops, &stop, 1); /* Reserved. */
        (void)litryn_vector_append(written, &item.target, 1);
    }
    size_t wrong = 0;
    if (!one_space(g, n.entry_count, &wrong))
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = ((const litryn_authored_handle *)written->data)[wrong];
        return LITRYN_OK;
    }
    /* Positions are all written or all even, and never go back. */
    for (size_t i = 1; placed == n.entry_count && i < n.entry_count; ++i)
    {
        const litryn_quantity_rational a = g[i - 1].at;
        const litryn_quantity_rational b = g[i].at;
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

/* The stops' list (stops_read), two or more, held in the reader's table. */
static litryn_result stops(const reader *r, litryn_authored_handle list, litryn_gradient *g,
                           litryn_color_evaluation *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, list, &n));
    if (n.kind != LITRYN_AUTHORED_SEQUENCE || n.entry_count < 2)
    {
        out->outcome = LITRYN_COLOR_INVALID;
        out->at = list;
        return LITRYN_OK;
    }
    litryn_vector read;
    litryn_vector written;
    TRY(litryn_vector_init(&read, r->allocator, sizeof(litryn_gradient_stop),
                           _Alignof(litryn_gradient_stop)));
    litryn_result status = litryn_vector_init(
        &written, r->allocator, sizeof(litryn_authored_handle), _Alignof(litryn_authored_handle));
    status = status == LITRYN_OK ? stops_read(r, list, &n, &read, &written, out) : status;
    if (status == LITRYN_OK && out->outcome == LITRYN_COLOR_EVALUATED)
    {
        status = litryn_stop_table_intern_gradient(r->stops, read.data, read.length, &g->stops);
        const litryn_gradient_stop *first = read.data;
        g->count = status == LITRYN_OK ? read.length : 0;
        out->rgb = first->rgb;
        out->ink = first->ink;
        out->outcome = status == LITRYN_OK ? out->outcome : LITRYN_COLOR_NOT_COLOR;
    }
    litryn_vector_destroy(&read);
    litryn_vector_destroy(&written);
    return status;
}

litryn_result litryn_gradient_evaluate(litryn_allocator allocator, const litryn_source *source,
                                       litryn_source_id id, const litryn_authored_result *authored,
                                       litryn_authored_handle value,
                                       const litryn_gradient_names *gradients,
                                       const litryn_color_names *colors,
                                       const litryn_quantity_names *numbers,
                                       litryn_flow_budget *budget, litryn_stop_table *stops_held,
                                       litryn_gradient *gradient, litryn_color_evaluation *out)
{
    if (!source || !authored || !stops_held || !gradient || !out)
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
                      .budget = budget,
                      .stops = stops_held};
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
            TRY(gradients->resolve(gradients->user, value, stops_held, gradient, &found));
        }
        const litryn_gradient_stop *first = NULL;
        size_t count = 0;
        found = found && litryn_stop_table_gradient(stops_held, gradient->stops, &first, &count) &&
                count == gradient->count && count;
        if (found)
        {
            out->rgb = first->rgb;
            out->ink = first->ink;
        }
        else
        {
            *gradient = (litryn_gradient){0};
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
    litryn_authored_handle list = litryn_authored_handle_null();
    litryn_authored_handle angle = litryn_authored_handle_null();
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_handle written;
        litryn_authored_node_info a;
        TRY(litryn_authored_result_entry(authored, value, i, &e));
        TRY(litryn_authored_result_node(authored, e.target, &a));
        TRY(written_out(authored, e.target, &written));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || !litryn_authored_handle_is_valid(written))
        {
            out->outcome = LITRYN_COLOR_INVALID;
            out->at = e.target;
            return LITRYN_OK;
        }
        char key[64] = {0};
        if (a.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name_text(authored, source, id, e.target, key));
        }
        if (a.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && i == 0)
        {
            list = written;
        }
        else if (linear && !strcmp(key, "angle") && !litryn_authored_handle_is_valid(angle))
        {
            angle = written;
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

static const char *const line_parts[LITRYN_LINE_PARTS] = {
    "paint", "width", "dash", "cap", "join", "position", "start", "end", "offset", "skip"};

/* LITRYN_LINE_EM where a line's width or offset has an em. */
static unsigned line_em(const litryn_line_value *line)
{
    return ((line->written & LITRYN_LINE_WIDTH) && line->width.em.numerator) ||
                   ((line->written & LITRYN_LINE_OFFSET) && line->offset.em.numerator)
               ? LITRYN_LINE_EM
               : 0;
}

void litryn_line_over(litryn_line_value *under, const litryn_line_value *over)
{
    const unsigned w = over->written;
    if (w & LITRYN_LINE_PAINT)
    {
        under->painted = over->painted;
        under->rgb = over->rgb;
        under->ink = over->ink;
        under->gradient = over->gradient;
    }
    if (w & LITRYN_LINE_WIDTH)
    {
        under->width = over->width;
    }
    if (w & LITRYN_LINE_DASH)
    {
        under->dash = over->dash;
        under->dash_count = over->dash_count;
    }
    if (w & LITRYN_LINE_CAP)
    {
        under->cap = over->cap;
    }
    if (w & LITRYN_LINE_JOIN)
    {
        under->join = over->join;
    }
    if (w & LITRYN_LINE_ALIGN)
    {
        under->align = over->align;
    }
    if (w & LITRYN_LINE_START)
    {
        under->start = over->start;
    }
    if (w & LITRYN_LINE_END)
    {
        under->end = over->end;
    }
    if (w & LITRYN_LINE_OFFSET)
    {
        under->offset = over->offset;
    }
    if (w & LITRYN_LINE_SKIP)
    {
        under->skip = over->skip;
    }
    under->written |= w;
    under->written &= ~(unsigned)LITRYN_LINE_EM;
    under->written |= line_em(under);
}

const char *litryn_line_part_name(size_t index)
{
    return index < LITRYN_LINE_PARTS ? line_parts[index] : NULL;
}

/* An absolute length, or (`em`) one with an em too: positive, or (`signed_`) of either sign. */
static litryn_result line_length(const reader *r, litryn_authored_handle h, bool signed_, bool em,
                                 litryn_quantity_length *out, bool *valid)
{
    *valid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    if (n.kind == LITRYN_AUTHORED_MISSING)
    {
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate_named(r->allocator, r->source, r->id, r->authored, h, r->numbers,
                                       r->budget, &q));
    const litryn_quantity_length length = q.value.as.length;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH ||
        (!em && length.em.numerator) ||
        (!signed_ && (length.absolute.negative || length.em.negative ||
                      (!length.absolute.numerator && !length.em.numerator))))
    {
        return LITRYN_OK;
    }
    *out = length;
    *valid = true;
    return LITRYN_OK;
}

/* The words of the parts that take one, in their values' order. */
static const char *const line_caps[] = {"butt", "round", "square"};
static const char *const line_joins[] = {"miter", "round", "bevel"};
static const char *const line_aligns[] = {"center", "inside", "outside"};
static const char *const line_heads[] = {"none", "arrow", "triangle", "circle", "bar"};

static const char *const *part_words(unsigned part, size_t *count)
{
    *count = part == LITRYN_LINE_START || part == LITRYN_LINE_END ? 5 : 3;
    return part == LITRYN_LINE_CAP                                ? line_caps
           : part == LITRYN_LINE_JOIN                             ? line_joins
           : part == LITRYN_LINE_ALIGN                            ? line_aligns
           : part == LITRYN_LINE_START || part == LITRYN_LINE_END ? line_heads
                                                                  : (*count = 0, NULL);
}

/* Whether `word` is one part `part` (LITRYN_LINE_CAP, _JOIN, _ALIGN, _START or _END) takes, its
 * value into *out: `cap: round`, `start: arrow`. */
static bool part_word(unsigned part, const char *word, unsigned char *out)
{
    size_t count = 0;
    const char *const *words = part_words(part, &count);
    for (size_t i = 0; word && i < count; ++i)
    {
        if (!strcmp(word, words[i]))
        {
            if (out)
            {
                *out = (unsigned char)i;
            }
            return true;
        }
    }
    return false;
}

/* One of part `part`'s words, its index among them; `none`, the language's sentinel, as the word;
 * a name `lines` reads as a choice input, the word it holds. */
static litryn_result line_word(const reader *r, const litryn_line_names *lines, unsigned part,
                               litryn_authored_handle h, unsigned char *out, bool *valid)
{
    *valid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    char spelled[64] = {0};
    if (n.issue_count)
    {
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL && lines && lines->word)
    {
        bool found = false;
        TRY(lines->word(lines->user, h, part, spelled, &found));
        if (found)
        {
            *valid = part_word(part, spelled, out);
            return LITRYN_OK;
        }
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
    *valid = spelled[0] && part_word(part, spelled, out);
    return LITRYN_OK;
}

static litryn_result dash_sequence(const reader *r, litryn_authored_handle h,
                                   litryn_line_value *line, bool *valid);

/* `[3pt, 2pt]`: positive lengths, on and off alternately, any number of them; `[]` is solid;
 * one written without brackets, `3pt` or a length's name, is the list of it alone. */
static litryn_result line_dash(const reader *r, const litryn_line_names *lines,
                               litryn_authored_handle h, litryn_line_value *line, bool *valid)
{
    *valid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    if (!n.issue_count && n.kind == LITRYN_AUTHORED_SYMBOL && lines && lines->list)
    {
        /* A named list, or a record's field holding one: its written sequence. */
        bool found = false;
        const litryn_authored_handle name = h;
        TRY(lines->list(lines->user, h, &h, &found));
        if (found && !litryn_authored_handle_is_valid(h))
        {
            /* A required list input, which every use gives: its artwork alone is solid. */
            line->dash_count = 0;
            line->dash = 0;
            *valid = true;
            return LITRYN_OK;
        }
        if (!found && lines->library_dash)
        {
            /* A library's list, read in the library's own bytes and names. */
            TRY(lines->library_dash(lines->user, name, r->stops, line, valid));
            if (*valid)
            {
                return LITRYN_OK;
            }
        }
        if (!found)
        {
            h = name; /* No list's name: one length's, a list of it alone. */
        }
    }
    return dash_sequence(r, h, line, valid);
}

litryn_result litryn_line_dash_read(litryn_allocator allocator, const litryn_source *source,
                                    litryn_source_id id, const litryn_authored_result *authored,
                                    litryn_authored_handle sequence,
                                    const litryn_quantity_names *numbers,
                                    litryn_flow_budget *budget, litryn_stop_table *stops,
                                    litryn_line_value *line, bool *valid)
{
    if (!source || !authored || !stops || !line || !valid)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const reader r = {.allocator = allocator,
                      .source = source,
                      .id = id,
                      .authored = authored,
                      .numbers = numbers,
                      .budget = budget,
                      .stops = stops};
    return dash_sequence(&r, sequence, line, valid);
}

static litryn_result dash_sequence(const reader *r, litryn_authored_handle h,
                                   litryn_line_value *line, bool *valid)
{
    *valid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    litryn_authored_list listed;
    TRY(litryn_authored_list_read(r->authored, h, &listed));
    if (!listed.bare && n.issue_count)
    {
        return LITRYN_OK;
    }
    /* Its lengths read whole before the table holds them. */
    litryn_vector read;
    TRY(litryn_vector_init(&read, r->allocator, sizeof(litryn_quantity_length),
                           _Alignof(litryn_quantity_length)));
    litryn_result status = litryn_vector_reserve(&read, listed.count);
    bool all = true;
    for (size_t i = 0; status == LITRYN_OK && all && i < listed.count; ++i)
    {
        litryn_authored_handle item = litryn_authored_handle_null();
        litryn_quantity_length length = {0};
        status = litryn_authored_list_item(r->authored, &listed, i, &item);
        if (status == LITRYN_OK)
        {
            status = line_length(r, item, false, false, &length, &all);
        }
        if (status == LITRYN_OK && all)
        {
            status = litryn_vector_append(&read, &length, 1);
        }
    }
    if (status == LITRYN_OK && all)
    {
        status = litryn_stop_table_intern_dash(r->stops, read.data, read.length, &line->dash);
    }
    if (status == LITRYN_OK && all)
    {
        line->dash_count = read.length;
        *valid = true;
    }
    litryn_vector_destroy(&read);
    return status;
}

litryn_result litryn_line_evaluate(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   litryn_authored_handle value, unsigned accepted,
                                   const litryn_line_names *lines,
                                   const litryn_quantity_names *numbers, litryn_flow_budget *budget,
                                   litryn_stop_table *stops, litryn_line_value *line,
                                   litryn_line_evaluation *out)
{
    if (!source || !authored || !stops || !line || !out)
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
                      .budget = budget,
                      .stops = stops};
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
            TRY(lines->resolve(lines->user, value, stops, line, &found));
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
        litryn_authored_entry field;
        TRY(litryn_authored_result_entry(authored, value, i, &field));
        char key[64];
        litryn_authored_handle written;
        TRY(field_of(&r, value, i, key, &written));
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
        out->bindings[part] = field.target;
        out->values[part] = written;
    }
    /* Every part is a line's: each is one the option accepts, and well formed. */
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
                TRY(line_length(&r, h, false, accepted & LITRYN_LINE_EM, &line->width, &valid));
                break;
            case LITRYN_LINE_OFFSET:
                TRY(line_length(&r, h, true, accepted & LITRYN_LINE_EM, &line->offset, &valid));
                break;
            case LITRYN_LINE_DASH:
                TRY(line_dash(&r, lines, h, line, &valid));
                break;
            case LITRYN_LINE_CAP:
                TRY(line_word(&r, lines, LITRYN_LINE_CAP, h, &line->cap, &valid));
                break;
            case LITRYN_LINE_JOIN:
                TRY(line_word(&r, lines, LITRYN_LINE_JOIN, h, &line->join, &valid));
                break;
            case LITRYN_LINE_ALIGN:
                TRY(line_word(&r, lines, LITRYN_LINE_ALIGN, h, &line->align, &valid));
                break;
            case LITRYN_LINE_START:
                TRY(line_word(&r, lines, LITRYN_LINE_START, h, &line->start, &valid));
                break;
            case LITRYN_LINE_END:
                TRY(line_word(&r, lines, LITRYN_LINE_END, h, &line->end, &valid));
                break;
            case LITRYN_LINE_SKIP:
            {
                litryn_authored_node_info b;
                TRY(litryn_authored_result_node(authored, h, &b));
                litryn_u32 scalar = 0;
                valid = !b.issue_count && b.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL;
                if (valid)
                {
                    TRY(litryn_authored_result_scalar(authored, h, &scalar));
                }
                line->skip = scalar != 0;
                break;
            }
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
    line->written |= line_em(line);
    out->outcome = LITRYN_LINE_EVALUATED;
    return LITRYN_OK;
}
