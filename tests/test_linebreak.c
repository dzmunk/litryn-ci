#include "authored_reuse.h"
#include "edit_fixture.h"
#include "line_dictionary.h"
#include "linebreak.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "resource_digest.h"
#include "test.h"
#include "text_bytes.h"
#include "text_itemize.h"
#include "utf8.h"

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

/* Opportunity i of an analysis, found afresh. */
static litryn_linebreak_opportunity opportunity(const litryn_linebreak_view *v, size_t i)
{
    litryn_linebreak_paragraph at = {0};
    return litryn_linebreak_opportunity_at(v, &at, i);
}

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
        /* One character refuses a break that waited for it and begins the next such rule. */
        {"中“”文", "中“”文", 1, 1, {12}, 1, 0, 1},
        {"abc 中“”文 def", "abc 中“”文 def", 1, 3, {4, 17, 20}, 4, 0, 4},
        {"a .”b", "a .”b", 1, 1, {7}, 1, 0, 1},
        {"ᬓᬓᬓᬓ", "ᬓᬓᬓᬓ", 1, 4, {3, 6, 9, 12}, 8, 0, 8},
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
            litryn_linebreak_report r;
            CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &r) ==
                  LITRYN_OK);
            litryn_linebreak_view v;
            CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
            CHECK(v.typesetting == s.shaped.result && fonts == b.fonts && shapes == b.shapes);
            CHECK(v.paragraph_count == cases[k].paragraphs &&
                  v.opportunity_count == cases[k].count);
            for (size_t i = 0; i < v.opportunity_count; ++i)
            {
                const litryn_linebreak_opportunity o_value = opportunity(&v, i);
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
            for (size_t i = 0; i < v.paragraph_count; ++i)
            {
                const litryn_linebreak_paragraph p_value = litryn_linebreak_paragraph_at(&v, i);
                const litryn_linebreak_paragraph *p = &p_value;
                CHECK(p->input_paragraph == i &&
                      p->logical_start ==
                          litryn_typesetting_paragraph_at(&s.view, i).logical_start);
                CHECK(p->logical_length ==
                          litryn_typesetting_paragraph_at(&s.view, i).logical_length &&
                      p->opportunity_count > 0);
                const litryn_linebreak_opportunity end_value =
                    opportunity(&v, p->first_opportunity + p->opportunity_count - 1);
                const litryn_linebreak_opportunity *end = &end_value;
                CHECK(end->terminal &&
                      end->logical_boundary == p->logical_start + p->logical_length);
                for (size_t j = 0; j < p->opportunity_count; ++j)
                    CHECK(opportunity(&v, p->first_opportunity + j).paragraph == i);
                /* The admission offsets equal a scan of the paragraph's opportunities. */
                for (size_t j = 0; j < p->opportunity_count; ++j)
                {
                    size_t through = 0, from = p->opportunity_count;
                    for (size_t m = 0; m <= j; ++m)
                        if (opportunity(&v, p->first_opportunity + m).kind ==
                            LITRYN_LINEBREAK_MANDATORY)
                            through = m + 1;
                    for (size_t m = p->opportunity_count; m-- > j;)
                        if (opportunity(&v, p->first_opportunity + m).hard_break)
                            from = m;
                    CHECK(opportunity(&v, p->first_opportunity + j).mandatory_through == through &&
                          opportunity(&v, p->first_opportunity + j).separator_from == from);
                }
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
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &r) ==
              LITRYN_OK);
        litryn_linebreak_view v;
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
        CHECK(v.opportunity_count == 2 && opportunity(&v, 0).logical_boundary == 2);
        CHECK(opportunity(&v, 0).kind == LITRYN_LINEBREAK_OPTIONAL);
        CHECK(opportunity(&v, 0).safety ==
              (mode == 0 ? LITRYN_LINEBREAK_SHAPE_SAFE : LITRYN_LINEBREAK_REQUIRES_RESHAPE));
        CHECK(opportunity(&v, 1).safety == LITRYN_LINEBREAK_SHAPE_SAFE);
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
            CHECK(s.view.cluster_count == 1 &&
                  litryn_typesetting_cluster_at(&s.view, 0).logical_start == 0 &&
                  litryn_typesetting_cluster_at(&s.view, 0).logical_length == 3);
        printf("linebreak safety mode=%u boundary=2 requires_reshape=%zu\n", mode,
               r.work.requires_reshape);
        litryn_linebreak_destroy(r.result);
        cleanup(&s);
    }
    /* Unsafe cluster at a new shape run, and true HardBreak/Paragraph edges. */
    setup s;
    backend b = {.unsafe = true};
    CHECK(prepare(&s, "a \\strong{b}\\newline()c", 0, &b));
    litryn_linebreak_report r;
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &r) ==
          LITRYN_OK);
    litryn_linebreak_view v;
    CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
    CHECK(v.opportunity_count == 3 && opportunity(&v, 0).logical_boundary == 2);
    CHECK(opportunity(&v, 0).safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE);
    CHECK(opportunity(&v, 1).hard_break &&
          opportunity(&v, 1).safety == LITRYN_LINEBREAK_SHAPE_SAFE);
    CHECK(opportunity(&v, 2).terminal && opportunity(&v, 2).safety == LITRYN_LINEBREAK_SHAPE_SAFE);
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
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &r) ==
          LITRYN_OK);
    litryn_linebreak_view v;
    CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
    CHECK(r.work.egc_restricted == 1 && v.opportunity_count == 1 && opportunity(&v, 0).terminal);
    litryn_linebreak_destroy(r.result);
    cleanup(&s);
    /* Final Unicode-18 GraphemeBreakTest lines 871/875/879. */
    const char *conjuncts[] = {"ᬅ᭄ᬳᬃ", "ᳵক", "𑨺𑨋"};
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(prepare(&s, conjuncts[i], 0, &b));
        CHECK(s.view.grapheme_count == 1);
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &r) ==
              LITRYN_OK);
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
        CHECK(v.opportunity_count == 1 && opportunity(&v, 0).terminal);
        litryn_linebreak_destroy(r.result);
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
        litryn_linebreak_report r;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &r) ==
              LITRYN_OK);
        litryn_linebreak_view v;
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
        bool same = v.opportunity_count == cases[c].count;
        for (size_t i = 0; same && i < v.opportunity_count; ++i)
        {
            same = opportunity(&v, i).logical_boundary == cases[c].boundaries[i];
        }
        if (!same)
        {
            fprintf(stderr, "%s:", cases[c].text);
            for (size_t i = 0; i < v.opportunity_count; ++i)
            {
                fprintf(stderr, " %zu", opportunity(&v, i).logical_boundary);
            }
            fputc('\n', stderr);
        }
        CHECK(same);
        litryn_linebreak_destroy(r.result);
        cleanup(&s);
    }
    puts("PASS \\nobreak keeps its text on one line and writes the non-breaking space; its edges "
         "are free alike");
    return true;
}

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
    test_allocator_state a = {0};
    litryn_linebreak_report r;
    CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, NULL, &r) ==
          LITRYN_OK);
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
        CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, NULL, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&r, &sentinel, sizeof r) == 0 && a.live_count == 0 && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, NULL, &r) ==
              LITRYN_OK);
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
        CHECK(finish(&s, &b));
        test_allocator_state a = {0};
        litryn_linebreak_report r;
        CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, NULL, &r) ==
              LITRYN_OK);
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
    const char *texts[] = {"a\u2028", "a\u2029", "a\xc2\x85", "a\u2028b",
                           "a\n b",   "a\r\n b", "a\r b"};
    for (size_t i = 0; i < 7; ++i)
    {
        setup s;
        backend b = {0};
        CHECK(prepare(&s, texts[i], 0, &b));
        litryn_linebreak_report r;
        litryn_linebreak_view v;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL, &r) ==
              LITRYN_OK);
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK);
        const litryn_linebreak_opportunity o_value = opportunity(&v, 0);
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
            litryn_typesetting_request q = {.itemization = before.input.result,
                                            .resolve_font = font,
                                            .font_user = &b,
                                            .shape = shape,
                                            .shape_user = &b,
                                            .retain = true};
            q.source.stamp = 1;
            litryn_typesetting_report kept;
            CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &kept) == LITRYN_OK &&
                  kept.result);
            litryn_linebreak_report first;
            CHECK(litryn_linebreak_analyze(litryn_allocator_system(), kept.result, NULL, &first) ==
                  LITRYN_OK);
            q.itemization = after.input.result;
            q.source = (litryn_edit_source){
                .stamp = 2, .from = 1, .ranges = &changes[e], .count = 1, .change = fixture_change};
            q.previous = kept.result;
            litryn_typesetting_report patched;
            CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
                  patched.work.kept_paragraphs != 0);
            litryn_typesetting_destroy(kept.result);
            litryn_linebreak_report partial;
            litryn_linebreak_report full;
            CHECK(litryn_linebreak_analyze_kept(litryn_allocator_system(), patched.result, NULL,
                                                &patched, first.result, &partial) == LITRYN_OK);
            CHECK(litryn_linebreak_analyze(litryn_allocator_system(), patched.result, NULL,
                                           &full) == LITRYN_OK);
            CHECK(partial.work.rows.kept == patched.work.kept_paragraphs);
            CHECK(litryn_linebreak_equal(partial.result, full.result));
            /* An analysis of another shaping than the one this was made from is not kept from. */
            litryn_linebreak_report stale;
            CHECK(litryn_linebreak_analyze_kept(litryn_allocator_system(), patched.result, NULL,
                                                &patched, partial.result, &stale) == LITRYN_OK &&
                  stale.work.rows.kept == 0 && litryn_linebreak_equal(stale.result, full.result));
            litryn_linebreak_destroy(stale.result);
            litryn_linebreak_destroy(partial.result);
            litryn_linebreak_destroy(full.result);
            litryn_linebreak_destroy(first.result);
            litryn_typesetting_destroy(patched.result);
            story_close(&before);
            story_close(&after);
        }
    }
    puts("PASS: line-break analysis keeps the paragraphs a shaping kept, equal to a full "
         "analysis");
    return true;
}

/* The same text in the same styles, but in one \\nobreak body beside two next to each other: a
 * break may stand between the two, so the paragraph's analysis is not kept. */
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
        litryn_typesetting_request q = {.itemization = before.input.result,
                                        .resolve_font = font,
                                        .font_user = &b,
                                        .shape = shape,
                                        .shape_user = &b,
                                        .retain = true};
        litryn_typesetting_report was;
        litryn_typesetting_report now;
        litryn_linebreak_report first;
        litryn_linebreak_report kept;
        litryn_linebreak_report full;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &was) == LITRYN_OK &&
              was.result);
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), was.result, NULL, &first) ==
              LITRYN_OK);
        q.itemization = after.input.result;
        q.previous = was.result;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &now) == LITRYN_OK &&
              now.result);
        CHECK(litryn_linebreak_analyze_kept(litryn_allocator_system(), now.result, NULL, &now,
                                            first.result, &kept) == LITRYN_OK);
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), now.result, NULL, &full) ==
              LITRYN_OK);
        CHECK(!litryn_linebreak_equal(first.result, full.result));
        CHECK(litryn_linebreak_equal(kept.result, full.result));
        litryn_linebreak_destroy(first.result);
        litryn_linebreak_destroy(kept.result);
        litryn_linebreak_destroy(full.result);
        litryn_typesetting_destroy(was.result);
        litryn_typesetting_destroy(now.result);
        story_close(&before);
        story_close(&after);
    }
    puts("PASS: a paragraph whose \\nobreak bodies are others is analyzed again");
    return true;
}

/* The unchanged runs straddle several blocks. Every failure must leave the
 * earlier analysis intact, including a failure after the first slice is held. */
static bool shared_break_ranges(void)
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
    litryn_typesetting_request q = {.itemization = before.input.result,
                                    .resolve_font = font,
                                    .font_user = &b,
                                    .shape = shape,
                                    .shape_user = &b,
                                    .retain = true};
    litryn_typesetting_report kept;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &kept) == LITRYN_OK &&
          kept.result);
    test_allocator_state a = {0};
    litryn_linebreak_report first;
    CHECK(litryn_linebreak_analyze(test_allocator_make(&a), kept.result, NULL, &first) ==
          LITRYN_OK);
    q.itemization = after.input.result;
    q.previous = kept.result;
    litryn_typesetting_report patched;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
          patched.result);
    litryn_typesetting_destroy(kept.result);
    litryn_linebreak_report cold;
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), patched.result, NULL, &cold) ==
          LITRYN_OK);
    const size_t live = a.live_count;
    litryn_linebreak_report next = {0};
    for (size_t fail = 1;; ++fail)
    {
        a.fail_on_attempt = a.attempts + fail;
        const litryn_result status = litryn_linebreak_analyze_kept(
            test_allocator_make(&a), patched.result, NULL, &patched, first.result, &next);
        if (status == LITRYN_OK)
        {
            break;
        }
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && !next.result && a.live_count == live &&
              !a.metadata_error);
    }
    CHECK(next.work.rows.shared == 2 && !next.work.rows.copied && next.work.rows.kept == 300 &&
          next.work.paragraphs == 1);
    litryn_linebreak_destroy(first.result);
    CHECK(litryn_linebreak_equal(next.result, cold.result));
    litryn_linebreak_destroy(next.result);
    litryn_linebreak_destroy(cold.result);
    CHECK(!a.live_count && !a.metadata_error);
    litryn_typesetting_destroy(patched.result);
    story_close(&before);
    story_close(&after);
    return true;
}

/* A kept paragraph's opportunities are held, not copied: its chunk is the one the earlier
 * analysis made, read back with the numbers of its new place, alive while any analysis holds it,
 * and an analysis that fails holds none. */
static bool kept_chunks(void)
{
    static const char base[] = "one alpha, beta\n\ntwo gamma-delta\n\nthree (epsilon)\n\n"
                               "four zeta\n\nfive eta";
    static const char edited[] = "one alpha, beta\n\ntwo gamma-delta and more\n\nthree "
                                 "(epsilon)\n\nfour zeta\n\nfive eta";
    story before;
    story after;
    CHECK(story_open(&before, base) && story_open(&after, edited));
    backend b = {0};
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
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), kept.result, NULL, &first) ==
          LITRYN_OK);
    litryn_linebreak_view was;
    CHECK(litryn_linebreak_get(first.result, &was) == LITRYN_OK && was.paragraph_count == 5);
    /* The opportunities as the earlier analysis numbered them, before its shaping goes. */
    litryn_linebreak_opportunity old[64];
    CHECK(was.opportunity_count <= 64);
    for (size_t i = 0; i < was.opportunity_count; ++i)
        old[i] = opportunity(&was, i);
    const size_t old_count = was.opportunity_count;
    litryn_linebreak_paragraph old_paragraphs[5];
    for (size_t i = 0; i < 5; ++i)
    {
        old_paragraphs[i] = litryn_linebreak_paragraph_at(&was, i);
    }
    q.itemization = after.input.result;
    q.previous = kept.result;
    litryn_typesetting_report patched;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
          patched.change_count == 1 && patched.changes[0].start == 1 &&
          patched.changes[0].end == 2 && patched.changes[0].length == 1 && patched.was == 5);
    litryn_typesetting_destroy(kept.result);

    /* Every allocation failure leaves nothing allocated and every held chunk as it was. */
    test_allocator_state a = {0};
    litryn_linebreak_report partial;
    CHECK(litryn_linebreak_analyze_kept(test_allocator_make(&a), patched.result, NULL, &patched,
                                        first.result, &partial) == LITRYN_OK);
    const size_t attempts = a.attempts;
    const litryn_linebreak_work work = partial.work;
    litryn_linebreak_destroy(partial.result);
    CHECK(a.live_count == 0 && !a.metadata_error && attempts != 0);
    for (size_t i = 0; i < 5; ++i)
        CHECK(old_paragraphs[i].chunk->references == 1);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        litryn_linebreak_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&partial, &sentinel, sizeof partial);
        CHECK(litryn_linebreak_analyze_kept(test_allocator_make(&a), patched.result, NULL, &patched,
                                            first.result, &partial) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&partial, &sentinel, sizeof partial) == 0 && a.live_count == 0 &&
              !a.metadata_error);
        for (size_t i = 0; i < 5; ++i)
            CHECK(old_paragraphs[i].chunk->references == 1);
    }

    a = (test_allocator_state){0};
    CHECK(litryn_linebreak_analyze_kept(test_allocator_make(&a), patched.result, NULL, &patched,
                                        first.result, &partial) == LITRYN_OK);
    CHECK(!memcmp(&partial.work, &work, sizeof work) && partial.work.rows.kept == 4 &&
          partial.work.paragraphs == 1 && partial.work.rows.copied == 4 &&
          !partial.work.rows.shared);
    litryn_linebreak_view now;
    CHECK(litryn_linebreak_get(partial.result, &now) == LITRYN_OK && now.paragraph_count == 5);
    /* The edited paragraph's chunk is new; every other is the earlier one, held once more. */
    CHECK(litryn_linebreak_paragraph_at(&now, 1).chunk != old_paragraphs[1].chunk);
    for (size_t i = 0; i < 5; ++i)
        CHECK(i == 1 || (litryn_linebreak_paragraph_at(&now, i).chunk == old_paragraphs[i].chunk &&
                         litryn_linebreak_paragraph_at(&now, i).chunk->references == 2));
    /* The earlier analysis gone, the kept chunks live on in the later one, read with its bases:
     * the paragraphs after the edit at moved boundaries and opportunity numbers. */
    litryn_linebreak_destroy(first.result);
    const size_t bytes = strlen(edited) - strlen(base);
    const size_t added = litryn_linebreak_paragraph_at(&now, 1).opportunity_count -
                         old_paragraphs[1].opportunity_count;
    CHECK(now.opportunity_count == old_count + added && added != 0);
    for (size_t pi = 0; pi < 5; ++pi)
    {
        if (pi == 1)
            continue;
        const litryn_linebreak_paragraph p_value = litryn_linebreak_paragraph_at(&now, pi);
        const litryn_linebreak_paragraph *p = &p_value;
        const litryn_linebreak_paragraph *o = &old_paragraphs[pi];
        const size_t moved = pi < 1 ? 0 : bytes;
        const size_t renumbered = pi < 1 ? 0 : added;
        CHECK(p->input_paragraph == pi && p->logical_start == o->logical_start + moved &&
              p->first_opportunity == o->first_opportunity + renumbered &&
              p->opportunity_count == o->opportunity_count);
        litryn_linebreak_paragraph cursor = *p;
        for (size_t k = 0; k < p->opportunity_count; ++k)
        {
            const litryn_linebreak_opportunity x = old[o->first_opportunity + k];
            const litryn_linebreak_opportunity y =
                litryn_linebreak_opportunity_at(&now, &cursor, p->first_opportunity + k);
            const litryn_linebreak_opportunity z = litryn_linebreak_paragraph_opportunity(p, k);
            CHECK(cursor.input_paragraph == pi && y.paragraph == pi && z.paragraph == pi);
            CHECK(y.logical_boundary == x.logical_boundary + moved &&
                  z.logical_boundary == y.logical_boundary);
            CHECK(y.visible_end == x.visible_end + moved && y.hard_break == x.hard_break &&
                  y.kind == x.kind && y.safety == x.safety && y.terminal == x.terminal &&
                  y.mandatory_through == x.mandatory_through &&
                  y.separator_from == x.separator_from);
        }
    }
    /* Equal to a fresh analysis, by value: none of its chunks is the kept analysis's. */
    litryn_linebreak_report full;
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), patched.result, NULL, &full) ==
          LITRYN_OK);
    litryn_linebreak_view fresh;
    CHECK(litryn_linebreak_get(full.result, &fresh) == LITRYN_OK);
    CHECK(litryn_linebreak_equal(partial.result, full.result) &&
          litryn_linebreak_paragraph_at(&fresh, 0).chunk !=
              litryn_linebreak_paragraph_at(&now, 0).chunk);
    /* A jump reads through the block index, from any cursor. */
    for (size_t i = now.opportunity_count; i-- > 0;)
    {
        litryn_linebreak_paragraph cursor = litryn_linebreak_paragraph_at(&now, (i * 7) % 5);
        const litryn_linebreak_opportunity y = litryn_linebreak_opportunity_at(&now, &cursor, i);
        const litryn_linebreak_opportunity z = opportunity(&fresh, i);
        CHECK(y.paragraph == z.paragraph && y.logical_boundary == z.logical_boundary &&
              cursor.first_opportunity <= i &&
              i - cursor.first_opportunity < cursor.opportunity_count);
    }
    litryn_linebreak_destroy(full.result);
    litryn_linebreak_destroy(partial.result);
    CHECK(a.live_count == 0 && !a.metadata_error);
    litryn_typesetting_destroy(patched.result);
    story_close(&before);
    story_close(&after);
    puts("PASS: line-break analysis holds a kept paragraph's opportunities, read at its new place");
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
static size_t inner_breaks(const litryn_linebreak_result *result, size_t *out, size_t capacity)
{
    litryn_linebreak_view v;
    if (litryn_linebreak_get(result, &v) != LITRYN_OK)
        return SIZE_MAX;
    size_t count = 0;
    for (size_t i = 0; i < v.opportunity_count; ++i)
    {
        if (!opportunity(&v, i).terminal && opportunity(&v, i).kind == LITRYN_LINEBREAK_OPTIONAL)
        {
            if (count == capacity)
                return SIZE_MAX;
            out[count++] = opportunity(&v, i).logical_boundary;
        }
    }
    return count;
}

/* TEXT_COMPOSITION "Dictionary line breaking": a run of Thai, Lao, Khmer or Myanmar breaks between
 * the words its list finds, exactly where the reference segmenter over the word list puts them;
 * without the list it breaks only where UAX #14 says, and is recorded undivided. */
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
        litryn_linebreak_report r;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &dictionaries,
                                       &r) == LITRYN_OK);
        size_t found[64];
        const size_t count = inner_breaks(r.result, found, 64);
        if (count != c->count || memcmp(found, c->breaks, count * sizeof(size_t)))
            fprintf(stderr, "dictionary case %zu (%s): %zu breaks, expected %zu\n", k, c->script,
                    count, c->count);
        CHECK(count == c->count && !memcmp(found, c->breaks, count * sizeof(size_t)));
        CHECK(r.work.dictionary_breaks == c->count && r.work.dictionary.runs == 1);
        litryn_linebreak_view v;
        CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK && v.undivided_count == 0);
        litryn_linebreak_destroy(r.result);

        /* No list: UAX #14 alone, the run recorded undivided with its script's pack. */
        for (int none = 0; none < 2; ++none)
        {
            word_lists empty = {.none = true};
            const litryn_linebreak_dictionaries absent = {.get = word_list, .user = &empty};
            CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result,
                                           none ? NULL : &absent, &r) == LITRYN_OK);
            CHECK(inner_breaks(r.result, found, 64) == 0 && r.work.dictionary_breaks == 0);
            CHECK(litryn_linebreak_get(r.result, &v) == LITRYN_OK && v.undivided_count == 1 &&
                  !strcmp(v.undivided[0].pack, c->script) && v.undivided[0].logical_start == 0 &&
                  v.undivided[0].logical_end == strlen(c->text));
            litryn_linebreak_destroy(r.result);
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
        litryn_linebreak_report r;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &dictionaries,
                                       &r) == LITRYN_OK);
        size_t found[16];
        /* After "ab ", inside ภาษาไทย, after its space and "cd "; the digits join ภาษา and ไทย
         * (UAX #14 LB23), each a run of one word. */
        const size_t expected[] = {3, 15, 25, 28};
        const size_t count = inner_breaks(r.result, found, 16);
        CHECK(count == 4 && !memcmp(found, expected, sizeof expected));
        CHECK(w.asked - asked == 3 && r.work.dictionary_breaks == 1);
        litryn_linebreak_destroy(r.result);
        cleanup(&s);
    }

    /* A list may have arrived since the last shaping. Recover all previously
     * undivided runs, including two in one paragraph, in one ordered walk. */
    {
        story before;
        story after;
        CHECK(story_open(&before, "ab\n\nภาษาไทยเป็นภาษา x ภาษาไทย\n\nheld\n\nภาษาไทย\n\nend") &&
              story_open(&after,
                         "abc\n\nadded\n\nภาษาไทยเป็นภาษา x ภาษาไทย\n\nheld\n\nภาษาไทย\n\nend"));
        backend b = {0};
        litryn_typesetting_request q = {.itemization = before.input.result,
                                        .resolve_font = font,
                                        .font_user = &b,
                                        .shape = shape,
                                        .shape_user = &b,
                                        .retain = true};
        q.source.stamp = 1;
        litryn_typesetting_report kept;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &kept) == LITRYN_OK &&
              kept.result);
        word_lists empty = {.none = true};
        const litryn_linebreak_dictionaries absent = {.get = word_list, .user = &empty};
        litryn_linebreak_report first;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), kept.result, &absent, &first) ==
              LITRYN_OK);
        litryn_linebreak_view v;
        CHECK(litryn_linebreak_get(first.result, &v) == LITRYN_OK && v.undivided_count == 3);
        q.itemization = after.input.result;
        const litryn_edit_range change = {0, 1, 2};
        q.source = (litryn_edit_source){
            .stamp = 2, .from = 1, .ranges = &change, .count = 1, .change = fixture_change};
        q.previous = kept.result;
        litryn_typesetting_report patched;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
              patched.work.kept_paragraphs == 4);
        litryn_typesetting_destroy(kept.result);
        litryn_linebreak_report partial;
        litryn_linebreak_report full;
        CHECK(litryn_linebreak_analyze_kept(litryn_allocator_system(), patched.result,
                                            &dictionaries, &patched, first.result,
                                            &partial) == LITRYN_OK);
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), patched.result, &dictionaries,
                                       &full) == LITRYN_OK);
        CHECK(partial.work.rows.kept == 2 && partial.work.dictionary_breaks != 0 &&
              litryn_linebreak_equal(partial.result, full.result));
        CHECK(litryn_linebreak_get(partial.result, &v) == LITRYN_OK && v.undivided_count == 0);
        CHECK(partial.work.rows.searches > 0 &&
              partial.work.rows.searches <= 3 + patched.work.kept_paragraphs);
        litryn_linebreak_destroy(partial.result);
        litryn_linebreak_destroy(full.result);
        litryn_linebreak_destroy(first.result);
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
        litryn_linebreak_report r;
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, &refused, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        test_allocator_state a = {0};
        CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, &dictionaries,
                                       &r) == LITRYN_OK);
        const size_t attempts = a.attempts;
        const litryn_linebreak_work work = r.work;
        litryn_linebreak_destroy(r.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            a = (test_allocator_state){.fail_on_attempt = fail};
            CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, &dictionaries,
                                           &r) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(a.live_count == 0 && !a.metadata_error);
        }
        a = (test_allocator_state){0};
        CHECK(litryn_linebreak_analyze(test_allocator_make(&a), s.shaped.result, &dictionaries,
                                       &r) == LITRYN_OK &&
              !memcmp(&r.work, &work, sizeof work));
        litryn_linebreak_destroy(r.result);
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
        !regrouped_bodies() || !shared_break_ranges() || !kept_chunks() || !dictionary_packs() ||
        !dictionary_breaks())
        return 1;
    puts("PASS: logical line-break opportunities, EGC restriction and independent shape safety");
    return 0;
}
