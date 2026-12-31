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
    *is_available = available(q->trigger, q->left_run.record, q->right_run.record);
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
    const bool is_available = available(q->trigger, q->left_run.record, q->right_run.record);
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
 * `T1-default` lists, which a Unicode (TU) font takes, but for the digits, all of which stand at
 * the margin, and the accented letters its TU character inheritance gives their base letter's
 * amounts; U+2010 and U+00AD take the hyphen's. Thousandths of the cluster's unexpanded advance at
 * its line's left and right edges, sorted by scalar. */
static const struct
{
    litryn_u32 scalar;
    unsigned short left, right;
} protrusions[] = {{0x0021, 0, 100},   {0x0025, 50, 50},   {0x0028, 100, 0},   {0x0029, 0, 200},
                   {0x002A, 200, 200}, {0x002B, 250, 250}, {0x002C, 0, 500},   {0x002D, 500, 500},
                   {0x002E, 0, 700},   {0x002F, 100, 200}, {0x003A, 0, 500},   {0x003B, 0, 300},
                   {0x003C, 200, 100}, {0x003E, 100, 200}, {0x003F, 0, 100},   {0x0040, 50, 50},
                   {0x0041, 50, 50},   {0x0046, 0, 50},    {0x004A, 50, 0},    {0x004B, 0, 50},
                   {0x004C, 0, 50},    {0x0054, 50, 50},   {0x0056, 50, 50},   {0x0057, 50, 50},
                   {0x0058, 50, 50},   {0x0059, 50, 50},   {0x005C, 100, 200}, {0x005F, 100, 100},
                   {0x006B, 0, 50},    {0x0072, 0, 50},    {0x0076, 50, 50},   {0x0077, 50, 50},
                   {0x0078, 50, 50},   {0x0079, 0, 50},    {0x007B, 400, 200}, {0x007D, 200, 400},
                   {0x007E, 200, 250}, {0x00A1, 100, 0},   {0x00AB, 200, 200}, {0x00AD, 500, 500},
                   {0x00BB, 200, 200}, {0x00BF, 100, 0},   {0x00C0, 50, 50},   {0x00C1, 50, 50},
                   {0x00C2, 50, 50},   {0x00C3, 50, 50},   {0x00C4, 50, 50},   {0x00C5, 50, 50},
                   {0x00C6, 50, 0},    {0x00DD, 50, 50},   {0x00FD, 0, 50},    {0x00FF, 0, 50},
                   {0x0102, 50, 50},   {0x0104, 50, 50},   {0x0139, 0, 50},    {0x013D, 0, 50},
                   {0x0141, 0, 50},    {0x0155, 0, 50},    {0x0159, 0, 50},    {0x0162, 50, 50},
                   {0x0164, 50, 50},   {0x0178, 50, 50},   {0x2010, 500, 500}, {0x2013, 200, 200},
                   {0x2014, 150, 150}, {0x2018, 300, 400}, {0x2019, 300, 400}, {0x201A, 400, 400},
                   {0x201C, 300, 300}, {0x201D, 300, 300}, {0x201E, 400, 400}, {0x2039, 400, 300},
                   {0x203A, 300, 400}};

/* The one scalar a cluster displays, or 0 for none; an overlong form is none. */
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
    else if (length == 4 && (s[0] & 0xf8u) == 0xf0u && (s[1] & 0xc0u) == 0x80u &&
             (s[2] & 0xc0u) == 0x80u && (s[3] & 0xc0u) == 0x80u)
    {
        scalar = (litryn_u32)(s[0] & 0x07u) << 18 | (litryn_u32)(s[1] & 0x3fu) << 12 |
                 (litryn_u32)(s[2] & 0x3fu) << 6 | (s[3] & 0x3fu);
        scalar = scalar >= 0x10000 && scalar <= 0x10ffff ? scalar : 0;
    }
    return scalar;
}

/* An edge cluster's facts, as the fitting and protrusion requests give them. */
typedef struct edge_cluster
{
    const unsigned char *display;
    size_t length;
    litryn_typesetting_script script;
    litryn_typesetting_face face;
    litryn_u32 left_glyph, right_glyph; /* Its first and last glyphs in visual order. */
    int64_t design;                     /* Its design advance. */
    litryn_layout_unit natural;         /* Its unexpanded advance. */
} edge_cluster;

/* What the face's own margin data says of a glyph: NULL where it lists nothing. */
static const litryn_typesetting_margin_glyph *
font_margin(const litryn_prose_margins *m, litryn_typesetting_face face, litryn_u32 glyph)
{
    size_t low = 0;
    size_t high = m->face_count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (m->faces[mid].face.value < face.value)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (low == m->face_count || m->faces[low].face.value != face.value)
    {
        return NULL;
    }
    const litryn_typesetting_margin_glyph *glyphs = m->faces[low].glyphs;
    const size_t count = m->faces[low].count;
    low = 0;
    high = count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (glyphs[mid].glyph < glyph)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low < count && glyphs[low].glyph == glyph ? &glyphs[low] : NULL;
}

/* floor(natural x t / 1000) without forming the product. */
static litryn_layout_unit thousandths(litryn_layout_unit natural, litryn_layout_unit t)
{
    return natural / 1000 * t + natural % 1000 * t / 1000;
}

/* microtype's amount for the one scalar a cluster displays, in thousandths; *listed false where
 * the table holds none. */
static unsigned short default_amount(litryn_u32 scalar, bool right, bool *listed)
{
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
    *listed = scalar && low < sizeof(protrusions) / sizeof(*protrusions) &&
              protrusions[low].scalar == scalar;
    return !*listed ? 0 : right ? protrusions[low].right : protrusions[low].left;
}

/* What an edge hangs by: whose amount, and that in thousandths of its cluster's unexpanded advance,
 * a font's own in design units of its design advance. */
typedef struct edge_hang
{
    litryn_margin_protrusion_source source;
    int64_t amount;
} edge_hang;

/* microtype's, in Latin or Common text. */
static edge_hang default_hang(const unsigned char *display, size_t length,
                              litryn_typesetting_script script, bool right)
{
    bool listed = false;
    const unsigned short t = memcmp(script.tag, "Latn", 4) && memcmp(script.tag, "Zyyy", 4)
                                 ? 0
                                 : default_amount(one_scalar(display, length), right, &listed);
    return (edge_hang){
        listed ? LITRYN_MARGIN_PROTRUSION_DEFAULT : LITRYN_MARGIN_PROTRUSION_NO_SOURCE, t};
}

/* microtype's amount alone, the whole of a paragraph whose faces have no margin data. */
static litryn_layout_unit default_allowance(const unsigned char *display, size_t length,
                                            litryn_typesetting_script script,
                                            litryn_typesetting_face face,
                                            litryn_layout_unit natural, bool right,
                                            litryn_margin_protrusion_source *source)
{
    /* Every edge of a line search asks this for both of the line's edges. */
    *source = LITRYN_MARGIN_PROTRUSION_NO_SOURCE;
    if (natural <= 0 || !face.value)
    {
        return 0;
    }
    const edge_hang hang = default_hang(display, length, script, right);
    *source = hang.source;
    return thousandths(natural, hang.amount);
}

/* Whether a paragraph's edges may take other amounts than microtype's. */
static bool margins_in_use(const litryn_prose_margins *m)
{
    return m && (m->face_count || m->amount_count);
}

/* The table's entry for the one scalar a cluster displays: NULL where it lists none. */
static const litryn_protrusion_amount *table_amount(const litryn_prose_margins *m,
                                                    const edge_cluster *e)
{
    const litryn_u32 scalar = m->amount_count ? one_scalar(e->display, e->length) : 0;
    size_t low = 0;
    size_t high = scalar ? m->amount_count : 0;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (m->amounts[mid].scalar < scalar)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return scalar && low < m->amount_count && m->amounts[low].scalar == scalar ? &m->amounts[low]
                                                                               : NULL;
}

/* What an edge hangs by where other amounts than microtype's may apply (litryn_prose_margins). */
static edge_hang margin_hang(const litryn_prose_margins *m, const edge_cluster *e, bool right)
{
    const litryn_protrusion_amount *table = m ? table_amount(m, e) : NULL;
    const unsigned short set = !table  ? LITRYN_PROTRUSION_UNSET
                               : right ? table->right
                                       : table->left;
    if (set != LITRYN_PROTRUSION_UNSET)
    {
        return (edge_hang){LITRYN_MARGIN_PROTRUSION_AMOUNTS, set}; /* In any script. */
    }
    const litryn_u32 glyph = right ? e->right_glyph : e->left_glyph;
    const litryn_typesetting_margin_glyph *font =
        m && m->face_count && glyph != UINT32_MAX ? font_margin(m, e->face, glyph) : NULL;
    if (font &&
        (font->listed & (right ? LITRYN_TYPESETTING_MARGIN_RIGHT : LITRYN_TYPESETTING_MARGIN_LEFT)))
    {
        return (edge_hang){LITRYN_MARGIN_PROTRUSION_FONT, right ? font->right : font->left};
    }
    return default_hang(e->display, e->length, e->script, right);
}

/* An edge's hang before any cap, and which amounts set it. */
static litryn_layout_unit edge_amount(const litryn_prose_margins *m, const edge_cluster *e,
                                      bool right, litryn_margin_protrusion_source *source)
{
    *source = LITRYN_MARGIN_PROTRUSION_NO_SOURCE;
    /* Every edge of a line search asks this for both of the line's edges. */
    if (e->natural <= 0 || !e->face.value)
    {
        return 0;
    }
    const edge_hang hang = margin_hang(m, e, right);
    *source = hang.source;
    if (hang.source != LITRYN_MARGIN_PROTRUSION_FONT)
    {
        return thousandths(e->natural, hang.amount);
    }
    if (e->design <= 0 || e->design > INT32_MAX)
    {
        return 0;
    }
    /* Its share of the cluster's design advance, floor(natural x hang / design), so a cluster's two
     * hangs together never pass its advance where the font's do not. */
    const int64_t share = hang.amount < e->design ? hang.amount : e->design;
    return e->natural / e->design * share + e->natural % e->design * share / e->design;
}

litryn_result litryn_prose_digits_hang(void *user, const litryn_label_question *q,
                                       litryn_typesetting_face face,
                                       const litryn_typesetting_digit_glyphs *digits,
                                       litryn_u16 *own)
{
    static const unsigned char ten[] = "0123456789";
    const litryn_prose_face_reader *faces = user;
    const litryn_u64 table = q->composition->protrusion_amounts;
    litryn_prose_face_margins margins = {.face = face};
    const litryn_result read = faces->read(faces->user, face, &margins.glyphs, &margins.count);
    if (read != LITRYN_OK)
    {
        return read;
    }
    litryn_prose_margins m = {.faces = &margins, .face_count = margins.count != 0};
    if (table &&
        !litryn_protrusion_find(litryn_typography_protrusion_tables(q->typography), table,
                                &m.amounts, &m.amount_count) &&
        !litryn_protrusion_find(q->amounts, table, &m.amounts, &m.amount_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    edge_hang zero[2] = {{0}};
    *own = 0;
    for (unsigned d = 0; d < LITRYN_TYPESETTING_DIGITS; ++d)
    {
        const edge_cluster e = {.display = ten + d,
                                .length = 1,
                                .script = {{'L', 'a', 't', 'n'}}, /* Where microtype's hang. */
                                .face = face,
                                .left_glyph = digits->glyph[d],
                                .right_glyph = digits->glyph[d]};
        for (size_t side = 0; side < 2; ++side)
        {
            const edge_hang hang = margin_hang(&m, &e, side != 0);
            zero[side] = d ? zero[side] : hang;
            /* Whose amount is nothing says nothing of the line. */
            if (hang.amount != zero[side].amount ||
                (hang.amount && hang.source != zero[side].source))
            {
                *own |= (litryn_u16)(1u << d);
            }
        }
    }
    return LITRYN_OK;
}

/* An edge's hang where other amounts than microtype's may apply (microtype's are at most 700
 * thousandths, a cluster's two at most its advance): at most what the glyph keeps at the narrowest
 * glyph scaling (98%), so it never passes the expanded cluster; the right edge of a line's only
 * cluster takes at most what its left edge leaves of its advance. */
static litryn_layout_unit optical_allowance(const litryn_prose_margins *m, const edge_cluster *e,
                                            bool right, bool alone,
                                            litryn_margin_protrusion_source *source)
{
    litryn_layout_unit amount = edge_amount(m, e, right, source);
    if (!amount)
    {
        return amount;
    }
    const litryn_layout_unit most = e->natural / 50 * 49 + e->natural % 50 * 49 / 50;
    amount = amount < most ? amount : most;
    if (right && alone && amount)
    {
        litryn_margin_protrusion_source left_source;
        litryn_layout_unit left = edge_amount(m, e, false, &left_source);
        left = left < most ? left : most;
        amount = amount < e->natural - left ? amount : e->natural - left;
    }
    return amount;
}

/* A paragraph's fitting before its edges' amounts: whether it justifies, and which edges its other
 * lines hang at. */
static litryn_optical_fitting_allowance paragraph_fitting(const litryn_prose_margins *m)
{
    const litryn_composition_spec *s = m ? m->spec : NULL;
    const litryn_composition_placement at =
        s ? litryn_composition_line_placement(s, m->right_to_left) : LITRYN_COMPOSITION_PLACE_START;
    return (litryn_optical_fitting_allowance){
        .justify = s && s->justify,
        .placement = at == LITRYN_COMPOSITION_PLACE_CENTER ? LITRYN_OPTICAL_FITTING_CENTER
                     : at == LITRYN_COMPOSITION_PLACE_END  ? LITRYN_OPTICAL_FITTING_END
                                                           : LITRYN_OPTICAL_FITTING_START};
}

static edge_cluster intrinsic_edge(const litryn_tracking_intrinsic_cluster *c)
{
    return (edge_cluster){.display = c->display_utf8,
                          .length = c->display_length,
                          .script = c->script,
                          .face = c->face,
                          .left_glyph = c->left_glyph,
                          .right_glyph = c->right_glyph,
                          .design = c->design_advance,
                          .natural = c->natural_advance};
}

#ifdef LITRYN_TEXT_OPTIMIZER
litryn_result litryn_prose_fitting_intrinsic(void *user, const litryn_fitting_intrinsic_request *q,
                                             litryn_fitting_intrinsic_certificate *out)
{
    const litryn_prose_margins *m = user;
    *out = (litryn_fitting_intrinsic_certificate){.certified = true,
                                                  .allowance = paragraph_fitting(m)};
    litryn_margin_protrusion_source source;
    if (!q->empty && !margins_in_use(m))
    {
        out->allowance.left =
            default_allowance(q->left.display_utf8, q->left.display_length, q->left.script,
                              q->left.face, q->left.natural_advance, false, &source);
        out->allowance.right =
            default_allowance(q->right.display_utf8, q->right.display_length, q->right.script,
                              q->right.face, q->right.natural_advance, true, &source);
    }
    else if (!q->empty)
    {
        const edge_cluster left = intrinsic_edge(&q->left);
        const edge_cluster right = intrinsic_edge(&q->right);
        const bool alone = q->left.logical_start == q->right.logical_start &&
                           q->left.logical_length == q->right.logical_length &&
                           q->left.affinity == q->right.affinity;
        out->allowance.left = optical_allowance(m, &left, false, false, &source);
        out->allowance.right = optical_allowance(m, &right, true, alone, &source);
    }
    return LITRYN_OK;
}
#endif

litryn_result litryn_prose_protrusion(void *user, const litryn_margin_protrusion_policy_request *q,
                                      litryn_margin_protrusion_limit *out)
{
    const litryn_margin_protrusion_geometry *g = &q->geometry;
    litryn_margin_protrusion_source source;
    if (!margins_in_use(user))
    {
        const litryn_layout_unit amount = default_allowance(
            q->display_utf8, q->display_length, g->script, g->face, g->natural_advance,
            g->side == LITRYN_MARGIN_PROTRUSION_RIGHT, &source);
        *out = (litryn_margin_protrusion_limit){
            .enabled = amount != 0, .amount = amount, .source = source};
        return LITRYN_OK;
    }
    const edge_cluster e = {.display = q->display_utf8,
                            .length = q->display_length,
                            .script = g->script,
                            .face = g->face,
                            .left_glyph = g->left_glyph,
                            .right_glyph = g->right_glyph,
                            .design = g->design_advance,
                            .natural = g->natural_advance};
    const litryn_layout_unit amount =
        optical_allowance(user, &e, g->side == LITRYN_MARGIN_PROTRUSION_RIGHT, q->alone, &source);
    /* Final service validates this stable amount against actual expanded bounds;
     * it is never clamped down on failure. */
    *out = (litryn_margin_protrusion_limit){
        .enabled = amount != 0, .amount = amount, .source = source};
    return LITRYN_OK;
}

litryn_result litryn_prose_fitting(void *user, const litryn_optical_fitting_request *q,
                                   litryn_optical_fitting_allowance *out)
{
    const litryn_prose_margins *m = user;
    const litryn_line_compose_view *v = q->composition;
    if (q->line >= v->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_compose_line line_at = litryn_line_compose_line_at(v, q->line);
    const litryn_line_compose_line *line = &line_at;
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
    litryn_optical_fitting_allowance result = paragraph_fitting(m);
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
        litryn_margin_protrusion_source source;
        litryn_layout_unit amount;
        if (!margins_in_use(m))
        {
            amount =
                default_allowance(litryn_line_compose_text(v, c->display_start), c->display_length,
                                  run->script, run->face, measured.advance, side != 0, &source);
        }
        else
        {
            const litryn_typesetting_glyph *glyphs = litryn_line_compose_glyphs(v, c->first_glyph);
            const edge_cluster e = {.display = litryn_line_compose_text(v, c->display_start),
                                    .length = c->display_length,
                                    .script = run->script,
                                    .face = run->face,
                                    .left_glyph = c->glyph_count ? glyphs[0].glyph : UINT32_MAX,
                                    .right_glyph = c->glyph_count ? glyphs[c->glyph_count - 1].glyph
                                                                  : UINT32_MAX,
                                    .design = measured.design_advance,
                                    .natural = measured.advance};
            amount = optical_allowance(m, &e, side != 0, side != 0 && left == right, &source);
        }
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
                if (!glyphs || glyphs[j].x_advance < 0)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
    }
    *out = result;
    return LITRYN_OK;
}
