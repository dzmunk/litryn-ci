#include "authored_reuse.h"
#include "edit_fixture.h"
#include "line_dictionary.h"
#include "linebreak.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "paragraph_records.h"
#include "resource_digest.h"
#include "test.h"
#include "text_bytes.h"
#include "text_itemize.h"
#include "typesetting_rows.h"
#include "utf8.h"
#include "word_text.h"

#include <libunibreak/src/linebreak.h>
#include <stdint.h>
#include <string.h>

/* The release's word lists (cmake/HyphenationPacks.cmake), and their reference segmentations
 * (tools/compile_line_dictionary.py, which reads the lists, never a pack). */
#include "line_dictionary_cases.h"
#include "test_hyphenation_packs.inc"

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} fixture;

static const litryn_source_id source_id = {103};

/* The slot of a paragraph that line breaking fills. */
static const litryn_paragraph_slot slot = LITRYN_PARAGRAPH_BREAKS;

static void destroy(fixture *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

static bool create(fixture *f, const char *text, unsigned mode)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), text, strlen(text), &f->source) ==
          LITRYN_OK);
    if (mode == 2)
    {
        for (size_t i = 0; i < strlen(text); ++i)
        {
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = "?", .insert_length = 1};
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = text + i;
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
        }
    }
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                   litryn_source_revision(f->source)) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f->source, f->syntax, source_id,
                                     &f->authored) == LITRYN_OK);
    if (mode == 1)
    {
        litryn_authored_result *reusable = NULL;
        CHECK(litryn_authored_reuse_initialize(f->authored, &reusable, NULL) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_reuse_result_equal(f->authored, reusable, &equal) == LITRYN_OK &&
              equal);
        litryn_authored_result_destroy(f->authored);
        f->authored = reusable;
    }
    return true;
}

static litryn_typography_request request_for(fixture *f)
{
    return (litryn_typography_request){
        .source = f->source,
        .source_id = source_id,
        .authored = f->authored,
        .baseline = {.font_family = "Requested Serif",
                     .font_family_length = 15,
                     .font_size = {.absolute = {.numerator = 5, .denominator = 36},
                                   .em = {.denominator = 1}},
                     .language = "en-US",
                     .language_length = 5,
                     .origin_id = 42}};
}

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

/* Backend knobs change shaping safety without changing Unicode legality. */
typedef struct backend
{
    size_t fonts, shapes;
    bool combined, empty, unsafe;
    bool apart; /* It says that no letter reads another, so an edited paragraph keeps rows. */
} backend;

static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    backend *b = user;
    (void)q;
    ++b->fonts;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}};
    return LITRYN_OK;
}

static litryn_result shape(void *user, const litryn_typesetting_shape_request *q,
                           litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    backend *b = user;
    ++b->shapes;
    litryn_typesetting_shaper_glyph glyphs[4096];
    size_t count = 0;
    size_t start = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < q->logical_length; ++i)
        if (litryn_utf8_decode_byte(&decoder, litryn_typesetting_shape_text(q)[i]))
        {
            if (count == 4096)
                return LITRYN_ERROR_LIMIT;
            glyphs[count++] = (litryn_typesetting_shaper_glyph){
                .glyph = litryn_utf8_decoded_scalar(&decoder),
                .cluster_start = start,
                .x_advance = 500,
                .flags = b->unsafe ? LITRYN_TYPESETTING_UNSAFE_TO_BREAK : 0};
            start = i + 1;
        }
    if (b->combined)
        count = 1;
    if (b->empty)
        count = 0;
    if (q->direction == LITRYN_TYPESETTING_RTL)
        for (size_t i = 0; i < count / 2; ++i)
        {
            litryn_typesetting_shaper_glyph tmp = glyphs[i];
            glyphs[i] = glyphs[count - i - 1];
            glyphs[count - i - 1] = tmp;
        }
    *accepted = true;
    return emit(sink, glyphs, count, 1000, b->apart ? LITRYN_TYPESETTING_CONCAT_SAFETY_VALID : 0);
}

/* A shaping of its own of an itemized text. */
static bool shape_cold(const litryn_text_itemization *text, litryn_allocator allocator, backend *b,
                       litryn_typesetting_report *out)
{
    const litryn_typesetting_request q = {
        .itemization = text, .resolve_font = font, .font_user = b, .shape = shape, .shape_user = b};
    CHECK(litryn_typesetting_shape(allocator, &q, out) == LITRYN_OK);
    if (out->outcome != LITRYN_TYPESETTING_SHAPED)
        fprintf(stderr, "typesetting refusal %d at %zu\n", out->outcome, out->logical_start);
    CHECK(out->outcome == LITRYN_TYPESETTING_SHAPED);
    return true;
}

/* Fills a shaping's line breaks and takes its view then, for a fill may give it other rows. */
static litryn_result fill(const litryn_typesetting_report *shaped,
                          const litryn_linebreak_dictionaries *dictionaries, bool *verified,
                          litryn_typesetting_view *view, litryn_linebreak_work *work)
{
    const litryn_result status = litryn_linebreak_fill(shaped, dictionaries, NULL, verified, work);
    CHECK(litryn_typesetting_get(shaped->result, view) == LITRYN_OK);
    return status;
}

/* Fills a shaping with each allocation failing in turn, `a` being its allocator's state, until
 * none does. Every failure leaves it as it was, and `other`, a shaping sharing rows with it, where
 * given, the report and what is allocated. */
static bool fill_failing(test_allocator_state *a, const litryn_typesetting_report *shaped,
                         const litryn_linebreak_dictionaries *dictionaries,
                         const litryn_typesetting_view *other, litryn_typesetting_view *view,
                         litryn_linebreak_work *work)
{
    CHECK(litryn_typesetting_get(shaped->result, view) == LITRYN_OK);
    const uint64_t was = test_results_holding(view, slot);
    const uint64_t others = other ? test_results_holding(other, slot) : 0;
    const size_t live = a->live_count;
    const size_t bytes = a->live_bytes;
    litryn_linebreak_work sentinel;
    memset(&sentinel, 0x5a, sizeof sentinel);
    for (size_t fail = 1;; ++fail)
    {
        memcpy(work, &sentinel, sizeof sentinel);
        a->fail_on_attempt = a->attempts + fail;
        const litryn_result status = fill(shaped, dictionaries, NULL, view, work);
        if (status == LITRYN_OK)
        {
            CHECK(fail > 1 && !a->metadata_error);
            a->fail_on_attempt = 0;
            return true;
        }
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && !memcmp(work, &sentinel, sizeof sentinel));
        CHECK(a->live_count == live && a->live_bytes == bytes && !a->metadata_error);
        CHECK(test_results_holding(view, slot) == was &&
              (!other || test_results_holding(other, slot) == others));
    }
}

typedef struct setup
{
    fixture f;
    litryn_typography_result *typography;
    litryn_text_itemize_report input;
    litryn_text_itemization_view text;
    litryn_typesetting_report shaped;
    litryn_typesetting_view view;
} setup;

static bool finish(setup *s, litryn_allocator allocator, backend *b)
{
    CHECK(itemize(&s->f, s->typography, &s->input, &s->text));
    CHECK(shape_cold(s->input.result, allocator, b, &s->shaped));
    CHECK(litryn_typesetting_get(s->shaped.result, &s->view) == LITRYN_OK);
    return true;
}

static bool prepare(setup *s, const char *text, unsigned mode, backend *b)
{
    CHECK(create(&s->f, text, mode));
    CHECK(resolve(&s->f, &s->typography));
    return finish(s, litryn_allocator_system(), b);
}

static void cleanup(setup *s)
{
    litryn_typesetting_destroy(s->shaped.result);
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
}

static size_t scalars_of(const char *text, utf32_t *out)
{
    size_t n = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; text[i]; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, (unsigned char)text[i]))
        {
            out[n++] = litryn_utf8_decoded_scalar(&decoder);
        }
    }
    return n;
}

/* The opportunities of a paragraph from each of its bytes on, forwards and backwards, and the one
 * there, as reading every one of them finds them. */
static bool found_as_scanned(const litryn_typesetting_view *v, size_t i)
{
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(v, i);
    const size_t past = p.logical_start + p.logical_length;
    const size_t own = test_records_in(v, slot, i);
    for (size_t byte = p.logical_start; byte <= past; ++byte)
    {
        size_t first = 0;
        while (first < own && test_break_in(v, i, first).logical_boundary < byte)
            ++first;
        CHECK(test_break_lower(v, i, byte) == first);
        const bool here = first < own && test_break_in(v, i, first).logical_boundary == byte;
        litryn_linebreak_opportunity o;
        CHECK(litryn_linebreak_at(v, i, byte, &o) == here && (!here || o.logical_boundary == byte));
        litryn_row_records r = litryn_linebreak_from(v, i, byte);
        while (first && litryn_linebreak_previous(&r, &o))
            CHECK(o.logical_boundary == test_break_in(v, i, --first).logical_boundary);
        CHECK(!first && !litryn_linebreak_previous(&r, &o));
    }
    return true;
}

static bool semantics(void)
{
    const struct
    {
        const char *source, *logical;
        size_t paragraphs, count, boundaries[8];
        unsigned mandatory, hard, terminal;
    } cases[] = {
        {"abc def ghi", "abc def ghi", 1, 3, {4, 8, 11}, 4, 0, 4},
        {"a, b.", "a, b.", 1, 2, {3, 5}, 2, 0, 2},
        {"中文汉字", "中文汉字", 1, 4, {3, 6, 9, 12}, 8, 0, 8},
        /* One character refuses a break that waited for it and begins the next such rule. */
        {"中“”文", "中“”文", 1, 1, {12}, 1, 0, 1},
        {"abc 中“”文 def", "abc 中“”文 def", 1, 3, {4, 17, 20}, 4, 0, 4},
        {"a .”b", "a .”b", 1, 1, {7}, 1, 0, 1},
        /* A small kana begins no line, after a closing quotation mark either. */
        {"“字”って", "“字”って", 1, 2, {12, 15}, 2, 0, 2},
        {"ᬓᬓᬓᬓ", "ᬓᬓᬓᬓ", 1, 4, {3, 6, 9, 12}, 8, 0, 8},
        /* A number is kept whole where the text or a line begins with it, as after a word. */
        {"a 1/2 cup", "a 1/2 cup", 1, 3, {2, 6, 9}, 4, 0, 4},
        {"1/2 cup", "1/2 cup", 1, 2, {4, 7}, 2, 0, 2},
        {"a\\newline()1/2", "a\n1/2", 1, 2, {2, 5}, 3, 1, 2},
        {"5\u0300)% off", "5\u0300)% off", 1, 2, {6, 9}, 2, 0, 2},
        /* A line can end after a space, also where a hyphen after a Hebrew letter stands before. */
        {"אב- 5", "אב- 5", 1, 2, {6, 7}, 2, 0, 2},
        {"אב - 5", "אב - 5", 1, 3, {5, 7, 8}, 4, 0, 4},
        /* No rule reads over a hard break. */
        {"אב\\newline()-中", "אב\n-中", 1, 3, {5, 6, 9}, 5, 1, 4},
        {"a\\newline()ᬓ᭄ᬓ", "a\nᬓ᭄ᬓ", 1, 2, {2, 11}, 3, 1, 2},
        {"👩‍💻 👩‍💻", "👩‍💻 👩‍💻", 1, 2, {12, 23}, 2, 0, 2},
        {"é λ", "é λ", 1, 2, {4, 6}, 2, 0, 2},
        {"\\strong{ }", "", 0, 0, {0}, 0, 0, 0},
        {"", "", 0, 0, {0}, 0, 0, 0},
        {"\\newline()", "\n", 1, 1, {1}, 1, 1, 1},
        {"a\\newline()b", "a\nb", 1, 2, {2, 3}, 3, 1, 2},
        {"\\newline()\\newline()a\\newline()", "\n\na\n", 1, 3, {1, 2, 4}, 7, 7, 4},
        {"ab\n\ncd ef", "abcd ef", 2, 3, {2, 5, 7}, 5, 0, 5},
        {"ab\\strong{cd}ef", "abcdef", 1, 1, {6}, 1, 0, 1},
        {"a \\strong{b c}", "a b c", 1, 3, {2, 4, 5}, 4, 0, 4},
        {"a \\format{ b}", "a b", 1, 2, {2, 3}, 2, 0, 2},
        {"אב גד", "אב גד", 1, 2, {5, 9}, 2, 0, 2},
        {"a\n b", "a b", 1, 2, {2, 3}, 2, 0, 2},
        {"a\r\n b", "a b", 1, 2, {2, 3}, 2, 0, 2},
        {"a\r b", "a b", 1, 2, {2, 3}, 2, 0, 2},
    };

    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
        {
            setup s;
            backend b = {0};
            CHECK(prepare(&s, cases[k].source, mode, &b));
            CHECK(s.text.utf8_length == strlen(cases[k].logical));
            CHECK(!s.text.utf8_length ||
                  text_reads(&s.text, 0, cases[k].logical, s.text.utf8_length));
            size_t fonts = b.fonts;
            size_t shapes = b.shapes;
            litryn_linebreak_work work;
            CHECK(fill(&s.shaped, NULL, NULL, &s.view, &work) == LITRYN_OK);
            CHECK(fonts == b.fonts && shapes == b.shapes);
            const size_t count = test_break_count(&s.view);
            CHECK(s.view.paragraph_count == cases[k].paragraphs && count == cases[k].count);
            for (size_t i = 0; i < count; ++i)
            {
                const litryn_linebreak_opportunity o_value = test_break_at(&s.view, i);
                const litryn_linebreak_opportunity *o = &o_value;
                CHECK(o->logical_boundary == cases[k].boundaries[i]);
                CHECK((o->kind == LITRYN_LINEBREAK_MANDATORY) ==
                      ((cases[k].mandatory & (1U << i)) != 0));
                CHECK(o->hard_break == ((cases[k].hard & (1U << i)) != 0));
                CHECK(o->terminal == ((cases[k].terminal & (1U << i)) != 0));
                CHECK(o->safety == LITRYN_LINEBREAK_SHAPE_SAFE);
                CHECK(o->visible_end + (o->hard_break ? 1U : 0U) == o->logical_boundary);
                for (size_t j = 1; j < s.view.scalar_count; ++j)
                    CHECK(litryn_typesetting_scalar_at(&s.view, j).logical_start !=
                              o->logical_boundary ||
                          litryn_typesetting_scalar_at(&s.view, j).grapheme !=
                              litryn_typesetting_scalar_at(&s.view, j - 1).grapheme);
            }
            for (size_t i = 0; i < s.view.paragraph_count; ++i)
            {
                const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&s.view, i);
                const size_t past = p.logical_start + p.logical_length;
                const size_t own = test_records_in(&s.view, slot, i);
                CHECK(own > 0);
                const litryn_linebreak_opportunity end = test_break_in(&s.view, i, own - 1);
                CHECK(end.terminal && end.logical_boundary == past);
                /* The opportunities are the paragraph's own, in the order of their boundaries. */
                for (size_t j = 0, last = p.logical_start; j < own; ++j)
                {
                    const size_t boundary = test_break_in(&s.view, i, j).logical_boundary;
                    CHECK(boundary > last && boundary <= past);
                    last = boundary;
                }
                CHECK(found_as_scanned(&s.view, i));
            }
            CHECK(work.filled.made == s.view.paragraph_count &&
                  work.scalars == s.view.scalar_count);
            CHECK(work.dependency_boundaries == s.view.scalar_count);
            CHECK(work.optional + work.mandatory == count);
            cleanup(&s);
        }
    return true;
}

static bool safety_mapping(void)
{
    for (unsigned mode = 0; mode < 4; ++mode)
    {
        setup s;
        backend b = {.combined = mode == 1, .unsafe = mode == 2, .empty = mode == 3};
        CHECK(prepare(&s, "a \\format{ b}", 0, &b));
        CHECK(b.shapes == 1); /* Provenance-only Style do not split shaping. */
        litryn_linebreak_work work;
        CHECK(fill(&s.shaped, NULL, NULL, &s.view, &work) == LITRYN_OK);
        CHECK(test_break_count(&s.view) == 2 && test_break_at(&s.view, 0).logical_boundary == 2);
        CHECK(test_break_at(&s.view, 0).kind == LITRYN_LINEBREAK_OPTIONAL);
        CHECK(test_break_at(&s.view, 0).safety ==
              (mode == 0 ? LITRYN_LINEBREAK_SHAPE_SAFE : LITRYN_LINEBREAK_REQUIRES_RESHAPE));
        CHECK(test_break_at(&s.view, 1).safety == LITRYN_LINEBREAK_SHAPE_SAFE);
        CHECK(work.requires_reshape == (mode == 0 ? 0U : 1U));
        /* Boundary -> cluster -> itemization -> two real, noncontiguous source pieces. */
        size_t pieces = 0;
        for (size_t i = 0; i < s.text.mapping_count; ++i)
        {
            const litryn_text_mapping m_value = litryn_text_mapping_get(&s.text, i);
            const litryn_text_mapping *m = &m_value;
            if (m->logical_start == 1 && m->logical_length == 1)
            {
                CHECK(m->origin.source_entry == 0);
                CHECK(m->origin.start == (pieces == 0 ? 1U : 10U) && m->origin.length == 1);
                ++pieces;
            }
        }
        CHECK(pieces == 2);
        if (mode == 1 || mode == 3)
            CHECK(s.view.cluster_count == 1 &&
                  litryn_typesetting_cluster_at(&s.view, 0).logical_start == 0 &&
                  litryn_typesetting_cluster_at(&s.view, 0).logical_length == 3);
        printf("linebreak safety mode=%u boundary=2 requires_reshape=%zu\n", mode,
               work.requires_reshape);
        cleanup(&s);
    }
    /* Unsafe cluster at a new shape run, and true HardBreak/Paragraph edges. */
    setup s;
    backend b = {.unsafe = true};
    CHECK(prepare(&s, "a \\strong{b}\\newline()c", 0, &b));
    CHECK(test_fill_breaks(&s.shaped, &s.view));
    CHECK(test_break_count(&s.view) == 3 && test_break_at(&s.view, 0).logical_boundary == 2);
    CHECK(test_break_at(&s.view, 0).safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE);
    CHECK(test_break_at(&s.view, 1).hard_break &&
          test_break_at(&s.view, 1).safety == LITRYN_LINEBREAK_SHAPE_SAFE);
    CHECK(test_break_at(&s.view, 2).terminal &&
          test_break_at(&s.view, 2).safety == LITRYN_LINEBREAK_SHAPE_SAFE);
    cleanup(&s);
    return true;
}

static bool egc_restriction(void)
{
    /* Default LB18 permits after SP; utf8proc keeps SP + Extend together. */
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "a ́b", 0, &b));
    litryn_linebreak_work work;
    CHECK(fill(&s.shaped, NULL, NULL, &s.view, &work) == LITRYN_OK);
    CHECK(work.egc_restricted == 1 && test_break_count(&s.view) == 1 &&
          test_break_at(&s.view, 0).terminal);
    cleanup(&s);
    /* Final Unicode-18 GraphemeBreakTest lines 871/875/879. */
    const char *conjuncts[] = {"ᬅ᭄ᬳᬃ", "ᳵক", "𑨺𑨋"};
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(prepare(&s, conjuncts[i], 0, &b));
        CHECK(s.view.grapheme_count == 1);
        CHECK(test_fill_breaks(&s.shaped, &s.view));
        CHECK(test_break_count(&s.view) == 1 && test_break_at(&s.view, 0).terminal);
        cleanup(&s);
    }
    return true;
}

/* \\nobreak{…} removes the optional breaks strictly inside its body (LANGUAGE "its edges stay as
 * they are"): one between two of its characters, or at one of its spaces. `\\nobreak{10 mm}` stays
 * together and `10\\nobreak{ }mm` is a non-breaking space. Its edges are free, each alike: a break
 * before or after it at a space, a dash, a slash or a note's mark stays. */
static bool nobreak_runs(void)
{
    static const struct
    {
        const char *text;
        size_t count, boundaries[4];
    } cases[] = {
        {"a 10 mm b", 4, {2, 5, 8, 9}},
        {"a \\nobreak{10 mm} b", 3, {2, 8, 9}},
        {"10 mm", 2, {3, 5}},
        {"10\\nobreak{ }mm", 1, {5}},
        /* Spaces: at its own space, inside; at one beside it, outside. */
        {"\\nobreak{a b} c", 2, {4, 5}},
        {"a \\nobreak{b c}", 2, {2, 5}},
        /* A dash: the breaks before and after it stay at either edge. */
        {"abc\u2014def", 3, {3, 6, 9}},
        {"\\nobreak{abc}\u2014def", 3, {3, 6, 9}},
        {"abc\u2014\\nobreak{def}", 3, {3, 6, 9}},
        {"\\nobreak{abc\u2014def}", 1, {9}},
        /* A slash: the break after it stays at either edge, and goes inside. */
        {"and/or", 2, {4, 6}},
        {"\\nobreak{and/}or", 2, {4, 6}},
        {"and/\\nobreak{or}", 2, {4, 6}},
        {"\\nobreak{and/or}", 1, {6}},
    };

    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
    {
        setup s;
        backend b = {0};
        CHECK(prepare(&s, cases[c].text, 0, &b));
        CHECK(test_fill_breaks(&s.shaped, &s.view));
        const size_t count = test_break_count(&s.view);
        bool same = count == cases[c].count;
        for (size_t i = 0; same && i < count; ++i)
        {
            same = test_break_at(&s.view, i).logical_boundary == cases[c].boundaries[i];
        }
        if (!same)
        {
            fprintf(stderr, "%s:", cases[c].text);
            for (size_t i = 0; i < count; ++i)
            {
                fprintf(stderr, " %zu", test_break_at(&s.view, i).logical_boundary);
            }
            fputc('\n', stderr);
        }
        CHECK(same);
        cleanup(&s);
    }
    puts("PASS \\nobreak keeps its text on one line and writes the non-breaking space; its edges "
         "are free alike");
    return true;
}

/* Each allocation of a fill failing in turn leaves the shaping without a result, the report as it
 * was and nothing more allocated, and the next fill does the whole work. One of its check leaves
 * the report too, but the shaping filled, and the next fill has nothing to do. The text's source
 * and syntax are gone by then. */
static bool failures_lifetime(void)
{
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "x\n\na b c d e f g h i j k l m n o p q r s t\n\nx\\newline()y", 2, &b));
    CHECK(litryn_source_compact(s.f.source, litryn_source_revision(s.f.source)) == LITRYN_OK);
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_linebreak_work work;
    CHECK(fill(&s.shaped, NULL, NULL, &s.view, &work) == LITRYN_OK);
    size_t failed[2] = {0}; /* Of the fill's allocations, of its check's. */
    for (bool complete = false; !complete;)
    {
        test_allocator_state a = {0};
        litryn_typesetting_report shaped;
        litryn_typesetting_view view;
        CHECK(shape_cold(s.input.result, test_allocator_make(&a), &b, &shaped));
        const size_t live = a.live_count;
        const size_t bytes = a.live_bytes;
        litryn_linebreak_work sentinel;
        litryn_linebreak_work r;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        a.fail_on_attempt = a.attempts + failed[0] + failed[1] + 1;
        bool verified = false;
        litryn_result status = fill(&shaped, NULL, &verified, &view, &r);
        complete = status == LITRYN_OK;
        const bool filled = test_result_in(&view, slot, 0) != NULL;
        if (!complete)
        {
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(memcmp(&r, &sentinel, sizeof r) == 0 && !a.metadata_error);
            CHECK(filled || (a.live_count == live && a.live_bytes == bytes));
            for (size_t i = 0; i < view.paragraph_count; ++i)
                CHECK((test_result_in(&view, slot, i) != NULL) == filled);
            ++failed[filled];
            a.fail_on_attempt = 0;
            const uint64_t was = test_results_holding(&view, slot);
            status = fill(&shaped, NULL, &verified, &view, &r);
            CHECK(!filled || (!r.filled.made && test_results_holding(&view, slot) == was));
        }
        CHECK(status == LITRYN_OK && verified && test_results_equal(&view, &s.view, slot));
        CHECK((filled && !complete) || memcmp(&r, &work, sizeof work) == 0);
        litryn_typesetting_destroy(shaped.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    CHECK(failed[0] != 0 && failed[1] != 0);
    printf("linebreak allocation failure/retry: %zu attempts, %zu of the check; detached "
           "source/CST\n",
           failed[0], failed[1]);
    cleanup(&s);
    return true;
}

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    litryn_linebreak_work expected = {0};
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
        const char *target = "a b\\newline()c d";
        memcpy(text + used, target, strlen(target));
        used += strlen(target);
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
        backend b = {0};
        test_allocator_state a = {0};
        CHECK(finish(&s, test_allocator_make(&a), &b));
        const size_t before = a.attempts;
        litryn_linebreak_work work;
        CHECK(fill(&s.shaped, NULL, NULL, &s.view, &work) == LITRYN_OK);
        const size_t allocations = a.attempts - before;
        if (n == 0)
        {
            expected = work;
            attempts = allocations;
        }
        CHECK(memcmp(&expected, &work, sizeof expected) == 0 && attempts == allocations);
        CHECK(work.scalars == 7 && work.optional == 2 && work.mandatory == 2);
        printf("linebreak unrelated=%zu scalars=%zu examined=%zu optional=%zu mandatory=%zu "
               "allocations=%zu\n",
               unrelated[n], work.scalars, work.dependency_boundaries, work.optional,
               work.mandatory, allocations);
        cleanup(&s);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    return true;
}

static bool forced_metadata(void)
{
    const char *texts[] = {"a\u2028", "a\u2029", "a\xc2\x85", "a\u2028b",
                           "a\n b",   "a\r\n b", "a\r b"};
    for (size_t i = 0; i < 7; ++i)
    {
        setup s;
        backend b = {0};
        CHECK(prepare(&s, texts[i], 0, &b));
        CHECK(test_fill_breaks(&s.shaped, &s.view));
        const litryn_linebreak_opportunity o_value = test_break_at(&s.view, 0);
        const litryn_linebreak_opportunity *o = &o_value;
        CHECK(o->hard_break == (i < 4));
        if (i < 4)
        {
            CHECK(o->kind == LITRYN_LINEBREAK_MANDATORY && o->visible_end == 1);
            CHECK(o->logical_boundary == 2);
            CHECK(o->terminal == (i < 3));
        }
        else
        {
            /* Itemization already folded physical CR/LF/CRLF. */
            CHECK(o->visible_end == o->logical_boundary);
        }
        cleanup(&s);
    }
    return true;
}

typedef struct story
{
    fixture f;
    litryn_typography_result *typography;
    litryn_text_itemize_report input;
    litryn_text_itemization_view text;
} story;

static bool story_open(story *s, const char *text)
{
    CHECK(create(&s->f, text, 0));
    CHECK(resolve(&s->f, &s->typography));
    CHECK(itemize(&s->f, s->typography, &s->input, &s->text));
    return true;
}

static void story_close(story *s)
{
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
}

/* A shaping of a story that a later one can be made of, and is itself made of `previous`, where
 * given: by `change`, the one edit between their texts, or where that is NULL by comparing their
 * paragraphs. */
static bool shape_kept(const story *s, const litryn_typesetting_result *previous,
                       const litryn_edit_range *change, litryn_allocator allocator, backend *b,
                       litryn_typesetting_report *out)
{
    litryn_typesetting_request q = {.itemization = s->input.result,
                                    .resolve_font = font,
                                    .font_user = b,
                                    .shape = shape,
                                    .shape_user = b,
                                    .retain = true,
                                    .previous = previous,
                                    .source = {.stamp = previous ? 2 : 1}};
    if (change)
    {
        q.source.from = 1;
        q.source.ranges = change;
        q.source.count = 1;
        q.source.change = fixture_change;
    }
    CHECK(litryn_typesetting_shape(allocator, &q, out) == LITRYN_OK && out->result);
    return true;
}

/* A shaping made of an earlier one has the breaks of the paragraphs it kept, and its fill analyses
 * only the others: together those of a shaping of its own, including shaping safety from unsafe
 * clusters. */
static bool kept_analysis(void)
{
    static const char base[] = "one alpha, beta\n\ntwo gamma-delta\n\nthree (epsilon)\n\n"
                               "four אב zeta\n\nfive eta";
    static const char *const edits[] = {
        "one alpha, beta\n\ntwo gamma-delta\n\nthree (epsXilon)\n\nfour אב zeta\n\nfive eta",
        ("one alpha, beta\n\nnew text\n\ntwo gamma-delta\n\nthree (epsilon)\n\nfour אב zeta\n\n"
         "five eta"),
        "one alpha, beta\n\nthree (epsilon)\n\nfour אב zeta\n\nfive eta",
        "Xone alpha, beta\n\ntwo gamma-delta\n\nthree (epsilon)\n\nfour אב zeta\n\nfive eta",
        "one alpha, beta\n\ntwo gamma-delta\n\nthree (epsilon)\n\nfour אב zeta\n\nfive eta!",
    };
    static const litryn_edit_range changes[] = {
        {2, 3, 1}, {1, 1, 1}, {1, 2, 0}, {0, 1, 1}, {4, 5, 1}};
    CHECK(sizeof(changes) / sizeof(*changes) == sizeof(edits) / sizeof(*edits));
    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        for (unsigned unsafe = 0; unsafe < 2; ++unsafe)
        {
            story before;
            story after;
            CHECK(story_open(&before, base) && story_open(&after, edits[e]));
            backend b = {.unsafe = unsafe != 0};
            const litryn_allocator system = litryn_allocator_system();
            litryn_typesetting_report kept;
            litryn_typesetting_view view;
            CHECK(shape_kept(&before, NULL, NULL, system, &b, &kept) &&
                  test_fill_breaks(&kept, &view) && view.paragraph_count == 5);
            const litryn_paragraph_result *held[5];
            for (size_t i = 0; i < 5; ++i)
                held[i] = test_result_in(&view, slot, i);
            litryn_typesetting_report patched;
            CHECK(shape_kept(&after, kept.result, &changes[e], system, &b, &patched) &&
                  patched.work.kept_paragraphs != 0);
            litryn_typesetting_destroy(kept.result);
            litryn_linebreak_work work;
            bool verified = false;
            CHECK(fill(&patched, NULL, &verified, &view, &work) == LITRYN_OK && verified);
            CHECK(work.filled.made == view.paragraph_count - patched.work.kept_paragraphs);
            litryn_edit_walk walk = litryn_edit_walk_of(patched.changes, patched.change_count);
            for (size_t i = 0; i < view.paragraph_count; ++i)
            {
                const size_t was = litryn_edit_walk_from(&walk, i);
                CHECK(was == SIZE_MAX || test_result_in(&view, slot, i) == held[was]);
            }
            litryn_typesetting_report full;
            litryn_typesetting_view cold;
            CHECK(shape_cold(after.input.result, system, &b, &full) &&
                  test_fill_breaks(&full, &cold));
            CHECK(test_results_equal(&view, &cold, slot));
            /* One made of a shaping that was never filled keeps as many paragraphs, but no breaks.
             */
            litryn_typesetting_report bare;
            litryn_typesetting_report stale;
            CHECK(shape_kept(&before, NULL, NULL, system, &b, &bare) &&
                  shape_kept(&after, bare.result, &changes[e], system, &b, &stale) &&
                  stale.work.kept_paragraphs == patched.work.kept_paragraphs);
            CHECK(fill(&stale, NULL, NULL, &view, &work) == LITRYN_OK &&
                  work.filled.made == view.paragraph_count &&
                  test_results_equal(&view, &cold, slot));
            litryn_typesetting_destroy(bare.result);
            litryn_typesetting_destroy(stale.result);
            litryn_typesetting_destroy(full.result);
            litryn_typesetting_destroy(patched.result);
            story_close(&before);
            story_close(&after);
        }
    }
    puts("PASS: a shaping has the line breaks of the paragraphs it kept, equal to its own");
    return true;
}

/* The same text in the same styles, but in one \\nobreak body beside two next to each other: a
 * break may stand between the two, so the paragraph's breaks are not kept. */
static bool regrouped_bodies(void)
{
    static const char *const texts[2] = {"\\nobreak{a\u2014}\\nobreak{\\strong{b}} c",
                                         "\\nobreak{a\u2014\\strong{b}} c"};
    for (size_t i = 0; i < 2; ++i)
    {
        story before;
        story after;
        CHECK(story_open(&before, texts[i]) && story_open(&after, texts[1 - i]));
        backend b = {0};
        const litryn_allocator system = litryn_allocator_system();
        litryn_typesetting_report was;
        litryn_typesetting_report now;
        litryn_typesetting_report full;
        litryn_typesetting_view first;
        litryn_typesetting_view kept;
        litryn_typesetting_view cold;
        CHECK(shape_kept(&before, NULL, NULL, system, &b, &was) && test_fill_breaks(&was, &first));
        CHECK(shape_kept(&after, was.result, NULL, system, &b, &now) &&
              test_fill_breaks(&now, &kept));
        CHECK(shape_cold(after.input.result, system, &b, &full) && test_fill_breaks(&full, &cold));
        CHECK(!test_results_equal(&first, &cold, slot));
        CHECK(test_results_equal(&kept, &cold, slot));
        litryn_typesetting_destroy(was.result);
        litryn_typesetting_destroy(now.result);
        litryn_typesetting_destroy(full.result);
        story_close(&before);
        story_close(&after);
    }
    puts("PASS: a paragraph whose \\nobreak bodies are others is analyzed again");
    return true;
}

/* One paragraph of 301 is another, and the rows before and after it lie in several blocks. Every
 * failure leaves both shapings as they were, including one after the first rows are shared, and
 * the fill that succeeds makes that paragraph's breaks alone. */
static bool one_of_many(void)
{
    char input[8192];
    char changed[8192];
    size_t n = 0;
    size_t m = 0;
    for (unsigned i = 0; i < 301; ++i)
    {
        const char *separator = i ? "\n\n" : "";
        n += (size_t)snprintf(input + n, sizeof(input) - n, "%sLine %u", separator, i);
        m += (size_t)snprintf(changed + m, sizeof(changed) - m, "%sLine %u%s", separator, i,
                              i == 150 ? " with words" : "");
    }
    story before;
    story after;
    CHECK(story_open(&before, input) && story_open(&after, changed));
    backend b = {0};
    test_allocator_state a = {0};
    litryn_typesetting_report kept;
    litryn_typesetting_report patched;
    litryn_typesetting_report full;
    litryn_typesetting_view first;
    litryn_typesetting_view next;
    litryn_typesetting_view cold;
    CHECK(shape_kept(&before, NULL, NULL, test_allocator_make(&a), &b, &kept) &&
          test_fill_breaks(&kept, &first));
    CHECK(shape_kept(&after, kept.result, NULL, test_allocator_make(&a), &b, &patched));
    litryn_linebreak_work work;
    CHECK(fill_failing(&a, &patched, NULL, &first, &next, &work));
    CHECK(work.filled.made == 1 && !work.filled.compared && !work.filled.copied);
    litryn_typesetting_destroy(kept.result);
    CHECK(shape_cold(after.input.result, litryn_allocator_system(), &b, &full) &&
          test_fill_breaks(&full, &cold));
    CHECK(test_results_equal(&next, &cold, slot));
    litryn_typesetting_destroy(full.result);
    litryn_typesetting_destroy(patched.result);
    CHECK(!a.live_count && !a.metadata_error);
    story_close(&before);
    story_close(&after);
    return true;
}

/* A kept paragraph's opportunities are held, not copied: the result is the one the earlier
 * shaping has, read with the numbers of its new place and alive while any shaping holds it, and a
 * fill that fails holds none. */
static bool kept_results(void)
{
    static const char base[] = "one alpha, beta\n\ntwo gamma-delta\n\nthree (epsilon)\n\n"
                               "four zeta\n\nfive eta";
    static const char edited[] = "one alpha, beta\n\ntwo gamma-delta and more\n\nthree "
                                 "(epsilon)\n\nfour zeta\n\nfive eta";
    story before;
    story after;
    CHECK(story_open(&before, base) && story_open(&after, edited));
    backend b = {0};
    test_allocator_state a = {0};
    litryn_typesetting_report kept;
    litryn_typesetting_view was;
    CHECK(shape_kept(&before, NULL, NULL, test_allocator_make(&a), &b, &kept) &&
          test_fill_breaks(&kept, &was) && was.paragraph_count == 5);
    /* The opportunities as the earlier shaping numbers them, before it goes. */
    litryn_linebreak_opportunity old[64];
    const size_t old_count = test_break_count(&was);
    CHECK(old_count <= 64);
    for (size_t i = 0; i < old_count; ++i)
        old[i] = test_break_at(&was, i);
    const litryn_paragraph_result *held[5];
    size_t starts[5];
    size_t firsts[6];
    for (size_t i = 0; i < 5; ++i)
    {
        held[i] = test_result_in(&was, slot, i);
        starts[i] = litryn_typesetting_paragraph_at(&was, i).logical_start;
        firsts[i] = test_records_before(&was, slot, i);
    }
    firsts[5] = old_count;
    litryn_typesetting_report patched;
    CHECK(shape_kept(&after, kept.result, NULL, test_allocator_make(&a), &b, &patched) &&
          patched.change_count == 1 && patched.changes[0].start == 1 &&
          patched.changes[0].end == 2 && patched.changes[0].length == 1 && patched.was == 5);

    litryn_typesetting_view now;
    litryn_linebreak_work work;
    CHECK(fill_failing(&a, &patched, NULL, &was, &now, &work));
    CHECK(work.filled.made == 1 && now.paragraph_count == 5);
    /* The edited paragraph's result is new; every other is the earlier one. */
    CHECK(test_result_in(&was, slot, 1) == held[1] && test_result_in(&now, slot, 1) != held[1]);
    for (size_t i = 0; i < 5; ++i)
        CHECK(i == 1 || test_result_in(&now, slot, i) == held[i]);
    /* The earlier shaping gone, the kept results live on in the later one, read where it has their
     * paragraphs: those after the edit at moved boundaries and opportunity numbers. */
    litryn_typesetting_destroy(kept.result);
    const size_t bytes = strlen(edited) - strlen(base);
    const size_t added = test_records_in(&now, slot, 1) - (firsts[2] - firsts[1]);
    CHECK(test_break_count(&now) == old_count + added && added != 0);
    for (size_t pi = 0; pi < 5; ++pi)
    {
        if (pi == 1)
            continue;
        const size_t moved = pi < 1 ? 0 : bytes;
        const size_t renumbered = pi < 1 ? 0 : added;
        const size_t first = test_records_before(&now, slot, pi);
        const size_t own = test_records_in(&now, slot, pi);
        CHECK(litryn_typesetting_paragraph_at(&now, pi).logical_start == starts[pi] + moved &&
              first == firsts[pi] + renumbered && own == firsts[pi + 1] - firsts[pi]);
        for (size_t k = 0; k < own; ++k)
        {
            const litryn_linebreak_opportunity x = old[firsts[pi] + k];
            const litryn_linebreak_opportunity y = test_break_in(&now, pi, k);
            CHECK(y.logical_boundary == x.logical_boundary + moved &&
                  test_break_at(&now, first + k).logical_boundary == y.logical_boundary);
            CHECK(y.visible_end == x.visible_end + moved && y.hard_break == x.hard_break &&
                  y.kind == x.kind && y.safety == x.safety && y.terminal == x.terminal);
        }
    }
    /* Equal to a shaping of its own, by value: none of its results is the kept one's. */
    litryn_typesetting_report full;
    litryn_typesetting_view fresh;
    CHECK(shape_cold(after.input.result, litryn_allocator_system(), &b, &full) &&
          test_fill_breaks(&full, &fresh));
    CHECK(test_results_equal(&now, &fresh, slot));
    for (size_t i = 0; i < 5; ++i)
        CHECK(test_result_in(&fresh, slot, i) != test_result_in(&now, slot, i));
    /* A jump finds its paragraph from any other. */
    for (size_t i = test_break_count(&now); i-- > 0;)
    {
        const test_record_place at = test_record_find(&fresh, slot, i);
        const size_t from = (i * 7) % 5;
        CHECK(test_records_in(&now, slot, from) == test_records_in(&fresh, slot, from));
        CHECK(test_break_in(&now, at.paragraph, at.index).logical_boundary ==
              test_break_at(&fresh, i).logical_boundary);
    }
    litryn_typesetting_destroy(full.result);
    litryn_typesetting_destroy(patched.result);
    CHECK(a.live_count == 0 && !a.metadata_error);
    story_close(&before);
    story_close(&after);
    puts("PASS: a shaping holds a kept paragraph's opportunities, read at its new place");
    return true;
}

/* What a place apart promises: the rules find the breaks before it with no more of what follows
 * than its first character, and those after it without what is before. For every character that can
 * stand apart from a space or an ideograph, between texts the rules read far across. */
static bool places_apart(void)
{
    static const char *const before[] = {
        "",   "a", "(",          "“", "”",  "a”",      "$",      "1,", "א-",     "«",
        "a)", "—", "\U0001f1e9", "ᬓ", "、", "a\u0308", "\u00a0", "/",  "\u200b", "\ufffc"};
    static const char *const after[] = {"",    "a",       "(b", "-b", " -b", ")%", "“b",
                                        "”",   "\u0308b", "你", "1",  "’s",  "!",  "\u200d👩",
                                        "-你", " ”b",     ",5", "—b", "א",   "ー"};

    enum
    {
        BEFORE = sizeof(before) / sizeof(*before),
        AFTER = sizeof(after) / sizeof(*after)
    };

    size_t places = 0;
    for (litryn_u32 c = 1; c <= 0x10ffff; ++c)
    {
        for (unsigned kind = 0; kind < 3; ++kind)
        {
            static const litryn_u32 last[] = {' ', '\t', 0x4e00};
            if (!litryn_shape_apart(last[kind], c))
            {
                continue;
            }
            /* Each character in one pair of texts, and some in all. */
            const size_t all = places++ % 997 ? 1 : (size_t)BEFORE * AFTER;
            for (size_t k = 0; k < all; ++k)
            {
                const size_t pair = (places + k) % ((size_t)BEFORE * AFTER);
                utf32_t text[16];
                size_t n = scalars_of(before[pair / AFTER], text);
                text[n++] = last[kind];
                const size_t at = n;
                text[n++] = c;
                n += scalars_of(after[pair % AFTER], text + n);
                char whole[16];
                char head[16];
                char tail[16];
                set_linebreaks_utf32(text, n, "-strict", whole);
                set_linebreaks_utf32(text, at + 1, "-strict", head);
                set_linebreaks_utf32(text + at, n - at, "-strict", tail);
                CHECK(!memcmp(whole, head, at) && !memcmp(whole + at, tail, n - at));
            }
        }
    }
    CHECK(places > 200000);
    printf("PASS: %zu characters' breaks are the same with what a place apart parts\n", places);
    return true;
}

/* Words of several scripts, with what the rules read at their edges: quotes, hyphens, numbers,
 * marks, emoji, forced breaks, and paragraphs' ends. */
static const char *const some_words[] = {"alpha",
                                         "of",
                                         "beta-gamma",
                                         "the",
                                         "“quoted”",
                                         "(paren)",
                                         "and",
                                         "12.5%",
                                         "$30",
                                         "\1styled",
                                         "א-ב",
                                         "אבג",
                                         "in",
                                         "中文“字”",
                                         "漢字。",
                                         "、漢",
                                         "ไทย",
                                         "가나",
                                         "e\u0301a\u0308",
                                         "\2more",
                                         "👩\u200d💻",
                                         "\U0001f1e9\U0001f1ea\U0001f1eb",
                                         "…",
                                         "–",
                                         "to",
                                         "—dash—",
                                         "«x»",
                                         "a\nb",
                                         "\n",
                                         "ᬓᬓ",
                                         "!",
                                         "a/b?d=e",
                                         "it’s",
                                         "5)%",
                                         "|"};

/* A paragraph's opportunities as the rules give them for the whole of its text at once. */
static bool as_one_text(const litryn_typesetting_view *t)
{
    static utf32_t scalars[WORD_TEXT_MOST * 8];
    static char breaks[WORD_TEXT_MOST * 8];
    for (size_t pi = 0; pi < t->paragraph_count; ++pi)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(t, pi);
        litryn_row_records r = litryn_linebreak_from(t, pi, p.logical_start);
        litryn_linebreak_opportunity o;
        CHECK(p.scalar_count < sizeof(breaks));
        for (size_t i = 0; i < p.scalar_count; ++i)
        {
            scalars[i] = litryn_typesetting_scalar_at(t, p.first_scalar + i).value;
        }
        set_linebreaks_utf32(scalars, p.scalar_count, "-strict", breaks);
        for (size_t i = 0; i < p.scalar_count; ++i)
        {
            const litryn_typesetting_scalar s = litryn_typesetting_scalar_at(t, p.first_scalar + i);
            const bool last = i + 1 == p.scalar_count;
            const bool hard = s.kind == LITRYN_TEXT_ITEM_HARD_BREAK;
            if (last || hard ||
                (breaks[i] == LINEBREAK_ALLOWBREAK &&
                 litryn_typesetting_scalar_at(t, p.first_scalar + i + 1).grapheme != s.grapheme))
            {
                CHECK(litryn_linebreak_next(&r, &o) &&
                      o.logical_boundary == s.logical_start + s.logical_length);
                CHECK((o.kind == LITRYN_LINEBREAK_MANDATORY) == (last || hard));
                CHECK(o.terminal == last && o.hard_break == hard);
            }
        }
        CHECK(p.scalar_count || (litryn_linebreak_next(&r, &o) && o.terminal));
        CHECK(!litryn_linebreak_next(&r, &o));
    }
    return true;
}

/* A long paragraph is analyzed by the rows of its shaping, and gives what its whole text does. An
 * edit analyzes again the rows it is in alone, however long the paragraph is, and keeps the rest,
 * which a fresh analysis has too. */
static bool long_paragraphs(void)
{
    static word_text text;
    story styles;
    CHECK(story_open(&styles, "one\\emph{two}\\strong{three}") &&
          litryn_typography_fragment_count(styles.typography) == 3);
    text.source = styles.f.source;
    text.typography = styles.typography;
    text.words = some_words;
    text.kinds = sizeof(some_words) / sizeof(*some_words);
    size_t most = 0;
    size_t rows = 0; /* Of the texts, but for each paragraph's first. */
    for (unsigned round = 0; round < 12; ++round)
    {
        text.seed = 71 + round;
        CHECK(word_text_begin(&text, round % 4 == 3 ? 2000 : 300));
        backend b = {.apart = true};
        litryn_typesetting_request q = {.itemization = text.input,
                                        .resolve_font = font,
                                        .font_user = &b,
                                        .shape = shape,
                                        .shape_user = &b,
                                        .retain = true,
                                        .source = text.edited};
        litryn_typesetting_report shaped;
        litryn_typesetting_view v;
        litryn_linebreak_work work;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &shaped) == LITRYN_OK &&
              shaped.result && fill(&shaped, NULL, NULL, &v, &work) == LITRYN_OK);
        /* A row that another one follows in its paragraph reads that one's first character. */
        CHECK(work.scalars == v.scalar_count + (v.rows->count - v.paragraph_count));
        rows += v.rows->count - v.paragraph_count;
        for (unsigned edit = 0; edit < 40; ++edit)
        {
            CHECK(as_one_text(&v) && word_text_edit(&text));
            q.itemization = text.input;
            q.previous = shaped.result;
            q.source = text.edited;
            litryn_typesetting_report patched;
            bool verified = false;
            CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
                  patched.result && fill(&patched, NULL, &verified, &v, &work) == LITRYN_OK &&
                  verified);
            most = work.scalars > most ? work.scalars : most;
            litryn_typesetting_destroy(shaped.result);
            shaped = patched;
        }
        CHECK(as_one_text(&v));
        litryn_typesetting_destroy(shaped.result);
        word_text_end(&text);
    }
    story_close(&styles);
    printf("linebreak long paragraphs: an edit reads %zu scalars at most\n", most);
    CHECK(rows > 12 && most <= 2048);
    puts("PASS: a long paragraph's breaks are its whole text's, and an edit reads its rows alone");
    return true;
}

/* The release's word lists, read once each, as a host's registry gives them; or none. */
typedef struct word_lists
{
    litryn_line_dictionary *read[4];
    size_t asked;
    bool none, refuse;
} word_lists;

static litryn_result word_list(void *user, const char *pack, const litryn_line_dictionary **out)
{
    word_lists *w = user;
    ++w->asked;
    *out = NULL;
    if (w->refuse)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    const size_t length = strlen(pack);
    for (size_t i = 0; !w->none && test_words[i].file && i < 4; ++i)
    {
        if (!strncmp(test_words[i].file, pack, length) && test_words[i].file[length] == '.')
        {
            if (!w->read[i])
            {
                CHECK(litryn_line_dictionary_read(litryn_allocator_system(), test_words[i].bytes,
                                                  test_words[i].length, pack, length,
                                                  &w->read[i]) == LITRYN_OK &&
                      w->read[i]);
            }
            *out = w->read[i];
        }
    }
    return LITRYN_OK;
}

static void word_lists_close(word_lists *w)
{
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_line_dictionary_destroy(w->read[i]);
    }
}

/* The optional opportunities inside the paragraph (not its end), as byte offsets. */
static size_t inner_breaks(const litryn_typesetting_view *v, size_t *out, size_t capacity)
{
    size_t count = 0;
    for (size_t i = 0; i < test_break_count(v); ++i)
    {
        const litryn_linebreak_opportunity o = test_break_at(v, i);
        if (!o.terminal && o.kind == LITRYN_LINEBREAK_OPTIONAL)
        {
            if (count == capacity)
                return SIZE_MAX;
            out[count++] = o.logical_boundary;
        }
    }
    return count;
}

/* The pack whose list paragraph p lacked for the ith of its runs without one. */
static const char *lacked_pack(const litryn_typesetting_view *v, size_t p, size_t i)
{
    const size_t start = test_lacked_at(v, slot, p, i).start;
    const size_t scalar = litryn_typesetting_scalar_lower(v, start);
    return litryn_line_dictionary_pack(litryn_typesetting_scalar_at(v, scalar).script.tag);
}

/* TEXT_COMPOSITION "Dictionary line breaking": a run of Thai, Lao, Khmer or Myanmar breaks between
 * the words its list finds, exactly where the reference segmenter over the word list puts them;
 * without the list it breaks only where UAX #14 says, and is recorded as lacking it. */
static bool dictionary_breaks(void)
{
    word_lists w = {0};
    const litryn_linebreak_dictionaries dictionaries = {.get = word_list, .user = &w};
    for (size_t k = 0; k < sizeof(line_dictionary_cases) / sizeof(*line_dictionary_cases); ++k)
    {
        const struct line_dictionary_case *c = &line_dictionary_cases[k];
        setup s;
        backend b = {0};
        CHECK(prepare(&s, c->text, 0, &b));
        litryn_linebreak_work work;
        CHECK(fill(&s.shaped, &dictionaries, NULL, &s.view, &work) == LITRYN_OK);
        size_t found[64];
        const size_t count = inner_breaks(&s.view, found, 64);
        if (count != c->count || memcmp(found, c->breaks, count * sizeof(size_t)))
            fprintf(stderr, "dictionary case %zu (%s): %zu breaks, expected %zu\n", k, c->script,
                    count, c->count);
        CHECK(count == c->count && !memcmp(found, c->breaks, count * sizeof(size_t)));
        CHECK(work.dictionary_breaks == c->count && work.dictionary.runs == 1);
        CHECK(test_lacked_count(&s.view, slot) == 0);

        /* No list: UAX #14 alone, the run recorded as lacking its script's pack. */
        for (int none = 0; none < 2; ++none)
        {
            word_lists empty = {.none = true};
            const litryn_linebreak_dictionaries absent = {.get = word_list, .user = &empty};
            litryn_typesetting_report shaped;
            litryn_typesetting_view v;
            CHECK(shape_cold(s.input.result, litryn_allocator_system(), &b, &shaped));
            CHECK(fill(&shaped, none ? NULL : &absent, NULL, &v, &work) == LITRYN_OK);
            CHECK(inner_breaks(&v, found, 64) == 0 && work.dictionary_breaks == 0);
            CHECK(v.paragraph_count == 1 && test_lacked_count(&v, slot) == 1 &&
                  !strcmp(lacked_pack(&v, 0, 0), c->script));
            const litryn_paragraph_stretch run = test_lacked_at(&v, slot, 0, 0);
            CHECK(run.start == 0 && run.length == strlen(c->text));
            litryn_typesetting_destroy(shaped.result);
        }
        cleanup(&s);
    }

    /* A run ends at what is not SA in its script (spaces, digits, other scripts), whose
     * boundaries keep UAX #14's answer; the list is asked for once per run. */
    {
        setup s;
        backend b = {0};
        CHECK(prepare(&s, "ab ภาษาไทย cd ภาษา๑๒ไทย", 0, &b));
        const size_t asked = w.asked;
        litryn_linebreak_work work;
        CHECK(fill(&s.shaped, &dictionaries, NULL, &s.view, &work) == LITRYN_OK);
        size_t found[16];
        /* After "ab ", inside ภาษาไทย, after its space and "cd "; the digits join ภาษา and ไทย
         * (UAX #14 LB23), each a run of one word. */
        const size_t expected[] = {3, 15, 25, 28};
        const size_t count = inner_breaks(&s.view, found, 16);
        CHECK(count == 4 && !memcmp(found, expected, sizeof expected));
        CHECK(w.asked - asked == 3 && work.dictionary_breaks == 1);
        cleanup(&s);
    }

    /* A list may have arrived since the last shaping, as the source's next generation tells. The
     * paragraphs with a run that lacked it, two in one of them, are analysed again with the
     * changed ones, and no other. */
    {
        story before;
        story after;
        CHECK(story_open(&before, "ab\n\nภาษาไทยเป็นภาษา x ภาษาไทย\n\nheld\n\nภาษาไทย\n\nend") &&
              story_open(&after,
                         "abc\n\nadded\n\nภาษาไทยเป็นภาษา x ภาษาไทย\n\nheld\n\nภาษาไทย\n\nend"));
        backend b = {0};
        const litryn_allocator system = litryn_allocator_system();
        word_lists empty = {.none = true};
        const litryn_linebreak_dictionaries absent = {.get = word_list, .user = &empty};
        const litryn_linebreak_dictionaries arrived = {
            .get = word_list, .user = &w, .generation = 1};
        litryn_typesetting_report kept;
        litryn_typesetting_view v;
        litryn_linebreak_work work;
        CHECK(shape_kept(&before, NULL, NULL, system, &b, &kept) &&
              fill(&kept, &absent, NULL, &v, &work) == LITRYN_OK);
        CHECK(v.paragraph_count == 5 && test_lacked_in(&v, slot, 1) == 2 &&
              test_lacked_in(&v, slot, 3) == 1 && test_lacked_count(&v, slot) == 3);
        CHECK(test_lacking(&v, slot, 0) == 1 && test_lacking(&v, slot, 2) == 3 &&
              test_lacking(&v, slot, 4) == SIZE_MAX);
        const litryn_paragraph_result *held[2] = {test_result_in(&v, slot, 2),
                                                  test_result_in(&v, slot, 4)};
        const litryn_edit_range change = {0, 1, 2};
        litryn_typesetting_report patched;
        CHECK(shape_kept(&after, kept.result, &change, system, &b, &patched) &&
              patched.work.kept_paragraphs == 4);
        litryn_typesetting_destroy(kept.result);
        bool verified = false;
        CHECK(fill(&patched, &arrived, &verified, &v, &work) == LITRYN_OK && verified);
        litryn_typesetting_report full;
        litryn_typesetting_view cold;
        litryn_linebreak_work whole;
        CHECK(shape_cold(after.input.result, system, &b, &full) &&
              fill(&full, &arrived, NULL, &cold, &whole) == LITRYN_OK);
        CHECK(work.filled.made == 4 && work.dictionary_breaks != 0 &&
              work.dictionary_breaks == whole.dictionary_breaks &&
              test_results_equal(&v, &cold, slot));
        CHECK(test_result_in(&v, slot, 3) == held[0] && test_result_in(&v, slot, 5) == held[1]);
        CHECK(test_lacked_count(&v, slot) == 0 && test_lacking(&v, slot, 0) == SIZE_MAX);
        /* A source that answers otherwise under the generation it had has nothing analysed again,
         * and the check finds it. */
        const litryn_linebreak_dictionaries lost = {
            .get = word_list, .user = &empty, .generation = 1};
        CHECK(fill(&patched, &lost, &verified, &v, &work) == LITRYN_OK && !work.filled.made &&
              !verified && test_results_equal(&v, &cold, slot));
        litryn_typesetting_destroy(full.result);
        litryn_typesetting_destroy(patched.result);
        story_close(&before);
        story_close(&after);
    }

    /* A refusal from the source fails the analysis whole; every allocation failure too. */
    {
        setup s;
        backend b = {0};
        CHECK(prepare(&s, line_dictionary_cases[0].text, 0, &b));
        word_lists refusing = {.refuse = true};
        const litryn_linebreak_dictionaries refused = {.get = word_list, .user = &refusing};
        const uint64_t was = test_results_holding(&s.view, slot);
        litryn_linebreak_work sentinel;
        litryn_linebreak_work work;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&work, &sentinel, sizeof work);
        CHECK(fill(&s.shaped, &refused, NULL, &s.view, &work) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&work, &sentinel, sizeof work) && test_results_holding(&s.view, slot) == was);
        CHECK(fill(&s.shaped, &dictionaries, NULL, &s.view, &work) == LITRYN_OK);
        test_allocator_state a = {0};
        litryn_typesetting_report shaped;
        litryn_typesetting_view v;
        litryn_linebreak_work again;
        CHECK(shape_cold(s.input.result, test_allocator_make(&a), &b, &shaped) &&
              fill_failing(&a, &shaped, &dictionaries, NULL, &v, &again));
        CHECK(!memcmp(&again, &work, sizeof work) && test_results_equal(&v, &s.view, slot));
        litryn_typesetting_destroy(shaped.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
        cleanup(&s);
    }
    word_lists_close(&w);
    return true;
}

/* A pack is read whole and undamaged for its own script, or not at all: every negative control
 * reads as no pack, never part of one. */
static bool dictionary_packs(void)
{
    const unsigned char *thai = NULL;
    size_t length = 0;
    for (size_t i = 0; test_words[i].file; ++i)
    {
        if (!strcmp(test_words[i].file, "thai.words"))
        {
            thai = test_words[i].bytes;
            length = test_words[i].length;
        }
    }
    CHECK(thai);
    const litryn_allocator system = litryn_allocator_system();
    litryn_line_dictionary *d = NULL;
    CHECK(litryn_line_dictionary_read(system, thai, length, "thai", 4, &d) == LITRYN_OK && d);
    litryn_line_dictionary_destroy(d);
    const unsigned char script[4] = {'T', 'h', 'a', 'i'}, latin[4] = {'L', 'a', 't', 'n'};
    CHECK(!strcmp(litryn_line_dictionary_pack(script), "thai") &&
          !litryn_line_dictionary_pack(latin));
    /* Another script's name, a truncation, a damaged digest. */
    CHECK(litryn_line_dictionary_read(system, thai, length, "laoo", 4, &d) == LITRYN_OK && !d);
    CHECK(litryn_line_dictionary_read(system, thai, length - 1, "thai", 4, &d) == LITRYN_OK && !d);
    unsigned char *copy = NULL;
    CHECK(litryn_allocate(system, length, 1, (void **)&copy) == LITRYN_OK);
    memcpy(copy, thai, length);
    copy[length - 1] ^= 1;
    CHECK(litryn_line_dictionary_read(system, copy, length, "thai", 4, &d) == LITRYN_OK && !d);
    /* Each byte of the sections changed, its digest made right again: never a pack whose trie,
     * alphabet or header breaks a rule. A change that keeps every rule is a different, valid
     * pack; each is checked to segment without fault. */
    size_t refused = 0, valid = 0;
    for (size_t at = 8; at < length - 32; at += at < 64 ? 1 : 997)
    {
        memcpy(copy, thai, length);
        copy[at] ^= 0x41;
        CHECK(litryn_resource_digest(copy, length - 32, copy + length - 32) == LITRYN_OK);
        CHECK(litryn_line_dictionary_read(system, copy, length, "thai", 4, &d) == LITRYN_OK);
        if (!d)
        {
            ++refused;
            continue;
        }
        ++valid;
        const litryn_u32 run[] = {0x0e20, 0x0e32, 0x0e29, 0x0e32, 0x0e44, 0x0e17, 0x0e22};
        const size_t starts[] = {0, 1, 2, 3, 4, 5, 6};
        unsigned char marks[7];
        litryn_line_dictionary_work work = {0};
        CHECK(litryn_line_dictionary_segment(d, system, run, 7, starts, 7, marks, &work) ==
              LITRYN_OK);
        litryn_line_dictionary_destroy(d);
    }
    litryn_deallocate(system, copy, length, 1);
    CHECK(refused > 0);
    printf("line dictionary packs: %zu damaged copies refused, %zu still well formed\n", refused,
           valid);

    /* Segmentation alone: an empty run, a lone mark, unknown text merged, the longest word
     * first, a repetition mark kept with its word, and bad arguments refused. */
    CHECK(litryn_line_dictionary_read(system, thai, length, "thai", 4, &d) == LITRYN_OK && d);
    litryn_line_dictionary_work work = {0};
    CHECK(litryn_line_dictionary_segment(d, system, NULL, 0, NULL, 0, NULL, &work) == LITRYN_OK &&
          work.runs == 0);
    const litryn_u32 mark[] = {0x0e31};
    const size_t zero[] = {0};
    unsigned char marks[16];
    CHECK(litryn_line_dictionary_segment(d, system, mark, 1, zero, 1, marks, &work) == LITRYN_OK &&
          !marks[0] && work.unknown == 1);
    /* ฎฎ unknown, then ไทย, then ๆ after it. */
    const litryn_u32 mixed[] = {0x0e0e, 0x0e0e, 0x0e44, 0x0e17, 0x0e22, 0x0e46};
    const size_t each[] = {0, 1, 2, 3, 4, 5};
    CHECK(litryn_line_dictionary_segment(d, system, mixed, 6, each, 6, marks, &work) == LITRYN_OK);
    CHECK(!marks[0] && !marks[1] && marks[2] && !marks[3] && !marks[4] && !marks[5]);
    const size_t bad[] = {0, 3, 2};
    CHECK(litryn_line_dictionary_segment(d, system, mixed, 6, bad, 3, marks, &work) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const size_t late[] = {1, 2};
    CHECK(litryn_line_dictionary_segment(d, system, mixed, 6, late, 2, marks, &work) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_line_dictionary_destroy(d);
    return true;
}

int main(void)
{
    if (!semantics() || !forced_metadata() || !safety_mapping() || !egc_restriction() ||
        !nobreak_runs() || !failures_lifetime() || !locality() || !kept_analysis() ||
        !regrouped_bodies() || !one_of_many() || !kept_results() || !places_apart() ||
        !long_paragraphs() || !dictionary_packs() || !dictionary_breaks())
        return 1;
    puts("PASS: logical line-break opportunities, EGC restriction and independent shape safety");
    return 0;
}
