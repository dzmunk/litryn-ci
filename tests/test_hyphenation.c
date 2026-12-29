#include "authored_reuse.h"
#include "edit_fixture.h"
#include "hyphenation.h"
#include "hyphenation_records.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "realization_checks.h"
#include "shaping_records.h"
#include "test.h"
#include "text_bytes.h"
#include "text_itemize.h"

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
    backend *b = user;
    ++b->shapes;
    (void)q;
    *accepted = true;
    return emit(sink, NULL, 0, 1000, 0);
}

typedef struct setup
{
    fixture f;
    litryn_typography_result *typography;
    litryn_text_itemize_report input;
    litryn_text_itemization_view text;
    litryn_typesetting_report shaped;
    litryn_typesetting_view tv;
    litryn_linebreak_report breaks;
    litryn_linebreak_view bv;
} setup;

static bool finish(setup *s, backend *b, litryn_typesetting_direction direction)
{
    CHECK(itemize(&s->f, s->typography, &s->input, &s->text));
    litryn_typesetting_request q = {.itemization = s->input.result,
                                    .resolve_font = font,
                                    .font_user = b,
                                    .shape = shape,
                                    .shape_user = b,
                                    .direction = direction};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &s->shaped) == LITRYN_OK);
    if (s->shaped.outcome != LITRYN_TYPESETTING_SHAPED)
        fprintf(stderr, "shaping refusal %d at %zu\n", s->shaped.outcome, s->shaped.logical_start);
    CHECK(s->shaped.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(litryn_typesetting_get(s->shaped.result, &s->tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s->shaped.result, NULL, &s->breaks) ==
          LITRYN_OK);
    CHECK(litryn_linebreak_get(s->breaks.result, &s->bv) == LITRYN_OK);
    return true;
}

static bool prepare(setup *s, const char *text, unsigned mode, backend *b,
                    litryn_typesetting_direction direction)
{
    CHECK(create(&s->f, text, mode));
    CHECK(resolve(&s->f, &s->typography));
    return finish(s, b, direction);
}

static void cleanup(setup *s)
{
    litryn_linebreak_destroy(s->breaks.result);
    litryn_typesetting_destroy(s->shaped.result);
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
}

typedef struct emission
{
    size_t call, start, length, boundary;
} emission;

typedef struct provider
{
    emission values[16];
    size_t count, calls;
    size_t key_reads;
    bool first_changed;
    unsigned mode; /* 0 scripted, 1 every interior EGC, 2 successive four-EGC words. */
    bool unavailable, ignore_emit_error;
    unsigned failure; /* 1 before emit, 2 after emit. */
    size_t starts[32], lengths[32];
    char languages[32][32];
} provider;

static litryn_u64 policy_key(void *user, size_t paragraph)
{
    provider *p = user;
    ++p->key_reads;
    return paragraph == 0 && p->first_changed ? 0 : 1;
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
    if (call < 32)
    {
        p->starts[call] = q->logical_start;
        p->lengths[call] = q->logical_length;
        if (q->language_length >= 32)
            return LITRYN_ERROR_LIMIT;
        memcpy(p->languages[call], q->language, q->language_length);
        p->languages[call][q->language_length] = 0;
    }
    *available = !p->unavailable && !(q->language_length == 2 && memcmp(q->language, "zz", 2) == 0);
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

static bool discover(setup *s, provider *p, litryn_hyphenation_report *r,
                     litryn_hyphenation_view *v)
{
    uint64_t before = snapshot(s);
    litryn_hyphenation_request q = {
        .linebreak = s->breaks.result, .provider = provide, .provider_user = p};
    CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &q, r) == LITRYN_OK);
    CHECK(r->outcome == LITRYN_HYPHENATION_READY && r->result);
    CHECK(litryn_hyphenation_get(r->result, v) == LITRYN_OK && v->linebreak == s->breaks.result);
    CHECK(snapshot(s) == before);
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

static uint64_t fingerprint(const litryn_hyphenation_view *v, const litryn_hyphenation_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
#define H(x) h = hash(h, (uint64_t)(x))
    H(v->span_count);
    H(v->candidate_count);
    for (size_t i = 0; i < v->span_count; ++i)
    {
        const litryn_hyphenation_span s_value = test_span_at(v, &(size_t){0}, i);
        const litryn_hyphenation_span *s = &s_value;
        litryn_typography_text language = {0};
        (void)litryn_hyphenation_span_language(v, s, &language);
        H(s->paragraph);
        H(s->logical_start);
        H(s->logical_length);
        H(language.offset);
        H(language.length);
        H(s->first_scalar);
        H(s->scalar_count);
        H(s->first_grapheme);
        H(s->grapheme_count);
        H(s->available);
        H(s->first_candidate);
        H(s->candidate_count);
    }
    for (size_t i = 0; i < v->candidate_count; ++i)
    {
        const litryn_hyphenation_candidate c_value = test_candidate_at(v, &(size_t){0}, i);
        const litryn_hyphenation_candidate *c = &c_value;
        H(c->paragraph);
        H(c->span);
        H(c->word_start);
        H(c->word_length);
        H(c->logical_boundary);
    }
    H(w->paragraphs);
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

static void finish_case(litryn_hyphenation_report *r, const litryn_hyphenation_view *v)
{
    suite = hash(suite, fingerprint(v, &r->work));
    litryn_hyphenation_destroy(r->result);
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
            litryn_hyphenation_view v;
            CHECK(discover(&s, &p, &r, &v));
            CHECK(p.calls == 1 && v.span_count == 1 &&
                  test_span_at(&v, &(size_t){0}, 0).logical_length == 13 && v.candidate_count == 2);
            CHECK(strcmp(p.languages[0], "en-us") == 0 &&
                  test_candidate_at(&v, &(size_t){0}, 0).word_length == 13 &&
                  test_candidate_at(&v, &(size_t){0}, 1).logical_boundary == 8);
            finish_case(&r, &v);
            cleanup(&s);
        }
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "ab\\format(language: \"DE\"){cd}ef\\newline()gh\n\nij", 0, &b,
                  LITRYN_TYPESETTING_AUTO));
    provider p = {.mode = 1};
    litryn_hyphenation_report r;
    litryn_hyphenation_view v;
    CHECK(discover(&s, &p, &r, &v));
    CHECK(p.calls == 5 && v.span_count == 5 && v.candidate_count == 5 && r.work.hard_breaks == 1 &&
          r.work.paragraphs == 2);
    CHECK(strcmp(p.languages[0], "en-us") == 0 && strcmp(p.languages[1], "de") == 0 &&
          strcmp(p.languages[2], "en-us") == 0);
    CHECK(test_span_at(&v, &(size_t){0}, 3).logical_start == 7 &&
          test_span_at(&v, &(size_t){0}, 4).paragraph == 1);
    finish_case(&r, &v);
    cleanup(&s);
    const char *empty[] = {"", "\\strong{ }", "\\newline()\\newline()"};
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(prepare(&s, empty[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        p = (provider){.mode = 1};
        CHECK(discover(&s, &p, &r, &v));
        CHECK(p.calls == 0 && v.span_count == 0 && v.candidate_count == 0);
        finish_case(&r, &v);
        cleanup(&s);
    }
    CHECK(prepare(&s, "ab\\format(language: \"zz\"){cd}ef", 0, &b, LITRYN_TYPESETTING_AUTO));
    p = (provider){.mode = 1};
    CHECK(discover(&s, &p, &r, &v));
    CHECK(v.span_count == 3 && !test_span_at(&v, &(size_t){0}, 1).available &&
          v.candidate_count == 2 && r.work.unavailable_spans == 1);
    finish_case(&r, &v);
    cleanup(&s);
    /* The mark belongs to its base's cluster. The soft hyphen takes the face on its
     * left but retains its own language. */
    CHECK(prepare(&s, "e\\format(language: \"de\"){\xcc\x81\xc2\xad}x", 0, &b,
                  LITRYN_TYPESETTING_AUTO));
    p = (provider){0};
    CHECK(discover(&s, &p, &r, &v));
    CHECK(p.calls == 3 && p.lengths[0] == 3 && p.lengths[1] == 2 && p.lengths[2] == 1 &&
          !strcmp(p.languages[0], "en-us") && !strcmp(p.languages[1], "de") &&
          !strcmp(p.languages[2], "en-us"));
    finish_case(&r, &v);
    cleanup(&s);
    CHECK(prepare(&s, "abcd", 0, &b, LITRYN_TYPESETTING_AUTO));
    p = (provider){0};
    CHECK(discover(&s, &p, &r, &v));
    CHECK(v.span_count == 1 && test_span_at(&v, &(size_t){0}, 0).available && !v.candidate_count);
    finish_case(&r, &v);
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
        litryn_hyphenation_view v;
        CHECK(discover(&s, &p, &r, &v));
        CHECK(v.span_count == 1 && p.calls == 1);
        if (i < 2)
            CHECK(r.work.base_duplicates == 1 && v.candidate_count == 1 &&
                  test_candidate_at(&v, &(size_t){0}, 0).logical_boundary == values[i][1].boundary);
        if (i == 2)
            CHECK(v.candidate_count == 2 &&
                  test_candidate_at(&v, &(size_t){0}, 0).logical_boundary == 2 &&
                  test_candidate_at(&v, &(size_t){0}, 1).logical_boundary == 6);
        if (i == 3)
            CHECK(v.candidate_count == 2);
        finish_case(&r, &v);
        cleanup(&s);
    }
    /* Several nonoverlapping words, preserving each whole-word identity. */
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "abcd efgh", 0, &b, LITRYN_TYPESETTING_AUTO));
    provider p = {.values = {{0, 0, 4, 1}, {0, 0, 4, 2}, {0, 5, 4, 6}, {0, 5, 4, 7}}, .count = 4};
    litryn_hyphenation_report r;
    litryn_hyphenation_view v;
    CHECK(discover(&s, &p, &r, &v));
    CHECK(v.candidate_count == 4 && test_candidate_at(&v, &(size_t){0}, 2).word_start == 5);
    finish_case(&r, &v);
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
        litryn_hyphenation_view v;
        CHECK(discover(&s, &p, &r, &v));
        CHECK(v.candidate_count == cases[i].count);
        for (size_t c = 0; c < v.candidate_count; ++c)
        {
            CHECK(test_candidate_at(&v, &(size_t){0}, c).logical_boundary ==
                  cases[i].boundaries[c]);
        }
        finish_case(&r, &v);
        cleanup(&s);
    }
    puts("PASS \\nobreak text takes no automatic hyphen");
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
        CHECK(prepare(&s, cases[i].text, 0, &b, LITRYN_TYPESETTING_AUTO));
        provider p = {.values = {cases[i].a, cases[i].b},
                      .count = cases[i].count,
                      .unavailable = cases[i].unavailable};
        litryn_hyphenation_request q = {
            .linebreak = s.breaks.result, .provider = provide, .provider_user = &p};
        test_allocator_state a = {0};
        litryn_hyphenation_report r;
        CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_HYPHENATION_INVALID_PROVIDER_OUTPUT && !r.result &&
              r.work.validation_failures == 1);
        /* A refusal reports the completed spans and any candidates already staged. */
        CHECK(r.work.paragraphs == 1 && r.work.spans == cases[i].a.call &&
              r.work.candidates ==
                  cases[i].count - 1 + (cases[i].unavailable && !r.work.base_duplicates ? 1u : 0u));
        CHECK(r.paragraph == 0 && r.span == cases[i].a.call &&
              r.logical_boundary ==
                  (cases[i].count == 2 ? cases[i].b.boundary : cases[i].a.boundary));
        CHECK(!a.live_count && !a.metadata_error);
        /* A provider can fail even after it submitted an invalid word. Its
         * operational failure must still preserve the caller's report. */
        p.calls = 0;
        p.failure = 2;
        unsigned char previous[sizeof r];
        memcpy(previous, &r, sizeof r);
        CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(previous, &r, sizeof r) && !a.live_count && !a.metadata_error);
        cleanup(&s);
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

static uint64_t snapshot(const setup *s)
{
    uint64_t h = 0;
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
    /* Each paragraph's line-break opportunities, in its chunk. */
    for (size_t i = 0; i < s->bv.paragraph_count; ++i)
    {
        const litryn_linebreak_paragraph p_value = litryn_linebreak_paragraph_at(&s->bv, i);
        const litryn_linebreak_paragraph *p = &p_value;
        h = bytes(h, p->chunk->records, p->opportunity_count * sizeof(*p->chunk->records));
    }
    return h;
}

static bool failures(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "inter\\strong{nation}al\\newline()abcdefghijk", 2, &b,
                  LITRYN_TYPESETTING_AUTO));
    uint64_t before = snapshot(&s);
    size_t fonts = b.fonts;
    size_t shapes = b.shapes;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    provider p = {.mode = 1};
    litryn_hyphenation_request q = {
        .linebreak = s.breaks.result, .provider = provide, .provider_user = &p};
    test_allocator_state a = {0};
    litryn_hyphenation_report r;
    litryn_hyphenation_view v;
    CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    CHECK(litryn_hyphenation_get(r.result, &v) == LITRYN_OK);
    uint64_t expected = fingerprint(&v, &r.work);
    size_t attempts = a.attempts;
    litryn_hyphenation_destroy(r.result);
    CHECK(!a.live_count && !a.metadata_error);
    for (size_t i = 1; i <= attempts; ++i)
    {
        a = (test_allocator_state){.fail_on_attempt = i};
        p = (provider){.mode = 1, .ignore_emit_error = true};
        memset(&r, 0x5a, sizeof(r));
        unsigned char sentinel[sizeof(r)];
        memcpy(sentinel, &r, sizeof(r));
        CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        a.fail_on_attempt = 0;
        p = (provider){.mode = 1};
        CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_hyphenation_get(r.result, &v) == LITRYN_OK);
        CHECK(fingerprint(&v, &r.work) == expected);
        litryn_hyphenation_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
    }
    for (unsigned failure = 1; failure <= 3; ++failure)
    {
        p = (provider){.mode = 1, .failure = failure};
        q.provider = failure == 3 ? NULL : provide;
        a = (test_allocator_state){0};
        memset(&r, 0x5a, sizeof(r));
        unsigned char sentinel[sizeof(r)];
        memcpy(sentinel, &r, sizeof(r));
        CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) ==
              (failure == 3 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_ERROR_OUT_OF_MEMORY));
        CHECK(!memcmp(&r, sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        q.provider = provide;
        p = (provider){.mode = 1};
        CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result);
        litryn_hyphenation_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
    }
    CHECK(snapshot(&s) == before && b.fonts == fonts && b.shapes == shapes);
    printf("hyphenation allocation attempts=%zu; all failures/retries clean\n", attempts);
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
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        provider p = {.mode = 1};
        litryn_hyphenation_request q = {
            .linebreak = s.breaks.result, .provider = provide, .provider_user = &p};
        test_allocator_state a = {0};
        litryn_hyphenation_report r;
        litryn_hyphenation_view v;
        CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_hyphenation_get(r.result, &v) == LITRYN_OK);
        uint64_t h = fingerprint(&v, &r.work);
        if (!n)
        {
            expected = h;
            attempts = a.attempts;
            calls = p.calls;
        }
        CHECK(h == expected && attempts == a.attempts && calls == p.calls);
        printf(
            "hyphenation unrelated=%zu fingerprint=%016llx allocations=%zu provider=%zu EGCs=%zu\n",
            unrelated[n], (unsigned long long)h, a.attempts, p.calls, r.work.graphemes);
        litryn_hyphenation_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        cleanup(&s);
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
            backend b = {0};
            CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
            provider p = {.mode = mode == 3 ? 1 : mode};
            litryn_hyphenation_report r;
            litryn_hyphenation_view v;
            CHECK(discover(&s, &p, &r, &v));
            /* The one language crosses item boundaries and many shaping rows. */
            litryn_typesetting_reader reader =
                litryn_typesetting_read(&s.tv, LITRYN_TYPESETTING_GRAPHEMES);
            size_t rows = 0;
            for (size_t i = 0; i < length; ++rows)
            {
                i = litryn_typesetting_reader_piece(&reader, i)->end[reader.kind];
            }
            CHECK(v.span_count == 1 && p.calls == 1 && r.work.graphemes == length &&
                  r.work.language_comparisons == rows - 1);
            CHECK(v.candidate_count ==
                  (mode == 2 ? length / 4 * 3 : length - 1 - r.work.base_duplicates));
            if (mode == 3)
                CHECK(r.work.base_duplicates == length / 4 - 1 &&
                      r.work.base_breaks_advanced == length / 4 - 1);
            /* Each character here is one byte and one grapheme. At most
             * two record probes at each word edge and the break itself.
             * The no-break rule reads the neighbours of that same break. */
            CHECK(r.work.base_breaks_advanced <= s.bv.opportunity_count &&
                  r.work.egc_lookup_steps <= 6 * r.work.emissions);
            printf(
                "hyphenation long EGCs=%zu mode=%u emissions=%zu lookups=%zu fingerprint=%016llx\n",
                length, mode, r.work.emissions, r.work.egc_lookup_steps,
                (unsigned long long)fingerprint(&v, &r.work));
            finish_case(&r, &v);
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
        litryn_hyphenation_view v;
        CHECK(discover(&s, &p, &r, &v));
        CHECK(p.calls == 5 && v.span_count == 5 && r.work.paragraphs == 2 &&
              r.work.hard_breaks == 1);
        for (size_t i = 0; i < 5; ++i)
            CHECK(strcmp(p.languages[i], i == 1 ? "de" : "en-gb") == 0);
        finish_case(&r, &v);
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
    litryn_linebreak_report breaks;
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), shaped.result, NULL, &breaks) ==
              LITRYN_OK &&
          breaks.result);
    provider p = {.mode = 1};
    litryn_hyphenation_request hq = {
        .linebreak = breaks.result, .provider = provide, .provider_user = &p};
    litryn_hyphenation_report report;
    CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &report) == LITRYN_OK &&
          report.outcome == LITRYN_HYPHENATION_READY);
    CHECK(p.calls == 4 && strcmp(p.languages[0], "en-us") == 0 &&
          strcmp(p.languages[1], "de") == 0 && strcmp(p.languages[2], "en-us") == 0 &&
          strcmp(p.languages[3], "en-us") == 0);
    litryn_hyphenation_destroy(report.result);
    litryn_linebreak_destroy(breaks.result);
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

/* A discovery over a patched shaping keeps the paragraphs the patch kept whose key is unchanged,
 * each span's language read from the new pool, and equals a full discovery. */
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
    };
    static const litryn_edit_range changes[] = {{2, 3, 1}, {0, 1, 1}, {1, 1, 1}, {1, 2, 0}};
    CHECK(sizeof(changes) / sizeof(*changes) == sizeof(edits) / sizeof(*edits));
    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        /* Per-paragraph keys with and without a change of what they all read, which alters the
         * first's, then a common key with and without a provider generation change. */
        for (unsigned keyed = 0; keyed < 4; ++keyed)
        {
            story before;
            story after;
            CHECK(story_open(&before, base) && story_open(&after, edits[e]));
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
            litryn_linebreak_report breaks;
            CHECK(litryn_linebreak_analyze(litryn_allocator_system(), kept.result, NULL, &breaks) ==
                  LITRYN_OK);
            provider p = {.mode = 2};
            litryn_hyphenation_request hq = {.linebreak = breaks.result,
                                             .provider = provide,
                                             .provider_user = &p,
                                             .common_key = 1,
                                             .paragraph_key = keyed < 2 ? policy_key : NULL};
            litryn_hyphenation_report first;
            CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &first) ==
                      LITRYN_OK &&
                  first.result);
            q.itemization = after.input.result;
            q.source = (litryn_edit_source){
                .stamp = 2, .from = 1, .ranges = &changes[e], .count = 1, .change = fixture_change};
            q.previous = kept.result;
            litryn_typesetting_report patched;
            CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
                  patched.work.kept_paragraphs != 0);
            litryn_typesetting_destroy(kept.result);
            litryn_linebreak_report now;
            CHECK(litryn_linebreak_analyze_kept(litryn_allocator_system(), patched.result, NULL,
                                                &patched, breaks.result, &now) == LITRYN_OK);
            p.first_changed = keyed == 1;
            hq.shared_key = keyed == 1;
            hq.common_key = keyed == 3 ? 2 : 1;
            p.key_reads = 0;
            hq.linebreak = now.result;
            hq.shaped = &patched;
            hq.previous = first.result;
            litryn_hyphenation_report partial;
            CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &partial) ==
                      LITRYN_OK &&
                  partial.result);
            CHECK(patched.told && patched.text_count == 1);
            CHECK(p.key_reads == (keyed == 0   ? changes[e].length
                                  : keyed == 1 ? partial.work.paragraphs
                                               : 0));
            CHECK(!partial.work.rows.copied);
            if (!e && (keyed == 0 || keyed == 2))
            {
                CHECK(partial.work.rows.shared == 2 && partial.work.rows.kept == 3);
            }
            hq.previous = NULL;
            hq.shaped = NULL;
            litryn_hyphenation_report full;
            CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &full) == LITRYN_OK &&
                  full.result);
            litryn_edit_walk walk = litryn_edit_walk_of(patched.changes, patched.change_count);
            const size_t first_kept = litryn_edit_walk_from(&walk, 0) != SIZE_MAX;
            CHECK(partial.work.rows.kept ==
                  (keyed == 3 ? 0
                              : patched.work.kept_paragraphs - (keyed == 1 && first_kept ? 1 : 0)));
            CHECK(partial.work.candidates == full.work.candidates &&
                  litryn_hyphenation_equal(partial.result, full.result));
            litryn_hyphenation_destroy(full.result);
            litryn_hyphenation_destroy(partial.result);
            litryn_hyphenation_destroy(first.result);
            litryn_linebreak_destroy(now.result);
            litryn_linebreak_destroy(breaks.result);
            litryn_typesetting_destroy(patched.result);
            story_close(&before);
            story_close(&after);
        }
    }
    puts("PASS: hyphenation discovery keeps the paragraphs a shaping kept, equal to a full "
         "discovery");
    return true;
}

/* A kept paragraph's spans and candidates are held, not copied: its chunk is the one the earlier
 * discovery made, read back with the numbers of its new place and the language of the new
 * itemization, alive while any discovery holds it; a discovery that fails holds none. */
static bool kept_chunks(void)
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
    litryn_typesetting_request q = {.itemization = before.input.result,
                                    .resolve_font = font,
                                    .font_user = &b,
                                    .shape = shape,
                                    .shape_user = &b,
                                    .retain = true};
    litryn_typesetting_report kept;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &kept) == LITRYN_OK &&
          kept.result);
    litryn_linebreak_report breaks;
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), kept.result, NULL, &breaks) ==
          LITRYN_OK);
    provider p = {.mode = 2};
    litryn_hyphenation_request hq = {.linebreak = breaks.result,
                                     .provider = provide,
                                     .provider_user = &p,
                                     .paragraph_key = policy_key};
    litryn_hyphenation_report first;
    CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &first) == LITRYN_OK &&
          first.result);
    litryn_hyphenation_view was;
    CHECK(litryn_hyphenation_get(first.result, &was) == LITRYN_OK && was.paragraph_count == 4);
    CHECK(was.unavailable_count == 1 && litryn_hyphenation_unavailable(&was, 0) == 3);
    /* The records as the earlier discovery numbered them, before its shaping goes. */
    litryn_hyphenation_paragraph old[4];
    for (size_t pi = 0; pi < was.paragraph_count; ++pi)
    {
        old[pi] = litryn_hyphenation_paragraph_at(&was, pi);
    }
    litryn_hyphenation_span old_spans[16];
    litryn_hyphenation_candidate old_candidates[64];
    CHECK(was.span_count <= 16 && was.candidate_count <= 64 && was.candidate_count != 0);
    for (size_t i = 0; i < was.span_count; ++i)
        old_spans[i] = test_span_at(&was, &(size_t){0}, i);
    for (size_t i = 0; i < was.candidate_count; ++i)
        old_candidates[i] = test_candidate_at(&was, &(size_t){0}, i);
    for (size_t i = 0; i < 4; ++i)
        CHECK(old[i].chunk && old[i].chunk->references == 1);
    q.itemization = after.input.result;
    q.previous = kept.result;
    litryn_typesetting_report patched;
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &patched) == LITRYN_OK &&
          patched.change_count == 1 && patched.changes[0].start == 2 &&
          patched.changes[0].end == 3 && patched.changes[0].length == 1 && patched.was == 4);
    litryn_typesetting_destroy(kept.result);
    litryn_linebreak_report now_breaks;
    CHECK(litryn_linebreak_analyze_kept(litryn_allocator_system(), patched.result, NULL, &patched,
                                        breaks.result, &now_breaks) == LITRYN_OK);
    hq.linebreak = now_breaks.result;
    hq.shaped = &patched;
    hq.previous = first.result;

    /* Every allocation failure leaves nothing allocated, the output untouched and every held
     * chunk as it was. */
    test_allocator_state a = {0};
    litryn_hyphenation_report partial;
    CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &hq, &partial) == LITRYN_OK &&
          partial.result);
    const size_t attempts = a.attempts;
    const litryn_hyphenation_work work = partial.work;
    litryn_hyphenation_destroy(partial.result);
    CHECK(a.live_count == 0 && !a.metadata_error && attempts != 0);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        litryn_hyphenation_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&partial, &sentinel, sizeof partial);
        CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &hq, &partial) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&partial, &sentinel, sizeof partial) == 0 && a.live_count == 0 &&
              !a.metadata_error);
        for (size_t i = 0; i < 4; ++i)
            CHECK(old[i].chunk->references == 1);
    }

    a = (test_allocator_state){0};
    CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &hq, &partial) == LITRYN_OK &&
          partial.result);
    CHECK(!memcmp(&partial.work, &work, sizeof work) && partial.work.rows.kept == 3);
    litryn_hyphenation_view now;
    CHECK(litryn_hyphenation_get(partial.result, &now) == LITRYN_OK && now.paragraph_count == 4);
    /* The edited paragraph's chunk is new; every other is the earlier one, held once more. */
    CHECK(now.unavailable_count == 1 && litryn_hyphenation_unavailable(&now, 0) == 3);
    CHECK(litryn_hyphenation_paragraph_at(&now, 2).chunk != old[2].chunk);
    for (size_t i = 0; i < 4; ++i)
        CHECK(i == 2 || (litryn_hyphenation_paragraph_at(&now, i).chunk == old[i].chunk &&
                         litryn_hyphenation_paragraph_at(&now, i).chunk->references == 2));
    /* The earlier discovery gone, the kept chunks live on in the later one, read with its bases:
     * the paragraph after the edit a byte, a scalar and a grapheme on, its spans and candidates
     * renumbered by what the edited paragraph gained. */
    litryn_hyphenation_destroy(first.result);
    const size_t added_spans =
        litryn_hyphenation_paragraph_at(&now, 2).span_count - old[2].span_count;
    const size_t added =
        litryn_hyphenation_paragraph_at(&now, 2).candidate_count - old[2].candidate_count;
    for (size_t pi = 0; pi < 4; ++pi)
    {
        if (pi == 2)
            continue;
        const litryn_hyphenation_paragraph current = litryn_hyphenation_paragraph_at(&now, pi);
        const litryn_hyphenation_paragraph *n = &current;
        const litryn_hyphenation_paragraph *o = &old[pi];
        const size_t moved = pi < 2 ? 0 : 1;
        CHECK(n->paragraph == pi && n->logical_start == o->logical_start + moved &&
              n->first_scalar == o->first_scalar + moved &&
              n->first_grapheme == o->first_grapheme + moved &&
              n->first_span == o->first_span + (pi < 2 ? 0 : added_spans) &&
              n->first_candidate == o->first_candidate + (pi < 2 ? 0 : added) &&
              n->span_count == o->span_count && n->candidate_count == o->candidate_count);
        size_t cursor = pi;
        for (size_t k = 0; k < n->span_count; ++k)
        {
            const litryn_hyphenation_span x = old_spans[o->first_span + k];
            const litryn_hyphenation_span y = test_span_at(&now, &cursor, n->first_span + k);
            CHECK(cursor == pi && y.paragraph == pi && y.logical_start == x.logical_start + moved &&
                  y.first_scalar == x.first_scalar + moved &&
                  y.first_grapheme == x.first_grapheme + moved &&
                  y.first_candidate == x.first_candidate + (pi < 2 ? 0 : added) &&
                  y.logical_length == x.logical_length && y.available == x.available &&
                  y.candidate_count == x.candidate_count);
        }
        for (size_t k = 0; k < n->candidate_count; ++k)
        {
            const litryn_hyphenation_candidate x = old_candidates[o->first_candidate + k];
            const litryn_hyphenation_candidate y =
                test_candidate_at(&now, &cursor, n->first_candidate + k);
            const litryn_hyphenation_candidate z = litryn_hyphenation_paragraph_candidate(n, k);
            CHECK(cursor == pi && y.paragraph == pi && z.logical_boundary == y.logical_boundary &&
                  y.span == x.span + (pi < 2 ? 0 : added_spans) &&
                  y.word_start == x.word_start + moved &&
                  y.logical_boundary == x.logical_boundary + moved &&
                  y.word_length == x.word_length);
        }
    }
    /* Equal to a fresh discovery, languages included: none of its chunks is the kept one's. */
    hq.previous = NULL;
    hq.shaped = NULL;
    litryn_hyphenation_report full;
    CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &hq, &full) == LITRYN_OK &&
          full.result);
    litryn_hyphenation_view fresh;
    CHECK(litryn_hyphenation_get(full.result, &fresh) == LITRYN_OK);
    CHECK(litryn_hyphenation_equal(partial.result, full.result) &&
          litryn_hyphenation_paragraph_at(&fresh, 0).chunk !=
              litryn_hyphenation_paragraph_at(&now, 0).chunk);
    for (size_t i = now.span_count; i-- > 0;)
    {
        size_t cursor = (i * 3) % 4;
        const litryn_hyphenation_span y = test_span_at(&now, &cursor, i);
        const litryn_hyphenation_span z = test_span_at(&fresh, &(size_t){0}, i);
        litryn_typography_text yl;
        litryn_typography_text zl;
        CHECK(litryn_hyphenation_span_language(&now, &y, &yl) == LITRYN_OK &&
              litryn_hyphenation_span_language(&fresh, &z, &zl) == LITRYN_OK &&
              yl.offset == zl.offset && yl.length == zl.length && y.paragraph == cursor);
    }
    litryn_hyphenation_destroy(full.result);
    litryn_hyphenation_destroy(partial.result);
    CHECK(a.live_count == 0 && !a.metadata_error);
    litryn_linebreak_destroy(now_breaks.result);
    litryn_linebreak_destroy(breaks.result);
    litryn_typesetting_destroy(patched.result);
    story_close(&before);
    story_close(&after);
    puts("PASS: hyphenation discovery holds a kept paragraph's spans and candidates, read at its "
         "new place");
    return true;
}

int main(void)
{
    if (!realized_language() || !spans() || !collisions_and_unicode() || !nobreak_runs() ||
        !invalid_output() || !failures() || !locality() || !document_defaults() ||
        !kept_discovery() || !kept_chunks())
        return 1;
    printf("hyphenation suite fingerprint=%016llx\n", (unsigned long long)suite);
    puts("PASS hyphenation language spans, provider topology, EGCs, base collisions, "
         "allocation/locality");
    return 0;
}
