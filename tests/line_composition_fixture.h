#ifndef LITRYN_TEST_LINE_COMPOSITION_FIXTURE_H
#define LITRYN_TEST_LINE_COMPOSITION_FIXTURE_H
#include "authored_reuse.h"
#include "integer_ratio.h"
#include "justification.h"
#include "litryn/allocator.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "paragraph_records.h"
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
    const char *replacement;
    bool insertion, alternate_faces;
} backend;

static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    backend *b = user;
    (void)q;
    if (b->patch && b->failure == 1)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    ++b->fonts;
    *out = (litryn_typesetting_font){.found = !(b->patch && b->failure == 2),
                                     .face = {.value = b->patch && b->failure == 3 ? 2 : 1}};
    if (b->alternate_faces && q->key.family.length == 5 && memcmp(q->family, "Other", 5) == 0)
    {
        out->face.value = 2;
    }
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
        {
            return LITRYN_ERROR_OUT_OF_MEMORY;
        }
        if (b->failure == 5)
        {
            *accepted = false;
            return LITRYN_OK;
        }
    }
    /* On the heap: a shaper's sink may hold as many again on the stack (test_tracking), and two
     * such arrays leave a 1 MiB stack, Windows', too little for the rest. */
    litryn_typesetting_shaper_glyph *g = NULL;
    if (litryn_allocate(litryn_allocator_system(), 8192 * sizeof(*g),
                        _Alignof(litryn_typesetting_shaper_glyph), (void **)&g) != LITRYN_OK)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    size_t n = 0;
    size_t start = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < q->logical_length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, litryn_typesetting_shape_text(q)[i]))
        {
            if (n >= 8190)
            {
                litryn_deallocate(litryn_allocator_system(), g, 8192 * sizeof(*g),
                                  _Alignof(litryn_typesetting_shaper_glyph));
                return LITRYN_ERROR_LIMIT;
            }
            litryn_u32 cp = litryn_utf8_decoded_scalar(&decoder);
            int64_t advance = b->zero || cp == 0xad || cp == 0x200b ? 0 : 10;
            if (b->patch)
            {
                advance = cp == 0xad ? 0 : (b->patch_advance ? b->patch_advance : 12);
            }
            if (b->patch && cp == 0x2010 && b->mark_advance)
            {
                advance = b->mark_advance;
            }
            if (b->negative)
            {
                advance = -advance;
            }
            if (b->nonmonotonic)
            {
                const int64_t a[] = {30, -10, -30, 10, 20};
                if (q->logical_start + start < 5)
                {
                    advance = a[q->logical_start + start];
                }
            }
            if (b->seed != 0)
            {
                advance = (int64_t)(((q->logical_start + start) * 1103515245U + b->seed) % 61) - 30;
            }
            size_t cluster = b->combined && !b->patch ? 0 : start;
            if (b->partial_cluster && start < 4)
            {
                cluster = 0;
            }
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
            {
                g[n - 1].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            }
            if (b->multiple)
            {
                g[n - 1].x_advance = 4;
                g[n] = g[n - 1];
                g[n++].x_advance = 6;
            }
            start = i + 1;
        }
    }
    if (b->empty)
    {
        n = 0;
    }
    if (q->direction == LITRYN_TYPESETTING_RTL)
    {
        for (size_t i = 0; i < n / 2; ++i)
        {
            litryn_typesetting_shaper_glyph t = g[i];
            g[i] = g[n - 1 - i];
            g[n - 1 - i] = t;
        }
    }
    *accepted = true;
    const litryn_result r = emit(sink, g, n, b->upem ? b->upem : 1,
                                 b->concat ? LITRYN_TYPESETTING_CONCAT_SAFETY_VALID : 0);
    litryn_deallocate(litryn_allocator_system(), g, 8192 * sizeof(*g),
                      _Alignof(litryn_typesetting_shaper_glyph));
    return r;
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
    {
        fprintf(stderr, "shaping refusal %d at %zu\n", s->shaped.outcome, s->shaped.logical_start);
    }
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

static litryn_result policy(void *user, const litryn_line_discretionary_policy_request *q,
                            litryn_line_discretionary_transform *t, bool *available)
{
    backend *b = user;
    ++b->policies;
    b->latest_floor = q->left_transform_floor;
    if (q->left_transform_floor > q->line_start)
    {
        ++b->floors;
    }
    if (b->failure == 6)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    *available = b->failure != 7;
    *t = (litryn_line_discretionary_transform){.left = {.logical_start = q->trigger_start,
                                                        .logical_length = q->trigger_length,
                                                        .utf8 = (const unsigned char *)"‐",
                                                        .length = 3},
                                               .right = {.logical_start = q->boundary}};
    if (b->replacement)
    {
        t->left.utf8 = (const unsigned char *)b->replacement;
        t->left.length = strlen(b->replacement);
    }
    if (b->insertion)
    {
        t->right.utf8 = t->left.utf8;
        t->right.length = t->left.length;
        t->left.length = 0;
    }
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
    {
        fprintf(stderr, "compose status=%d outcome=%d line=%zu boundary=%zu child=%d/%d\n", status,
                status == LITRYN_OK ? (int)r->outcome : -1, r->line_start, r->boundary,
                r->reconstruction, r->discretionary);
    }
    CHECK(status == LITRYN_OK && r->outcome == LITRYN_LINE_COMPOSE_READY && r->result);
    CHECK(litryn_line_compose_get(r->result, v) == LITRYN_OK);
    return true;
}

/* A take of the composition's own paragraphs [from, from + count), as [to, to + count) of it. */
static inline litryn_line_compose_take whole_paragraphs(const litryn_line_compose_view *v,
                                                        size_t to, size_t from, size_t count)
{
    const litryn_lineflow_paragraph first = litryn_line_compose_paragraph_at(v, from);
    const litryn_lineflow_paragraph last = litryn_line_compose_paragraph_at(v, from + count - 1);
    return (litryn_line_compose_take){.paragraph = to,
                                      .earlier = from,
                                      .count = count,
                                      .line = litryn_line_compose_paragraph_at(v, to).first_line,
                                      .earlier_line = first.first_line,
                                      .lines =
                                          last.first_line + last.line_count - first.first_line};
}

#endif
