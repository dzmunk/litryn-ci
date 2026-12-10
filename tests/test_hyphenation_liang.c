#include "authored_reuse.h"
#include "hyphenation_liang.h"
#ifdef LITRYN_TEST_OPTIMIZER
#include "paragraph_optimizer.h"
#endif
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "test.h"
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
            if ((q->utf8[q->logical_start + i] & 0xc0) != 0x80)
                glyphs[count++] = (litryn_typesetting_shaper_glyph){
                    .glyph = q->utf8[q->logical_start + i],
                    .cluster_start = i,
                    .x_advance = b->heavy_y && q->utf8[q->logical_start + i] == 'y' ? 100 : 10};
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
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s->shaped.result, &s->breaks) ==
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
        const litryn_hyphenation_span *s = &v->spans[i];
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
        H(s->language.length);
    }
    for (size_t i = 0; i < v->candidate_count; ++i)
    {
        const litryn_hyphenation_candidate *c = &v->candidates[i];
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
    H(p->english_spans);
    H(p->danish_spans);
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
    const void *arrays[] = {s->text.utf8, s->tv.scalars, s->tv.graphemes, s->tv.runs,
                            s->bv.opportunities};
    const size_t sizes[] = {s->text.utf8_length, s->tv.scalar_count * sizeof(*s->tv.scalars),
                            s->tv.grapheme_count * sizeof(*s->tv.graphemes),
                            s->tv.run_count * sizeof(*s->tv.runs),
                            s->bv.opportunity_count * sizeof(*s->bv.opportunities)};
    for (size_t i = 0; i < 5; ++i)
        for (size_t j = 0; j < sizes[i]; ++j)
            h = hash(h, ((const unsigned char *)arrays[i])[j]);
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
    return (litryn_hyphenation_liang_context){.allocator = a,
                                              .registry = litryn_hyphenation_liang_builtin()};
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
        CHECK(v.candidate_count == c->count && v.span_count == 1 && v.spans[0].available);
        for (size_t j = 0; j < c->count; ++j)
            CHECK(v.candidates[j].logical_boundary == c->breaks[j] &&
                  v.candidates[j].word_start == 0 &&
                  v.candidates[j].word_length == strlen(c->word));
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
              !memcmp(s.text.utf8, c->text, s.text.utf8_length));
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
                if (s.bv.opportunities[k].logical_boundary == c->emissions[j][2])
                    base = true;
            if (base)
            {
                ++duplicates;
                continue;
            }
            CHECK(kept < v.candidate_count);
            const litryn_hyphenation_candidate *candidate = &v.candidates[kept++];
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
            CHECK(v.candidates[0].logical_boundary == 2 && v.candidates[1].logical_boundary == 5 &&
                  v.candidates[2].logical_boundary == 7);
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
                           "hyphenation\\newline{}hyphenation",
                           "hyphenation\n\nhyphenation",
                           "hyphenation\\format(language: \"da\"){københavn}\\format(language: "
                           "\"xx\"){hyphenation}hyphenation",
                           "\\format(language: \"en\"){hyphenation}\\format(language: "
                           "\"en-gb\"){hyphenation}\\format(language: \"da-dk\"){københavn}",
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
            CHECK(p.work.english_spans == 2 && p.work.danish_spans == 1 && p.work.unavailable == 1);
        if (i == 5)
            CHECK(p.work.unavailable == 3);
        if (i == 6)
            CHECK(!p.work.calls);
        if (i == 7)
        {
            CHECK(r.work.base_duplicates == 1);
            CHECK(v.candidates[0].logical_boundary == 8 && v.candidates[0].word_start == 0 &&
                  v.candidates[0].word_length == 13);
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
    if (q->trigger == LITRYN_LINE_DISCRETIONARY_AUTOMATIC_HYPHENATION && !q->has_word_context)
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
    CHECK(v.paragraphs[0].automatic_hyphens == 1 && v.line_count == 2);
    CHECK(v.lines[0].selected.consumed_boundary == 6 && v.lines[0].selected.source_index == 1);
    CHECK(v.lines[0].selected.word_start == 0 && v.lines[0].selected.word_length == 11);
    CHECK(v.lines[0].natural_advance == 70 && v.lines[1].natural_advance == 50);
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_get(v.composition, &cv) == LITRYN_OK);
    bool insertion = false;
    for (size_t i = 0; i < cv.mapping_count; ++i)
        if (cv.mappings[i].origin == LITRYN_LINE_DISCRETIONARY_INSERTION)
            insertion = true;
    CHECK(insertion && cv.display_length == 14 && !memcmp(cv.display_utf8, "hyphen‐ation", 14));
    CHECK(s->text.utf8_length == 11 && !memcmp(s->text.utf8, "hyphenation", 11));
    litryn_justification_view jv;
    CHECK(litryn_justification_get(v.justification, &jv) == LITRYN_OK && jv.line_count == 2);
    uint64_t f = 0;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        f = hash(f, v.lines[i].selected.consumed_boundary);
        f = hash(f, v.lines[i].selected.source);
        f = hash(f, v.lines[i].line_demerits);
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
          hv.candidates[0].logical_boundary == 8 && hv.candidates[0].word_length == 13);
    size_t authored = SIZE_MAX;
    for (size_t i = 0; i < s.bv.opportunity_count; ++i)
        if (s.bv.opportunities[i].logical_boundary == 4)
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
               (long long)measures[i], v.line_count, v.lines[0].selected.consumed_boundary,
               v.lines[0].selected.source, (long long)v.lines[0].natural_advance);
        CHECK(v.line_count == 2 && v.lines[0].selected.consumed_boundary == (i ? 8 : 4));
        CHECK(v.lines[0].selected.source ==
              (i ? LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION : LITRYN_LINE_PLAN_BASE_OPPORTUNITY));
        CHECK(v.lines[0].selected.source_index == (i ? 0 : authored));
        CHECK(v.paragraphs[0].automatic_hyphens == i &&
              v.paragraphs[0].authored_discretionaries == 1 - i);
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
            suite = hash(suite, v.lines[k].selected.consumed_boundary);
            suite = hash(suite, v.lines[k].selected.source);
            suite = hash(suite, v.lines[k].line_demerits);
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
                                             .utf8 = s.text.utf8,
                                             .utf8_length = 11,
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

int main(void)
{
    if (!real_words() || !logical_words() || !transparency() || !boundaries() || !locality() ||
        !allocation() || !callback_errors())
        return 1;
#ifdef LITRYN_TEST_OPTIMIZER
    if (!optimize_authored_word())
        return 1;
#endif
    printf("Liang suite fingerprint=%016llx\n", (unsigned long long)suite);
    return 0;
}
