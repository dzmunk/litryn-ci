#include "authored_reuse.h"
#include "lineflow.h"
#include "lineflow_internal.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "paragraph_records.h"
#include "shaping_records.h"
#include "test.h"
#include "text_itemize.h"
#include "utf8.h"
#include <SheenBidi/SheenBidi.h>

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
    bool combined, empty, zero, negative, nonmonotonic, multiple, partial_cluster;
    bool far; /* Each glyph has the widest advance a face can give. */
    size_t unsafe_at;
    litryn_u32 upem;
    unsigned seed;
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
    litryn_typesetting_shaper_glyph g[8192];
    size_t n = 0;
    size_t start = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < q->logical_length; ++i)
        if (litryn_utf8_decode_byte(&decoder, litryn_typesetting_shape_text(q)[i]))
        {
            if (n >= 8190)
                return LITRYN_ERROR_LIMIT;
            litryn_u32 cp = litryn_utf8_decoded_scalar(&decoder);
            int64_t advance = b->zero || cp == 0xad || cp == 0x200b ? 0 : 10;
            if (b->far)
                advance = INT32_MAX;
            if (b->negative)
                advance = -advance;
            if (b->nonmonotonic)
            {
                const int64_t a[] = {30, -10, -30, 10, 20};
                if (q->logical_start + start < 5)
                    advance = a[q->logical_start + start];
            }
            if (b->seed != 0)
                advance = (int64_t)(((q->logical_start + start) * 1103515245U + b->seed) % 61) - 30;
            size_t cluster = b->combined ? 0 : start;
            if (b->partial_cluster && start < 4)
                cluster = 0;
            g[n++] = (litryn_typesetting_shaper_glyph){
                .glyph = cp,
                .x_advance = advance,
                .cluster_start = cluster,
                .flags = b->unsafe_at != 0 && q->logical_start + start == b->unsafe_at
                             ? LITRYN_TYPESETTING_UNSAFE_TO_BREAK
                             : 0};
            if (b->multiple)
            {
                g[n - 1].x_advance = 4;
                g[n] = g[n - 1];
                g[n++].x_advance = 6;
            }
            start = i + 1;
        }
    if (b->empty)
        n = 0;
    if (q->direction == LITRYN_TYPESETTING_RTL)
        for (size_t i = 0; i < n / 2; ++i)
        {
            litryn_typesetting_shaper_glyph t = g[i];
            g[i] = g[n - 1 - i];
            g[n - 1 - i] = t;
        }
    *accepted = true;
    return emit(sink, g, n, b->upem ? b->upem : 1, 0);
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
    CHECK(test_fill_breaks(&s->shaped, &s->tv));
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
    litryn_typesetting_destroy(s->shaped.result);
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
}

static bool execute(setup *s, litryn_layout_unit max, litryn_lineflow_report *r,
                    litryn_lineflow_view *v)
{
    litryn_lineflow_request q = {.typesetting = s->shaped.result, .max_inline_advance = max};
    CHECK(litryn_lineflow_build(litryn_allocator_system(), &q, r) == LITRYN_OK);
    if (r->outcome != LITRYN_LINEFLOW_READY)
        fprintf(stderr, "flow refusal %d line %zu boundary %zu\n", r->outcome, r->line_start,
                r->boundary);
    CHECK(r->outcome == LITRYN_LINEFLOW_READY && r->result != NULL);
    CHECK(litryn_lineflow_get(r->result, v) == LITRYN_OK);
    CHECK(v->typesetting == s->shaped.result);
    return true;
}

static bool metrics(void)
{
    const struct
    {
        litryn_u64 n, d;
        int64_t expected;
    } cases[] = {
        {1, 1, LITRYN_LAYOUT_ONE_INCH},
        {1, UINT64_C(8589934592), 0},
        {3, UINT64_C(8589934592), 2},
        {5, UINT64_C(8589934592), 2},
        {1, UINT64_C(17179869184), 0},
        {3, UINT64_C(17179869184), 1},
        {UINT64_MAX, UINT64_MAX - 1, LITRYN_LAYOUT_ONE_INCH},
        {INT64_MAX, UINT64_C(4294967296), INT64_MAX},
        {UINT64_C(6148914691236517205), UINT64_C(2863311531), INT64_C(9223372035781033984)}};

    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
    {
        litryn_quantity_length l = {
            .absolute = {.numerator = cases[i].n, .denominator = cases[i].d},
            .em = {.denominator = 1}};
        litryn_layout_unit out = -7;
        CHECK(litryn_layout_from_length(l, &out) == LITRYN_OK);
        CHECK(out == cases[i].expected);
    }
    litryn_quantity_length invalid = {
        .absolute = {.numerator = UINT64_C(2147483648), .denominator = 1},
        .em = {.denominator = 1}};
    litryn_layout_unit out = 42;
    CHECK(litryn_layout_from_length(invalid, &out) == LITRYN_ERROR_LIMIT && out == 42);
    invalid.absolute.numerator = 0;
    CHECK(litryn_layout_from_length(invalid, &out) == LITRYN_ERROR_INVALID_ARGUMENT && out == 42);
    invalid.absolute.numerator = 1;
    invalid.em.numerator = 1;
    CHECK(litryn_layout_from_length(invalid, &out) == LITRYN_ERROR_INVALID_ARGUMENT && out == 42);

    const struct
    {
        int64_t advance, size;
        litryn_u32 upem;
        int64_t expected;
    } scales[] = {{1, 1, 2, 0},
                  {3, 1, 2, 2},
                  {5, 1, 2, 2},
                  {-3, 1, 2, -2},
                  {-5, 1, 2, -2},
                  {INT64_MAX, UINT32_MAX, UINT32_MAX, INT64_MAX},
                  {INT64_MIN, 1, 1, INT64_MIN},
                  {1000, LITRYN_LAYOUT_ONE_INCH, 1000, LITRYN_LAYOUT_ONE_INCH}};

    for (size_t i = 0; i < sizeof scales / sizeof *scales; ++i)
    {
        CHECK(litryn_layout_scale_advance(scales[i].advance, scales[i].size, scales[i].upem,
                                          &out) == LITRYN_OK);
        CHECK(out == scales[i].expected);
    }
    out = 42;
    CHECK(litryn_layout_scale_advance(INT64_MAX, 2, 1, &out) == LITRYN_ERROR_LIMIT && out == 42);
    CHECK(litryn_layout_scale_advance(1, 1, 0, &out) == LITRYN_ERROR_INVALID_ARGUMENT && out == 42);
    return true;
}

static bool wrapping(void)
{
    const struct
    {
        const char *text;
        int64_t max;
        size_t n, ends[8];
        int64_t widths[8];
    } cases[] = {{"abc", 30, 1, {3}, {30}},
                 {"abc", 29, 1, {3}, {30}},
                 {"abc", 31, 1, {3}, {30}},
                 {"ab cd ef", 30, 3, {3, 6, 8}, {30, 30, 20}},
                 {"ab cd", 29, 2, {3, 5}, {30, 20}},
                 {"中文汉字", 20, 2, {6, 12}, {20, 20}},
                 {"a\u200bb", 1, 2, {4, 5}, {10, 10}},
                 {"אב גד", 30, 2, {5, 9}, {30, 20}},
                 {"a \\strong{b} c", 30, 2, {2, 5}, {20, 30}},
                 {"a\\format{b} cd", 30, 2, {3, 5}, {30, 20}},
                 {"אב abc", 60, 1, {8}, {60}},
                 {"a\n\nb c", 20, 3, {1, 3, 4}, {10, 20, 10}},
                 {"a\\strong{b}\n\n\\strong{c} d", 30, 2, {2, 5}, {20, 30}},
                 {"a\\format(font-weight: 700){b}\n\n\\format(font-weight: 700){c} d",
                  30,
                  2,
                  {2, 5},
                  {20, 30}},
                 {"\\strong{ }", 1, 0, {0}, {0}},
                 {"", 1, 0, {0}, {0}}};

    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
        {
            setup s;
            backend b = {0};
            CHECK(prepare(&s, cases[i].text, mode, &b, LITRYN_TYPESETTING_AUTO));
            litryn_lineflow_report r;
            litryn_lineflow_view v;
            CHECK(execute(&s, cases[i].max, &r, &v));
            CHECK(v.line_count == cases[i].n);
            for (size_t j = 0; j < v.line_count; ++j)
            {
                const litryn_lineflow_line *l = &v.lines[j];
                if (l->consumed_boundary != cases[i].ends[j])
                    fprintf(stderr, "wrap case %zu line %zu: end %zu expected %zu width %lld\n", i,
                            j, l->consumed_boundary, cases[i].ends[j],
                            (long long)l->natural_advance);
                CHECK(l->consumed_boundary == cases[i].ends[j] &&
                      l->logical_start + l->logical_length == cases[i].ends[j]);
                CHECK(l->natural_advance == cases[i].widths[j] &&
                      l->overfull == (cases[i].widths[j] > cases[i].max));
            }
            litryn_lineflow_destroy(r.result);
            cleanup(&s);
        }
    /* Signed backtracking makes a later prefix fit after an earlier one did not. */
    setup s;
    backend b = {.nonmonotonic = true};
    CHECK(prepare(&s, "a b c", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_lineflow_report r;
    litryn_lineflow_view v;
    CHECK(execute(&s, 10, &r, &v));
    CHECK(v.line_count == 2 && v.lines[0].consumed_boundary == 4 &&
          v.lines[0].natural_advance == 0 && v.lines[1].natural_advance == 20 &&
          v.lines[1].overfull);
    litryn_lineflow_destroy(r.result);
    cleanup(&s);
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        b = (backend){.empty = mode == 0, .zero = mode == 1, .negative = mode == 2};
        CHECK(prepare(&s, "a b", 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(execute(&s, 1, &r, &v));
        CHECK(v.line_count == (mode == 2 ? 2U : 1U));
        if (mode != 2)
            CHECK(v.lines[0].natural_advance == 0 && v.visual_cluster_count != 0);
        litryn_lineflow_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

static bool forced(void)
{
    const struct
    {
        const char *text;
        size_t n, starts[4], lengths[4], consumed[4];
    } cases[] = {{"a\\newline()b", 2, {0, 2}, {1, 1}, {2, 3}},
                 {"\\newline()", 2, {0, 1}, {0, 0}, {1, 1}},
                 {"a\\newline()", 2, {0, 2}, {1, 0}, {2, 2}},
                 {"\\newline()\\newline()", 3, {0, 1, 2}, {0, 0, 0}, {1, 2, 2}},
                 {"a\u2028b", 2, {0, 2}, {1, 1}, {2, 3}},
                 {"a\u2029", 2, {0, 2}, {1, 0}, {2, 2}},
                 {"a\xc2\x85", 2, {0, 2}, {1, 0}, {2, 2}}};

    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
    {
        setup s;
        backend b = {0};
        CHECK(prepare(&s, cases[i].text, 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_lineflow_report r;
        litryn_lineflow_view v;
        CHECK(execute(&s, 100, &r, &v));
        CHECK(v.line_count == cases[i].n);
        for (size_t j = 0; j < v.line_count; ++j)
        {
            const litryn_lineflow_line *l = &v.lines[j];
            CHECK(l->logical_start == cases[i].starts[j] &&
                  l->logical_length == cases[i].lengths[j] &&
                  l->consumed_boundary == cases[i].consumed[j]);
            CHECK(l->end == (j + 1 == v.line_count ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                   : LITRYN_LINEFLOW_HARD_BREAK));
            CHECK(l->natural_advance == (int64_t)l->logical_length * 10);
            if (l->logical_length == 0)
                CHECK(l->bidi_run_count == 0 && l->visual_cluster_count == 0);
        }
        CHECK(test_break_at(&s.tv, 0).hard_break);
        litryn_lineflow_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

static bool handoffs(void)
{
    const char *texts[] = {"a b", "a b", "ab\u00adcd", "ab\u00ad"};
    for (size_t i = 0; i < 4; ++i)
    {
        setup s;
        backend b = {.combined = i == 0, .unsafe_at = i == 1 ? 2 : 0};
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_lineflow_request q = {.typesetting = s.shaped.result, .max_inline_advance = 25};
        litryn_lineflow_report r;
        CHECK(litryn_lineflow_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_LINEFLOW_RESHAPE_REQUIRED && r.result == NULL &&
              r.paragraph == 0 && r.line_start == 0);
        CHECK(r.boundary == (i >= 2 ? 4U : 2U) &&
              r.reason == (i >= 2 ? LITRYN_LINEFLOW_SOFT_HYPHEN : LITRYN_LINEFLOW_UNSAFE_SHAPING));
        cleanup(&s);
    }
    setup s;
    backend b = {.unsafe_at = 4};
    CHECK(prepare(&s, "a b c", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_lineflow_report r;
    litryn_lineflow_view v;
    CHECK(execute(&s, 30, &r, &v));
    CHECK(v.line_count == 2 && v.lines[0].consumed_boundary == 2 &&
          v.lines[1].consumed_boundary == 5);
    litryn_lineflow_destroy(r.result);
    cleanup(&s);
    return true;
}

/* Dependency oracle for the selected physical ranges; no duplicate bidi algorithm. */
static bool visual_oracle(setup *s, const litryn_lineflow_view *v)
{
    for (size_t pindex = 0; pindex < s->tv.paragraph_count; ++pindex)
    {
        const litryn_typesetting_paragraph p_shaped =
            litryn_typesetting_paragraph_at(&s->tv, pindex);
        const litryn_typesetting_paragraph *p = &p_shaped;
        if (p->scalar_count == 0)
            continue;
        SBUInt32 text[4096];
        CHECK(p->scalar_count <= 4096);
        for (size_t i = 0; i < p->scalar_count; ++i)
            text[i] = litryn_typesetting_scalar_at(&s->tv, p->first_scalar + i).kind ==
                              LITRYN_TEXT_ITEM_HARD_BREAK
                          ? 0x2028
                          : litryn_typesetting_scalar_at(&s->tv, p->first_scalar + i).value;
        SBCodepointSequence seq = {.stringEncoding = SBStringEncodingUTF32,
                                   .stringBuffer = text,
                                   .stringLength = p->scalar_count};
        SBAlgorithmRef a = SBAlgorithmCreate(&seq);
        CHECK(a != NULL);
        SBParagraphRef bp = SBAlgorithmCreateParagraph(a, 0, p->scalar_count, p->base_level);
        CHECK(bp != NULL);
        const litryn_lineflow_paragraph *fp = &v->paragraphs[pindex];
        for (size_t li = fp->first_line; li < fp->first_line + fp->line_count; ++li)
        {
            const litryn_lineflow_line *line = &v->lines[li];
            if (line->logical_length == 0)
                continue;
            size_t first = 0;
            size_t last = 0;
            while (first < p->scalar_count &&
                   litryn_typesetting_scalar_at(&s->tv, p->first_scalar + first).logical_start <
                       line->logical_start)
                ++first;
            while (last < p->scalar_count &&
                   litryn_typesetting_scalar_at(&s->tv, p->first_scalar + last).logical_start <
                       line->logical_start + line->logical_length)
                ++last;
            SBLineRef bl = SBParagraphCreateLine(bp, first, last - first);
            CHECK(bl != NULL);
            CHECK(SBLineGetRunCount(bl) == line->bidi_run_count);
            const SBRun *runs = SBLineGetRunsPtr(bl);
            for (size_t i = 0; i < line->bidi_run_count; ++i)
            {
                const litryn_lineflow_bidi_run *r = &v->bidi_runs[line->first_bidi_run + i];
                size_t lo = litryn_typesetting_scalar_at(&s->tv, p->first_scalar + runs[i].offset)
                                .logical_start;
                size_t after = runs[i].offset + runs[i].length;
                size_t hi = after == p->scalar_count
                                ? p->logical_start + p->logical_length
                                : litryn_typesetting_scalar_at(&s->tv, p->first_scalar + after)
                                      .logical_start;
                CHECK(r->line == li && r->level == runs[i].level && r->logical_start == lo &&
                      r->logical_length == hi - lo);
            }
            SBLineRelease(bl);
            bool seen[4096] = {false};
            size_t expected = 0;
            size_t glyphs = 0;
            size_t visual_glyphs = 0;
            CHECK(s->tv.cluster_count <= 4096);
            for (size_t j = 0; j < s->tv.cluster_count; ++j)
            {
                const litryn_typesetting_cluster c_value = litryn_typesetting_cluster_at(&s->tv, j);
                const litryn_typesetting_cluster *c = &c_value;
                if (c->logical_start >= line->logical_start &&
                    c->logical_start + c->logical_length <=
                        line->logical_start + line->logical_length)
                {
                    ++expected;
                    glyphs += c->glyph_count;
                }
            }
            for (size_t j = 0; j < line->visual_cluster_count; ++j)
            {
                const litryn_lineflow_visual_cluster *r =
                    &v->visual_clusters[line->first_visual_cluster + j];
                CHECK(r->typesetting_cluster < s->tv.cluster_count &&
                      !seen[r->typesetting_cluster]);
                seen[r->typesetting_cluster] = true;
                const litryn_typesetting_cluster c_value =
                    litryn_typesetting_cluster_at(&s->tv, r->typesetting_cluster);
                const litryn_typesetting_cluster *c = &c_value;
                CHECK(r->typesetting_run == c->run && c->logical_start >= line->logical_start &&
                      c->logical_start + c->logical_length <=
                          line->logical_start + line->logical_length);
                visual_glyphs += c->glyph_count;
            }
            CHECK(line->visual_cluster_count == expected && glyphs == visual_glyphs);
        }
        SBParagraphRelease(bp);
        SBAlgorithmRelease(a);
    }
    return true;
}

static bool bidi(void)
{
    const char *texts[] = {"ab אב",           "אב ab",      "a\u202ab\u202cc",
                           "א\u202bב\u202cג", "אב abc def", "אב\\newline()abc",
                           "a \\strong{b} c", "\\strong{ }"};
    const size_t expected_ltr[] = {0, 1, 2, 4, 3};
    const size_t expected_rtl[] = {3, 4, 2, 1, 0};
    for (size_t t = 0; t < sizeof texts / sizeof *texts; ++t)
    {
        setup s;
        backend b = {.multiple = true};
        CHECK(prepare(&s, texts[t], 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_typesetting_glyph glyphs[100];
        litryn_typesetting_cluster clusters[100];
        CHECK(s.tv.glyph_count < 100 && s.tv.cluster_count < 100);
        const size_t glyph_bytes =
            shaping_copy(&s.tv, LITRYN_TYPESETTING_GLYPHS, glyphs, sizeof glyphs);
        const size_t cluster_bytes =
            shaping_copy(&s.tv, LITRYN_TYPESETTING_CLUSTERS, clusters, sizeof clusters);
        CHECK(glyph_bytes != SIZE_MAX && cluster_bytes != SIZE_MAX);
        size_t fonts = b.fonts;
        size_t shapes = b.shapes;
        litryn_lineflow_report r;
        litryn_lineflow_view v;
        CHECK(execute(&s, t == 4 ? 70 : 1000, &r, &v));
        CHECK(fonts == b.fonts && shapes == b.shapes && visual_oracle(&s, &v));
        CHECK(shaping_same(&s.tv, LITRYN_TYPESETTING_GLYPHS, glyphs, glyph_bytes));
        CHECK(shaping_same(&s.tv, LITRYN_TYPESETTING_CLUSTERS, clusters, cluster_bytes));
        if (t < 2)
        {
            CHECK(v.line_count == 1 && v.bidi_run_count == 2 && v.visual_cluster_count == 5 &&
                  v.lines[0].natural_advance == 50);
            CHECK(v.bidi_runs[0].logical_start == (t == 0 ? 0U : 5U) &&
                  v.bidi_runs[0].logical_length == (t == 0 ? 3U : 2U));
            CHECK(v.bidi_runs[0].level == (t == 0 ? 0 : 2) && v.bidi_runs[1].level == 1);
            for (size_t j = 0; j < 5; ++j)
                CHECK(v.visual_clusters[j].typesetting_cluster ==
                      (t == 0 ? expected_ltr[j] : expected_rtl[j]));
        }
        if (t == 2 || t == 3)
        {
            bool low = false, high = false;
            for (size_t j = 0; j < v.bidi_run_count; ++j)
            {
                low |= v.bidi_runs[j].level == t - 2;
                high |= v.bidi_runs[j].level == t;
            }
            CHECK(low && high);
        }
        if (t == 4)
        {
            CHECK(v.line_count == 2 && v.lines[0].consumed_boundary == 9 &&
                  v.lines[0].natural_advance == 70 && v.lines[1].natural_advance == 30);
            bool original = false, reset = false;
            for (size_t j = 0; j < s.tv.scalar_count; ++j)
                if (litryn_typesetting_scalar_at(&s.tv, j).logical_start == 8)
                    original = litryn_typesetting_scalar_at(&s.tv, j).level == 2;
            for (size_t j = 0; j < v.lines[0].bidi_run_count; ++j)
                if (v.bidi_runs[j].logical_start == 8)
                    reset = v.bidi_runs[j].level == 1;
            CHECK(original && reset);
        }
        litryn_lineflow_destroy(r.result);
        cleanup(&s);
    }
    setup s;
    backend b = {.partial_cluster = true};
    CHECK(prepare(&s, "אב abc def", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_lineflow_request q = {.typesetting = s.shaped.result, .max_inline_advance = 70};
    litryn_lineflow_report r;
    CHECK(litryn_lineflow_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY && r.result == NULL &&
          r.line_start == 0 && r.boundary == 8);
    cleanup(&s);
    return true;
}

/* Every line of random text of all bidirectional classes, tabs and hard breaks among it, stands in
 * the order the provider's own line gives it. No space or isolate comes next after a tab: where a
 * control follows it, the provider resets it with the tab, which rule L1 does not. */
static bool line_order(void)
{
    static const char *const pieces[] = {
        " ",      " ",      "\u2003", "\u2066", "\u2067", "\u2068", "\u2069",  "\u200b",
        "\u202a", "\u202b", "\u202d", "\u202e", "\u202c", "\u2060", "a",       "b",
        "\u05d0", "\u05d1", "\u05d2", "\u0627", "1",      "2",      "\u0663",  "+",
        "$",      ",",      "!",      "(",      ")",      "\u0301", "\\tab()", "\\newline()"};

    enum
    {
        SPACES = 7,    /* The first of them are spaces and isolates, */
        CONTROLS = 14, /* and those before this one invisible controls. */
        TAB = 30
    };

    const litryn_layout_unit measures[] = {20, 50, 110, 1000};
    litryn_u32 random = 1;
    size_t texts = 0;
    size_t lines = 0;
    size_t runs = 0;
    for (size_t t = 0; t < 3000; ++t)
    {
        char text[512] = "";
        size_t length = 0;
        random = random * 1103515245U + 12345U;
        const size_t count = 2 + random / 65536 % 28;
        bool tab = false; /* Only controls since one. */
        for (size_t i = 0; i < count; ++i)
        {
            random = random * 1103515245U + 12345U;
            const size_t piece = random / 65536 % (sizeof pieces / sizeof *pieces);
            if (!tab || piece >= SPACES)
            {
                memcpy(text + length, pieces[piece], strlen(pieces[piece]) + 1);
                length += strlen(pieces[piece]);
                tab = piece == TAB || (tab && piece < CONTROLS);
            }
        }
        setup s;
        backend b = {0};
        const litryn_typesetting_direction directions[] = {
            LITRYN_TYPESETTING_AUTO, LITRYN_TYPESETTING_LTR, LITRYN_TYPESETTING_RTL};
        CHECK(prepare(&s, text, 0, &b, directions[t % 3]));
        for (size_t m = 0; m < sizeof measures / sizeof *measures; ++m)
        {
            litryn_lineflow_request q = {.typesetting = s.shaped.result,
                                         .max_inline_advance = measures[m]};
            litryn_lineflow_report r;
            CHECK(litryn_lineflow_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
            if (r.outcome != LITRYN_LINEFLOW_READY)
            {
                CHECK(r.outcome == LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
                continue;
            }
            litryn_lineflow_view v;
            CHECK(litryn_lineflow_get(r.result, &v) == LITRYN_OK && visual_oracle(&s, &v));
            ++texts;
            lines += v.line_count;
            runs += v.bidi_run_count;
            litryn_lineflow_destroy(r.result);
        }
        cleanup(&s);
    }
    CHECK(texts > 9000 && runs > 2 * lines);
    printf("lineflow line order=%zu texts, %zu lines, %zu runs\n", texts, lines, runs);
    return true;
}

static bool size_and_rounding(void)
{
    setup s;
    backend b = {.upem = 7};
    CHECK(prepare(&s, "abc", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_lineflow_report r;
    litryn_lineflow_view v;
    CHECK(execute(&s, 4, &r, &v));
    CHECK(v.line_count == 1 &&
          v.lines[0].natural_advance == 4); /* round(30/7), not 3*round(10/7). */
    litryn_lineflow_destroy(r.result);
    cleanup(&s);
    b = (backend){0};
    CHECK(prepare(&s, "\\format(font-size: 72pt){x}\\format(font-size: 1in){x}", 0, &b,
                  LITRYN_TYPESETTING_AUTO));
    CHECK(s.tv.run_count == 1);
    CHECK(execute(&s, 20 * LITRYN_LAYOUT_ONE_INCH, &r, &v));
    CHECK(v.lines[0].natural_advance == 20 * LITRYN_LAYOUT_ONE_INCH);
    litryn_lineflow_destroy(r.result);
    cleanup(&s);
    CHECK(prepare(&s, "\\format(font-size: 1in){ab }\\format(font-size: 2in){cd}", 0, &b,
                  LITRYN_TYPESETTING_AUTO));
    CHECK(s.tv.run_count == 2);
    CHECK(execute(&s, 30 * LITRYN_LAYOUT_ONE_INCH, &r, &v));
    CHECK(v.line_count == 2 && v.lines[0].natural_advance == 30 * LITRYN_LAYOUT_ONE_INCH &&
          v.lines[1].natural_advance == 40 * LITRYN_LAYOUT_ONE_INCH && v.lines[1].overfull);
    litryn_lineflow_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool refusal_cleanup(void)
{
    const char *texts[] = {"a b", "אב abc def"};
    for (size_t i = 0; i < 2; ++i)
    {
        setup s;
        backend b = {.combined = i == 0, .partial_cluster = i == 1};
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        test_allocator_state a = {0};
        litryn_lineflow_report r;
        litryn_lineflow_request q = {.typesetting = s.shaped.result,
                                     .max_inline_advance = i == 0 ? 25 : 70};
        CHECK(litryn_lineflow_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result == NULL && r.outcome != LITRYN_LINEFLOW_READY);
        CHECK(a.live_count == 0 && !a.metadata_error);
        litryn_lineflow_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        q.max_inline_advance = 0;
        CHECK(litryn_lineflow_build(test_allocator_make(&a), &q, &r) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              memcmp(&r, &sentinel, sizeof r) == 0);
        cleanup(&s);
    }
    return true;
}

static bool lifetime_failures(void)
{
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "a b c d e f g h i j k l m n o p q r s t\n\nאב abc def\\newline()", 2, &b,
                  LITRYN_TYPESETTING_AUTO));
    CHECK(litryn_source_compact(s.f.source, litryn_source_revision(s.f.source)) == LITRYN_OK);
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_lineflow_request q = {.typesetting = s.shaped.result, .max_inline_advance = 30};
    test_allocator_state a = {0};
    litryn_lineflow_report r;
    CHECK(litryn_lineflow_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_LINEFLOW_READY);
    size_t attempts = a.attempts;
    litryn_lineflow_work expected = r.work;
    litryn_lineflow_view v;
    CHECK(litryn_lineflow_get(r.result, &v) == LITRYN_OK && visual_oracle(&s, &v));
    litryn_lineflow_destroy(r.result);
    CHECK(a.live_count == 0 && !a.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        litryn_lineflow_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        CHECK(litryn_lineflow_build(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&r, &sentinel, sizeof r) == 0 && a.live_count == 0 && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_lineflow_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.outcome == LITRYN_LINEFLOW_READY);
        CHECK(memcmp(&r.work, &expected, sizeof expected) == 0);
        litryn_lineflow_destroy(r.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    printf("lineflow caller failures/retry=%zu; source/CST detached\n", attempts);
    cleanup(&s);
    return true;
}

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    litryn_lineflow_work expected = {0};
    size_t allocations = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        const char *target = "ab cd\\newline()אב abc";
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
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        s.typography = tr.result;
        backend b = {0};
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        test_allocator_state a = {0};
        litryn_lineflow_report r;
        litryn_lineflow_request q = {.typesetting = s.shaped.result, .max_inline_advance = 30};
        CHECK(litryn_lineflow_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.outcome == LITRYN_LINEFLOW_READY);
        if (n == 0)
        {
            expected = r.work;
            allocations = a.attempts;
        }
        CHECK(memcmp(&expected, &r.work, sizeof expected) == 0 && allocations == a.attempts);
        printf("lineflow unrelated=%zu lines=%zu opportunities=%zu clusters=%zu glyphs=%zu "
               "index_steps=%zu allocations=%zu\n",
               unrelated[n], r.work.lines, r.work.opportunities, r.work.clusters_measured,
               r.work.glyph_advances, r.work.index_steps, a.attempts);
        litryn_lineflow_destroy(r.result);
        CHECK(a.live_count == 0);
        cleanup(&s);
    }
    return true;
}

/* Deliberately simple full rescans: independent oracle for the production
 * range indexes, signed non-monotonic prefixes and per-run rounding. */
static bool reference_width(const setup *s, size_t start, size_t end, int64_t *out)
{
    int64_t total = 0;
    for (size_t r = 0; r < s->tv.run_count; ++r)
    {
        const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(&s->tv, r);
        const litryn_typesetting_run_view *run = &run_at;
        int64_t advance = 0;
        for (size_t c = run->first_cluster; c < run->first_cluster + run->cluster_count; ++c)
        {
            const litryn_typesetting_cluster cluster_value =
                litryn_typesetting_cluster_at(&s->tv, c);
            const litryn_typesetting_cluster *cluster = &cluster_value;
            if (cluster->logical_start >= start &&
                cluster->logical_start + cluster->logical_length <= end)
                for (size_t g = cluster->first_glyph;
                     g < cluster->first_glyph + cluster->glyph_count; ++g)
                    advance += litryn_typesetting_glyph_at(&s->tv, g).x_advance;
        }
        litryn_layout_unit size;
        litryn_layout_unit scaled;
        CHECK(litryn_layout_from_length(run->record->key.size, &size) == LITRYN_OK);
        CHECK(litryn_layout_scale_advance(advance, size, run->record->units_per_em, &scaled) ==
              LITRYN_OK);
        total += scaled < 0 ? -scaled : scaled;
    }
    *out = total;
    return true;
}

static bool provenance_and_limits(void)
{
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "a \\format{ b}", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_lineflow_report r;
    litryn_lineflow_view v;
    CHECK(execute(&s, 20, &r, &v));
    CHECK(v.line_count == 2 && v.lines[0].consumed_boundary == 2);
    const litryn_lineflow_visual_cluster *ref = &v.visual_clusters[1];
    const litryn_typesetting_cluster cluster_value =
        litryn_typesetting_cluster_at(&s.tv, ref->typesetting_cluster);
    const litryn_typesetting_cluster *cluster = &cluster_value;
    CHECK(cluster->logical_start == 1 && cluster->logical_length == 1);
    size_t pieces = 0;
    for (size_t i = 0; i < s.text.mapping_count; ++i)
    {
        const litryn_text_mapping m_value = litryn_text_mapping_get(&s.text, i);
        const litryn_text_mapping *m = &m_value;
        if (m->logical_start == cluster->logical_start &&
            m->logical_length == cluster->logical_length)
        {
            CHECK(m->origin.source_entry == 0 && m->origin.length == 1);
            CHECK(m->origin.start == (pieces == 0 ? 1U : 10U));
            ++pieces;
        }
    }
    CHECK(pieces == 2);
    litryn_lineflow_destroy(r.result);
    cleanup(&s);
    b.far = true;
    CHECK(prepare(
        &s,
        "\\format(font-size: 4096em){\\format(font-size: 4096em){\\format(font-size: 4096em){a}}}",
        0, &b, LITRYN_TYPESETTING_AUTO));
    test_allocator_state a = {0};
    litryn_lineflow_report sentinel;
    memset(&sentinel, 0x5a, sizeof sentinel);
    memcpy(&r, &sentinel, sizeof r);
    litryn_lineflow_request q = {.typesetting = s.shaped.result, .max_inline_advance = INT64_MAX};
    CHECK(litryn_lineflow_build(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_LIMIT);
    CHECK(memcmp(&sentinel, &r, sizeof r) == 0 && a.live_count == 0 && !a.metadata_error);
    cleanup(&s);
    return true;
}

static bool greedy_oracle(void)
{
    const char *sources[] = {"aa bb cc dd ee ff gg hh ii jj",
                             "aa \\strong{bb cc} dd \\emph{ee ff} gg hh",
                             "aa bb\\newline()cc dd ee\\newline()ff gg"};
    size_t checked = 0;
    for (size_t source = 0; source < sizeof sources / sizeof *sources; ++source)
        for (unsigned seed = 1; seed <= 12; ++seed)
        {
            setup s;
            backend b = {.seed = seed * 721, .upem = seed % 7 + 1};
            CHECK(prepare(&s, sources[source], 0, &b, LITRYN_TYPESETTING_AUTO));
            for (int64_t max = 1; max <= 24; ++max)
            {
                litryn_lineflow_report report;
                litryn_lineflow_view view;
                CHECK(execute(&s, max, &report, &view));
                size_t start = 0;
                size_t first = 0;
                size_t line = 0;
                while (first < test_break_count(&s.tv))
                {
                    size_t last = first;
                    while (test_break_at(&s.tv, last).kind != LITRYN_LINEBREAK_MANDATORY)
                        ++last;
                    size_t chosen = SIZE_MAX;
                    for (size_t i = first; i <= last; ++i)
                    {
                        const litryn_linebreak_opportunity o_value = test_break_at(&s.tv, i);
                        const litryn_linebreak_opportunity *o = &o_value;
                        int64_t width;
                        CHECK(reference_width(&s, start, o->visible_end, &width));
                        if (width <= max)
                            chosen = i;
                    }
                    if (chosen == SIZE_MAX)
                        chosen = first;
                    const litryn_linebreak_opportunity o_value = test_break_at(&s.tv, chosen);
                    const litryn_linebreak_opportunity *o = &o_value;
                    size_t end = o->visible_end;
                    int64_t width;
                    CHECK(reference_width(&s, start, end, &width));
                    CHECK(line < view.line_count);
                    const litryn_lineflow_line *actual = &view.lines[line++];
                    CHECK(actual->logical_start == start && actual->logical_length == end - start &&
                          actual->consumed_boundary == o->logical_boundary &&
                          actual->natural_advance == width && actual->overfull == (width > max));
                    start = o->logical_boundary;
                    first = chosen + 1;
                }
                CHECK(line == view.line_count);
                CHECK(report.work.glyph_advances == s.tv.glyph_count);
                litryn_lineflow_destroy(report.result);
                ++checked;
            }
            cleanup(&s);
        }
    printf("lineflow greedy signed-fragment oracle=%zu cases\n", checked);
    return true;
}

/* The row the run of cluster `cluster` starts in, and how many start there. */
static size_t row_of_run(const setup *s, size_t cluster, size_t *runs)
{
    const size_t run = litryn_typesetting_cluster_at(&s->tv, cluster).run;
    const size_t row = litryn_blocks_find(s->tv.rows, LITRYN_SHAPE_RUNS, run);
    *runs = ((const litryn_shape_row *)litryn_blocks_get(s->tv.rows, row))->run_count;
    return row;
}

/* A text read from its start to its end, twice, is measured right wherever it is read, and the
 * engine holds the measures of the letters read last alone: the memory it takes for them is the
 * same for a text several times as long. */
static bool read_through(const setup *s)
{
    enum
    {
        STEP = 97,
        HELD = 16384 * 2 * sizeof(int64_t) /* What a cluster's run advances before and with it. */
    };

    test_allocator_state state = {0};
    litryn_flow_engine *engine = NULL;
    CHECK(litryn_flow_create(test_allocator_make(&state), s->shaped.result, 100, &engine) ==
          LITRYN_OK);
    const size_t made = state.live_bytes;
    const size_t bytes = litryn_typesetting_paragraph_at(&s->tv, 0).logical_length;
    for (size_t i = 0; i < 2; ++i)
    {
        for (size_t start = 0; start + STEP <= bytes; start += STEP)
        {
            litryn_layout_unit measured = 0;
            int64_t width;
            CHECK(litryn_flow_measure_range(engine, start, start + STEP, &measured) == LITRYN_OK);
            CHECK(reference_width(s, start, start + STEP, &width) && measured == width);
            CHECK(state.live_bytes <= made + HELD);
        }
        const size_t read = litryn_flow_work(engine).clusters_measured;
        CHECK(s->tv.cluster_count > HELD / (2 * sizeof(int64_t))
                  ? read >= (i + 1) * (s->tv.cluster_count - STEP)
                  : read <= s->tv.cluster_count);
    }
    litryn_flow_destroy(engine);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

/* A story's widths are measured where they are read, once: of its paragraph's runs those that start
 * in the row a run at one of the two ends starts in, and of its clusters the rows that hold those
 * ends (typesetting_rows.h), whatever its length. A width is what the glyphs between them advance
 * (reference_width), in one run over many rows, in one of many in a row, and where letters go
 * back. */
static bool measured_where_read(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(
        prepare(&s, "first\n\nsecond\n\nthird\n\nfourth\n\nfifth", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(s.tv.paragraph_count == 5);
    litryn_flow_engine *engine = NULL;
    CHECK(litryn_flow_create(litryn_allocator_system(), s.shaped.result, 100, &engine) ==
          LITRYN_OK);
    CHECK(!litryn_flow_work(engine).runs_measured && !litryn_flow_work(engine).clusters_measured);
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&s.tv, 2);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_layout_unit measured = 0;
        int64_t width;
        CHECK(litryn_flow_measure_range(engine, p.logical_start, p.logical_start + 2, &measured) ==
              LITRYN_OK);
        CHECK(reference_width(&s, p.logical_start, p.logical_start + 2, &width));
        CHECK(measured == width && litryn_flow_work(engine).runs_measured == p.run_count &&
              litryn_flow_work(engine).clusters_measured == p.cluster_count);
    }
    litryn_flow_destroy(engine);
    cleanup(&s);

    enum
    {
        STRETCH = 5000, /* Letters in one run, which the shaper takes at once. */
        ROW = 1024,     /* The most clusters a row holds. */
        WIDTH = 200     /* The letters measured at each place. */
    };

    for (size_t stretches = 1; stretches <= 9; stretches += 4)
    {
        const size_t room = stretches * (STRETCH + 64) + 1;
        char *text = malloc(room);
        CHECK(text);
        size_t n = 0;
        for (size_t i = 0; i < stretches; ++i)
        {
            /* A run in small letters, then as many short runs as words. */
            n += (size_t)snprintf(text + n, room - n, i % 2 ? "\\format(font-size: 2em){" : "");
            for (size_t w = 0; w < STRETCH / 10; ++w)
                n += (size_t)snprintf(text + n, room - n, "%s",
                                      i % 4 == 2 && w % 100 == 7 ? "\\strong{ab} " : "abc defgh ");
            n += (size_t)snprintf(text + n, room - n, i % 2 ? "}" : "");
        }
        for (unsigned back = 0; back < 2; ++back)
        {
            b = (backend){.seed = back};
            CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
            CHECK(s.tv.paragraph_count == 1 && s.tv.cluster_count > stretches * STRETCH / 2);
            CHECK(litryn_flow_create(litryn_allocator_system(), s.shaped.result, 100, &engine) ==
                  LITRYN_OK);
            const size_t bytes = litryn_typesetting_paragraph_at(&s.tv, 0).logical_length;
            bool *read = calloc(s.tv.rows->count, sizeof(*read)); /* The rows whose runs were. */
            size_t runs = 0;
            CHECK(read);
            for (size_t place = 0; place <= 8; ++place)
            {
                const size_t start = place * ((bytes - WIDTH) / 8);
                const size_t before = litryn_flow_work(engine).clusters_measured;
                litryn_layout_unit measured = 0;
                int64_t width;
                CHECK(litryn_flow_measure_range(engine, start, start + WIDTH, &measured) ==
                      LITRYN_OK);
                CHECK(reference_width(&s, start, start + WIDTH, &width) && measured == width);
                CHECK(litryn_flow_work(engine).clusters_measured - before <= 2 * (size_t)ROW);
                for (size_t end = 0; end < 2; ++end)
                {
                    size_t started;
                    const size_t byte = end ? start + WIDTH - 1 : start;
                    const size_t row =
                        row_of_run(&s, litryn_flow_cluster_lower(engine, byte), &started);
                    runs += read[row] ? 0 : started;
                    read[row] = true;
                }
                CHECK(litryn_flow_work(engine).runs_measured == runs);
            }
            CHECK(stretches < 5 || runs < s.tv.run_count);
            free(read);
            /* Over many rows and runs, whose ends are measured already. */
            const size_t before = litryn_flow_work(engine).clusters_measured;
            litryn_layout_unit measured = 0;
            int64_t width;
            CHECK(litryn_flow_measure_range(engine, 0, bytes, &measured) == LITRYN_OK);
            CHECK(reference_width(&s, 0, bytes, &width) && measured == width);
            CHECK(litryn_flow_work(engine).clusters_measured == before);
            CHECK(read_through(&s));
            litryn_flow_spacing has;
            CHECK(litryn_flow_spacing_of(engine, 0, &has) == LITRYN_OK &&
                  has.backward == (back != 0));
            litryn_flow_destroy(engine);
            cleanup(&s);
        }
        free(text);
    }
    return true;
}

/* The letter spacing of spacing_by_paragraph's text, whose large letters are 1000 units wide and
 * the others 10: what a large letter takes, and the desired spacing, by paragraph. */
#define SPACED_PARAGRAPHS 5
static const litryn_layout_unit spaced_letters[SPACED_PARAGRAPHS] = {0, 30, -10, 0, 20};
static const litryn_desired_spacing spaced_desired[SPACED_PARAGRAPHS] = {{0, 0},
                                                                         {0, 0},
                                                                         {-30, -3},
                                                                         {0, 0},
                                                                         {50, 7}};

static litryn_result desired_by_paragraph(void *user, const litryn_desired_request *q,
                                          litryn_desired_spacing *out)
{
    (void)user;
    *out = spaced_desired[q->paragraph];
    return LITRYN_OK;
}

/* What the clusters of paragraph p from `a` on to each before `past` take, summed cluster by
 * cluster: a large letter its fixed amount, and so what its last letter takes; a space its share of
 * its own width; two letters of one size in a row the desired amount once. */
static bool spacing_from(const setup *s, const litryn_flow_engine *engine, size_t p, size_t a,
                         size_t past)
{
    const litryn_layout_unit amount = spaced_letters[p];
    const litryn_desired_spacing wanted = spaced_desired[p];
    litryn_layout_unit fixed = 0;
    litryn_layout_unit desired = 0;
    litryn_layout_unit before = 0; /* The letter's width before this cluster, zero for none. */
    litryn_layout_unit last = 0;   /* What the last letter so far takes. */
    bool any = false;
    for (size_t z = a; z < past; ++z)
    {
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(&s->tv, z);
        litryn_text_cursor text = {0};
        const bool space = litryn_text_byte_at(&s->text, &text, c.logical_start) == ' ';
        litryn_layout_unit wide;
        CHECK(litryn_flow_measure_range(engine, c.logical_start, c.logical_start + c.logical_length,
                                        &wide) == LITRYN_OK);
        last = space ? last : wide == 1000 ? amount : 0;
        fixed += space ? 0 : last;
        any |= !space && amount;
        desired += space ? wide * wanted.word / 100 : 0;
        desired += !space && before == wide ? wanted.letter : 0;
        before = space ? 0 : wide;
        litryn_fixed_tracking_span span;
        litryn_layout_unit sum;
        CHECK(litryn_flow_tracking_span(engine, a, z + 1, &span) == LITRYN_OK);
        CHECK(span.sum == fixed && span.any == any && span.last == last);
        CHECK(litryn_flow_desired_sum(engine, a, z + 1, z + 1, &sum) == LITRYN_OK);
        CHECK(sum == desired);
    }
    return true;
}

/* The clusters of paragraph p: [*from, *past). */
static void clusters_of(const setup *s, size_t p, size_t *from, size_t *past)
{
    const litryn_typesetting_paragraph q = litryn_typesetting_paragraph_at(&s->tv, p);
    const litryn_typesetting_run_view end =
        litryn_typesetting_run_at(&s->tv, q.first_run + q.run_count - 1);
    *from = litryn_typesetting_run_at(&s->tv, q.first_run).first_cluster;
    *past = end.first_cluster + end.cluster_count;
}

/* What every stretch of paragraph p's clusters takes. *clusters: how many it has. */
static bool spacing_asked(const setup *s, const litryn_flow_engine *engine, size_t p,
                          size_t *clusters)
{
    const litryn_layout_unit amount = spaced_letters[p];
    const litryn_desired_spacing wanted = spaced_desired[p];
    size_t from;
    size_t past;
    clusters_of(s, p, &from, &past);
    *clusters = past - from;
    litryn_flow_spacing has;
    CHECK(litryn_flow_spacing_of(engine, p, &has) == LITRYN_OK);
    CHECK(has.floor == (amount < 0 ? amount : 0) && has.desired == (wanted.word != 0) &&
          has.negative == (amount < 0 || wanted.letter < 0));
    CHECK(amount ? has.tracked >= from && has.tracked < past : has.tracked == SIZE_MAX);
    for (size_t a = from; a < past; ++a)
    {
        CHECK(spacing_from(s, engine, p, a, past));
    }
    return true;
}

/* Fixed and desired letter spacing are each paragraph's own, whichever was asked about before it,
 * and summed again only where another was. */
static bool spacing_by_paragraph(void)
{
    static const char text[] = "plain words\n\n"
                               "\\format(font-size: 100em, tracking: 0.3em){wide a} b\n\n"
                               "\\format(font-size: 100em, tracking: -0.1em){tight c}\n\n"
                               "more of it\n\n"
                               "d \\format(font-size: 100em, tracking: 0.2em){e fg} h";
    static const size_t turns[] = {0, 1, 1, 2, 3, 4, 4, 3, 2, 1, 0, 2, 4, 2, 1, 3, 1};
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(s.tv.paragraph_count == SPACED_PARAGRAPHS);
    litryn_flow_engine *engine = NULL;
    CHECK(litryn_flow_create(litryn_allocator_system(), s.shaped.result, 100, &engine) ==
          LITRYN_OK);
    litryn_flow_desired_from(engine, desired_by_paragraph, NULL);
    size_t indexed = 0;
    for (size_t i = 0; i < sizeof(turns) / sizeof(*turns); ++i)
    {
        const size_t p = turns[i];
        size_t clusters;
        CHECK(spacing_asked(&s, engine, p, &clusters));
        if (!i || turns[i - 1] != p)
            indexed += spaced_letters[p] || spaced_desired[p].word ? clusters : 0;
        CHECK(litryn_flow_work(engine).spaced_clusters == indexed);
    }
    /* No stretch goes from one paragraph to the next. */
    litryn_fixed_tracking_span span;
    litryn_layout_unit sum;
    CHECK(litryn_flow_tracking_span(engine, 0, s.tv.cluster_count, &span) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_flow_desired_sum(engine, s.tv.cluster_count - 1, s.tv.cluster_count + 1,
                                  s.tv.cluster_count + 1, &sum) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_flow_destroy(engine);
    cleanup(&s);
    return true;
}

/* The letter spacing and the desired spacing of a paragraph are summed where a search reads it,
 * whatever its length: around each of nine places, also from a little earlier again as a second
 * search does, and once over all of it line after line. */
static bool spaced_where_read(void)
{
    enum
    {
        WIDTH = 200, /* The clusters of a line. */
        EARLIER = 90
    };

    for (size_t words = 1000; words <= 9000; words += 4000)
    {
        const size_t room = 12 * words + 256;
        char *text = malloc(room);
        CHECK(text);
        size_t n = (size_t)snprintf(text, room, "a\n\nb\n\nc\n\nd\n\n");
        for (size_t w = 0; w < words; ++w)
        {
            n += (size_t)snprintf(text + n, room - n, "%s%s",
                                  w % 500 == 0     ? "\\format(font-size: 100em, tracking: 0.2em){"
                                  : w % 500 == 400 ? "}"
                                                   : "",
                                  w % 7 ? "abc defgh " : "i ");
        }
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(s.tv.paragraph_count == SPACED_PARAGRAPHS);
        litryn_flow_engine *engine = NULL;
        CHECK(litryn_flow_create(litryn_allocator_system(), s.shaped.result, 100, &engine) ==
              LITRYN_OK);
        litryn_flow_desired_from(engine, desired_by_paragraph, NULL);
        size_t from;
        size_t past;
        clusters_of(&s, SPACED_PARAGRAPHS - 1, &from, &past);
        CHECK(past - from > 5 * words);
        for (size_t place = 0; place <= 8; ++place)
        {
            const size_t a = from + place * ((past - from - 2 * WIDTH) / 8);
            const size_t earlier = a - from < EARLIER ? from : a - EARLIER;
            const size_t before = litryn_flow_work(engine).spaced_clusters;
            CHECK(spacing_from(&s, engine, SPACED_PARAGRAPHS - 1, a, a + WIDTH) &&
                  spacing_from(&s, engine, SPACED_PARAGRAPHS - 1, a + WIDTH / 2, a + 2 * WIDTH) &&
                  spacing_from(&s, engine, SPACED_PARAGRAPHS - 1, earlier, a + WIDTH));
            CHECK(litryn_flow_work(engine).spaced_clusters - before <= 8 * (size_t)WIDTH);
        }
        const size_t before = litryn_flow_work(engine).spaced_clusters;
        for (size_t a = from; a < past; a += WIDTH)
        {
            CHECK(spacing_from(&s, engine, SPACED_PARAGRAPHS - 1, a,
                               past - a < WIDTH ? past : a + WIDTH));
        }
        CHECK(litryn_flow_work(engine).spaced_clusters - before <= past - from);
        litryn_flow_destroy(engine);
        cleanup(&s);
        free(text);
    }
    return true;
}

/* The cluster a byte is in or before, and widths by clusters already found. */
static bool clusters_found(void)
{
    char long_text[4097];
    memset(long_text, 'a', sizeof(long_text) - 1);
    long_text[sizeof(long_text) - 1] = 0;
    const char *texts[] = {"", "a b", "a é אב\\newline()XYZ", long_text};
    for (size_t t = 0; t < sizeof(texts) / sizeof(*texts); ++t)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, texts[t], 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_typesetting_view v;
        CHECK(litryn_typesetting_get(s.shaped.result, &v) == LITRYN_OK);
        litryn_flow_engine *engine = NULL;
        CHECK(litryn_flow_create(litryn_allocator_system(), s.shaped.result, 100, &engine) ==
              LITRYN_OK);
        for (size_t byte = 0; byte <= strlen(texts[t]) + 1; ++byte)
        {
            size_t expected = 0;
            while (expected < v.cluster_count &&
                   litryn_typesetting_cluster_at(&v, expected).logical_start < byte)
                ++expected;
            CHECK(litryn_flow_cluster_lower(engine, byte) == expected);
            const bool boundary = litryn_flow_cluster_boundary(engine, byte);
            size_t index = SIZE_MAX;
            CHECK(litryn_flow_cluster_find(engine, byte, &index) == boundary && index == expected);
            /* A found boundary measures as the searched one; any other index is refused. */
            litryn_layout_unit searched = -1;
            litryn_layout_unit known = -1;
            int64_t width = -1;
            const litryn_result r = litryn_flow_measure_range(engine, 0, byte, &searched);
            CHECK(reference_width(&s, 0, byte, &width));
            CHECK((r == LITRYN_OK) == boundary && (!boundary || searched == width));
            CHECK(litryn_flow_measure_found(engine, 0, 0, byte, index, &known) == r);
            CHECK(r != LITRYN_OK || known == searched);
            CHECK(litryn_flow_measure_found(engine, 0, 0, byte, index + 1, &known) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(!index || litryn_flow_measure_found(engine, 0, 0, byte, index - 1, &known) ==
                                LITRYN_ERROR_INVALID_ARGUMENT);
        }
        CHECK(litryn_flow_cluster_lower(engine, SIZE_MAX) == v.cluster_count);
        CHECK(litryn_flow_work(engine).runs_measured <= v.run_count);
        litryn_flow_destroy(engine);
        cleanup(&s);
    }
    return true;
}

int main(void)
{
    if (!measured_where_read() || !spacing_by_paragraph() || !spaced_where_read() ||
        !clusters_found() || !metrics() || !wrapping() || !forced() || !handoffs() || !bidi() ||
        !line_order() || !size_and_rounding() || !provenance_and_limits() || !greedy_oracle() ||
        !refusal_cleanup() || !lifetime_failures() || !locality())
        return 1;
    puts("PASS: deterministic horizontal line flow");
    return 0;
}
