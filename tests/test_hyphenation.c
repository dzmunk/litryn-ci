#include "authored_reuse.h"
#include "edit_fixture.h"
#include "hyphenation.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "paragraph_records.h"
#include "realization_checks.h"
#include "shaping_records.h"
#include "test.h"
#include "text_bytes.h"
#include "text_itemize.h"
#include "typesetting_rows.h"
#include "utf8.h"
#include "word_text.h"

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

/* The slot of a paragraph that hyphenation fills. */
static const litryn_paragraph_slot slot = LITRYN_PARAGRAPH_HYPHENS;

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
        .baseline = {
            .font_family = "Requested Serif",
            .font_family_length = 15,
            .font_size = {.absolute = {.numerator = 1, .denominator = UINT64_C(4294967296)},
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

typedef struct backend
{
    size_t fonts, shapes;
    /* A glyph for each character, none of which reads another, so that long text has rows and an
     * edited paragraph keeps some; else no glyphs. */
    bool each;
} backend;

static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    backend *b = user;
    ++b->fonts;
    *out = (litryn_typesetting_font){.found = true,
                                     .face = {.value = q->key.family.length == 5 ? 2 : 1}};
    return LITRYN_OK;
}

static litryn_result shape(void *user, const litryn_typesetting_shape_request *q,
                           litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    static litryn_typesetting_shaper_glyph glyphs[8192];
    backend *b = user;
    size_t count = 0;
    size_t start = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    ++b->shapes;
    for (size_t i = 0; b->each && i < q->logical_length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, litryn_typesetting_shape_text(q)[i]))
        {
            if (count == sizeof(glyphs) / sizeof(*glyphs))
            {
                return LITRYN_ERROR_LIMIT;
            }
            glyphs[count++] = (litryn_typesetting_shaper_glyph){
                .glyph = 1, .cluster_start = start, .x_advance = 500};
            start = i + 1;
        }
    }
    for (size_t i = 0; q->direction == LITRYN_TYPESETTING_RTL && i < count / 2; ++i)
    {
        const litryn_typesetting_shaper_glyph other = glyphs[i];
        glyphs[i] = glyphs[count - i - 1];
        glyphs[count - i - 1] = other;
    }
    *accepted = true;
    return emit(sink, glyphs, count, 1000, b->each ? LITRYN_TYPESETTING_CONCAT_SAFETY_VALID : 0);
}

typedef struct setup
{
    fixture f;
    litryn_typography_result *typography;
    litryn_text_itemize_report input;
    litryn_text_itemization_view text;
    litryn_typesetting_report shaped;
    litryn_typesetting_view tv;
} setup;

/* A shaping of its own of the setup's text, its line breaks filled. */
static bool shape_text(setup *s, litryn_allocator allocator, backend *b,
                       litryn_typesetting_direction direction)
{
    litryn_typesetting_request q = {.itemization = s->input.result,
                                    .resolve_font = font,
                                    .font_user = b,
                                    .shape = shape,
                                    .shape_user = b,
                                    .direction = direction};
    CHECK(litryn_typesetting_shape(allocator, &q, &s->shaped) == LITRYN_OK);
    if (s->shaped.outcome != LITRYN_TYPESETTING_SHAPED)
        fprintf(stderr, "shaping refusal %d at %zu\n", s->shaped.outcome, s->shaped.logical_start);
    CHECK(s->shaped.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(test_fill_breaks(&s->shaped, &s->tv));
    return true;
}

static bool finish(setup *s, litryn_allocator allocator, backend *b,
                   litryn_typesetting_direction direction)
{
    CHECK(itemize(&s->f, s->typography, &s->input, &s->text));
    return shape_text(s, allocator, b, direction);
}

static bool prepare(setup *s, const char *text, unsigned mode, backend *b,
                    litryn_typesetting_direction direction)
{
    CHECK(create(&s->f, text, mode));
    CHECK(resolve(&s->f, &s->typography));
    return finish(s, litryn_allocator_system(), b, direction);
}

static void cleanup(setup *s)
{
    litryn_typesetting_destroy(s->shaped.result);
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
}

typedef struct emission
{
    size_t call, start, length, boundary;
} emission;

/* One span of one language, as the provider was asked for it. */
typedef struct question
{
    size_t paragraph, start, length, first_scalar, scalar_count, first_grapheme, grapheme_count;
    char language[32];
    bool available;
} question;

typedef struct provider
{
    emission values[16];
    size_t count, calls;
    size_t key_reads;
    litryn_u64 key;   /* Every paragraph's key, but */
    size_t other;     /* paragraph `other`'s is another */
    bool other_keyed; /* while this is set. */
    unsigned mode;    /* 0 scripted, 1 every interior EGC, 2 successive four-EGC words. */
    bool unavailable, ignore_emit_error;
    bool arrived;     /* The patterns of language "zz" too. */
    unsigned failure; /* 1 before emit, 2 after emit. */
    question asked[32];
} provider;

static litryn_u64 policy_key(void *user, size_t paragraph)
{
    provider *p = user;
    ++p->key_reads;
    return p->other_keyed && paragraph == p->other ? 0 : p->key;
}

static litryn_result provide(void *user, const litryn_hyphenation_provider_request *q,
                             litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    provider *p = user;
    size_t call = p->calls++;
    if (q->grapheme_count == 0 || q->scalar_count == 0 || q->logical_length == 0 || !q->utf8)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    /* Independently check the requested span one grapheme at a time. */
    litryn_text_itemization_view items;
    if (litryn_text_itemization_get(q->typesetting->itemization, &items) != LITRYN_OK)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    for (size_t i = 0; i < q->grapheme_count; ++i)
    {
        const litryn_typesetting_grapheme g =
            litryn_typesetting_grapheme_at(q->typesetting, q->first_grapheme + i);
        const size_t item = litryn_typesetting_scalar_at(q->typesetting, g.first_scalar).item;
        const litryn_typography_context *context =
            litryn_text_context_at(&items, litryn_text_item_get(&items, item).context);
        const char *language;
        if (g.hard_break || !g.language_count || g.language_count > q->grapheme_count - i ||
            !context || context->values->language.length != q->language_length ||
            litryn_typography_get_text(items.typography, context->values->language, &language) !=
                LITRYN_OK ||
            memcmp(language, q->language, q->language_length) != 0)
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *available = !p->unavailable &&
                 (p->arrived || !(q->language_length == 2 && memcmp(q->language, "zz", 2) == 0));
    if (call < 32)
    {
        if (q->language_length >= 32)
            return LITRYN_ERROR_LIMIT;
        p->asked[call] = (question){.paragraph = q->paragraph,
                                    .start = q->logical_start,
                                    .length = q->logical_length,
                                    .first_scalar = q->first_scalar,
                                    .scalar_count = q->scalar_count,
                                    .first_grapheme = q->first_grapheme,
                                    .grapheme_count = q->grapheme_count,
                                    .available = *available};
        memcpy(p->asked[call].language, q->language, q->language_length);
    }
    if (p->failure == 1)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    if (p->mode && *available)
    {
        size_t first = q->first_grapheme;
        size_t end = first + q->grapheme_count;
        for (size_t g = first; g < end;)
        {
            size_t z = p->mode == 2 && end - g > 4 ? g + 4 : end;
            size_t start = litryn_typesetting_grapheme_at(q->typesetting, g).logical_start;
            const litryn_typesetting_grapheme last_value =
                litryn_typesetting_grapheme_at(q->typesetting, z - 1);
            const litryn_typesetting_grapheme *last = &last_value;
            size_t length = last->logical_start + last->logical_length - start;
            for (size_t i = g + 1; i < z; ++i)
            {
                litryn_result status =
                    emit(sink, start, length,
                         litryn_typesetting_grapheme_at(q->typesetting, i).logical_start);
                if (status != LITRYN_OK && !p->ignore_emit_error)
                    return status;
            }
            g = z;
        }
    }
    for (size_t i = 0; i < p->count; ++i)
        if (p->values[i].call == call)
        {
            emission e = p->values[i];
            litryn_result status = emit(sink, e.start, e.length, e.boundary);
            if (status != LITRYN_OK && !p->ignore_emit_error)
                return status;
        }
    return p->failure == 2 ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK;
}

static uint64_t snapshot(const setup *s);

/* Every candidate lies inside a word of a span that `p` was asked for and had patterns for, and the
 * stretches lacking them are the other spans: the paragraphs' first discovery, by `p` alone. */
static bool answers(const litryn_typesetting_view *v, const provider *p)
{
    size_t lacked = 0;
    CHECK(p->calls <= 32);
    for (size_t i = 0; i < p->calls; ++i)
    {
        const question *q = &p->asked[i];
        const litryn_typesetting_paragraph in = litryn_typesetting_paragraph_at(v, q->paragraph);
        CHECK(q->start >= in.logical_start &&
              q->start + q->length <= in.logical_start + in.logical_length);
        if (!q->available)
        {
            size_t at = 0;
            for (size_t k = 0; k < i; ++k)
                at += p->asked[k].paragraph == q->paragraph && !p->asked[k].available;
            CHECK(at < test_lacked_in(v, slot, q->paragraph));
            const litryn_paragraph_stretch s = test_lacked_at(v, slot, q->paragraph, at);
            CHECK(s.start == q->start && s.length == q->length);
            ++lacked;
        }
    }
    CHECK(lacked == test_lacked_count(v, slot));
    for (size_t i = 0; i < v->paragraph_count; ++i)
        for (size_t k = 0; k < test_records_in(v, slot, i); ++k)
        {
            const litryn_hyphenation_candidate c = test_candidate_in(v, i, k);
            size_t in = 0;
            while (in < p->calls &&
                   (p->asked[in].paragraph != i || c.word_start < p->asked[in].start ||
                    c.word_start >= p->asked[in].start + p->asked[in].length))
                ++in;
            CHECK(in < p->calls && p->asked[in].available &&
                  c.word_start + c.word_length <= p->asked[in].start + p->asked[in].length &&
                  c.logical_boundary > c.word_start &&
                  c.logical_boundary < c.word_start + c.word_length);
        }
    return true;
}

/* Fills the candidates of a shaping that has none, and changes nothing else in it. */
static bool discover(setup *s, provider *p, litryn_hyphenation_report *r)
{
    uint64_t before = snapshot(s);
    litryn_hyphenation_request q = {.shaped = &s->shaped, .provider = provide, .provider_user = p};
    CHECK(test_fill_hyphens(&q, r, &s->tv));
    CHECK(r->work.filled.made == s->tv.rows->count && !r->work.filled.compared);
    CHECK(r->work.spans == p->calls && r->work.candidates == test_candidate_count(&s->tv) &&
          r->work.unavailable_spans == test_lacked_count(&s->tv, slot));
    for (size_t i = 0; i < s->tv.paragraph_count; ++i)
        CHECK(test_result_in(&s->tv, slot, i));
    CHECK(answers(&s->tv, p) && snapshot(s) == before);
    return true;
}

static uint64_t hash(uint64_t h, uint64_t v)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        h ^= (v >> (8 * i)) & 255;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t suite = UINT64_C(14695981039346656037);

/* All that a discovery asked, found and did. */
static uint64_t fingerprint(const litryn_typesetting_view *v, const provider *p,
                            const litryn_hyphenation_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
#define H(x) h = hash(h, (uint64_t)(x))
    H(p->calls);
    H(test_candidate_count(v));
    for (size_t i = 0; i < p->calls && i < 32; ++i)
    {
        const question *q = &p->asked[i];
        H(q->paragraph);
        H(q->start);
        H(q->length);
        for (size_t k = 0; q->language[k]; ++k)
            H((unsigned char)q->language[k]);
        H(q->first_scalar);
        H(q->scalar_count);
        H(q->first_grapheme);
        H(q->grapheme_count);
        H(q->available);
    }
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        H(test_records_in(v, slot, i));
        for (size_t k = 0; k < test_records_in(v, slot, i); ++k)
        {
            const litryn_hyphenation_candidate c = test_candidate_in(v, i, k);
            H(c.word_start);
            H(c.word_length);
            H(c.logical_boundary);
        }
        H(test_lacked_in(v, slot, i));
        for (size_t k = 0; k < test_lacked_in(v, slot, i); ++k)
        {
            const litryn_paragraph_stretch s = test_lacked_at(v, slot, i, k);
            H(s.start);
            H(s.length);
        }
    }
    H(w->filled.made);
    H(w->spans);
    H(w->hard_breaks);
    H(w->graphemes);
    H(w->language_comparisons);
    H(w->provider_calls);
    H(w->unavailable_spans);
    H(w->emissions);
    H(w->candidates);
    H(w->base_duplicates);
    H(w->validation_failures);
    H(w->peak_emissions);
    H(w->egc_lookup_steps);
    H(w->base_breaks_advanced);
#undef H
    return h;
}

static void finish_case(const setup *s, const provider *p, const litryn_hyphenation_report *r)
{
    suite = hash(suite, fingerprint(&s->tv, p, &r->work));
}

static bool spans(void)
{
    const char *cases[] = {"inter\\strong{nation}al",
                           "inter\\format(font-family: \"Other\"){nation}al",
                           "inter\\format(language: \"EN-us\"){nation}al",
                           "inter\\format{nation}al", "inter\\format(font-size: 2em){nation}al"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
        {
            setup s = {0};
            backend b = {0};
            CHECK(prepare(&s, cases[i], mode, &b, LITRYN_TYPESETTING_AUTO));
            if (i == 0 || i == 1 || i == 4)
                CHECK(s.tv.run_count >= 3);
            if (i == 2)
            {
                litryn_typography_context a;
                litryn_typography_context z;
                CHECK(litryn_typography_get_context(
                          s.typography,
                          litryn_text_item_get(&s.text, litryn_typesetting_scalar_at(&s.tv, 0).item)
                              .context,
                          &a) == LITRYN_OK);
                CHECK(litryn_typography_get_context(
                          s.typography,
                          litryn_text_item_get(&s.text, litryn_typesetting_scalar_at(&s.tv, 5).item)
                              .context,
                          &z) == LITRYN_OK);
                /* Equal languages written apart are one string of the store. */
                CHECK(a.values->language.offset == z.values->language.offset);
            }
            provider p = {.values = {{0, 0, 13, 5}, {0, 0, 13, 8}}, .count = 2};
            litryn_hyphenation_report r;
            CHECK(discover(&s, &p, &r));
            CHECK(p.calls == 1 && r.work.spans == 1 && p.asked[0].length == 13 &&
                  test_candidate_count(&s.tv) == 2);
            CHECK(strcmp(p.asked[0].language, "en-us") == 0 &&
                  test_candidate_at(&s.tv, 0).word_length == 13 &&
                  test_candidate_at(&s.tv, 1).logical_boundary == 8);
            finish_case(&s, &p, &r);
            cleanup(&s);
        }
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "ab\\format(language: \"DE\"){cd}ef\\newline()gh\n\nij", 0, &b,
                  LITRYN_TYPESETTING_AUTO));
    provider p = {.mode = 1};
    litryn_hyphenation_report r;
    CHECK(discover(&s, &p, &r));
    CHECK(p.calls == 5 && r.work.spans == 5 && test_candidate_count(&s.tv) == 5 &&
          r.work.hard_breaks == 1 && r.work.filled.made == 2);
    CHECK(strcmp(p.asked[0].language, "en-us") == 0 && strcmp(p.asked[1].language, "de") == 0 &&
          strcmp(p.asked[2].language, "en-us") == 0);
    CHECK(p.asked[3].start == 7 && p.asked[4].paragraph == 1);
    finish_case(&s, &p, &r);
    cleanup(&s);
    const char *empty[] = {"", "\\strong{ }", "\\newline()\\newline()"};
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(prepare(&s, empty[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        p = (provider){.mode = 1};
        CHECK(discover(&s, &p, &r));
        CHECK(p.calls == 0 && r.work.spans == 0 && test_candidate_count(&s.tv) == 0);
        finish_case(&s, &p, &r);
        cleanup(&s);
    }
    CHECK(prepare(&s, "ab\\format(language: \"zz\"){cd}ef", 0, &b, LITRYN_TYPESETTING_AUTO));
    p = (provider){.mode = 1};
    CHECK(discover(&s, &p, &r));
    CHECK(r.work.spans == 3 && !p.asked[1].available && test_candidate_count(&s.tv) == 2 &&
          r.work.unavailable_spans == 1);
    CHECK(test_lacked_in(&s.tv, slot, 0) == 1 && test_lacked_at(&s.tv, slot, 0, 0).start == 2 &&
          test_lacked_at(&s.tv, slot, 0, 0).length == 2);
    finish_case(&s, &p, &r);
    cleanup(&s);
    /* The mark belongs to its base's cluster. The soft hyphen takes the face on its
     * left but retains its own language. */
    CHECK(prepare(&s, "e\\format(language: \"de\"){\xcc\x81\xc2\xad}x", 0, &b,
                  LITRYN_TYPESETTING_AUTO));
    p = (provider){0};
    CHECK(discover(&s, &p, &r));
    CHECK(p.calls == 3 && p.asked[0].length == 3 && p.asked[1].length == 2 &&
          p.asked[2].length == 1 && !strcmp(p.asked[0].language, "en-us") &&
          !strcmp(p.asked[1].language, "de") && !strcmp(p.asked[2].language, "en-us"));
    finish_case(&s, &p, &r);
    cleanup(&s);
    CHECK(prepare(&s, "abcd", 0, &b, LITRYN_TYPESETTING_AUTO));
    p = (provider){0};
    CHECK(discover(&s, &p, &r));
    CHECK(r.work.spans == 1 && p.asked[0].available && !test_candidate_count(&s.tv));
    finish_case(&s, &p, &r);
    cleanup(&s);
    return true;
}

static bool collisions_and_unicode(void)
{
    const char *texts[] = {"ab­cdef", "ab cd", "אבגדה", "éabc", "a👩‍👩‍👧‍👦bc"};
    const emission values[][2] = {{{0, 0, 8, 4}, {0, 0, 8, 5}},
                                  {{0, 0, 5, 3}, {0, 0, 5, 4}},
                                  {{0, 0, 10, 2}, {0, 0, 10, 6}},
                                  {{0, 0, 6, 3}, {0, 0, 6, 4}},
                                  {{0, 0, 28, 1}, {0, 0, 28, 26}}};
    for (size_t i = 0; i < 5; ++i)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        provider p = {.count = 2};
        memcpy(p.values, values[i], sizeof(values[i]));
        litryn_hyphenation_report r;
        CHECK(discover(&s, &p, &r));
        CHECK(r.work.spans == 1 && p.calls == 1);
        if (i < 2)
            CHECK(r.work.base_duplicates == 1 && test_candidate_count(&s.tv) == 1 &&
                  test_candidate_at(&s.tv, 0).logical_boundary == values[i][1].boundary);
        if (i == 2)
            CHECK(test_candidate_count(&s.tv) == 2 &&
                  test_candidate_at(&s.tv, 0).logical_boundary == 2 &&
                  test_candidate_at(&s.tv, 1).logical_boundary == 6);
        if (i == 3)
            CHECK(test_candidate_count(&s.tv) == 2);
        finish_case(&s, &p, &r);
        cleanup(&s);
    }
    /* Several nonoverlapping words, preserving each whole-word identity. */
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "abcd efgh", 0, &b, LITRYN_TYPESETTING_AUTO));
    provider p = {.values = {{0, 0, 4, 1}, {0, 0, 4, 2}, {0, 5, 4, 6}, {0, 5, 4, 7}}, .count = 4};
    litryn_hyphenation_report r;
    CHECK(discover(&s, &p, &r));
    CHECK(test_candidate_count(&s.tv) == 4 && test_candidate_at(&s.tv, 2).word_start == 5);
    finish_case(&s, &p, &r);
    cleanup(&s);
    return true;
}

/* \\nobreak text takes no hyphen inside it: a candidate between two of its graphemes is dropped,
 * so a word may still break at either edge of the run (the provider here offers every grapheme
 * boundary). */
static bool nobreak_runs(void)
{
    static const struct
    {
        const char *text;
        size_t count, boundaries[4];
    } cases[] = {{"\\nobreak{abcd} efgh", 4, {4, 6, 7, 8}},
                 {"ab\\nobreak{cd}ef", 4, {1, 2, 4, 5}},
                 {"\\nobreak{ab}cd", 2, {2, 3}}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, cases[i].text, 0, &b, LITRYN_TYPESETTING_AUTO));
        provider p = {.mode = 1};
        litryn_hyphenation_report r;
        CHECK(discover(&s, &p, &r));
        CHECK(test_candidate_count(&s.tv) == cases[i].count);
        for (size_t c = 0; c < cases[i].count; ++c)
        {
            CHECK(test_candidate_at(&s.tv, c).logical_boundary == cases[i].boundaries[c]);
        }
        finish_case(&s, &p, &r);
        cleanup(&s);
    }
    puts("PASS \\nobreak text takes no automatic hyphen");
    return true;
}

/* Whether a fill that did not come to an end left the setup's shaping as `before` says, without
 * candidates. */
static bool unfilled(setup *s, uint64_t before)
{
    CHECK(litryn_typesetting_get(s->shaped.result, &s->tv) == LITRYN_OK);
    for (size_t i = 0; i < s->tv.paragraph_count; ++i)
        CHECK(!test_result_in(&s->tv, slot, i));
    CHECK(snapshot(s) == before);
    return true;
}

static bool invalid_output(void)
{
    struct bad
    {
        const char *text;
        emission a, b;
        size_t count;
        bool unavailable;
    } cases[] = {{"abcdef", {0, 0, 0, 1}, {0}, 1, false},
                 {"abcdef", {0, 0, SIZE_MAX, 1}, {0}, 1, false},
                 {"abcdef", {0, SIZE_MAX - 1, 5, 1}, {0}, 1, false},
                 {"abcdef", {0, 0, 7, 1}, {0}, 1, false},
                 {"abcdef", {0, 0, 6, 0}, {0}, 1, false},
                 {"abcdef", {0, 0, 6, 6}, {0}, 1, false},
                 {"abcdef", {0, 1, 3, 5}, {0}, 1, false},
                 {"abcdef", {0, 0, 6, 2}, {0, 0, 6, 2}, 2, false},
                 {"abcdef", {0, 0, 6, 3}, {0, 0, 6, 2}, 2, false},
                 {"abcdef", {0, 0, 4, 2}, {0, 3, 3, 4}, 2, false},
                 {"abcdef", {0, 0, 4, 2}, {0, 0, 5, 3}, 2, false},
                 {"abcdef", {0, 0, 6, 2}, {0}, 1, true},
                 {"ab cd", {0, 0, 5, 3}, {0}, 1, true},  /* suppressed emissions still count */
                 {"éabc", {0, 0, 6, 1}, {0}, 1, false},  /* scalar boundary, inside EGC */
                 {"éabc", {0, 0, 6, 2}, {0}, 1, false},  /* mid UTF-8 */
                 {"éabc", {0, 1, 5, 4}, {0}, 1, false},  /* word start inside EGC */
                 {"éabc", {0, 2, 4, 4}, {0}, 1, false},  /* word start mid scalar */
                 {"abécd", {0, 0, 3, 1}, {0}, 1, false}, /* word end inside EGC */
                 {"abécd", {0, 0, 4, 1}, {0}, 1, false}, /* word end mid scalar */
                 {"a👩‍👩‍👧‍👦bc", {0, 0, 28, 5}, {0}, 1, false},
                 {"ab\\newline()cd", {0, 0, 5, 1}, {0}, 1, false},
                 {"ab\\format(language: \"de\"){cd}", {0, 0, 4, 1}, {0}, 1, false},
                 {"ab\\format(language: \"de\"){cd}", {1, 1, 3, 3}, {0}, 1, false},
                 {"ab\n\ncd", {0, 0, 4, 1}, {0}, 1, false}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        setup s = {0};
        backend b = {0};
        test_allocator_state a = {0};
        CHECK(create(&s.f, cases[i].text, 0) && resolve(&s.f, &s.typography) &&
              finish(&s, test_allocator_make(&a), &b, LITRYN_TYPESETTING_AUTO));
        const uint64_t before = snapshot(&s);
        const size_t live = a.live_count;
        provider p = {.values = {cases[i].a, cases[i].b},
                      .count = cases[i].count,
                      .unavailable = cases[i].unavailable};
        litryn_hyphenation_request q = {
            .shaped = &s.shaped, .provider = provide, .provider_user = &p};
        litryn_hyphenation_report r;
        CHECK(litryn_hyphenation_fill(&q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_HYPHENATION_INVALID_PROVIDER_OUTPUT &&
              r.work.validation_failures == 1);
        /* A refusal reports the completed spans and any candidates already staged, and makes no
         * result. */
        CHECK(!r.work.filled.made && r.work.spans == cases[i].a.call &&
              r.work.candidates ==
                  cases[i].count - 1 + (cases[i].unavailable && !r.work.base_duplicates ? 1u : 0u));
        const emission *bad = cases[i].count == 2 ? &cases[i].b : &cases[i].a;
        CHECK(r.paragraph == 0 && r.word_start == bad->start && r.word_length == bad->length &&
              r.logical_boundary == bad->boundary);
        CHECK(unfilled(&s, before) && a.live_count == live && !a.metadata_error);
        /* A provider can fail even after it submitted an invalid word. Its
         * operational failure must still preserve the caller's report. */
        p.calls = 0;
        p.failure = 2;
        unsigned char previous[sizeof r];
        memcpy(previous, &r, sizeof r);
        CHECK(litryn_hyphenation_fill(&q, &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(previous, &r, sizeof r) && unfilled(&s, before) && a.live_count == live &&
              !a.metadata_error);
        cleanup(&s);
        CHECK(!a.live_count && !a.metadata_error);
    }
    return true;
}

static uint64_t bytes(uint64_t h, const void *data, size_t length)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < length; ++i)
        h = hash(h, p[i]);
    return h;
}

/* What a discovery reads and must leave: the text, its shaping and its line breaks. */
static uint64_t snapshot(const setup *s)
{
    uint64_t h = test_results_digest(&s->tv, LITRYN_PARAGRAPH_BREAKS);
    for (size_t i = 0; i < s->text.utf8_length; ++i)
        h = hash(h, *text_at(&s->text, i));
    for (unsigned kind = LITRYN_TYPESETTING_SCALARS; kind <= LITRYN_TYPESETTING_GRAPHEMES; ++kind)
        for (size_t at = 0; at < shaping_count(&s->tv, kind);)
        {
            size_t length;
            const void *records = shaping_row_records(&s->tv, kind, at, &at, &length);
            h = bytes(h, records, length);
        }
    for (size_t i = 0; i < s->tv.run_count; ++i)
    {
        const litryn_typesetting_run_view run = litryn_typesetting_run_at(&s->tv, i);
        h = bytes(h, run.record, sizeof(*run.record));
    }
    return h;
}

/* A checked fill on a shaping of its own of the setup's text, failing with `answer`: at its
 * allocation `attempt` (0: none), or through what `failing` does (NULL: no provider). It leaves the
 * shaping, the report and what is allocated as they were, and the next one asks, finds and does
 * what `expected` says. Where the check fails it leaves the report, but the shaping *filled, with
 * the candidates of the setup's. False where the fill makes no such allocation. */
static bool fill_fails(const setup *s, provider *failing, size_t attempt, litryn_result answer,
                       uint64_t expected, bool *filled)
{
    setup own = *s;
    backend b = {0};
    test_allocator_state a = {0};
    CHECK(shape_text(&own, test_allocator_make(&a), &b, LITRYN_TYPESETTING_AUTO));
    const uint64_t before = snapshot(&own);
    const size_t live = a.live_count;
    const size_t size = a.live_bytes;
    const backend shaped = b;
    bool verified = false;
    const litryn_hyphenation_request q = {.shaped = &own.shaped,
                                          .provider = failing ? provide : NULL,
                                          .provider_user = failing,
                                          .verified = &verified};
    litryn_hyphenation_report r;
    memset(&r, 0x5a, sizeof(r));
    unsigned char sentinel[sizeof(r)];
    memcpy(sentinel, &r, sizeof(r));
    a.fail_on_attempt = attempt ? a.attempts + attempt : 0;
    const litryn_result status = litryn_hyphenation_fill(&q, &r);
    a.fail_on_attempt = 0;
    CHECK(litryn_typesetting_get(own.shaped.result, &own.tv) == LITRYN_OK);
    *filled = test_result_in(&own.tv, slot, 0) != NULL;
    CHECK(status == LITRYN_OK ? *filled && verified
                              : status == answer && !memcmp(&r, sentinel, sizeof(r)));
    if (*filled)
    {
        CHECK(test_results_equal(&own.tv, &s->tv, slot) && snapshot(&own) == before);
    }
    else
    {
        CHECK(a.live_count == live && a.live_bytes == size && !a.metadata_error);
        CHECK(unfilled(&own, before));
        provider p = {.mode = 1};
        CHECK(discover(&own, &p, &r) && fingerprint(&own.tv, &p, &r.work) == expected);
    }
    CHECK(b.fonts == shaped.fonts && b.shapes == shaped.shapes);
    litryn_typesetting_destroy(own.shaped.result);
    CHECK(!a.live_count && !a.metadata_error);
    return status != LITRYN_OK;
}

/* The text's source and syntax are gone before the first discovery. */
static bool failures(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "inter\\strong{nation}al\\newline()abcdefghijk", 2, &b,
                  LITRYN_TYPESETTING_AUTO));
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    provider p = {.mode = 1};
    litryn_hyphenation_report r;
    CHECK(discover(&s, &p, &r));
    const uint64_t expected = fingerprint(&s.tv, &p, &r.work);
    size_t attempts[2] = {0}; /* Of the fill, of its check. */
    bool filled = false;
    for (bool failed = true; failed; attempts[filled] += failed)
    {
        provider failing = {.mode = 1, .ignore_emit_error = true};
        failed = fill_fails(&s, &failing, attempts[0] + attempts[1] + 1, LITRYN_ERROR_OUT_OF_MEMORY,
                            expected, &filled);
    }
    CHECK(attempts[0] != 0 && attempts[1] != 0);
    for (unsigned failure = 1; failure <= 2; ++failure)
    {
        provider failing = {.mode = 1, .failure = failure};
        CHECK(fill_fails(&s, &failing, 0, LITRYN_ERROR_OUT_OF_MEMORY, expected, &filled) &&
              !filled);
    }
    CHECK(fill_fails(&s, NULL, 0, LITRYN_ERROR_INVALID_ARGUMENT, expected, &filled) && !filled);
    /* An empty word, given to the check alone. */
    provider failing = {.values = {{.call = p.calls}}, .count = 1, .mode = 1};
    CHECK(fill_fails(&s, &failing, 0, LITRYN_ERROR_INVALID_ARGUMENT, expected, &filled) && filled);
    printf("hyphenation allocation attempts=%zu, %zu of the check; all failures/retries clean\n",
           attempts[0], attempts[1]);
    cleanup(&s);
    return true;
}

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    uint64_t expected = 0;
    size_t attempts = 0;
    size_t calls = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        const char *target = "inter\\strong{nation}al\\newline()אבגדה";
        memcpy(text + used, target, strlen(target));
        used += strlen(target);
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "\n\nother", 7);
            used += 7;
        }
        text[used] = 0;
        setup s = {0};
        CHECK(create(&s.f, text, 0));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = unrelated[n]};
        tq.path = &path;
        tq.path_length = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        backend b = {0};
        test_allocator_state a = {0};
        CHECK(finish(&s, test_allocator_make(&a), &b, LITRYN_TYPESETTING_AUTO));
        const size_t before = a.attempts;
        provider p = {.mode = 1};
        litryn_hyphenation_report r;
        CHECK(discover(&s, &p, &r));
        const size_t allocations = a.attempts - before;
        uint64_t h = fingerprint(&s.tv, &p, &r.work);
        if (!n)
        {
            expected = h;
            attempts = allocations;
            calls = p.calls;
        }
        CHECK(h == expected && attempts == allocations && calls == p.calls);
        printf(
            "hyphenation unrelated=%zu fingerprint=%016llx allocations=%zu provider=%zu EGCs=%zu\n",
            unrelated[n], (unsigned long long)h, allocations, p.calls, r.work.graphemes);
        cleanup(&s);
        CHECK(!a.live_count && !a.metadata_error);
    }
    for (size_t length = 128; length <= 8192; length *= 8)
    {
        char text[8193];
        memset(text, 'a', length);
        text[length] = 0;
        for (unsigned mode = 1; mode <= 3; ++mode)
        {
            if (mode == 3)
                for (size_t i = 3; i < length - 1; i += 4)
                    text[i] = ' ';
            setup s = {0};
            backend b = {.each = true};
            CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
            provider p = {.mode = mode == 3 ? 1 : mode};
            litryn_hyphenation_report r;
            CHECK(discover(&s, &p, &r));
            /* The one language, asked for once in each shaping row. */
            litryn_typesetting_reader reader =
                litryn_typesetting_read(&s.tv, LITRYN_TYPESETTING_GRAPHEMES);
            size_t rows = 0;
            for (size_t i = 0; i < length; ++rows)
            {
                i = litryn_typesetting_reader_piece(&reader, i)->end[reader.kind];
            }
            CHECK(rows == s.tv.rows->count && r.work.spans == rows && p.calls == rows &&
                  r.work.graphemes == length && !r.work.language_comparisons);
            CHECK(mode == 3 ? length < 2048 || rows > 1 : rows == 1);
            CHECK(test_candidate_count(&s.tv) ==
                  (mode == 2 ? length / 4 * 3 : length - rows - r.work.base_duplicates));
            if (mode == 3)
                CHECK(r.work.base_duplicates == length / 4 - rows &&
                      r.work.base_breaks_advanced == length / 4 - rows);
            /* Each character here is one byte and one grapheme. At most
             * two record probes at each word edge and the break itself.
             * The no-break rule reads the neighbours of that same break. */
            CHECK(r.work.base_breaks_advanced <= test_break_count(&s.tv) &&
                  r.work.egc_lookup_steps <= 6 * r.work.emissions);
            printf(
                "hyphenation long EGCs=%zu mode=%u emissions=%zu lookups=%zu fingerprint=%016llx\n",
                length, mode, r.work.emissions, r.work.egc_lookup_steps,
                (unsigned long long)fingerprint(&s.tv, &p, &r.work));
            finish_case(&s, &p, &r);
            cleanup(&s);
        }
    }
    return true;
}

static bool document_defaults(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s,
                      "ab\\format(language: DE){cd}ef\\newline()gh\n\nij\n\n"
                      "\\style(basic, language: \"EN-GB\")\n\\document(style: basic)",
                      mode, &b, LITRYN_TYPESETTING_AUTO));
        provider p = {.mode = 1};
        litryn_hyphenation_report r;
        CHECK(discover(&s, &p, &r));
        CHECK(p.calls == 5 && r.work.spans == 5 && r.work.filled.made == 2 &&
              r.work.hard_breaks == 1);
        for (size_t i = 0; i < 5; ++i)
            CHECK(strcmp(p.asked[i].language, i == 1 ? "de" : "en-gb") == 0);
        finish_case(&s, &p, &r);
        cleanup(&s);
    }
    puts("PASS: hyphenation document defaults (canonical, reusable, fragmented)");
    return true;
}

static bool realized_language(void)
{
    litryn_content_builder *builder = NULL;
    litryn_content_value *value = NULL;
    litryn_content_outcome outcome;
    litryn_content_handle a;
    litryn_content_handle b;
    litryn_content_handle c;
    litryn_content_handle root;
    CHECK(litryn_content_builder_create(litryn_allocator_system(),
                                        (litryn_content_limits){1000000, 100, 100, 10000, 100},
                                        (litryn_content_generator){0}, &builder) == LITRYN_OK);
    CHECK(litryn_content_text(builder, (const unsigned char *)"alpha ", 6, &outcome, &a) ==
          LITRYN_OK);
    CHECK(litryn_content_text(builder, (const unsigned char *)"beta", 4, &outcome, &b) ==
          LITRYN_OK);
    const litryn_content_property language = {.kind = LITRYN_PRESENTATION_LANGUAGE,
                                              .as.text = {(const unsigned char *)"DE", 2}};
    CHECK(litryn_content_presentation(builder, LITRYN_CONTENT_STYLE, b, &language, 1, &outcome,
                                      &b) == LITRYN_OK);
    CHECK(litryn_content_text(builder, (const unsigned char *)" gamma\n\ndelta", 13, &outcome,
                              &c) == LITRYN_OK);
    const litryn_content_handle parts[] = {a, b, c};
    CHECK(litryn_content_sequence(builder, parts, 3, &outcome, &root) == LITRYN_OK &&
          litryn_content_finish(builder, root, &outcome, &value) == LITRYN_OK);
    litryn_content_builder_destroy(builder);
    litryn_content_realize_request q = realization_request(value);
    litryn_content_realize_report realized;
    CHECK(litryn_content_realize(litryn_allocator_system(), &q, &realized) == LITRYN_OK &&
          realized.outcome == LITRYN_CONTENT_REALIZED &&
          realization_text(realized.result, "alpha beta gamma", "delta"));
    backend bstate = {0};
    litryn_typesetting_request shape_request = {
        .itemization = litryn_content_realization_items(realized.result),
        .resolve_font = font,
        .font_user = &bstate,
        .shape = shape,
        .shape_user = &bstate};
    litryn_typesetting_report shaped;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &shape_request, &shaped) ==
              LITRYN_OK &&
          shaped.outcome == LITRYN_TYPESETTING_SHAPED);
    litryn_typesetting_view view;
    CHECK(test_fill_breaks(&shaped, &view));
    provider p = {.mode = 1};
    litryn_hyphenation_request hq = {.shaped = &shaped, .provider = provide, .provider_user = &p};
    litryn_hyphenation_report report;
    CHECK(test_fill_hyphens(&hq, &report, &view));
    CHECK(p.calls == 4 && strcmp(p.asked[0].language, "en-us") == 0 &&
          strcmp(p.asked[1].language, "de") == 0 && strcmp(p.asked[2].language, "en-us") == 0 &&
          strcmp(p.asked[3].language, "en-us") == 0);
    litryn_typesetting_destroy(shaped.result);
    litryn_content_realization_destroy(realized.result);
    litryn_content_destroy(value);
    puts("PASS: generated realization normalized language reaches existing hyphenation provider "
         "across local contexts and paragraphs");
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
 * paragraphs. Its line breaks are filled. */
static bool shape_kept(const story *s, const litryn_typesetting_result *previous,
                       const litryn_edit_range *change, litryn_allocator allocator, backend *b,
                       litryn_typesetting_report *out, litryn_typesetting_view *view)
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
    return test_fill_breaks(out, view);
}

/* What a fill of a later shaping finds other than the fill of the earlier one did. */
enum
{
    NOTHING,      /* The keys are those it had. */
    ANOTHER_KEY,  /* One paragraph's key, with what the keys read beside its settings. */
    EVERY_KEY,    /* All of them, so. */
    TABLES,       /* The patterns that were lacking may be had. */
    WITHOUT_KEYS, /* As NOTHING, and as TABLES, for a provider whose answers have no key. */
    WITHOUT_KEYS_TABLES,
    OWN_SETTINGS, /* The key of a paragraph that the edit told of, by its own settings. */
    CHANGES
};

/* A shaping made of an earlier one has the candidates of the paragraphs it kept. Its fill discovers
 * those of the others, and again those of a kept paragraph whose key is another or that lacked
 * patterns once the tables are others, telling where they are other candidates; it reads the keys
 * only of paragraphs whose own may be other. What the shaping has then is what a discovery of its
 * own finds. */
static bool kept_discovery(void)
{
    static const char base[] = "international\n\nhyphen\\format(language: \"de\"){ation} test\n\n"
                               "third paragraph words\n\nfourth zz\\format(language: \"zz\"){none}";
    static const char *const edits[] = {
        ("international\n\nhyphen\\format(language: \"de\"){ation} test\n\nthird paraXgraph words"
         "\n\nfourth zz\\format(language: \"zz\"){none}"),
        ("internationalX\n\nhyphen\\format(language: \"de\"){ation} test\n\n"
         "third paragraph words\n\nfourth zz\\format(language: \"zz\"){none}"),
        ("international\n\nnew paragraph here\n\nhyphen\\format(language: \"de\"){ation} test"
         "\n\nthird paragraph words\n\nfourth zz\\format(language: \"zz\"){none}"),
        "international\n\nthird paragraph words\n\nfourth zz\\format(language: \"zz\"){none}",
        base, /* Told of its second paragraph, which is the same. */
    };
    static const litryn_edit_range changes[] = {
        {2, 3, 1}, {0, 1, 1}, {1, 1, 1}, {1, 2, 0}, {1, 2, 1}};
    CHECK(sizeof(changes) / sizeof(*changes) == sizeof(edits) / sizeof(*edits));
    const litryn_allocator system = litryn_allocator_system();
    size_t named = 0;
    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        for (unsigned other = NOTHING; other < CHANGES; ++other)
        {
            const bool keyed = other != WITHOUT_KEYS && other != WITHOUT_KEYS_TABLES;
            const bool tables = other == TABLES || other == WITHOUT_KEYS_TABLES;
            const bool shared = other == ANOTHER_KEY || other == EVERY_KEY;
            story before;
            story after;
            CHECK(story_open(&before, base) && story_open(&after, edits[e]));
            backend b = {0};
            litryn_typesetting_report kept;
            litryn_typesetting_view was;
            CHECK(shape_kept(&before, NULL, NULL, system, &b, &kept, &was));
            provider p = {.mode = 2, .key = 1};
            litryn_hyphenation_request q = {.shaped = &kept,
                                            .provider = provide,
                                            .provider_user = &p,
                                            .key = keyed ? policy_key : NULL};
            litryn_hyphenation_report r;
            CHECK(test_fill_hyphens(&q, &r, &was) && was.paragraph_count == 4 &&
                  p.key_reads == (keyed ? 4 : 0));
            const litryn_paragraph_result *held[4];
            for (size_t i = 0; i < 4; ++i)
            {
                held[i] = test_result_in(&was, slot, i);
                CHECK(test_lacked_in(&was, slot, i) == (i == 3));
            }

            litryn_typesetting_report patched;
            litryn_typesetting_view now;
            CHECK(shape_kept(&after, kept.result, &changes[e], system, &b, &patched, &now));
            /* Of another typography, one told of may have other records though it is kept. */
            CHECK(patched.work.kept_paragraphs != 0 && patched.told && patched.text_count == 1 &&
                  patched.record_count == 1);
            CHECK(edits[e] != base || patched.work.kept_paragraphs == 4);
            litryn_vector told;
            CHECK(litryn_vector_init(&told, system, sizeof(litryn_edit_range),
                                     _Alignof(litryn_edit_range)) == LITRYN_OK &&
                  litryn_vector_append(&told, patched.changes, patched.change_count) == LITRYN_OK);
            p.calls = p.key_reads = 0;
            p.key = other == EVERY_KEY ? 2 : 1;
            p.other_keyed =
                other == ANOTHER_KEY || (other == OWN_SETTINGS && changes[e].length != 0);
            p.other = other == OWN_SETTINGS ? changes[e].start : 0;
            p.arrived = tables;
            q.shaped = &patched;
            q.shared = shared;
            q.tables = tables;
            q.changes = &told;
            CHECK(test_fill_hyphens(&q, &r, &now));

            /* Exactly the paragraphs that have to be are made, and the kept ones among them that
             * have other candidates are told with the text's changes, the others not. */
            litryn_edit_walk walk = litryn_edit_walk_of(patched.changes, patched.change_count);
            litryn_edit_walk all = litryn_edit_walk_of(told.data, told.length);
            size_t made = 0;
            for (size_t i = 0; i < now.paragraph_count; ++i)
            {
                const size_t last = litryn_edit_walk_from(&walk, i);
                const size_t same = litryn_edit_walk_from(&all, i);
                const bool remade =
                    last != SIZE_MAX && (other == EVERY_KEY || (p.other_keyed && p.other == i) ||
                                         (tables && last == 3));
                made += remade || last == SIZE_MAX;
                CHECK(last == SIZE_MAX || (test_result_in(&now, slot, i) != held[last]) == remade);
                const bool others =
                    remade && !test_same_records(test_result_in(&now, slot, i), held[last]);
                CHECK(same == (others ? SIZE_MAX : last));
                named += others;
            }
            CHECK(r.work.filled.made == made);
            CHECK(p.key_reads == (!keyed   ? 0
                                  : shared ? now.paragraph_count
                                           : changes[e].length + (tables ? 1 : 0)));
            CHECK(r.work.filled.compared ==
                  (keyed    ? p.key_reads - (now.paragraph_count - patched.work.kept_paragraphs)
                   : tables ? 1
                            : 0));
            litryn_typesetting_destroy(kept.result);

            /* A discovery of its own, by the same provider, finds the same candidates. */
            litryn_typesetting_report full;
            litryn_typesetting_view cold;
            CHECK(shape_kept(&after, NULL, NULL, system, &b, &full, &cold));
            q.shaped = &full;
            q.changes = NULL;
            CHECK(test_fill_hyphens(&q, &r, &cold));
            CHECK(r.work.candidates == test_candidate_count(&now) &&
                  test_lacked_count(&now, slot) == (tables ? 0 : 1) &&
                  test_results_equal(&now, &cold, slot));
            /* So the check of a fill says, which has nothing left to make. */
            bool verified = false;
            q.shaped = &patched;
            q.verified = &verified;
            CHECK(test_fill_hyphens(&q, &r, &now) && !r.work.filled.made && verified);
            /* It finds a provider that answers otherwise under the same key and tables. */
            p.arrived = !p.arrived;
            CHECK(test_fill_hyphens(&q, &r, &now) && !r.work.filled.made && !verified &&
                  test_results_equal(&now, &cold, slot));
            litryn_vector_destroy(&told);
            litryn_typesetting_destroy(full.result);
            litryn_typesetting_destroy(patched.result);
            story_close(&before);
            story_close(&after);
        }
    }
    CHECK(named != 0);
    puts("PASS: a shaping has the candidates of the paragraphs it kept, equal to its own "
         "discovery");
    return true;
}

/* A kept paragraph's candidates are held, not copied: the result is the one the earlier shaping
 * has, read with the numbers of its new place and alive while any shaping holds it, and a fill
 * that fails holds none. */
static bool kept_results(void)
{
    static const char base[] = "international\n\nhyphen\\format(language: \"de\"){ation} test\n\n"
                               "third paragraph words\n\nfourth zz\\format(language: \"zz\"){none}";
    static const char edited[] =
        "international\n\nhyphen\\format(language: \"de\"){ation} test\n\n"
        "third paraXgraph words\n\nfourth zz\\format(language: \"zz\"){none}";
    story before;
    story after;
    CHECK(story_open(&before, base) && story_open(&after, edited));
    backend b = {0};
    test_allocator_state a = {0};
    const litryn_allocator allocator = test_allocator_make(&a);
    litryn_typesetting_report kept;
    litryn_typesetting_view was;
    CHECK(shape_kept(&before, NULL, NULL, allocator, &b, &kept, &was));
    provider p = {.mode = 2, .key = 1};
    litryn_hyphenation_request q = {
        .shaped = &kept, .provider = provide, .provider_user = &p, .key = policy_key};
    litryn_hyphenation_report r;
    CHECK(test_fill_hyphens(&q, &r, &was) && was.paragraph_count == 4);
    CHECK(test_lacking(&was, slot, 0) == 3 && test_lacking(&was, slot, 4) == SIZE_MAX);
    /* The records as the earlier shaping numbers them, before it goes. */
    litryn_hyphenation_candidate old[64];
    const size_t old_count = test_candidate_count(&was);
    CHECK(old_count != 0 && old_count <= 64);
    for (size_t i = 0; i < old_count; ++i)
        old[i] = test_candidate_at(&was, i);
    CHECK(test_lacked_in(&was, slot, 3) == 1);
    const litryn_paragraph_stretch lacked = test_lacked_at(&was, slot, 3, 0);
    const litryn_paragraph_result *held[4];
    size_t starts[4];
    size_t firsts[5];
    for (size_t i = 0; i < 4; ++i)
    {
        held[i] = test_result_in(&was, slot, i);
        starts[i] = litryn_typesetting_paragraph_at(&was, i).logical_start;
        firsts[i] = test_records_before(&was, slot, i);
    }
    firsts[4] = old_count;
    litryn_typesetting_report patched;
    litryn_typesetting_view now;
    CHECK(shape_kept(&after, kept.result, NULL, allocator, &b, &patched, &now) &&
          patched.change_count == 1 && patched.changes[0].start == 2 &&
          patched.changes[0].end == 3 && patched.changes[0].length == 1 && patched.was == 4);
    q.shaped = &patched;

    /* Every allocation failing in turn leaves what is allocated, the report and both shapings as
     * they were, each result held as often. */
    const size_t live = a.live_count;
    const size_t size = a.live_bytes;
    const uint64_t before_fill[2] = {test_results_holding(&was, slot),
                                     test_results_holding(&now, slot)};
    litryn_hyphenation_report sentinel;
    memset(&sentinel, 0x5a, sizeof sentinel);
    size_t failed = 0;
    for (;; ++failed)
    {
        memcpy(&r, &sentinel, sizeof r);
        p.calls = 0;
        a.fail_on_attempt = a.attempts + failed + 1;
        const litryn_result status = litryn_hyphenation_fill(&q, &r);
        CHECK(litryn_typesetting_get(patched.result, &now) == LITRYN_OK);
        if (status == LITRYN_OK)
            break;
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && memcmp(&r, &sentinel, sizeof r) == 0);
        CHECK(a.live_count == live && a.live_bytes == size && !a.metadata_error);
        CHECK(test_results_holding(&was, slot) == before_fill[0] &&
              test_results_holding(&now, slot) == before_fill[1]);
    }
    a.fail_on_attempt = 0;
    CHECK(failed != 0 && r.outcome == LITRYN_HYPHENATION_READY && r.work.filled.made == 1 &&
          now.paragraph_count == 4);
    /* The provider was asked for the edited paragraph alone, whose result is new; every other is
     * the earlier one. */
    CHECK(p.calls == r.work.spans && p.calls != 0);
    for (size_t i = 0; i < p.calls; ++i)
        CHECK(p.asked[i].paragraph == 2);
    CHECK(test_result_in(&was, slot, 2) == held[2] && test_result_in(&now, slot, 2) != held[2]);
    for (size_t i = 0; i < 4; ++i)
        CHECK(i == 2 || test_result_in(&now, slot, i) == held[i]);
    CHECK(test_lacking(&now, slot, 0) == 3 && test_lacking(&now, slot, 4) == SIZE_MAX);
    /* The earlier shaping gone, the kept results live on in the later one, read where it has their
     * paragraphs: the one after the edit a byte on, its candidates renumbered by what the edited
     * paragraph gained. */
    litryn_typesetting_destroy(kept.result);
    const size_t added = test_records_in(&now, slot, 2) - (firsts[3] - firsts[2]);
    for (size_t pi = 0; pi < 4; ++pi)
    {
        if (pi == 2)
            continue;
        const size_t moved = pi < 2 ? 0 : 1;
        const size_t first = test_records_before(&now, slot, pi);
        const size_t own = test_records_in(&now, slot, pi);
        CHECK(litryn_typesetting_paragraph_at(&now, pi).logical_start == starts[pi] + moved &&
              first == firsts[pi] + (pi < 2 ? 0 : added) && own == firsts[pi + 1] - firsts[pi]);
        for (size_t k = 0; k < own; ++k)
        {
            const litryn_hyphenation_candidate x = old[firsts[pi] + k];
            const litryn_hyphenation_candidate y = test_candidate_in(&now, pi, k);
            CHECK(test_candidate_at(&now, first + k).logical_boundary == y.logical_boundary &&
                  y.word_start == x.word_start + moved &&
                  y.logical_boundary == x.logical_boundary + moved &&
                  y.word_length == x.word_length);
        }
    }
    CHECK(test_lacked_in(&now, slot, 3) == 1 &&
          test_lacked_at(&now, slot, 3, 0).start == lacked.start + 1 &&
          test_lacked_at(&now, slot, 3, 0).length == lacked.length);
    /* Equal to a discovery of its own, by value: none of its results is the kept one's. */
    litryn_typesetting_report full;
    litryn_typesetting_view fresh;
    CHECK(shape_kept(&after, NULL, NULL, litryn_allocator_system(), &b, &full, &fresh));
    q.shaped = &full;
    CHECK(test_fill_hyphens(&q, &r, &fresh) && test_results_equal(&now, &fresh, slot));
    for (size_t i = 0; i < 4; ++i)
        CHECK(test_result_in(&fresh, slot, i) != test_result_in(&now, slot, i));
    /* A jump finds its paragraph from any other. */
    for (size_t i = test_candidate_count(&now); i-- > 0;)
    {
        const test_record_place at = test_record_find(&fresh, slot, i);
        const size_t from = (i * 3) % 4;
        CHECK(test_records_in(&now, slot, from) == test_records_in(&fresh, slot, from));
        const litryn_hyphenation_candidate y = test_candidate_in(&now, at.paragraph, at.index);
        const litryn_hyphenation_candidate z = test_candidate_at(&fresh, i);
        CHECK(y.word_start == z.word_start && y.word_length == z.word_length &&
              y.logical_boundary == z.logical_boundary);
    }
    litryn_typesetting_destroy(full.result);
    litryn_typesetting_destroy(patched.result);
    CHECK(a.live_count == 0 && !a.metadata_error);
    story_close(&before);
    story_close(&after);
    puts("PASS: a shaping holds a kept paragraph's candidates, read at its new place");
    return true;
}

static litryn_u32 letter_at(const litryn_typesetting_view *t, size_t grapheme)
{
    const litryn_typesetting_grapheme g = litryn_typesetting_grapheme_at(t, grapheme);
    const litryn_u32 c = litryn_typesetting_scalar_at(t, g.first_scalar).value;
    return g.hard_break                                                        ? 0
           : (c >= 'a' && c <= 'z') || c == 0xad || (c >= 0x5d0 && c <= 0x5ea) ? c
                                                                               : 0;
}

/* Every place in each word of four letters or more, a soft hyphen one of them. */
static litryn_result provide_words(void *user, const litryn_hyphenation_provider_request *q,
                                   litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    ++*(size_t *)user;
    *available = !(q->language_length == 2 && memcmp(q->language, "zz", 2) == 0);
    const size_t end = q->first_grapheme + q->grapheme_count;
    size_t z;
    for (size_t g = q->first_grapheme; *available && g < end; g = z + 1)
    {
        for (z = g; z < end && letter_at(q->typesetting, z); ++z)
        {
        }
        for (size_t k = g + 1; z - g > 3 && k < z; ++k)
        {
            const size_t start = litryn_typesetting_grapheme_at(q->typesetting, g).logical_start;
            const litryn_typesetting_grapheme last =
                litryn_typesetting_grapheme_at(q->typesetting, z - 1);
            const litryn_result status =
                emit(sink, start, last.logical_start + last.logical_length - start,
                     litryn_typesetting_grapheme_at(q->typesetting, k).logical_start);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
    }
    return LITRYN_OK;
}

/* The language of a grapheme's text, and the group of \nobreak it is in. */
static bool grapheme_language(const litryn_text_itemization_view *text,
                              const litryn_typesetting_view *t, size_t grapheme,
                              litryn_typography_text *language, size_t *context)
{
    const litryn_typesetting_grapheme g = litryn_typesetting_grapheme_at(t, grapheme);
    *context =
        litryn_text_item_get(text, litryn_typesetting_scalar_at(t, g.first_scalar).item).context;
    const litryn_typography_context *c = litryn_text_context_at(text, *context);
    CHECK(c);
    *language = c->values->language;
    return true;
}

/* Each language's text in a paragraph gives the points its whole text does. */
static bool found_in_whole_text(const litryn_text_itemization_view *text,
                                const litryn_typesetting_view *t)
{
    litryn_typography_cursor near = {0};
    for (size_t pi = 0; pi < t->paragraph_count; ++pi)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(t, pi);
        const size_t end = p.first_grapheme + p.grapheme_count;
        litryn_row_records candidates = litryn_hyphenation_from(t, pi, p.logical_start);
        litryn_hyphenation_candidate c;
        size_t z;
        for (size_t g = p.first_grapheme; g < end; g = z)
        {
            z = g + 1;
            if (!letter_at(t, g))
            {
                continue;
            }
            litryn_typography_text language;
            litryn_typography_text other;
            size_t context;
            const char *tag;
            CHECK(grapheme_language(text, t, g, &language, &context));
            CHECK(litryn_typography_get_text(text->typography, language, &tag) == LITRYN_OK);
            for (; z < end && letter_at(t, z); ++z)
            {
                CHECK(grapheme_language(text, t, z, &other, &context));
                if (other.offset != language.offset)
                {
                    break;
                }
            }
            const litryn_typesetting_grapheme first = litryn_typesetting_grapheme_at(t, g);
            const litryn_typesetting_grapheme last = litryn_typesetting_grapheme_at(t, z - 1);
            const bool none = z - g < 4 || (language.length == 2 && memcmp(tag, "zz", 2) == 0);
            for (size_t k = g + 1; !none && k < z; ++k)
            {
                const size_t at = litryn_typesetting_grapheme_at(t, k).logical_start;
                size_t before;
                size_t after;
                litryn_linebreak_opportunity o;
                CHECK(grapheme_language(text, t, k - 1, &other, &before) &&
                      grapheme_language(text, t, k, &other, &after));
                if (litryn_linebreak_at(t, pi, at, &o) ||
                    litryn_typography_nobreak_joins(text->typography, &near, before, after))
                {
                    continue;
                }
                CHECK(litryn_hyphenation_next(&candidates, &c) &&
                      c.word_start == first.logical_start &&
                      c.word_length ==
                          last.logical_start + last.logical_length - first.logical_start &&
                      c.logical_boundary == at);
            }
        }
        CHECK(!litryn_hyphenation_next(&candidates, &c));
    }
    return true;
}

/* A long paragraph is discovered by the rows of its shaping, and gives what its whole text does. An
 * edit discovers again the rows it is in alone, however long the paragraph is. */
static bool long_paragraphs(void)
{
    static const char *const words[] = {"hyphenation",    "of",
                                        "words",          "soft\u00adhyphen",
                                        "\1styled",       "\2donau dampf",
                                        "\3unknown",      "\4never apart",
                                        "in\5side\6ways", "שלוםעולם",
                                        "漢字",           "1234",
                                        "a\nbefore",      "|"};
    static word_text text;
    story styles;
    CHECK(story_open(&styles, "one\\emph{two}\\format(language: \"de\"){three}"
                              "\\format(language: \"zz\"){four}\\nobreak{five}"
                              "\\nobreak{six}seven") &&
          litryn_typography_fragment_count(styles.typography) == 7);
    text.source = styles.f.source;
    text.typography = styles.typography;
    text.words = words;
    text.kinds = sizeof(words) / sizeof(*words);
    size_t most = 0;
    for (unsigned round = 0; round < 12; ++round)
    {
        text.seed = 113 + round;
        CHECK(word_text_begin(&text, round % 4 == 3 ? 2000 : 300));
        backend b = {.each = true};
        size_t calls = 0;
        litryn_typesetting_request q = {.itemization = text.input,
                                        .resolve_font = font,
                                        .font_user = &b,
                                        .shape = shape,
                                        .shape_user = &b,
                                        .retain = true,
                                        .source = text.edited};
        litryn_typesetting_report shaped;
        litryn_typesetting_view v;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &shaped) == LITRYN_OK &&
              shaped.result && test_fill_breaks(&shaped, &v));
        litryn_hyphenation_request hq = {
            .shaped = &shaped, .provider = provide_words, .provider_user = &calls};
        litryn_hyphenation_report r;
        CHECK(test_fill_hyphens(&hq, &r, &v) && r.work.graphemes == v.grapheme_count);
        for (unsigned edit = 0; edit < 40; ++edit)
        {
            CHECK(found_in_whole_text(&text.text, &v) && word_text_edit(&text));
            q.itemization = text.input;
            q.previous = shaped.result;
            q.source = text.edited;
            litryn_typesetting_report patched;
            CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
                  patched.result && test_fill_breaks(&patched, &v));
            bool verified = false;
            hq.shaped = &patched;
            hq.verified = &verified;
            CHECK(test_fill_hyphens(&hq, &r, &v) && verified);
            most = r.work.graphemes > most ? r.work.graphemes : most;
            litryn_typesetting_destroy(shaped.result);
            shaped = patched;
        }
        CHECK(found_in_whole_text(&text.text, &v));
        litryn_typesetting_destroy(shaped.result);
        word_text_end(&text);
    }
    story_close(&styles);
    printf("hyphenation long paragraphs: an edit reads %zu graphemes at most\n", most);
    CHECK(most <= 2048);
    puts("PASS: a long paragraph's hyphens are its whole text's, and an edit reads its rows alone");
    return true;
}

int main(void)
{
    if (!realized_language() || !spans() || !collisions_and_unicode() || !nobreak_runs() ||
        !invalid_output() || !failures() || !locality() || !document_defaults() ||
        !kept_discovery() || !kept_results() || !long_paragraphs())
        return 1;
    printf("hyphenation suite fingerprint=%016llx\n", (unsigned long long)suite);
    puts("PASS hyphenation language spans, provider topology, EGCs, base collisions, "
         "allocation/locality");
    return 0;
}
