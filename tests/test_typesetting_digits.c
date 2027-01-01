/* A number the document gives looks as the same one typed there does (typesetting_digits.h): texts
 * that show numbers are set with the digits read where they are shown and with all of them in the
 * text, and stand, break and paint alike to the last unit, in the release's families and under each
 * option that sets digits otherwise; and their texts hold no more digits themselves than that
 * takes. */
#include "composition_policy.h"
#include "document_follow.h"
#include "document_policy.h"
#include "font_opentype.h"
#include "test_file.h"
#include "test_inspection_read.h"
#include "text_layout.h"
#include "typesetting_digits.h"
#include "typesetting_harfbuzz.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

static const struct
{
    const char *family, *file;
    unsigned weight; /* Zero: a variable face, of its whole range. */
    bool italic;
} FACES[] = {
    {"Tinos", "tinos/Tinos-Regular.ttf", 400, false},
    {"Tinos", "tinos/Tinos-Italic.ttf", 400, true},
    {"Tinos", "tinos/Tinos-Bold.ttf", 700, false},
    {"Tinos", "tinos/Tinos-BoldItalic.ttf", 700, true},
    {"EB Garamond", "eb-garamond/EBGaramond-Variable.ttf", 0, false},
    {"EB Garamond", "eb-garamond/EBGaramond-Italic-Variable.ttf", 0, true},
    {"Source Serif 4", "source-serif-4/SourceSerif4-Variable.ttf", 0, false},
    {"Source Serif 4", "source-serif-4/SourceSerif4-Italic-Variable.ttf", 0, true},
    {"Source Sans 3", "source-sans-3/SourceSans3-Variable.ttf", 0, false},
    {"Source Sans 3", "source-sans-3/SourceSans3-Italic-Variable.ttf", 0, true},
    {"IBM Plex Sans", "ibm-plex-sans/IBMPlexSans-Variable.ttf", 0, false},
    {"IBM Plex Sans", "ibm-plex-sans/IBMPlexSans-Italic-Variable.ttf", 0, true},
    {"IBM Plex Mono", "ibm-plex-mono/IBMPlexMono-Regular.ttf", 400, false},
    {"IBM Plex Mono", "ibm-plex-mono/IBMPlexMono-Italic.ttf", 400, true},
    {"JetBrains Mono", "jetbrains-mono/JetBrainsMono-Variable.ttf", 0, false},
    {"JetBrains Mono", "jetbrains-mono/JetBrainsMono-Italic-Variable.ttf", 0, true},
    {"Libertinus Serif", "libertinus-serif/LibertinusSerif-Regular.otf", 400, false},
    {"Libertinus Serif", "libertinus-serif/LibertinusSerif-Italic.otf", 400, true},
    {"Libertinus Serif", "libertinus-serif/LibertinusSerif-Semibold.otf", 600, false},
    {"Libertinus Serif", "libertinus-serif/LibertinusSerif-SemiboldItalic.otf", 600, true},
    {"Libertinus Serif", "libertinus-serif/LibertinusSerif-Bold.otf", 700, false},
    {"Libertinus Serif", "libertinus-serif/LibertinusSerif-BoldItalic.otf", 700, true},
    {"Crimson Pro", "crimson-pro/CrimsonPro-Variable.ttf", 0, false},
    {"Crimson Pro", "crimson-pro/CrimsonPro-Italic-Variable.ttf", 0, true},
    {"Inter", "inter/Inter-Variable.ttf", 0, false},
    {"Inter", "inter/Inter-Italic-Variable.ttf", 0, true},
    {"Literata", "literata/Literata-Variable.ttf", 0, false},
    {"Literata", "literata/Literata-Italic-Variable.ttf", 0, true},
    {"Litryn Digit Kerning", "../../tests/fonts/digit-kerning/DigitKerning-Regular.ttf", 400,
     false},
    {"Litryn Digits To Four", "../../tests/fonts/digit-kerning/DigitsToFour-Regular.ttf", 400,
     false},
};

enum
{
    FACE_COUNT = sizeof(FACES) / sizeof(*FACES)
};

/* Text of a family set in options, and how many of the 180 digits of the numbers 10 to 99 are read
 * where they are shown: after a letter and a space, as its superscripts and as its subscripts, all
 * of them at the edges of lines that hang there. */
static const struct
{
    const char *family, *options;
    size_t late[3];
} CASES[] = {
    {"Tinos", "", {178, 178, 178}},
    {"Tinos", ", italic: true", {178, 178, 178}},
    {"Tinos", ", font-weight: 700", {178, 178, 178}},
    {"Tinos", ", font-weight: 700, italic: true", {178, 178, 178}},
    {"Tinos", ", tracking: 0.05em", {178, 178, 178}},
    {"Tinos", ", kerning: none", {180, 180, 180}},
    {"Tinos", ", kerning: optical", {0, 0, 0}},
    {"Tinos", ", caps: small", {0, 178, 178}},
    {"EB Garamond", "", {180, 142, 142}},
    {"EB Garamond", ", italic: true", {180, 0, 0}},
    {"EB Garamond", ", font-weight: 700", {180, 0, 0}},
    {"EB Garamond", ", digits: oldstyle", {180, 142, 142}},
    {"EB Garamond", ", digit-spacing: proportional", {0, 142, 142}},
    {"EB Garamond", ", digits: oldstyle, digit-spacing: tabular", {180, 142, 142}},
    {"EB Garamond", ", caps: small", {0, 142, 142}},
    {"EB Garamond", ", features: \"zero\"", {180, 142, 142}},
    {"EB Garamond", ", fractions: true", {142, 142, 142}},
    {"Source Serif 4", "", {180, 180, 180}},
    {"Source Serif 4", ", italic: true", {180, 180, 180}},
    {"Source Sans 3", "", {180, 180, 180}},
    {"Source Sans 3", ", italic: true", {0, 0, 0}},
    {"IBM Plex Sans", "", {180, 0, 0}},
    {"IBM Plex Sans", ", italic: true", {180, 0, 0}},
    {"IBM Plex Mono", "", {180, 180, 180}},
    {"IBM Plex Mono", ", italic: true", {180, 180, 180}},
    {"JetBrains Mono", "", {180, 180, 180}},
    {"JetBrains Mono", ", italic: true", {180, 180, 180}},
    {"Libertinus Serif", "", {180, 180, 180}},
    {"Libertinus Serif", ", italic: true", {161, 180, 180}},
    {"Libertinus Serif", ", font-weight: 600", {180, 180, 180}},
    {"Libertinus Serif", ", font-weight: 600, italic: true", {161, 180, 180}},
    {"Libertinus Serif", ", font-weight: 700", {180, 180, 180}},
    {"Libertinus Serif", ", font-weight: 700, italic: true", {180, 180, 180}},
    {"Crimson Pro", "", {0, 180, 180}},
    {"Crimson Pro", ", italic: true", {0, 123, 180}},
    {"Crimson Pro", ", digit-spacing: tabular", {180, 180, 180}},
    {"Inter", "", {0, 0, 0}},
    {"Inter", ", italic: true", {0, 0, 0}},
    {"Inter", ", digit-spacing: tabular", {180, 0, 0}},
    {"Literata", "", {0, 0, 0}},
    {"Literata", ", italic: true", {0, 0, 0}},
    {"Literata", ", digit-spacing: tabular", {180, 0, 0}},
    {"Litryn Digit Kerning", "", {159, 0, 159}},
    {"Litryn Digit Kerning", ", kerning: none", {161, 0, 161}},
    /* Digits stay in the family of the text before them, any of the list's. */
    {"Crimson Pro\", \"Tinos", "", {0, 180, 180}},
    {"Tinos\", \"Crimson Pro", "", {178, 178, 178}},
};

enum
{
    CASE_COUNT = sizeof(CASES) / sizeof(*CASES),
    SCRIPTS = 3
};

/* The release's families, and the fixture's. */
static litryn_font_opentype *provider(void)
{
    litryn_vector files[FACE_COUNT];
    litryn_font_opentype_face faces[FACE_COUNT];
    for (size_t i = 0; i < FACE_COUNT; ++i)
    {
        char path[1024];
        const int n = snprintf(path, sizeof(path), "%s/dependencies/fonts/%s", LITRYN_TEST_ROOT,
                               FACES[i].file);
        CHECK(n > 0 && (size_t)n < sizeof(path) && read_fixture(path, &files[i]));
        faces[i] = (litryn_font_opentype_face){
            .family = FACES[i].family,
            .family_length = strlen(FACES[i].family),
            .weight = FACES[i].weight,
            .style = FACES[i].italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE,
            .role = LITRYN_FONT_OPENTYPE_TEXT,
            .file = {.bytes = files[i].data, .length = files[i].length}};
    }
    litryn_font_opentype *fonts = NULL;
    CHECK(litryn_font_opentype_create_faces(
              litryn_allocator_system(), 1, faces, FACE_COUNT,
              (litryn_font_resource_limits){FACE_COUNT, 64000000, 128000000}, &fonts) == LITRYN_OK);
    for (size_t i = 0; i < FACE_COUNT; ++i)
    {
        litryn_vector_destroy(&files[i]);
    }
    return fonts;
}

/* What a document's numbers are asked by: the provider's faces. */
typedef struct setter
{
    litryn_font_opentype *fonts;
    litryn_typesetting_harfbuzz_context shaping;
    litryn_prose_face_reader margins;
    bool failing; /* Each question is asked again with allocations that fail. */
    size_t asked, failures;
} setter;

static litryn_typesetting_digits_request asking(setter *s)
{
    return (litryn_typesetting_digits_request){.allocator = litryn_allocator_system(),
                                               .resolve_font = litryn_font_opentype_resolve,
                                               .font_user = s->fonts,
                                               .shape = litryn_typesetting_harfbuzz_shape,
                                               .shape_user = &s->shaping,
                                               .script_glyphs = litryn_font_opentype_script_glyphs,
                                               .script_glyphs_user = s->fonts,
                                               .hang = litryn_prose_digits_hang,
                                               .hang_user = &s->margins};
}

/* A question one of whose allocations fails is refused, or answered as `answered` is: each of the
 * first ones in turn, then fewer the further on, others for each question. */
static size_t asked_failing(setter *s, const litryn_label_question *answered)
{
    size_t failures = 0;
    for (size_t at = 1;; at += 1 + (at + s->asked) % (1 + at / 16))
    {
        test_allocator_state memory = {.fail_on_attempt = at};
        litryn_typesetting_harfbuzz_context shaping = {.allocator = test_allocator_make(&memory)};
        litryn_typesetting_digits_request q = asking(s);
        q.allocator = test_allocator_make(&memory);
        q.shape_user = &shaping;
        litryn_vector kept;
        litryn_vector runs;
        CHECK(litryn_vector_init(&kept, test_allocator_make(&memory), sizeof(litryn_u64),
                                 _Alignof(litryn_u64)) == LITRYN_OK &&
              litryn_vector_init(&runs, litryn_allocator_system(), sizeof(litryn_label_run),
                                 _Alignof(litryn_label_run)) == LITRYN_OK &&
              litryn_vector_append(&runs, answered->runs, answered->run_count) == LITRYN_OK);
        litryn_label_question question = *answered;
        question.runs = runs.data;
        question.kept = &kept;
        const litryn_result r = litryn_typesetting_digits_own(&q, &question);
        const bool failed = memory.attempts >= at;
        CHECK(r == (failed ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
        for (size_t i = 0; !failed && i < answered->run_count; ++i)
        {
            CHECK(!memcmp(&question.runs[i].own, &answered->runs[i].own,
                          sizeof(answered->runs[i].own)));
        }
        litryn_vector_destroy(&runs);
        litryn_vector_destroy(&kept);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (!failed)
        {
            return failures;
        }
        ++failures;
    }
}

static litryn_result digits_own(void *user, const litryn_label_question *question)
{
    setter *s = user;
    const litryn_typesetting_digits_request q = asking(s);
    const litryn_result r = litryn_typesetting_digits_own(&q, question);
    CHECK(r == LITRYN_OK && question->run_count);
    ++s->asked;
    s->failures += s->failing ? asked_failing(s, question) : 0;
    return r;
}

static litryn_document_request typed(const document *d)
{
    litryn_document_request q = document_unlimited(document_policy(d->source, d->authored, ID));
    q.document.publishing = d->graph.result;
    return q;
}

/* The same, the numbers' digits read where the text is shown but for those it holds itself. */
static litryn_document_request numbered(const document *d, setter *s)
{
    litryn_document_request q = typed(d);
    q.document.digits = digits_own;
    q.document.digits_user = s;
    q.text = (litryn_text_reuse){
        .locate = locate_text, .locate_user = d->authored, .chunks = litryn_allocator_system()};
    return q;
}

static litryn_text_itemization_view text_of(const pass *p)
{
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(p->document.result)),
              &v) == LITRYN_OK);
    return v;
}

/* How many digits of a paragraph's numbers are read where it is shown, and how many chunks it is
 * in. */
static size_t late_digits(const litryn_text_itemization_view *v, size_t paragraph, size_t *chunks)
{
    litryn_text_cursor at = {0};
    const litryn_text_place *p = litryn_text_place_of_paragraph(&at, v->chunks, paragraph);
    size_t count = 0;
    *chunks = 0;
    for (; p->paragraph == paragraph; p = litryn_text_place_at(&at, v->chunks, p->index + 1))
    {
        ++*chunks;
        for (size_t i = 0; i < p->chunk->digits_count; ++i)
        {
            count += p->chunk->digits[i].length;
        }
    }
    return count;
}

static litryn_result font_metrics(void *user, const litryn_line_geometry_font_metrics_request *q,
                                  litryn_line_geometry_font_metrics *out)
{
    return litryn_font_opentype_metrics(user, q, out);
}

static litryn_result strut(void *user, const litryn_line_geometry_strut_request *q,
                           litryn_line_geometry_strut *out)
{
    (void)user;
    (void)q;
    *out = (litryn_line_geometry_strut){.above_baseline = LITRYN_LAYOUT_ONE_INCH / 8,
                                        .below_baseline = LITRYN_LAYOUT_ONE_INCH / 24};
    return LITRYN_OK;
}

/* A pass's text composed as its document says: on pages of its own, or on the document's first,
 * whose text may have first lines of another style. */
static litryn_text_display *shown_pages(const document *d, const pass *p, setter *s, bool own,
                                        litryn_text_display_view *out)
{
    const litryn_text_layout_frames frames = {.publishing = d->graph.result};
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(p->document.result, &policy) == LITRYN_OK);
    const litryn_text_layout_request q = {
        .items = litryn_content_realization_items(litryn_document_realization(p->document.result)),
        .resolve_font = litryn_font_opentype_resolve,
        .font_user = s->fonts,
        .shape = litryn_typesetting_harfbuzz_shape,
        .shape_user = &s->shaping,
        .metrics = font_metrics,
        .metrics_user = s->fonts,
        .strut = strut,
        .face_margins = litryn_font_opentype_face_margins,
        .face_margins_user = s->fonts,
        .script_glyphs = litryn_font_opentype_script_glyphs,
        .script_glyphs_user = s->fonts,
        .resources = litryn_font_opentype_resources(s->fonts),
        .publication = 1,
        .resource_namespace = 1,
        .measure = LITRYN_LAYOUT_ONE_INCH * 5 / 2,
        .page_extent = own ? LITRYN_LAYOUT_ONE_INCH * 4 : 0,
        .frames = own ? NULL : &frames,
        .limits = {10000, 100000, 1000000, 1000000, 1000000, 10000000, 640000000},
        .composition = policy.present ? &policy : NULL,
        .protrusion_tables = litryn_document_protrusion_tables(p->document.result)};
    litryn_text_layout_report r;
    CHECK(litryn_text_layout(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.display &&
          r.phase == LITRYN_TEXT_LAYOUT_READY);
    CHECK(litryn_text_display_get(r.display, out) == LITRYN_OK);
    return r.display;
}

/* The text of each display is read as it shows. */
static unsigned char *text_shown(const litryn_text_display_view *d)
{
    unsigned char *text = malloc(d->display_length);
    CHECK(text && litryn_text_display_copy_text(d, text) == LITRYN_OK);
    return text;
}

/* Whether line `i` stands and is painted alike in two displays, cluster by cluster. */
static bool line_same(const litryn_text_display_view *a, const litryn_text_display_view *b,
                      size_t i)
{
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(a, i);
    const litryn_glyph_geometry_line m = litryn_text_display_line_at(b, i);
    bool same = litryn_glyph_geometry_line_equal(&l, &m);
    for (size_t k = 0; same && k < l.cluster_count; ++k)
    {
        const litryn_text_display_cluster p =
            litryn_text_display_cluster_at(a, l.first_cluster + k);
        const litryn_text_display_cluster q =
            litryn_text_display_cluster_at(b, m.first_cluster + k);
        same = test_clusters_equal(&p, &q);
    }
    for (size_t k = 0; same && k < l.glyph_count; ++k)
    {
        const litryn_text_draw p = litryn_text_display_draw_at(a, l.first_glyph + k);
        const litryn_text_draw q = litryn_text_display_draw_at(b, m.first_glyph + k);
        const litryn_text_draw_style v = litryn_text_display_style_at(a, p.style);
        const litryn_text_draw_style w = litryn_text_display_style_at(b, q.style);
        same = test_glyphs_equal(&p.geometry, &q.geometry) && litryn_text_draw_style_alike(&v, &w);
    }
    return same;
}

/* The pass's pages are those of the document with all its digits in the text, all of it understood.
 */
static void as_typed(const document *d, const pass *late, setter *s, bool own)
{
    CHECK(!litryn_document_unknown_count(late->document.result) &&
          !litryn_document_problem_count(late->document.result));
    pass whole;
    CHECK(pass_make(litryn_allocator_system(), typed(d), NULL, &whole) == LITRYN_OK &&
          whole.preview.view);
    litryn_text_display_view a;
    litryn_text_display_view b;
    litryn_text_display *of_a = shown_pages(d, late, s, own, &a);
    litryn_text_display *of_b = shown_pages(d, &whole, s, own, &b);
    CHECK(a.display_length == b.display_length);
    unsigned char *x = text_shown(&a);
    unsigned char *y = text_shown(&b);
    CHECK(!memcmp(x, y, a.display_length));
    bool same = a.page_count == b.page_count && a.line_count == b.line_count &&
                a.cluster_count == b.cluster_count && a.draw_count == b.draw_count &&
                a.rule_count == b.rule_count;
    for (size_t i = 0; i < a.line_count && i < b.line_count; ++i)
    {
        if (!line_same(&a, &b, i))
        {
            const litryn_glyph_geometry_line l = litryn_text_display_line_at(&b, i);
            fprintf(stderr, "paragraph %zu, line %zu stands otherwise: %.*s\n", l.paragraph, i,
                    (int)l.logical_length, (const char *)y + l.logical_start);
            same = false;
        }
    }
    for (size_t i = 0; same && i < a.rule_count; ++i)
    {
        const litryn_text_rule p = litryn_text_display_rule_at(&a, i);
        const litryn_text_rule q = litryn_text_display_rule_at(&b, i);
        same = p.page == q.page && p.line == q.line && litryn_text_rule_alike(&p, &q);
    }
    CHECK(same);
    free(x);
    free(y);
    litryn_text_display_destroy(of_a);
    litryn_text_display_destroy(of_b);
    pass_drop(&whole);
}

typedef struct source_text
{
    char *bytes;
    size_t length;
} source_text;

#define SOURCE_CAPACITY ((size_t)1 << 20)

__attribute__((format(printf, 2, 3))) static void put(source_text *t, const char *format, ...)
{
    va_list values;
    va_start(values, format);
    const int n = vsnprintf(t->bytes + t->length, SOURCE_CAPACITY - t->length, format, values);
    va_end(values);
    CHECK(n >= 0 && (size_t)n < SOURCE_CAPACITY - t->length);
    t->length += (size_t)n;
}

static source_text text_begin(const char *options)
{
    source_text t = {malloc(SOURCE_CAPACITY), 0};
    CHECK(t.bytes);
    put(&t,
        "\\style(basic, font-family: \"Tinos\")\n"
        "\\document(style: basic, protrusion: true%s)\n"
        "\\style(for: \\heading, numbering: \"{n}\")\n"
        "\\style(small, font-size: 8pt)\n\\style(other, font-family: \"Litryn Digit "
        "Kerning\")\n\\style(wide, font-family: \"Crimson Pro\")\n"
        "\\paginate(p, width: 4in, height: 9in, margin: 0.75in){",
        options);
    return t;
}

/* The numbers 10 to 99 in every case, in lines set as `options` say beside `protrusion: true`; the
 * late digits of each counted as its case says, where `counted`. How many there are in all. */
static size_t every_pair(setter *s, const char *options, bool counted)
{
    static const char *const before[SCRIPTS] = {"a ", "a^{", "a_{"};
    static const char *const names[SCRIPTS] = {"text", "superscript", "subscript"};
    source_text t = text_begin(options);
    for (unsigned n = 10; n < 100; ++n)
    {
        put(&t, "\\heading(n%u%s){H}\n\n", n, n > 10 ? "" : ", start: 10");
    }
    for (size_t i = 0; i < CASE_COUNT * SCRIPTS; ++i)
    {
        put(&t, "\\format(font-family: [\"%s\"]%s){", CASES[i / SCRIPTS].family,
            CASES[i / SCRIPTS].options);
        for (unsigned n = 10; n < 100; ++n)
        {
            put(&t, "%s\\ref(n%u)%s ", before[i % SCRIPTS], n, i % SCRIPTS ? "}" : "");
        }
        put(&t, "}\n\n");
    }
    put(&t, "}\n");
    document d;
    document_open(&d, t.bytes);
    pass late;
    CHECK(pass_make(litryn_allocator_system(), numbered(&d, s), NULL, &late) == LITRYN_OK &&
          late.preview.view);
    const litryn_text_itemization_view v = text_of(&late);
    CHECK(v.paragraph_count == 90 + CASE_COUNT * SCRIPTS);
    size_t all = 0;
    bool as_expected = true;
    for (size_t i = 0; i < CASE_COUNT * SCRIPTS; ++i)
    {
        size_t chunks;
        const size_t count = late_digits(&v, 90 + i, &chunks);
        const size_t most = CASES[i / SCRIPTS].late[i % SCRIPTS];
        all += count;
        /* Where one chunk ends and the next begins the text may hold the number on each side. */
        if (counted && (count > most || most - count > 4 * (chunks - 1)))
        {
            fprintf(stderr, "%s%s, %s: %zu digits are read late in %zu chunks\n",
                    CASES[i / SCRIPTS].family, CASES[i / SCRIPTS].options, names[i % SCRIPTS],
                    count, chunks);
            as_expected = false;
        }
    }
    as_typed(&d, &late, s, true);
    CHECK(as_expected);
    pass_drop(&late);
    document_close(&d);
    free(t.bytes);
    return all;
}

/* Every case's numbers as the markers of lists, each in a format whose characters are kerned with
 * digits or not: a marker is one line whose width nothing else is set by, so all digits are read
 * where it is shown, however wide each is and whatever it is kerned with. Inter alone raises the
 * parentheses about its own digits, another glyph that no place tells of. How many there are. */
static size_t every_marker(setter *s)
{
    static const char *const formats[] = {"{n}.", "({n})", "T{n}V", "{n}"};
    static const unsigned starts[] = {1, 68, 1103};

    enum
    {
        ITEMS = 14,
        FORMATS = sizeof(formats) / sizeof(*formats)
    };

    size_t all = 0;
    bool as_expected = true;
    for (size_t k = 0; k < sizeof(starts) / sizeof(*starts); ++k)
    {
        source_text t = text_begin("");
        for (size_t i = 0; i < CASE_COUNT * FORMATS; ++i)
        {
            put(&t, "\\block(font-family: [\"%s\"]%s){\n", CASES[i / FORMATS].family,
                CASES[i / FORMATS].options);
            put(&t, "\\list(kind: numbered, numbering: \"%s\", start: %u){\n", formats[i % FORMATS],
                starts[k]);
            for (size_t n = 0; n < ITEMS; ++n)
            {
                put(&t, "\\item{Text}\n");
            }
            put(&t, "}\n}\n\n");
        }
        put(&t, "}\n");
        document d;
        document_open(&d, t.bytes);
        pass late;
        CHECK(pass_make(litryn_allocator_system(), numbered(&d, s), NULL, &late) == LITRYN_OK &&
              late.preview.view);
        const litryn_text_itemization_view v = text_of(&late);
        CHECK(v.paragraph_count == CASE_COUNT * FORMATS * ITEMS * 2);
        for (size_t i = 0; i < CASE_COUNT * FORMATS; ++i)
        {
            size_t late_ones = 0;
            size_t digits = 0;
            for (unsigned n = 0; n < ITEMS; ++n)
            {
                size_t chunks;
                late_ones += late_digits(&v, 2 * (i * ITEMS + n), &chunks);
                for (unsigned x = starts[k] + n; x; x /= 10)
                {
                    ++digits;
                }
            }
            all += late_ones;
            if (i % FORMATS == 1 && !strcmp(CASES[i / FORMATS].family, "Inter") &&
                !strstr(CASES[i / FORMATS].options, "tabular"))
            {
                digits = 0;
            }
            if (late_ones != digits)
            {
                fprintf(stderr, "%s%s, %s from %u: %zu of %zu digits are read late\n",
                        CASES[i / FORMATS].family, CASES[i / FORMATS].options, formats[i % FORMATS],
                        starts[k], late_ones, digits);
                as_expected = false;
            }
        }
        as_typed(&d, &late, s, true);
        pass_drop(&late);
        document_close(&d);
        free(t.bytes);
    }
    CHECK(as_expected);
    return all;
}

/* The numbers a to j, one after another, among other characters: in every case, then in texts of
 * their own. */
static const char BESIDE[] =
    "f\\ref(a)f (\\ref(b)). \\ref(c), 4\\ref(d)1 x\\ref(e)x: \\ref(f)\\ref(g) "
    "V\\ref(h)V \\ref(i)-\\ref(j) T^{\\ref(a)}y_{(\\ref(b))}";
static const char *const TEXTS[] = {
    "Some words come before the number, \\ref(a), and as many of them follow it here.",
    "(\\ref(b).\\ref(c)\\ref(d))",
    "Text with a \\underline{script^{\\ref(b)} in} it, and words behind.",
    "A mark, \\ref(b)\314\201 so, after the last digit, and one \314\201\\ref(c) before.",
    "\327\251\327\234\327\225\327\235 \\ref(b) \327\242\327\225\327\234\327\235 (\\ref(c))",
    "\\block(direction: rtl){\\ref(b) \327\251\327\234\327\225\327\235 \\ref(c). \\ref(d)}",
    "\\format(font-family: \"EB Garamond\", color: (r: 200, g: 0, b: 0)){In italics "
    "\\emph{f\\ref(b)} and out of them \\ref(c)\\emph{\\ref(d)}.}",
    "\\format(font-family: \"Crimson Pro\"){Words^{\\ref(b)^{a}} of a face^{\\ref(c) b}.}",
    "\\format(font-family: [\"Litryn Digits To Four\", \"Tinos\"]){Words^{of \303\251^{\\ref(b)}} "
    "in "
    "a script_{of one \303\251_{\\ref(c)}}.}",
    "\\format(font-family: [\"Litryn Digits To Four\", \"Tinos\"]){(\\ref(b)) \\ref(c), "
    "\303\251 \\ref(f) x \\ref(g)}",
    "\\format(font-family: \"Litryn Digit Kerning\"){Again \\ref(d)-00 and again "
    "\\ref(d)-\\ref(d) too, by a f\\rectangle(anchor: outside, width: 2mm, height: 2mm)"
    "\\ref(b).}",
    "\\format(font-family: [\"Litryn Digit Kerning\", \"Tinos\"]){To the left "
    "\342\200\256x\\ref(b)f 5\\ref(c) "
    "\\ref(d)x \\ref(e)f\342\200\254 and on.}",
    "\\format(font-family: [\"IBM Plex Mono\", \"EB Garamond\"]){\316\261\316\262\316\263 "
    "(\\ref(b)) \316\264\316\265\316\266 \\ref(c)}",
    "\\format(font-family: [\"IBM Plex Mono\", \"Tinos\"]){\327\251\\ref(b)\327\251 \\ref(c)}",
    "\\format(font-family: \"Tinos\", caps: small){small \\ref(b) capitals\\ref(c) S\\ref(d)}",
    "\\format(font-family: \"Litryn Digit Kerning\"){x\\ref(b)x f\\ref(c). 3\\ref(d)5 "
    "x\\ref(e) \\ref(f)x f\\format(color: (r: 0, g: 0, b: 200)){\\ref(g)}. f\\format(font-size: "
    "14pt){\\ref(h)}.}",
    "\\block(font-size: 18pt, font-weight: 700){\\ref(b) \\ref(c) \\ref(d) \\ref(e) \\ref(f)}",
    "Of \\ref(k) and \\ref(l), numbers of two parts, and \\ref(two, show: title), a title.",
    "\\format(font-family: \"Litryn Digit Kerning\"){Of \\ref(k) too, with a full stop.}",
    "\\list(kind: numbered, start: 7){\n\\item{one}\n\\item{two}\n\\item{three}\n\\item{four}\n"
    "\\item{five}\n}",
    "\\list(kind: numbered, start: 10){\n\\item{\\list(kind: numbered, start: 11){\n\\item{in}\n"
    "\\item{on}\n}}\n\\item{out}\n}"};

/* One after another over the same text: how many paragraphs each shapes again, all of them where
 * there are more or fewer than before, and how many digits are read late after it. */
static const struct
{
    edit edit;
    size_t shaped, late;
} EDITS[] = {
    {{"a letter before a number", "before the number", 6, 0, "x"}, 1, 918},
    {{"a letter right before one", "the number, ", 12, 0, "x"}, 1, 918},
    {{"it taken away", "the number, x", 12, 1, ""}, 1, 918},
    {{"a letter after one", "and as many", 2, 0, "x"}, 1, 918},
    {{"other numbers, each of as many digits", "start: 36", 7, 2, "56"}, 35, 924},
    {{"numbers that end in a one", "start: 56", 7, 2, "71"}, 42, 937},
    {{"the first of them", "start: 71", 7, 2, "1"}, 83, 509},
    {{"to eleven and on", "start: 1", 7, 1, "8"}, 77, 755},
    {{"past it", "start: 8", 7, 1, "11"}, 69, 868},
    {{"numbers of three digits", "start: 11", 7, 2, "96"}, 79, 1155},
    {{"with two ones", "start: 96", 7, 2, "108"}, 90, 1187},
    {{"of four", "start: 108", 7, 3, "1230"}, 91, 1807},
    {{"of two", "start: 1230", 7, 4, "50"}, 91, 939},
    {{"its digits as text", "\\ref(a), anxd", 0, 7, "50"}, 1, 937},
    {{"text as the number", "50, anxd", 0, 2, "\\ref(a)"}, 1, 939},
    {{"a digit beside the number", "\\ref(a), anxd", 7, 0, "0"}, 1, 939},
    {{"it before the number", "\\ref(a)0, anxd", 0, 8, "0\\ref(a)"}, 1, 939},
    {{"a title of zeros", "\\ref(a), anxd", 5, 1, "two, show: title"}, 1, 937},
    {{"the number again", "\\ref(two, show: title), anxd", 5, 16, "a"}, 1, 939},
    {{"a letter two after a number", "(\\ref(b)) \316\264", 10, 0, "x"}, 1, 939},
    {{"it taken away", "(\\ref(b)) x", 10, 1, ""}, 1, 939},
    {{"a zero of a label's own", "\"{n}\", start: 50", 0, WHOLE, "\"0{n}\", start: 5"}, 73, 710},
    {{"one of the number's", "\"0{n}\", start: 5", 0, WHOLE, "\"{n}\", start: 60"}, 73, 907},
    {{"a four before a full stop in one", "start: 60", 7, 2, "65"}, 36, 924},
    {{"a letter in the Greek text", "\316\264\316\265", 4, 0, "\316\265"}, 1, 924},
    {{"a longer list", "\\item{five}", 0, 0, "\\item{more}\n"}, 2, 926},
    {{"an item before the others", "\\item{one}", 0, 0, "\\item{first}\n"}, 3, 928},
};

static source_text text_of_places(void)
{
    source_text t = text_begin("");
    put(&t, "\\heading(a, numbering: \"{n}\", start: 36){H}\n\n");
    for (char id = 'b'; id <= 'j'; ++id)
    {
        put(&t, "\\heading(%c){H}\n\n", id);
    }
    put(&t, "\\heading(k, level: 2, numbering: \"{1}.{n}\", start: 10){K}\n\n"
            "\\heading(l, level: 2, numbering: \"{1}.{n}\"){L}\n\n\\heading(two){00}\n\n");
    for (size_t i = 0; i < CASE_COUNT; ++i)
    {
        put(&t, "\\format(font-family: [\"%s\"]%s){%s}\n\n", CASES[i].family, CASES[i].options,
            BESIDE);
    }
    for (size_t i = 0; i < sizeof(TEXTS) / sizeof(*TEXTS); ++i)
    {
        put(&t, "%s\n\n", TEXTS[i]);
    }
    put(&t, "\\contents\n}\n");
    return t;
}

static litryn_typesetting_request setting(const pass *p, setter *s)
{
    return (litryn_typesetting_request){.itemization = litryn_content_realization_items(
                                            litryn_document_realization(p->document.result)),
                                        .resolve_font = litryn_font_opentype_resolve,
                                        .font_user = s->fonts,
                                        .shape = litryn_typesetting_harfbuzz_shape,
                                        .shape_user = &s->shaping,
                                        .retain = true,
                                        .script_glyphs = litryn_font_opentype_script_glyphs,
                                        .script_glyphs_user = s->fonts};
}

static litryn_typesetting_report shaped(const litryn_typesetting_request *q)
{
    litryn_typesetting_report r;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_TYPESETTING_SHAPED && r.result);
    return r;
}

/* Each edit's text made and shaped from the one before is as made from nothing, and as typed. */
static size_t follow_numbers(setter *s)
{
    source_text t = text_of_places();
    document d;
    document_open(&d, t.bytes);
    pass last;
    s->failing = true;
    CHECK(pass_make(litryn_allocator_system(), numbered(&d, s), NULL, &last) == LITRYN_OK &&
          last.preview.view);
    s->failing = false;
    as_typed(&d, &last, s, true);
    litryn_typesetting_request q = setting(&last, s);
    litryn_typesetting_report set = shaped(&q);
    size_t kept = 0;
    size_t shown = 0;
    bool as_expected = true;
    for (size_t i = 0; i < sizeof(EDITS) / sizeof(*EDITS); ++i)
    {
        followed f;
        document_follow(&d, &EDITS[i].edit, &f);
        litryn_document_request next = numbered(&d, s);
        pass cold;
        CHECK(pass_make(litryn_allocator_system(), next, NULL, &cold) == LITRYN_OK &&
              cold.preview.view);
        followed_state(&f, &next);
        pass now;
        CHECK(pass_make(litryn_allocator_system(), next, &last, &now) == LITRYN_OK &&
              now.preview.view);
        CHECK(litryn_text_itemization_equal(
            litryn_content_realization_items(litryn_document_realization(now.document.result)),
            litryn_content_realization_items(litryn_document_realization(cold.document.result))));
        as_typed(&d, &now, s, true);
        q = setting(&now, s);
        litryn_typesetting_report whole = shaped(&q);
        q.previous = set.result;
        litryn_typesetting_report made = shaped(&q);
        CHECK(litryn_typesetting_equal(made.result, whole.result));
        kept += made.work.kept_clusters;
        const litryn_text_itemization_view v = text_of(&now);
        size_t late = 0;
        for (size_t p = 0; p < v.paragraph_count; ++p)
        {
            size_t chunks;
            late += late_digits(&v, p, &chunks);
        }
        shown += late;
        const size_t again = whole.work.paragraphs - made.work.kept_paragraphs;
        if (again != EDITS[i].shaped || late != EDITS[i].late)
        {
            fprintf(stderr, "%s: %zu paragraphs shaped again, %zu digits read late\n",
                    EDITS[i].edit.name, again, late);
            as_expected = false;
        }
        litryn_typesetting_destroy(whole.result);
        litryn_typesetting_destroy(set.result);
        set = made;
        pass_drop(&cold);
        pass_drop(&last);
        last = now;
        followed_drop(&f);
    }
    CHECK(as_expected && kept); /* Of the paragraphs shaped again too. */
    litryn_typesetting_destroy(set.result);
    pass_drop(&last);
    document_close(&d);
    free(t.bytes);
    return shown;
}

/* Texts whose numbers stand where something else than their own style sets them: a first line's
 * style or a drop cap's, whose fonts kern or widen digits as the text's does not; an object or
 * another family in their script; and beside them a soft hyphen, set as the text before it is, a
 * mark, set as its base, characters that show nothing, or a slash that makes one fraction of the
 * digits on its two sides. */
static void other_settings(setter *s)
{
    static const char *const texts[] = {
        "\\block(first-line-style: small){First \\ref(b) of a line of its own size, and enough "
        "words after it that a second line has \\ref(c) in it.}",
        "\\block(first-line-style: other){f\\ref(b) x\\ref(c)x 3\\ref(d) of a line in a family of "
        "its own, and enough words after it that a second line has f\\ref(b) in it.}",
        "\\block(drop-cap: 2){\\ref(b) words after a number whose first digit is a cap, and "
        "enough of them that lines stand below it, and more.}",
        "\\block(drop-cap: 2, drop-cap-letters: 2){\\ref(b) words after a number that is a cap, "
        "and enough of them that lines stand below it, and more.}",
        "\\block(drop-cap: 2, drop-cap-letters: 3, drop-cap-style: other){f\\ref(b) words after a "
        "cap in a family of its own, and enough of them that lines stand below it, and more.}",
        "\\block(drop-cap: 2, drop-cap-letters: 2, drop-cap-style: wide){\\ref(b) words after a "
        "cap in a family of its own, and enough of them that lines stand below it, and more.}",
        "\\block(drop-cap: 2, drop-cap-style: wide){\\ref(b) words after a cap in a family of its "
        "own, and enough of them that lines stand below it, and more.}",
        "\\format(font-family: \"EB Garamond\"){Words^{of \\rectangle(width: 2mm, height: 2mm) a "
        "script with \\ref(b)} and an object.}",
        "\\format(font-family: \"Litryn Digit Kerning\"){Words^{\\format(font-family: \"Libertinus "
        "Serif\"){\\ref(b)}\\ref(c)} of a script in two families.}",
        "Words^{\\ref(b), \\ref(c)} and more, a script with text at the end^{\\ref(d) e}",
        "\\format(font-family: \"IBM Plex Mono\", fractions: true){\\ref(b)/\\ref(c)} is one.",
        "Words \\ref(b)\342\201\240\342\201\240\342\201\240\342\201\240\\ref(c) across word "
        "joiners.",
        "Words (\\format(font-family: [\"Inter\", \"Tinos\"]){\302\255\\ref(b)}) after one.",
        "Words \\ref(b)\\format(font-family: \"EB Garamond\"){\302\255}\\ref(c) around one.",
        "Words \\ref(b)\\emph{\314\201}\\ref(c) around a mark, f\\emph{\314\201}\\ref(d) after "
        "one.",
    };
    static const unsigned starts[] = {50, 71, 10, 31, 100};
    for (size_t i = 0; i < sizeof(starts) / sizeof(*starts); ++i)
    {
        for (size_t k = 0; k < sizeof(texts) / sizeof(*texts); ++k)
        {
            source_text t = text_begin("");
            put(&t, "\\heading(a, start: %u){H}\n\n", starts[i]);
            for (char id = 'b'; id <= 'e'; ++id)
            {
                put(&t, "\\heading(%c){H}\n\n", id);
            }
            put(&t, "%s\n}\n", texts[k]);
            document d;
            document_open(&d, t.bytes);
            pass late;
            CHECK(pass_make(litryn_allocator_system(), numbered(&d, s), NULL, &late) == LITRYN_OK &&
                  late.preview.view);
            as_typed(&d, &late, s, false);
            pass_drop(&late);
            document_close(&d);
            free(t.bytes);
        }
    }
}

int main(void)
{
    litryn_font_opentype *fonts = provider();
    setter s = {.fonts = fonts,
                .shaping = {.allocator = litryn_allocator_system()},
                .margins = {litryn_font_opentype_face_margins, fonts}};
    const size_t pairs = every_pair(&s, "", true);
    /* A 7 that hangs at one edge, and no other digit, is held wherever it stands. */
    const size_t uneven =
        every_pair(&s, ", protrusion-amounts: [(characters: \"7\", left: 50%)]", false);
    CHECK(uneven < pairs);
    const size_t marked = every_marker(&s);
    const size_t shown = follow_numbers(&s);
    other_settings(&s);
    CHECK(s.failures);
    litryn_font_opentype_destroy(fonts);
    printf("PASS %zu and %zu digits of the numbers 10 to 99 in %zu texts are read where they are "
           "shown, and stand as typed ones do\n",
           pairs, uneven, (size_t)CASE_COUNT * SCRIPTS);
    printf("PASS so do all %zu of lists' markers\n", marked);
    printf("PASS so do %zu beside other characters, over %zu edits; %zu questions, %zu allocation "
           "failures\n",
           shown, sizeof(EDITS) / sizeof(*EDITS), s.asked, s.failures);
    return EXIT_SUCCESS;
}
