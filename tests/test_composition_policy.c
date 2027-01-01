#include "composition_policy.h"
#include "test.h"
#include <stdint.h>
#include <string.h>

static bool capacities(void)
{
    litryn_composition_spec policy = litryn_composition_defaults();
    litryn_spacing_policy_request q = {
        .key = {.size = {.absolute = {1, 1, false}, .em = {0, 1, false}}},
        .design_advance = 3,
        .units_per_em = 4};
    litryn_spacing_capacity capacity;
    /* The default range, 80% to 133%: a 0.75in space stretches 33% of 3221225472 units,
     * 1063004405.76, and shrinks 20%, 644245094.4, each rounded once. */
    CHECK(litryn_prose_spacing(&policy, &q, &capacity) == LITRYN_OK);
    CHECK(capacity.adjustable && capacity.stretch == INT64_C(1063004406) &&
          capacity.shrink == INT64_C(644245094));
    /* word-spacing (min: 75%, max: 150%) from here on. */
    policy.word_spacing[LITRYN_RANGE_MAX] = 150;
    policy.word_spacing[LITRYN_RANGE_MIN] = 75;
    CHECK(litryn_prose_spacing(&policy, &q, &capacity) == LITRYN_OK);
    CHECK(capacity.adjustable && capacity.stretch == INT64_C(1610612736) &&
          capacity.shrink == INT64_C(805306368));
    q.key.size.absolute.numerator = 2;
    CHECK(litryn_prose_spacing(&policy, &q, &capacity) == LITRYN_OK);
    CHECK(capacity.stretch == INT64_C(3221225472) && capacity.shrink == INT64_C(1610612736));
    /* One-sided ranges: (min: 100%) shrinks no space, (max: 100%) stretches none. */
    litryn_composition_spec closed = policy;
    closed.word_spacing[LITRYN_RANGE_MIN] = 100;
    CHECK(litryn_prose_spacing(&closed, &q, &capacity) == LITRYN_OK && capacity.adjustable &&
          capacity.stretch == INT64_C(3221225472) && capacity.shrink == 0);
    closed = policy;
    closed.word_spacing[LITRYN_RANGE_MAX] = 100;
    CHECK(litryn_prose_spacing(&closed, &q, &capacity) == LITRYN_OK && capacity.adjustable &&
          capacity.stretch == 0 && capacity.shrink == INT64_C(1610612736));
    q.line_end_suppressed = true;
    CHECK(litryn_prose_spacing(&policy, &q, &capacity) == LITRYN_OK);
    CHECK(!capacity.adjustable && !capacity.stretch && !capacity.shrink);
    q.line_end_suppressed = false;
    q.space = LITRYN_SPACING_EXPLICIT_SPACE;
    q.design_advance = 0;
    CHECK(litryn_prose_spacing(&policy, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    q.design_advance = -7;
    CHECK(litryn_prose_spacing(&policy, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    /* Independent ties-even examples: one Q31.32 unit at 50%=0, three at 50%=2. */
    q.key.size.absolute = (litryn_quantity_rational){1, UINT64_C(4294967296), false};
    q.units_per_em = 1;
    for (int64_t advance = 1; advance <= 3; advance += 2)
    {
        q.design_advance = advance;
        CHECK(litryn_prose_spacing(&policy, &q, &capacity) == LITRYN_OK);
        CHECK(capacity.stretch == (advance == 1 ? 0 : 2));
        litryn_spacing_intrinsic_request iq = {
            .key = q.key, .design_advance = advance, .units_per_em = 1};
        litryn_spacing_intrinsic_certificate cert;
        CHECK(litryn_prose_spacing_intrinsic(&policy, &iq, &cert) == LITRYN_OK);
        CHECK(cert.unsuppressed_valid && cert.suppressed_valid &&
              cert.capacity.stretch == (advance == 1 ? 0 : 2));
    }
    q.key.size.absolute = (litryn_quantity_rational){UINT64_MAX, 1, false};
    litryn_spacing_capacity unchanged = {true, 41, 73};
    capacity = unchanged;
    CHECK(litryn_prose_spacing(&policy, &q, &capacity) != LITRYN_OK);
    CHECK(!memcmp(&capacity, &unchanged, sizeof(capacity)));
    return true;
}

static bool latin_profiles(void)
{
    /* Glyph scaling 99.9999% to 102%, letter spacing -0.4% to 0.8%. */
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.glyph_scaling[LITRYN_RANGE_MAX] = 1020000;
    policy.glyph_scaling[LITRYN_RANGE_MIN] = 999999;
    policy.letter_spacing[LITRYN_RANGE_MAX] = 80;
    policy.letter_spacing[LITRYN_RANGE_MIN] = -40;
    litryn_font_expansion_policy_request expansion = {.face = {1},
                                                      .script = {{'L', 'a', 't', 'n'}},
                                                      .shaping_direction = LITRYN_TYPESETTING_LTR,
                                                      .units_per_em = 1000};
    litryn_font_expansion_limit limit;
    CHECK(litryn_prose_expansion(&policy, &expansion, &limit) == LITRYN_OK && limit.adjustable &&
          limit.stretch_ppm == 20000 && limit.shrink_ppm == 1);
    expansion.script = (litryn_typesetting_script){{'A', 'r', 'a', 'b'}};
    CHECK(litryn_prose_expansion(&policy, &expansion, &limit) == LITRYN_OK && !limit.adjustable &&
          !limit.stretch_ppm && !limit.shrink_ppm);
    litryn_tracking_cluster c = {.display_utf8 = (const unsigned char *)"fi",
                                 .display_length = 2,
                                 .logical_length = 2,
                                 .origin_mask = LITRYN_FONT_EXPANSION_ORIGINAL,
                                 .key = {.size = {.absolute = {1, 1, false}, .em = {0, 1, false}}},
                                 .face = {1},
                                 .script = {{'L', 'a', 't', 'n'}},
                                 .shaping_direction = LITRYN_TYPESETTING_LTR,
                                 .final_direction = LITRYN_TYPESETTING_LTR,
                                 .units_per_em = 1000,
                                 .design_advance = 500,
                                 .natural_advance = LITRYN_LAYOUT_ONE_INCH / 2};
    /* Face 1's space is a quarter em; face 2 has none; face 3 is listed with no space. */
    const litryn_prose_face_space spaces[] = {{{1}, 1000, 250}, {{3}, 1000, 0}};
    litryn_prose_letter_spacing letters = {&policy, spaces, 2};
    litryn_tracking_policy_request q = {.left = c, .right = c};
    litryn_tracking_capacity capacity;
    /* At one inch the space is 2^30 units: 0.8% of it is 8589934.592, 0.4% 4294967.296. */
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && capacity.adjustable &&
          capacity.stretch == 8589935 && capacity.shrink == 4294967);
    q.left.key.size.absolute.numerator = 2;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    q.right.key.size.absolute.numerator = 2;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && capacity.adjustable &&
          capacity.stretch == 17179869 && capacity.shrink == 8589935);
    /* The face's own space, not the cluster's advance: a glyph's width changes nothing. */
    q.left.design_advance = q.right.design_advance = 900;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && capacity.adjustable &&
          capacity.stretch == 17179869 && capacity.shrink == 8589935);
    /* Rounded once from the rounded space: 52 units at a fifth-em space is 10.4, so 10, and 5%
     * of 10 is 0.5, so 0 (ties even), where 5% of 10.4 would round to 1. */
    const litryn_prose_face_space fifth[] = {{{1}, 1000, 200}};
    litryn_composition_spec wide = policy;
    wide.letter_spacing[LITRYN_RANGE_MAX] = 500;
    wide.letter_spacing[LITRYN_RANGE_MIN] = -500;
    litryn_prose_letter_spacing tiny = {&wide, fifth, 1};
    q.left = q.right = c;
    q.left.key.size.absolute = q.right.key.size.absolute =
        (litryn_quantity_rational){13, UINT64_C(1073741824), false}; /* 52 units, reduced */
    CHECK(litryn_prose_tracking(&tiny, &q, &capacity) == LITRYN_OK && capacity.adjustable &&
          capacity.stretch == 0 && capacity.shrink == 0);
    q.left.key.size.absolute = q.right.key.size.absolute =
        (litryn_quantity_rational){15, UINT64_C(1073741824), false}; /* 60 units */
    CHECK(litryn_prose_tracking(&tiny, &q, &capacity) == LITRYN_OK && capacity.stretch == 1 &&
          capacity.shrink == 1);
    /* A face without a space, or not listed at all, has no capacity. */
    q.left = q.right = c;
    q.left.face.value = q.right.face.value = 3;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && !capacity.adjustable &&
          !capacity.stretch && !capacity.shrink);
    q.left.face.value = q.right.face.value = 2;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    litryn_prose_letter_spacing none = {&policy, NULL, 0};
    q.left = q.right = c;
    CHECK(litryn_prose_tracking(&none, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    q.right.face.value = 2;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    q.right = c;
    q.left = c;
    q.left.display_utf8 = (const unsigned char *)" ";
    q.left.display_length = 1;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    q.left = c;
    q.left.natural_advance = -1;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    q.left = c;
    q.left.origin_mask |= LITRYN_FONT_EXPANSION_INSERTION;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    q.left = c;
    q.left.final_direction = LITRYN_TYPESETTING_RTL;
    CHECK(litryn_prose_tracking(&letters, &q, &capacity) == LITRYN_OK && !capacity.adjustable);
    return true;
}

/* microtype's default protrusion (TEXT_COMPOSITION "Optical margin alignment"), in thousandths of
 * the edge cluster's advance, rounded down: letters, quotes, punctuation, hyphens and dashes,
 * accented letters as their base letter; nothing for other letters, digits, straight quotes,
 * brackets, a cluster of several scalars or an overlong form. */
static bool optical_table(void)
{
    static const struct
    {
        const char *text;
        int left, right;
    } rows[] = {
        {"A", 50, 50},        {"T", 50, 50},        {"V", 50, 50},         {"W", 50, 50},
        {"Y", 50, 50},        {"F", 0, 50},         {"J", 50, 0},          {"L", 0, 50},
        {"r", 0, 50},         {"v", 50, 50},        {"y", 0, 50},          {"0", 0, 0},
        {"1", 0, 0},          {"2", 0, 0},          {"3", 0, 0},           {"4", 0, 0},
        {"5", 0, 0},          {"6", 0, 0},          {"7", 0, 0},           {"8", 0, 0},
        {"9", 0, 0},          {"\u00c1", 50, 50},   {"\u00ff", 0, 50},     {"\u0141", 0, 50},
        {"\u00c6", 50, 0},    {"\u2018", 300, 400}, {"\u2019", 300, 400},  {"\u201c", 300, 300},
        {"\u201d", 300, 300}, {"\u201e", 400, 400}, {"\u00ab", 200, 200},  {"(", 100, 0},
        {")", 0, 200},        {",", 0, 500},        {".", 0, 700},         {":", 0, 500},
        {";", 0, 300},        {"!", 0, 100},        {"?", 0, 100},         {"-", 500, 500},
        {"\u00ad", 500, 500}, {"\u2010", 500, 500}, {"\u2013", 200, 200},  {"\u2014", 150, 150},
        {"a", 0, 0},          {"\"", 0, 0},         {"'", 0, 0},           {"[", 0, 0},
        {"..", 0, 0},         {" ", 0, 0},          {"--", 0, 0},          {"\u201ca", 0, 0},
        {"A\u0301", 0, 0},    {"\xc1\x81", 0, 0},   {"\xe0\x81\x81", 0, 0}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
    {
        for (unsigned side = 0; side < 2; ++side)
        {
            litryn_margin_protrusion_policy_request q = {
                .display_utf8 = (const unsigned char *)rows[i].text,
                .display_length = strlen(rows[i].text),
                .geometry = {.script = {{'L', 'a', 't', 'n'}},
                             .face = {1},
                             .natural_advance = 1000,
                             .side = side ? LITRYN_MARGIN_PROTRUSION_RIGHT
                                          : LITRYN_MARGIN_PROTRUSION_LEFT}};
            litryn_margin_protrusion_limit limit;
            CHECK(litryn_prose_protrusion(NULL, &q, &limit) == LITRYN_OK);
            const int amount = side ? rows[i].right : rows[i].left;
            CHECK(limit.amount == amount && limit.enabled == (amount != 0));
            /* Rounded down: 13 units of a full stop hang 9 (9.1), of a hyphen 6 (6.5). */
            q.geometry.natural_advance = 13;
            CHECK(litryn_prose_protrusion(NULL, &q, &limit) == LITRYN_OK &&
                  limit.amount == 13 * amount / 1000);
            q.geometry.natural_advance = 0;
            CHECK(litryn_prose_protrusion(NULL, &q, &limit) == LITRYN_OK && !limit.enabled);
            q.geometry.natural_advance = 1000;
            memcpy(q.geometry.script.tag, "Arab", 4);
            CHECK(litryn_prose_protrusion(NULL, &q, &limit) == LITRYN_OK && !limit.enabled);
            memcpy(q.geometry.script.tag, "Zyyy", 4);
            CHECK(litryn_prose_protrusion(NULL, &q, &limit) == LITRYN_OK && limit.amount == amount);
        }
    }
    /* No product is formed: a huge advance hangs its exact share. */
    litryn_margin_protrusion_policy_request q = {
        .display_utf8 = (const unsigned char *)".",
        .display_length = 1,
        .geometry = {.script = {{'L', 'a', 't', 'n'}},
                     .face = {1},
                     .natural_advance = INT64_MAX,
                     .side = LITRYN_MARGIN_PROTRUSION_RIGHT}};
    litryn_margin_protrusion_limit limit;
    CHECK(litryn_prose_protrusion(NULL, &q, &limit) == LITRYN_OK &&
          limit.amount == INT64_MAX / 1000 * 700 + INT64_MAX % 1000 * 700 / 1000);
    return true;
}

/* A face's own margin data (TEXT_COMPOSITION "Optical margin alignment") sets each edge it lists,
 * as its share of the cluster's design advance, in any script; an edge it does not list takes
 * microtype's amount; a listed edge of no hang hangs nothing. Each hang keeps 2% of its cluster,
 * and a line's only cluster hangs at most its advance in all. */
static bool font_amounts(void)
{
    static const litryn_typesetting_margin_glyph glyphs[] = {
        {.glyph = 5, .left = 0, .listed = LITRYN_TYPESETTING_MARGIN_LEFT},
        {.glyph = 7,
         .left = 300,
         .right = 450,
         .listed = LITRYN_TYPESETTING_MARGIN_LEFT | LITRYN_TYPESETTING_MARGIN_RIGHT},
        {.glyph = 9, .right = 5000, .listed = LITRYN_TYPESETTING_MARGIN_RIGHT}};
    const litryn_prose_face_margins faces[] = {{.face = {2}, .glyphs = glyphs, .count = 3}};
    const litryn_composition_spec spec = {0};
    const litryn_prose_margins m = {.spec = &spec, .faces = faces, .face_count = 1};

    static const struct
    {
        const char *text;
        litryn_u32 face, glyph;
        const char *script;
        litryn_margin_protrusion_side side;
        litryn_layout_unit amount;
        litryn_margin_protrusion_source source;
    } rows[] = {
        /* 300 and 450 of 1000 design units of a 2000-unit cluster. */
        {"A", 2, 7, "Latn", LITRYN_MARGIN_PROTRUSION_LEFT, 600, LITRYN_MARGIN_PROTRUSION_FONT},
        {"A", 2, 7, "Hebr", LITRYN_MARGIN_PROTRUSION_RIGHT, 900, LITRYN_MARGIN_PROTRUSION_FONT},
        /* J's left is listed at no hang; its right is not, nor in microtype's table. */
        {"J", 2, 5, "Latn", LITRYN_MARGIN_PROTRUSION_LEFT, 0, LITRYN_MARGIN_PROTRUSION_FONT},
        {"T", 2, 5, "Latn", LITRYN_MARGIN_PROTRUSION_RIGHT, 100, LITRYN_MARGIN_PROTRUSION_DEFAULT},
        {"a", 2, 5, "Latn", LITRYN_MARGIN_PROTRUSION_RIGHT, 0, LITRYN_MARGIN_PROTRUSION_NO_SOURCE},
        /* Unlisted glyphs, other faces and microtype's script rule. */
        {".", 2, 6, "Latn", LITRYN_MARGIN_PROTRUSION_RIGHT, 1400, LITRYN_MARGIN_PROTRUSION_DEFAULT},
        {".", 3, 7, "Latn", LITRYN_MARGIN_PROTRUSION_RIGHT, 1400, LITRYN_MARGIN_PROTRUSION_DEFAULT},
        {".", 3, 7, "Arab", LITRYN_MARGIN_PROTRUSION_RIGHT, 0, LITRYN_MARGIN_PROTRUSION_NO_SOURCE},
        /* A hang past the cluster keeps 2% of it. */
        {",", 2, 9, "Latn", LITRYN_MARGIN_PROTRUSION_RIGHT, 1960, LITRYN_MARGIN_PROTRUSION_FONT}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
    {
        litryn_margin_protrusion_policy_request q = {.display_utf8 =
                                                         (const unsigned char *)rows[i].text,
                                                     .display_length = strlen(rows[i].text),
                                                     .geometry = {.face = {rows[i].face},
                                                                  .left_glyph = rows[i].glyph,
                                                                  .right_glyph = rows[i].glyph,
                                                                  .design_advance = 1000,
                                                                  .natural_advance = 2000,
                                                                  .side = rows[i].side}};
        memcpy(q.geometry.script.tag, rows[i].script, 4);
        litryn_margin_protrusion_limit limit;
        CHECK(litryn_prose_protrusion((void *)&m, &q, &limit) == LITRYN_OK &&
              limit.amount == rows[i].amount && limit.enabled == (rows[i].amount != 0) &&
              limit.source == rows[i].source);
    }
    /* A cluster's two glyphs: its left edge is its first glyph's, its right its last's. */
    litryn_margin_protrusion_policy_request q = {
        .display_utf8 = (const unsigned char *)"a",
        .display_length = 1,
        .geometry = {.script = {{'L', 'a', 't', 'n'}},
                     .face = {2},
                     .left_glyph = 9,
                     .right_glyph = 7,
                     .design_advance = 1000,
                     .natural_advance = 2000,
                     .side = LITRYN_MARGIN_PROTRUSION_RIGHT}};
    litryn_margin_protrusion_limit limit;
    CHECK(litryn_prose_protrusion((void *)&m, &q, &limit) == LITRYN_OK && limit.amount == 900);
    q.geometry.side = LITRYN_MARGIN_PROTRUSION_LEFT;
    CHECK(litryn_prose_protrusion((void *)&m, &q, &limit) == LITRYN_OK && !limit.enabled &&
          limit.source == LITRYN_MARGIN_PROTRUSION_NO_SOURCE);
    /* A line's only cluster: 300 at the left leaves its right 1000 of 2000 design units' worth,
     * not 1960. */
    q.geometry.left_glyph = 7;
    q.geometry.right_glyph = 9;
    q.geometry.side = LITRYN_MARGIN_PROTRUSION_RIGHT;
    q.alone = true;
    CHECK(litryn_prose_protrusion((void *)&m, &q, &limit) == LITRYN_OK && limit.amount == 1400 &&
          limit.source == LITRYN_MARGIN_PROTRUSION_FONT);
    q.alone = false;
    CHECK(litryn_prose_protrusion((void *)&m, &q, &limit) == LITRYN_OK && limit.amount == 1960);
    /* No design advance gives no share. */
    q.geometry.design_advance = 0;
    CHECK(litryn_prose_protrusion((void *)&m, &q, &limit) == LITRYN_OK && !limit.enabled &&
          limit.source == LITRYN_MARGIN_PROTRUSION_FONT);
    puts("PASS font margin data before microtype's amounts");
    return true;
}

/* A `protrusion-amounts` table (TEXT_COMPOSITION "Optical margin alignment") sets each side it
 * lists for the one scalar an edge cluster displays, in any script, before the face's own data
 * and microtype's; a side it leaves unset keeps theirs. A later entry for a scalar overrides an
 * earlier one side by side, and equal tables share one digest. A table hang keeps the same caps
 * as a face's: 2% of its cluster, and a line's only cluster at most its advance in all. */
static bool table_amounts(void)
{
    const litryn_u16 unset = LITRYN_PROTRUSION_UNSET;
    litryn_protrusion_amount written[] = {
        {0x2e, unset, 300},    /* . */
        {0x41, 100, unset},    /* A */
        {0x2e, 50, unset},     /* . again: its left only */
        {0x5d0, unset, 1000},  /* alef */
        {0x2e, unset, 500},    /* . again: its right overrides 300 */
        {0x4a, unset, 250},    /* J */
        {0x1f600, 300, unset}, /* a four-byte scalar */
    };
    const size_t count = sizeof(written) / sizeof(*written);
    litryn_protrusion_amount scratch[sizeof(written) / sizeof(*written)];
    litryn_protrusion_amount amounts[sizeof(written) / sizeof(*written)];
    memcpy(amounts, written, sizeof(written));
    const size_t settled = litryn_protrusion_settle(amounts, scratch, count);
    CHECK(settled == 5 && amounts[0].scalar == 0x2e && amounts[0].left == 50 &&
          amounts[0].right == 500 && amounts[1].scalar == 0x41 && amounts[4].scalar == 0x1f600);
    const litryn_u64 digest = litryn_protrusion_digest(amounts, settled);
    litryn_protrusion_amount other[sizeof(written) / sizeof(*written)];
    memcpy(other, written, sizeof(written));
    other[4].right = 501;
    CHECK(digest && litryn_protrusion_settle(other, scratch, count) == settled &&
          litryn_protrusion_digest(other, settled) != digest);

    /* Interned once by content; a digest the store does not hold finds nothing. */
    litryn_protrusion_tables tables;
    litryn_protrusion_tables_init(&tables, litryn_allocator_system());
    litryn_u64 interned = 0, again = 0;
    CHECK(litryn_protrusion_intern(&tables, amounts, settled, &interned) == LITRYN_OK &&
          interned == digest);
    CHECK(litryn_protrusion_intern(&tables, amounts, settled, &again) == LITRYN_OK &&
          again == digest && tables.lists.length == 1);
    const litryn_protrusion_amount *found = NULL;
    size_t found_count = 0;
    CHECK(litryn_protrusion_find(&tables, digest, &found, &found_count) && found_count == settled &&
          !memcmp(found, amounts, settled * sizeof(*amounts)));
    const litryn_protrusion_amount *missing = NULL;
    size_t missing_count = 0;
    CHECK(!litryn_protrusion_find(&tables, digest + 1, &missing, &missing_count) &&
          !litryn_protrusion_find(NULL, digest, &missing, &missing_count));

    static const litryn_typesetting_margin_glyph glyphs[] = {
        {.glyph = 5, .left = 0, .listed = LITRYN_TYPESETTING_MARGIN_LEFT},
        {.glyph = 7,
         .left = 300,
         .right = 450,
         .listed = LITRYN_TYPESETTING_MARGIN_LEFT | LITRYN_TYPESETTING_MARGIN_RIGHT}};
    const litryn_prose_face_margins faces[] = {{.face = {2}, .glyphs = glyphs, .count = 2}};
    const litryn_composition_spec spec = {.protrusion = true, .protrusion_amounts = digest};
    const litryn_prose_margins m = {.spec = &spec,
                                    .faces = faces,
                                    .face_count = 1,
                                    .amounts = found,
                                    .amount_count = found_count};
    /* With the table alone, no face data. */
    const litryn_prose_margins only = {
        .spec = &spec, .amounts = found, .amount_count = found_count};

    static const struct
    {
        const char *text;
        litryn_u32 glyph;
        const char *script;
        bool table_only;
        litryn_margin_protrusion_side side;
        litryn_layout_unit amount;
        litryn_margin_protrusion_source source;
    } rows[] = {
        /* The table's 100 thousandths of A's left over the face's 300 of 1000 design units; its
         * right, unset in the table, is the face's. */
        {"A", 7, "Latn", false, LITRYN_MARGIN_PROTRUSION_LEFT, 200,
         LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        {"A", 7, "Latn", false, LITRYN_MARGIN_PROTRUSION_RIGHT, 900, LITRYN_MARGIN_PROTRUSION_FONT},
        /* Over microtype's 700 for a full stop's right, in Latin and in Arabic, which microtype
         * leaves alone; its left is the table's latest. */
        {".", 6, "Latn", false, LITRYN_MARGIN_PROTRUSION_RIGHT, 1000,
         LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        {".", 6, "Arab", false, LITRYN_MARGIN_PROTRUSION_RIGHT, 1000,
         LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        {".", 6, "Latn", true, LITRYN_MARGIN_PROTRUSION_LEFT, 100,
         LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        /* J's left, unset in the table, is the face's listed no hang; T is not in the table. */
        {"J", 5, "Latn", false, LITRYN_MARGIN_PROTRUSION_LEFT, 0, LITRYN_MARGIN_PROTRUSION_FONT},
        {"J", 5, "Latn", false, LITRYN_MARGIN_PROTRUSION_RIGHT, 500,
         LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        {"T", 6, "Latn", false, LITRYN_MARGIN_PROTRUSION_RIGHT, 100,
         LITRYN_MARGIN_PROTRUSION_DEFAULT},
        {"T", 6, "Latn", true, LITRYN_MARGIN_PROTRUSION_RIGHT, 100,
         LITRYN_MARGIN_PROTRUSION_DEFAULT},
        /* A whole advance keeps 2% of the cluster, with face data or without. */
        {"\xd7\x90", 6, "Hebr", false, LITRYN_MARGIN_PROTRUSION_RIGHT, 1960,
         LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        {"\xd7\x90", 6, "Hebr", true, LITRYN_MARGIN_PROTRUSION_RIGHT, 1960,
         LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        {"\xf0\x9f\x98\x80", 6, "Zyyy", true, LITRYN_MARGIN_PROTRUSION_LEFT, 600,
         LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        /* Two scalars are no one scalar: A with a combining acute is not the table's A. */
        {"A\xcc\x81", 6, "Latn", true, LITRYN_MARGIN_PROTRUSION_RIGHT, 0,
         LITRYN_MARGIN_PROTRUSION_NO_SOURCE}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
    {
        litryn_margin_protrusion_policy_request q = {.display_utf8 =
                                                         (const unsigned char *)rows[i].text,
                                                     .display_length = strlen(rows[i].text),
                                                     .geometry = {.face = {2},
                                                                  .left_glyph = rows[i].glyph,
                                                                  .right_glyph = rows[i].glyph,
                                                                  .design_advance = 1000,
                                                                  .natural_advance = 2000,
                                                                  .side = rows[i].side}};
        memcpy(q.geometry.script.tag, rows[i].script, 4);
        litryn_margin_protrusion_limit limit;
        CHECK(litryn_prose_protrusion((void *)(rows[i].table_only ? &only : &m), &q, &limit) ==
                  LITRYN_OK &&
              limit.amount == rows[i].amount && limit.enabled == (rows[i].amount != 0) &&
              limit.source == rows[i].source);
    }
    /* A line's only cluster: its right hangs at most what its left leaves of its advance. The
     * full stop's 100 at its left leaves room for the table's 1000 at its right; 800 at its left
     * leaves 1200 of 2000 for a whole advance at its right. */
    litryn_margin_protrusion_policy_request q = {
        .display_utf8 = (const unsigned char *)".",
        .display_length = 1,
        .alone = true,
        .geometry = {.script = {{'L', 'a', 't', 'n'}},
                     .face = {2},
                     .left_glyph = 6,
                     .right_glyph = 6,
                     .design_advance = 1000,
                     .natural_advance = 2000,
                     .side = LITRYN_MARGIN_PROTRUSION_RIGHT}};
    litryn_margin_protrusion_limit limit;
    CHECK(litryn_prose_protrusion((void *)&only, &q, &limit) == LITRYN_OK && limit.amount == 1000);
    litryn_protrusion_amount whole[1] = {{0x2e, 400, 1000}};
    const litryn_prose_margins wide = {.spec = &spec, .amounts = whole, .amount_count = 1};
    CHECK(litryn_prose_protrusion((void *)&wide, &q, &limit) == LITRYN_OK && limit.amount == 1200 &&
          limit.source == LITRYN_MARGIN_PROTRUSION_AMOUNTS);
    litryn_protrusion_tables_destroy(&tables);
    puts("PASS protrusion-amounts before font margin data and microtype's amounts");
    return true;
}

/* Desired spacing (LANGUAGE §6): each run's word spacing less 100% and its letter spacing,
 * rounded once from the face's rounded space; capacities are measured from the desired value. */
static bool desired_amounts(void)
{
    litryn_composition_spec policy = litryn_composition_defaults();
    policy.word_spacing[LITRYN_RANGE_DESIRED] = 90;
    policy.letter_spacing[LITRYN_RANGE_MIN] = -100;
    policy.letter_spacing[LITRYN_RANGE_DESIRED] = -50;
    policy.letter_spacing[LITRYN_RANGE_MAX] = 80;
    CHECK(litryn_composition_validate(&policy) == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
          litryn_composition_desired(&policy));
    const litryn_prose_face_space spaces[] = {{{1}, 1000, 250}, {{3}, 1000, 0}};
    litryn_prose_letter_spacing letters = {&policy, spaces, 2};
    litryn_desired_request q = {.key = {.size = {.absolute = {1, 1, false}, .em = {0, 1, false}}},
                                .face = {1},
                                .script = {{'L', 'a', 't', 'n'}},
                                .shaping_direction = LITRYN_TYPESETTING_LTR,
                                .units_per_em = 1000};
    litryn_desired_spacing d;
    /* At one inch the space is 2^30 units: -0.5% of it is -5368709.12. */
    CHECK(litryn_prose_desired(&letters, &q, &d) == LITRYN_OK && d.word == -10 &&
          d.letter == -5368709);
    /* No letter spacing for other scripts, right-to-left shaping, tabs, drop caps, or a face
     * without a space; word spacing is every run's. */
    litryn_desired_request other = q;
    other.script = (litryn_typesetting_script){{'A', 'r', 'a', 'b'}};
    CHECK(litryn_prose_desired(&letters, &other, &d) == LITRYN_OK && d.word == -10 && !d.letter);
    other = q;
    other.shaping_direction = LITRYN_TYPESETTING_RTL;
    CHECK(litryn_prose_desired(&letters, &other, &d) == LITRYN_OK && !d.letter);
    other = q;
    other.tab = true;
    CHECK(litryn_prose_desired(&letters, &other, &d) == LITRYN_OK && !d.letter);
    other = q;
    other.drop_cap = true;
    CHECK(litryn_prose_desired(&letters, &other, &d) == LITRYN_OK && !d.letter);
    other = q;
    other.face.value = 3;
    CHECK(litryn_prose_desired(&letters, &other, &d) == LITRYN_OK && !d.letter);
    other.face.value = 2;
    CHECK(litryn_prose_desired(&letters, &other, &d) == LITRYN_OK && !d.letter);
    /* A word space's desired spacing: 90% of a 500-unit space at one inch is 10% less, rounded
     * once, ties even: 2^31 / 10 = 214748364.8 → 214748365. */
    litryn_layout_unit amount;
    CHECK(litryn_desired_space_amount(500, &q.key, 1000, -10, &amount) == LITRYN_OK &&
          amount == -214748365);
    CHECK(litryn_desired_space_amount(500, &q.key, 1000, 0, &amount) == LITRYN_OK && !amount);
    CHECK(litryn_desired_space_amount(0, &q.key, 1000, 50, &amount) == LITRYN_OK && !amount);
    /* Capacities from desired: 90% to the default 133% stretches 43%, down to 80% shrinks 10%. */
    litryn_spacing_policy_request space = {
        .key = q.key, .design_advance = 500, .units_per_em = 1000};
    litryn_spacing_capacity capacity;
    CHECK(litryn_prose_spacing(&policy, &space, &capacity) == LITRYN_OK && capacity.adjustable &&
          capacity.stretch == 923417969 && capacity.shrink == 214748365);
    /* Letter spacing from -0.5% up to 0.8% and down to -1%: 1.3% and 0.5% of the space. */
    litryn_tracking_cluster c = {.display_utf8 = (const unsigned char *)"fi",
                                 .display_length = 2,
                                 .logical_length = 2,
                                 .origin_mask = LITRYN_FONT_EXPANSION_ORIGINAL,
                                 .key = q.key,
                                 .face = {1},
                                 .script = {{'L', 'a', 't', 'n'}},
                                 .shaping_direction = LITRYN_TYPESETTING_LTR,
                                 .final_direction = LITRYN_TYPESETTING_LTR,
                                 .units_per_em = 1000,
                                 .design_advance = 500,
                                 .natural_advance = LITRYN_LAYOUT_ONE_INCH / 2};
    policy.justify = true;
    litryn_tracking_policy_request pair = {.left = c, .right = c};
    litryn_tracking_capacity track;
    CHECK(litryn_prose_tracking(&letters, &pair, &track) == LITRYN_OK && track.adjustable &&
          track.stretch == 13958644 && track.shrink == 5368709);
    puts("PASS desired spacing amounts and capacities measured from desired");
    return true;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* A cluster's certified allowances at a line's edges: as its left edge (*left), as its right
 * (*right), and both as a line's only cluster (*alone). */
static bool edge_allowances(const litryn_prose_margins *m,
                            const litryn_tracking_intrinsic_cluster *x, litryn_layout_unit *left,
                            litryn_layout_unit *right, litryn_optical_fitting_allowance *alone)
{
    static const unsigned char letter[] = "m";
    litryn_tracking_intrinsic_cluster other = *x;
    other.display_utf8 = letter;
    other.display_length = 1;
    other.logical_start = x->logical_start + 64;
    other.logical_length = 1;
    litryn_fitting_intrinsic_request q = {.left = other, .right = *x};
    litryn_fitting_intrinsic_certificate c;
    CHECK(litryn_prose_fitting_intrinsic((void *)m, &q, &c) == LITRYN_OK && c.certified);
    *right = c.allowance.right;
    q = (litryn_fitting_intrinsic_request){.left = *x, .right = other};
    CHECK(litryn_prose_fitting_intrinsic((void *)m, &q, &c) == LITRYN_OK && c.certified);
    *left = c.allowance.left;
    q = (litryn_fitting_intrinsic_request){.left = *x, .right = *x};
    CHECK(litryn_prose_fitting_intrinsic((void *)m, &q, &c) == LITRYN_OK && c.certified);
    *alone = c.allowance;
    return true;
}
#endif

/* No allowance passes its edge cluster's natural advance, and a line's only cluster takes on its
 * two edges together at least what it takes ending a longer line, its left as at any line's
 * start: width retirement's exchange under protrusion rests on all three (PARAGRAPH_OPTIMIZATION
 * "Width retirement"). Every scalar to U+2FFF at several advances, by microtype's amounts, a
 * face's margin data (a hang past the cluster among them) and a `protrusion-amounts` table. */
static bool allowances_within_advance(void)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    static const litryn_typesetting_margin_glyph glyphs[] = {
        {.glyph = 5, .left = 0, .listed = LITRYN_TYPESETTING_MARGIN_LEFT},
        {.glyph = 7,
         .left = 800,
         .right = 900,
         .listed = LITRYN_TYPESETTING_MARGIN_LEFT | LITRYN_TYPESETTING_MARGIN_RIGHT},
        {.glyph = 9,
         .left = 5000,
         .right = 5000,
         .listed = LITRYN_TYPESETTING_MARGIN_LEFT | LITRYN_TYPESETTING_MARGIN_RIGHT}};
    const litryn_prose_face_margins faces[] = {{.face = {2}, .glyphs = glyphs, .count = 3}};
    static const litryn_protrusion_amount amounts[] = {
        {0x22, 1000, 1000}, {0x2e, 700, 1000}, {0x41, 100, LITRYN_PROTRUSION_UNSET}};
    const litryn_composition_spec spec = {.justify = true};
    const litryn_prose_margins margins[] = {{.spec = &spec},
                                            {.spec = &spec, .faces = faces, .face_count = 1},
                                            {.spec = &spec, .amounts = amounts, .amount_count = 3}};
    static const litryn_layout_unit advances[] = {1, 13, 1000, 2000};
    static const litryn_u32 glyph_ids[] = {5, 7, 9};
    size_t hung = 0, kept = 0;
    for (size_t mi = 0; mi < sizeof(margins) / sizeof(*margins); ++mi)
        for (litryn_u32 scalar = 0x20; scalar < 0x3000; ++scalar)
        {
            if (scalar >= 0xd800 && scalar < 0xe000)
                continue;
            unsigned char utf8[4];
            size_t length = 0;
            if (scalar < 0x80)
                utf8[length++] = (unsigned char)scalar;
            else if (scalar < 0x800)
            {
                utf8[length++] = (unsigned char)(0xc0 | scalar >> 6);
                utf8[length++] = (unsigned char)(0x80 | (scalar & 0x3f));
            }
            else
            {
                utf8[length++] = (unsigned char)(0xe0 | scalar >> 12);
                utf8[length++] = (unsigned char)(0x80 | (scalar >> 6 & 0x3f));
                utf8[length++] = (unsigned char)(0x80 | (scalar & 0x3f));
            }
            for (size_t ai = 0; ai < sizeof(advances) / sizeof(*advances); ++ai)
                for (size_t gi = 0; gi < sizeof(glyph_ids) / sizeof(*glyph_ids); ++gi)
                {
                    const litryn_tracking_intrinsic_cluster x = {.display_utf8 = utf8,
                                                                 .display_length = length,
                                                                 .logical_length = length,
                                                                 .face = {2},
                                                                 .script = {{'L', 'a', 't', 'n'}},
                                                                 .design_advance = 1000,
                                                                 .natural_advance = advances[ai],
                                                                 .left_glyph = glyph_ids[gi],
                                                                 .right_glyph = glyph_ids[gi]};
                    litryn_layout_unit left = 0, right = 0;
                    litryn_optical_fitting_allowance alone;
                    CHECK(edge_allowances(&margins[mi], &x, &left, &right, &alone));
                    const litryn_layout_unit advance = advances[ai];
                    CHECK(left >= 0 && left <= advance && right >= 0 && right <= advance &&
                          alone.left == left && alone.right >= 0 && alone.right <= right &&
                          alone.left + alone.right >= right);
                    hung += left || right;
                    kept += alone.right < right;
                }
        }
    /* Some edges hang, and some only cluster keeps its right edge to what its left leaves. */
    CHECK(hung && kept);
    printf("PASS every allowance within its cluster's advance (%zu edges hang, %zu only clusters "
           "kept)\n",
           hung, kept);
#endif
    return true;
}

int main(void)
{
    return capacities() && latin_profiles() && optical_table() && font_amounts() &&
                   table_amounts() && desired_amounts() && allowances_within_advance()
               ? 0
               : 1;
}
