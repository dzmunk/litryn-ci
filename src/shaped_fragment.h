#ifndef LITRYN_SHAPED_FRAGMENT_H
#define LITRYN_SHAPED_FRAGMENT_H
#include "layout_unit.h"
#include "typesetting.h"

/* Measurement identity, independent of final line/bidi publication. Origin bits
 * are 1=original, 2=replacement, 4=insertion. No glyph pointers or font tokens. */
typedef struct litryn_shaped_fragment
{
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction;
    litryn_u32 units_per_em, origin_mask;
    int64_t design_advance;
    litryn_layout_unit base_advance;
} litryn_shaped_fragment;

/* A measurement group's edge beside a line's original text (PARAGRAPH_OPTIMIZATION "Measurement
 * groups"): a reshaped patch's glyphs next to it from original typesetting run `run`, measured with
 * that run's slice of the line: their design advances summed, and that sum's rounded magnitude,
 * which the patch's own width counts. run SIZE_MAX: no such glyphs. */
typedef struct litryn_flow_join
{
    size_t run;
    int64_t design;
    litryn_layout_unit width;
} litryn_flow_join;

typedef litryn_result (*litryn_shaped_fragment_fn)(void *, const litryn_shaped_fragment *, size_t);

/* Neutral immutable physical-cluster facts; no derived tracking policy types. */
typedef struct litryn_shaped_cluster
{
    litryn_shaped_fragment geometry;
    const unsigned char *display_utf8;
    size_t display_length, logical_start, logical_length;
    unsigned char affinity, level;
    litryn_typesetting_direction direction;
    litryn_u32 left_glyph, right_glyph; /* Its first and last glyphs in visual order. */
} litryn_shaped_cluster;

/* A run's fixed letter spacing (LANGUAGE §6, `tracking`) per tracked cluster: its key's em
 * coefficient of its materialized size, rounded once; zero for none. */
static inline litryn_result litryn_fixed_tracking_amount(const litryn_typesetting_key *key,
                                                         litryn_layout_unit *out)
{
    if (!key || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (key->tracking.numerator == 0)
    {
        *out = 0;
        return LITRYN_OK;
    }
    litryn_layout_unit size;
    litryn_layout_unit amount;
    litryn_result status = litryn_layout_from_length(key->size, &size);
    if (status == LITRYN_OK)
    {
        status = litryn_layout_scale_ratio(size, key->tracking.numerator, key->tracking.denominator,
                                           &amount);
    }
    if (status == LITRYN_OK)
    {
        *out = key->tracking.negative ? -amount : amount;
    }
    return status;
}

/* One piece of a line (original text or a reshaped patch): the amounts of its tracked clusters,
 * the last one's, and whether it has one. */
typedef struct litryn_fixed_tracking_span
{
    litryn_layout_unit sum, last;
    bool any;
} litryn_fixed_tracking_span;

/* A line of consecutive pieces, NULL ones skipped: their sums, less the line's last tracked
 * cluster's amount, which takes none. */
static inline litryn_result litryn_fixed_tracking_join(const litryn_fixed_tracking_span *const *p,
                                                       size_t count, litryn_layout_unit *out)
{
    int64_t sum = 0;
    int64_t last = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (!p[i])
        {
            continue;
        }
        if ((p[i]->sum > 0 && sum > INT64_MAX - p[i]->sum) ||
            (p[i]->sum < 0 && sum < INT64_MIN - p[i]->sum))
        {
            return LITRYN_ERROR_LIMIT;
        }
        sum += p[i]->sum;
        last = p[i]->any ? p[i]->last : last;
    }
    if ((last < 0 && sum > INT64_MAX + last) || (last > 0 && sum < INT64_MIN + last))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = sum - last;
    return LITRYN_OK;
}

/* A word space's desired spacing: its natural advance, round(design × size / upem), times the
 * desired percent less 100% (`word`), rounded once (nearest, ties even, symmetric about zero). */
static inline litryn_result litryn_desired_space_amount(int64_t design,
                                                        const litryn_typesetting_key *key,
                                                        litryn_u32 units_per_em, litryn_i32 word,
                                                        litryn_layout_unit *out)
{
    *out = 0;
    if (!word || design <= 0 || !units_per_em)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit size;
    litryn_layout_unit natural;
    litryn_layout_unit amount;
    litryn_result status = litryn_layout_from_length(key->size, &size);
    if (status == LITRYN_OK)
    {
        status = litryn_layout_scale_advance(design, size, units_per_em, &natural);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_layout_scale_ratio(natural, (litryn_u64)(word > 0 ? word : -word), 100, &amount);
    }
    if (status == LITRYN_OK)
    {
        *out = word > 0 ? amount : -amount;
    }
    return status;
}

/* Whether a cluster takes desired letter spacing with a neighbour of the same class: one of a run
 * with some, with logical and displayed text other than a word space, wholly original, and a
 * positive design and natural advance. */
static inline litryn_result litryn_desired_letter_eligible(const litryn_typesetting_key *key,
                                                           litryn_u32 units_per_em, int64_t design,
                                                           bool text, bool original, bool *out)
{
    *out = false;
    if (!text || !original || design <= 0 || !units_per_em)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit size;
    litryn_layout_unit natural;
    litryn_result status = litryn_layout_from_length(key->size, &size);
    if (status == LITRYN_OK)
    {
        status = litryn_layout_scale_advance(design, size, units_per_em, &natural);
    }
    *out = status == LITRYN_OK && natural > 0;
    return status;
}

/* Two adjacent eligible clusters take their runs' desired letter spacing when the runs share face,
 * units per em, size and amount: one amount, after the first (LANGUAGE §6). */
typedef struct litryn_desired_class
{
    litryn_typesetting_face face;
    litryn_u32 units_per_em;
    litryn_quantity_length size;
    litryn_layout_unit letter;
} litryn_desired_class;

static inline litryn_result litryn_desired_pair(const litryn_desired_class *a,
                                                const litryn_desired_class *z,
                                                litryn_layout_unit *out)
{
    *out = 0;
    if (!a->letter || a->letter != z->letter || a->face.value != z->face.value ||
        a->units_per_em != z->units_per_em)
    {
        return LITRYN_OK;
    }
    bool same = false;
    const litryn_result status = litryn_quantity_equal(
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a->size},
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = z->size}, &same);
    *out = same ? a->letter : 0;
    return status;
}
#endif
