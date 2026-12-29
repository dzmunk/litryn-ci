/* Whole-line shaping oracle (PARAGRAPH_OPTIMIZATION "Reshaped patches"): in real faces, every line
 * the optimizer composes from the paragraph's shaping and its reshaped patches has the glyphs,
 * advances and offsets that HarfBuzz gives the line's text shaped as one buffer: its display text
 * (a hyphenated line's generated hyphen included) and the whitespace it consumes, at the beginning
 * of text where the line starts its paragraph and at its end where it ends it. Source Serif 4
 * (variable TrueType) kerns with classes covering every glyph, the space included, so its shaping
 * marks no boundary safe to concatenate; Tinos marks some. Each paragraph hyphenates at every
 * letter of its longer words but the first and last three, and the selected lines equal the
 * complete search's. Included by test_paragraph_optimizer.c under LITRYN_TEST_HARFBUZZ. */

#include "optical_kerning_oracle.h"
#include "text_bytes.h"

static litryn_result whole_line_resolve(void *user, const litryn_typesetting_font_request *q,
                                        litryn_typesetting_font *out)
{
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 7}, .token = user};
    return LITRYN_OK;
}

/* Every ASCII word of six letters or more, at each of its inner boundaries. */
static litryn_result whole_line_provide(void *user, const litryn_hyphenation_provider_request *q,
                                        litryn_hyphenation_emit_fn emit, void *sink,
                                        bool *available)
{
    (void)user;
    *available = false;
    const size_t end = q->logical_start + q->logical_length;
    for (size_t i = q->logical_start; i < end;)
    {
        size_t j = i;
        while (j < end && ((q->utf8[j - q->logical_start] | 0x20) >= 'a' &&
                           (q->utf8[j - q->logical_start] | 0x20) <= 'z'))
            ++j;
        if (j - i >= 6)
            for (size_t k = i + 3; k + 3 <= j; ++k)
            {
                *available = true;
                litryn_result status = emit(sink, i, j - i, k);
                if (status != LITRYN_OK)
                    return status;
            }
        i = j == i ? i + 1 : j;
    }
    return LITRYN_OK;
}

/* What the reference shapes with, as the text's own `features` and `kerning` ask
 * (whole_line_unit): a features list, and `kerning: optical`, which shapes with `kern` off and
 * then moves each pair by the slow reference's adjustment (optical_kerning_oracle.h). */
static const hb_feature_t *whole_line_features;
static unsigned whole_line_feature_count;
static bool whole_line_optical;

typedef struct whole_line_outline
{
    oracle_segment segments[4096];
    size_t count;
} whole_line_outline;

static long long whole_line_unit_of(float v)
{
    const double d = v;
    return d >= 0 ? (long long)(d + 0.5) : -(long long)(-d + 0.5);
}

static void whole_line_add(whole_line_outline *o, oracle_kind kind, long long a, long long b,
                           long long c, long long d, long long e, long long f)
{
    if (o->count < 4096)
        o->segments[o->count++] = (oracle_segment){kind, {a, b, c, d, e, f}};
}

static void whole_line_move(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y,
                            void *u)
{
    (void)f, (void)s, (void)u;
    whole_line_add(d, ORACLE_MOVE, whole_line_unit_of(x), whole_line_unit_of(y), 0, 0, 0, 0);
}

static void whole_line_line(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y,
                            void *u)
{
    (void)f, (void)s, (void)u;
    whole_line_add(d, ORACLE_LINE, whole_line_unit_of(x), whole_line_unit_of(y), 0, 0, 0, 0);
}

static void whole_line_quadratic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float a, float b,
                                 float x, float y, void *u)
{
    (void)f, (void)s, (void)u;
    whole_line_add(d, ORACLE_QUADRATIC, whole_line_unit_of(a), whole_line_unit_of(b),
                   whole_line_unit_of(x), whole_line_unit_of(y), 0, 0);
}

static void whole_line_cubic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float a, float b,
                             float c, float e, float x, float y, void *u)
{
    (void)f, (void)s, (void)u;
    whole_line_add(d, ORACLE_CUBIC, whole_line_unit_of(a), whole_line_unit_of(b),
                   whole_line_unit_of(c), whole_line_unit_of(e), whole_line_unit_of(x),
                   whole_line_unit_of(y));
}

static void whole_line_close(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, void *u)
{
    (void)f, (void)s, (void)u;
    whole_line_add(d, ORACLE_CLOSE, 0, 0, 0, 0, 0, 0);
}

/* The slow reference's profiles of the unit's face (whole_line_unit forgets them), kept by glyph
 * as a text repeats its letters. */
enum
{
    WHOLE_LINE_KEPT = 1024
};

static bool whole_line_kept_valid[WHOLE_LINE_KEPT];
static hb_codepoint_t whole_line_kept_glyph[WHOLE_LINE_KEPT];
static litryn_optical_profile whole_line_kept[WHOLE_LINE_KEPT];

/* A glyph's profile, read from its outline in design units. */
static bool whole_line_profile(hb_font_t *font, hb_codepoint_t glyph, unsigned upem,
                               litryn_optical_profile *out)
{
    const size_t slot = glyph % WHOLE_LINE_KEPT;
    if (whole_line_kept_valid[slot] && whole_line_kept_glyph[slot] == glyph)
    {
        *out = whole_line_kept[slot];
        return true;
    }
    static whole_line_outline outline;
    hb_draw_funcs_t *functions = hb_draw_funcs_create();
    hb_draw_funcs_set_move_to_func(functions, whole_line_move, NULL, NULL);
    hb_draw_funcs_set_line_to_func(functions, whole_line_line, NULL, NULL);
    hb_draw_funcs_set_quadratic_to_func(functions, whole_line_quadratic, NULL, NULL);
    hb_draw_funcs_set_cubic_to_func(functions, whole_line_cubic, NULL, NULL);
    hb_draw_funcs_set_close_path_func(functions, whole_line_close, NULL, NULL);
    outline.count = 0;
    hb_font_draw_glyph(font, glyph, functions, &outline);
    hb_draw_funcs_destroy(functions);
    CHECK(outline.count < 4096);
    oracle_profile(outline.segments, outline.count, upem, out);
    whole_line_kept_valid[slot] = true;
    whole_line_kept_glyph[slot] = glyph;
    whole_line_kept[slot] = *out;
    return true;
}

/* `kerning: optical` on the reference shaped with `kern` off: each pair of neighbouring glyphs
 * of different clusters, both advancing and neither offset, moves its first glyph's advance by
 * the slow reference's adjustment; the line's last glyph pairs with nothing. Left to right only.
 * Returns the pairs moved. */
static bool whole_line_optical_moves(hb_font_t *font, unsigned upem, const hb_glyph_info_t *info,
                                     hb_glyph_position_t *pos, unsigned count, size_t *moved)
{
    for (unsigned i = 0; i + 1 < count; ++i)
    {
        if (info[i].cluster == info[i + 1].cluster || pos[i].x_offset || pos[i].y_offset ||
            pos[i + 1].x_offset || pos[i + 1].y_offset || pos[i].x_advance <= 0 ||
            pos[i + 1].x_advance <= 0)
            continue;
        litryn_optical_profile a, b;
        CHECK(whole_line_profile(font, info[i].codepoint, upem, &a) &&
              whole_line_profile(font, info[i + 1].codepoint, upem, &b));
        const long long move = oracle_pair(&a, pos[i].x_advance, &b, upem);
        pos[i].x_advance += (hb_position_t)move;
        *moved += move != 0;
    }
    return true;
}

static size_t whole_line_optical_pairs;
/* Lines the features list shaped otherwise than the face's defaults. */
static size_t whole_line_featured_lines;
/* The text's `\\format` call asking those (NULL: none): the paragraph is its body. */
static const char *whole_line_format;

static bool whole_line_compare(hb_font_t *parent, const litryn_line_compose_view *cv,
                               const litryn_line_compose_line *line,
                               const litryn_text_itemization_view *logical, size_t paragraph_start,
                               size_t paragraph_end, size_t *glyphs)
{
    unsigned char text[4096];
    const size_t visible = line->logical_start + line->logical_length;
    const size_t trailing =
        line->consumed_boundary > visible ? line->consumed_boundary - visible : 0;
    CHECK(line->display_length + trailing <= sizeof text);
    memcpy(text, cv->display_utf8 + line->display_start, line->display_length);
    memcpy(text + line->display_length, text_at(logical, visible), trailing);
    hb_face_t *face = hb_font_get_face(parent);
    const unsigned upem = hb_face_get_upem(face);
    hb_font_t *font = hb_font_create_sub_font(parent);
    hb_font_set_scale(font, (int)upem, (int)upem);
    hb_buffer_t *buffer = hb_buffer_create();
    hb_buffer_set_cluster_level(buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    /* The line's direction and script: its first run's (the oracle's lines hold one direction). */
    const litryn_line_compose_run *first = line->run_count ? &cv->runs[line->first_run] : NULL;
    const bool rtl = first && first->shaping_direction == LITRYN_TYPESETTING_RTL;
    hb_buffer_set_direction(buffer, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(buffer, first ? hb_script_from_string((const char *)first->script.tag, 4)
                                       : HB_SCRIPT_LATIN);
    hb_buffer_set_language(buffer, hb_language_from_string("en-US", 5));
    hb_buffer_set_flags(buffer,
                        (line->logical_start == paragraph_start ? HB_BUFFER_FLAG_BOT : 0) |
                            (line->consumed_boundary == paragraph_end ? HB_BUFFER_FLAG_EOT : 0));
    hb_buffer_add_utf8(buffer, (const char *)text, (int)(line->display_length + trailing), 0,
                       (int)(line->display_length + trailing));
    hb_feature_t features[16];
    CHECK(whole_line_feature_count + 1 <= sizeof features / sizeof *features);
    if (whole_line_feature_count)
        memcpy(features, whole_line_features, whole_line_feature_count * sizeof *features);
    unsigned feature_count = whole_line_feature_count;
    if (whole_line_optical)
        features[feature_count++] = (hb_feature_t){.tag = HB_TAG('k', 'e', 'r', 'n'),
                                                   .value = 0,
                                                   .start = HB_FEATURE_GLOBAL_START,
                                                   .end = HB_FEATURE_GLOBAL_END};
    hb_shape(font, buffer, feature_count ? features : NULL, feature_count);
    if (whole_line_feature_count)
    {
        /* Whether the list changed this line: the same text shaped with the face's defaults. */
        hb_buffer_t *plain = hb_buffer_create();
        hb_buffer_set_cluster_level(plain, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
        hb_buffer_set_direction(plain, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        hb_buffer_set_script(plain, hb_buffer_get_script(buffer));
        hb_buffer_set_language(plain, hb_buffer_get_language(buffer));
        hb_buffer_set_flags(plain, hb_buffer_get_flags(buffer));
        hb_buffer_add_utf8(plain, (const char *)text, (int)(line->display_length + trailing), 0,
                           (int)(line->display_length + trailing));
        hb_shape(font, plain, NULL, 0);
        unsigned a = 0, z = 0;
        const hb_glyph_info_t *ai = hb_buffer_get_glyph_infos(buffer, &a);
        const hb_glyph_info_t *zi = hb_buffer_get_glyph_infos(plain, &z);
        const hb_glyph_position_t *ap = hb_buffer_get_glyph_positions(buffer, NULL);
        const hb_glyph_position_t *zp = hb_buffer_get_glyph_positions(plain, NULL);
        bool changed = a != z;
        for (unsigned i = 0; i < a && !changed; ++i)
            changed = ai[i].codepoint != zi[i].codepoint || ap[i].x_advance != zp[i].x_advance ||
                      ap[i].y_offset != zp[i].y_offset;
        whole_line_featured_lines += changed;
        hb_buffer_destroy(plain);
    }
    unsigned count = 0;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &count);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buffer, NULL);
    if (whole_line_optical && !rtl)
        CHECK(whole_line_optical_moves(font, upem, info, pos, count, &whole_line_optical_pairs));
    /* Compared in logical order: the line's runs in order, each run's clusters in order, right to
     * left each cluster's glyphs from its last, and the reference's from its last. */
    size_t n = 0;
    bool same = true;
    for (size_t r = line->first_run; r < line->first_run + line->run_count; ++r)
    {
        const litryn_line_compose_run *run = &cv->runs[r];
        same &= run->units_per_em == upem;
        for (size_t j = 0; j < run->glyph_count; ++j, ++n)
        {
            size_t g = run->first_glyph + j;
            if (rtl)
            {
                const litryn_line_compose_cluster c =
                    litryn_line_compose_cluster_at(cv, litryn_line_compose_glyph_at(cv, g).cluster);
                g = c.first_glyph + (c.first_glyph + c.glyph_count - 1 - g);
            }
            const litryn_typesetting_glyph x_value = litryn_line_compose_glyph_at(cv, g),
                                           *x = &x_value;
            const size_t cluster =
                litryn_line_compose_cluster_at(cv, x->cluster).display_start - line->display_start;
            const size_t k = rtl ? count - 1 - n : n;
            same &= n < count && info[k].codepoint == x->glyph && info[k].cluster == cluster &&
                    pos[k].x_advance == x->x_advance && pos[k].x_offset == x->x_offset &&
                    pos[k].y_offset == x->y_offset;
        }
    }
    /* The reference's glyphs past the display text are its consumed whitespace's. */
    for (size_t i = n; i < count; ++i)
        same &= info[rtl ? count - 1 - i : i].cluster >= line->display_length;
    /* The line's width is its text's shaped whole, measured once (one run here): its display
     * glyphs' advances summed and rounded once, wherever its patches ended. */
    int64_t design = 0;
    for (size_t i = 0; i < n && i < count; ++i)
        design += pos[rtl ? count - 1 - i : i].x_advance;
    litryn_layout_unit size = 0, width = 0;
    if (line->run_count)
        same &= litryn_layout_from_length(cv->runs[line->first_run].key.size, &size) == LITRYN_OK &&
                litryn_layout_scale_advance(design, size, upem, &width) == LITRYN_OK;
    if (width != line->natural_advance)
    {
        fprintf(stderr, "whole line %zu..%zu: width %lld, its text measured once %lld\n",
                line->logical_start, line->consumed_boundary, (long long)line->natural_advance,
                (long long)width);
        same = false;
    }
    if (!same)
        fprintf(stderr, "whole line %zu..%zu: %zu composed glyphs differ from %u shaped\n",
                line->logical_start, line->consumed_boundary, n, count);
    *glyphs += n;
    hb_buffer_destroy(buffer);
    hb_font_destroy(font);
    return same;
}

static size_t whole_line_fast_lines, whole_line_prepared, whole_line_original,
    whole_line_reconstructed, whole_line_suppressed[5], whole_line_spaced[5];

static size_t whole_line_words(const char *text)
{
    size_t words = 0;
    for (size_t i = 0; text[i]; ++i)
        words += text[i] != ' ' && (i == 0 || text[i - 1] == ' ');
    return words;
}

static bool whole_line_text(hb_font_t *font, const char *name, const char *text,
                            int64_t measure_points, bool hyphens, unsigned resource_first,
                            unsigned resource_end);

/* A seeded paragraph of `words` words, its fast route run with resources [first, end). */
static bool whole_line_paragraph(hb_font_t *font, const char *name, size_t words,
                                 int64_t measure_points, unsigned seed, unsigned resource_first,
                                 unsigned resource_end)
{
    static const char *const vocabulary[] = {"harbour",
                                             "lighthouse",
                                             "breakwater",
                                             "anchorage",
                                             "mooring",
                                             "navigation",
                                             "tarpaulin",
                                             "unloading",
                                             "quayside",
                                             "Wavering",
                                             "composition",
                                             "typography",
                                             "justification",
                                             "hyphenation",
                                             "paragraph",
                                             "measure",
                                             "mysterious",
                                             "recommendation",
                                             "Tavern",
                                             "extraordinary",
                                             "circumstances",
                                             "neighbourhood",
                                             "responsibility",
                                             "AVAILABLE",
                                             "independently",
                                             "uncomfortable;",
                                             "interpretation.",
                                             "Yesterday,",
                                             "a",
                                             "an",
                                             "the",
                                             "of",
                                             "to",
                                             "in",
                                             "it",
                                             "is",
                                             "fjord",
                                             "office"};
    char text[16384];
    size_t length = 0;
    litryn_u32 state = seed;
    for (size_t i = 0; i < words; ++i)
    {
        state = state * UINT32_C(1103515245) + 12345;
        const char *w = vocabulary[(state >> 8) % (sizeof vocabulary / sizeof *vocabulary)];
        CHECK(length + strlen(w) + 2 < sizeof text);
        if (i)
            text[length++] = ' ';
        memcpy(text + length, w, strlen(w));
        length += strlen(w);
    }
    text[length++] = '.';
    text[length] = 0;
    return whole_line_text(font, name, text, measure_points, true, resource_first, resource_end);
}

/* One paragraph's text composed in the face at the measure (whole_line_paragraph), its fast
 * route with each adjustment resource in [resource_first, resource_end) (0 none, 1 glyph scaling,
 * 2 letter spacing, 3 desired spacing, 4 all three). */
static bool whole_line_text(hb_font_t *font, const char *name, const char *text,
                            int64_t measure_points, bool hyphens, unsigned resource_first,
                            unsigned resource_end)
{
    const size_t words = whole_line_words(text);
    setup s = {0};
    static char source[20000];
    if (whole_line_format)
    {
        const int n = snprintf(source, sizeof source, "%s{%s}", whole_line_format, text);
        CHECK(n > 0 && (size_t)n < sizeof source);
    }
    CHECK(create(&s.f, whole_line_format ? source : text, 0));
    litryn_typography_request tq = request_for(&s.f);
    tq.baseline.font_size.absolute = (litryn_quantity_rational){.numerator = 5, .denominator = 36};
    litryn_typography_resolution tr;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    s.typography = tr.result;
    /* With a context's cache of optical profiles, as the editor shapes. */
    litryn_optical_cache optical;
    litryn_optical_cache_init(&optical, litryn_allocator_system());
    litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system(),
                                               .optical = &optical};
    CHECK(itemize(&s.f, s.typography, &s.input, &s.text));
    litryn_typesetting_request tq2 = {.itemization = s.input.result,
                                      .resolve_font = whole_line_resolve,
                                      .font_user = font,
                                      .shape = litryn_typesetting_harfbuzz_shape,
                                      .shape_user = &ctx,
                                      .direction = LITRYN_TYPESETTING_AUTO};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &tq2, &s.shaped) == LITRYN_OK &&
          s.shaped.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(litryn_typesetting_get(s.shaped.result, &s.tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &s.breaks) ==
          LITRYN_OK);
    CHECK(litryn_linebreak_get(s.breaks.result, &s.bv) == LITRYN_OK);
    litryn_hyphenation_request hq = {.linebreak = s.breaks.result, .provider = whole_line_provide};
    litryn_hyphenation_report hr;
    CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &hr) == LITRYN_OK &&
          hr.result);
    backend b = {0};
    spacing p = {.stretch = LITRYN_LAYOUT_ONE_INCH / 12, .shrink = LITRYN_LAYOUT_ONE_INCH / 48};
    litryn_paragraph_optimizer_request q =
        request(&s, hr.result, &b, &p, measure_points * (LITRYN_LAYOUT_ONE_INCH / 72));
    q.resolve_font = whole_line_resolve;
    q.font_user = font;
    q.shape = litryn_typesetting_harfbuzz_shape;
    q.shape_user = &ctx;
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v));
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_get(v.composition, &cv) == LITRYN_OK &&
          cv.line_count == v.line_count);
    const size_t paragraph_start = litryn_linebreak_paragraph_at(&s.bv, 0).logical_start;
    const size_t paragraph_end =
        paragraph_start + litryn_linebreak_paragraph_at(&s.bv, 0).logical_length;
    size_t glyphs = 0;
    size_t hyphenated = 0;
    for (size_t i = 0; i < cv.line_count; ++i)
        hyphenated +=
            litryn_paragraph_optimizer_line_at(v.result, i).discretionary && i + 2 < cv.line_count;
    /* Hyphenated lines stand mid-paragraph, each followed by its word's rest. */
    CHECK(hyphenated != 0 || !hyphens);
    /* The text's own lines, which a run from resource 0 checks (the others share them): each
     * equal to its text shaped whole, and the complete traversal's selection the same. */
    litryn_paragraph_optimizer_report complete = {0};
    if (resource_first == 0)
    {
        for (size_t i = 0; i < cv.line_count; ++i)
            CHECK(whole_line_compare(font, &cv, &cv.line_array[i], &s.text, paragraph_start,
                                     paragraph_end, &glyphs));
        litryn_paragraph_optimizer_view z;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.complete_traversal = true},
                  &complete) == LITRYN_OK &&
              complete.result);
        CHECK(litryn_paragraph_optimizer_get(complete.result, &z) == LITRYN_OK &&
              same_placement(&z, &v));
    }
    /* The fast route as the editor runs it (prepared boundaries, reconstructed spaces and
     * incoming prefixes proved original), each line it takes composed exactly beside it, with no
     * adjustment resource or with glyph scaling, letter spacing, desired spacing and all three;
     * the selection equals the exact reference's with the same resources. */
    size_t checked = 0, prepared = 0, original = 0;
    for (unsigned resources = resource_first; resources < resource_end; ++resources)
    {
        litryn_paragraph_optimizer_request qr = q;
        expansion_policy scaling = {.stretch = 20000, .shrink = 20000};
        tracking_test_policy letters = {.stretch = LITRYN_LAYOUT_ONE_INCH / 3000,
                                        .shrink = LITRYN_LAYOUT_ONE_INCH / 6000};
        const litryn_desired_spacing desired = {.word = 10,
                                                .letter = LITRYN_LAYOUT_ONE_INCH / 4000};
        litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b,
                                                        .reconstructed_spacing_intrinsic =
                                                            intrinsic,
                                                        .reconstructed_spacing_intrinsic_user = &p,
                                                        .retirement_oracle = true};
        if (resources == 1 || resources == 4)
        {
            qr.expansion_policy = expand_policy;
            qr.expansion_user = &scaling;
            options.expansion_intrinsic = expand_intrinsic;
            options.expansion_intrinsic_user = &scaling;
        }
        if (resources == 2 || resources == 4)
        {
            qr.tracking_policy = track_policy;
            qr.tracking_user = &letters;
            options.tracking_intrinsic = track_intrinsic;
            options.tracking_intrinsic_user = &letters;
        }
        if (resources == 3 || resources == 4)
        {
            qr.desired = desired_runs;
            qr.desired_user = (void *)&desired;
        }
        litryn_paragraph_optimizer_report reference;
        litryn_paragraph_optimizer_view rv;
        CHECK(resources == 0 ? true : optimize(&qr, &reference, &rv));
        litryn_paragraph_optimizer_report fast;
        litryn_paragraph_optimizer_view fv;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &qr, &options,
                                                           &fast) == LITRYN_OK &&
              fast.result);
        CHECK(litryn_paragraph_optimizer_get(fast.result, &fv) == LITRYN_OK &&
              same_placement(&fv, resources == 0 ? &v : &rv));
        const litryn_paragraph_interactive_work *fw = &fast.interactive;
        /* Every retirement holds (no failure), and no discharge's estimate exceeds the exact
         * width it stands for: a LEFT patch's after a hard hyphen's midpoint among them. */
        CHECK(fw->retirement_oracle_mismatches == 0 && fw->retirement_oracle_failures == 0 &&
              fw->retirement_oracle_overstated == 0);
        checked += fw->retirement_oracle_fast_lines;
        prepared += fw->prepared_reuse_edges;
        original += fw->prefix_identity_reuses;
        whole_line_fast_lines += fw->retirement_oracle_fast_lines;
        whole_line_prepared += fw->prepared_reuse_edges;
        whole_line_original += fw->prefix_identity_reuses;
        whole_line_reconstructed += fw->reconstruction_preparations;
        whole_line_suppressed[resources] += fw->suppressed_patch_lines;
        whole_line_spaced[resources] += fw->spaced_prefix_lines;
        litryn_paragraph_optimizer_destroy(fast.result);
        if (resources)
            litryn_paragraph_optimizer_destroy(reference.result);
    }
    printf("whole lines %s %zu words %lld pt resources %u-%u: %zu lines, %zu hyphenated "
           "mid-paragraph, %zu glyphs; fast %zu lines checked, %zu prepared, %zu original "
           "prefixes\n",
           name, words, (long long)measure_points, resource_first, resource_end - 1, cv.line_count,
           hyphenated, glyphs, checked, prepared, original);
    litryn_paragraph_optimizer_destroy(complete.result);
    litryn_paragraph_optimizer_destroy(r.result);
    litryn_hyphenation_destroy(hr.result);
    cleanup(&s);
    litryn_optical_cache_destroy(&optical);
    return true;
}

typedef struct whole_line_capture
{
    size_t count;
    litryn_typesetting_shaper_glyph glyphs[32];
} whole_line_capture;

static litryn_result whole_line_copy(void *user, const litryn_typesetting_shaper_glyph *glyphs,
                                     size_t count, litryn_u32 upem, litryn_u32 capabilities)
{
    (void)upem;
    (void)capabilities;
    whole_line_capture *c = user;
    if (count > 32)
        return LITRYN_ERROR_LIMIT;
    memcpy(c->glyphs, glyphs, count * sizeof *glyphs);
    c->count = count;
    return LITRYN_OK;
}

/* The static Source Serif's chained kerning rule moves a middle dot between two l's (or L's),
 * reading one glyph either side: in "x·x" no other lookup marks the boundaries beside the dot,
 * so the adapter's contextual hazards alone make them unsafe to concatenate there, and the
 * variable face, which has no such rule, leaves the boundary before the dot clear. */
static bool whole_line_contextual_marks(hb_font_t *font, bool contextual)
{
    static const unsigned char text[] = "x\xc2\xb7x";
    litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
    litryn_typesetting_shape_request q = {.utf8 = text,
                                          .logical_length = 4,
                                          .context_length = 4,
                                          .font_token = font,
                                          .direction = LITRYN_TYPESETTING_LTR,
                                          .script = {.tag = {'L', 'a', 't', 'n'}},
                                          .language = "en",
                                          .key = {.language = {.length = 2}},
                                          .beginning = true,
                                          .ending = true};
    whole_line_capture c = {0};
    bool accepted = false;
    CHECK(litryn_typesetting_harfbuzz_shape(&context, &q, whole_line_copy, &c, &accepted) ==
              LITRYN_OK &&
          accepted && c.count == 3 && c.glyphs[1].cluster_start == 1);
    const bool before = c.glyphs[1].flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
    const bool after = c.glyphs[2].flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
    CHECK(contextual ? before && after : !before);
    return true;
}

/* Local kerning leaves kerned pairs splicable in a left-to-right run: in this text every face
 * kerns some pair whose boundary nothing else marks, so a glyph is unsafe to break yet reported
 * safe to concatenate, the pair moving its first glyph alone from the two glyphs
 * (PARAGRAPH_OPTIMIZATION "Reshaped patches"); shaped right to left, every break mark stays a
 * concatenation mark. */
static bool whole_line_pair_marks(hb_font_t *font)
{
    static const unsigned char text[] = "AVAST To Tavern. Wave Yes";
    const size_t length = sizeof text - 1;
    litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
    for (unsigned rtl = 0; rtl < 2; ++rtl)
    {
        litryn_typesetting_shape_request q = {.utf8 = text,
                                              .logical_length = (litryn_u32)length,
                                              .context_length = (litryn_u32)length,
                                              .font_token = font,
                                              .direction = rtl ? LITRYN_TYPESETTING_RTL
                                                               : LITRYN_TYPESETTING_LTR,
                                              .level = (unsigned char)rtl,
                                              .script = {.tag = {'L', 'a', 't', 'n'}},
                                              .language = "en",
                                              .key = {.language = {.length = 2}},
                                              .beginning = true,
                                              .ending = true};
        whole_line_capture c = {0};
        bool accepted = false;
        CHECK(litryn_typesetting_harfbuzz_shape(&context, &q, whole_line_copy, &c, &accepted) ==
                  LITRYN_OK &&
              accepted && c.count == length);
        size_t splicable = 0;
        size_t kept = 0;
        for (size_t i = 0; i < c.count; ++i)
        {
            const bool brk = (c.glyphs[i].flags & LITRYN_TYPESETTING_UNSAFE_TO_BREAK) != 0;
            const bool concat = (c.glyphs[i].flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT) != 0;
            splicable += brk && !concat;
            kept += brk && concat;
        }
        CHECK(rtl ? kept && !splicable : splicable != 0);
    }
    return true;
}

enum
{
    WHOLE_LINE_FACES = 4,
    /* Per face: the marks, the first seed's paragraph at two measures with each resource alone,
     * the other seeds' at two measures, the kerned capitals at six measures with each resource. */
    WHOLE_LINE_FACE_UNITS = 1 + 2 * 5 + 4 + 5 + 3,
    WHOLE_LINE_UNITS = WHOLE_LINE_FACES * WHOLE_LINE_FACE_UNITS
};

/* One unit: u of face f (whole_line_shaping). The fast route of every unit but the marks' takes
 * lines from the index, prepared boundaries, reconstructed spaces and original prefixes, each equal
 * to its exact composition. */
static bool whole_line_unit(size_t f, size_t u)
{
    static const char *const files[] = {
        LITRYN_TEST_ROOT "/examples/resources/SourceSerifVariable-Roman.ttf",
        LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf",
        LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf",
        LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.ttf"};
    /* The static faces kern by pairs and by a chained contextual rule (one glyph either side of
     * its input), so their hazards add that rule's reach. */
    static const char *const names[] = {"Source Serif", "Tinos", "Source Serif static CFF",
                                        "Source Serif static TrueType"};
    /* Breaks after a space kerned with the capital after it ("spaces. A"): a LEFT patch of that
     * space alone after the original middle's full stop, and RIGHT patches ending in a space
     * ("A "), some lines ending with them. (Prose collapses a run of spaces, so the middle never
     * ends in one where such a patch begins.) */
    static const char *const kerned =
        "Typography begins with words and spaces. A paragraph can choose its lines together "
        "so that a short word on one line leaves more room for the next sentence. A native "
        "engine measures every glyph. A Tavern. A Wavering Yesterday. A AVAILABLE word.";
    const clock_t started = clock();
    hb_blob_t *blob = hb_blob_create_from_file_or_fail(files[f]);
    CHECK(blob != NULL);
    hb_face_t *face = hb_face_create(blob, 0);
    hb_font_t *font = hb_font_create(face);
    whole_line_fast_lines = whole_line_prepared = whole_line_original = 0;
    whole_line_reconstructed = 0;
    memset(whole_line_suppressed, 0, sizeof whole_line_suppressed);
    memset(whole_line_spaced, 0, sizeof whole_line_spaced);
    bool passed = true;
    unsigned resource = 0;
    if (u == 0)
        passed =
            (f == 1 || whole_line_contextual_marks(font, f >= 2)) && whole_line_pair_marks(font);
    else if (u <= 10)
    {
        resource = (unsigned)((u - 1) % 5);
        passed = whole_line_paragraph(font, names[f], 36, (u - 1) / 5 ? 216 : 144, 1, resource,
                                      resource + 1);
    }
    else if (u <= 14)
    {
        const unsigned seed = 2 + (unsigned)(u - 11) / 2;
        passed = whole_line_paragraph(font, names[f], 24 + 12 * seed, (u - 11) % 2 ? 216 : 144,
                                      seed, 0, 1);
    }
    else if (u < 20)
    {
        resource = (unsigned)(u - 15);
        for (int64_t measure = 96; passed && measure <= 216; measure += 24)
            passed =
                whole_line_text(font, names[f], kerned, measure, false, resource, resource + 1);
    }
    else
    {
        /* A features list (case forms and the slashed zero: tags no other property sets; a face
         * without one shapes as it would) over a text they change, then `kerning: optical` over
         * the seeded paragraph and the kerned capitals. */
        static const hb_feature_t listed[] = {
            {HB_TAG('c', 'a', 's', 'e'), 1, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END},
            {HB_TAG('z', 'e', 'r', 'o'), 1, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END}};
        whole_line_optical_pairs = whole_line_featured_lines = 0;
        memset(whole_line_kept_valid, 0, sizeof whole_line_kept_valid);
        if (u == 20)
        {
            whole_line_format = "\\format(features: [\"case\", \"zero\"])";
            whole_line_features = listed;
            whole_line_feature_count = sizeof listed / sizeof *listed;
        }
        else
        {
            whole_line_format = "\\format(kerning: optical)";
            whole_line_optical = true;
        }
        /* Parentheses, hyphen-minus and zeros, which `case` and `zero` change. */
        static const char *const cased =
            "Typography (since 1450) begins with words and spaces. A paragraph-level choice of "
            "lines (0 to 10 a page) leaves room for the next sentence. A native engine measures "
            "every glyph (all 2000 of them). A Tavern-keeper. A Wavering Yesterday (1990).";
        if (u == 21)
            passed = whole_line_paragraph(font, names[f], 36, 144, 1, 0, 1);
        else
            for (int64_t measure = 96; passed && measure <= 216; measure += 24)
                passed =
                    whole_line_text(font, names[f], u == 20 ? cased : kerned, measure, false, 0, 1);
        whole_line_format = NULL;
        whole_line_features = NULL;
        whole_line_feature_count = 0;
        whole_line_optical = false;
        printf("whole lines unit %zu.%zu: %zu lines featured, %zu pairs moved optically\n", f, u,
               whole_line_featured_lines, whole_line_optical_pairs);
        /* The list changes Source Serif's parentheses, hyphens and zeros; Tinos has neither
         * feature. */
        CHECK(u == 20 ? whole_line_featured_lines > 0 || f == 1 : whole_line_optical_pairs > 0);
    }
    hb_font_destroy(font);
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    CHECK(passed);
    if (u)
    {
        printf("whole lines unit %zu.%zu resource %u, %.1f s: %zu fast, %zu prepared, %zu "
               "original, %zu reconstructed, %zu suppressed patches, %zu spaced prefixes\n",
               f, u, resource, (double)(clock() - started) / CLOCKS_PER_SEC, whole_line_fast_lines,
               whole_line_prepared, whole_line_original, whole_line_reconstructed,
               whole_line_suppressed[resource], whole_line_spaced[resource]);
        /* `kerning: optical` shapes with `kern` off: no space is kerned, so none is
         * reconstructed or suppressed. */
        CHECK(whole_line_fast_lines && whole_line_prepared && whole_line_original &&
              (whole_line_reconstructed || u >= 21));
    }
    /* Lines ending in a reconstructed space alone (none in the variable Source Serif's texts of
     * capitals after spaces) and after an original prefix ending in
     * a space (none in Tinos), so each resource has both across the faces. */
    if (u && u < 21)
        CHECK((whole_line_suppressed[resource] || (f == 0 && u >= 15)) &&
              (whole_line_spaced[resource] || f == 1));
    return true;
}

/* Hyphenated paragraphs and kerned capitals in four faces, every composed line equal to its text
 * shaped whole, by the unit (whole_line_unit), in the selection's shard. */
static bool whole_line_shaping(shard_selection *selection)
{
    size_t ran = 0;
    for (size_t f = 0; f < WHOLE_LINE_FACES; ++f)
        for (size_t u = 0; u < WHOLE_LINE_FACE_UNITS; ++u)
            if (shard_selected(selection))
            {
                CHECK(whole_line_unit(f, u));
                ++ran;
            }
    CHECK(selection->count == WHOLE_LINE_UNITS);
    if (selection->taken)
        return true;
    printf("PASS whole-line shaping, %zu of %d units: composed lines equal their text shaped "
           "whole\n",
           ran, WHOLE_LINE_UNITS);
    return true;
}

#if defined(LITRYN_TEST_EXPANSION) && defined(LITRYN_TEST_MARGIN_PROTRUSION) && \
    defined(LITRYN_TEST_LINE_GEOMETRY) && defined(LITRYN_TEST_BLOCK_LAYOUT) && \
    defined(LITRYN_TEST_PAGINATION) && defined(LITRYN_TEST_GLYPH_GEOMETRY)
/* Output independent of patch extents (PARAGRAPH_OPTIMIZATION "Measurement groups"): the
 * paragraph's shaping marks more boundaries unsafe to concatenate than HarfBuzz does, so its
 * patches reach further (to the next allowed word start, or back to the previous one), and every
 * glyph's place, advance and scale must stay what the shorter patches give. A marked boundary is
 * one whose byte before is not a space, or, with `every` above one, a word start not counted a
 * multiple of `every`; no marks with `every` zero. Only the paragraph's shaping is marked: patches
 * are shaped plainly, so the glyphs they reshape across a marked boundary carry no mark. Every line
 * also equals its text shaped whole in its direction (whole_line_compare): a Hebrew paragraph in
 * Tinos, whose marked word starts are also unsafe to break so its lines reshape right to left, is
 * the right-to-left whole-line oracle (Tinos kerns no Hebrew pair, so it sees no kerned one). */
typedef struct extent_marks
{
    const litryn_text_itemization_view *text;
    size_t every;
    litryn_typesetting_harfbuzz_context *context;
    litryn_typesetting_emit_fn emit;
    void *sink;
    size_t logical_start;
    bool breaks; /* A marked word start is also unsafe to break: a line starting there reshapes. */
} extent_marks;

static bool extent_marked(const extent_marks *m, size_t at)
{
    if (m->every == 0 || at == 0)
        return false;
    if (*text_at(m->text, at - 1) != ' ')
        return true;
    size_t words = 0;
    for (size_t i = 0; i < at; ++i)
        words += *text_at(m->text, i) == ' ';
    return words % m->every != 0;
}

static litryn_result extent_emit(void *user, const litryn_typesetting_shaper_glyph *glyphs,
                                 size_t count, litryn_u32 upem, litryn_u32 capabilities)
{
    extent_marks *m = user;
    static litryn_typesetting_shaper_glyph copy[16384];
    if (count > sizeof copy / sizeof *copy)
        return LITRYN_ERROR_LIMIT;
    for (size_t i = 0; i < count; ++i)
    {
        copy[i] = glyphs[i];
        const size_t at = m->logical_start + glyphs[i].cluster_start;
        if (extent_marked(m, at))
            copy[i].flags |=
                LITRYN_TYPESETTING_UNSAFE_TO_CONCAT |
                (m->breaks && *text_at(m->text, at - 1) == ' ' ? LITRYN_TYPESETTING_UNSAFE_TO_BREAK
                                                               : 0);
    }
    return m->emit(m->sink, copy, count, upem, capabilities);
}

static litryn_result extent_shape(void *user, const litryn_typesetting_shape_request *q,
                                  litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    extent_marks *m = user;
    m->emit = emit;
    m->sink = sink;
    m->logical_start = q->logical_start;
    return litryn_typesetting_harfbuzz_shape(m->context, q, extent_emit, m, accepted);
}

typedef struct extent_output
{
    size_t glyph_count, line_count, reshaped;
    litryn_glyph_geometry_glyph glyphs[4096];
    litryn_layout_unit natural[256];
    size_t starts[256], ends[256];
} extent_output;

/* The paragraph composed and set (justification, glyph scaling, letter spacing, protrusion, line
 * and glyph geometry), by the exact search or (fast) the editor's interactive one. */
static bool extent_set(hb_font_t *font, const char *text, int64_t measure_points, size_t every,
                       unsigned resources, bool fast, extent_output *out)
{
    setup s = {0};
    CHECK(create(&s.f, text, 0));
    litryn_typography_request tq = request_for(&s.f);
    tq.baseline.font_size.absolute = (litryn_quantity_rational){.numerator = 5, .denominator = 36};
    litryn_typography_resolution tr;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    s.typography = tr.result;
    litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system()};
    /* Text other than ASCII (the Hebrew) is not hyphenated here: its lines reshape at the word
     * starts marked unsafe to break. */
    bool ascii = true;
    for (size_t i = 0; text[i]; ++i)
        ascii &= (unsigned char)text[i] < 0x80;
    /* Source with \format holds runs of several sizes, which whole_line_compare does not set. */
    const bool runs = strchr(text, '\\') != NULL;
    CHECK(itemize(&s.f, s.typography, &s.input, &s.text));
    CHECK(runs ||
          (s.text.utf8_length == strlen(text) && text_reads(&s.text, 0, text, strlen(text))));
    extent_marks marks = {.text = &s.text, .every = every, .context = &ctx, .breaks = !ascii};
    litryn_typesetting_request tq2 = {.itemization = s.input.result,
                                      .resolve_font = whole_line_resolve,
                                      .font_user = font,
                                      .shape = extent_shape,
                                      .shape_user = &marks,
                                      .direction = LITRYN_TYPESETTING_AUTO};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &tq2, &s.shaped) == LITRYN_OK &&
          s.shaped.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(litryn_typesetting_get(s.shaped.result, &s.tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &s.breaks) ==
          LITRYN_OK);
    CHECK(litryn_linebreak_get(s.breaks.result, &s.bv) == LITRYN_OK);
    litryn_hyphenation_request hq = {.linebreak = s.breaks.result, .provider = whole_line_provide};
    litryn_hyphenation_report hr;
    CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &hr) == LITRYN_OK &&
          hr.result);
    backend b = {0};
    spacing p = {.stretch = LITRYN_LAYOUT_ONE_INCH / 12, .shrink = LITRYN_LAYOUT_ONE_INCH / 48};
    litryn_paragraph_optimizer_request q =
        request(&s, hr.result, &b, &p, measure_points * (LITRYN_LAYOUT_ONE_INCH / 72));
    q.resolve_font = whole_line_resolve;
    q.font_user = font;
    q.shape = litryn_typesetting_harfbuzz_shape;
    q.shape_user = &ctx;
    expansion_policy scaling = {.stretch = 20000, .shrink = 20000};
    tracking_test_policy letters = {.stretch = LITRYN_LAYOUT_ONE_INCH / 3000,
                                    .shrink = LITRYN_LAYOUT_ONE_INCH / 6000};
    const litryn_desired_spacing desired = {.word = 10, .letter = LITRYN_LAYOUT_ONE_INCH / 4000};
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = certify_bounded,
                                                    .discretionary_intrinsic_user = &b,
                                                    .reconstructed_spacing_intrinsic = intrinsic,
                                                    .reconstructed_spacing_intrinsic_user = &p};
    if (resources & 1)
    {
        q.expansion_policy = expand_policy;
        q.expansion_user = &scaling;
        options.expansion_intrinsic = expand_intrinsic;
        options.expansion_intrinsic_user = &scaling;
    }
    if (resources & 2)
    {
        q.tracking_policy = track_policy;
        q.tracking_user = &letters;
        options.tracking_intrinsic = track_intrinsic;
        options.tracking_intrinsic_user = &letters;
    }
    if (resources & 4)
    {
        q.desired = desired_runs;
        q.desired_user = (void *)&desired;
    }
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    if (fast)
    {
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                           &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
    }
    else
        CHECK(optimize(&q, &r, &v));
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_get(v.composition, &cv) == LITRYN_OK);
    CHECK(cv.line_count <= sizeof out->natural / sizeof *out->natural);
    out->line_count = cv.line_count;
    /* Each line equal to its text shaped whole, in its direction, however far its patches reached
     * (without desired spacing, which a line's natural width holds beside its glyphs'). */
    size_t shaped = 0;
    for (size_t i = 0; !runs && !(resources & 4) && i < cv.line_count; ++i)
        CHECK(whole_line_compare(font, &cv, &cv.line_array[i], &s.text,
                                 litryn_linebreak_paragraph_at(&s.bv, 0).logical_start,
                                 litryn_linebreak_paragraph_at(&s.bv, 0).logical_start +
                                     litryn_linebreak_paragraph_at(&s.bv, 0).logical_length,
                                 &shaped));
    for (size_t i = 0; i < cv.line_count; ++i)
    {
        out->natural[i] = litryn_line_compose_line_at(&cv, i).natural_advance;
        out->starts[i] = litryn_line_compose_line_at(&cv, i).logical_start;
        out->ends[i] = litryn_line_compose_line_at(&cv, i).consumed_boundary;
    }
    /* Reshaped glyphs: those of a marked boundary's cluster without its mark. */
    out->reshaped = 0;
    for (size_t g = 0; every && g < cv.glyph_count; ++g)
    {
        const litryn_line_compose_cluster c_value = litryn_line_compose_cluster_at(
                                              &cv, litryn_line_compose_glyph_at(&cv, g).cluster),
                                          *c = &c_value;
        out->reshaped +=
            extent_marked(&marks, c->logical_start) &&
            !(litryn_line_compose_glyph_at(&cv, g).flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT);
    }
    litryn_font_expansion_report er = {0};
    litryn_tracking_report trr = {0};
    const litryn_tracking_result *tracking = v.tracking;
    if (!tracking)
    {
        const litryn_font_expansion_result *expansion = v.expansion;
        if (!expansion)
        {
            litryn_font_expansion_request eq = {.justification = v.justification};
            CHECK(litryn_font_expansion_build(litryn_allocator_system(), &eq, &er) == LITRYN_OK &&
                  er.result);
            expansion = er.result;
        }
        litryn_tracking_request trq = {.expansion = expansion};
        CHECK(litryn_tracking_build(litryn_allocator_system(), &trq, &trr) == LITRYN_OK &&
              trr.result);
        tracking = trr.result;
    }
    litryn_margin_protrusion_request pq = {.tracking = tracking};
    litryn_margin_protrusion_report pr;
    CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK &&
          pr.result);
    litryn_line_geometry_request gq = {
        .protrusion = pr.result, .font_metrics = geometry_metrics, .strut = geometry_strut};
    litryn_line_geometry_report gr;
    CHECK(litryn_line_geometry_build(litryn_allocator_system(), &gq, &gr) == LITRYN_OK &&
          gr.result);
    litryn_block_layout_request bq = {.geometry = gr.result};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK && br.result);
    litryn_pagination_request pageq = {.layout = br.result, .page_block_extent = 1000};
    litryn_pagination_report pager;
    CHECK(litryn_pagination_build(litryn_allocator_system(), &pageq, &pager) == LITRYN_OK &&
          pager.result);
    litryn_glyph_geometry_request glyphq = {.pagination = pager.result};
    litryn_glyph_geometry_report glyphr;
    CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &glyphq, &glyphr) == LITRYN_OK &&
          glyphr.result);
    litryn_glyph_geometry_view gv;
    CHECK(litryn_glyph_geometry_get(glyphr.result, &gv) == LITRYN_OK);
    CHECK(gv.glyph_count <= sizeof out->glyphs / sizeof *out->glyphs);
    out->glyph_count = gv.glyph_count;
    for (size_t li = 0, k = 0; li < gv.line_count; ++li)
    {
        for (size_t g = 0; g < gv.lines[li].glyph_count; ++g)
        {
            out->glyphs[k++] =
                litryn_glyph_geometry_glyph_at(&gv, li, gv.lines[li].first_glyph + g);
        }
    }
    litryn_glyph_geometry_destroy(glyphr.result);
    litryn_pagination_destroy(pager.result);
    litryn_block_layout_destroy(br.result);
    litryn_line_geometry_destroy(gr.result);
    litryn_margin_protrusion_destroy(pr.result);
    litryn_tracking_destroy(trr.result);
    litryn_font_expansion_destroy(er.result);
    litryn_paragraph_optimizer_destroy(r.result);
    litryn_hyphenation_destroy(hr.result);
    cleanup(&s);
    return true;
}

/* The same lines (starts and consumed ends): a reach the measure cannot hold makes lines
 * inadmissible, which no measuring rule decides; geometry is compared only between equal lines. */
static bool extent_same_lines(const extent_output *a, const extent_output *b)
{
    bool same = a->line_count == b->line_count;
    for (size_t i = 0; same && i < a->line_count; ++i)
        same = a->starts[i] == b->starts[i] && a->ends[i] == b->ends[i];
    return same;
}

/* Every glyph set alike: its glyph, face, place, advance and scale (its source indices name the
 * composition's records, which a longer patch numbers otherwise). *widest: the largest difference
 * of a line's natural width. */
static size_t extent_differences(const extent_output *a, const extent_output *b,
                                 litryn_layout_unit *widest)
{
    size_t differ = a->glyph_count != b->glyph_count;
    *widest = 0;
    for (size_t i = 0; i < a->line_count; ++i)
    {
        const litryn_layout_unit d = a->natural[i] > b->natural[i] ? a->natural[i] - b->natural[i]
                                                                   : b->natural[i] - a->natural[i];
        *widest = d > *widest ? d : *widest;
    }
    for (size_t i = 0; a->glyph_count == b->glyph_count && i < a->glyph_count; ++i)
    {
        const litryn_glyph_geometry_glyph *x = &a->glyphs[i], *y = &b->glyphs[i];
        differ += x->glyph != y->glyph || x->face.value != y->face.value ||
                  x->inline_origin != y->inline_origin || x->block_origin != y->block_origin ||
                  x->inline_advance != y->inline_advance || x->block_advance != y->block_advance ||
                  x->line != y->line ||
                  x->horizontal_scale_numerator * y->horizontal_scale_denominator !=
                      y->horizontal_scale_numerator * x->horizontal_scale_denominator;
    }
    return differ;
}

enum
{
    PATCH_EXTENT_UNITS = 5 /* Three Latin faces, the Hebrew and the sized runs. */
};

/* The paragraph set three ways in each face, measure and adjustment resource (glyph scaling 1,
 * letter spacing 2, desired spacing 4), by the exact and the fast search: patches as shaping
 * ends them, reaching to the next word start, and to the second. Which lines are admissible still
 * depends on a patch's reach (a line holds the whole patch it starts with); where the lines are
 * the same, each glyph must be set alike. */
static bool patch_extents(shard_selection *selection)
{
    static const char *const files[] = {
        LITRYN_TEST_ROOT "/examples/resources/SourceSerifVariable-Roman.ttf",
        LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf",
        LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf"};
    static const char *const names[] = {"Source Serif", "Tinos", "Source Serif static CFF"};
    static const char *const text =
        "Typography begins with extraordinary circumstances and responsibility: a paragraph "
        "chooses its lines together, so that hyphenation in the neighbourhood of a mysterious "
        "recommendation leaves composition independently uncomfortable. Yesterday, the "
        "lighthouse anchorage and its breakwater navigation waited for unloading.";

    /* Each resource by the fast search at 216 pt, none by the exact one at 168 and 216 pt. */
    static const struct
    {
        int64_t measure;
        unsigned resources;
        bool fast;
    } settings[] = {{216, 0, true}, {216, 1, true},  {216, 2, true}, {216, 4, true},
                    {216, 7, true}, {168, 0, false}, {216, 0, false}};

    /* Right to left: Hebrew in Tinos, which kerns no Hebrew pair and marks no Hebrew boundary, so
     * its patches are those the marks force, reshaped right to left. */
    static const char *const hebrew =
        "\xd7\x91\xd7\xa8\xd7\x90\xd7\xa9\xd7\x99\xd7\xaa \xd7\x91\xd7\xa8\xd7\x90 "
        "\xd7\x90\xd7\x9c\xd7\x94\xd7\x99\xd7\x9d \xd7\x90\xd7\xaa "
        "\xd7\x94\xd7\xa9\xd7\x9e\xd7\x99\xd7\x9d \xd7\x95\xd7\x90\xd7\xaa "
        "\xd7\x94\xd7\x90\xd7\xa8\xd7\xa5. \xd7\x95\xd7\x94\xd7\x90\xd7\xa8\xd7\xa5 "
        "\xd7\x94\xd7\x99\xd7\xaa\xd7\x94 \xd7\xaa\xd7\x94\xd7\x95 "
        "\xd7\x95\xd7\x91\xd7\x94\xd7\x95 \xd7\x95\xd7\x97\xd7\xa9\xd7\x9a "
        "\xd7\xa2\xd7\x9c \xd7\xa4\xd7\xa0\xd7\x99 \xd7\xaa\xd7\x94\xd7\x95\xd7\x9d "
        "\xd7\x95\xd7\xa8\xd7\x95\xd7\x97 \xd7\x90\xd7\x9c\xd7\x94\xd7\x99\xd7\x9d "
        "\xd7\x9e\xd7\xa8\xd7\x97\xd7\xa4\xd7\xaa \xd7\xa2\xd7\x9c "
        "\xd7\xa4\xd7\xa0\xd7\x99 \xd7\x94\xd7\x9e\xd7\x99\xd7\x9d.";
    /* Runs of other sizes inside, before and after hyphenated words: a patch stays in its run,
     * and its groups join that run's slice alone. */
    static const char *const sized =
        "Typography begins with extra\\format(font-size: 1.2em){ordinary} circumstances and "
        "respon\\format(font-size: 0.8em){sibility: a} paragraph chooses its lines together, so "
        "that hyphen\\format(font-size: 1.2em){ation in the neigh}bourhood of a mysterious "
        "recommendation leaves \\format(font-size: 1.2em){composition} independently "
        "uncomfortable. Yesterday, the lighthouse anchorage and its breakwater navigation waited "
        "for unloading.";
    static extent_output plain, word, far;
    size_t compared = 0, moved = 0, far_compared = 0, sized_breaks = 0;
    /* The sized runs' byte ranges in the typeset text (the source less its markup). */
    size_t sized_start[8], sized_end[8], sized_count = 0, typeset = 0;
    for (const char *c = sized; *c;)
    {
        if (*c == '\\')
        {
            c = strchr(c, '{') + 1;
            CHECK(sized_count < 8);
            sized_start[sized_count] = typeset;
        }
        else if (*c == '}')
        {
            sized_end[sized_count++] = typeset;
            ++c;
        }
        else
        {
            ++typeset;
            ++c;
        }
    }
    bool sized_ran = false;
    for (size_t f = 0; f < 5; ++f)
    {
        if (!shard_selected(selection))
            continue;
        const size_t face_compared = compared, face_far = far_compared;
        const clock_t started = clock();
        sized_ran |= f == 4;
        hb_blob_t *blob = hb_blob_create_from_file_or_fail(files[f < 3 ? f : 1]);
        CHECK(blob != NULL);
        hb_face_t *face = hb_face_create(blob, 0);
        hb_font_t *font = hb_font_create(face);
        const char *const paragraph = f < 3 ? text : f == 3 ? hebrew : sized;
        const bool rtl = f == 3;
        for (size_t k = 0; k < sizeof settings / sizeof *settings; ++k)
        {
            const int64_t measure = rtl ? settings[k].measure * 2 / 3 : settings[k].measure;
            const unsigned resources = settings[k].resources;
            const bool fast = settings[k].fast;
            CHECK(extent_set(font, paragraph, measure, 0, resources, fast, &plain));
            /* The Hebrew's lines reshape at marked word starts, every other one and more. */
            CHECK(extent_set(font, paragraph, measure, rtl ? 2 : 1, resources, fast, &word));
            CHECK(extent_set(font, paragraph, measure, rtl ? 3 : 2, resources, fast, &far));
            CHECK(extent_same_lines(&plain, &word) && word.reshaped > 0);
            /* Two words out the measure may not hold a patch and its line: other lines. */
            const bool far_same = extent_same_lines(&plain, &far);
            CHECK(!far_same || far.reshaped > word.reshaped);
            litryn_layout_unit near_width = 0, far_width = 0;
            const size_t near_glyphs = extent_differences(&plain, &word, &near_width);
            const size_t far_glyphs = far_same ? extent_differences(&plain, &far, &far_width) : 0;
            if (near_glyphs || far_glyphs)
                fprintf(stderr,
                        "%s %lld pt resources %u %s: %zu and %zu glyphs set otherwise, widths "
                        "%lld and %lld units apart\n",
                        f < 3 ? names[f]
                        : rtl ? "Tinos Hebrew"
                              : "Tinos sized runs",
                        (long long)measure, resources, fast ? "fast" : "exact", near_glyphs,
                        far_glyphs, (long long)near_width, (long long)far_width);
            moved += near_glyphs || far_glyphs;
            far_compared += far_same;
            ++compared;
            /* A line of the sized paragraph ends inside a sized run or at its edge. */
            for (size_t i = 0; f == 4 && i + 1 < plain.line_count; ++i)
                for (size_t r = 0; r < sized_count; ++r)
                    sized_breaks +=
                        plain.ends[i] >= sized_start[r] && plain.ends[i] <= sized_end[r] + 1;
        }
        hb_font_destroy(font);
        hb_face_destroy(face);
        hb_blob_destroy(blob);
        printf("patch extents unit %zu, %.1f s: %zu settings, %zu with the further reach\n", f,
               (double)(clock() - started) / CLOCKS_PER_SEC, compared - face_compared,
               far_compared - face_far);
        /* Most settings compare the further reach too, but in the variable Source Serif, whose
         * patches two words out hold other lines. */
        CHECK(f == 0 || 2 * (far_compared - face_far) > compared - face_compared);
    }
    CHECK(selection->count == PATCH_EXTENT_UNITS);
    if (selection->taken)
        return true;
    CHECK(sized_breaks > 0 || !sized_ran);
    printf("patch extents: %zu settings compared (%zu with the further reach), %zu set otherwise, "
           "%zu sized-run lines ending in or beside a sized run\n",
           compared, far_compared, moved, sized_breaks);
    CHECK(moved == 0);
    puts("PASS patch extents: every glyph set alike whatever its patches' reach");
    return true;
}
#endif
