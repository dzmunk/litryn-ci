#include "authored_reuse.h"
#include "line_compose.h"
#include "line_compose_checks.h"
#include "lineflow_internal.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "paragraph_records.h"
#include "publishing.h"
#include "shaping_records.h"
#include "test.h"
#include "text_bytes.h"
#include "text_itemize.h"
#include "utf8.h"

#ifdef LITRYN_TEST_HARFBUZZ
#include "harfbuzz_trace.h"
#include "typesetting_harfbuzz.h"
#endif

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
    size_t unsafe_at;
    litryn_u32 upem;
    unsigned seed;
    bool patch, concat, unsafe_spaces, bad_concat;
    int64_t patch_advance, mark_advance;
    unsigned policy_kind, failure;
    size_t policies, floors, bot_calls, eot_calls;
    size_t latest_floor;
} backend;

static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    backend *b = user;
    (void)q;
    if (b->patch && b->failure == 1)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    ++b->fonts;
    *out = (litryn_typesetting_font){.found = !(b->patch && b->failure == 2),
                                     .face = {.value = b->patch && b->failure == 3 ? 2 : 1}};
    return LITRYN_OK;
}

static litryn_result shape(void *user, const litryn_typesetting_shape_request *q,
                           litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    backend *b = user;
    ++b->shapes;
    if (b->patch)
    {
        b->bot_calls += q->beginning;
        b->eot_calls += q->ending;
        if (b->failure == 4)
            return LITRYN_ERROR_OUT_OF_MEMORY;
        if (b->failure == 5)
        {
            *accepted = false;
            return LITRYN_OK;
        }
    }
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
            if (b->patch)
                advance = cp == 0xad ? 0 : (b->patch_advance ? b->patch_advance : 12);
            if (b->patch && cp == 0x2010 && b->mark_advance)
                advance = b->mark_advance;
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
            size_t cluster = b->combined && !b->patch ? 0 : start;
            if (b->partial_cluster && start < 4)
                cluster = 0;
            g[n++] = (litryn_typesetting_shaper_glyph){
                .glyph = cp + (b->patch ? 1000U : 0U),
                .x_advance = advance,
                .cluster_start = cluster,
                .flags =
                    !b->patch &&
                            ((b->unsafe_at != 0 && q->logical_start + start == b->unsafe_at) ||
                             (b->unsafe_spaces && q->logical_start + start > q->context_start &&
                              q->utf8[q->logical_start + start - q->context_start - 1] == ' '))
                        ? LITRYN_TYPESETTING_UNSAFE_TO_BREAK
                        : 0};
            if (b->patch && b->bad_concat && b->shapes >= 3)
                g[n - 1].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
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
    return emit(sink, g, n, b->upem ? b->upem : 1,
                b->concat ? LITRYN_TYPESETTING_CONCAT_SAFETY_VALID : 0);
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

static bool finish(setup *s, backend *b, litryn_typesetting_direction direction,
                   litryn_allocator shapes)
{
    CHECK(itemize(&s->f, s->typography, &s->input, &s->text));
    litryn_typesetting_request q = {.itemization = s->input.result,
                                    .resolve_font = font,
                                    .font_user = b,
                                    .shape = shape,
                                    .shape_user = b,
                                    .direction = direction};
    CHECK(litryn_typesetting_shape(shapes, &q, &s->shaped) == LITRYN_OK);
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
    return finish(s, b, direction, litryn_allocator_system());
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

static litryn_result policy(void *user, const litryn_line_discretionary_policy_request *q,
                            litryn_line_discretionary_transform *t, bool *available)
{
    backend *b = user;
    ++b->policies;
    b->latest_floor = q->left_transform_floor;
    if (q->left_transform_floor > q->line_start)
        ++b->floors;
    if (b->failure == 6)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *available = b->failure != 7;
    *t = (litryn_line_discretionary_transform){.left = {.logical_start = q->trigger_start,
                                                        .logical_length = q->trigger_length,
                                                        .utf8 = (const unsigned char *)"‐",
                                                        .length = 3},
                                               .right = {.logical_start = q->boundary}};
    if (b->policy_kind == 1)
    {
        t->left.length = 0;
        t->right.utf8 = (const unsigned char *)"‐";
        t->right.length = 3;
    }
    if (b->policy_kind == 2)
    {
        t->left.length = 0;
    }
    if (b->policy_kind == 3)
    {
        t->left.logical_start = q->line_start;
        t->left.logical_length = q->boundary - q->line_start;
    }
    if (b->policy_kind == 4)
    {
        t->left.logical_start = q->trigger_start - 1;
        t->left.logical_length = q->trigger_length + 1;
        t->left.utf8 = (const unsigned char *)"B‐";
        t->left.length = 4;
        t->right.logical_length = 1;
        t->right.utf8 = (const unsigned char *)"C";
        t->right.length = 1;
    }
    return LITRYN_OK;
}

static litryn_line_compose_request request(setup *s, backend *b, litryn_layout_unit width)
{
    b->patch = true;
    b->fonts = b->shapes = b->policies = b->floors = b->bot_calls = b->eot_calls = 0;
    return (litryn_line_compose_request){.typesetting = s->shaped.result,
                                         .max_inline_advance = width,
                                         .resolve_font = font,
                                         .font_user = b,
                                         .shape = shape,
                                         .shape_user = b,
                                         .policy = policy,
                                         .policy_user = b};
}

static bool compose(setup *s, backend *b, litryn_layout_unit width, litryn_line_compose_report *r,
                    litryn_line_compose_view *v)
{
    litryn_line_compose_request q = request(s, b, width);
    litryn_result status = litryn_line_compose_build(litryn_allocator_system(), &q, r);
    if (status != LITRYN_OK || r->outcome != LITRYN_LINE_COMPOSE_READY)
        fprintf(stderr, "compose status=%d outcome=%d line=%zu boundary=%zu child=%d/%d\n", status,
                status == LITRYN_OK ? (int)r->outcome : -1, r->line_start, r->boundary,
                r->reconstruction, r->discretionary);
    CHECK(status == LITRYN_OK && r->outcome == LITRYN_LINE_COMPOSE_READY && r->result);
    CHECK(litryn_line_compose_get(r->result, v) == LITRYN_OK);
    return true;
}

/* Visual order can cross runs in either direction. Check the current cluster's run and glyph
 * span against independent lookups, including glyph numbering after a move. */
static bool cluster_records(const litryn_line_compose_view *v)
{
    litryn_line_compose_reader read = litryn_line_compose_read(v);
    litryn_line_compose_glyph_reader glyphs = litryn_line_compose_read_glyphs(v);
    for (size_t i = v->cluster_count; i; --i)
    {
        const litryn_line_compose_cluster c = litryn_line_compose_read_cluster(&read, i - 1);
        const litryn_line_compose_cluster want = litryn_line_compose_cluster_at(v, i - 1);
        CHECK(c.run == want.run && c.first_glyph == want.first_glyph &&
              c.glyph_count == want.glyph_count);
        const litryn_line_compose_run_ref run = litryn_line_compose_run_at(v, want.run);
        CHECK(i - 1 >= run.first_cluster && i - 1 - run.first_cluster < run.record->cluster_count);
        CHECK(c.first_glyph >= run.first_glyph &&
              c.first_glyph - run.first_glyph <= run.record->glyph_count &&
              c.glyph_count <= run.record->glyph_count - (c.first_glyph - run.first_glyph));
        const litryn_glyph_span raw = litryn_line_compose_read_cluster_glyphs(&read, &c);
        const litryn_glyph_span at = want.glyph_count
                                         ? litryn_line_compose_glyphs(v, want.first_glyph)
                                         : (litryn_glyph_span){0};
        CHECK(raw.bytes == at.bytes && raw.columns == at.columns && raw.first == at.first);
        for (size_t j = 0; j < c.glyph_count; ++j)
        {
            const litryn_typesetting_glyph g =
                litryn_line_compose_read_glyph(&glyphs, c.first_glyph + j);
            CHECK(g.cluster == i - 1 && g.glyph == litryn_glyph_span_at(&raw, j).glyph);
        }
    }
    return true;
}

static bool coverage(const litryn_line_compose_view *v)
{
    CHECK(cluster_records(v));
    size_t bytes = 0;
    size_t clusters = 0;
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(v);
    for (size_t i = 0; i < v->line_count; ++i)
    {
        CHECK(litryn_line_compose_visual_before(&lines, i) == clusters);
        const litryn_line_compose_line l_at = litryn_line_compose_line_at(v, i);
        const litryn_line_compose_line *l = &l_at;
        CHECK(l->display_start == bytes);
        bytes += l->display_length;
        size_t count = 0;
        for (size_t j = l->first_run; j < l->first_run + l->run_count; ++j)
        {
            const litryn_line_compose_run *r = &v->runs[j];
            CHECK(r->line == i);
            count += r->cluster_count;
            for (size_t k = r->first_cluster; k < r->first_cluster + r->cluster_count; ++k)
            {
                const litryn_line_compose_cluster c_value = litryn_line_compose_cluster_at(v, k),
                                                  *c = &c_value;
                CHECK(c->run == j && c->display_start >= l->display_start &&
                      c->display_start + c->display_length <= bytes);
                CHECK(c->bidi_run >= l->first_bidi_run &&
                      c->bidi_run < l->first_bidi_run + l->bidi_run_count);
                CHECK(c->mapping_count > 0 &&
                      c->first_mapping + c->mapping_count <= v->mapping_count);
                for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
                    CHECK(litryn_line_compose_glyph_at(v, g).cluster == k);
            }
        }
        CHECK(count == l->visual_cluster_count);
        clusters += count;
    }
    CHECK(litryn_line_compose_visual_before(&lines, v->line_count) == clusters);
    CHECK(bytes == v->display_length && clusters == v->cluster_count);
    for (size_t i = 0; i < v->visual_cluster_count; ++i)
    {
        CHECK(litryn_line_compose_visual_at(v, i) < v->cluster_count);
        for (size_t j = 0; j < i; ++j)
            CHECK(litryn_line_compose_visual_at(v, i) != litryn_line_compose_visual_at(v, j));
    }
    return true;
}

static bool safe_oracle(void)
{
    const char *cases[] = {"abc",
                           "ab cd ef",
                           "中文汉字",
                           "אב גד",
                           "a \\strong{b} c",
                           "a\\format{b} cd",
                           "אב abc",
                           "a\n\nb c",
                           "\\strong{ }",
                           "",
                           "a\\newline()b",
                           "\\newline()",
                           "a\\newline()",
                           "\\newline()\\newline()",
                           "a\u2028b",
                           "a\u2028",
                           "a\u2029",
                           "a\xc2\x85",
                           "a \u202bאב \u202c z",
                           "אב \u202aabc \u202c גד"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
        {
            setup s;
            backend b = {0};
            CHECK(prepare(&s, cases[i], mode, &b, (litryn_typesetting_direction)(mode % 3)));
            for (int64_t measure = 1; measure <= 81; measure += 10)
            {
                litryn_lineflow_report f;
                litryn_lineflow_view fv;
                CHECK(execute(&s, measure, &f, &fv));
                litryn_line_compose_report r;
                litryn_line_compose_view v;
                CHECK(compose(&s, &b, measure, &r, &v));
                CHECK(b.fonts == 0 && b.shapes == 0 && b.policies == 0);
                CHECK(v.line_count == fv.line_count && v.bidi_run_count == fv.bidi_run_count);
                for (size_t j = 0; j < v.line_count; ++j)
                {
                    const litryn_line_compose_line a_at = litryn_line_compose_line_at(&v, j);
                    const litryn_line_compose_line *a = &a_at;
                    const litryn_lineflow_line *z = &fv.lines[j];
                    CHECK(a->logical_start == z->logical_start &&
                          a->logical_length == z->logical_length &&
                          a->consumed_boundary == z->consumed_boundary);
                    CHECK(a->end == z->end && a->natural_advance == z->natural_advance &&
                          a->overfull == z->overfull);
                }
                for (size_t j = 0; j < v.bidi_run_count; ++j)
                    CHECK(litryn_line_compose_bidi_at(&v, j).logical_start ==
                              fv.bidi_runs[j].logical_start &&
                          litryn_line_compose_bidi_at(&v, j).logical_length ==
                              fv.bidi_runs[j].logical_length &&
                          litryn_line_compose_bidi_at(&v, j).level == fv.bidi_runs[j].level);
                CHECK(coverage(&v));
                litryn_line_compose_destroy(r.result);
                litryn_lineflow_destroy(f.result);
            }
            cleanup(&s);
        }
    puts("PASS safe-only differential, forced/empty lines and zero callbacks");
    return true;
}

/* A built composition reads the clusters and glyphs it copied from shaping there: every run of
 * plain text does, keeping none of its own, and each record reads as it was composed (coverage, and
 * the build's own check of each run against what it reads). */
static bool reads_shaping(void)
{
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "ab cd ef\n\ngh ij kl mn", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_line_compose_report r;
    litryn_line_compose_view v;
    CHECK(compose(&s, &b, 31, &r, &v));
    CHECK(!v.cluster_array && !v.glyph_array && v.piece_count == 1 && v.pieces[0].shared);
    CHECK(v.run_count > 2 && v.cluster_count > 10);
    for (size_t i = 0; i < v.run_count; ++i)
    {
        const litryn_line_compose_run *run = &v.runs[i];
        CHECK(run->shape);
    }
    CHECK(coverage(&v));
    litryn_line_compose_destroy(r.result);
    cleanup(&s);
    puts("PASS a composition reads the clusters and glyphs it copied from shaping there");
    return true;
}

/* One paragraph taken twice, the rest composed afresh. Holding its lines past the
 * earlier result's lifetime keeps just its own shaping alive. */
static bool kept_shaping(void)
{
    /* Each paragraph's chunk with what its row says of its runs, and the settings it was made
     * under, one record for all. */
    enum
    {
        ONE = 2 + 1,
        ALL = 8 * 2 + 1
    };

    static const char text[] = "text\n\ntext\n\ntext\n\ntext\n\ntext\n\ntext\n\ntext\n\ntext";
    test_allocator_state shapes = {0};
    test_allocator_state memory = {0};
    const litryn_allocator store = test_allocator_make(&memory);
    setup was = {0}, now = {0};
    backend a = {0}, b = {0};
    CHECK(create(&was.f, text, 0) && resolve(&was.f, &was.typography) &&
          finish(&was, &a, LITRYN_TYPESETTING_LTR, test_allocator_make(&shapes)));
    CHECK(prepare(&now, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_plan_line lines[8];
    CHECK(was.tv.paragraph_count == 8 && now.tv.paragraph_count == 8);
    for (size_t i = 0; i < 8; ++i)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&now.tv, i);
        const size_t end = p.logical_start + p.logical_length;
        lines[i] = (litryn_line_plan_line){.paragraph = i,
                                           .logical_start = p.logical_start,
                                           .visible_end = end,
                                           .consumed_boundary = end,
                                           .end = LITRYN_LINEFLOW_PARAGRAPH_END};
    }
    litryn_line_plan plan = {.typesetting = was.shaped.result, .lines = lines, .line_count = 8};
    litryn_line_compose_request q = request(&was, &a, 80);
    litryn_line_compose_report old, next, cold;
    CHECK(litryn_line_compose_build_plan(store, &q, &plan, &old) == LITRYN_OK && old.result);
    cleanup(&was);
    CHECK(shapes.live_count == ALL);
    plan.typesetting = now.shaped.result;
    q = request(&now, &b, 80);
    CHECK(litryn_line_compose_build_plan(store, &q, &plan, &cold) == LITRYN_OK && cold.result);
    const litryn_line_compose_take takes[] = {
        {.paragraph = 1, .earlier = 3, .count = 1, .line = 1, .earlier_line = 3, .lines = 1},
        {.paragraph = 6, .earlier = 3, .count = 1, .line = 6, .earlier_line = 3, .lines = 1}};
    q.reuse = &(litryn_line_compose_reuse){
        .previous = old.result, .takes = takes, .take_count = 2, .verify = true};
    const size_t before = memory.live_bytes;
    for (size_t fail = 1;; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        next.result = old.result;
        const litryn_result result = litryn_line_compose_build_plan(store, &q, &plan, &next);
        if (result == LITRYN_OK)
        {
            CHECK(next.result && next.result != old.result);
            break;
        }
        CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY && next.result == old.result &&
              memory.live_bytes == before && !memory.metadata_error && shapes.live_count == ALL &&
              litryn_line_compose_equal(old.result, cold.result));
    }
    litryn_line_compose_destroy(old.result);
    CHECK(shapes.live_count == ONE && litryn_line_compose_equal(next.result, cold.result));
    litryn_line_compose_view moved;
    CHECK(litryn_line_compose_get(next.result, &moved) == LITRYN_OK && moved.piece_count > 1 &&
          cluster_records(&moved));
    litryn_line_compose_destroy(cold.result);
    litryn_line_compose_destroy(next.result);
    CHECK(!shapes.live_count && !shapes.metadata_error && !memory.live_count &&
          !memory.metadata_error);
    cleanup(&now);
    puts("PASS a paragraph taken twice holds only its own shaping through failure and retry");
    return true;
}

static litryn_line_selection selected_at(const void *user, size_t line)
{
    const litryn_line_selection *selected = user;
    return selected[line];
}

/* The lines of a long text's first paragraph are composed in the room they take in a short text. */
static bool room_of_what_is_composed(void)
{
    enum
    {
        PARAGRAPHS = 400
    };

    size_t largest[2];
    for (size_t k = 0; k < 2; ++k)
    {
        static char text[8 * PARAGRAPHS];
        size_t used = 0;
        for (size_t i = 0; i < (k ? PARAGRAPHS : 2); ++i)
        {
            used += (size_t)snprintf(text + used, sizeof(text) - used, "%sab cd", i ? "\n\n" : "");
        }
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, text, 2, &b, LITRYN_TYPESETTING_AUTO));
        const litryn_line_plan_line line = {
            .visible_end = 5, .consumed_boundary = 5, .end = LITRYN_LINEFLOW_PARAGRAPH_END};
        const litryn_line_plan plan = {
            .typesetting = s.shaped.result, .lines = &line, .line_count = 1, .paragraph_count = 1};
        litryn_line_compose_request q = request(&s, &b, 50);
        CHECK(litryn_flow_create(litryn_allocator_system(), s.shaped.result, 50, &q.engine) ==
              LITRYN_OK);
        test_allocator_state memory = {0};
        litryn_line_compose_report r;
        CHECK(litryn_line_compose_build_plan(test_allocator_make(&memory), &q, &plan, &r) ==
                  LITRYN_OK &&
              r.result);
        largest[k] = memory.largest;
        litryn_line_compose_destroy(r.result);
        CHECK(!memory.live_count && !memory.metadata_error);
        litryn_flow_destroy(q.engine);
        cleanup(&s);
    }
    CHECK(largest[0] == largest[1]);
    puts("PASS a composition takes the room of what it composes");
    return true;
}

static bool measured_plan(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "ab cd ef", 2, &b, LITRYN_TYPESETTING_AUTO));
    const size_t ends[] = {3, 6, 8};
    const litryn_layout_unit measures[] = {20, 40, 0};
    const litryn_layout_unit natural[] = {30, 30, 20};
    litryn_line_plan_line lines[3] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_linebreak_opportunity broken;
        CHECK(litryn_linebreak_at(&s.tv, 0, ends[i], &broken));
        lines[i] = (litryn_line_plan_line){.logical_start = i ? ends[i - 1] : 0,
                                           .visible_end = ends[i],
                                           .consumed_boundary = ends[i],
                                           .end = i == 2 ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                         : LITRYN_LINEFLOW_SOFT_WRAP,
                                           .measure = measures[i]};
    }
    litryn_line_plan plan = {.typesetting = s.shaped.result, .lines = lines, .line_count = 3};
    litryn_line_compose_request q = request(&s, &b, 50);
    test_allocator_state memory = {0};
    litryn_line_compose_report r;
    CHECK(litryn_line_compose_build_plan(test_allocator_make(&memory), &q, &plan, &r) ==
              LITRYN_OK &&
          r.result);
    litryn_line_compose_view v;
    CHECK(litryn_line_compose_get(r.result, &v) == LITRYN_OK && v.line_count == 3);
    CHECK(coverage(&v) && v.display_length == 8 && !memcmp(v.display_utf8, "ab cd ef", 8));
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(litryn_line_compose_line_at(&v, i).max_inline_advance ==
                  (i == 2 ? 50 : measures[i]) &&
              litryn_line_compose_line_at(&v, i).natural_advance == natural[i] &&
              litryn_line_compose_line_at(&v, i).overfull == (i == 0));
    }
    const size_t attempts = memory.attempts;
    litryn_line_compose_destroy(r.result);
    CHECK(!memory.live_count && !memory.metadata_error);
    litryn_line_compose_report sentinel;
    memset(&sentinel, 0x5a, sizeof(sentinel));
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        r = sentinel;
        CHECK(litryn_line_compose_build_plan(test_allocator_make(&memory), &q, &plan, &r) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !memcmp(&r, &sentinel, sizeof(r)));
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    memory.fail_on_attempt = 0;

    litryn_line_selection records[3] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        records[i] = (litryn_line_selection){
            .line = lines[i], .origin = {.making = 4, .index = (litryn_u32)i, .lines = 3}};
    }
    plan.lines = NULL;
    plan.read = selected_at;
    plan.user = records;
    CHECK(litryn_line_compose_build_plan(test_allocator_make(&memory), &q, &plan, &r) ==
              LITRYN_OK &&
          r.result);
    CHECK(litryn_line_compose_get(r.result, &v) == LITRYN_OK && v.line_count == 3 && coverage(&v));
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_line_compose_line l = litryn_line_compose_line_at(&v, i);
        CHECK(litryn_line_origin_equal(l.origin, records[i].origin) &&
              l.natural_advance == natural[i]);
    }
    litryn_line_compose_destroy(r.result);
    plan.lines = lines;
    CHECK(litryn_line_compose_build_plan(test_allocator_make(&memory), &q, &plan, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    plan.lines = NULL;
    plan.user = NULL;
    CHECK(litryn_line_compose_build_plan(test_allocator_make(&memory), &q, &plan, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    plan = (litryn_line_plan){
        .typesetting = q.typesetting, .lines = lines, .line_count = SIZE_MAX / sizeof *lines + 1};
    CHECK(litryn_line_compose_build_plan(test_allocator_make(&memory), &q, &plan, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memory.live_count && !memory.metadata_error);
    cleanup(&s);
    puts("PASS explicit per-line measures, uniform fallback and allocation atomicity");
    return true;
}

/* ---- Lines taken from an earlier composition. ---- */

enum
{
    WRITTEN_LINES = 24,
    WRITTEN_WORDS = 16
};

/* How a line written by hand ends: at a break in its paragraph, after a space or a soft hyphen or
 * at a line separator, or with its paragraph, a separator there leaving an empty last line. */
typedef enum written_end
{
    WRITTEN_SPACE,
    WRITTEN_SOFT_HYPHEN,
    WRITTEN_SEPARATOR,
    WRITTEN_PARAGRAPH,
    WRITTEN_EMPTY_LAST
} written_end;

typedef struct written_line
{
    char words[WRITTEN_WORDS];
    written_end end;
} written_line;

/* A text written line by line, its last line the end of a paragraph, and its composition in those
 * very lines. */
typedef struct written
{
    written_line text[WRITTEN_LINES];
    size_t count;
    setup s;
    backend b;
    litryn_line_selection lines[2 * WRITTEN_LINES];
    size_t first[WRITTEN_LINES + 1]; /* Each written line's first one of `lines`. */
    size_t paragraph[WRITTEN_LINES];
    litryn_line_plan plan;
    litryn_line_compose_result *made;
} written;

static bool ends_paragraph(const written *w, size_t i)
{
    return w->text[i].end >= WRITTEN_PARAGRAPH;
}

/* What stands before line i: a paragraph's start, or how the line before it ends. */
static written_end written_before(const written *w, size_t i)
{
    return !i || ends_paragraph(w, i - 1) ? WRITTEN_PARAGRAPH : w->text[i - 1].end;
}

/* Shapes the text and selects its lines, not named yet. */
static bool written_open(written *w, unsigned policy_kind)
{
    static const char *const ends[] = {" ", "\xc2\xad", "\xe2\x80\xa8", "", "\xe2\x80\xa8"};
    static const size_t lengths[] = {1, 2, 1, 0, 1}; /* As the paragraph holds them. */
    char text[WRITTEN_LINES * (WRITTEN_WORDS + 8)];
    size_t n = 0;
    for (size_t i = 0; i < w->count; ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s%s", w->text[i].words,
                              ends[w->text[i].end],
                              ends_paragraph(w, i) && i + 1 < w->count ? "\n\n" : "");
    }
    CHECK(n < sizeof(text));
    w->b = (backend){.concat = true, .unsafe_spaces = true, .policy_kind = policy_kind};
    CHECK(prepare(&w->s, text, 0, &w->b, LITRYN_TYPESETTING_LTR));
    size_t at = 0;
    size_t pi = 0;
    size_t k = 0;
    memset(w->lines, 0, sizeof(w->lines));
    for (size_t i = 0; i < w->count; ++i)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&w->s.tv, pi);
        const size_t start = written_before(w, i) == WRITTEN_PARAGRAPH ? p.logical_start : at;
        litryn_linebreak_opportunity o;
        at = start + strlen(w->text[i].words) + lengths[w->text[i].end];
        CHECK(litryn_linebreak_at(&w->s.tv, pi, at, &o));
        w->first[i] = k;
        w->paragraph[i] = pi;
        w->lines[k++].line = (litryn_line_plan_line){.paragraph = pi,
                                                     .logical_start = start,
                                                     .visible_end = o.visible_end,
                                                     .consumed_boundary = at,
                                                     .end = litryn_lineflow_end_of(&o)};
        if (w->text[i].end == WRITTEN_EMPTY_LAST)
        {
            w->lines[k++].line = (litryn_line_plan_line){.paragraph = pi,
                                                         .logical_start = at,
                                                         .visible_end = at,
                                                         .consumed_boundary = at,
                                                         .end = LITRYN_LINEFLOW_PARAGRAPH_END,
                                                         .continuation = true};
        }
        if (ends_paragraph(w, i))
        {
            CHECK(at == p.logical_start + p.logical_length);
            ++pi;
        }
    }
    CHECK(pi == w->s.tv.paragraph_count);
    w->first[w->count] = k;
    w->plan = (litryn_line_plan){
        .typesetting = w->s.shaped.result, .line_count = k, .read = selected_at, .user = w->lines};
    return true;
}

/* What a text takes of the one before it. */
typedef struct written_takes
{
    size_t from[2 * WRITTEN_LINES]; /* The line that each selected one was, SIZE_MAX for none. */
    litryn_line_compose_take take[2 * WRITTEN_LINES];
    size_t count, lines;
    size_t named;   /* The lines that keep their names. */
    bool ascending; /* Each after the one before it there too. */
} written_takes;

/* The lines of `w` that `was` has word for word, between the same breaks: the next one there, or
 * from its start on again. */
static void written_from(const written *w, const written *was, written_takes *t)
{
    size_t next = 0;
    *t = (written_takes){0};
    for (size_t i = 0; i < w->count; ++i)
    {
        size_t from = SIZE_MAX;
        for (size_t n = 0; n < was->count && from == SIZE_MAX; ++n)
        {
            const size_t j = (next + n) % was->count;
            if (!strcmp(was->text[j].words, w->text[i].words) &&
                was->text[j].end == w->text[i].end &&
                written_before(was, j) == written_before(w, i))
            {
                from = j;
            }
        }
        for (size_t k = w->first[i]; k < w->first[i + 1]; ++k)
        {
            t->from[k] = from == SIZE_MAX ? SIZE_MAX : was->first[from] + (k - w->first[i]);
        }
        next = from == SIZE_MAX ? next : from + 1;
    }
}

/* Names w's lines: a paragraph taken whole keeps its lines' names, once. Of another a line taken
 * keeps its own where all those named with it follow one another, and else is known as the one it
 * was; and the takes. */
static bool written_name(written *w, const written *was, written_takes *t, litryn_u64 making)
{
    bool given[2 * WRITTEN_LINES] = {false}; /* By line of `was`: its name, to one line. */
    bool named[2 * WRITTEN_LINES] = {false};
    t->ascending = true;
    for (size_t i = 0, end = 0; i < w->count; i = end)
    {
        const size_t a = w->first[i];
        for (end = i + 1; !ends_paragraph(w, end - 1); ++end)
        {
        }
        const size_t lines = w->first[end] - a;
        const size_t from = t->from[a];
        bool whole = from != SIZE_MAX;
        for (size_t k = 0; k < lines; ++k)
        {
            whole = whole && t->from[a + k] == from + k && !given[from + k];
        }
        for (size_t k = 0; whole && k < lines; ++k)
        {
            w->lines[a + k].origin = was->lines[from + k].origin;
            given[from + k] = named[a + k] = true;
        }
        for (size_t k = 0, n = 0; k < lines; k += n)
        {
            for (n = 1; k + n < lines && t->from[a + k + n] == t->from[a + k] + n; ++n)
            {
            }
            if (t->from[a + k] == SIZE_MAX)
            {
                n = 1;
                continue;
            }
            const size_t earlier = t->from[a + k];
            t->take[t->count] =
                (litryn_line_compose_take){.paragraph = w->paragraph[i],
                                           .earlier = was->lines[earlier].line.paragraph,
                                           .count = whole,
                                           .line = a + k,
                                           .earlier_line = earlier,
                                           .lines = n};
            const litryn_line_compose_take *last = t->count ? &t->take[t->count - 1] : NULL;
            t->ascending &= !last || last->earlier_line + last->lines <= earlier;
            t->lines += n;
            ++t->count;
            CHECK(!whole || n == lines);
        }
    }
    for (size_t k = 0; k < w->plan.line_count; ++k)
    {
        if (named[k] || t->from[k] == SIZE_MAX || was->lines[t->from[k]].origin.index)
        {
            continue;
        }
        const litryn_line_origin o = was->lines[t->from[k]].origin;
        size_t n = 0;
        while (n < o.lines && k + n < w->plan.line_count && !named[k + n] &&
               t->from[k + n] != SIZE_MAX && !given[t->from[k + n]] &&
               was->lines[t->from[k + n]].origin.making == o.making &&
               was->lines[t->from[k + n]].origin.index == n)
        {
            ++n;
        }
        for (size_t j = 0; n == o.lines && j < n; ++j)
        {
            w->lines[k + j].origin = was->lines[t->from[k + j]].origin;
            given[t->from[k + j]] = named[k + j] = true;
        }
    }
    litryn_u32 made = 0;
    for (size_t k = 0; k < w->plan.line_count; ++k)
    {
        made += !named[k];
    }
    t->named = w->plan.line_count - made;
    for (size_t k = 0, index = 0; k < w->plan.line_count; ++k)
    {
        if (!named[k])
        {
            const litryn_line_origin o =
                t->from[k] == SIZE_MAX ? (litryn_line_origin){0} : was->lines[t->from[k]].origin;
            w->lines[k].origin = (litryn_line_origin){.making = making,
                                                      .index = (litryn_u32)index++,
                                                      .lines = made,
                                                      .kept_making = o.making,
                                                      .kept_index = o.index,
                                                      .kept_lines = o.lines};
        }
    }
    return true;
}

static litryn_u64 written_random(litryn_u64 *seed, litryn_u64 below)
{
    *seed = *seed * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (*seed >> 33) % below;
}

/* Three letters at least, those at either end one word's: what a hyphen changes before a line's
 * end and after its start stays apart. */
static written_line written_anew(litryn_u64 *seed)
{
    written_line l = {.end = (written_end)written_random(seed, 3)};
    const size_t n = 3 + (size_t)written_random(seed, WRITTEN_WORDS - 4);
    for (size_t i = 0; i < n; ++i)
    {
        const bool space = i > 1 && i + 2 < n && l.words[i - 1] != ' ' && !written_random(seed, 4);
        l.words[i] = space ? ' ' : (char)('a' + written_random(seed, 26));
    }
    return l;
}

/* One edit of the text: a line written anew, one more, one less, a paragraph parted after a line
 * or joined with the next, or a line said again elsewhere with the end it has, so that a paragraph
 * of one line can stand twice. */
static void written_edit(written *w, litryn_u64 *seed)
{
    const size_t i = (size_t)written_random(seed, w->count);
    written_line *l = &w->text[i];
    switch (written_random(seed, 7))
    {
        case 0:
        {
            const written_end end = l->end;
            *l = written_anew(seed);
            l->end = end >= WRITTEN_PARAGRAPH ? end : l->end;
            break;
        }
        case 1:
        case 2:
            if (w->count < WRITTEN_LINES)
            {
                memmove(l + 1, l, (w->count - i) * sizeof(*l));
                *l = written_random(seed, 3) ? written_anew(seed)
                                             : w->text[written_random(seed, w->count)];
                ++w->count;
            }
            break;
        case 3:
            if (w->count > 1)
            {
                memmove(l, l + 1, (w->count - i - 1) * sizeof(*l));
                --w->count;
            }
            break;
        case 4:
            l->end = written_random(seed, 4) ? WRITTEN_PARAGRAPH : WRITTEN_EMPTY_LAST;
            break;
        default:
            l->end = (written_end)written_random(seed, 3);
            break;
    }
    if (!ends_paragraph(w, w->count - 1))
    {
        w->text[w->count - 1].end = WRITTEN_PARAGRAPH;
    }
}

typedef struct written_met
{
    size_t sides, joined, parted, again, all, empty_taken, empty_made, after_hyphen, unordered;
} written_met;

/* What a text's takes are examples of. */
static void written_meets(const written *w, const written_takes *t, written_met *met)
{
    for (size_t k = 0; k < t->count; ++k)
    {
        const litryn_line_compose_take *x = &t->take[k];
        for (size_t j = 0; j < k; ++j)
        {
            const litryn_line_compose_take *a = &t->take[j];
            const bool lines = !a->count && !x->count;
            met->sides += lines && a->paragraph == x->paragraph && a->earlier == x->earlier;
            met->joined += lines && a->paragraph == x->paragraph && a->earlier != x->earlier;
            met->parted += lines && a->paragraph != x->paragraph && a->earlier == x->earlier;
            met->again += x->earlier_line < a->earlier_line + a->lines &&
                          x->earlier_line + x->lines > a->earlier_line;
        }
        met->all += !x->count &&
                    (!x->line || w->lines[x->line - 1].line.paragraph != x->paragraph) &&
                    (x->line + x->lines == w->plan.line_count ||
                     w->lines[x->line + x->lines].line.paragraph != x->paragraph);
    }
    for (size_t i = 0; i < w->count; ++i)
    {
        const bool taken = t->from[w->first[i]] != SIZE_MAX;
        met->empty_taken += taken && w->text[i].end == WRITTEN_EMPTY_LAST;
        met->empty_made += !taken && w->text[i].end == WRITTEN_EMPTY_LAST;
        met->after_hyphen += i && !taken && w->text[i - 1].end == WRITTEN_SOFT_HYPHEN &&
                             t->from[w->first[i - 1]] != SIZE_MAX;
    }
    met->unordered += !t->ascending;
}

/* The lines a composition says it has from the one it patched. */
static size_t written_told(const litryn_line_compose_patch *p, size_t before)
{
    size_t lines = 0;
    for (size_t k = 0; k <= p->made.lines.count; ++k)
    {
        lines += litryn_edit_index_gap(&p->made.lines, k, before).count;
    }
    return lines;
}

/* Texts edited at random and composed taking every line that the text before had: equal to ones
 * composed afresh, whose lines alone are composed, and telling what they kept of the last one and
 * of the first. The last text's inputs are gone by then. No failure leaves anything behind. */
static bool kept_lines(void)
{
    const size_t texts = test_size_reduced() ? 60 : 240;

    enum
    {
        EDITS = 12
    };

    test_allocator_state memory = {0};
    const litryn_allocator store = test_allocator_make(&memory);
    written_met met = {0};
    size_t reaching = 0;
    written *w = calloc(2, sizeof(*w));
    CHECK(w);
    for (size_t seed = 0; seed < texts; ++seed)
    {
        litryn_u64 random = seed * 977 + 5;
        litryn_line_compose_result *first = NULL;
        for (size_t e = 0; e < EDITS; ++e)
        {
            written *now = &w[e % 2];
            const written *was = &w[1 - e % 2];
            written_takes t = {.ascending = true};
            if (!e)
            {
                now->count = 1 + (size_t)written_random(&random, 8);
                for (size_t i = 0; i < now->count; ++i)
                {
                    now->text[i] = written_anew(&random);
                }
                now->text[now->count - 1].end = WRITTEN_PARAGRAPH;
            }
            else
            {
                memcpy(now->text, was->text, sizeof(now->text));
                now->count = was->count;
                for (size_t n = (size_t)written_random(&random, 4); n--;)
                {
                    written_edit(now, &random);
                }
            }
            CHECK(written_open(now, (unsigned)(seed % 3)));
            if (e)
            {
                written_from(now, was, &t);
            }
            else
            {
                memset(t.from, 0xff, sizeof(t.from));
            }
            CHECK(written_name(now, was, &t, 1000 * (seed + 1) + 10 * e));
            written_meets(now, &t, &met);
            litryn_line_compose_request q = request(&now->s, &now->b, 60);
            litryn_line_compose_report cold;
            CHECK(litryn_line_compose_build_plan(store, &q, &now->plan, &cold) == LITRYN_OK &&
                  cold.result);
            q.stamp = e + 1;
            q.reach = 1;
            q.reuse = e ? &(litryn_line_compose_reuse){.previous = was->made,
                                                       .takes = t.take,
                                                       .take_count = t.count,
                                                       .verify = seed % 2 != 0}
                        : NULL;
            const size_t before = memory.live_bytes;
            litryn_line_compose_report r;
            for (size_t fail = seed < 8 ? 1 : 0;; ++fail)
            {
                memory.fail_on_attempt = fail ? memory.attempts + fail : 0;
                r.result = cold.result;
                const litryn_result status =
                    litryn_line_compose_build_plan(store, &q, &now->plan, &r);
                if (status == LITRYN_OK)
                {
                    break;
                }
                CHECK(fail && status == LITRYN_ERROR_OUT_OF_MEMORY && r.result == cold.result &&
                      memory.live_bytes == before && !memory.metadata_error);
            }
            memory.fail_on_attempt = 0;
            CHECK(r.result && litryn_line_compose_equal(r.result, cold.result));
            CHECK(r.work.copied_lines == t.lines && r.work.lines == now->plan.line_count);
            CHECK(cold.work.lines == now->plan.line_count && !cold.work.copied_lines);
            litryn_line_compose_view v;
            CHECK(litryn_line_compose_get(r.result, &v) == LITRYN_OK && cluster_records(&v));
            litryn_line_compose_patch p;
            CHECK(litryn_line_compose_patch_get(r.result, &p) == LITRYN_OK);
            CHECK(p.from == (t.named ? e : 0));
            if (p.from)
            {
                CHECK(patch_tells(was->made, r.result, &p));
                CHECK(!t.ascending || written_told(&p, was->plan.line_count) == t.named);
            }
            const litryn_line_compose_patch *reach =
                e ? litryn_line_compose_patch_from(r.result, 1) : NULL;
            if (reach)
            {
                CHECK(reach->from == 1 && patch_tells(first, r.result, reach));
                reaching += e > 1;
            }
            litryn_line_compose_destroy(cold.result);
            if (e)
            {
                litryn_line_compose_destroy(was->made);
            }
            else
            {
                first = r.result;
                litryn_line_compose_retain(first);
            }
            now->made = r.result;
            cleanup(&now->s);
        }
        litryn_line_compose_destroy(w[(EDITS - 1) % 2].made);
        litryn_line_compose_destroy(first);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    free(w);
    CHECK(met.sides && met.joined && met.parted && met.again && met.all && met.empty_taken &&
          met.empty_made && met.after_hyphen && met.unordered && reaching);
    printf("PASS lines taken from an earlier composition: %zu either side of an edit, %zu joined, "
           "%zu parted, %zu paragraphs of them all\n",
           met.sides, met.joined, met.parted, met.all);
    return true;
}

/* Takes that are not what they say are refused: lines out of a text's reach, of other paragraphs,
 * out of order, of none, and one line of the two that a separator at a paragraph's end makes. */
static bool kept_lines_refused(void)
{
    static const struct
    {
        litryn_line_compose_take take[2];
        size_t count;
        bool made;
    } cases[] = {
        {{{.lines = 3},
          {.paragraph = 1, .earlier = 1, .count = 1, .line = 3, .earlier_line = 3, .lines = 1}},
         2,
         true},
        {{{.lines = 1}, {.line = 1, .earlier_line = 1, .lines = 2}}, 2, true},
        {{{.lines = 1}}, 1, true},
        {{{.lines = 2}}, 1, false},
        {{{.line = 2, .earlier_line = 2, .lines = 1}}, 1, false},
        {{{.lines = 0}}, 1, false},
        {{{.lines = 4}}, 1, false},
        {{{.count = 1, .lines = 2}}, 1, false},
        {{{.line = 3, .earlier_line = 3, .lines = 1}}, 1, false},
        {{{.paragraph = 1, .line = 3, .earlier_line = 3, .lines = 1}}, 1, false},
        {{{.line = 1, .earlier_line = 1, .lines = 2}, {.lines = 1}}, 2, false},
        {{{.lines = 1}, {.lines = 1}}, 2, false},
        {{{.line = 1, .lines = 1}}, 1, false},
        {{{.paragraph = 2, .count = 1, .line = 3, .lines = 1}}, 1, false}};

    written *w = calloc(1, sizeof(*w));
    CHECK(w);
    w->text[0] = (written_line){.words = "one two", .end = WRITTEN_SPACE};
    w->text[1] = (written_line){.words = "three", .end = WRITTEN_EMPTY_LAST};
    w->text[2] = (written_line){.words = "four", .end = WRITTEN_PARAGRAPH};
    w->count = 3;
    CHECK(written_open(w, 0) && w->plan.line_count == 4);
    for (size_t k = 0; k < 4; ++k)
    {
        w->lines[k].origin = (litryn_line_origin){.making = 1, .index = (litryn_u32)k, .lines = 4};
    }
    litryn_line_compose_request q = request(&w->s, &w->b, 60);
    litryn_line_compose_report cold;
    CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &q, &w->plan, &cold) ==
              LITRYN_OK &&
          cold.result);
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        q.reuse = &(litryn_line_compose_reuse){.previous = cold.result,
                                               .takes = cases[i].take,
                                               .take_count = cases[i].count,
                                               .verify = true};
        litryn_line_compose_report r = {0};
        const litryn_result status =
            litryn_line_compose_build_plan(litryn_allocator_system(), &q, &w->plan, &r);
        CHECK(status == (cases[i].made ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(!r.result == !cases[i].made &&
              (!r.result || litryn_line_compose_equal(r.result, cold.result)));
        litryn_line_compose_destroy(r.result);
    }
    litryn_line_compose_destroy(cold.result);
    cleanup(&w->s);
    free(w);
    puts("PASS takes that are not what they say are refused");
    return true;
}

static bool patched(void)
{
    for (unsigned narrow = 0; narrow < 2; ++narrow)
    {
        setup s;
        backend b = {.concat = true, .unsafe_spaces = true, .patch_advance = narrow ? 1 : 12};
        CHECK(prepare(&s, "aa bb cc", 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 25, &r, &v));
        CHECK(v.line_count >= 2 && litryn_line_compose_line_at(&v, 0).consumed_boundary == 3);
        CHECK(litryn_line_compose_line_at(&v, 0).natural_advance == (narrow ? 21 : 32) &&
              litryn_line_compose_line_at(&v, 0).overfull == !narrow);
        CHECK(r.work.reconstructions >= 1 && r.work.prefix_lines >= 1 && coverage(&v));
        CHECK(litryn_line_compose_glyph_at(&v, 2).glyph == ' ' + 1000 &&
              litryn_line_compose_glyph_at(&v, 3).glyph == 'b' + 1000);
        litryn_line_compose_destroy(r.result);
        cleanup(&s);
    }
    for (unsigned k = 0; k < 3; ++k)
    {
        setup s;
        backend b = {.concat = true, .policy_kind = k};
        CHECK(prepare(&s, "ab­cd ef gh", 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 25, &r, &v));
        CHECK(litryn_line_compose_line_at(&v, 0).consumed_boundary == 4 &&
              *text_at(&s.text, 2) == 0xc2 && *text_at(&s.text, 3) == 0xad);
        CHECK(r.work.discretionaries == 1 && b.policies == 1 && coverage(&v));
        bool transformed = false;
        for (size_t i = 0; i < v.mapping_count; ++i)
            if (v.mappings[i].origin == LITRYN_LINE_DISCRETIONARY_REPLACEMENT)
            {
                CHECK(v.mappings[i].logical_start == 2 && v.mappings[i].logical_length == 2);
                transformed = true;
            }
        CHECK(transformed);
        litryn_line_compose_destroy(r.result);
        cleanup(&s);
    }
    puts("PASS unsafe/discretionary composed patches and final widths");
    return true;
}

static bool prefix_and_chains(void)
{
    const char *cases[] = {"aa bb cc dd", "aa bb­cc dd", "aa­bb cc dd", "aa­bb­cc dd"};
    for (size_t i = 0; i < 4; ++i)
    {
        setup s;
        backend b = {.concat = true, .unsafe_spaces = true};
        CHECK(prepare(&s, cases[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 15, &r, &v));
        CHECK(r.work.deferred_handoffs >= 2 && r.work.prefix_lines >= 1 && coverage(&v));
        if (i == 1 || i == 3)
            CHECK(b.floors > 0);
        printf("compose chain=%zu lines=%zu unsafe=%zu discretionary=%zu floors=%zu\n", i,
               v.line_count, r.work.reconstructions, r.work.discretionaries, b.floors);
        litryn_line_compose_destroy(r.result);
        cleanup(&s);
    }
    for (unsigned k = 0; k < 3; ++k)
    {
        setup s;
        backend b = {.concat = true, .policy_kind = k, .mark_advance = 50};
        CHECK(prepare(&s, "ab­", 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 10, &r, &v));
        CHECK(v.line_count == (k == 1 ? 2u : 1u));
        if (k == 1)
        {
            CHECK(litryn_line_compose_line_at(&v, 1).logical_length == 0 &&
                  litryn_line_compose_line_at(&v, 1).logical_start == 4);
            CHECK(litryn_line_compose_line_at(&v, 1).display_length == 3 &&
                  litryn_line_compose_line_at(&v, 1).natural_advance == 50);
            CHECK(litryn_line_compose_bidi_at(&v, litryn_line_compose_line_at(&v, 1).first_bidi_run)
                      .synthetic &&
                  litryn_line_compose_line_at(&v, 1).overfull);
            const litryn_line_compose_cluster c_value = litryn_line_compose_cluster_at(
                                                  &v, litryn_line_compose_visual_at(
                                                          &v, litryn_line_compose_line_at(&v, 1)
                                                                  .first_visual_cluster)),
                                              *c = &c_value;
            CHECK(c->logical_length == 0 && c->logical_start == 4 &&
                  c->affinity == LITRYN_LINE_COMPOSE_AFTER);
        }
        CHECK(coverage(&v));
        litryn_line_compose_destroy(r.result);
        cleanup(&s);
    }
    for (unsigned k = 0; k < 2; ++k)
    {
        setup s;
        backend b = {.concat = true, .policy_kind = k ? 1u : 2u, .mark_advance = 35};
        CHECK(prepare(&s, "ab­cd ef gh", 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 25, &r, &v));
        printf("prefix k=%u width=%lld end=%zu\n", k,
               (long long)litryn_line_compose_line_at(&v, 1).natural_advance,
               litryn_line_compose_line_at(&v, 1).consumed_boundary);
        CHECK(litryn_line_compose_line_at(&v, 1).natural_advance == (k ? 67 : 32));
        CHECK(litryn_line_compose_line_at(&v, 1).overfull && r.work.prefix_lines > 0);
        litryn_line_compose_destroy(r.result);
        cleanup(&s);
    }
    /* Without concat certification the whole right run is atomic, including
     * otherwise legal opportunities inside its replaced range. */
    setup s;
    backend b = {.combined = true};
    CHECK(prepare(&s, "aa bb cc dd", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_line_compose_report r;
    litryn_line_compose_view v;
    CHECK(compose(&s, &b, 1, &r, &v));
    CHECK(v.line_count == 2 &&
          litryn_line_compose_line_at(&v, 1).consumed_boundary == s.text.utf8_length);
    CHECK(coverage(&v));
    litryn_line_compose_destroy(r.result);
    cleanup(&s);
    /* A policy cannot consume an already published active prefix. */
    b = (backend){.concat = true, .policy_kind = 3};
    CHECK(prepare(&s, "aa­bb­cc", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_line_compose_request q = request(&s, &b, 10);
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
    CHECK(r.result == NULL && r.outcome == LITRYN_LINE_COMPOSE_DISCRETIONARY_REFUSED &&
          r.discretionary == LITRYN_LINE_DISCRETIONARY_UNSUPPORTED_TRANSFORM_RANGE);
    cleanup(&s);
    b = (backend){.concat = true, .unsafe_spaces = true, .bad_concat = true};
    CHECK(prepare(&s, "aa bb cc", 0, &b, LITRYN_TYPESETTING_AUTO));
    q = request(&s, &b, 10);
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
    CHECK(r.result == NULL && r.outcome == LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
    cleanup(&s);
    puts("PASS chained patches, floors, terminal insertion, atomic right coverage and overlap "
         "refusal");
    return true;
}

static bool display_controls(void)
{
    for (unsigned k = 0; k < 2; ++k)
    {
        setup s;
        backend b = {.concat = true, .policy_kind = k ? 1u : 2u, .mark_advance = 35};
        CHECK(prepare(&s, "aaaaaa­c d e f", 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 45, &r, &v));
        CHECK(litryn_line_compose_line_at(&v, 0).consumed_boundary == 8);
        CHECK(litryn_line_compose_line_at(&v, 1).consumed_boundary == (k ? 10u : 12u));
        CHECK(litryn_line_compose_line_at(&v, 1).natural_advance == (k ? 57 : 42));
        litryn_line_compose_destroy(r.result);
        cleanup(&s);
    }
    const backend modes[] = {
        {.empty = true},    {.zero = true},
        {.multiple = true}, {.negative = true},
        {.upem = 3},        {.concat = true, .unsafe_spaces = true, .multiple = true}};
    const char *texts[] = {"אב abc def", "aa \\format{bb}­cc dd", "\\format(font-size: 2pt){ab} cd",
                           "\xE2\x80\xABאב ab cd\xE2\x80\xAC ef"};
    for (size_t i = 0; i < sizeof modes / sizeof *modes; ++i)
        for (size_t j = 0; j < sizeof texts / sizeof *texts; ++j)
        {
            setup s;
            backend b = modes[i];
            CHECK(prepare(&s, texts[j], 0, &b, LITRYN_TYPESETTING_AUTO));
            litryn_line_compose_report r;
            litryn_line_compose_view v;
            CHECK(compose(&s, &b, 25, &r, &v));
            CHECK(coverage(&v));
            for (size_t c = 0; c < v.cluster_count; ++c)
            {
                const litryn_line_compose_cluster x_value = litryn_line_compose_cluster_at(&v, c),
                                                  *x = &x_value;
                for (size_t m = x->first_mapping; m < x->first_mapping + x->mapping_count; ++m)
                {
                    const litryn_line_compose_mapping *map = &v.mappings[m];
                    if (!map->logical_length)
                        continue;
                    bool found = false;
                    for (size_t a = 0; a < s.text.mapping_count; ++a)
                    {
                        const litryn_text_mapping source_value =
                            litryn_text_mapping_get(&s.text, a);
                        const litryn_text_mapping *source = &source_value;
                        if (source->logical_start < map->logical_start + map->logical_length &&
                            source->logical_start + source->logical_length > map->logical_start)
                        {
                            CHECK(source->origin.length > 0);
                            found = true;
                        }
                    }
                    CHECK(found);
                }
            }
            litryn_line_compose_destroy(r.result);
            cleanup(&s);
        }
    setup bilateral;
    backend spelling = {.concat = true, .policy_kind = 4};
    CHECK(prepare(&bilateral, "ab­cd", 0, &spelling, LITRYN_TYPESETTING_AUTO));
    litryn_line_compose_report br;
    litryn_line_compose_view bv;
    CHECK(compose(&bilateral, &spelling, 15, &br, &bv));
    CHECK(bv.display_length == 7 && memcmp(bv.display_utf8, "aB‐Cd", 7) == 0);
    CHECK(coverage(&bv));
    CHECK(text_reads(&bilateral.text, 0, "ab­cd", 6));
    litryn_line_compose_destroy(br.result);
    cleanup(&bilateral);
    setup refusal;
    backend partial = {.partial_cluster = true};
    CHECK(prepare(&refusal, "אב abc def", 0, &partial, LITRYN_TYPESETTING_AUTO));
    litryn_line_compose_request rq = request(&refusal, &partial, 70);
    litryn_line_compose_report rr;
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &rq, &rr) == LITRYN_OK);
    CHECK(rr.outcome == LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY && !rr.result);
    cleanup(&refusal);
    partial = (backend){0};
    CHECK(prepare(&refusal, "ab­cd", 0, &partial, LITRYN_TYPESETTING_AUTO));
    rq = request(&refusal, &partial, 100);
    rq.resolve_font = NULL;
    rq.shape = NULL;
    rq.policy = NULL;
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &rq, &rr) == LITRYN_OK && rr.result);
    CHECK(!partial.fonts && !partial.shapes && !partial.policies);
    litryn_line_compose_destroy(rr.result);
    cleanup(&refusal);
    puts("PASS insertion changes next wrap, glyph multiplicity/zero/signed metrics, RTL and "
         "provenance");
    return true;
}

static bool failure_lifetime(void)
{
    setup s;
    backend b = {.concat = true, .unsafe_spaces = true};
    CHECK(prepare(&s, "aa bb­cc dd\\newline()אב גד", 2, &b, LITRYN_TYPESETTING_AUTO));
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_typesetting_glyph original[128];
    CHECK(s.tv.glyph_count <= 128);
    const size_t original_bytes =
        shaping_copy(&s.tv, LITRYN_TYPESETTING_GLYPHS, original, sizeof original);
    CHECK(original_bytes != SIZE_MAX);
    test_allocator_state a = {0};
    litryn_line_compose_report r;
    litryn_line_compose_report sentinel;
    litryn_line_compose_request q = request(&s, &b, 15);
    CHECK(litryn_line_compose_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
    size_t attempts = a.attempts;
    litryn_line_compose_work expected = r.work;
    litryn_line_compose_destroy(r.result);
    CHECK(a.live_count == 0 && !a.metadata_error);
    memset(&sentinel, 0x5a, sizeof sentinel);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        memcpy(&r, &sentinel, sizeof r);
        CHECK(litryn_line_compose_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&r, &sentinel, sizeof r) == 0 && a.live_count == 0 && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_line_compose_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
        CHECK(memcmp(&expected, &r.work, sizeof expected) == 0);
        litryn_line_compose_destroy(r.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    for (unsigned fail = 1; fail <= 7; ++fail)
    {
        b.failure = fail;
        a = (test_allocator_state){0};
        memcpy(&r, &sentinel, sizeof r);
        litryn_result status = litryn_line_compose_build(test_allocator_make(&a), &q, &r);
        if (fail == 1 || fail == 4 || fail == 6)
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && memcmp(&r, &sentinel, sizeof r) == 0);
        else
            CHECK(status == LITRYN_OK && r.result == NULL);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    CHECK(shaping_same(&s.tv, LITRYN_TYPESETTING_GLYPHS, original, original_bytes));
    printf(
        "compose failures/retry=%zu; callback failures=7; detached source/CST; immutable glyphs\n",
        attempts);
    cleanup(&s);
    return true;
}

/* Canonical little-endian value hashing, independent of pointers, padding and
 * size_t width. This is shared verbatim by native and Wasm test execution. */
static uint64_t hash_value(uint64_t h, uint64_t n)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        h = (h ^ (n & 255)) * UINT64_C(1099511628211);
        n >>= 8;
    }
    return h;
}

#define HASH(value) h = hash_value(h, (uint64_t)(value))

static uint64_t fingerprint(const litryn_line_compose_view *v, const litryn_line_compose_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
    HASH(v->display_length);
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(v, i);
        HASH(p.input_paragraph);
        HASH(p.first_line);
        HASH(p.line_count);
    }
    for (size_t i = 0; i < v->display_length; ++i)
        HASH(v->display_utf8[i]);
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_line_compose_line x_at = litryn_line_compose_line_at(v, i);
        const litryn_line_compose_line *x = &x_at;
        HASH(x->paragraph);
        HASH(x->logical_start);
        HASH(x->logical_length);
        HASH(x->consumed_boundary);
        HASH(x->end);
        HASH(x->display_start);
        HASH(x->display_length);
        HASH(x->natural_advance);
        HASH(x->max_inline_advance);
        HASH(x->overfull);
        HASH(x->first_run);
        HASH(x->run_count);
        HASH(x->first_mapping);
        HASH(x->mapping_count);
        HASH(x->first_bidi_run);
        HASH(x->bidi_run_count);
        HASH(x->first_visual_cluster);
        HASH(x->visual_cluster_count);
    }
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_line_compose_mapping *x = &v->mappings[i];
        HASH(x->line);
        HASH(x->display_start);
        HASH(x->display_length);
        HASH(x->origin);
        HASH(x->logical_start);
        HASH(x->logical_length);
        HASH(x->affinity);
    }
    for (size_t i = 0; i < v->run_count; ++i)
    {
        const litryn_line_compose_run *x = &v->runs[i];
        HASH(x->line);
        HASH(x->display_start);
        HASH(x->display_length);
        HASH(x->face.value);
        HASH(x->level);
        HASH(x->direction);
        HASH(x->units_per_em);
        HASH(x->capabilities);
        HASH(x->first_glyph);
        HASH(x->glyph_count);
        HASH(x->first_cluster);
        HASH(x->cluster_count);
        HASH(x->measurement_fragment);
        HASH(x->key.family.offset);
        HASH(x->key.family.length);
        HASH(x->key.language.offset);
        HASH(x->key.language.length);
        HASH(x->key.size.absolute.numerator);
        HASH(x->key.size.absolute.denominator);
        HASH(x->key.size.absolute.negative);
        HASH(x->key.size.em.numerator);
        HASH(x->key.size.em.denominator);
        HASH(x->key.size.em.negative);
        HASH(x->key.weight);
        HASH(x->key.style);
        for (size_t j = 0; j < 4; ++j)
            HASH(x->script.tag[j]);
    }
    for (size_t i = 0; i < v->glyph_count; ++i)
    {
        const litryn_typesetting_glyph x_value = litryn_line_compose_glyph_at(v, i), *x = &x_value;
        HASH(x->glyph);
        HASH(x->x_advance);
        HASH(x->y_advance);
        HASH(x->x_offset);
        HASH(x->y_offset);
        HASH(x->flags);
        HASH(x->cluster);
    }
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_line_compose_cluster x_value = litryn_line_compose_cluster_at(v, i),
                                          *x = &x_value;
        HASH(x->run);
        HASH(x->display_start);
        HASH(x->display_length);
        HASH(x->first_glyph);
        HASH(x->glyph_count);
        HASH(x->flags);
        HASH(x->first_mapping);
        HASH(x->mapping_count);
        HASH(x->logical_start);
        HASH(x->logical_length);
        HASH(x->affinity);
        HASH(x->bidi_run);
    }
    for (size_t i = 0; i < v->bidi_run_count; ++i)
    {
        const litryn_line_compose_bidi_run x_at = litryn_line_compose_bidi_at(v, i);
        const litryn_line_compose_bidi_run *x = &x_at;
        HASH(x->line);
        HASH(x->logical_start);
        HASH(x->logical_length);
        HASH(x->level);
        HASH(x->direction);
        HASH(x->synthetic);
        HASH(x->first_visual_cluster);
        HASH(x->visual_cluster_count);
    }
    for (size_t i = 0; i < v->visual_cluster_count; ++i)
        HASH(litryn_line_compose_visual_at(v, i));
    HASH(w->paragraphs);
    HASH(w->lines);
    HASH(w->safe_selections);
    HASH(w->deferred_handoffs);
    HASH(w->reconstructions);
    HASH(w->discretionaries);
    HASH(w->patch_retries);
    HASH(w->prefix_lines);
    HASH(w->overfull);
    HASH(w->runs);
    HASH(w->glyphs);
    HASH(w->clusters);
    HASH(w->mappings);
    HASH(w->display_bytes);
    HASH(w->visual_clusters);
    HASH(w->peak_active_bytes);
    HASH(w->peak_active_clusters);
    HASH(w->flow.paragraphs);
    HASH(w->flow.lines);
    HASH(w->flow.overfull);
    HASH(w->flow.visual_clusters);
    HASH(w->flow.opportunities);
    HASH(w->flow.reusable_candidates);
    HASH(w->flow.deferred_candidates);
    HASH(w->flow.runs_measured);
    HASH(w->flow.clusters_measured);
    HASH(w->flow.glyph_advances);
    HASH(w->flow.candidate_queries);
    HASH(w->flow.index_steps);
    HASH(w->flow.bidi_lines);
    HASH(w->flow.bidi_runs);
    return h;
}

#undef HASH

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    uint64_t expected = 0;
    size_t allocations = 0;
    size_t fonts = 0;
    size_t shapes = 0;
    for (size_t n = 0; n < 3; ++n)
    {
        char text[16000];
        size_t used = 0;
        for (size_t i = 0; i < unrelated[n]; ++i)
        {
            memcpy(text + used, "other\n\n", 7);
            used += 7;
        }
        const char *target = "aa bb­cc dd\\newline()אב גד";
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
              tr.result);
        s.typography = tr.result;
        backend b = {.concat = true, .unsafe_spaces = true};
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO, litryn_allocator_system()));
        litryn_line_compose_request q = request(&s, &b, 15);
        test_allocator_state a = {0};
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(litryn_line_compose_build(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.result);
        CHECK(litryn_line_compose_get(r.result, &v) == LITRYN_OK);
        uint64_t h = fingerprint(&v, &r.work);
        if (!n)
        {
            expected = h;
            allocations = a.attempts;
            fonts = b.fonts;
            shapes = b.shapes;
        }
        CHECK(h == expected && allocations == a.attempts && fonts == b.fonts && shapes == b.shapes);
        printf("compose unrelated=%zu fingerprint=%016llx allocations=%zu fonts=%zu shapes=%zu "
               "lines=%zu\n",
               unrelated[n], (unsigned long long)h, a.attempts, b.fonts, b.shapes, v.line_count);
        litryn_line_compose_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        cleanup(&s);
    }
    for (size_t words = 32; words <= 2048; words *= 8)
    {
        char text[8192];
        for (size_t i = 0; i < words; ++i)
            memcpy(text + 2 * i, "a ", 2);
        text[2 * words - 1] = 0;
        setup s;
        backend b = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 20, &r, &v));
        CHECK(v.line_count == words && r.work.flow.glyph_advances == s.tv.glyph_count);
        CHECK(r.work.flow.index_steps < words * 200 && r.work.flow.candidate_queries <= words);
        CHECK(!b.fonts && !b.shapes && !b.policies);
        printf("compose words=%zu index_steps=%zu queries=%zu\n", words, r.work.flow.index_steps,
               r.work.flow.candidate_queries);
        litryn_line_compose_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

#ifdef LITRYN_TEST_HARFBUZZ
static litryn_result hb_font(void *user, const litryn_typesetting_font_request *q,
                             litryn_typesetting_font *out)
{
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}, .token = user};
    return LITRYN_OK;
}

static bool harfbuzz_smoke(void)
{
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1000);
    hb_font_t *f = hb_font_create(face);
    hb_font_set_scale(f, 123, 456);
    const char *texts[] = {"abcd­efgh", "abcd efgh"};
    for (size_t i = 0; i < 2; ++i)
    {
        setup s;
        CHECK(create(&s.f, texts[i], 0));
        litryn_typography_request tq = request_for(&s.f);
        tq.baseline.font_size.absolute.numerator = 1;
        tq.baseline.font_size.absolute.denominator = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        backend b = {.unsafe_spaces = true, .upem = 1000};
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO, litryn_allocator_system()));
        litryn_line_compose_request q = request(&s, &b, 1);
        litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system()};
        q.resolve_font = hb_font;
        q.font_user = f;
        q.shape = litryn_typesetting_harfbuzz_shape;
        q.shape_user = &ctx;
        litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(litryn_line_compose_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_line_compose_get(r.result, &v) == LITRYN_OK && v.line_count == 2 &&
              coverage(&v));
        CHECK(litryn_test_hb_trace.calls == 2);
        for (size_t j = 0; j < 2; ++j)
        {
            CHECK(litryn_test_hb_trace.clusters[j] == HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
            CHECK((litryn_test_hb_trace.flags[j] & HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT) != 0);
        }
        int x;
        int y;
        hb_font_get_scale(f, &x, &y);
        CHECK(x == 123 && y == 456);
        litryn_line_compose_destroy(r.result);
        cleanup(&s);
    }
    hb_font_destroy(f);
    hb_face_destroy(face);
    puts("PASS exact HarfBuzz14.5 unsafe/discretionary complete composition smoke");
    return true;
}
#endif

/* A decimal stop's text is measured as the composed line places it (LANGUAGE §4): the line
 * search's index (litryn_flow_select's tabbed widths, which the line composer and lineflow use)
 * takes the width between the tab and the full stop's edge facing it on the page, which the
 * composed line's natural advance holds. Hebrew after a decimal tab in a left-to-right paragraph
 * shows its letters before the full stop beyond it; a number in a right-to-left paragraph its
 * digits before it; Hebrew then a number in a left-to-right paragraph shows the number first, so
 * the Hebrew run stands beyond the full stop's run; Hebrew in a right-to-left paragraph has its
 * letters before the full stop on the tab's side, five of thirteen glyphs, measured from its run's
 * right edge (the run's width less the rest's), which rounds otherwise than the five alone, each
 * glyph 10/9 em; and the same with tracking. For each, the narrowest measure holding the
 * paragraph on one line is its natural advance and one unit less breaks it, each line within its
 * measure, and lineflow takes the same lines and widths. Mutants measuring the text logically,
 * flipping a run's side, measuring the right-to-left part directly or dropping its tracking each
 * fail here. */
#define DECIMAL_SOURCE \
    "\\style(probe, font-size: 0.1in, tab-stops: [(at: 2in, align: decimal)])\n" \
    "\\page(p, width: 6in, height: 4in){\\frame(f, x: 1in, y: 1in, width: 4in, height: 2in)}\n" \
    "\\story(s, through: [f]){\\block(probe){"
#define DECIMAL_TRACKED \
    "\\style(probe, font-size: 0.1in, tracking: 0.05em, " \
    "tab-stops: [(at: 2in, align: decimal)])\n" \
    "\\page(p, width: 6in, height: 4in){\\frame(f, x: 1in, y: 1in, width: 4in, height: 2in)}\n" \
    "\\story(s, through: [f]){\\block(probe){"

static bool decimal_stops_measured_on_page(void)
{
    static const struct
    {
        const char *text;
        litryn_typesetting_direction direction;
    } cases[] = {
        {DECIMAL_SOURCE
         "A\\tab "
         "\xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95\xd7\x96\xd7\x97.\xd7\x98 xxxx yy}}\n",
         LITRYN_TYPESETTING_LTR},
        {DECIMAL_SOURCE "\xd7\x90\\tab 1234567.8 \xd7\x90\xd7\x91 \xd7\x92\xd7\x93}}\n",
         LITRYN_TYPESETTING_RTL},
        {DECIMAL_SOURCE "A\\tab \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95 12.5 xxxx yy}}\n",
         LITRYN_TYPESETTING_LTR},
        {DECIMAL_SOURCE "\xd7\x90\\tab \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94."
                        "\xd7\x98 \xd7\x90\xd7\x91 \xd7\x92\xd7\x93}}\n",
         LITRYN_TYPESETTING_RTL},
        {DECIMAL_TRACKED "\xd7\x90\\tab \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94."
                         "\xd7\x98 \xd7\x90\xd7\x91 \xd7\x92\xd7\x93}}\n",
         LITRYN_TYPESETTING_RTL},
        {DECIMAL_TRACKED "\xd7\x90\\tab 1234567.8 \xd7\x90\xd7\x91 \xd7\x92\xd7\x93}}\n",
         LITRYN_TYPESETTING_RTL},
        {DECIMAL_TRACKED "A\\tab \xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95\xd7\x96\xd7\x97."
                         "\xd7\x98 xxxx yy}}\n",
         LITRYN_TYPESETTING_LTR},
    };

    const litryn_layout_unit glyph = LITRYN_LAYOUT_ONE_INCH / 9;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
    {
        setup s = {0};
        backend b = {.upem = 9};
        litryn_publishing_report graph;
        CHECK(create(&s.f, cases[i].text, 0));
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), s.f.source, source_id,
                                                s.f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_typography_request typography = request_for(&s.f);
        typography.publishing = graph.result;
        litryn_typography_resolution resolution;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &typography, &resolution) ==
                  LITRYN_OK &&
              resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        s.typography = resolution.result;
        CHECK(finish(&s, &b, cases[i].direction, litryn_allocator_system()));
        litryn_line_compose_report r;
        litryn_line_compose_view v;
        CHECK(compose(&s, &b, 100 * LITRYN_LAYOUT_ONE_INCH, &r, &v));
        CHECK(v.line_count == 1);
        const litryn_layout_unit natural = litryn_line_compose_line_at(&v, 0).natural_advance;
        litryn_line_compose_destroy(r.result);
        const litryn_layout_unit measures[] = {natural, natural - 1, natural - 3 * glyph};
        for (size_t m = 0; m < sizeof measures / sizeof *measures; ++m)
        {
            CHECK(compose(&s, &b, measures[m], &r, &v));
            CHECK(v.line_count == (m ? 2u : 1u));
            for (size_t j = 0; j < v.line_count; ++j)
            {
                CHECK(!litryn_line_compose_line_at(&v, j).overfull &&
                      litryn_line_compose_line_at(&v, j).natural_advance <= measures[m]);
            }
            litryn_lineflow_report f;
            litryn_lineflow_view fv;
            CHECK(execute(&s, measures[m], &f, &fv));
            CHECK(fv.line_count == v.line_count);
            for (size_t j = 0; j < v.line_count; ++j)
            {
                CHECK(fv.lines[j].logical_length ==
                          litryn_line_compose_line_at(&v, j).logical_length &&
                      fv.lines[j].natural_advance ==
                          litryn_line_compose_line_at(&v, j).natural_advance);
            }
            litryn_lineflow_destroy(f.result);
            litryn_line_compose_destroy(r.result);
        }
        cleanup(&s);
        litryn_publishing_report_destroy(&graph);
    }
    puts("PASS decimal stops: the line search measures a decimal stop's text as the composed "
         "line places it, in either direction");
    return true;
}

/* The line search after a RIGHT patch (PARAGRAPH_OPTIMIZATION "Measurement groups"): its first run
 * slice is measured with the patch's glyphs, which the index reads about the start's prefix less
 * the patch's design. litryn_flow_select's choice is the last candidate whose joined width
 * (litryn_flow_width_joined) fits, for joins of several designs at every start, at measures of
 * each candidate's joined width and a unit less, with scaled, negative and nonmonotonic advances,
 * in one run and across runs of other sizes. Mutants fitting by the original slice alone, or
 * measuring the rest of the first run without the join, fail here. */
static bool joined_selection(void)
{
    size_t compared = 0;
    size_t moved = 0;
    for (unsigned metric = 0; metric < 8; ++metric)
    {
        setup s;
        backend b = {.concat = true,
                     .upem = metric % 4 ? 7 : 1,
                     .negative = metric % 4 == 2,
                     .nonmonotonic = metric % 4 == 3};
        /* One run, then runs of other sizes, where a line runs on past its first run. */
        CHECK(prepare(&s,
                      metric < 4 ? "aaa bb cccc d eeeee ff ggg hhhh ii jjjjj k ll"
                                 : "aaa bb \\format(font-size: 1.5em){cccc d eeeee} ff ggg "
                                   "\\format(font-size: 0.7em){hhhh ii} jjjjj k ll",
                      0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(metric < 4 ? s.tv.run_count == 1 : s.tv.run_count > 3);
        litryn_flow_engine *reference;
        CHECK(litryn_flow_create(litryn_allocator_system(), s.shaped.result, INT64_MAX / 4,
                                 &reference) == LITRYN_OK);
        size_t last;
        CHECK(litryn_flow_segment(reference, 0, 0, &last) == LITRYN_OK &&
              last == test_break_count(&s.tv) - 1);
        for (size_t si = 0; si < last; ++si)
        {
            const size_t start = si ? test_break_at(&s.tv, si - 1).logical_boundary : 0;
            const int64_t designs[] = {1, 3, 4, 6, 11};
            for (size_t di = 0; di < sizeof designs / sizeof *designs; ++di)
            {
                size_t cluster = litryn_flow_cluster_lower(reference, start);
                const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(
                    &s.tv, litryn_typesetting_cluster_at(&s.tv, cluster).run);
                const litryn_typesetting_run_view *run = &run_at;
                litryn_layout_unit size;
                CHECK(litryn_layout_from_length(run->record->key.size, &size) == LITRYN_OK);
                litryn_flow_join join = {.run = litryn_typesetting_cluster_at(&s.tv, cluster).run,
                                         .design = designs[di]};
                litryn_layout_unit scaled;
                CHECK(litryn_layout_scale_advance(join.design, size, run->record->units_per_em,
                                                  &scaled) == LITRYN_OK);
                join.width = scaled < 0 ? -scaled : scaled;
                /* Every candidate measured joined; each measure at a candidate's width and a
                 * unit under it, where the join decides the fit. */
                litryn_layout_unit widths[64];
                CHECK(last < 64);
                for (size_t k = si; k <= last; ++k)
                {
                    const litryn_linebreak_opportunity o_value = test_break_at(&s.tv, k);
                    const litryn_linebreak_opportunity *o = &o_value;
                    const size_t end = o->visible_end;
                    widths[k] = INT64_MAX;
                    if (o->safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE || end < start)
                        continue;
                    CHECK(litryn_flow_width_joined(reference, start, end, &join, NULL,
                                                   &widths[k]) == LITRYN_OK);
                    widths[k] += join.width;
                }
                for (size_t mk = si; mk <= last; ++mk)
                    for (litryn_layout_unit less = 0; less < 2 && widths[mk] != INT64_MAX; ++less)
                    {
                        const litryn_layout_unit measure = widths[mk] - less;
                        if (measure < join.width)
                            continue;
                        size_t want = SIZE_MAX;
                        for (size_t k = si; k <= last; ++k)
                            if (widths[k] <= measure)
                                want = k;
                        if (want == SIZE_MAX)
                            continue;
                        litryn_flow_engine *flow;
                        CHECK(litryn_flow_create(litryn_allocator_system(), s.shaped.result,
                                                 measure, &flow) == LITRYN_OK);
                        size_t end;
                        CHECK(litryn_flow_segment(flow, 0, 0, &end) == LITRYN_OK && end == last);
                        litryn_flow_selection got;
                        CHECK(litryn_flow_select(flow, 0, start, si, last, start, join.width, &join,
                                                 &got) == LITRYN_OK);
                        CHECK(got.outcome == LITRYN_LINEFLOW_READY);
                        {
                            CHECK(got.opportunity == want &&
                                  got.line.natural_advance == widths[want]);
                            litryn_layout_unit plain = 0;
                            CHECK(litryn_flow_measure_range(flow, start,
                                                            start + got.line.logical_length,
                                                            &plain) == LITRYN_OK);
                            moved += plain + join.width != widths[want];
                            ++compared;
                        }
                        litryn_flow_destroy(flow);
                    }
            }
        }
        litryn_flow_destroy(reference);
        cleanup(&s);
    }
    CHECK(compared > 100 && moved > 0);
    printf("PASS joined selection: %zu choices equal the joined reference, %zu widths moved by "
           "the join\n",
           compared, moved);
    return true;
}

int main(void)
{
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz_smoke())
        return 1;
#endif
    if (!safe_oracle() || !reads_shaping() || !kept_shaping() || !measured_plan() ||
        !room_of_what_is_composed() || !kept_lines() || !kept_lines_refused() || !patched() ||
        !prefix_and_chains() || !display_controls() || !failure_lifetime() || !locality() ||
        !decimal_stops_measured_on_page() || !joined_selection())
        return 1;
    return 0;
}
