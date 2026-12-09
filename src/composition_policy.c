#include "composition_policy.h"
#include "fragment_measure.h"
#include <string.h>

/* Automatic hyphenation breaks Latin text within one face. An authored soft hyphen (`\\-`, or
 * U+00AD in the source) is a break wherever the author put one, hyphenation on or off. */
static bool available(litryn_line_discretionary_trigger trigger, const litryn_typesetting_run *left,
                      const litryn_typesetting_run *right)
{
    if (trigger == LITRYN_LINE_DISCRETIONARY_SOFT_HYPHEN)
    {
        return left != NULL;
    }
    return trigger == LITRYN_LINE_DISCRETIONARY_AUTOMATIC_HYPHENATION && left && right &&
           left->direction == LITRYN_TYPESETTING_LTR &&
           right->direction == LITRYN_TYPESETTING_LTR && !memcmp(left->script.tag, "Latn", 4) &&
           !memcmp(right->script.tag, "Latn", 4) && left->face.value == right->face.value;
}

/* The line ends in U+2010: inserted at an automatic break, or in place of the soft hyphen,
 * which the left side consumes whole. Both depend only on the break's own facts. */
static litryn_line_discretionary_transform
hyphen_transform(litryn_line_discretionary_trigger trigger, size_t boundary, size_t trigger_start,
                 size_t trigger_length)
{
    const bool soft = trigger == LITRYN_LINE_DISCRETIONARY_SOFT_HYPHEN;
    return (litryn_line_discretionary_transform){
        .left = {.logical_start = soft ? trigger_start : boundary,
                 .logical_length = soft ? trigger_length : 0,
                 .utf8 = (const unsigned char *)"\xe2\x80\x90",
                 .length = 3},
        .right = {.logical_start = boundary}};
}

litryn_result litryn_prose_hyphen(void *user, const litryn_line_discretionary_policy_request *q,
                                  litryn_line_discretionary_transform *out, bool *is_available)
{
    (void)user;
    *is_available = available(q->trigger, q->left_run, q->right_run);
    *out = *is_available
               ? hyphen_transform(q->trigger, q->boundary, q->trigger_start, q->trigger_length)
               : (litryn_line_discretionary_transform){0};
    return LITRYN_OK;
}

litryn_result litryn_prose_hyphen_intrinsic(void *user,
                                            const litryn_discretionary_intrinsic_request *q,
                                            litryn_discretionary_intrinsic_certificate *out)
{
    (void)user;
    /* Eligibility and the transform (a zero-consumption insertion, or the soft hyphen's own
     * scalar replaced) depend only on the supplied boundary, trigger and run facts, never line
     * start or incoming-prefix floor. Font coverage, shaping and splice safety remain ordinary
     * preparation/replay obligations. */
    const bool is_available = available(q->trigger, q->left_run, q->right_run);
    *out = (litryn_discretionary_intrinsic_certificate){
        .kind = is_available ? LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM
                             : LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE,
        .bounded_floor_valid = true};
    if (is_available)
    {
        out->transform =
            hyphen_transform(q->trigger, q->boundary, q->trigger_start, q->trigger_length);
    }
    return LITRYN_OK;
}

/* Word-spacing capacities are rounded from each original natural native advance.
 * The service owns suppression, final-line handling and exact distribution. */
litryn_result litryn_prose_spacing(void *user, const litryn_spacing_policy_request *q,
                                   litryn_spacing_capacity *out)
{
    const litryn_composition_spec *policy = user;
    litryn_spacing_capacity capacity = {0};
    if (!q->line_end_suppressed && q->design_advance > 0)
    {
        litryn_layout_unit size;
        litryn_layout_unit natural;
        litryn_result s = litryn_layout_from_length(q->key.size, &size);
        if (s != LITRYN_OK)
        {
            return s;
        }
        s = litryn_layout_scale_advance(q->design_advance, size, q->units_per_em, &natural);
        if (s != LITRYN_OK)
        {
            return s;
        }
        s = litryn_layout_scale_ratio(natural, LITRYN_RANGE_STRETCH(policy->word_spacing), 100,
                                      &capacity.stretch);
        if (s != LITRYN_OK)
        {
            return s;
        }
        s = litryn_layout_scale_ratio(natural, LITRYN_RANGE_SHRINK(policy->word_spacing), 100,
                                      &capacity.shrink);
        if (s != LITRYN_OK)
        {
            return s;
        }
        capacity.adjustable = true;
    }
    *out = capacity;
    return LITRYN_OK;
}

litryn_result litryn_prose_spacing_intrinsic(void *user, const litryn_spacing_intrinsic_request *q,
                                             litryn_spacing_intrinsic_certificate *out)
{
    /* The ordinary profile depends only on size/design advance/upem and suppression.
     * No line identity, ordinal, text context, origin or bidi fact changes capacity. */
    const litryn_spacing_policy_request ordinary = {
        .key = q->key, .design_advance = q->design_advance, .units_per_em = q->units_per_em};
    litryn_spacing_intrinsic_certificate certificate = {.suppressed_valid = true};
    litryn_result r = litryn_prose_spacing(user, &ordinary, &certificate.capacity);
    if (r != LITRYN_OK)
    {
        return r;
    }
    certificate.unsuppressed_valid = true;
    *out = certificate;
    return LITRYN_OK;
}

static bool latin_run(litryn_typesetting_script script, litryn_typesetting_direction direction,
                      litryn_typesetting_face face, litryn_u32 upem)
{
    return !memcmp(script.tag, "Latn", 4) && direction == LITRYN_TYPESETTING_LTR && face.value &&
           upem;
}

litryn_result litryn_prose_expansion(void *user, const litryn_font_expansion_policy_request *q,
                                     litryn_font_expansion_limit *out)
{
    const litryn_composition_spec *policy = user;
    *out = (litryn_font_expansion_limit){0};
    if (latin_run(q->script, q->shaping_direction, q->face, q->units_per_em))
    {
        *out = (litryn_font_expansion_limit){true, LITRYN_RANGE_STRETCH(policy->glyph_scaling),
                                             LITRYN_RANGE_SHRINK(policy->glyph_scaling)};
    }
    return LITRYN_OK;
}

static bool tracking_cluster_eligible(const litryn_tracking_cluster *c)
{
    return latin_run(c->script, c->shaping_direction, c->face, c->units_per_em) &&
           c->final_direction == LITRYN_TYPESETTING_LTR && !(c->final_level & 1u) &&
           c->origin_mask == LITRYN_FONT_EXPANSION_ORIGINAL && c->logical_length &&
           c->display_length && !(c->display_length == 1 && c->display_utf8[0] == ' ') &&
           c->design_advance > 0 && c->natural_advance > 0;
}

static const litryn_prose_face_space *face_space(const litryn_prose_letter_spacing *p,
                                                 litryn_typesetting_face face)
{
    size_t low = 0;
    size_t high = p->face_count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (p->faces[mid].face.value == face.value)
        {
            return &p->faces[mid];
        }
        if (p->faces[mid].face.value < face.value)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return NULL;
}

litryn_result litryn_prose_tracking(void *user, const litryn_tracking_policy_request *q,
                                    litryn_tracking_capacity *out)
{
    const litryn_prose_letter_spacing *policy = user;
    litryn_tracking_capacity result = {0};
    const litryn_prose_face_space *space = face_space(policy, q->left.face);
    if (!tracking_cluster_eligible(&q->left) || !tracking_cluster_eligible(&q->right) ||
        q->left.face.value != q->right.face.value ||
        q->left.units_per_em != q->right.units_per_em || !space || space->space_advance <= 0 ||
        !space->units_per_em)
    {
        *out = result;
        return LITRYN_OK;
    }
    bool same_size;
    litryn_result r = litryn_quantity_equal(
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = q->left.key.size},
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = q->right.key.size},
        &same_size);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (same_size)
    {
        litryn_layout_unit size;
        litryn_layout_unit natural;
        r = litryn_layout_from_length(q->left.key.size, &size);
        if (r == LITRYN_OK)
        {
            r = litryn_layout_scale_advance(space->space_advance, size, space->units_per_em,
                                            &natural);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_layout_scale_ratio(natural,
                                          LITRYN_RANGE_STRETCH(policy->spec->letter_spacing), 10000,
                                          &result.stretch);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_layout_scale_ratio(
                natural, LITRYN_RANGE_SHRINK(policy->spec->letter_spacing), 10000, &result.shrink);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        result.adjustable = true;
    }
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_prose_desired(void *user, const litryn_desired_request *q,
                                   litryn_desired_spacing *out)
{
    const litryn_prose_letter_spacing *policy = user;
    const litryn_i32 share = policy->spec->letter_spacing[LITRYN_RANGE_DESIRED];
    *out = (litryn_desired_spacing){.word = policy->spec->word_spacing[LITRYN_RANGE_DESIRED] - 100};
    const litryn_prose_face_space *space = face_space(policy, q->face);
    if (!share || q->tab || q->drop_cap ||
        !latin_run(q->script, q->shaping_direction, q->face, q->units_per_em) || !space ||
        space->space_advance <= 0 || !space->units_per_em)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit size;
    litryn_layout_unit natural;
    litryn_layout_unit amount;
    litryn_result r = litryn_layout_from_length(q->key.size, &size);
    if (r == LITRYN_OK)
    {
        r = litryn_layout_scale_advance(space->space_advance, size, space->units_per_em, &natural);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_layout_scale_ratio(natural, (litryn_u64)(share < 0 ? -share : share), 10000,
                                      &amount);
    }
    if (r == LITRYN_OK)
    {
        out->letter = share < 0 ? -amount : amount;
    }
    return r;
}

#ifdef LITRYN_TEXT_OPTIMIZER
litryn_result litryn_prose_expansion_intrinsic(void *user,
                                               const litryn_font_expansion_intrinsic_request *q,
                                               litryn_font_expansion_intrinsic_certificate *out)
{
    /* Ppm eligibility excludes slice advances, ordinals and candidate widths. */
    litryn_font_expansion_intrinsic_certificate result = {.certified = true};
    const litryn_font_expansion_policy_request ordinary = {.script = q->script,
                                                           .shaping_direction =
                                                               q->shaping_direction,
                                                           .face = q->face,
                                                           .units_per_em = q->units_per_em};
    litryn_result r = litryn_prose_expansion(user, &ordinary, &result.limit);
    if (r == LITRYN_OK)
    {
        *out = result;
    }
    return r;
}

static litryn_tracking_cluster tracking_identity(litryn_tracking_intrinsic_cluster c)
{
    return (litryn_tracking_cluster){.display_utf8 = c.display_utf8,
                                     .display_length = c.display_length,
                                     .logical_start = c.logical_start,
                                     .logical_length = c.logical_length,
                                     .origin_mask = c.origin_mask,
                                     .key = c.key,
                                     .face = c.face,
                                     .script = c.script,
                                     .shaping_direction = c.shaping_direction,
                                     .final_direction = c.final_direction,
                                     .final_level = c.final_level,
                                     .units_per_em = c.units_per_em,
                                     .design_advance = c.design_advance,
                                     .natural_advance = c.natural_advance};
}

litryn_result litryn_prose_tracking_intrinsic(void *user,
                                              const litryn_tracking_intrinsic_request *q,
                                              litryn_tracking_intrinsic_certificate *out)
{
    /* No expanded advance/scale participates in eligibility or the space's size. */
    const litryn_tracking_policy_request ordinary = {.left = tracking_identity(q->left),
                                                     .right = tracking_identity(q->right)};
    litryn_tracking_intrinsic_certificate result = {.certified = true};
    litryn_result r = litryn_prose_tracking(user, &ordinary, &result.capacity);
    if (r == LITRYN_OK)
    {
        *out = result;
    }
    return r;
}
#endif

/* microtype's default protrusion (TEXT_COMPOSITION "Optical margin alignment"): its `default` and
 * `T1-default` lists, which a Unicode (TU) font takes, and the accented letters its TU character
 * inheritance gives their base letter's amounts; U+2010 and U+00AD take the hyphen's. Thousandths
 * of the cluster's unexpanded advance at its line's left and right edges, sorted by scalar. */
static const struct
{
    litryn_u32 scalar;
    unsigned short left, right;
} protrusions[] = {{0x0021, 0, 100},   {0x0025, 50, 50},   {0x0028, 100, 0},   {0x0029, 0, 200},
                   {0x002A, 200, 200}, {0x002B, 250, 250}, {0x002C, 0, 500},   {0x002D, 500, 500},
                   {0x002E, 0, 700},   {0x002F, 100, 200}, {0x0031, 50, 50},   {0x0034, 50, 50},
                   {0x0037, 50, 50},   {0x003A, 0, 500},   {0x003B, 0, 300},   {0x003C, 200, 100},
                   {0x003E, 100, 200}, {0x003F, 0, 100},   {0x0040, 50, 50},   {0x0041, 50, 50},
                   {0x0046, 0, 50},    {0x004A, 50, 0},    {0x004B, 0, 50},    {0x004C, 0, 50},
                   {0x0054, 50, 50},   {0x0056, 50, 50},   {0x0057, 50, 50},   {0x0058, 50, 50},
                   {0x0059, 50, 50},   {0x005C, 100, 200}, {0x005F, 100, 100}, {0x006B, 0, 50},
                   {0x0072, 0, 50},    {0x0076, 50, 50},   {0x0077, 50, 50},   {0x0078, 50, 50},
                   {0x0079, 0, 50},    {0x007B, 400, 200}, {0x007D, 200, 400}, {0x007E, 200, 250},
                   {0x00A1, 100, 0},   {0x00AB, 200, 200}, {0x00AD, 500, 500}, {0x00BB, 200, 200},
                   {0x00BF, 100, 0},   {0x00C0, 50, 50},   {0x00C1, 50, 50},   {0x00C2, 50, 50},
                   {0x00C3, 50, 50},   {0x00C4, 50, 50},   {0x00C5, 50, 50},   {0x00C6, 50, 0},
                   {0x00DD, 50, 50},   {0x00FD, 0, 50},    {0x00FF, 0, 50},    {0x0102, 50, 50},
                   {0x0104, 50, 50},   {0x0139, 0, 50},    {0x013D, 0, 50},    {0x0141, 0, 50},
                   {0x0155, 0, 50},    {0x0159, 0, 50},    {0x0162, 50, 50},   {0x0164, 50, 50},
                   {0x0178, 50, 50},   {0x2010, 500, 500}, {0x2013, 200, 200}, {0x2014, 150, 150},
                   {0x2018, 300, 400}, {0x2019, 300, 400}, {0x201A, 400, 400}, {0x201C, 300, 300},
                   {0x201D, 300, 300}, {0x201E, 400, 400}, {0x2039, 400, 300}, {0x203A, 300, 400}};

/* The one scalar a cluster displays, or 0 for none: every scalar the table holds takes at most
 * three bytes, and an overlong form is none. */
static litryn_u32 one_scalar(const unsigned char *s, size_t length)
{
    litryn_u32 scalar = 0;
    if (length == 1 && s[0] < 0x80)
    {
        scalar = s[0];
    }
    else if (length == 2 && (s[0] & 0xe0u) == 0xc0u && (s[1] & 0xc0u) == 0x80u)
    {
        scalar = (litryn_u32)(s[0] & 0x1fu) << 6 | (s[1] & 0x3fu);
        scalar = scalar >= 0x80 ? scalar : 0;
    }
    else if (length == 3 && (s[0] & 0xf0u) == 0xe0u && (s[1] & 0xc0u) == 0x80u &&
             (s[2] & 0xc0u) == 0x80u)
    {
        scalar =
            (litryn_u32)(s[0] & 0x0fu) << 12 | (litryn_u32)(s[1] & 0x3fu) << 6 | (s[2] & 0x3fu);
        scalar = scalar >= 0x800 ? scalar : 0;
    }
    return scalar;
}

static litryn_layout_unit optical_allowance(const unsigned char *display, size_t length,
                                            litryn_typesetting_script script,
                                            litryn_typesetting_face face,
                                            litryn_layout_unit natural, bool right)
{
    /* Every edge of a line search asks this for both of the line's edges. */
    if (natural <= 0 || !face.value ||
        (memcmp(script.tag, "Latn", 4) && memcmp(script.tag, "Zyyy", 4)))
    {
        return 0;
    }
    const litryn_u32 scalar = one_scalar(display, length);
    size_t low = 0;
    size_t high = sizeof(protrusions) / sizeof(*protrusions);
    while (scalar && low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (protrusions[mid].scalar < scalar)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (!scalar || low == sizeof(protrusions) / sizeof(*protrusions) ||
        protrusions[low].scalar != scalar)
    {
        return 0;
    }
    const litryn_layout_unit t = right ? protrusions[low].right : protrusions[low].left;
    /* floor(natural x t / 1000) without forming the product. */
    return natural / 1000 * t + natural % 1000 * t / 1000;
}

#ifdef LITRYN_TEXT_OPTIMIZER
litryn_result litryn_prose_fitting_intrinsic(void *user, const litryn_fitting_intrinsic_request *q,
                                             litryn_fitting_intrinsic_certificate *out)
{
    const litryn_composition_spec *policy = user;
    *out = (litryn_fitting_intrinsic_certificate){.certified = true,
                                                  .allowance = {.justify = policy->justify}};
    if (!q->empty)
    {
        out->allowance.left =
            optical_allowance(q->left.display_utf8, q->left.display_length, q->left.script,
                              q->left.face, q->left.natural_advance, false);
        out->allowance.right =
            optical_allowance(q->right.display_utf8, q->right.display_length, q->right.script,
                              q->right.face, q->right.natural_advance, true);
    }
    return LITRYN_OK;
}
#endif

litryn_result litryn_prose_protrusion(void *user, const litryn_margin_protrusion_policy_request *q,
                                      litryn_margin_protrusion_limit *out)
{
    (void)user;
    const litryn_layout_unit amount = optical_allowance(
        q->display_utf8, q->display_length, q->geometry.script, q->geometry.face,
        q->geometry.natural_advance, q->geometry.side == LITRYN_MARGIN_PROTRUSION_RIGHT);
    /* Final service validates this stable amount against actual expanded bounds;
     * it is never clamped down on failure. */
    *out = (litryn_margin_protrusion_limit){.enabled = amount != 0, .amount = amount};
    return LITRYN_OK;
}

litryn_result litryn_prose_fitting(void *user, const litryn_optical_fitting_request *q,
                                   litryn_optical_fitting_allowance *out)
{
    const litryn_composition_spec *policy = user;
    const litryn_line_compose_view *v = q->composition;
    if (q->line >= v->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_compose_line *line = &v->lines[q->line];
    size_t left = SIZE_MAX;
    size_t right = SIZE_MAX;
    for (size_t i = 0; i < line->visual_cluster_count; ++i)
    {
        const size_t ci = litryn_line_compose_visual_at(v, line->first_visual_cluster + i);
        if (ci >= q->first_suppressed && ci < q->after_suppressed)
        {
            continue;
        }
        if (litryn_line_compose_cluster_at(v, ci).display_length)
        {
            if (left == SIZE_MAX)
            {
                left = ci;
            }
            right = ci;
        }
    }
    litryn_optical_fitting_allowance result = {.justify = policy->justify};
    const size_t edges[2] = {left, right};
    for (size_t side = 0; side < 2; ++side)
    {
        if (edges[side] == SIZE_MAX)
        {
            continue;
        }
        const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(v, edges[side]);
        const litryn_line_compose_cluster *c = &cv;
        const litryn_line_compose_run *run = litryn_line_compose_run_at(v, c->run).record;
        litryn_fragment_measurement measured;
        litryn_result r = litryn_fragment_measure(v, run, edges[side], 1, 1, &measured);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const litryn_layout_unit amount =
            optical_allowance(litryn_line_compose_text(v, c->display_start), c->display_length,
                              run->script, run->face, measured.advance, side != 0);
        if (side)
        {
            result.right = amount;
        }
        else
        {
            result.left = amount;
        }
    }
    if (result.left || result.right)
    {
        /* This first profile certifies only nonbacktracking horizontal pens. */
        for (size_t i = 0; i < line->run_count; ++i)
        {
            const litryn_line_compose_run_ref run =
                litryn_line_compose_run_at(v, line->first_run + i);
            const litryn_typesetting_glyph *glyphs = litryn_line_compose_glyphs(v, run.first_glyph);
            for (size_t j = 0; j < run.record->glyph_count; ++j)
            {
                if (glyphs[j].x_advance < 0)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
    }
    *out = result;
    return LITRYN_OK;
}
