#include "authored_reuse.h"
#include "hyphenation_liang.h"
#include "hyphenation_packs.h"
#include "resource_digest.h"
#ifdef LITRYN_TEST_OPTIMIZER
#include "paragraph_optimizer.h"
#endif
#include "hyphenation_records.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "test.h"
#include "text_bytes.h"
#include "text_itemize.h"

#include <stdint.h>
#include <stdlib.h>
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
    bool heavy_y;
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
    litryn_typesetting_shaper_glyph glyphs[256];
    size_t count = 0;
    if (q->logical_length <= 256)
        for (size_t i = 0; i < q->logical_length; ++i)
            if ((litryn_typesetting_shape_text(q)[i] & 0xc0) != 0x80)
                glyphs[count++] = (litryn_typesetting_shaper_glyph){
                    .glyph = litryn_typesetting_shape_text(q)[i],
                    .cluster_start = i,
                    .x_advance =
                        b->heavy_y && litryn_typesetting_shape_text(q)[i] == 'y' ? 100 : 10};
    *accepted = true;
    return emit(sink, glyphs, count, 1, LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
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

#include "hyphenation_liang_cases.h"

static uint64_t suite = UINT64_C(14695981039346656037);

static uint64_t hash(uint64_t h, uint64_t v)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        h ^= (v >> (i * 8)) & 255;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t fingerprint(const litryn_hyphenation_view *v, const litryn_hyphenation_work *w,
                            const litryn_hyphenation_liang_work *p)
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
        H(s->available);
        H(s->first_scalar);
        H(s->scalar_count);
        H(s->first_grapheme);
        H(s->grapheme_count);
        H(s->first_candidate);
        H(s->candidate_count);
        H(language.length);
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
    H(p->calls);
    H(p->unavailable);
    H(p->pack_spans);
    H(p->graphemes);
    H(p->words);
    H(p->symbols);
    H(p->transitions);
    H(p->overlays);
    H(p->exception_lookups);
    H(p->exception_hits);
    H(p->candidates);
    H(p->peak_word);
#undef H
    return h;
}

static uint64_t snapshot(const setup *s)
{
    uint64_t h = 0;
    for (size_t i = 0; i < s->text.utf8_length; ++i)
        h = hash(h, *text_at(&s->text, i));
    for (size_t i = 0; i < s->tv.run_count; ++i)
    {
        const litryn_typesetting_run_view run = litryn_typesetting_run_at(&s->tv, i);
        const unsigned char *data = (const unsigned char *)run.record;
        for (size_t j = 0; j < sizeof(*run.record); ++j)
            h = hash(h, data[j]);
    }
    /* Each paragraph's line-break opportunities, in its chunk. */
    for (size_t i = 0; i < s->bv.paragraph_count; ++i)
    {
        const litryn_linebreak_paragraph p_value = litryn_linebreak_paragraph_at(&s->bv, i);
        const litryn_linebreak_paragraph *p = &p_value;
        for (size_t j = 0; j < p->opportunity_count * sizeof(*p->chunk->records); ++j)
            h = hash(h, ((const unsigned char *)p->chunk->records)[j]);
    }
    /* Each paragraph's scalars and graphemes, in its piece. */
    for (size_t i = 0; i < s->tv.piece_count; ++i)
    {
        const litryn_typesetting_piece *p = &s->tv.pieces[i];
        const size_t scalars = litryn_typesetting_piece_end(&s->tv, p, LITRYN_TYPESETTING_SCALARS) -
                               p->first[LITRYN_TYPESETTING_SCALARS];
        const size_t graphemes =
            litryn_typesetting_piece_end(&s->tv, p, LITRYN_TYPESETTING_GRAPHEMES) -
            p->first[LITRYN_TYPESETTING_GRAPHEMES];
        for (size_t j = 0; j < scalars * sizeof(*p->scalars); ++j)
            h = hash(h, ((const unsigned char *)p->scalars)[j]);
        for (size_t j = 0; j < graphemes * sizeof(*p->graphemes); ++j)
            h = hash(h, ((const unsigned char *)p->graphemes)[j]);
    }
    return h;
}

static bool discover(setup *s, litryn_allocator allocator, litryn_hyphenation_liang_context *p,
                     litryn_hyphenation_report *r, litryn_hyphenation_view *v)
{
    uint64_t before = snapshot(s);
    litryn_hyphenation_request q = {.linebreak = s->breaks.result,
                                    .provider = litryn_hyphenation_liang_provide,
                                    .provider_user = p};
    CHECK(litryn_hyphenation_discover(allocator, &q, r) == LITRYN_OK && r->result &&
          r->outcome == LITRYN_HYPHENATION_READY);
    CHECK(litryn_hyphenation_get(r->result, v) == LITRYN_OK);
    CHECK(before == snapshot(s));
    return true;
}

static litryn_hyphenation_liang_context context(litryn_allocator a)
{
    return (litryn_hyphenation_liang_context){.allocator = a, .registry = test_hyphenation()};
}

static bool real_words(void)
{
    for (size_t i = 0; i < sizeof(liang_cases) / sizeof(*liang_cases); ++i)
    {
        const struct liang_case *c = &liang_cases[i];
        setup s = {0};
        backend b = {0};
        CHECK(create(&s.f, c->word, 0));
        litryn_typography_request q = request_for(&s.f);
        q.baseline.language = c->language;
        q.baseline.language_length = strlen(c->language);
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &q, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        litryn_hyphenation_liang_context p = context(litryn_allocator_system());
        litryn_hyphenation_report r;
        litryn_hyphenation_view v;
        CHECK(discover(&s, litryn_allocator_system(), &p, &r, &v));
        CHECK(v.candidate_count == c->count && v.span_count == 1 &&
              test_span_at(&v, &(size_t){0}, 0).available);
        for (size_t j = 0; j < c->count; ++j)
            CHECK(test_candidate_at(&v, &(size_t){0}, j).logical_boundary == c->breaks[j] &&
                  test_candidate_at(&v, &(size_t){0}, j).word_start == 0 &&
                  test_candidate_at(&v, &(size_t){0}, j).word_length == strlen(c->word));
        if (!strcmp(c->word, "associate"))
            CHECK(p.work.exception_hits == 1);
        suite = hash(suite, fingerprint(&v, &r.work, &p.work));
        litryn_hyphenation_destroy(r.result);
        cleanup(&s);
    }
    printf("Liang source-pattern real fixtures=%zu PASS\n",
           sizeof(liang_cases) / sizeof(*liang_cases));
    return true;
}

typedef struct observed_provider
{
    litryn_hyphenation_liang_context context;
    litryn_hyphenation_emit_fn emit;
    void *sink;
    size_t count, emissions[16][3];
} observed_provider;

static litryn_result observe_emit(void *user, size_t start, size_t length, size_t boundary)
{
    observed_provider *p = user;
    if (p->count == 16)
        return LITRYN_ERROR_LIMIT;
    p->emissions[p->count][0] = start;
    p->emissions[p->count][1] = length;
    p->emissions[p->count++][2] = boundary;
    return p->emit(p->sink, start, length, boundary);
}

static litryn_result observe_provider(void *user, const litryn_hyphenation_provider_request *q,
                                      litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    observed_provider *p = user;
    p->emit = emit;
    p->sink = sink;
    return litryn_hyphenation_liang_provide(&p->context, q, observe_emit, p, available);
}

static bool logical_words(void)
{
    for (size_t i = 0; i < sizeof(liang_logical_cases) / sizeof(*liang_logical_cases); ++i)
    {
        const struct liang_logical_case *c = &liang_logical_cases[i];
        setup s = {0};
        backend b = {0};
        CHECK(create(&s.f, c->text, 0));
        litryn_typography_request tq = request_for(&s.f);
        tq.baseline.language = c->language;
        tq.baseline.language_length = strlen(c->language);
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        observed_provider p = {.context = context(litryn_allocator_system())};
        litryn_hyphenation_request q = {
            .linebreak = s.breaks.result, .provider = observe_provider, .provider_user = &p};
        litryn_hyphenation_report r;
        litryn_hyphenation_view v;
        uint64_t before = snapshot(&s);
        CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_hyphenation_get(r.result, &v) == LITRYN_OK);
        CHECK(snapshot(&s) == before && s.text.utf8_length == strlen(c->text) &&
              text_reads(&s.text, 0, c->text, s.text.utf8_length));
        CHECK(p.count == c->count && r.work.base_duplicates == c->duplicates);
        CHECK(p.context.work.words == c->words && p.context.work.symbols == c->symbols &&
              p.context.work.exception_hits == c->exception_hits &&
              p.context.work.graphemes == s.tv.grapheme_count);
        size_t kept = 0;
        size_t duplicates = 0;
        for (size_t j = 0; j < c->count; ++j)
        {
            CHECK(!memcmp(p.emissions[j], c->emissions[j], sizeof(p.emissions[j])));
            bool base = false;
            for (size_t k = 0; k < s.bv.opportunity_count; ++k)
                if (litryn_linebreak_opportunity_at(&s.bv, &(litryn_linebreak_paragraph){0}, k)
                        .logical_boundary == c->emissions[j][2])
                    base = true;
            if (base)
            {
                ++duplicates;
                continue;
            }
            CHECK(kept < v.candidate_count);
            const litryn_hyphenation_candidate candidate_value =
                test_candidate_at(&v, &(size_t){0}, kept++);
            const litryn_hyphenation_candidate *candidate = &candidate_value;
            CHECK(candidate->word_start == c->emissions[j][0] &&
                  candidate->word_length == c->emissions[j][1] &&
                  candidate->logical_boundary == c->emissions[j][2]);
        }
        CHECK(kept == v.candidate_count && duplicates == c->duplicates);
        printf("Liang logical case=%zu words=%llu symbols=%llu duplicates=%zu retained=%zu\n", i,
               (unsigned long long)p.context.work.words, (unsigned long long)p.context.work.symbols,
               duplicates, kept);
        suite = hash(suite, fingerprint(&v, &r.work, &p.context.work));
        litryn_hyphenation_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

static bool transparency(void)
{
    const char *cases[] = {"international",
                           "inter\\strong{nation}al",
                           "inter\\emph{nation}al",
                           "inter\\format(font-family: \"Other\"){nation}al",
                           "inter\\format(font-size: 2em){nation}al",
                           "inter\\format(language: \"EN-us\"){nation}al"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
        {
            setup s = {0};
            backend b = {0};
            CHECK(prepare(&s, cases[i], mode, &b, LITRYN_TYPESETTING_AUTO));
            litryn_hyphenation_liang_context p = context(litryn_allocator_system());
            litryn_hyphenation_report r;
            litryn_hyphenation_view v;
            CHECK(discover(&s, litryn_allocator_system(), &p, &r, &v));
            CHECK(v.span_count == 1 && v.candidate_count == 3);
            CHECK(test_candidate_at(&v, &(size_t){0}, 0).logical_boundary == 2 &&
                  test_candidate_at(&v, &(size_t){0}, 1).logical_boundary == 5 &&
                  test_candidate_at(&v, &(size_t){0}, 2).logical_boundary == 7);
            suite = hash(suite, fingerprint(&v, &r.work, &p.work));
            litryn_hyphenation_destroy(r.result);
            cleanup(&s);
        }
    return true;
}

static bool boundaries(void)
{
    const char *texts[] = {"(hyphenation),hyphenation!",
                           "hyphenation á hyphenation 👩‍👩‍👧‍👦 hyphenation",
                           "hyphenation\\newline()hyphenation",
                           "hyphenation\n\nhyphenation",
                           "hyphenation\\format(language: \"da\"){københavn}\\format(language: "
                           "\"xx\"){hyphenation}hyphenation",
                           "\\format(language: \"ja\"){hyphenation}\\format(language: "
                           "\"zh-Hans\"){hyphenation}\\format(language: \"x-da\"){københavn}",
                           "\\strong{ }",
                           "hy­phenation"};
    const size_t counts[] = {4, 6, 4, 4, 6, 0, 0, 1};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        size_t before = b.fonts + b.shapes;
        litryn_hyphenation_liang_context p = context(litryn_allocator_system());
        litryn_hyphenation_report r;
        litryn_hyphenation_view v;
        CHECK(discover(&s, litryn_allocator_system(), &p, &r, &v));
        if (v.candidate_count != counts[i])
            fprintf(stderr, "boundary case %zu count %zu expected %zu\n", i, v.candidate_count,
                    counts[i]);
        CHECK(v.candidate_count == counts[i] && b.fonts + b.shapes == before);
        if (i == 4)
            CHECK(p.work.pack_spans == 3 && p.work.unavailable == 1);
        if (i == 5)
            CHECK(p.work.unavailable == 3);
        if (i == 6)
            CHECK(!p.work.calls);
        if (i == 7)
        {
            CHECK(r.work.base_duplicates == 1);
            CHECK(test_candidate_at(&v, &(size_t){0}, 0).logical_boundary == 8 &&
                  test_candidate_at(&v, &(size_t){0}, 0).word_start == 0 &&
                  test_candidate_at(&v, &(size_t){0}, 0).word_length == 13);
        }
        suite = hash(suite, fingerprint(&v, &r.work, &p.work));
        litryn_hyphenation_destroy(r.result);
        cleanup(&s);
    }
    return true;
}
#ifdef LITRYN_TEST_OPTIMIZER
static litryn_result transform(void *user, const litryn_line_discretionary_policy_request *q,
                               litryn_line_discretionary_transform *out, bool *available)
{
    (void)user;
    if (q->trigger == LITRYN_LINE_DISCRETIONARY_AUTOMATIC_HYPHENATION &&
        (q->trigger_length != 0 || q->trigger_start != q->boundary))
        return LITRYN_ERROR_INVALID_ARGUMENT;
    *available = true;
    *out = (litryn_line_discretionary_transform){.left = {.logical_start = q->trigger_start,
                                                          .logical_length = q->trigger_length,
                                                          .utf8 = (const unsigned char *)"‐",
                                                          .length = 3},
                                                 .right = {.logical_start = q->boundary}};
    return LITRYN_OK;
}

static bool optimize(setup *s, litryn_hyphenation_result *h, backend *b, uint64_t *finger)
{
    litryn_paragraph_optimizer_request q = {.linebreak = s->breaks.result,
                                            .hyphenation = h,
                                            .max_inline_advance = 70,
                                            .resolve_font = font,
                                            .font_user = b,
                                            .shape = shape,
                                            .shape_user = b,
                                            .discretionary_policy = transform,
                                            .scoring = {.line_penalty = 10}};
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.result);
    CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
    CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens == 1 &&
          v.line_count == 2);
    CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 6 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.source_index == 1);
    CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).selected.word_start == 0 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.word_length == 11);
    CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).natural_advance == 70 &&
          litryn_paragraph_optimizer_line_at(v.result, 1).natural_advance == 50);
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_get(v.composition, &cv) == LITRYN_OK);
    bool insertion = false;
    for (size_t i = 0; i < cv.mapping_count; ++i)
        if (cv.mappings[i].origin == LITRYN_LINE_DISCRETIONARY_INSERTION)
            insertion = true;
    CHECK(insertion && cv.display_length == 14 && !memcmp(cv.display_utf8, "hyphen‐ation", 14));
    CHECK(s->text.utf8_length == 11 && text_reads(&s->text, 0, "hyphenation", 11));
    litryn_justification_view jv;
    CHECK(litryn_justification_get(v.justification, &jv) == LITRYN_OK && jv.line_count == 2);
    uint64_t f = 0;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        f = hash(f, litryn_paragraph_optimizer_line_at(v.result, i).selected.consumed_boundary);
        f = hash(f, litryn_paragraph_optimizer_line_at(v.result, i).selected.source);
        f = hash(f, litryn_paragraph_optimizer_line_at(v.result, i).line_demerits);
    }
    for (size_t i = 0; i < cv.display_length; ++i)
        f = hash(f, cv.display_utf8[i]);
    for (size_t i = 0; i < cv.mapping_count; ++i)
    {
        f = hash(f, cv.mappings[i].origin);
        f = hash(f, cv.mappings[i].logical_start);
        f = hash(f, cv.mappings[i].logical_length);
    }
    for (size_t i = 0; i < jv.line_count; ++i)
    {
        f = hash(f, (uint64_t)jv.lines[i].final_advance);
        f = hash(f, (uint64_t)jv.lines[i].residual);
    }
    *finger = f;
    litryn_paragraph_optimizer_destroy(r.result);
    return true;
}

static bool optimize_authored_word(void)
{
    setup s = {0};
    backend b = {.heavy_y = true};
    CHECK(prepare(&s, "hy\302\255phenation", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_liang_context p = context(litryn_allocator_system());
    litryn_hyphenation_report hr;
    litryn_hyphenation_view hv;
    CHECK(discover(&s, litryn_allocator_system(), &p, &hr, &hv));
    CHECK(hr.work.base_duplicates == 1 && hv.candidate_count == 1 &&
          test_candidate_at(&hv, &(size_t){0}, 0).logical_boundary == 8 &&
          test_candidate_at(&hv, &(size_t){0}, 0).word_length == 13);
    size_t authored = SIZE_MAX;
    for (size_t i = 0; i < s.bv.opportunity_count; ++i)
        if (litryn_linebreak_opportunity_at(&s.bv, &(litryn_linebreak_paragraph){0}, i)
                .logical_boundary == 4)
            authored = i;
    CHECK(authored != SIZE_MAX);
    uint64_t before = snapshot(&s);
    const litryn_layout_unit measures[] = {120, 170};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_paragraph_optimizer_request q = {.linebreak = s.breaks.result,
                                                .hyphenation = hr.result,
                                                .max_inline_advance = measures[i],
                                                .resolve_font = font,
                                                .font_user = &b,
                                                .shape = shape,
                                                .shape_user = &b,
                                                .discretionary_policy = transform,
                                                .scoring = {.line_penalty = 10}};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        printf("Liang SHY optimizer measure=%lld lines=%zu first=%zu source=%d width=%lld\n",
               (long long)measures[i], v.line_count,
               litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary,
               litryn_paragraph_optimizer_line_at(v.result, 0).selected.source,
               (long long)litryn_paragraph_optimizer_line_at(v.result, 0).natural_advance);
        CHECK(v.line_count == 2 &&
              litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary ==
                  (i ? 8 : 4));
        CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).selected.source ==
              (i ? LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION : LITRYN_LINE_PLAN_BASE_OPPORTUNITY));
        CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).selected.source_index ==
              (i ? 0 : authored));
        CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens == i &&
              litryn_paragraph_optimizer_paragraph_at(v.result, 0).authored_discretionaries ==
                  1 - i);
        litryn_line_compose_view cv;
        litryn_justification_view jv;
        CHECK(litryn_line_compose_get(v.composition, &cv) == LITRYN_OK);
        CHECK(litryn_justification_get(v.justification, &jv) == LITRYN_OK);
        bool mapped = false;
        for (size_t k = 0; k < cv.mapping_count; ++k)
        {
            const litryn_line_compose_mapping *m = &cv.mappings[k];
            if ((!i && m->origin == LITRYN_LINE_DISCRETIONARY_REPLACEMENT &&
                 m->logical_start == 2 && m->logical_length == 2) ||
                (i && m->origin == LITRYN_LINE_DISCRETIONARY_INSERTION && m->logical_start == 8 &&
                 !m->logical_length))
                mapped = true;
            suite = hash(suite, m->origin);
            suite = hash(suite, m->logical_start);
            suite = hash(suite, m->logical_length);
        }
        CHECK(mapped && snapshot(&s) == before);
        for (size_t k = 0; k < v.line_count; ++k)
        {
            suite = hash(
                suite, litryn_paragraph_optimizer_line_at(v.result, k).selected.consumed_boundary);
            suite = hash(suite, litryn_paragraph_optimizer_line_at(v.result, k).selected.source);
            suite = hash(suite, litryn_paragraph_optimizer_line_at(v.result, k).line_demerits);
            suite = hash(suite, (uint64_t)jv.lines[k].final_advance);
        }
        for (size_t k = 0; k < cv.display_length; ++k)
            suite = hash(suite, cv.display_utf8[k]);
        litryn_paragraph_optimizer_destroy(r.result);
    }
    litryn_hyphenation_destroy(hr.result);
    cleanup(&s);
    return true;
}

#endif
static bool locality(void)
{
    const size_t counts[] = {0, 100, 1000};
    uint64_t expected = 0;
    uint64_t opt_expected = 0;
    size_t allocations = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < counts[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        memcpy(text + used, "hyphenation", 11);
        used += 11;
        for (size_t i = 0; i < counts[n]; ++i)
        {
            memcpy(text + used, "\n\nother", 7);
            used += 7;
        }
        text[used] = 0;
        setup s = {0};
        backend b = {0};
        CHECK(create(&s.f, text, 1));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = counts[n]};
        tq.path = &path;
        tq.path_length = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        /* Lower immutable chain outlives source/CST. */
        litryn_source_destroy(s.f.source);
        s.f.source = NULL;
        litryn_syntax_tree_destroy(s.f.syntax);
        s.f.syntax = NULL;
        litryn_token_stream_destroy(s.f.tokens);
        s.f.tokens = NULL;
        test_allocator_state a = {0};
        litryn_hyphenation_liang_context p = context(test_allocator_make(&a));
        litryn_hyphenation_report r;
        litryn_hyphenation_view v;
        CHECK(discover(&s, test_allocator_make(&a), &p, &r, &v));
        uint64_t f = fingerprint(&v, &r.work, &p.work);
        uint64_t of = 0;
#ifdef LITRYN_TEST_OPTIMIZER
        CHECK(optimize(&s, r.result, &b, &of));
#endif
        if (!n)
        {
            expected = f;
            opt_expected = of;
            allocations = a.attempts;
        }
        CHECK(f == expected && of == opt_expected && allocations == a.attempts);
        printf("Liang unrelated=%zu allocations=%zu fingerprint=%016llx optimizer=%016llx\n",
               counts[n], a.attempts, (unsigned long long)f, (unsigned long long)of);
        litryn_hyphenation_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        cleanup(&s);
    }
    suite = hash(suite, expected);
    suite = hash(suite, opt_expected);
    return true;
}

static bool allocation(void)
{
    litryn_hyphenation_liang_work ordinary = {0};
    size_t ordinary_attempts = 0;
    for (unsigned variant = 0; variant < 2; ++variant)
    {
        char word[8703];
        size_t used = 0;
        size_t markers = 0;
        for (size_t i = 0; i < 8192; ++i)
        {
            if (variant && i && i % 32 == 0)
            {
                word[used++] = (char)0xc2;
                word[used++] = (char)0xad;
                ++markers;
            }
            word[used++] = 'a';
        }
        word[used] = 0;
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, word, 0, &b, LITRYN_TYPESETTING_AUTO));
        test_allocator_state a = {0};
        litryn_hyphenation_liang_context p = context(test_allocator_make(&a));
        litryn_hyphenation_report r;
        litryn_hyphenation_view v;
        CHECK(discover(&s, test_allocator_make(&a), &p, &r, &v));
        size_t attempts = a.attempts;
        uint64_t f = fingerprint(&v, &r.work, &p.work);
        CHECK(p.work.peak_word == 8192 && p.work.transitions <= 8194 * 9 && attempts < 32);
        CHECK(p.work.words == 1 && p.work.symbols == 8192 && p.work.graphemes == 8192 + markers);
        if (!variant)
        {
            ordinary = p.work;
            ordinary_attempts = attempts;
        }
        CHECK(p.work.transitions == ordinary.transitions && p.work.overlays == ordinary.overlays &&
              p.work.exception_lookups == ordinary.exception_lookups &&
              attempts == ordinary_attempts);
        litryn_hyphenation_destroy(r.result);
        CHECK(!a.live_count);
        for (size_t i = 1; i <= attempts; ++i)
        {
            a = (test_allocator_state){.fail_on_attempt = i};
            p = context(test_allocator_make(&a));
            litryn_hyphenation_request q = {.linebreak = s.breaks.result,
                                            .provider = litryn_hyphenation_liang_provide,
                                            .provider_user = &p};
            litryn_hyphenation_report sentinel;
            memset(&sentinel, 0xa5, sizeof(sentinel));
            r = sentinel;
            CHECK(litryn_hyphenation_discover(test_allocator_make(&a), &q, &r) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
        }
        a = (test_allocator_state){0};
        p = context(test_allocator_make(&a));
        CHECK(discover(&s, test_allocator_make(&a), &p, &r, &v));
        CHECK(f == fingerprint(&v, &r.work, &p.work));
        printf("Liang word=8192 SHYs=%zu allocations=%zu transitions=%llu peak=%llu "
               "fingerprint=%016llx\n",
               markers, attempts, (unsigned long long)p.work.transitions,
               (unsigned long long)p.work.peak_word, (unsigned long long)f);
        suite = hash(suite, f);
        litryn_hyphenation_destroy(r.result);
        CHECK(!a.live_count);
        cleanup(&s);
    }
    return true;
}

/* The breaks of one en-us word under a paragraph's rules and a document's exceptions. */
static bool word_breaks(const char *word, litryn_hyphenation_liang_rules rules,
                        litryn_hyphenation_liang_exceptions *exceptions, size_t count,
                        const size_t *breaks)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, word, 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_liang_context p = context(litryn_allocator_system());
    p.rules = rules;
    p.exceptions = exceptions;
    litryn_hyphenation_report r;
    litryn_hyphenation_view v;
    CHECK(discover(&s, litryn_allocator_system(), &p, &r, &v));
    if (v.candidate_count != count)
        fprintf(stderr, "%s: %zu breaks, expected %zu\n", word, v.candidate_count, count);
    CHECK(v.candidate_count == count);
    for (size_t j = 0; j < count; ++j)
        CHECK(test_candidate_at(&v, &(size_t){0}, j).logical_boundary == breaks[j]);
    litryn_hyphenation_destroy(r.result);
    cleanup(&s);
    return true;
}

/* A paragraph's word rules and a document's exceptions (LANGUAGE "Hyphenation rules"): the
 * rules replace the pack's minima and leave short or capitalized words whole; an exception,
 * folded, replaces the patterns and the pack's own exceptions, still under the rules; a language
 * without a pack is dropped; every allocation failure of the table is clean. */
static bool document_rules(void)
{
    static const litryn_hyphenation_liang_rules none = {0};
    /* hy-phen-ation, from the patterns. */
    CHECK(word_breaks("hyphenation", none, NULL, 2, (const size_t[]){2, 6}));
    CHECK(word_breaks("hyphenation", (litryn_hyphenation_liang_rules){.before = 3}, NULL, 1,
                      (const size_t[]){6}));
    CHECK(word_breaks("hyphenation", (litryn_hyphenation_liang_rules){.after = 6}, NULL, 1,
                      (const size_t[]){2}));
    CHECK(word_breaks("hyphenation", (litryn_hyphenation_liang_rules){.min_word = 12}, NULL, 0,
                      NULL));
    CHECK(word_breaks("hyphenation", (litryn_hyphenation_liang_rules){.min_word = 11}, NULL, 2,
                      (const size_t[]){2, 6}));
    CHECK(word_breaks("Hyphenation", (litryn_hyphenation_liang_rules){.capitals_whole = true}, NULL,
                      0, NULL));
    CHECK(word_breaks("hyphenation", (litryn_hyphenation_liang_rules){.capitals_whole = true}, NULL,
                      2, (const size_t[]){2, 6}));
    /* "as-so-ciate" is the pack's own exception; the document's comes first. A language without
     * a pack ("xx") folds nothing; a word with a letter en-us does not read ("Zürich") never
     * matches. */
    static const unsigned char canonical[] = "en-us\0hyphe-nation\0Asso-ciate\0table\0"
                                             "Z\303\274-rich\0\0xx\0hy-phenation\0\0";
    litryn_hyphenation_liang_exceptions *e = NULL;
    CHECK(litryn_hyphenation_liang_exceptions_create(litryn_allocator_system(), canonical,
                                                     sizeof(canonical) - 1, &e) == LITRYN_OK &&
          e);
    CHECK(word_breaks("hyphenation", none, e, 1, (const size_t[]){5}));
    CHECK(word_breaks("HYPHENATION", none, e, 1, (const size_t[]){5}));
    CHECK(word_breaks("associate", none, e, 1, (const size_t[]){4}));
    CHECK(word_breaks("table", none, e, 0, NULL));
    CHECK(word_breaks("hyphenation", (litryn_hyphenation_liang_rules){.after = 7}, e, 0, NULL));
    CHECK(word_breaks("extraordinary", none, e, 4, (const size_t[]){2, 5, 7, 9}));
    litryn_hyphenation_liang_exceptions_destroy(e);
    /* A list that is not tags and words, each NUL-terminated, is refused. */
    static const unsigned char malformed[] = "en-us\0word\0";
    for (size_t length = 1; length < sizeof(malformed) - 1; ++length)
    {
        CHECK(litryn_hyphenation_liang_exceptions_create(litryn_allocator_system(), malformed,
                                                         length,
                                                         &e) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* Every allocation of the list and of its folding fails cleanly: a failed fold is unobservable
     * and the next match folds again. */
    size_t attempts = 0;
    {
        test_allocator_state a = {0};
        CHECK(litryn_hyphenation_liang_exceptions_create(test_allocator_make(&a), canonical,
                                                         sizeof(canonical) - 1, &e) == LITRYN_OK);
        CHECK(word_breaks("hyphenation", none, e, 1, (const size_t[]){5}));
        attempts = a.attempts;
        litryn_hyphenation_liang_exceptions_destroy(e);
        CHECK(!a.live_count && attempts);
    }
    for (size_t i = 1; i <= attempts; ++i)
    {
        test_allocator_state a = {.fail_on_attempt = i};
        e = NULL;
        const litryn_result made = litryn_hyphenation_liang_exceptions_create(
            test_allocator_make(&a), canonical, sizeof(canonical) - 1, &e);
        CHECK(made == LITRYN_OK || made == LITRYN_ERROR_OUT_OF_MEMORY);
        if (made == LITRYN_OK)
        {
            setup s = {0};
            backend b = {0};
            CHECK(prepare(&s, "hyphenation", 0, &b, LITRYN_TYPESETTING_AUTO));
            litryn_hyphenation_liang_context p = context(litryn_allocator_system());
            p.exceptions = e;
            litryn_hyphenation_request q = {.linebreak = s.breaks.result,
                                            .provider = litryn_hyphenation_liang_provide,
                                            .provider_user = &p};
            litryn_hyphenation_report r;
            CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &q, &r) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            cleanup(&s);
            CHECK(word_breaks("hyphenation", none, e, 1, (const size_t[]){5}));
            litryn_hyphenation_liang_exceptions_destroy(e);
        }
        else
        {
            CHECK(!e);
        }
        CHECK(!a.live_count && !a.metadata_error);
    }
    printf("Liang rules and document exceptions allocations=%zu PASS\n", attempts);
    return true;
}

static litryn_result reject_emit(void *user, size_t start, size_t length, size_t boundary)
{
    (void)user;
    (void)start;
    (void)length;
    (void)boundary;
    return LITRYN_ERROR_OUT_OF_MEMORY;
}

static bool callback_errors(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "hyphenation", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_provider_request q = {.language = "en-us",
                                             .language_length = 5,
                                             .logical_length = 11,
                                             .utf8 = text_at(&s.text, 0),
                                             .typesetting = &s.tv,
                                             .scalar_count = s.tv.scalar_count,
                                             .grapheme_count = s.tv.grapheme_count};
    test_allocator_state a = {0};
    litryn_hyphenation_liang_context p = context(test_allocator_make(&a));
    bool available = false;
    CHECK(litryn_hyphenation_liang_provide(&p, &q, reject_emit, NULL, &available) ==
          LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(!available && !p.work.calls && !a.live_count);
    q.logical_length = SIZE_MAX;
    CHECK(litryn_hyphenation_liang_provide(&p, &q, reject_emit, NULL, &available) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    q.logical_length = 11;
    q.first_grapheme = SIZE_MAX;
    CHECK(litryn_hyphenation_liang_provide(&p, &q, reject_emit, NULL, &available) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    q.first_grapheme = 0;
    p.work.calls = UINT64_MAX;
    CHECK(litryn_hyphenation_liang_provide(&p, &q, reject_emit, NULL, &available) ==
          LITRYN_ERROR_LIMIT);
    CHECK(!available && !a.live_count && p.work.calls == UINT64_MAX);
    cleanup(&s);
    return true;
}

/* A host's loader for one language's bytes, as given: LOADED with them, or the stated answer. */
typedef struct given_pack
{
    const char *language;
    const unsigned char *bytes;
    size_t length;
    litryn_hyphenation_liang_supply answer;
    litryn_result refusal;
    size_t asked;
} given_pack;

static litryn_result give_pack(void *user, const char *file, size_t length, litryn_vector *bytes,
                               litryn_hyphenation_liang_supply *out)
{
    given_pack *g = user;
    ++g->asked;
    if (g->refusal != LITRYN_OK)
        return g->refusal;
    /* The registry asks for a language's patterns by `<tag>.hyph`. */
    *out = strlen(g->language) + 5 == length && !memcmp(g->language, file, length - 5) &&
                   !memcmp(file + length - 5, ".hyph", 5)
               ? g->answer
               : LITRYN_HYPHENATION_LIANG_ABSENT;
    return *out == LITRYN_HYPHENATION_LIANG_LOADED
               ? litryn_vector_append(bytes, g->bytes, g->length)
               : LITRYN_OK;
}

/* The candidates of one word in `language` through a registry, or none when its pack is not had. */
static bool pack_breaks(litryn_hyphenation_liang_registry *g, const char *language,
                        const char *word, size_t *count, litryn_result *status)
{
    setup s = {0};
    backend b = {0};
    CHECK(create(&s.f, word, 0));
    litryn_typography_request tq = request_for(&s.f);
    tq.baseline.language = language;
    tq.baseline.language_length = strlen(language);
    litryn_typography_resolution tr;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    s.typography = tr.result;
    CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_liang_context p = {.allocator = litryn_allocator_system(), .registry = g};
    litryn_hyphenation_request q = {.linebreak = s.breaks.result,
                                    .provider = litryn_hyphenation_liang_provide,
                                    .provider_user = &p};
    litryn_hyphenation_report r;
    *status = litryn_hyphenation_discover(litryn_allocator_system(), &q, &r);
    *count = SIZE_MAX;
    if (*status == LITRYN_OK)
    {
        litryn_hyphenation_view v;
        CHECK(litryn_hyphenation_get(r.result, &v) == LITRYN_OK && v.span_count == 1);
        *count = test_span_at(&v, &(size_t){0}, 0).available ? v.candidate_count : SIZE_MAX;
        litryn_hyphenation_destroy(r.result);
    }
    cleanup(&s);
    return true;
}

/* Reads `bytes` as language's pack through a fresh registry: its state after one word. */
static litryn_hyphenation_liang_supply read_as(const char *language, const unsigned char *bytes,
                                               size_t length)
{
    given_pack given = {.language = language,
                        .bytes = bytes,
                        .length = length,
                        .answer = LITRYN_HYPHENATION_LIANG_LOADED};
    litryn_hyphenation_liang_registry *g = NULL;
    if (litryn_hyphenation_liang_registry_create(litryn_allocator_system(), give_pack, &given,
                                                 &g) != LITRYN_OK)
        return LITRYN_HYPHENATION_LIANG_UNASKED;
    size_t count = 0;
    litryn_result status = LITRYN_OK;
    const bool ran = pack_breaks(g, language, "abcdefghij", &count, &status);
    const litryn_hyphenation_liang_supply state =
        ran && status == LITRYN_OK
            ? litryn_hyphenation_liang_registry_state(g, language, strlen(language))
            : LITRYN_HYPHENATION_LIANG_UNASKED;
    litryn_hyphenation_liang_registry_destroy(g);
    return state;
}

/* Packs on first use (TEXT_COMPOSITION "Packs on first use"): the loader is asked once per
 * language; absent and unavailable packs are told apart and set nothing; the files asked for are
 * listed by name; a retry forgets only the unavailable and advances the generation; a refused load
 * records nothing; every allocation fails cleanly; and a pack whose bytes are damaged anywhere, cut
 * short, for another language or not of this format is unavailable, never misread. */
static bool packs(void)
{
    const unsigned char *da = NULL;
    size_t da_length = 0;
    for (size_t i = 0; i < test_hyphenation_pack_count(); ++i)
    {
        const unsigned char *bytes;
        size_t length;
        if (!strcmp(test_hyphenation_pack(i, &bytes, &length), "da"))
        {
            da = bytes;
            da_length = length;
        }
    }
    CHECK(da && da_length > 40);
    given_pack given = {.language = "da",
                        .bytes = da,
                        .length = da_length,
                        .answer = LITRYN_HYPHENATION_LIANG_LOADED};
    litryn_hyphenation_liang_registry *g = NULL;
    CHECK(litryn_hyphenation_liang_registry_create(litryn_allocator_system(), NULL, NULL, &g) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !g);
    CHECK(litryn_hyphenation_liang_registry_create(litryn_allocator_system(), give_pack, &given,
                                                   &g) == LITRYN_OK);
    size_t count = 0;
    litryn_result status = LITRYN_OK;
    CHECK(litryn_hyphenation_liang_registry_state(g, "da", 2) == LITRYN_HYPHENATION_LIANG_UNASKED);
    CHECK(pack_breaks(g, "da", "k\303\270benhavn", &count, &status) && status == LITRYN_OK &&
          count == 2 && given.asked == 1);
    CHECK(pack_breaks(g, "da", "\303\246bler", &count, &status) && status == LITRYN_OK &&
          count == 1 && given.asked == 1);
    CHECK(litryn_hyphenation_liang_registry_state(g, "da", 2) == LITRYN_HYPHENATION_LIANG_LOADED);
    /* No pack in the release: asked once, never again, and not forgotten by a retry. */
    CHECK(pack_breaks(g, "sv", "abcdefghij", &count, &status) && status == LITRYN_OK &&
          count == SIZE_MAX && given.asked == 2);
    CHECK(litryn_hyphenation_liang_registry_state(g, "sv", 2) == LITRYN_HYPHENATION_LIANG_ABSENT);
    CHECK(!litryn_hyphenation_liang_registry_retry(g) &&
          !litryn_hyphenation_liang_registry_generation(g));
    /* What was asked for, by file name whichever was asked first, the read one with the digest it
     * ends with. */
    const litryn_line_dictionary *list = NULL;
    CHECK(litryn_hyphenation_liang_words(g, "thai", &list) == LITRYN_OK && !list);
    CHECK(pack_breaks(g, "af", "abcdefghij", &count, &status) && status == LITRYN_OK);
    litryn_hyphenation_liang_file file = {0};
    static const char *const names[] = {"af.hyph", "da.hyph", "sv.hyph", "thai.words"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
    {
        CHECK(litryn_hyphenation_liang_registry_next(g, &file) && !strcmp(file.name, names[i]));
        CHECK(i == 1 ? file.state == LITRYN_HYPHENATION_LIANG_LOADED &&
                           !memcmp(file.digest, da + da_length - 32, 32)
                     : file.state == LITRYN_HYPHENATION_LIANG_ABSENT && !file.digest);
    }
    CHECK(!litryn_hyphenation_liang_registry_next(g, &file));
    /* In the release but not to be had: unavailable until a retry, then asked again. */
    given_pack offline = {.language = "nb", .answer = LITRYN_HYPHENATION_LIANG_UNAVAILABLE};
    litryn_hyphenation_liang_registry *h = NULL;
    CHECK(litryn_hyphenation_liang_registry_create(litryn_allocator_system(), give_pack, &offline,
                                                   &h) == LITRYN_OK);
    CHECK(pack_breaks(h, "nb", "abcdefghij", &count, &status) && status == LITRYN_OK &&
          count == SIZE_MAX && offline.asked == 1);
    CHECK(pack_breaks(h, "nb", "abcdefghij", &count, &status) && offline.asked == 1);
    CHECK(litryn_hyphenation_liang_registry_state(h, "nb", 2) ==
          LITRYN_HYPHENATION_LIANG_UNAVAILABLE);
    file = (litryn_hyphenation_liang_file){0};
    CHECK(litryn_hyphenation_liang_registry_next(h, &file) && !strcmp(file.name, "nb.hyph") &&
          file.state == LITRYN_HYPHENATION_LIANG_UNAVAILABLE && !file.digest &&
          !litryn_hyphenation_liang_registry_next(h, &file));
    CHECK(litryn_hyphenation_liang_registry_retry(h) &&
          litryn_hyphenation_liang_registry_generation(h) == 1 &&
          litryn_hyphenation_liang_registry_state(h, "nb", 2) == LITRYN_HYPHENATION_LIANG_UNASKED);
    file = (litryn_hyphenation_liang_file){0};
    CHECK(!litryn_hyphenation_liang_registry_next(h, &file));
    CHECK(!litryn_hyphenation_liang_registry_retry(h) &&
          litryn_hyphenation_liang_registry_generation(h) == 1);
    /* A refused load fails the composition that asked and records nothing. */
    offline.refusal = LITRYN_ERROR_OUT_OF_MEMORY;
    CHECK(pack_breaks(h, "nb", "abcdefghij", &count, &status) &&
          status == LITRYN_ERROR_OUT_OF_MEMORY && offline.asked == 2);
    CHECK(litryn_hyphenation_liang_registry_state(h, "nb", 2) == LITRYN_HYPHENATION_LIANG_UNASKED);
    offline.refusal = LITRYN_OK;
    offline.answer = LITRYN_HYPHENATION_LIANG_UNASKED;
    CHECK(pack_breaks(h, "nb", "abcdefghij", &count, &status) &&
          status == LITRYN_ERROR_INVALID_ARGUMENT && offline.asked == 3);
    litryn_hyphenation_liang_registry_destroy(h);
    litryn_hyphenation_liang_registry_destroy(g);
    /* Every allocation of a registry and of reading a pack fails cleanly, and asks again. */
    size_t attempts = 0;
    for (size_t i = 0;; ++i)
    {
        test_allocator_state a = {.fail_on_attempt = i};
        given.asked = 0;
        g = NULL;
        litryn_result made = litryn_hyphenation_liang_registry_create(test_allocator_make(&a),
                                                                      give_pack, &given, &g);
        if (made == LITRYN_OK)
        {
            CHECK(pack_breaks(g, "da", "k\303\270benhavn", &count, &status));
            made = status;
            CHECK(status != LITRYN_OK ||
                  (count == 2 && litryn_hyphenation_liang_registry_state(g, "da", 2) ==
                                     LITRYN_HYPHENATION_LIANG_LOADED));
            CHECK(status == LITRYN_OK || litryn_hyphenation_liang_registry_state(g, "da", 2) ==
                                             LITRYN_HYPHENATION_LIANG_UNASKED);
            litryn_hyphenation_liang_registry_destroy(g);
        }
        CHECK(!a.live_count && !a.metadata_error);
        CHECK(made == LITRYN_OK || made == LITRYN_ERROR_OUT_OF_MEMORY);
        if (made == LITRYN_OK)
        {
            CHECK(i == 0 || i > a.attempts);
            attempts = a.attempts;
            if (i)
                break;
        }
    }
    /* Damage: every byte changed, its digest made again (so the structure itself is read), every
     * length cut short, and another language's name. None is misread or crashes. */
    unsigned char *copy = malloc(da_length);
    CHECK(copy);
    size_t loaded = 0;
    for (size_t i = 0; i < da_length - 32; ++i)
    {
        memcpy(copy, da, da_length);
        copy[i] ^= (unsigned char)(i % 7 == 0 ? 0x80 : 1u << (i % 7));
        CHECK(read_as("da", copy, da_length) == LITRYN_HYPHENATION_LIANG_UNAVAILABLE);
        CHECK(litryn_resource_digest(copy, da_length - 32, copy + da_length - 32) == LITRYN_OK);
        const litryn_hyphenation_liang_supply state = read_as("da", copy, da_length);
        CHECK(state == LITRYN_HYPHENATION_LIANG_UNAVAILABLE ||
              state == LITRYN_HYPHENATION_LIANG_LOADED);
        loaded += state == LITRYN_HYPHENATION_LIANG_LOADED;
    }
    for (size_t length = 0; length < da_length; length += 1 + length / 64)
        CHECK(read_as("da", da, length) == LITRYN_HYPHENATION_LIANG_UNAVAILABLE);
    CHECK(read_as("da", da, da_length) == LITRYN_HYPHENATION_LIANG_LOADED);
    CHECK(read_as("sv", da, da_length) == LITRYN_HYPHENATION_LIANG_UNAVAILABLE);
    free(copy);
    printf("Liang packs on first use allocations=%zu damaged-but-whole=%zu PASS\n", attempts,
           loaded);
    return true;
}

/* Language tags as people write them (TEXT_COMPOSITION "Language tags"): RFC 4647 lookup over
 * the release's table, without regard to case, a single-letter subtag dropped with the one after
 * it; a tag no row matches finds no pack and never asks the loader; text in a bare language, a
 * region or a private-use variant hyphenates with the pack it finds, which the loader is asked
 * for once by its own tag; and a document's exceptions listed for one tag reach every tag finding
 * the same pack. */
static bool lookup(void)
{
    static const char *const cases[][2] = {{"de", "de-1996"},
                                           {"DE-ch", "de-1996"},
                                           {"de-CH-1901", "de-ch-1901"},
                                           {"de-AT", "de-1996"},
                                           {"de-1901", "de-1901"},
                                           {"en", "en-us"},
                                           {"en-US", "en-us"},
                                           {"en-GB", "en-gb"},
                                           {"en-AU", "en-gb"},
                                           {"en-nz", "en-gb"},
                                           {"en-US-x-foo", "en-us"},
                                           {"el", "el-monoton"},
                                           {"el-polyton", "el-polyton"},
                                           {"no", "nb"},
                                           {"no-NO", "nb"},
                                           {"sr", "sr-cyrl"},
                                           {"sr-Cyrl", "sr-cyrl"},
                                           {"sr-Latn", "sh-latn"},
                                           {"sr-Latn-RS", "sh-latn"},
                                           {"mn", "mn-cyrl"},
                                           {"mn-Cyrl-x-lmc", "mn-cyrl"},
                                           {"fi-x-school", "fi-x-school"},
                                           {"fi-x-other", "fi"},
                                           {"pt-BR", "pt"},
                                           {"zh-Latn-pinyin", "zh-latn-pinyin"},
                                           {"am", "mul-ethi"},
                                           {"da-DK", "da"},
                                           {"ja", NULL},
                                           {"zh", NULL},
                                           {"zh-Hans", NULL},
                                           {"x-de", NULL},
                                           {"d", NULL},
                                           {"", NULL},
                                           {"dee", NULL},
                                           {"e", NULL},
                                           {"zz-de", NULL}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        const char *found = litryn_hyphenation_liang_pack(cases[i][0], strlen(cases[i][0]));
        if (!found != !cases[i][1] || (found && strcmp(found, cases[i][1])))
            fprintf(stderr, "lookup %s: %s\n", cases[i][0], found ? found : "none");
        CHECK(!found == !cases[i][1] && (!found || !strcmp(found, cases[i][1])));
    }
    CHECK(!litryn_hyphenation_liang_pack(NULL, 0) && !litryn_hyphenation_liang_pack("de", 0));
    /* Only the tag's own bytes count: "de-1996" cut to two is German's row. */
    CHECK(!strcmp(litryn_hyphenation_liang_pack("de-1996", 2), "de-1996"));
    const unsigned char *da = NULL;
    size_t da_length = 0;
    for (size_t i = 0; i < test_hyphenation_pack_count(); ++i)
    {
        const unsigned char *bytes;
        size_t length;
        if (!strcmp(test_hyphenation_pack(i, &bytes, &length), "da"))
        {
            da = bytes;
            da_length = length;
        }
    }
    given_pack given = {.language = "da",
                        .bytes = da,
                        .length = da_length,
                        .answer = LITRYN_HYPHENATION_LIANG_LOADED};
    litryn_hyphenation_liang_registry *g = NULL;
    CHECK(da && litryn_hyphenation_liang_registry_create(litryn_allocator_system(), give_pack,
                                                         &given, &g) == LITRYN_OK);
    size_t count = 0;
    litryn_result status = LITRYN_OK;
    CHECK(litryn_hyphenation_liang_registry_state(g, "da-DK", 5) ==
          LITRYN_HYPHENATION_LIANG_UNASKED);
    CHECK(pack_breaks(g, "da-DK", "k\303\270benhavn", &count, &status) && status == LITRYN_OK &&
          count == 2 && given.asked == 1);
    CHECK(pack_breaks(g, "da", "k\303\270benhavn", &count, &status) && status == LITRYN_OK &&
          count == 2 && given.asked == 1);
    CHECK(litryn_hyphenation_liang_registry_state(g, "da-x-old", 8) ==
          LITRYN_HYPHENATION_LIANG_LOADED);
    CHECK(pack_breaks(g, "ja", "k\303\270benhavn", &count, &status) && status == LITRYN_OK &&
          count == SIZE_MAX && given.asked == 1);
    CHECK(litryn_hyphenation_liang_registry_state(g, "ja", 2) == LITRYN_HYPHENATION_LIANG_ABSENT);
    litryn_hyphenation_liang_registry_destroy(g);
    /* Words listed for `en` reach text in en-US and en-us-x-foo, whose pack is en-us; words
     * listed for en-GB reach none of it. */
    static const unsigned char canonical[] = "en\0hyphe-nation\0\0en-gb\0hyp-henation\0\0";
    litryn_hyphenation_liang_exceptions *e = NULL;
    CHECK(litryn_hyphenation_liang_exceptions_create(litryn_allocator_system(), canonical,
                                                     sizeof(canonical) - 1, &e) == LITRYN_OK);
    CHECK(
        word_breaks("hyphenation", (litryn_hyphenation_liang_rules){0}, e, 1, (const size_t[]){5}));
    litryn_hyphenation_liang_exceptions_destroy(e);
    printf("Liang language lookup cases=%zu PASS\n", sizeof(cases) / sizeof(*cases));
    return true;
}

int main(void)
{
    if (!real_words() || !logical_words() || !transparency() || !boundaries() || !locality() ||
        !allocation() || !callback_errors() || !document_rules() || !packs() || !lookup())
        return 1;
#ifdef LITRYN_TEST_OPTIMIZER
    if (!optimize_authored_word())
        return 1;
#endif
    printf("Liang suite fingerprint=%016llx\n", (unsigned long long)suite);
    return 0;
}
