#include "edit_fixture.h"
#include "noted_text.h"
#include "realization_checks.h"
#include "shaping_records.h"
#include "test.h"
#include "text_bytes.h"
#include "text_itemize.h"
#include "typeset_fixture.h"
#include "typesetting.h"
#include "typesetting_analysis.h"
#include "typesetting_marks.h"
#include "utf8.h"
#ifdef LITRYN_TEST_LUAJIT
#include "document_examples.h"
#include "document_policy.h"
#include "lua_runtime.h"
#endif

#include <stdint.h>
#include <string.h>

static bool resolve(fixture *f, litryn_typography_result **out)
{
    litryn_typography_request request = request_for(f);
    litryn_typography_resolution resolution;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &request, &resolution) == LITRYN_OK);
    CHECK(resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
    *out = resolution.result;
    return true;
}

static bool itemize(fixture *f, const litryn_typography_result *typography,
                    litryn_text_itemize_report *out, litryn_text_itemization_view *view)
{
    CHECK(litryn_text_itemize(litryn_allocator_system(), f->source, source_id, typography, out) ==
          LITRYN_OK);
    CHECK(out->outcome == LITRYN_TEXT_ITEMIZED && out->result != NULL);
    CHECK(litryn_text_itemization_get(out->result, view) == LITRYN_OK);
    return true;
}

typedef struct backend
{
    size_t fonts, shapes, largest_egc;
    unsigned bad;
    bool ligature, split_faces, unavailable, font_error, shape_error;
    litryn_u64 roles; /* Of the face `b` and `x` take. */
    bool superiors;   /* Its faces have superior letters of one letter alone. */
    bool across;      /* Its `fi` ligature reaches across a word joiner. */
    bool dropped;     /* It gives a word joiner no glyph. */
    litryn_typesetting_shape_request calls[128];
    litryn_typesetting_font_request font_calls[3];
} backend;

static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    backend *b = user;
    if (b->fonts < 3)
        b->font_calls[b->fonts] = *q;
    ++b->fonts;
    if (b->font_error)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    if (q->scalar_count > b->largest_egc)
        b->largest_egc = q->scalar_count;
    *out = (litryn_typesetting_font){
        .found = !b->unavailable,
        .face = {.value = b->split_faces && q->scalars[0].value == 'b' ? 2 : 1},
        .token = b};
    if (q->scalars[0].value == 'b' || q->scalars[0].value == 'x')
    {
        out->face.value |= b->roles;
    }
    return LITRYN_OK;
}

static litryn_result shape(void *user, const litryn_typesetting_shape_request *q,
                           litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    backend *b = user;
    if (b->shapes < 128)
        b->calls[b->shapes] = *q;
    ++b->shapes;
    if (b->shape_error)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *accepted = b->bad != 8;
    if (b->bad == 8 || b->bad == 9)
        return LITRYN_OK;
    litryn_typesetting_shaper_glyph g[4096];
    size_t n = 0;
    size_t start = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < q->logical_length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, litryn_typesetting_shape_text(q)[i]))
        {
            if (n == 4096)
                return LITRYN_ERROR_LIMIT;
            g[n++] =
                (litryn_typesetting_shaper_glyph){.glyph = litryn_utf8_decoded_scalar(&decoder),
                                                  .x_advance = 500,
                                                  .y_offset = -2,
                                                  .cluster_start = start};
            start = i + 1;
        }
    }
    if (b->ligature && q->logical_length == 2 &&
        memcmp(litryn_typesetting_shape_text(q), "fi", 2) == 0)
    {
        n = 1;
        g[0].glyph = 999;
        g[0].flags = LITRYN_TYPESETTING_UNSAFE_TO_BREAK;
    }
    for (size_t i = 1; (b->across || b->dropped) && i + 1 < n; ++i)
    {
        const bool ligated =
            b->across && g[i - 1].glyph == 'f' && g[i].glyph == 0x2060 && g[i + 1].glyph == 'i';
        if (ligated || (b->dropped && g[i].glyph == 0x2060))
        {
            const size_t taken = ligated ? 2 : 1;
            memmove(g + i, g + i + taken, (n - i - taken) * sizeof(*g));
            n -= taken;
        }
    }
    if (q->direction == LITRYN_TYPESETTING_RTL)
    {
        for (size_t i = 0; i < n / 2; ++i)
        {
            litryn_typesetting_shaper_glyph tmp = g[i];
            g[i] = g[n - i - 1];
            g[n - i - 1] = tmp;
        }
    }
    if (b->bad == 1)
        g[0].cluster_start = q->logical_length;
    if (b->bad == 2)
        g[1].cluster_start = 1; /* Interior byte of initial é. */
    if (b->bad == 3)
    {
        g[0].cluster_start = 2;
        g[1].cluster_start = 0;
    }
    if (b->bad == 5)
        g[0].glyph = UINT64_MAX;
    if (b->bad == 6)
        g[0].x_advance = INT64_MAX;
    if (b->bad == 7)
        return emit(sink, g, SIZE_MAX, 1000, 0);
    if (b->bad == 11)
        n = 0;
    if (b->bad == 12)
    {
        n = 3;
        g[0] = (litryn_typesetting_shaper_glyph){.glyph = 70, .cluster_start = 0};
        g[1] = (litryn_typesetting_shaper_glyph){
            .glyph = 71, .cluster_start = 0, .flags = LITRYN_TYPESETTING_UNSAFE_TO_BREAK};
        g[2] = (litryn_typesetting_shaper_glyph){.glyph = 72, .cluster_start = 2};
        if (q->direction == LITRYN_TYPESETTING_RTL)
        {
            litryn_typesetting_shaper_glyph tmp = g[0];
            g[0] = g[2];
            g[2] = tmp;
        }
    }
    litryn_result status = emit(sink, g, n, b->bad == 4 ? 0 : 1000, 0);
    if (b->bad == 10 && status == LITRYN_OK)
        status = emit(sink, g, n, 1000, 0);
    return status;
}

static litryn_result superiors(void *user, litryn_typesetting_face face, unsigned position,
                               const unsigned char *utf8, size_t length, unsigned *out)
{
    (void)user;
    (void)face;
    (void)utf8;
    *out = position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT && length == 1
               ? LITRYN_TYPOGRAPHY_FEATURE_SUPS
               : LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    return LITRYN_OK;
}

static litryn_typesetting_request shaping(const litryn_text_itemization *input, backend *b)
{
    return (litryn_typesetting_request){.itemization = input,
                                        .resolve_font = font,
                                        .font_user = b,
                                        .shape = shape,
                                        .shape_user = b,
                                        .script_glyphs = b->superiors ? superiors : NULL,
                                        .script_glyphs_user = b};
}

typedef struct setup
{
    fixture f;
    litryn_typography_result *typography;
    litryn_text_itemize_report input;
    litryn_text_itemization_view text;
} setup;

static bool prepare(setup *s, const char *text, unsigned mode)
{
    CHECK(create(&s->f, text, mode));
    CHECK(resolve(&s->f, &s->typography));
    CHECK(itemize(&s->f, s->typography, &s->input, &s->text));
    return true;
}

static void cleanup(setup *s)
{
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
}

static bool grapheme_boundaries(const litryn_typesetting_view *view, size_t length)
{
    size_t next = 0;
    for (size_t byte = 0; byte < length; ++byte)
    {
        const bool starts = next < view->grapheme_count &&
                            litryn_typesetting_grapheme_at(view, next).logical_start == byte;
        CHECK(litryn_typesetting_grapheme_boundary(view, byte, NULL) == (starts ? next : SIZE_MAX));
        if (starts)
        {
            ++next;
        }
    }
    CHECK(next == view->grapheme_count);
    CHECK(litryn_typesetting_grapheme_boundary(view, length, NULL) == next);
    CHECK(litryn_typesetting_grapheme_boundary(view, SIZE_MAX, NULL) == SIZE_MAX);
    return true;
}

static bool execute(setup *s, backend *b, litryn_typesetting_direction direction,
                    litryn_typesetting_report *report, litryn_typesetting_view *v)
{
    litryn_typesetting_request q = shaping(s->input.result, b);
    q.direction = direction;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, report) == LITRYN_OK);
    if (report->outcome != LITRYN_TYPESETTING_SHAPED)
        fprintf(stderr, "unexpected typesetting outcome %d at %zu\n", report->outcome,
                report->logical_start);
    CHECK(report->outcome == LITRYN_TYPESETTING_SHAPED && report->result != NULL);
    CHECK(litryn_typesetting_get(report->result, v) == LITRYN_OK);
    CHECK(v->itemization == s->input.result);
    CHECK(grapheme_boundaries(v, s->text.utf8_length));
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        CHECK(litryn_typesetting_cluster_at(v, i).logical_length != 0);
        CHECK(litryn_typesetting_cluster_at(v, i).logical_start < s->text.utf8_length);
        if (i != 0)
            CHECK(litryn_typesetting_cluster_at(v, i).logical_start >
                  litryn_typesetting_cluster_at(v, i - 1).logical_start);
    }
    return true;
}

static bool basics(void)
{
    const char *texts[] = {
        "abc", "", "\\newline()", "abc\n\né λ 😀", "é 👩‍💻 🇩🇰", "\\strong{ }"};
    const size_t scalars[] = {3, 0, 1, 8, 9, 0};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < 6; ++i)
        {
            setup s;
            CHECK(prepare(&s, texts[i], mode));
            backend b = {0};
            litryn_typesetting_report r;
            litryn_typesetting_view v;
            CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
            CHECK(v.scalar_count == scalars[i]);
            CHECK(r.work.scalars == v.scalar_count && r.work.logical_bytes == s.text.utf8_length);
            CHECK(r.work.fallback_calls == b.fonts && r.work.shaper_calls == b.shapes);
            CHECK(v.paragraph_count == s.text.paragraph_count);
            if (i == 5)
                CHECK(v.paragraph_count == 0 && b.fonts == 0);
            if (i == 0)
                CHECK(v.run_count == 1 && v.glyph_count == 3 && b.fonts == 3);
            if (i == 1 || i == 2)
                CHECK(v.run_count == 0 && b.fonts == 0);
            if (i == 3)
                CHECK(v.paragraph_count == 2 &&
                      litryn_typesetting_scalar_at(&v, 3).logical_start == 3);
            if (i == 4)
                CHECK(b.largest_egc == 3 && b.fonts == 5);
            litryn_typesetting_destroy(r.result);
            cleanup(&s);
        }
    return true;
}

/* Final Unicode 18 script ranges and GB9c vectors; production pipeline, not
 * dependency version strings. Each case also runs on fragmented/reusable input. */
static bool unicode_generation(void)
{
    const struct
    {
        const char *text, *tag;
        size_t scalars;
    } cases[] = {
        {"𘸀", "Jurc", 1}, {"𘹂", "Jurc", 1}, {"𙆑", "Jurc", 1},
        {"𙆠", "Jurc", 1}, {"𙇒", "Jurc", 1}, {"𒖨", "Pcun", 1},
        {"𒘀", "Pcun", 1},  {"𒙋", "Pcun", 1},  {"𽀀", "Seal", 1},
        {"𽄀", "Seal", 1}, {"𿰿", "Seal", 1}, {"ᬅ᭄ᬳᬃ", NULL, 4}, /* GraphemeBreakTest line 871. */
        {"ᳵক", NULL, 2},                                        /* GraphemeBreakTest line 875. */
        {"𑨺𑨋", NULL, 2},                                        /* GraphemeBreakTest line 879. */
    };

    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            setup s;
            CHECK(prepare(&s, cases[i].text, mode));
            backend b = {0};
            litryn_typesetting_report r;
            litryn_typesetting_view v;
            CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
            CHECK(v.scalar_count == cases[i].scalars && b.fonts == 1 && b.shapes == 1);
            CHECK(b.largest_egc == cases[i].scalars && v.run_count == 1);
            if (cases[i].tag != NULL)
                CHECK(memcmp(litryn_typesetting_run_at(&v, 0).record->script.tag, cases[i].tag,
                             4) == 0);
            CHECK(litryn_typesetting_run_at(&v, 0).logical_start == 0 &&
                  litryn_typesetting_run_at(&v, 0).logical_length == strlen(cases[i].text));
            litryn_typesetting_destroy(r.result);
            cleanup(&s);
        }
    puts("PASS: Unicode 18 Jurc/Pcun/Seal pipeline and Balinese/Bengali/Zanabazar EGCs");
    return true;
}

static bool bidi_scripts(void)
{
    const char *texts[] = {"abc",
                           "العربية abc אב",
                           "123",
                           "a\u202Ab\u202Cc",
                           "אב\\newline()abc",
                           "abc\\newline()אב",
                           "a\\newline()\\newline()b"};
    for (size_t i = 0; i < 7; ++i)
        for (unsigned direction = 0; direction < 3; ++direction)
        {
            setup s;
            CHECK(prepare(&s, texts[i], 0));
            backend b = {0};
            litryn_typesetting_report r;
            litryn_typesetting_view v;
            CHECK(execute(&s, &b, (litryn_typesetting_direction)direction, &r, &v));
            CHECK(v.paragraph_count == 1);
            CHECK(litryn_typesetting_paragraph_at(&v, 0).base_level ==
                  (direction == LITRYN_TYPESETTING_RTL ||
                           (direction == LITRYN_TYPESETTING_AUTO && (i == 1 || i == 4))
                       ? 1
                       : 0));
            for (size_t j = 1; j < v.run_count; ++j)
                CHECK(litryn_typesetting_run_at(&v, j).logical_start >
                      litryn_typesetting_run_at(&v, j - 1).logical_start);
            if (i == 0)
                CHECK(memcmp(litryn_typesetting_run_at(&v, 0).record->script.tag, "Latn", 4) == 0);
            if (i == 1)
            {
                bool arab = false, hebr = false, latn = false;
                for (size_t j = 0; j < v.run_count; ++j)
                {
                    arab |=
                        memcmp(litryn_typesetting_run_at(&v, j).record->script.tag, "Arab", 4) == 0;
                    hebr |=
                        memcmp(litryn_typesetting_run_at(&v, j).record->script.tag, "Hebr", 4) == 0;
                    latn |=
                        memcmp(litryn_typesetting_run_at(&v, j).record->script.tag, "Latn", 4) == 0;
                }
                CHECK(arab && hebr && latn);
            }
            if (i == 2)
                CHECK(memcmp(litryn_typesetting_run_at(&v, 0).record->script.tag, "Zyyy", 4) == 0);
            if (i == 3 && direction == 0)
            {
                bool zero = false, two = false;
                for (size_t j = 0; j < v.run_count; ++j)
                {
                    zero |= litryn_typesetting_run_at(&v, j).record->level == 0;
                    two |= litryn_typesetting_run_at(&v, j).record->level == 2;
                }
                CHECK(zero && two);
            }
            if (i >= 4)
            {
                size_t breaks = 0;
                for (size_t j = 0; j < v.scalar_count; ++j)
                    if (litryn_typesetting_scalar_at(&v, j).kind == LITRYN_TEXT_ITEM_HARD_BREAK)
                    {
                        ++breaks;
                        CHECK(litryn_typesetting_scalar_at(&v, j).value == 10 &&
                              *text_at(&s.text,
                                       litryn_typesetting_scalar_at(&v, j).logical_start) == 10);
                    }
                CHECK(b.fonts + breaks == v.grapheme_count);
                for (size_t j = 0; j < b.shapes; ++j)
                    CHECK(b.calls[j].beginning && b.calls[j].ending);
            }
            litryn_typesetting_destroy(r.result);
            cleanup(&s);
        }
    /* The shaper sets right to left; the records keep the clusters and their glyphs in logical
     * order. */
    setup s;
    CHECK(prepare(&s, "אבג", 0));
    backend b = {0};
    litryn_typesetting_report r;
    litryn_typesetting_view v;
    CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
    CHECK(v.glyph_count == 3 && litryn_typesetting_glyph_at(&v, 0).glyph == 0x5d0 &&
          litryn_typesetting_glyph_at(&v, 2).glyph == 0x5d2);
    CHECK(litryn_typesetting_glyph_at(&v, 0).cluster == 0 &&
          litryn_typesetting_glyph_at(&v, 2).cluster == 2);
    CHECK(litryn_typesetting_cluster_at(&v, 0).logical_start == 0 &&
          litryn_typesetting_cluster_at(&v, 2).logical_start == 4);
    litryn_typesetting_destroy(r.result);
    cleanup(&s);
    return true;
}

/* A text's characters gathered to be analysed, each between digits, and the script of their
 * letters. */
typedef struct plain_batch
{
    litryn_shape_analysis analysis;
    unsigned char letters;
} plain_batch;

/* Text called plain (litryn_shape_plain) stands at level zero in one script, whose the two
 * algorithms say too. */
static bool plain_checked(plain_batch *p)
{
    static const litryn_typesetting_direction policies[] = {LITRYN_TYPESETTING_AUTO,
                                                            LITRYN_TYPESETTING_LTR};
    litryn_shape_analysis *a = &p->analysis;
    const size_t count = a->codepoints.length;
    litryn_typesetting_script script = {{0}};
    for (size_t k = 0; k <= 2 && count; ++k)
    {
        CHECK((k ? litryn_shape_analyze(a, policies[k - 1])
                 : litryn_shape_analyze_plain(a, p->letters)) == LITRYN_OK);
        CHECK(!a->base_level && a->levels.length == count && a->scripts.length == count);
        const unsigned char *levels = a->levels.data;
        const litryn_typesetting_script *scripts = a->scripts.data;
        script = k ? script : *scripts;
        for (size_t i = 0; i < count; ++i)
        {
            CHECK(!levels[i] && !memcmp(scripts[i].tag, script.tag, 4));
        }
    }
    litryn_vector_clear(&a->codepoints);
    p->letters = 0;
    return true;
}

static bool plain_text(void)
{
    static const litryn_u32 digit = '1';
    plain_batch p = {.letters = 0};
    CHECK(litryn_shape_analysis_init(&p.analysis, litryn_allocator_system()) == LITRYN_OK);
    size_t plain = 0;
    for (litryn_u32 c = 0; c <= 0x10ffff; ++c)
    {
        unsigned char letters = p.letters;
        if ((c >= 0xd800 && c <= 0xdfff) || litryn_shape_directed(c))
        {
            unsigned char none = 0;
            CHECK((c >= 0xd800 && c <= 0xdfff) || !litryn_shape_plain(&c, 1, &none));
            continue;
        }
        /* Letters of a second script are no longer plain beside these. */
        if (!litryn_shape_plain(&c, 1, &letters) || p.analysis.codepoints.length >= 2048)
        {
            CHECK(plain_checked(&p));
            letters = 0;
            CHECK(litryn_shape_plain(&c, 1, &letters));
        }
        p.letters = letters;
        CHECK(litryn_vector_push(&p.analysis.codepoints, &c, sizeof(c)) == LITRYN_OK);
        CHECK(litryn_vector_push(&p.analysis.codepoints, &digit, sizeof(digit)) == LITRYN_OK);
        ++plain;
    }
    CHECK(plain_checked(&p) && plain > 1000000);
    /* Read as text, a line feed is a hard break, which is plain. */
    static const unsigned char lines[] = "a\n\u03b1";
    litryn_shape_analysis *a = &p.analysis;
    CHECK(litryn_shape_read(a, lines, 4) == LITRYN_OK && a->codepoints.length == 3);
    const litryn_u32 *read = a->codepoints.data;
    unsigned char letters = 0;
    CHECK(read[0] == 'a' && read[1] == 0x2028 && read[2] == 0x3b1 &&
          litryn_shape_plain(read, 2, &letters) && letters &&
          litryn_shape_analyze_plain(a, letters) == LITRYN_OK &&
          !memcmp(a->scripts.data, "LatnLatn", 8) && !litryn_shape_plain(read, 3, &letters));
    CHECK(litryn_shape_read(a, lines, 3) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_shape_analysis_destroy(a);
    return true;
}

/* ---- Parts of a text and the pairs around them. ---- */

static litryn_result set_text(litryn_shape_analysis *a, const litryn_u32 *text, size_t count)
{
    litryn_vector_clear(&a->codepoints);
    return litryn_vector_append(&a->codepoints, text, count);
}

/* Every character that closes a bracket is the partner of one that opens it, the two algorithms
 * agree: between Hebrew letters in an English paragraph a bracket stands with them, and with the
 * paragraph where its pair has English in it. */
static bool bracket_pairs(litryn_shape_analysis *a)
{
    litryn_u32 opens[128];
    litryn_u32 closes[128];
    size_t openers = 0;
    size_t closers = 0;
    for (litryn_u32 c = 0; c <= 0x10ffff; ++c)
    {
        const litryn_shape_reach reach = litryn_shape_reach_of(c);
        CHECK(openers < 128 && closers < 128);
        if (reach == LITRYN_SHAPE_OPENS)
        {
            opens[openers++] = c;
        }
        else if (reach == LITRYN_SHAPE_CLOSES)
        {
            closes[closers++] = c;
        }
    }
    CHECK(openers == closers && openers > 50);
    for (size_t i = 0; i < openers; ++i)
    {
        size_t partners = 0;
        for (size_t j = 0; j < closers; ++j)
        {
            const litryn_u32 text[] = {0x5d0, opens[i], 0x5d0, 'a', 0x5d0, closes[j], 0x5d0};
            CHECK(set_text(a, text, 7) == LITRYN_OK && litryn_shape_pair(a) == LITRYN_OK &&
                  litryn_shape_analyze(a, LITRYN_TYPESETTING_LTR) == LITRYN_OK);
            const bool *paired = a->paired.data;
            const unsigned char *levels = a->levels.data;
            CHECK(paired[1] == !levels[1] && paired[5] == !levels[5] && paired[1] == paired[5] &&
                  !paired[0] && !paired[2] && !paired[3] && !paired[4] && !paired[6]);
            CHECK(a->loose.open == 1 && a->loose.opens == !paired[1] &&
                  a->loose.closes == !paired[1] && !a->loose.far);
            partners += paired[1];
        }
        CHECK(partners == 1);
    }
    return true;
}

/* The next character after *c, or before it, that settles what is read beside it, or that reaches
 * to such letters only; round again where there is none. */
static litryn_u32 character_after(litryn_u32 *c, bool settles, bool down)
{
    enum
    {
        EACH = 0x32000, /* Of the characters past this one some are enough. */
        LAST = 0x110000
    };

    do
    {
        const litryn_u32 step = *c < EACH ? 1 : 97;
        *c = down ? (*c ? *c - (*c < step ? *c : step) : LAST - 1) : (*c + step) % LAST;
    } while (
        (*c >= 0xd800 && *c <= 0xdfff) || *c == '\n' ||
        (settles ? !litryn_shape_settles(*c) : litryn_shape_reach_of(*c) != LITRYN_SHAPE_NEAR));
    return *c;
}

/* A part of a text between two letters that settle what is beside them takes from the whole, which
 * stands in brackets, what it takes alone, in a paragraph of either direction: with every such
 * letter at its ends and every character that reaches no further than to them in it. */
static bool text_parts(litryn_shape_analysis *whole, litryn_shape_analysis *part)
{
    enum
    {
        PARTS = 512,
        MOST = 8 /* The characters of a part, the letter after it apart. */
    };

    static const litryn_u32 others[] = {0, ' ', '1', 0x301, '.', '-', '%', 0xad, 0x200d};
    const size_t kinds = sizeof(others) / sizeof(*others);
    size_t parts = 0;
    for (unsigned base = 0; base < 2; ++base)
    {
        const litryn_typesetting_direction policy =
            base ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
        litryn_u32 letter = 0;
        litryn_u32 near = 0;
        for (size_t batch = 0; batch < (test_size_reduced() ? 40 : 420); ++batch)
        {
            litryn_u32 text[PARTS * MOST + 4];
            size_t starts[PARTS + 1];
            size_t n = 0;
            text[n++] = '(';
            text[n++] = base ? 0x5d0 : 'a'; /* At the paragraph's level: the pair is. */
            for (size_t i = 0; i < PARTS; ++i, ++parts)
            {
                const bool pair = parts % 5 == 0;
                const litryn_u32 beside[] = {others[parts % kinds], others[parts / kinds % kinds]};
                starts[i] = n;
                text[n++] = character_after(&letter, true, base);
                n += pair;
                text[n - pair] = pair ? '[' : text[n - pair];
                text[n] = beside[0];
                n += beside[0] != 0;
                text[n++] = character_after(&near, false, base);
                text[n] = beside[1];
                n += beside[1] != 0;
                text[n] = ']';
                n += pair;
            }
            starts[PARTS] = n;
            text[n++] = 'a';
            text[n++] = ')';
            CHECK(set_text(whole, text, n) == LITRYN_OK && litryn_shape_pair(whole) == LITRYN_OK &&
                  litryn_shape_analyze(whole, policy) == LITRYN_OK);
            CHECK(!whole->loose.opens && !whole->loose.closes && !whole->loose.far &&
                  whole->loose.open == 2 && whole->base_level == base);
            const unsigned char *levels = whole->levels.data;
            const bool *paired = whole->paired.data;
            const litryn_typesetting_script *scripts = whole->scripts.data;
            CHECK(paired[0] && paired[n - 1] && levels[0] == base && levels[n - 1] == base);
            for (size_t i = 0; i < PARTS; ++i)
            {
                const size_t at = starts[i];
                const size_t count = starts[i + 1] + 1 - at;
                CHECK(set_text(part, text + at, count) == LITRYN_OK &&
                      litryn_shape_pair(part) == LITRYN_OK &&
                      litryn_shape_analyze(part, policy) == LITRYN_OK);
                CHECK(!memcmp(part->levels.data, levels + at, count) &&
                      !memcmp(part->paired.data, paired + at, count * sizeof(*paired)) &&
                      !memcmp(part->scripts.data, scripts + at, count * sizeof(*scripts)));
            }
        }
    }
    printf("PASS: %zu parts of texts are analysed as in the whole\n", parts);
    return true;
}

/* The algorithm pairs nothing where more brackets are open than it has room for. */
static bool analysed_parts(void)
{
    litryn_shape_analysis whole;
    litryn_shape_analysis part;
    CHECK(litryn_shape_analysis_init(&whole, litryn_allocator_system()) == LITRYN_OK &&
          litryn_shape_analysis_init(&part, litryn_allocator_system()) == LITRYN_OK);
    CHECK(bracket_pairs(&whole) && text_parts(&whole, &part));
    for (size_t open = LITRYN_SHAPE_OPEN_MOST; open <= LITRYN_SHAPE_OPEN_MOST + 1; ++open)
    {
        const bool room = open == LITRYN_SHAPE_OPEN_MOST;
        litryn_u32 text[2 * LITRYN_SHAPE_OPEN_MOST + 8];
        size_t n = 0;
        while (n < 2 * open)
        {
            text[n++] = 0x5d0;
            text[n++] = '(';
        }
        text[n++] = 0x5d0;
        text[n++] = 'a';
        text[n++] = 0x5d0;
        text[n++] = ')';
        text[n++] = 0x5d0;
        CHECK(set_text(&whole, text, n) == LITRYN_OK && litryn_shape_pair(&whole) == LITRYN_OK &&
              litryn_shape_analyze(&whole, LITRYN_TYPESETTING_LTR) == LITRYN_OK);
        const unsigned char *levels = whole.levels.data;
        const bool *paired = whole.paired.data;
        for (size_t i = 0; i < n; ++i)
        {
            const bool pair = room && (i == 2 * open - 1 || i == n - 2);
            CHECK(paired[i] == pair && levels[i] == (text[i] != 'a' && !pair));
        }
        CHECK(whole.loose.far == !room);
    }
    litryn_shape_analysis_destroy(&whole);
    litryn_shape_analysis_destroy(&part);
    return true;
}

static bool compatibility(void)
{
    const char *texts[] = {"f\\format{i}",
                           "e\\format{́}",
                           "a\\format(font-size: 1em){b}",
                           "a\\format(font-family: \"Other\"){b}",
                           "a\\format(font-size: 10.001pt){b}",
                           "a\\format(language: de){b}",
                           "a\\strong{b}",
                           "a\\emph{b}",
                           "a\\format(font-family: \"Requested Serif\"){b}"};
    for (size_t i = 0; i < 9; ++i)
    {
        setup s;
        CHECK(prepare(&s, texts[i], 0));
        backend b = {.ligature = true};
        litryn_typesetting_report r;
        litryn_typesetting_view v;
        CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
        CHECK(v.run_count == (i < 3 || i == 8 ? 1u : 2u));
        if (i == 0)
        {
            CHECK(v.glyph_count == 1 && litryn_typesetting_glyph_at(&v, 0).glyph == 999 &&
                  litryn_typesetting_cluster_at(&v, 0).logical_length == 2);
            CHECK(litryn_typesetting_cluster_at(&v, 0).flags == LITRYN_TYPESETTING_UNSAFE_TO_BREAK);
            CHECK(s.text.mapping_count == 2 && litryn_text_mapping_get(&s.text, 0).context !=
                                                   litryn_text_mapping_get(&s.text, 1).context);
            CHECK(litryn_text_mapping_get(&s.text, 0).origin.start == 0 &&
                  litryn_text_mapping_get(&s.text, 1).origin.start == 9);
        }
        if (i == 1)
            CHECK(b.fonts == 1 && b.largest_egc == 2);
        if (i >= 3 && i < 8)
        {
            CHECK(b.calls[0].beginning && !b.calls[0].ending);
            CHECK(!b.calls[1].beginning && b.calls[1].ending);
            CHECK(b.calls[0].context_length == 2 && b.calls[1].context_length == 2);
        }
        litryn_typesetting_destroy(r.result);
        cleanup(&s);
    }
    setup hidden;
    /* Hidden source between a base and its mark: an empty Style group. A
     * comment cannot sit mid-line in text (FRONTEND), so it cannot hide here. */
    CHECK(prepare(&hidden, "e\\format{}́", 0));
    backend hb = {0};
    litryn_typesetting_report hr;
    litryn_typesetting_view hv;
    CHECK(execute(&hidden, &hb, LITRYN_TYPESETTING_AUTO, &hr, &hv));
    CHECK(hv.grapheme_count == 1 && hb.fonts == 1 && hb.largest_egc == 2);
    CHECK(hidden.text.mapping_count == 2 &&
          litryn_text_mapping_get(&hidden.text, 0).origin.start == 0 &&
          litryn_text_mapping_get(&hidden.text, 0).origin.length == 1 &&
          litryn_text_mapping_get(&hidden.text, 1).origin.start == 10 &&
          litryn_text_mapping_get(&hidden.text, 1).origin.length == 2);
    litryn_typesetting_destroy(hr.result);
    cleanup(&hidden);
    setup s;
    CHECK(prepare(&s, "abc", 0));
    backend b = {.split_faces = true};
    litryn_typesetting_report r;
    litryn_typesetting_view v;
    CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
    CHECK(v.run_count == 3);
    CHECK(litryn_typesetting_run_at(&v, 0).record->face.value == 1 &&
          litryn_typesetting_run_at(&v, 1).record->face.value == 2 &&
          litryn_typesetting_run_at(&v, 2).record->face.value == 1);
    litryn_typesetting_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool refusals(void)
{
    /* A grapheme across styles is set whole in its first scalar's key, the base's: a span whose
     * text opens with a combining mark, and (GB9c) a Balinese syllable joined across one; and
     * across scripts in its first scalar's: an Arabic number sign takes in the letter after it. */
    const char *across[] = {"\u0600a", "e\\strong{́}", "ᬅ᭄\\strong{ᬳᬃ}"};
    for (size_t i = 0; i < sizeof(across) / sizeof(across[0]); ++i)
    {
        setup s;
        CHECK(prepare(&s, across[i], 0));
        backend b = {0};
        litryn_typesetting_request q = shaping(s.input.result, &b);
        litryn_typesetting_report r;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_TYPESETTING_SHAPED && r.result);
        litryn_typesetting_view view;
        CHECK(litryn_typesetting_get(r.result, &view) == LITRYN_OK);
        CHECK(view.grapheme_count == 1 && view.run_count == 1 && b.shapes == 1 &&
              b.calls[0].key.weight != LITRYN_TYPOGRAPHY_BOLD);
        litryn_typesetting_destroy(r.result);
        cleanup(&s);
    }
    setup s;
    CHECK(prepare(&s, "ébc", 0));
    for (unsigned bad = 0; bad <= 11; ++bad)
    {
        backend b = {.bad = bad, .unavailable = bad == 0};
        litryn_typesetting_request q = shaping(s.input.result, &b);
        litryn_typesetting_report r;
        memset(&r, 0xa5, sizeof(r));
        litryn_typesetting_report sentinel = r;
        litryn_result status = litryn_typesetting_shape(litryn_allocator_system(), &q, &r);
        if (bad == 7)
        {
            /* Nothing of the report but the paragraph it was at. */
            CHECK(status == LITRYN_ERROR_OVERFLOW && !r.paragraph);
            r.paragraph = sentinel.paragraph;
            CHECK(memcmp(&r, &sentinel, sizeof(r)) == 0);
        }
        else
        {
            CHECK(status == LITRYN_OK);
            CHECK(r.outcome == (bad == 0    ? LITRYN_TYPESETTING_FONT_UNAVAILABLE
                                : bad == 8  ? LITRYN_TYPESETTING_SHAPER_REJECTED
                                : bad == 11 ? LITRYN_TYPESETTING_SHAPED
                                            : LITRYN_TYPESETTING_INVALID_SHAPER_OUTPUT));
            CHECK((r.result != NULL) == (bad == 11));
            if (bad == 11)
            {
                litryn_typesetting_view v;
                CHECK(litryn_typesetting_get(r.result, &v) == LITRYN_OK);
                CHECK(v.cluster_count == 1 && v.glyph_count == 0 &&
                      litryn_typesetting_cluster_at(&v, 0).logical_length == 4);
                litryn_typesetting_destroy(r.result);
            }
        }
    }
    cleanup(&s);
    return true;
}

static bool failures_lifetime(void)
{
    setup s;
    CHECK(prepare(&s, "fi\\format{é} אב\\newline()👩‍💻\n\nnext", 2));
    CHECK(litryn_source_compact(s.f.source, litryn_source_revision(s.f.source)) == LITRYN_OK);
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    backend b = {0};
    litryn_typesetting_request q = shaping(s.input.result, &b);
    test_allocator_state state = {0};
    litryn_typesetting_report r;
    CHECK(litryn_typesetting_shape(test_allocator_make(&state), &q, &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_TYPESETTING_SHAPED);
    size_t attempts = state.attempts;
    litryn_typesetting_destroy(r.result);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        b = (backend){0};
        memset(&r, 0xa5, sizeof(r));
        litryn_typesetting_report sentinel = r;
        CHECK(litryn_typesetting_shape(test_allocator_make(&state), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        r.paragraph = sentinel.paragraph; /* Where it was. */
        CHECK(memcmp(&r, &sentinel, sizeof(r)) == 0 && state.live_count == 0 &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        b = (backend){0};
        CHECK(litryn_typesetting_shape(test_allocator_make(&state), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_TYPESETTING_SHAPED);
        litryn_typesetting_destroy(r.result);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    for (unsigned i = 0; i < 2; ++i)
    {
        b = (backend){.font_error = i == 0, .shape_error = i == 1};
        memset(&r, 0xa5, sizeof(r));
        litryn_typesetting_report sentinel = r;
        state = (test_allocator_state){0};
        CHECK(litryn_typesetting_shape(test_allocator_make(&state), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        r.paragraph = sentinel.paragraph;
        CHECK(memcmp(&r, &sentinel, sizeof(r)) == 0 && state.live_count == 0);
    }
    cleanup(&s);
    return true;
}

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    litryn_typesetting_work expected = {0};
    size_t attempts = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        memcpy(text + used, "fi\\format{é}\\newline()אב", strlen("fi\\format{é}\\newline()אב"));
        used += strlen("fi\\format{é}\\newline()אב");
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "\n\nother", 7);
            used += 7;
        }
        text[used] = 0;
        setup s;
        CHECK(create(&s.f, text, 0));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = unrelated[n]};
        tq.path = &path;
        tq.path_length = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK);
        CHECK(tr.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        s.typography = tr.result;
        CHECK(itemize(&s.f, s.typography, &s.input, &s.text));
        backend b = {0};
        litryn_typesetting_request q = shaping(s.input.result, &b);
        test_allocator_state a = {0};
        litryn_typesetting_report r;
        CHECK(litryn_typesetting_shape(test_allocator_make(&a), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_TYPESETTING_SHAPED);
        if (n == 0)
        {
            expected = r.work;
            attempts = a.attempts;
        }
        CHECK(memcmp(&expected, &r.work, sizeof(expected)) == 0 && attempts == a.attempts);
        printf("typesetting unrelated=%zu bytes=%zu scalars=%zu EGC=%zu fallback=%zu shapes=%zu "
               "glyphs=%zu allocations=%zu\n",
               unrelated[n], r.work.logical_bytes, r.work.scalars, r.work.graphemes,
               r.work.fallback_calls, r.work.shaper_calls, r.work.glyphs, a.attempts);
        litryn_typesetting_destroy(r.result);
        CHECK(a.live_count == 0);
        cleanup(&s);
    }
    return true;
}

static bool groups_and_growth(void)
{
    for (unsigned direction = 1; direction < 3; ++direction)
    {
        setup s;
        CHECK(prepare(&s, direction == 1 ? "abcd" : "אב", 0));
        backend b = {.bad = 12};
        litryn_typesetting_report r;
        litryn_typesetting_view v;
        CHECK(execute(&s, &b, (litryn_typesetting_direction)direction, &r, &v));
        CHECK(v.cluster_count == 2 && v.glyph_count == 3);
        CHECK(litryn_typesetting_cluster_at(&v, 0).logical_start == 0 &&
              litryn_typesetting_cluster_at(&v, 0).logical_length == 2);
        CHECK(litryn_typesetting_cluster_at(&v, 0).glyph_count == 2 &&
              litryn_typesetting_cluster_at(&v, 1).glyph_count == 1);
        CHECK(litryn_typesetting_cluster_at(&v, 0).flags == LITRYN_TYPESETTING_UNSAFE_TO_BREAK);
        /* The first cluster's glyphs first, in the order the shaper gave them. */
        CHECK(litryn_typesetting_glyph_at(&v, 0).glyph == (direction == 1 ? 70u : 71u));
        CHECK(litryn_typesetting_glyph_at(&v, 1).glyph == (direction == 1 ? 71u : 70u));
        CHECK(litryn_typesetting_glyph_at(&v, 1).cluster == 0 &&
              litryn_typesetting_glyph_at(&v, 2).glyph == 72);
        litryn_typesetting_destroy(r.result);
        cleanup(&s);
    }
    const size_t widths[] = {1, 32, 1024};
    for (size_t i = 0; i < 3; ++i)
    {
        char text[2048];
        memset(text, 'a', widths[i]);
        text[widths[i]] = 0;
        setup s;
        CHECK(prepare(&s, text, 0));
        backend b = {0};
        litryn_typesetting_report r;
        litryn_typesetting_view v;
        CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
        CHECK(r.work.scalars == widths[i] && r.work.fallback_calls == widths[i]);
        CHECK(r.work.shaper_calls == 1 && r.work.glyphs == widths[i]);
        litryn_typesetting_destroy(r.result);
        cleanup(&s);
    }
    /* A pending earlier shaper refusal wins before a later bad EGC/no-face. */
    setup s;
    CHECK(prepare(&s, "ae\\strong{́}", 0));
    backend b = {.bad = 8};
    litryn_typesetting_request q = shaping(s.input.result, &b);
    litryn_typesetting_report r;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_TYPESETTING_SHAPER_REJECTED && r.logical_start == 0 &&
          r.result == NULL);
    cleanup(&s);
    return true;
}

static bool document_defaults(void)
{
    const char *source =
        "\\style(basic, font-family: \"Default Serif\", font-size: 12pt, "
        "language: \"EN-GB\", font-weight: 700, italic: true)\n\\document(style: basic)\n\n"
        "a\\format(font-size: 9pt, font-weight: 400){b}c";
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        setup s;
        CHECK(prepare(&s, source, mode));
        backend b = {0};
        litryn_typesetting_report r;
        litryn_typesetting_view v;
        CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
        CHECK(b.fonts == 3 && b.shapes == 3 && v.run_count == 3);
        for (size_t i = 0; i < 3; ++i)
        {
            const litryn_typesetting_shape_request q = b.calls[i];
            const litryn_typesetting_font_request fq = b.font_calls[i];
            CHECK(fq.key.size.absolute.numerator == 1 &&
                  fq.key.size.absolute.denominator == (i == 1 ? 8u : 6u));
            CHECK(fq.key.weight ==
                  (i == 1 ? LITRYN_TYPOGRAPHY_NORMAL_WEIGHT : LITRYN_TYPOGRAPHY_BOLD));
            CHECK(fq.key.style == LITRYN_TYPOGRAPHY_ITALIC);
            CHECK(fq.key.family.length == 13 && memcmp(fq.family, "Default Serif", 13) == 0);
            CHECK(fq.key.language.length == 5 && memcmp(fq.language, "en-gb", 5) == 0);
            CHECK(q.key.size.absolute.numerator == 1 &&
                  q.key.size.absolute.denominator == (i == 1 ? 8u : 6u));
            CHECK(q.key.weight ==
                  (i == 1 ? LITRYN_TYPOGRAPHY_NORMAL_WEIGHT : LITRYN_TYPOGRAPHY_BOLD));
            CHECK(q.key.style == LITRYN_TYPOGRAPHY_ITALIC);
            CHECK(q.key.family.length == 13 && memcmp(q.family, "Default Serif", 13) == 0);
            CHECK(q.key.language.length == 5 && memcmp(q.language, "en-gb", 5) == 0);
        }
        litryn_typesetting_destroy(r.result);
        cleanup(&s);
        CHECK(prepare(&s,
                      "\\style(basic, font-size: 12pt)\n\\document(style: "
                      "basic)\n\nf\\format(font-size: 12pt){i}",
                      mode));
        b = (backend){.ligature = true};
        CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
        CHECK(b.shapes == 1 && v.glyph_count == 1 &&
              litryn_typesetting_glyph_at(&v, 0).glyph == 999);
        CHECK(s.text.mapping_count == 2);
        litryn_typography_context a;
        litryn_typography_context z;
        CHECK(litryn_typography_get_context(
                  s.typography, litryn_text_mapping_get(&s.text, 0).context, &a) == LITRYN_OK);
        CHECK(litryn_typography_get_context(
                  s.typography, litryn_text_mapping_get(&s.text, 1).context, &z) == LITRYN_OK);
        CHECK(a.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank ==
                  LITRYN_TYPOGRAPHY_DOCUMENT_DEFAULT &&
              z.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank == LITRYN_TYPOGRAPHY_LOCAL_OVERRIDE);
        litryn_typesetting_destroy(r.result);
        cleanup(&s);
    }
    puts("PASS: typesetting document defaults (canonical, reusable, fragmented)");
    return true;
}

static bool realized_content(void)
{
    for (size_t mode = 0; mode < 4; ++mode)
    {
        fixture f;
        CHECK(create(&f, mode == 1 ? "i" : mode >= 2 ? "\xcc\x81" : "Litryn!", 0));
        litryn_authored_reference root;
        CHECK(litryn_authored_result_reference(f.authored, litryn_authored_result_root(f.authored),
                                               0, &root) == LITRYN_OK);
        litryn_content_binding binding = {
            .source = f.source,
            .authored = f.authored,
            .reference = {.input_ordinal = 0,
                          .source_id = source_id,
                          .revision = litryn_source_revision(f.source),
                          .source_length = litryn_source_length(f.source),
                          .content = root.target}};
        litryn_content_builder *b = NULL;
        litryn_content_outcome outcome;
        litryn_content_handle parts[2];
        litryn_content_handle h;
        litryn_content_value *value = NULL;
        const litryn_content_limits limits = {1000000, 100, 100, 10000, 100};
        CHECK(litryn_content_builder_create(litryn_allocator_system(), limits,
                                            (litryn_content_generator){.identity = 5},
                                            &b) == LITRYN_OK);
        const char *prefix = mode == 0 ? "Hello, " : mode == 1 ? "f" : "e";
        CHECK(litryn_content_text(b, (const unsigned char *)prefix, strlen(prefix), &outcome,
                                  &parts[0]) == LITRYN_OK &&
              outcome == LITRYN_CONTENT_BUILT);
        CHECK(litryn_content_authored(b, &binding, &outcome, &parts[1]) == LITRYN_OK &&
              outcome == LITRYN_CONTENT_BUILT);
        if (mode == 0 || mode == 3)
            CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STRONG, parts[1], NULL, 0, &outcome,
                                              &parts[1]) == LITRYN_OK &&
                  outcome == LITRYN_CONTENT_BUILT);
        CHECK(litryn_content_sequence(b, parts, 2, &outcome, &h) == LITRYN_OK &&
              outcome == LITRYN_CONTENT_BUILT);
        if (mode == 0)
        {
            const litryn_content_property props[] = {
                {.kind = LITRYN_PRESENTATION_FAMILY,
                 .as.text = {(const unsigned char *)"Native Serif", 12}},
                {.kind = LITRYN_PRESENTATION_SIZE,
                 .as.size = {.kind = LITRYN_QUANTITY_LENGTH,
                             .as.length = {.absolute = {.numerator = 1, .denominator = 4},
                                           .em = {.denominator = 1}}}},
                {.kind = LITRYN_PRESENTATION_LANGUAGE,
                 .as.text = {(const unsigned char *)"EN-GB", 5}},
                {.kind = LITRYN_PRESENTATION_STRONG, .as.choice = 400},
                {.kind = LITRYN_PRESENTATION_EMPHASIS, .as.choice = LITRYN_CONTENT_ITALIC}};
            CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STYLE, h, props, 5, &outcome, &h) ==
                      LITRYN_OK &&
                  outcome == LITRYN_CONTENT_BUILT);
        }
        CHECK(litryn_content_finish(b, h, &outcome, &value) == LITRYN_OK &&
              outcome == LITRYN_CONTENT_BUILT);
        litryn_content_builder_destroy(b);
        litryn_content_realize_request q = realization_request(value);
        q.bindings = &binding;
        q.binding_count = 1;
        litryn_content_realize_report realized;
        CHECK(litryn_content_realize(litryn_allocator_system(), &q, &realized) == LITRYN_OK &&
              realized.outcome == LITRYN_CONTENT_REALIZED);
        CHECK(realization_text(realized.result,
                               mode == 0   ? "Hello, Litryn!"
                               : mode == 1 ? "fi"
                                           : "e\xcc\x81",
                               NULL));
        backend backend_state = {.ligature = mode == 1};
        litryn_typesetting_request request =
            shaping(litryn_content_realization_items(realized.result), &backend_state);
        litryn_typesetting_report shaped;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &request, &shaped) == LITRYN_OK);
        {
            CHECK(shaped.outcome == LITRYN_TYPESETTING_SHAPED);
            litryn_typesetting_view view;
            CHECK(litryn_typesetting_get(shaped.result, &view) == LITRYN_OK);
            if (mode == 0)
            {
                CHECK(backend_state.shapes == 2 && view.run_count == 2);
                CHECK(backend_state.calls[0].key.weight == LITRYN_TYPOGRAPHY_NORMAL_WEIGHT &&
                      backend_state.calls[1].key.weight == LITRYN_TYPOGRAPHY_BOLD);
                for (size_t j = 0; j < 2; ++j)
                {
                    const litryn_typesetting_shape_request *call = &backend_state.calls[j];
                    CHECK(call->key.style == LITRYN_TYPOGRAPHY_ITALIC &&
                          call->key.size.absolute.numerator == 1 &&
                          call->key.size.absolute.denominator == 4);
                    CHECK(call->key.language.length == 5 &&
                          memcmp(call->language, "en-gb", 5) == 0);
                }
                CHECK(backend_state.font_calls[0].key.family.length == 12 &&
                      memcmp(backend_state.font_calls[0].family, "Native Serif", 12) == 0);
            }
            if (mode == 1)
                CHECK(backend_state.shapes == 1 && view.glyph_count == 1 &&
                      litryn_typesetting_glyph_at(&view, 0).glyph == 999);
            /* A mark in Strong after its base is set with it, in the base's key. */
            if (mode >= 2)
                CHECK(view.grapheme_count == 1 && backend_state.largest_egc == 2 &&
                      backend_state.shapes == 1 &&
                      backend_state.calls[0].key.weight != LITRYN_TYPOGRAPHY_BOLD);
            litryn_text_itemization_view items;
            CHECK(litryn_text_itemization_get(view.itemization, &items) == LITRYN_OK);
            CHECK(litryn_text_mapping_get(&items, 0).owner.domain == LITRYN_FLOW_GENERATED &&
                  litryn_text_mapping_get(&items, items.mapping_count - 1).owner.domain ==
                      LITRYN_FLOW_AUTHORED);
            litryn_typesetting_destroy(shaped.result);
        }
        litryn_content_realization_destroy(realized.result);
        litryn_content_destroy(value);
        destroy(&f);
    }
    puts("PASS: realized Content -> existing providers: Hello marks, mixed fi ligature, mixed "
         "combining grapheme and a mark in Strong set in its base's key");
    return true;
}

#ifdef LITRYN_TEST_LUAJIT
static bool document_shaping(void)
{
    char source[4096];
    CHECK(
        snprintf(
            source, sizeof(source),
            "\\style(basic,font-size:12pt,language:\"en-GB\")\n\\document(style:basic)\n\n%s\n\n%s",
            document_setup, document_prose) > 0);
    fixture f;
    CHECK(create(&f, source, 0));
    const litryn_document_request request = document_policy(f.source, f.authored, source_id);
    litryn_document_report report;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_DOCUMENT_EVALUATED);
    destroy(&f);
    const litryn_content_realization *realized = litryn_document_realization(report.result);
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &items) ==
              LITRYN_OK &&
          items.paragraph_count == 6);
    for (size_t repeat = 0; repeat < 2; ++repeat)
    {
        backend b = {0};
        litryn_typesetting_request q = shaping(litryn_content_realization_items(realized), &b);
        litryn_typesetting_report shaped;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &shaped) == LITRYN_OK &&
              shaped.outcome == LITRYN_TYPESETTING_SHAPED);
        CHECK(b.shapes >= 6);
        bool bold = false, ordinary = false;
        for (size_t i = 0; i < b.shapes; ++i)
        {
            CHECK(b.calls[i].key.size.absolute.numerator == 1 &&
                  b.calls[i].key.size.absolute.denominator == 6 &&
                  b.calls[i].key.language.length == 5 &&
                  memcmp(b.calls[i].language, "en-gb", 5) == 0);
            bold |= b.calls[i].key.weight == LITRYN_TYPOGRAPHY_BOLD;
            ordinary |= b.calls[i].key.weight == LITRYN_TYPOGRAPHY_NORMAL_WEIGHT;
        }
        CHECK(bold && ordinary);
        litryn_typesetting_destroy(shaped.result);
    }
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    const char *seams[] = {"\\command(letter){ return doc.text('i') }\n"
                           "\n"
                           "f\\letter",
                           "\\command(accent){ return doc.text('\\204\\129') }\n"
                           "\n"
                           "a\\accent"};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(create(&f, seams[i], 0));
        const litryn_document_request r = document_policy(f.source, f.authored, source_id);
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &r, &report) == LITRYN_OK &&
              report.outcome == LITRYN_DOCUMENT_EVALUATED);
        destroy(&f);
        backend b = {.ligature = i == 0};
        litryn_typesetting_request q = shaping(
            litryn_content_realization_items(litryn_document_realization(report.result)), &b);
        litryn_typesetting_report shaped;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &shaped) == LITRYN_OK &&
              shaped.outcome == LITRYN_TYPESETTING_SHAPED && b.shapes == 1);
        litryn_typesetting_view v;
        CHECK(litryn_typesetting_get(shaped.result, &v) == LITRYN_OK);
        CHECK(i == 0 ? (v.cluster_count == 1 && v.glyph_count == 1 &&
                        litryn_typesetting_glyph_at(&v, 0).glyph == 999)
                     : v.grapheme_count == 1);
        litryn_typesetting_destroy(shaped.result);
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
    }
    puts("PASS whole-source document -> detached six-paragraph shaping, 12pt/en-gb/bold extents, "
         "mixed-origin fi/combining clusters");
    return true;
}

static bool registered_shaping(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\command(important, inputs: (prefix: \"Important: \", size: 11pt, italic: "
                 "false), takes: blocks){ return "
                 "doc.format({font_size=size,italic=italic,body=doc."
                 "strong({body=doc.content({doc.text(prefix),body})})}) }\n"
                 "\n"
                 "\\important(prefix: \"Note: \", size: 10pt, italic: true){First paragraph.\n"
                 "\n"
                 "Second paragraph.}",
                 0));
    /* The declaration, then the call; there are no helpers, so the setup site is null. */
    litryn_authored_handle root;
    const litryn_authored_handle site = litryn_authored_handle_null();
    litryn_authored_handle call;
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    CHECK(litryn_authored_result_child(f.authored, root, 1, &call) == LITRYN_OK);
    litryn_command_manifest_report declared;
    CHECK(litryn_command_manifest_collect(litryn_allocator_system(), f.source, source_id,
                                          f.authored, NULL, &declared) == LITRYN_OK &&
          declared.result != NULL);
    const litryn_luajit_command_request request = {
        .setup = {.source = f.source,
                  .authored = f.authored,
                  .source_id = source_id,
                  .site = site,
                  .revision = litryn_source_revision(f.source),
                  .source_length = litryn_source_length(f.source),
                  .mode = LITRYN_LUAJIT_EVALUATE,
                  .limits = {.payload_bytes = 65536,
                             .vm_bytes = 4000000,
                             .instructions = 10000,
                             .result_bytes = 4096,
                             .diagnostic_bytes = 256,
                             .input_count = 64,
                             .native_operations = 10000,
                             .table_entries = 10000,
                             .content = {1000000, 100, 100, 10000, 100}}},
        .invocation = call,
        .identity = 991,
        .declared = declared.result,
        .binding = {.bytes = 100000, .visits = 10000, .depth = 100, .storage_bytes = 1000000}};
    litryn_luajit_result *result = NULL;
    litryn_luajit_view v;
    CHECK(litryn_luajit_invoke(litryn_allocator_system(), &request, &result) == LITRYN_OK);
    CHECK(litryn_luajit_get(result, &v) == LITRYN_OK && v.outcome == LITRYN_LUAJIT_EVALUATED);
    litryn_command_field field;
    litryn_command_input input;
    CHECK(litryn_command_binding_input(v.invocation.binding.result, 0, &field, &input) ==
          LITRYN_OK);
    CHECK(field.ordered && input.value.type == LITRYN_COMMAND_CONTENT);
    litryn_content_node made;
    CHECK(litryn_content_inspect(v.content, litryn_content_root(v.content), &made) == LITRYN_OK &&
          made.generator.command && made.generator.command->identity == 991);
    const litryn_content_binding binding = {
        .source = f.source, .authored = f.authored, .reference = input.value.as.content};
    litryn_content_realize_request rq = realization_request(v.content);
    rq.bindings = &binding;
    rq.binding_count = 1;
    litryn_content_realize_report realized;
    CHECK(litryn_content_realize(litryn_allocator_system(), &rq, &realized) == LITRYN_OK &&
          realized.outcome == LITRYN_CONTENT_REALIZED);
    litryn_luajit_destroy(result);
    litryn_command_manifest_destroy(declared.result);
    destroy(&f);
    CHECK(realization_text(realized.result, "Note: First paragraph.", "Second paragraph."));
    backend b = {0};
    litryn_typesetting_request q = shaping(litryn_content_realization_items(realized.result), &b);
    litryn_typesetting_report shaped;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &shaped) == LITRYN_OK &&
          shaped.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(b.shapes == 2);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(b.calls[i].key.weight == LITRYN_TYPOGRAPHY_BOLD &&
              b.calls[i].key.style == LITRYN_TYPOGRAPHY_ITALIC);
        CHECK(b.calls[i].key.size.absolute.numerator == 5 &&
              b.calls[i].key.size.absolute.denominator == 36);
        CHECK(b.calls[i].key.family.length == 15 &&
              memcmp(b.calls[i].family, "Requested Serif", 15) == 0);
        CHECK(b.calls[i].key.language.length == 5 && memcmp(b.calls[i].language, "en-us", 5) == 0);
    }
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized.result), &items) ==
          LITRYN_OK);
    CHECK(litryn_text_mapping_get(&items, 0).owner.domain == LITRYN_FLOW_GENERATED &&
          litryn_text_mapping_get(&items, items.mapping_count - 1).owner.domain ==
              LITRYN_FLOW_AUTHORED);
    litryn_typesetting_destroy(shaped.result);
    litryn_content_realization_destroy(realized.result);
    puts("PASS registered important -> real binder -> callback Content -> detached realization -> "
         "deterministic providers: two paragraphs, 10pt bold italic");
    return true;
}

static bool lua_realized_shaping(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\lua{return doc.content({doc.text(\"Hello, "
                 "\"),doc.strong({body=doc.text(\"Litryn!\")})})}",
                 0));
    litryn_authored_reference root;
    litryn_authored_handle site;
    CHECK(litryn_authored_result_reference(f.authored, litryn_authored_result_root(f.authored), 0,
                                           &root) == LITRYN_OK);
    CHECK(litryn_authored_result_child(f.authored, root.target, 0, &site) == LITRYN_OK);
    litryn_luajit_request q = {.source = f.source,
                               .authored = f.authored,
                               .site = site,
                               .source_id = source_id,
                               .revision = litryn_source_revision(f.source),
                               .source_length = litryn_source_length(f.source),
                               .mode = LITRYN_LUAJIT_EVALUATE,
                               .limits = {.payload_bytes = 4096,
                                          .vm_bytes = 4 * 1024 * 1024,
                                          .instructions = 10000,
                                          .result_bytes = 4096,
                                          .diagnostic_bytes = 256,
                                          .input_count = 8,
                                          .native_operations = 1000,
                                          .table_entries = 1000,
                                          .content = {1000000, 100, 100, 10000, 100}}};
    litryn_luajit_result *lua = NULL;
    litryn_luajit_view output;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &lua) == LITRYN_OK &&
          litryn_luajit_get(lua, &output) == LITRYN_OK &&
          output.outcome == LITRYN_LUAJIT_EVALUATED && output.kind == LITRYN_LUAJIT_CONTENT);
    litryn_content_realize_request rq = realization_request(output.content);
    litryn_content_realize_report realized;
    CHECK(litryn_content_realize(litryn_allocator_system(), &rq, &realized) == LITRYN_OK &&
          realized.outcome == LITRYN_CONTENT_REALIZED);
    litryn_luajit_destroy(lua);
    destroy(&f);
    CHECK(realization_text(realized.result, "Hello, Litryn!", NULL));
    backend b = {0};
    litryn_typesetting_request shaping_request =
        shaping(litryn_content_realization_items(realized.result), &b);
    litryn_typesetting_report result;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &shaping_request, &result) ==
              LITRYN_OK &&
          result.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(b.shapes == 2 && b.calls[0].key.weight == LITRYN_TYPOGRAPHY_NORMAL_WEIGHT &&
          b.calls[1].key.weight == LITRYN_TYPOGRAPHY_BOLD);
    litryn_typesetting_destroy(result.result);
    litryn_content_realization_destroy(realized.result);
    puts("PASS: actual isolated Lua Content -> realization -> deterministic native shaping, "
         "VM/source destroyed");
    return true;
}
#endif

/* Fixture splices, stated by the edit that created the new input.
 * The full independent shape below checks the retained gaps too.
 * `previous` ends here: the result lives on what it shares with it. */
static bool shape_edit(setup *s, backend *b, litryn_allocator a,
                       litryn_typesetting_result *previous, litryn_typesetting_report *out,
                       litryn_edit_source source)
{
    litryn_typesetting_request q = shaping(s->input.result, b);
    q.retain = true;
    q.previous = previous;
    q.source = source;
    litryn_typesetting_report made;
    CHECK(litryn_typesetting_shape(a, &q, &made) == LITRYN_OK &&
          made.outcome == LITRYN_TYPESETTING_SHAPED && made.result && made.result != previous);
    litryn_typesetting_destroy(previous);
    *out = made;
    return true;
}

static litryn_edit_source forward(const litryn_edit_range *changes, size_t count, litryn_u64 from)
{
    return (litryn_edit_source){from + 1, from, changes, count, fixture_change, NULL, NULL};
}

static litryn_edit_source backward(const litryn_edit_range *changes, size_t count,
                                   litryn_edit_range *inverse)
{
    size_t moved = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t start = changes[i].start + moved;
        inverse[i] = (litryn_edit_range){start, start + changes[i].length,
                                         changes[i].end - changes[i].start};
        moved += changes[i].length - inverse[i].length;
    }
    return forward(inverse, count, 2);
}

static bool shape_retained(setup *s, backend *b, litryn_allocator a,
                           litryn_typesetting_result *previous, litryn_typesetting_report *out)
{
    return shape_edit(s, b, a, previous, out, (litryn_edit_source){0});
}

static bool failed_patch(const char *base, const char *text, size_t kept_count,
                         const litryn_edit_range *changes, size_t count)
{
    /* Failure injection: neither an error nor a success changes `previous`. */
    setup before;
    setup after;
    CHECK(prepare(&before, base, 0) && prepare(&after, text, 0));
    backend b = {0};
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_typesetting_report kept;
    litryn_typesetting_report reference;
    CHECK(shape_edit(&before, &b, a, NULL, &kept, (litryn_edit_source){.stamp = 1}));
    CHECK(shape_retained(&before, &b, litryn_allocator_system(), NULL, &reference));
    const size_t start = state.attempts;
    litryn_typesetting_report patched;
    CHECK(shape_edit(&after, &b, a, kept.result, &patched, forward(changes, count, 1)));
    CHECK(state.attempts > start && patched.work.kept_paragraphs == kept_count);
    /* Back to the base text for the next round. */
    litryn_edit_range inverse[3];
    CHECK(count <= 3 &&
          shape_edit(&before, &b, a, patched.result, &kept, backward(changes, count, inverse)));
    CHECK(litryn_typesetting_equal(kept.result, reference.result));
    const size_t live = state.live_count;
    /* Each allocation in turn, until none is left to fail. */
    size_t fail = 1;
    for (;; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        litryn_typesetting_request q = shaping(after.input.result, &b);
        q.retain = true;
        q.previous = kept.result;
        q.source = forward(changes, count, 3);
        litryn_typesetting_report r;
        const litryn_result status = litryn_typesetting_shape(a, &q, &r);
        state.fail_on_attempt = 0;
        if (status == LITRYN_OK)
        {
            CHECK(r.outcome == LITRYN_TYPESETTING_SHAPED && r.work.kept_paragraphs == kept_count);
            CHECK(litryn_typesetting_equal(kept.result, reference.result));
            litryn_typesetting_destroy(kept.result);
            patched = r;
            break;
        }
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(litryn_typesetting_equal(kept.result, reference.result) && state.live_count == live &&
              !state.metadata_error);
    }
    CHECK(fail > 1);
    litryn_typesetting_report cold;
    CHECK(execute(&after, &b, LITRYN_TYPESETTING_AUTO, &cold, &(litryn_typesetting_view){0}));
    CHECK(litryn_typesetting_equal(patched.result, cold.result));
    litryn_typesetting_destroy(patched.result);
    CHECK(state.live_count == 0 && !state.metadata_error);
    litryn_typesetting_destroy(cold.result);
    litryn_typesetting_destroy(reference.result);
    cleanup(&before);
    cleanup(&after);
    return true;
}

/* Two independent storage cuts around a kept paragraph. Graphemes
 * cross clusters and the first edit moves all later logical offsets. */
static bool cut_allocations(void)
{
    char word[768];
    for (size_t i = 0; i < 120; ++i)
    {
        memcpy(word + 6 * i, "abc\xCC\x81.", 6);
    }
    word[720] = '\0';
    char first[2048], second[2048];
    snprintf(first, sizeof(first), "Begin\n\n%sa tail\n\nCenter\n\n%sb tail\n\nEnd", word, word);
    snprintf(second, sizeof(second), "Begin\n\n%sextra tail\n\nCenter\n\n%sc tail\n\nEnd", word,
             word);
    static const litryn_edit_range changes[] = {{1, 2, 1}, {3, 4, 1}};
    return failed_patch(first, second, 3, changes, 2);
}

/* The faces listed are the runs', each once. */
static bool faces_match(const litryn_typesetting_view *view)
{
    size_t distinct = 0;
    for (size_t i = 0; i < view->run_count; ++i)
    {
        size_t first = 0;
        const uint64_t face = litryn_typesetting_run_at(view, i).record->face.value;
        while (litryn_typesetting_run_at(view, first).record->face.value != face)
            ++first;
        distinct += first == i;
    }
    size_t listed = 0;
    litryn_typesetting_face face;
    for (size_t at = 0; litryn_typesetting_next_face(view, &at, &face); ++listed)
    {
        bool found = false;
        for (size_t i = 0; i < view->run_count; ++i)
            found |= litryn_typesetting_run_at(view, i).record->face.value == face.value;
        CHECK(found);
    }
    CHECK(listed == distinct);
    return true;
}

/* What a view says of its paragraphs' looks and its runs' faces is what they have. */
static bool looks_match(const litryn_typesetting_result *r)
{
    litryn_typesetting_view v;
    CHECK(litryn_typesetting_get(r, &v) == LITRYN_OK);
    CHECK(faces_match(&v));
    bool caps = false;
    bool lines = false;
    for (size_t i = 0; i < v.paragraph_count; ++i)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&v, i);
        bool cap = false;
        for (size_t k = p.first_run; k < p.first_run + p.run_count; ++k)
        {
            cap |= litryn_typesetting_run_at(&v, k).record->drop_cap != 0;
        }
        CHECK(p.has_cap == cap);
        caps |= cap;
        lines |= p.first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE;
    }
    CHECK(v.has_caps == caps && v.has_first_lines == lines);
    size_t told = v.run_count;
    for (size_t i = v.run_count; i-- > 0;)
    {
        const litryn_u64 roles = litryn_typesetting_run_at(&v, i).record->face.value;
        told = roles & LITRYN_TYPESETTING_FACE_TOLD ? i : told;
        CHECK(litryn_typesetting_next_told(&v, i) == told);
    }
    CHECK(litryn_typesetting_next_told(&v, v.run_count) == v.run_count);
    return true;
}

/* A retained result patched for new text equals the new text's cold shaping, record for record,
 * whichever paragraphs changed: every paragraph whose signature is the one it had is kept, those
 * apart as well, its report stating the runs between them made again; an allocation failure
 * leaves it as it was. */
static bool retained_patch(void)
{
    static const char base[] = "one alpha\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour אב delta\n\n"
                               "five epsilon\n\nsix zeta";

    static const char insertions[] =
        "one alpha\n\nnew\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour אב delta\n\nextra\n\n"
        "five epsilon\n\nsix zeta";

    static const struct
    {
        const char *text;
        size_t kept, runs;
        litryn_edit_range changes[3];
    } edits[] = {
        {base, 6, 0, {{0, 0, 0}}},
        {"one alpha\n\ntwo b\\format{e}ta\n\nthree gaXmma\n\nfour אב delta\n\nfive epsilon\n\nsix "
         "zeta",
         5,
         1,
         {{2, 3, 1}}},
        {"oneX alpha\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour אב delta\n\nfive epsilon\n\nsix "
         "zeta",
         5,
         1,
         {{0, 1, 1}}},
        {"one alpha\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour אב delta\n\nfive epsilon\n\nsix "
         "zetaX",
         5,
         1,
         {{5, 6, 1}}},
        {"one alpha\n\ntwo b\\format{e}ta\n\nnew\n\nthree gamma\n\nfour אב delta\n\nfive "
         "epsilon\n\n"
         "six zeta",
         6,
         1,
         {{2, 2, 1}}},
        {"one alpha\n\ntwo b\\format{e}ta\n\nfour אב delta\n\nfive epsilon\n\nsix zeta",
         5,
         1,
         {{2, 3, 0}}},
        {"one alpha\n\ntwo beta\n\nthree gamma\n\nfour אב delta\n\nfive epsilon\n\nsix zeta",
         5,
         1,
         {{1, 2, 1}}},
        {"one alpha\n\ntwo b\\format{e}ta three gamma\n\nfour אב delta\n\nfive epsilon\n\nsix zeta",
         4,
         1,
         {{1, 3, 1}}},
        {"x", 0, 0, {{0, 6, 1}}},
        {"one alpha\n\nfive epsilon\n\nsix zeta", 3, 1, {{1, 4, 0}}},
        /* Paragraphs changed apart: those between them are kept too. */
        {"oneX alpha\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour אב deltaX\n\nfive epsilon\n\nsix "
         "zeta",
         4,
         2,
         {{0, 1, 1}, {3, 4, 1}}},
        {"oneX alpha\n\ntwo b\\format{e}ta\n\nthree gammaX\n\nfour אב delta\n\nfive epsilon\n\nsix "
         "zetaX",
         3,
         3,
         {{0, 1, 1}, {2, 3, 1}, {5, 6, 1}}},
        {"one alpha\n\nnew\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour אב delta\n\nfive "
         "epsilonX\n\nsix zeta",
         5,
         2,
         {{1, 1, 1}, {4, 5, 1}}},
        {"one alphaX\n\ntwo b\\format{e}ta\n\nfour אב delta\n\nfive epsilon\n\nsix zetaX",
         3,
         3,
         {{0, 1, 1}, {2, 3, 0}, {5, 6, 1}}},
        /* Insert before the second paragraph and remove the fifth. The count is unchanged,
         * but three retained paragraphs between the edits move by one in both directions. */
        {"one alpha\n\nnew\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour אב delta\n\nsix zeta",
         5,
         2,
         {{1, 1, 1}, {4, 5, 0}}},
        {insertions, 6, 2, {{1, 1, 1}, {4, 4, 1}}},
        /* A larger gap on each side of the same retained run. */
        {"one alpha\n\nnew\n\nmore\n\nthree gamma\n\nfour אב delta\n\nsix zeta",
         4,
         2,
         {{1, 2, 2}, {4, 5, 0}}},
    };

    /* Layout tells of all of these but the first two. */
    static const litryn_u64 roles[] = {
        0,
        LITRYN_TYPESETTING_FACE_STANDS_IN,
        LITRYN_TYPESETTING_FACE_REGION_DEFAULT,
        LITRYN_TYPESETTING_FACE_NEAREST,
        LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY | LITRYN_TYPESETTING_FACE_STANDS_IN,
        LITRYN_TYPESETTING_FACE_LACKS,
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        for (size_t role = 0; role < sizeof(roles) / sizeof(roles[0]); ++role)
        {
            setup before;
            setup after;
            CHECK(prepare(&before, base, 0) && prepare(&after, edits[e].text, 0));
            backend b = {.roles = roles[role]};
            litryn_typesetting_report kept;
            litryn_typesetting_report patched;
            litryn_typesetting_report cold;
            CHECK(shape_edit(&before, &b, litryn_allocator_system(), NULL, &kept,
                             (litryn_edit_source){.stamp = 1}));
            CHECK(kept.work.kept_paragraphs == 0 && looks_match(kept.result));
            CHECK(shape_edit(&after, &b, litryn_allocator_system(), kept.result, &patched,
                             forward(edits[e].changes, edits[e].runs, 1)));
            CHECK(
                execute(&after, &b, LITRYN_TYPESETTING_AUTO, &cold, &(litryn_typesetting_view){0}));
            CHECK(looks_match(patched.result));
            CHECK(patched.work.kept_paragraphs == edits[e].kept);
            CHECK(!edits[e].kept || (patched.change_count == edits[e].runs && patched.was == 6));
            CHECK(patched.work.paragraphs + patched.work.kept_paragraphs ==
                  after.text.paragraph_count);
            CHECK(litryn_typesetting_equal(patched.result, cold.result));
            /* And back again: the patched result is itself retained. */
            litryn_typesetting_report back;
            litryn_typesetting_report original;
            litryn_edit_range inverse[3];
            CHECK(shape_edit(&before, &b, litryn_allocator_system(), patched.result, &back,
                             backward(edits[e].changes, edits[e].runs, inverse)));
            CHECK(execute(&before, &b, LITRYN_TYPESETTING_AUTO, &original,
                          &(litryn_typesetting_view){0}));
            CHECK(looks_match(back.result));
            CHECK(litryn_typesetting_equal(back.result, original.result));
            litryn_typesetting_destroy(back.result);
            litryn_typesetting_destroy(original.result);
            litryn_typesetting_destroy(cold.result);
            cleanup(&before);
            cleanup(&after);
        }
    }
    CHECK(cut_allocations());
    static const litryn_edit_range only = {0, 1, 1};
    CHECK(failed_patch("fi\\strong{1}xy", "fi\\strong{2}xy", 0, &only, 1));
    CHECK(failed_patch(base, edits[1].text, 5, edits[1].changes, 1));
    CHECK(failed_patch(base, insertions, 6, edits[15].changes, 2));
    puts("PASS: a retained shaping result patched for changed, inserted and removed paragraphs "
         "equals cold shaping; a failed patch leaves it unchanged");
    return true;
}

/* The same text in the same styles, but another script holds a part of it: a script in a script
 * beside one after another, and one script of two styles beside two of one each. Its shaping is
 * another, so the paragraph is not kept. */
static bool regrouped_scripts(void)
{
    static const char *const pairs[][2] = {{"x^{a_{b}}c", "x^{a}_{b}c"},
                                           {"x^{a\\strong{b}}c", "x^{a}^{\\strong{b}}c"},
                                           {"x^{a_{b^{c}}}d", "x^{a_{b}^{c}}d"},
                                           {"x^{a_{b_{c}}}d", "x^{a^{b_{c}}}d"}};
    for (size_t i = 0; i < 2 * sizeof(pairs) / sizeof(*pairs); ++i)
    {
        setup before;
        setup after;
        CHECK(prepare(&before, pairs[i / 2][i % 2], 0) &&
              prepare(&after, pairs[i / 2][1 - i % 2], 0));
        backend b = {.superiors = true};
        litryn_typesetting_report original;
        litryn_typesetting_report cold;
        litryn_typesetting_report patched;
        CHECK(shape_retained(&before, &b, litryn_allocator_system(), NULL, &original));
        CHECK(execute(&after, &b, LITRYN_TYPESETTING_AUTO, &cold, &(litryn_typesetting_view){0}));
        CHECK(!litryn_typesetting_equal(original.result, cold.result));
        CHECK(shape_retained(&after, &b, litryn_allocator_system(), original.result, &patched));
        CHECK(patched.work.kept_paragraphs == 0 &&
              litryn_typesetting_equal(patched.result, cold.result));
        litryn_typesetting_destroy(patched.result);
        litryn_typesetting_destroy(cold.result);
        cleanup(&before);
        cleanup(&after);
    }
    puts("PASS: text of the same styles in other scripts is shaped again");
    return true;
}

/* Each margin note its text joins is shaped with it, but for those a ligature reaches across or
 * the shaper drops: such a note alone is taken out, the rest joining as before. A run is written
 * below as its text (a note as `*`), after `+` where it is joined with the run before it and after
 * `!` where it is taken out. */
static bool joined_notes(void)
{
    static const struct
    {
        const char *text, *runs;
        bool across, dropped;
        size_t shapes;
    } cases[] = {
        {"ab\\strong{}cd\\strong{}ef", "ab +* +cd +* +ef", false, false, 1},
        {"ab\\strong{}cf\\strong{}ig\\strong{}hj", "ab +* +cf !* ig +* +hj", true, false, 4},
        {"af\\strong{}ig\\strong{}hf\\strong{}ij", "af !* ig +* +hf !* ij", true, false, 6},
        {"ab\\strong{}cd\\strong{}ef", "ab !* cd !* ef", false, true, 6},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        setup s;
        CHECK(create(&s.f, cases[i].text, 0) && resolve(&s.f, &s.typography) &&
              itemize_noted(s.f.source, s.typography, &s.input) &&
              litryn_text_itemization_get(s.input.result, &s.text) == LITRYN_OK);
        backend b = {.across = cases[i].across, .dropped = cases[i].dropped};
        litryn_typesetting_report r;
        litryn_typesetting_view v;
        CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &r, &v));
        char runs[64];
        size_t n = 0;
        for (size_t k = 0; k < v.run_count; ++k)
        {
            const litryn_typesetting_run_view run = litryn_typesetting_run_at(&v, k);
            CHECK(run.record->joined == (k && litryn_typesetting_joins_next(&v, k - 1)) &&
                  !(run.record->apart && !run.record->object));
            const char *mark = run.record->joined ? "+" : run.record->apart ? "!" : "";
            n += (size_t)snprintf(runs + n, sizeof(runs) - n, "%s%s", k ? " " : "", mark);
            for (size_t j = 0; j < run.logical_length && !run.record->object; ++j)
            {
                runs[n++] = (char)*text_at(&s.text, run.logical_start + j);
            }
            n += (size_t)snprintf(runs + n, sizeof(runs) - n, "%s", run.record->object ? "*" : "");
            /* A run's glyphs are its text's alone. */
            CHECK(run.cluster_count == (run.record->object ? 1 : run.logical_length) &&
                  run.glyph_count == run.cluster_count);
        }
        if (strcmp(runs, cases[i].runs) || b.shapes != cases[i].shapes)
            fprintf(stderr, "case %zu: %s after %zu shapings\n", i, runs, b.shapes);
        CHECK(!strcmp(runs, cases[i].runs) && b.shapes == cases[i].shapes);
        litryn_typesetting_destroy(r.result);
        cleanup(&s);
    }
    puts("PASS: a margin note its text cannot be set around leaves the others joined");
    return true;
}

/* Paragraphs changed one at a time, each shaping retained from the last: a change shapes only the
 * changed paragraph, into a chunk of its own, every other paragraph keeps reading the chunk it was
 * shaped in and nothing is copied, a read near the last one finds what a search finds, and the
 * result equals cold shaping after every change. */
static bool retained_rows(void)
{
    enum
    {
        PARAGRAPHS = 160
    };

    char text[PARAGRAPHS * 16];
    /* Some paragraphs, some way from one another, have a face layout tells of. */
    backend b = {.roles = LITRYN_TYPESETTING_FACE_LACKS};
    litryn_typesetting_result *result = NULL;
    uintptr_t was[PARAGRAPHS] = {0};
    uintptr_t run_addresses[PARAGRAPHS] = {0};
    for (size_t edit = 0; edit <= PARAGRAPHS / 2; ++edit)
    {
        size_t at = 0;
        for (size_t p = 0; p < PARAGRAPHS; ++p)
        {
            at += (size_t)snprintf(text + at, sizeof text - at, "%s%s %zu%s", p ? "\n\n" : "",
                                   p % 23 == 3 ? "box" : "word", p,
                                   p % 2 == 0 && p < 2 * edit ? " more" : "");
        }
        setup s;
        CHECK(prepare(&s, text, 0));
        litryn_typesetting_report patched;
        CHECK(shape_retained(&s, &b, litryn_allocator_system(), result, &patched));
        CHECK(!edit || patched.work.kept_paragraphs == PARAGRAPHS - 1);
        result = patched.result;
        litryn_typesetting_view v;
        CHECK(litryn_typesetting_get(result, &v) == LITRYN_OK);
        CHECK(v.paragraph_count == PARAGRAPHS && looks_match(result));
        for (size_t p = 0; p < PARAGRAPHS; ++p)
        {
            const litryn_typesetting_paragraph paragraph = litryn_typesetting_paragraph_at(&v, p);
            CHECK(paragraph.input_paragraph == p && paragraph.run_count);
            /* Only the changed paragraph's records are new. */
            const uintptr_t now = (uintptr_t)litryn_typesetting_seek(
                                      &v, NULL, LITRYN_TYPESETTING_SCALARS, paragraph.first_scalar)
                                      ->packed;
            const bool changed = edit && p == 2 * (edit - 1);
            /* Keeping one paragraph must not pin its neighbour's shaping. */
            CHECK(!p || now != was[p - 1]);
            CHECK(!edit || (changed ? now != was[p] : now == was[p]));
            was[p] = now;
            const litryn_typesetting_run_view run =
                litryn_typesetting_run_at(&v, paragraph.first_run);
            CHECK(run.index == paragraph.first_run && run.paragraph == p &&
                  run.logical_start == paragraph.logical_start);
            const uintptr_t address = (uintptr_t)run.record;
            CHECK(!edit || (changed ? address != run_addresses[p] : address == run_addresses[p]));
            run_addresses[p] = address;
        }
        size_t expected = 0;
        for (size_t byte = 0; byte <= at + 1; ++byte)
        {
            while (expected < v.cluster_count &&
                   litryn_typesetting_cluster_at(&v, expected).logical_start < byte)
            {
                ++expected;
            }
            CHECK(litryn_typesetting_cluster_lower(&v, byte) == expected);
            /* Of one run's clusters: that one, or the run's end nearer to it. */
            for (size_t near = 0; near < 3; ++near)
            {
                const size_t i = near ? (near == 1 ? 0 : v.run_count - 1) : byte % v.run_count;
                const litryn_typesetting_run_view run = litryn_typesetting_run_at(&v, i);
                const size_t end = run.first_cluster + run.cluster_count;
                CHECK(litryn_typesetting_run_cluster_lower(&v, &run, byte) ==
                      (expected < run.first_cluster ? run.first_cluster
                       : expected < end             ? expected
                                                    : end));
            }
        }
        CHECK(litryn_typesetting_cluster_lower(&v, SIZE_MAX) == v.cluster_count);
        /* Reads on, back and across the text. */
        litryn_typesetting_view apart = v;
        apart.near = NULL;
        CHECK(grapheme_boundaries(&apart, s.text.utf8_length));
        for (unsigned k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
        {
            const size_t count = shaping_count(&v, k);
            for (size_t i = 0; i < 3 * count; ++i)
            {
                const size_t j = i < count       ? i
                                 : i < 2 * count ? 2 * count - 1 - i
                                                 : (i - 2 * count) * 61 % count;
                litryn_typesetting_stand own = {0};
                /* Scratch storage may still describe a different view whose
                 * record numbers overlap this one. */
                own.piece.end[k] = count;
                CHECK(!memcmp(litryn_typesetting_seek(&v, NULL, k, j),
                              litryn_typesetting_seek(&apart, &own, k, j),
                              sizeof(litryn_typesetting_piece)));
            }
        }
        litryn_typesetting_report cold;
        CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &cold, &(litryn_typesetting_view){0}));
        CHECK(litryn_typesetting_equal(result, cold.result));
        litryn_typesetting_destroy(cold.result);
        cleanup(&s);
    }
    litryn_typesetting_destroy(result);
    printf("PASS: %d paragraphs changed one at a time each shaped into a chunk of its own, the "
           "others' chunks kept, equal to cold shaping\n",
           PARAGRAPHS);
    return true;
}

/* `count` paragraphs of LONG letters, those of an odd number of `odd`. */
enum
{
    LONG = 1000
};

static char *long_paragraphs(size_t count, char odd)
{
    char *text = malloc(count * (LONG + 2) + 1);
    for (size_t i = 0; text && i < count; ++i)
    {
        char *at = text + i * (LONG + 2);
        memset(at, i % 2 ? odd : 'a', LONG);
        for (size_t k = 9; k < LONG; k += 10)
        {
            at[k] = ' ';
        }
        memcpy(at + LONG, "\n\n", 3);
    }
    return text;
}

/* Whatever allocation fails as a text of two stretches is shaped, nothing of either is left. */
static bool stretches_refused(void)
{
    char *text = long_paragraphs(20, 'b');
    CHECK(text);
    setup s;
    CHECK(prepare(&s, text, 0));
    size_t attempts = 0;
    for (size_t fail = 0; fail <= attempts; ++fail)
    {
        backend b = {0};
        const litryn_typesetting_request q = shaping(s.input.result, &b);
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_typesetting_report r;
        CHECK(litryn_typesetting_shape(test_allocator_make(&state), &q, &r) ==
              (fail ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
        if (!fail)
        {
            CHECK(r.outcome == LITRYN_TYPESETTING_SHAPED);
            attempts = state.attempts;
            litryn_typesetting_destroy(r.result);
        }
        CHECK(!state.live_count && !state.metadata_error);
    }
    cleanup(&s);
    free(text);
    return true;
}

/* A text of any length is shaped a stretch at a time: no allocation is larger for one four times
 * as long. Paragraphs shaped and kept by turns, over several stretches, equal the cold text's. */
static bool shaped_in_stretches(void)
{
    size_t largest[2] = {0};
    for (size_t k = 0; k < 2; ++k)
    {
        char *text = long_paragraphs(k ? 320 : 80, 'b');
        CHECK(text);
        setup s;
        CHECK(prepare(&s, text, 0));
        backend b = {0};
        const litryn_typesetting_request q = shaping(s.input.result, &b);
        test_allocator_state state = {0};
        litryn_typesetting_report r;
        CHECK(litryn_typesetting_shape(test_allocator_make(&state), &q, &r) == LITRYN_OK &&
              r.outcome == LITRYN_TYPESETTING_SHAPED);
        largest[k] = state.largest;
        litryn_typesetting_destroy(r.result);
        CHECK(state.live_count == 0 && !state.metadata_error);
        cleanup(&s);
        free(text);
    }
    CHECK(largest[1] == largest[0]);
    CHECK(stretches_refused());
    litryn_typesetting_report kept = {0};
    for (size_t k = 0; k < 3; ++k)
    {
        char *text = long_paragraphs(80, k == 1 ? 'c' : 'b');
        CHECK(text);
        setup s;
        CHECK(prepare(&s, text, 0));
        backend b = {0};
        CHECK(shape_edit(&s, &b, litryn_allocator_system(), kept.result, &kept,
                         (litryn_edit_source){0}));
        CHECK(kept.work.kept_paragraphs == (k ? 40u : 0u));
        litryn_typesetting_report cold;
        CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &cold, &(litryn_typesetting_view){0}));
        CHECK(litryn_typesetting_equal(kept.result, cold.result));
        litryn_typesetting_destroy(cold.result);
        cleanup(&s);
        free(text);
    }
    litryn_typesetting_destroy(kept.result);
    puts("PASS: a long text is shaped a stretch at a time, whatever of it is kept");
    return true;
}

/* Several texts shaped from one retained result, and one from one of those: each equals its cold
 * shaping, and goes on so whichever of the others goes first, a shaping that failed included. */
static bool retained_branches(void)
{
    enum
    {
        PARAGRAPHS = 300,
        TEXTS = 4
    };

    /* Per text the one it is shaped from and the paragraph that grows. */
    static const size_t from[TEXTS] = {0, 0, 0, 1};
    static const size_t grown[TEXTS] = {PARAGRAPHS, 140, PARAGRAPHS - 1, 5};
    static const unsigned orders[][TEXTS] = {
        {0, 1, 2, 3}, {3, 2, 1, 0}, {1, 0, 3, 2}, {2, 3, 0, 1}};
    static char text[PARAGRAPHS * 20];
    backend b = {0};
    setup s[TEXTS];
    litryn_typesetting_report cold[TEXTS];
    for (size_t t = 0; t < TEXTS; ++t)
    {
        size_t at = 0;
        for (size_t p = 0; p < PARAGRAPHS; ++p)
        {
            const bool more = p == grown[t] || (t && p == grown[from[t]]);
            at += (size_t)snprintf(text + at, sizeof text - at, "%sword %zu%s", p ? "\n\n" : "", p,
                                   more ? " more" : "");
        }
        CHECK(prepare(&s[t], text, 0));
        CHECK(execute(&s[t], &b, LITRYN_TYPESETTING_AUTO, &cold[t], &(litryn_typesetting_view){0}));
    }
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    for (size_t o = 0; o < sizeof(orders) / sizeof(*orders); ++o)
    {
        litryn_typesetting_report made[TEXTS];
        for (size_t t = 0; t < TEXTS; ++t)
        {
            const litryn_edit_range change = {grown[t], grown[t] + 1, 1};
            const size_t live = state.live_count;
            for (size_t fail = 1;; ++fail)
            {
                litryn_typesetting_request q = shaping(s[t].input.result, &b);
                q.retain = true;
                q.previous = t ? made[from[t]].result : NULL;
                q.source = t ? forward(&change, 1, from[t] + 1) : (litryn_edit_source){.stamp = 1};
                q.source.stamp = t + 1;
                state.fail_on_attempt = o || !t ? 0 : state.attempts + fail;
                const litryn_result status = litryn_typesetting_shape(a, &q, &made[t]);
                state.fail_on_attempt = 0;
                if (status == LITRYN_OK)
                {
                    break;
                }
                CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && state.live_count == live);
            }
            CHECK(made[t].outcome == LITRYN_TYPESETTING_SHAPED &&
                  made[t].work.kept_paragraphs == (t ? PARAGRAPHS - 1 : 0));
            CHECK(!t || made[t].previous_generation ==
                            litryn_typesetting_generation(made[from[t]].result));
            for (size_t k = 0; k <= t; ++k)
                CHECK(litryn_typesetting_equal(made[k].result, cold[k].result));
        }
        for (size_t i = 0; i < TEXTS; ++i)
        {
            litryn_typesetting_destroy(made[orders[o][i]].result);
            for (size_t k = i + 1; k < TEXTS; ++k)
                CHECK(
                    litryn_typesetting_equal(made[orders[o][k]].result, cold[orders[o][k]].result));
        }
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    for (size_t t = 0; t < TEXTS; ++t)
    {
        litryn_typesetting_destroy(cold[t].result);
        cleanup(&s[t]);
    }
    puts("PASS: texts shaped from one retained result each equal cold shaping, whichever of them "
         "goes first");
    return true;
}

/* A Text's locator: what makes a realized paragraph's chunk keepable. */
static bool locate(void *user, litryn_authored_handle text, litryn_u64 *token)
{
    litryn_authored_locator locator;
    if (litryn_authored_locator_from_handle(user, text, &locator) != LITRYN_OK)
        return false;
    *token = locator.token;
    return true;
}

typedef struct realized
{
    litryn_content_binding binding;
    litryn_content_value *value;
    litryn_content_realization *result;
    litryn_text_itemization_view text;
} realized;

/* The fixture's document realized as Content, its Texts located, taking the chunks `previous`
 * holds where it may. */
static bool realize(fixture *f, const litryn_text_sequence *previous, realized *out)
{
    litryn_authored_reference root;
    CHECK(litryn_authored_result_reference(f->authored, litryn_authored_result_root(f->authored), 0,
                                           &root) == LITRYN_OK);
    *out = (realized){.binding = {.source = f->source,
                                  .authored = f->authored,
                                  .reference = {.input_ordinal = 0,
                                                .source_id = source_id,
                                                .revision = litryn_source_revision(f->source),
                                                .source_length = litryn_source_length(f->source),
                                                .content = root.target}}};
    litryn_content_builder *b = NULL;
    litryn_content_outcome outcome;
    litryn_content_handle h;
    CHECK(litryn_content_builder_create(
              litryn_allocator_system(), (litryn_content_limits){1000000, 100, 100, 10000, 100},
              (litryn_content_generator){.identity = 5}, &b) == LITRYN_OK);
    CHECK(litryn_content_authored(b, &out->binding, &outcome, &h) == LITRYN_OK &&
          outcome == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_finish(b, h, &outcome, &out->value) == LITRYN_OK &&
          outcome == LITRYN_CONTENT_BUILT);
    litryn_content_builder_destroy(b);
    litryn_content_realize_request q = realization_request(out->value);
    q.bindings = &out->binding;
    q.binding_count = 1;
    q.text = (litryn_text_reuse){.previous = previous,
                                 .locate = locate,
                                 .locate_user = f->authored,
                                 .chunks = litryn_allocator_system()};
    litryn_content_realize_report r;
    CHECK(litryn_content_realize(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_CONTENT_REALIZED);
    out->result = r.result;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(r.result), &out->text) ==
          LITRYN_OK);
    return true;
}

static void unrealize(realized *r)
{
    litryn_content_realization_destroy(r->result);
    litryn_content_destroy(r->value);
}

static bool shape_realized(const realized *r, backend *b, litryn_allocator a,
                           litryn_typesetting_result *previous, litryn_typesetting_report *out)
{
    litryn_typesetting_request q = shaping(litryn_content_realization_items(r->result), b);
    q.retain = true;
    q.previous = previous;
    litryn_typesetting_report made;
    CHECK(litryn_typesetting_shape(a, &q, &made) == LITRYN_OK &&
          made.outcome == LITRYN_TYPESETTING_SHAPED && made.result);
    litryn_typesetting_destroy(previous);
    *out = made;
    return true;
}

static const litryn_text_chunk *chunk_at(const litryn_text_itemization_view *v, size_t i)
{
    return litryn_text_place_at(&(litryn_text_cursor){0}, v->chunks, i)->chunk;
}

/* Each chunk of `r` held `kept` times besides its itemization's hold when keepable. */
static bool held(const realized *r, size_t extra, size_t kept)
{
    for (size_t i = 0; i < r->text.paragraph_count; ++i)
    {
        const litryn_text_chunk *c = chunk_at(&r->text, i);
        CHECK(c->keepable && c->references == extra + kept);
    }
    return true;
}

/* A retained result's signatures hold each keepable paragraph's text chunk instead of its bytes:
 * shaping again over the same chunks, as a later itemization takes them, keeps every paragraph by
 * their identity, and over other chunks of equal text, keepable or not, by their records signed
 * again; the result holds each chunk once while its signature does, and a failed shaping holds
 * what it held. */
static bool kept_chunks(void)
{
    fixture f;
    CHECK(create(&f, "one alpha\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour delta", 1));
    realized first;
    CHECK(realize(&f, NULL, &first));
    const size_t paragraphs = first.text.paragraph_count;
    CHECK(paragraphs == 4 && held(&first, 1, 0));
    /* A later itemization holding the first one's chunks, and one with chunks of its own. */
    realized taken;
    realized other;
    CHECK(realize(&f, first.text.chunks, &taken) && realize(&f, NULL, &other));
    for (size_t i = 0; i < paragraphs; ++i)
        CHECK(chunk_at(&taken.text, i) == chunk_at(&first.text, i) &&
              chunk_at(&other.text, i) != chunk_at(&first.text, i));
    CHECK(held(&first, 2, 0) && held(&other, 1, 0));

    backend b = {0};
    litryn_typesetting_report shaped;
    CHECK(shape_realized(&first, &b, litryn_allocator_system(), NULL, &shaped));
    CHECK(held(&first, 2, 1));
    /* The same chunks: every paragraph kept, each chunk held once as before. */
    litryn_typesetting_report same;
    CHECK(shape_realized(&taken, &b, litryn_allocator_system(), shaped.result, &same));
    CHECK(same.work.kept_paragraphs == paragraphs && same.work.paragraphs == 0 &&
          held(&first, 2, 1));
    shaped = same;
    /* Other chunks of the same text: every paragraph kept by its records, the new chunks held and
     * the old let go; every allocation failure leaves them held as they were. */
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_typesetting_report patched;
    CHECK(shape_realized(&taken, &b, a, NULL, &patched));
    CHECK(held(&first, 2, 2));
    for (size_t fail = 1;; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        litryn_typesetting_report r;
        litryn_typesetting_request q = shaping(litryn_content_realization_items(other.result), &b);
        q.retain = true;
        q.previous = patched.result;
        const litryn_result status = litryn_typesetting_shape(a, &q, &r);
        state.fail_on_attempt = 0;
        if (status == LITRYN_OK)
        {
            CHECK(r.outcome == LITRYN_TYPESETTING_SHAPED && r.work.kept_paragraphs == paragraphs &&
                  r.work.paragraphs == 0);
            /* Each holds what its own text is in until it goes. */
            CHECK(held(&first, 2, 2) && held(&other, 1, 1));
            litryn_typesetting_destroy(patched.result);
            patched = r;
            break;
        }
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && held(&first, 2, 2) && held(&other, 1, 0));
    }
    CHECK(held(&first, 2, 1) && held(&other, 1, 1));
    litryn_typesetting_report cold;
    litryn_typesetting_request q = shaping(litryn_content_realization_items(other.result), &b);
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &cold) == LITRYN_OK &&
          cold.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(litryn_typesetting_equal(patched.result, cold.result) &&
          litryn_typesetting_equal(shaped.result, cold.result));
    /* An itemization of the text alone, whose chunks are not keepable: kept by the bytes signed
     * for them, equal to those signed again from the kept chunks. */
    setup plain;
    CHECK(prepare(&plain, "one alpha\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour delta", 1));
    CHECK(!chunk_at(&plain.text, 0)->keepable);
    litryn_typesetting_report bytes;
    CHECK(shape_retained(&plain, &b, a, patched.result, &bytes));
    CHECK(bytes.work.kept_paragraphs == paragraphs && held(&other, 1, 0));
    patched = bytes;
    litryn_typesetting_report alone;
    CHECK(execute(&plain, &b, LITRYN_TYPESETTING_AUTO, &alone, &(litryn_typesetting_view){0}));
    CHECK(litryn_typesetting_equal(patched.result, alone.result));
    litryn_typesetting_destroy(alone.result);
    litryn_typesetting_destroy(patched.result);
    CHECK(state.live_count == 0 && !state.metadata_error && held(&other, 1, 0));
    cleanup(&plain);
    litryn_typesetting_destroy(shaped.result);
    litryn_typesetting_destroy(cold.result);
    CHECK(held(&first, 2, 0));
    unrealize(&taken);
    unrealize(&other);
    unrealize(&first);
    destroy(&f);
    puts("PASS: a retained shaping's signatures hold its keepable chunks: the same chunks keep "
         "every paragraph by identity, others of equal text by their records");
    return true;
}

/* Each paragraph's chunk of `view` held `count` times. */
static bool chunks_held(const litryn_text_itemization_view *view, size_t count)
{
    for (size_t i = 0; i < view->paragraph_count; ++i)
        CHECK(chunk_at(view, i)->references == count);
    return true;
}

/* Against the typography store its retained result was signed against, a shaping signs no
 * paragraph whose chunk, place and contexts are the same, and signs again, and keeps by its
 * records, one of the same text in another chunk, whose mark is then its own. Every allocation
 * failure on either path leaves the retained result as it was. */
static bool same_store(void)
{
    static const char text[] = "one alpha\n\ntwo b\\format{e}ta\n\nthree gamma\n\nfour delta\n\n"
                               "five epsilon";
    setup s;
    CHECK(prepare(&s, text, 0));
    /* A second itemization of the same typography: the same store, chunks of its own. */
    litryn_text_itemize_report other;
    litryn_text_itemization_view other_text;
    CHECK(itemize(&s.f, s.typography, &other, &other_text));
    const size_t paragraphs = s.text.paragraph_count;
    CHECK(paragraphs == 5 && chunk_at(&other_text, 0) != chunk_at(&s.text, 0));
    CHECK(chunks_held(&s.text, 1) && chunks_held(&other_text, 1));
    backend b = {0};
    litryn_typesetting_report cold;
    CHECK(execute(&s, &b, LITRYN_TYPESETTING_AUTO, &cold, &(litryn_typesetting_view){0}));
    litryn_typesetting_report first;
    CHECK(shape_retained(&s, &b, litryn_allocator_system(), NULL, &first));
    /* A mark holds a chunk of its result's allocator, keepable or not. */
    CHECK(first.work.signed_paragraphs == paragraphs && chunks_held(&s.text, 2));
    litryn_typesetting_result *result = first.result;
    for (unsigned round = 0; round < 6; ++round)
    {
        /* The same chunks again: nothing signed. */
        litryn_typesetting_report again;
        litryn_typesetting_request q = shaping(round % 2 ? other.result : s.input.result, &b);
        q.retain = true;
        q.previous = result;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &again) == LITRYN_OK &&
              again.outcome == LITRYN_TYPESETTING_SHAPED);
        litryn_typesetting_destroy(result);
        result = again.result;
        CHECK(again.work.kept_paragraphs == paragraphs && again.work.signed_paragraphs == 0 &&
              again.work.paragraphs == 0);
        CHECK(litryn_typesetting_equal(result, cold.result));
        /* The other itemization's chunks: every paragraph signed and kept by its records, its
         * marks now holding those chunks and letting the last go. */
        litryn_typesetting_report swapped;
        q = shaping(round % 2 ? s.input.result : other.result, &b);
        q.retain = true;
        q.previous = result;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &swapped) == LITRYN_OK &&
              swapped.outcome == LITRYN_TYPESETTING_SHAPED);
        litryn_typesetting_destroy(result);
        result = swapped.result;
        CHECK(swapped.work.kept_paragraphs == paragraphs &&
              swapped.work.signed_paragraphs == paragraphs && swapped.work.paragraphs == 0);
        CHECK(litryn_typesetting_equal(result, cold.result));
        CHECK(chunks_held(round % 2 ? &s.text : &other_text, 2) &&
              chunks_held(round % 2 ? &other_text : &s.text, 1));
    }
    /* Stamp the last set of chunks. Both a direct successor and two passes
     * from the same capture can skip the middle. */
    const litryn_edit_range changes[] = {{0, 1, 1}, {4, 5, 1}};
    const litryn_edit_range invalid[] = {{0, 1, 1}, {4, 6, 2}};
    for (unsigned round = 0; round < 5; ++round)
    {
        litryn_typesetting_request q = shaping(s.input.result, &b);
        q.retain = true;
        q.previous = result;
        q.source =
            (litryn_edit_source){round + 1, round == 2 ? 1 : round, round == 4 ? invalid : changes,
                                 2,         fixture_change,         NULL,
                                 NULL};
        litryn_typesetting_report next;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &next) == LITRYN_OK &&
              next.outcome == LITRYN_TYPESETTING_SHAPED);
        litryn_typesetting_destroy(result);
        result = next.result;
        CHECK(next.work.counted.compared == (round >= 1 && round <= 3 ? 2 : paragraphs));
        /* The two told of have the very records they had. */
        CHECK(next.told == (round >= 1 && round <= 3) && next.text_count == (next.told ? 2 : 0) &&
              !next.record_count && !next.change_count);
        CHECK(litryn_typesetting_equal(result, cold.result));
    }
    /* Told that nothing changed, one compares none. */
    litryn_typesetting_request unchanged = shaping(s.input.result, &b);
    unchanged.retain = true;
    unchanged.previous = result;
    unchanged.source = (litryn_edit_source){.stamp = 6, .from = 5};
    litryn_typesetting_report still;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &unchanged, &still) == LITRYN_OK &&
          still.outcome == LITRYN_TYPESETTING_SHAPED);
    litryn_typesetting_destroy(result);
    result = still.result;
    CHECK(still.told && !still.text_count && !still.change_count && !still.work.counted.compared &&
          still.work.kept_paragraphs == paragraphs);
    CHECK(litryn_typesetting_equal(result, cold.result));
    litryn_typesetting_destroy(result);
    CHECK(chunks_held(&s.text, 1) && chunks_held(&other_text, 1));

    /* A result holds no chunk another allocator made unless it is keepable: one shaping with its
     * own allocator signs every paragraph's records again. */
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_typesetting_report apart;
    CHECK(shape_retained(&s, &b, a, NULL, &apart));
    for (unsigned round = 0; round < 2; ++round)
    {
        CHECK(shape_retained(&s, &b, a, apart.result, &apart));
        CHECK(apart.work.kept_paragraphs == paragraphs &&
              apart.work.signed_paragraphs == paragraphs && chunks_held(&s.text, 1));
    }
    litryn_typesetting_destroy(apart.result);
    CHECK(state.live_count == 0);
    /* Allocation failures on every path, with itemizations of the result's allocator: the same
     * chunks twice, kept by identity, then others and the first again, each kept by its
     * records. */
    litryn_text_itemize_report mine[2];
    litryn_text_itemization_view mine_text[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_text_itemize(a, s.f.source, source_id, s.typography, &mine[i]) == LITRYN_OK &&
              mine[i].outcome == LITRYN_TEXT_ITEMIZED &&
              litryn_text_itemization_get(mine[i].result, &mine_text[i]) == LITRYN_OK);
    }
    litryn_typesetting_report kept;
    litryn_typesetting_request opening = shaping(mine[0].result, &b);
    opening.retain = true;
    CHECK(litryn_typesetting_shape(a, &opening, &kept) == LITRYN_OK &&
          kept.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(chunks_held(&mine_text[0], 2));
    static const unsigned order[] = {0, 0, 1, 0};
    for (unsigned path = 0; path < 4; ++path)
    {
        const size_t live = state.live_count;
        const unsigned to = order[path];
        const unsigned from = path ? order[path - 1] : 0;
        for (size_t fail = 1;; ++fail)
        {
            state.fail_on_attempt = state.attempts + fail;
            litryn_typesetting_request q = shaping(mine[to].result, &b);
            q.retain = true;
            q.previous = kept.result;
            q.source.stamp = path + 1;
            if (path == 1)
            {
                q.source = (litryn_edit_source){2, 1, changes, 2, fixture_change, NULL, NULL};
            }
            litryn_typesetting_report r;
            const litryn_result status = litryn_typesetting_shape(a, &q, &r);
            state.fail_on_attempt = 0;
            if (status == LITRYN_OK)
            {
                CHECK(r.outcome == LITRYN_TYPESETTING_SHAPED &&
                      r.work.kept_paragraphs == paragraphs &&
                      r.work.signed_paragraphs == (path < 2 ? 0 : paragraphs));
                litryn_typesetting_destroy(kept.result);
                kept = r;
                break;
            }
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(litryn_typesetting_equal(kept.result, cold.result) && state.live_count == live &&
                  !state.metadata_error);
            CHECK(chunks_held(&mine_text[from], 2));
        }
        CHECK(litryn_typesetting_equal(kept.result, cold.result));
        CHECK(chunks_held(&mine_text[to], 2) && chunks_held(&mine_text[1 - to], 1));
    }
    litryn_typesetting_destroy(kept.result);
    litryn_text_itemization_destroy(mine[0].result);
    litryn_text_itemization_destroy(mine[1].result);
    CHECK(state.live_count == 0 && !state.metadata_error);
    litryn_typesetting_destroy(cold.result);
    litryn_text_itemization_destroy(other.result);
    cleanup(&s);
    puts("PASS: against one typography store a shaping signs only paragraphs whose chunk or "
         "contexts changed; a failed one leaves its result as it was");
    return true;
}

/* Independent flat order for edits crossing several blocks. The mark, its signature's bytes, its
 * pieces with their bytes, styles and objects, and its optional form byte must always agree. */
static bool mark_batch(litryn_vector *batch, litryn_allocator allocator, size_t count, size_t base)
{
    CHECK(litryn_vector_init(batch, allocator, sizeof(litryn_shape_mark *),
                             _Alignof(litryn_shape_mark *)) == LITRYN_OK);
    CHECK(litryn_vector_reserve_exact(batch, count) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        const size_t id = base + i;
        unsigned char bytes[2] = {(unsigned char)id, (unsigned char)(id >> 8)};
        const litryn_vector signature = {.data = bytes, .length = sizeof(bytes)};
        litryn_shape_style style[2] = {{.values = id}, {.values = id + 1, .first = 1}};
        const litryn_vector styles = {.data = style, .length = id % 3};
        litryn_shape_span span = {(litryn_u32)id, (litryn_u32)id + 1};
        const litryn_vector objects = {.data = &span, .length = id % 2};
        litryn_shape_link links[3] = {{0}};
        const litryn_vector pieces = {.data = links, .length = id % 4};
        for (size_t k = 0; k < pieces.length; ++k)
        {
            const litryn_shape_piece facts = {.logical_length = id + k, .item_count = k};
            links[k].joins = (unsigned)k;
            CHECK(litryn_shape_piece_make(allocator, &facts, &signature, &styles, &objects,
                                          &links[k].piece) == LITRYN_OK);
        }
        const litryn_shape_mark facts = {.epoch = id, .form = id % 2 ? 1 : SIZE_MAX};
        litryn_shape_mark *m = NULL;
        CHECK(litryn_shape_mark_make(allocator, &facts, &signature, &pieces, &m) == LITRYN_OK);
        for (size_t k = 0; k < pieces.length; ++k)
            litryn_shape_piece_drop(links[k].piece); /* The mark holds them now. */
        CHECK(litryn_vector_append(batch, &m, 1) == LITRYN_OK);
    }
    return true;
}

static void batch_drop(litryn_vector *batch)
{
    litryn_shape_mark **marks = batch->data;
    for (size_t i = 0; i < batch->length; ++i)
        litryn_shape_mark_drop(marks[i]);
    litryn_vector_destroy(batch);
}

static bool check_order(const litryn_blocks *m, const size_t *want, size_t n)
{
    CHECK(m->count == n && litryn_blocks_check(m) == LITRYN_OK);
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_shape_mark *at = litryn_shape_mark_at(m, i);
        CHECK(at->epoch == want[i] && at->length == 2 && at->references);
        CHECK(at->form == (want[i] % 2 ? 1 : SIZE_MAX));
        CHECK(at->bytes[0] == (unsigned char)want[i] &&
              at->bytes[1] == (unsigned char)(want[i] >> 8));
        size_t logical = 0;
        size_t items = 0;
        CHECK(at->piece_count == want[i] % 4);
        for (size_t j = 0; j < at->piece_count; ++j)
        {
            const litryn_shape_piece *p = at->pieces[j].piece;
            CHECK(at->pieces[j].joins == j && p->length == 2 && !memcmp(p->bytes, at->bytes, 2) &&
                  p->style_count == want[i] % 3 && p->object_count == want[i] % 2);
            for (size_t k = 0; k < p->style_count; ++k)
                CHECK(p->styles[k].values == want[i] + k && p->styles[k].first == k);
            CHECK(!p->object_count || (p->objects[0].start == (litryn_u32)want[i] &&
                                       p->objects[0].end == (litryn_u32)want[i] + 1));
            logical += p->logical_length;
            items += p->item_count;
        }
        CHECK(at->logical_length == logical && at->item_count == items);
    }
    return true;
}

static bool signature_order(void)
{
    enum
    {
        N = 301
    };

    size_t flat[N + 4];
    size_t before[N + 4];
    for (size_t i = 0; i < N; ++i)
        flat[i] = i;
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    const litryn_vector none = {0};
    litryn_vector first = {0};
    CHECK(mark_batch(&first, allocator, N, 0));
    litryn_blocks m = {0};
    CHECK(litryn_shape_marks_init(&m, allocator) == LITRYN_OK);
    CHECK(litryn_shape_marks_follow(&m, NULL, &none, &first, &none) == LITRYN_OK);
    batch_drop(&first);
    CHECK(check_order(&m, flat, N));
    for (size_t step = 0; step < 110; ++step)
    {
        const size_t n = N + step % 2;
        const size_t base = 1000 + step * 8;
        litryn_edit_range ranges[2] = {{2, 3 + step % 2, 2 - step % 2}, {255, 256, 1}};
        const litryn_vector changes = {.data = ranges, .length = 2};
        litryn_vector made = {0};
        const size_t count = ranges[0].length + 1;
        CHECK(mark_batch(&made, allocator, count + 1, base));
        const litryn_shape_probe probe = {.at = 127,
                                          .mark = ((litryn_shape_mark *const *)made.data)[count]};
        const litryn_vector replaced = {.data = (void *)&probe, .length = 1};
        made.length = count;
        const litryn_shape_mark *kept = litryn_shape_mark_at(&m, n - 1);
        litryn_blocks next = {0};
        const size_t live = state.live_count;
        for (size_t fail = 1;; ++fail)
        {
            CHECK(litryn_shape_marks_init(&next, allocator) == LITRYN_OK);
            if (step < 4)
                state.fail_on_attempt = state.attempts + fail;
            const litryn_result status =
                litryn_shape_marks_follow(&next, &m, &changes, &made, &replaced);
            state.fail_on_attempt = 0;
            if (status == LITRYN_OK)
                break;
            litryn_blocks_destroy(&next);
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && check_order(&m, flat, n) &&
                  state.live_count == live);
        }
        made.length = count + 1;
        batch_drop(&made);
        memcpy(before, flat, sizeof(flat));
        flat[255] = base + count - 1;
        memmove(flat + 2 + ranges[0].length, flat + ranges[0].end,
                (n - ranges[0].end) * sizeof(*flat));
        for (size_t i = 0; i < ranges[0].length; ++i)
            flat[2 + i] = base + i;
        flat[127] = base + count;
        const size_t after = N + 1 - step % 2;
        /* The one it was made from stands as it was, and its last mark is in both. */
        CHECK(check_order(&next, flat, after) && check_order(&m, before, n));
        CHECK(litryn_shape_mark_at(&next, after - 1) == kept);
        litryn_blocks_destroy(&m);
        m = next;
        CHECK(check_order(&m, flat, after));
    }
    litryn_blocks_destroy(&m);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS: a shaping's signatures share the ranges it kept with those it was made from, which "
         "stand as they were");
    return true;
}

int main(void)
{
#ifdef LITRYN_TEST_LUAJIT
    if (!document_shaping() || !lua_realized_shaping() || !registered_shaping())
        return 1;
#endif
    if (!realized_content() || !basics() || !unicode_generation() || !bidi_scripts() ||
        !plain_text() || !analysed_parts() || !compatibility() || !refusals() ||
        !failures_lifetime() || !locality() || !groups_and_growth() || !document_defaults() ||
        !retained_patch() || !regrouped_scripts() || !joined_notes() || !retained_rows() ||
        !shaped_in_stretches() || !retained_branches() || !signature_order() || !kept_chunks() ||
        !same_store())
        return 1;
    puts("PASS: generic Unicode/fallback/shaping service");
    return 0;
}
