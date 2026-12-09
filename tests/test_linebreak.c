#include "authored_reuse.h"
#include "linebreak.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "test.h"
#include "text_itemize.h"
#include "utf8.h"

#include <stdint.h>
#include <string.h>

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} fixture;

static const litryn_source_id source_id = {103};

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
        if (litryn_utf8_decode_byte(&decoder, q->utf8[q->logical_start + i]))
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
    return emit(sink, glyphs, count, 1000, 0);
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

static bool finish(setup *s, backend *b)
{
    CHECK(itemize(&s->f, s->typography, &s->input, &s->text));
    litryn_typesetting_request q = {.itemization = s->input.result,
                                    .resolve_font = font,
                                    .font_user = b,
                                    .shape = shape,
                                    .shape_user = b};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &s->shaped) == LITRYN_OK);
    if (s->shaped.outcome != LITRYN_TYPESETTING_SHAPED)
        fprintf(stderr, "typesetting refusal %d at %zu\n", s->shaped.outcome,
                s->shaped.logical_start);
    CHECK(s->shaped.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(litryn_typesetting_get(s->shaped.result, &s->view) == LITRYN_OK);
    return true;
}

static bool prepare(setup *s, const char *text, unsigned mode, backend *b)
{
    CHECK(create(&s->f, text, mode));
    CHECK(resolve(&s->f, &s->typography));
    return finish(s, b);
}

static void cleanup(setup *s)
{
    litryn_typesetting_destroy(s->shaped.result);
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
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
        {"👩‍💻 👩‍💻", "👩‍💻 👩‍💻", 1, 2, {12, 23}, 2, 0, 2},
        {"é λ", "é λ", 1, 2, {4, 6}, 2, 0, 2},
        {"\\strong{ }", "", 0, 0, {0}, 0, 0, 0},
        {"", "", 0, 0, {0}, 0, 0, 0},
        {"\\newline{}", "\n", 1, 1, {1}, 1, 1, 1},
        {"a\\newline{}b", "a\nb", 1, 2, {2, 3}, 3, 1, 2},
        {"\\newline{}\\newline{}a\\newline{}", "\n\na\n", 1, 3, {1, 2, 4}, 7, 7, 4},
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
                  memcmp(s.text.utf8, cases[k].logical, s.text.utf8_length) == 0);
            size_t fonts = b.fonts;
            size_t shapes = b.shapes;
            litryn_linebreak_report r;
            CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &r) ==
                  LITRYN_OK);
            litryn_linebreak_view v;
            CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
            CHECK(v.typesetting == s.shaped.result && fonts == b.fonts && shapes == b.shapes);
            CHECK(v.paragraph_count == cases[k].paragraphs &&
                  v.opportunity_count == cases[k].count);
            for (size_t i = 0; i < v.opportunity_count; ++i)
            {
                const litryn_linebreak_opportunity *o = &v.opportunities[i];
                CHECK(o->logical_boundary == cases[k].boundaries[i]);
                CHECK((o->kind == LITRYN_LINEBREAK_MANDATORY) ==
                      ((cases[k].mandatory & (1U << i)) != 0));
                CHECK(o->hard_break == ((cases[k].hard & (1U << i)) != 0));
                CHECK(o->terminal == ((cases[k].terminal & (1U << i)) != 0));
                CHECK(o->safety == LITRYN_LINEBREAK_SHAPE_SAFE);
                CHECK(o->uax_mandatory == o->hard_break);
                CHECK(o->separator_length == (o->hard_break ? 1U : 0U));
                CHECK(o->separator_start + o->separator_length == o->logical_boundary);
                for (size_t j = 1; j < s.view.scalar_count; ++j)
                    CHECK(s.view.scalars[j].logical_start != o->logical_boundary ||
                          s.view.scalars[j].grapheme != s.view.scalars[j - 1].grapheme);
            }
            for (size_t i = 0; i < v.paragraph_count; ++i)
            {
                const litryn_linebreak_paragraph *p = &v.paragraphs[i];
                CHECK(p->input_paragraph == i &&
                      p->logical_start == s.view.paragraphs[i].logical_start);
                CHECK(p->logical_length == s.view.paragraphs[i].logical_length &&
                      p->opportunity_count > 0);
                const litryn_linebreak_opportunity *end =
                    &v.opportunities[p->first_opportunity + p->opportunity_count - 1];
                CHECK(end->terminal &&
                      end->logical_boundary == p->logical_start + p->logical_length);
                for (size_t j = 0; j < p->opportunity_count; ++j)
                    CHECK(v.opportunities[p->first_opportunity + j].paragraph == i);
            }
            CHECK(r.work.paragraphs == v.paragraph_count && r.work.scalars == s.view.scalar_count);
            CHECK(r.work.dependency_boundaries == s.view.scalar_count);
            CHECK(r.work.optional + r.work.mandatory == v.opportunity_count);
            litryn_linebreak_destroy(r.result);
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
        litryn_linebreak_report r;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &r) ==
              LITRYN_OK);
        litryn_linebreak_view v;
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
        CHECK(v.opportunity_count == 2 && v.opportunities[0].logical_boundary == 2);
        CHECK(v.opportunities[0].kind == LITRYN_LINEBREAK_OPTIONAL);
        CHECK(v.opportunities[0].safety ==
              (mode == 0 ? LITRYN_LINEBREAK_SHAPE_SAFE : LITRYN_LINEBREAK_REQUIRES_RESHAPE));
        CHECK(v.opportunities[1].safety == LITRYN_LINEBREAK_SHAPE_SAFE);
        CHECK(r.work.requires_reshape == (mode == 0 ? 0U : 1U));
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
            CHECK(s.view.cluster_count == 1 && s.view.clusters[0].logical_start == 0 &&
                  s.view.clusters[0].logical_length == 3);
        printf("linebreak safety mode=%u boundary=2 requires_reshape=%zu\n", mode,
               r.work.requires_reshape);
        litryn_linebreak_destroy(r.result);
        cleanup(&s);
    }
    /* Unsafe cluster at a new shape run, and true HardBreak/Paragraph edges. */
    setup s;
    backend b = {.unsafe = true};
    CHECK(prepare(&s, "a \\strong{b}\\newline{}c", 0, &b));
    litryn_linebreak_report r;
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &r) == LITRYN_OK);
    litryn_linebreak_view v;
    CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
    CHECK(v.opportunity_count == 3 && v.opportunities[0].logical_boundary == 2);
    CHECK(v.opportunities[0].safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE);
    CHECK(v.opportunities[1].hard_break &&
          v.opportunities[1].safety == LITRYN_LINEBREAK_SHAPE_SAFE);
    CHECK(v.opportunities[2].terminal && v.opportunities[2].safety == LITRYN_LINEBREAK_SHAPE_SAFE);
    litryn_linebreak_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool egc_restriction(void)
{
    /* Default LB18 permits after SP; utf8proc keeps SP + Extend together. */
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "a ́b", 0, &b));
    litryn_linebreak_report r;
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &r) == LITRYN_OK);
    litryn_linebreak_view v;
    CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
    CHECK(r.work.egc_restricted == 1 && v.opportunity_count == 1 && v.opportunities[0].terminal);
    litryn_linebreak_destroy(r.result);
    cleanup(&s);
    /* Final Unicode-18 GraphemeBreakTest lines 871/875/879. */
    const char *conjuncts[] = {"ᬅ᭄ᬳᬃ", "ᳵক", "𑨺𑨋"};
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(prepare(&s, conjuncts[i], 0, &b));
        CHECK(s.view.grapheme_count == 1);
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &r) ==
              LITRYN_OK);
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
        CHECK(v.opportunity_count == 1 && v.opportunities[0].terminal);
        litryn_linebreak_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

/* \\nobreak{…} drops every optional break after its text's scalars: `\\nobreak{10 mm}` stays
 * together, and `10\\nobreak{ }mm` is a non-breaking space. Breaks before and after remain. */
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
    };

    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
    {
        setup s;
        backend b = {0};
        CHECK(prepare(&s, cases[c].text, 0, &b));
        litryn_linebreak_report r;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &r) ==
              LITRYN_OK);
        litryn_linebreak_view v;
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
        CHECK(v.opportunity_count == cases[c].count);
        for (size_t i = 0; i < v.opportunity_count; ++i)
        {
            CHECK(v.opportunities[i].logical_boundary == cases[c].boundaries[i]);
        }
        litryn_linebreak_destroy(r.result);
        cleanup(&s);
    }
    puts("PASS \\nobreak keeps its text on one line and writes the non-breaking space");
    return true;
}

static bool failures_lifetime(void)
{
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "x\n\na b c d e f g h i j k l m n o p q r s t\n\nx\\newline{}y", 2, &b));
    CHECK(litryn_source_compact(s.f.source, litryn_source_revision(s.f.source)) == LITRYN_OK);
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    test_allocator_state a = {0};
    litryn_linebreak_report r;
    CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, &r) == LITRYN_OK);
    size_t attempts = a.attempts;
    litryn_linebreak_work work = r.work;
    litryn_linebreak_destroy(r.result);
    CHECK(a.live_count == 0 && !a.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        litryn_linebreak_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&r, &sentinel, sizeof r) == 0 && a.live_count == 0 && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, &r) == LITRYN_OK);
        CHECK(memcmp(&r.work, &work, sizeof work) == 0);
        litryn_linebreak_destroy(r.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    printf("linebreak allocation failure/retry: %zu attempts; detached source/CST\n", attempts);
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
        const char *target = "a b\\newline{}c d";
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
        CHECK(finish(&s, &b));
        test_allocator_state a = {0};
        litryn_linebreak_report r;
        CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, &r) == LITRYN_OK);
        if (n == 0)
        {
            expected = r.work;
            attempts = a.attempts;
        }
        CHECK(memcmp(&expected, &r.work, sizeof expected) == 0 && attempts == a.attempts);
        CHECK(r.work.scalars == 7 && r.work.optional == 2 && r.work.mandatory == 2);
        printf("linebreak unrelated=%zu scalars=%zu examined=%zu optional=%zu mandatory=%zu "
               "allocations=%zu\n",
               unrelated[n], r.work.scalars, r.work.dependency_boundaries, r.work.optional,
               r.work.mandatory, a.attempts);
        litryn_linebreak_destroy(r.result);
        CHECK(a.live_count == 0);
        cleanup(&s);
    }
    return true;
}

static bool forced_metadata(void)
{
    const char *texts[] = {"a\u2028", "a\v", "a\f", "a\u2028b", "a\n b", "a\r\n b", "a\r b"};
    for (size_t i = 0; i < 7; ++i)
    {
        setup s;
        backend b = {0};
        CHECK(prepare(&s, texts[i], 0, &b));
        litryn_linebreak_report r;
        litryn_linebreak_view v;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &r) ==
              LITRYN_OK);
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
        const litryn_linebreak_opportunity *o = &v.opportunities[0];
        CHECK(!o->hard_break);
        CHECK(o->uax_mandatory == (i < 4));
        if (i < 4)
        {
            CHECK(o->kind == LITRYN_LINEBREAK_MANDATORY && o->separator_start == 1);
            CHECK(o->separator_length == ((i == 0 || i == 3) ? 3U : 1U));
            CHECK(o->terminal == (i < 3));
        }
        else
            CHECK(o->separator_length ==
                  0); /* Physical CR/LF/CRLF already folded by itemization. */
        litryn_linebreak_destroy(r.result);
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

/* The analysis of a patched shaping keeps the paragraphs the patch kept and equals the full
 * analysis, including shaping safety from unsafe clusters. */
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
    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        for (unsigned unsafe = 0; unsafe < 2; ++unsafe)
        {
            story before;
            story after;
            CHECK(story_open(&before, base) && story_open(&after, edits[e]));
            backend b = {.unsafe = unsafe != 0};
            litryn_typesetting_request q = {.itemization = before.input.result,
                                            .resolve_font = font,
                                            .font_user = &b,
                                            .shape = shape,
                                            .shape_user = &b,
                                            .retain = true};
            litryn_typesetting_report kept;
            CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &kept) == LITRYN_OK &&
                  kept.result);
            litryn_linebreak_report first;
            CHECK(litryn_linebreak_analyze(litryn_allocator_system(), kept.result, &first) ==
                  LITRYN_OK);
            q.itemization = after.input.result;
            q.previous = kept.result;
            litryn_typesetting_report patched;
            CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
                  patched.result == kept.result && patched.work.kept_paragraphs != 0);
            litryn_linebreak_report partial;
            litryn_linebreak_report full;
            CHECK(litryn_linebreak_analyze_kept(litryn_allocator_system(), patched.result, &patched,
                                                first.result, &partial) == LITRYN_OK);
            CHECK(litryn_linebreak_analyze(litryn_allocator_system(), patched.result, &full) ==
                  LITRYN_OK);
            CHECK(partial.work.kept_paragraphs == patched.work.kept_paragraphs);
            CHECK(litryn_linebreak_equal(partial.result, full.result));
            /* A stale analysis (not of the generation patched) is not kept from. */
            litryn_linebreak_report stale;
            CHECK(litryn_linebreak_analyze_kept(litryn_allocator_system(), patched.result, &patched,
                                                partial.result, &stale) == LITRYN_OK &&
                  stale.work.kept_paragraphs == 0 &&
                  litryn_linebreak_equal(stale.result, full.result));
            litryn_linebreak_destroy(stale.result);
            litryn_linebreak_destroy(partial.result);
            litryn_linebreak_destroy(full.result);
            litryn_linebreak_destroy(first.result);
            litryn_typesetting_destroy(patched.result);
            story_close(&before);
            story_close(&after);
        }
    }
    puts("PASS: line-break analysis keeps the paragraphs a shaping patch kept, equal to a full "
         "analysis");
    return true;
}

int main(void)
{
    if (!semantics() || !forced_metadata() || !safety_mapping() || !egc_restriction() ||
        !nobreak_runs() || !failures_lifetime() || !locality() || !kept_analysis())
        return 1;
    puts("PASS: logical line-break opportunities, EGC restriction and independent shape safety");
    return 0;
}
