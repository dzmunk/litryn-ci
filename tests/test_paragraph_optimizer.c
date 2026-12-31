#ifdef LITRYN_TEST_GLYPH_GEOMETRY
#include "glyph_geometry.h"
#endif
#ifdef LITRYN_TEST_PAGINATION
#include "pagination.h"
#endif
#ifdef LITRYN_TEST_BLOCK_LAYOUT
#include "block_layout.h"
#endif
#ifdef LITRYN_TEST_LINE_GEOMETRY
#include "line_geometry.h"

static litryn_result geometry_metrics(void *user,
                                      const litryn_line_geometry_font_metrics_request *q,
                                      litryn_line_geometry_font_metrics *out)
{
    (void)user;
    (void)q;
    *out = (litryn_line_geometry_font_metrics){8, 3};
    return LITRYN_OK;
}

static litryn_result geometry_strut(void *user, const litryn_line_geometry_strut_request *q,
                                    litryn_line_geometry_strut *out)
{
    (void)user;
    (void)q;
    *out = (litryn_line_geometry_strut){.above_baseline = 5, .below_baseline = 2};
    return LITRYN_OK;
}
#endif
#ifdef LITRYN_TEST_MARGIN_PROTRUSION
#include "margin_protrusion.h"
#endif
#ifdef LITRYN_TEST_EXPANSION
#include "font_expansion.h"
#endif
#include "authored_reuse.h"
#include "line_compose_checks.h"
#include "line_compose_internal.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "paragraph_key.h"
#include "paragraph_optimizer.h"
#include "paragraph_records.h"
#include "paragraph_score.h"
#include "shaping_records.h"
#include "test.h"
#include "text_bytes.h"
#include "text_flow.h"
#include "text_itemize.h"
#include "utf8.h"

#ifdef LITRYN_TEST_HARFBUZZ
#include "harfbuzz_trace.h"
#include "typesetting_harfbuzz.h"
#endif

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
    bool combined, empty, zero, negative, nonmonotonic, multiple, partial_cluster, split_faces;
    size_t unsafe_at;
    litryn_u32 upem;
    unsigned seed;
    /* With seed: advances from 1 to 30 units rather than signed ones. */
    bool positive_seed;
    bool patch, concat, unsafe_spaces, bad_concat, concat_spaces;
    litryn_u32 unsafe_word; /* A line break before a word this letter starts is unsafe. */
    litryn_u32
        ligature[2]; /* Two letters set as one cluster, 15 wide, where they stand together. */
    litryn_u32 backtracking_scalar;
    bool backtracking_patch_only, identity_patch;
    size_t concat_unsafe_start, concat_unsafe_end, retry_width;
    int64_t patch_advance, mark_advance;
    unsigned policy_kind, failure;
    size_t policies, floors, bot_calls, eot_calls;
    size_t latest_floor;
} backend;

static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    backend *b = user;
    if (b->patch && b->failure == 1)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    ++b->fonts;
    *out = (litryn_typesetting_font){.found = !(b->patch && b->failure == 2),
                                     .face = {.value = b->patch && b->failure == 3 ? 2 : 1}};
    if (b->split_faces && q->logical_length && q->utf8[0] == 'b')
        out->face.value = 2;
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
    litryn_u32 before = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < q->logical_length; ++i)
        if (litryn_utf8_decode_byte(&decoder, litryn_typesetting_shape_text(q)[i]))
        {
            if (n >= 8190)
                return LITRYN_ERROR_LIMIT;
            litryn_u32 cp = litryn_utf8_decoded_scalar(&decoder);
            if (b->ligature[0] && before == b->ligature[0] && cp == b->ligature[1])
            {
                g[n - 1].x_advance = 15;
                g[n - 1].glyph += 5000;
                before = 0;
                start = i + 1;
                continue;
            }
            before = cp;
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
            {
                /* Fixed-width wrap: identical synthetic metrics on wasm32/native. */
                uint32_t mixed =
                    (uint32_t)(q->logical_start + start) * UINT32_C(1103515245) + b->seed;
                advance = b->positive_seed ? 1 + (int64_t)(mixed % 30) : (int64_t)(mixed % 61) - 30;
            }
            size_t cluster = b->combined && !b->patch ? 0 : start;
            if (b->partial_cluster && start < 4)
                cluster = 0;
            g[n++] = (litryn_typesetting_shaper_glyph){
                .glyph = cp + (b->patch && !b->identity_patch ? 1000U : 0U),
                .x_advance = advance,
                .cluster_start = cluster,
                .flags =
                    !b->patch && ((b->unsafe_at != 0 && q->logical_start + start == b->unsafe_at) ||
                                  ((b->unsafe_spaces || (cp && cp == b->unsafe_word)) &&
                                   q->logical_start + start > q->context_start &&
                                   q->utf8[q->logical_start + start - q->context_start - 1] == ' '))
                        ? LITRYN_TYPESETTING_UNSAFE_TO_BREAK
                        : 0};
            if (!b->patch && b->concat_spaces && cp == 0x20)
                g[n - 1].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            if (!b->patch && q->logical_start + start >= b->concat_unsafe_start &&
                q->logical_start + start < b->concat_unsafe_end)
                g[n - 1].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            if (b->patch && q->logical_length < b->retry_width)
                g[n - 1].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            if (b->patch && b->bad_concat && b->shapes >= 3)
                g[n - 1].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            if (b->multiple)
            {
                g[n - 1].x_advance = 4;
                g[n] = g[n - 1];
                g[n++].x_advance = 6;
            }
            if (b->backtracking_scalar && cp == b->backtracking_scalar &&
                (!b->backtracking_patch_only || b->patch))
            {
                g[n - 1].x_advance = 20;
                g[n] = g[n - 1];
                g[n++].x_advance = -5;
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

/* An itemized text shaped from `previous`, if any, which is let go. */
static bool shape_text(setup *s, backend *b, litryn_typesetting_direction direction,
                       litryn_edit_source source, litryn_typesetting_result *previous)
{
    litryn_typesetting_request q = {.itemization = s->input.result,
                                    .resolve_font = font,
                                    .font_user = b,
                                    .shape = shape,
                                    .shape_user = b,
                                    .retain = source.stamp != 0,
                                    .source = source,
                                    .previous = previous,
                                    .direction = direction};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &s->shaped) == LITRYN_OK);
    litryn_typesetting_destroy(previous);
    if (s->shaped.outcome != LITRYN_TYPESETTING_SHAPED)
        fprintf(stderr, "shaping refusal %d at %zu\n", s->shaped.outcome, s->shaped.logical_start);
    CHECK(s->shaped.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(test_fill_breaks(&s->shaped, &s->tv));
    return true;
}

static bool finish_shaping(setup *s, backend *b, litryn_typesetting_direction direction,
                           litryn_edit_source source, litryn_typesetting_result *previous)
{
    CHECK(itemize(&s->f, s->typography, &s->input, &s->text));
    return shape_text(s, b, direction, source, previous);
}

static bool finish(setup *s, backend *b, litryn_typesetting_direction direction)
{
    return finish_shaping(s, b, direction, (litryn_edit_source){0}, NULL);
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
    if (q->trigger == LITRYN_LINE_DISCRETIONARY_AUTOMATIC_HYPHENATION &&
        (q->trigger_length != 0 || q->trigger_start != q->boundary))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
    if (b->policy_kind >= 5)
    {
        t->left.length = 0;
        t->right.utf8 = (const unsigned char *)(b->policy_kind == 5  ? " "
                                                : q->line_start == 0 ? " X"
                                                                     : " YZ");
        t->right.length = b->policy_kind == 5 ? 1 : q->line_start == 0 ? 2 : 3;
    }
    return LITRYN_OK;
}

typedef struct language
{
    size_t words[64], lengths[64], boundaries[64], count;
} language;

static litryn_result provide(void *user, const litryn_hyphenation_provider_request *q,
                             litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    language *p = user;
    *available = true;
    for (size_t i = 0; i < p->count; ++i)
        if (p->words[i] >= q->logical_start && p->words[i] < q->logical_start + q->logical_length)
        {
            litryn_result status = emit(sink, p->words[i], p->lengths[i], p->boundaries[i]);
            if (status != LITRYN_OK)
                return status;
        }
    return LITRYN_OK;
}

typedef struct spacing
{
    int64_t stretch, shrink;
    size_t calls;
    bool fail, invalid, nondeterministic;
} spacing;

static litryn_result capacity(void *user, const litryn_spacing_policy_request *q,
                              litryn_spacing_capacity *out)
{
    spacing *p = user;
    ++p->calls;
    (void)q;
    if (p->fail)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out = (litryn_spacing_capacity){
        .adjustable = true,
        .stretch = p->invalid ? -1 : p->stretch + (p->nondeterministic ? (int64_t)p->calls : 0),
        .shrink = p->shrink};
    return LITRYN_OK;
}

/* Fills the candidates of a shaping that has none, and takes its view then. */
static bool discover(setup *s, litryn_hyphenation_provider_fn provider, void *user)
{
    const litryn_hyphenation_request q = {
        .shaped = &s->shaped, .provider = provider, .provider_user = user};
    litryn_hyphenation_report r;
    CHECK(test_fill_hyphens(&q, &r, &s->tv));
    /* A shaping's kept paragraphs have the candidates they had, and no other has any before. */
    CHECK(r.work.filled.made + s->shaped.work.kept_paragraphs >= s->tv.paragraph_count);
    return true;
}

static bool hyphenate(setup *s, language *language_policy)
{
    return discover(s, provide, language_policy);
}

/* Hyphenation points every `*user` letters of each word (0: none). */
static litryn_result provide_every(void *user, const litryn_hyphenation_provider_request *q,
                                   litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    const size_t every = *(const size_t *)user;
    *available = true;
    for (size_t at = 0; every && at < q->logical_length;)
    {
        size_t n = 0;
        while (at + n < q->logical_length && q->utf8[at + n] != ' ')
            ++n;
        for (size_t k = every; k + 1 < n; k += every)
        {
            const litryn_result status =
                emit(sink, q->logical_start + at, n, q->logical_start + at + k);
            if (status != LITRYN_OK)
                return status;
        }
        at += n + 1;
    }
    return LITRYN_OK;
}

/* Hyphenation points between two letters, after each `*user` of them in a word (0: none). */
static litryn_result provide_letters(void *user, const litryn_hyphenation_provider_request *q,
                                     litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    const size_t every = *(const size_t *)user;
    *available = true;
    for (size_t at = 0; every && at < q->logical_length;)
    {
        const size_t width = q->utf8[at] == 0xd7 ? 2 : 1;
        size_t n = 0;
        while (at + n < q->logical_length &&
               (width == 2 ? q->utf8[at + n] == 0xd7
                           : q->utf8[at + n] >= 'a' && q->utf8[at + n] < 'z'))
        {
            n += width;
        }
        for (size_t k = every * width; k < n; k += every * width)
        {
            const litryn_result status =
                emit(sink, q->logical_start + at, n, q->logical_start + at + k);
            if (status != LITRYN_OK)
                return status;
        }
        at += n ? n : 1;
    }
    return LITRYN_OK;
}

static litryn_paragraph_optimizer_request request(setup *s, backend *b, spacing *p, int64_t width)
{
    b->patch = true;
    b->fonts = b->shapes = b->policies = 0;
    return (litryn_paragraph_optimizer_request){.typesetting = s->shaped.result,
                                                .max_inline_advance = width,
                                                .resolve_font = font,
                                                .font_user = b,
                                                .shape = shape,
                                                .shape_user = b,
                                                .discretionary_policy = policy,
                                                .discretionary_user = b,
                                                .spacing_policy = capacity,
                                                .spacing_user = p,
                                                .scoring = {.line_penalty = 10}};
}

/* Flat oracle across fresh, restored and retried placements. */
static bool totals_match(const litryn_paragraph_optimizer_view *v)
{
    size_t beyond = 0;
    size_t automatic = 0;
    size_t carries = 0;
    size_t moved = 0;
    litryn_u64 overflow = 0;
    CHECK(v->totals);
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_paragraph_optimizer_paragraph read_p =
            litryn_paragraph_optimizer_paragraph_at(v->result, i);
        const litryn_paragraph_optimizer_paragraph *p = &read_p;
        moved += p->input_paragraph != i;
        overflow += p->overflow;
        carries += overflow < p->overflow;
        automatic += p->automatic_hyphens;
        if (p->beyond_tolerance)
        {
            if (beyond < LITRYN_COMPOSITION_DIAGNOSTIC_LINES)
            {
                CHECK(v->totals->first_beyond[beyond] == i);
            }
            ++beyond;
        }
    }
    CHECK(moved == v->totals->out_of_order);
    CHECK(overflow == v->totals->overflow && carries == v->totals->overflow_carries);
    CHECK(automatic == v->totals->automatic_hyphens && beyond == v->totals->beyond_tolerance);
    return true;
}

static bool optimize(const litryn_paragraph_optimizer_request *q,
                     litryn_paragraph_optimizer_report *r, litryn_paragraph_optimizer_view *v)
{
    litryn_result status = litryn_paragraph_optimizer_build(litryn_allocator_system(), q, r);
    if (status != LITRYN_OK || r->outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        fprintf(stderr, "optimizer status=%d outcome=%d at %zu -> %zu child=%d/%d/%d\n", status,
                status == LITRYN_OK ? (int)r->outcome : -1, r->line_start, r->boundary,
                r->composition, r->reconstruction, r->discretionary);
    CHECK(status == LITRYN_OK && r->result);
    CHECK(litryn_paragraph_optimizer_get(r->result, v) == LITRYN_OK && totals_match(v));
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

static uint64_t compose_fingerprint(const litryn_line_compose_view *v,
                                    const litryn_line_compose_work *w)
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
        HASH(*litryn_line_compose_text(v, i));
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
        const litryn_line_compose_mapping m = litryn_line_compose_mapping_at(v, i);
        const litryn_line_compose_mapping *x = &m;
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
        const litryn_line_compose_run_ref ref = litryn_line_compose_run_at(v, i);
        const litryn_line_compose_run *x = ref.record;
        HASH(ref.line);
        HASH(ref.display_start);
        HASH(x->display_length);
        HASH(x->face.value);
        HASH(x->level);
        HASH(x->direction);
        HASH(x->units_per_em);
        HASH(x->capabilities);
        HASH(ref.first_glyph);
        HASH(x->glyph_count);
        HASH(ref.first_cluster);
        HASH(x->cluster_count);
        HASH(ref.measurement_fragment);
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
        const litryn_typesetting_glyph g = litryn_line_compose_glyph_at(v, i);
        const litryn_typesetting_glyph *x = &g;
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
        const litryn_line_compose_cluster c = litryn_line_compose_cluster_at(v, i);
        const litryn_line_compose_cluster *x = &c;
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

static uint64_t spacing_fingerprint(const litryn_justification_view *v,
                                    const litryn_justification_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
    litryn_justification_reader r = {.view = v};
    h = hash_value(h, v->line_count);
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_justification_line line = litryn_justification_line_at(&r, i);
        const litryn_justification_line *x = &line;
        h = hash_value(h, (uint64_t)x->input_line);
        h = hash_value(h, (uint64_t)x->natural_advance);
        h = hash_value(h, (uint64_t)x->effective_natural_advance);
        h = hash_value(h, (uint64_t)x->target_advance);
        h = hash_value(h, (uint64_t)x->total_stretch);
        h = hash_value(h, (uint64_t)x->total_shrink);
        h = hash_value(h, (uint64_t)x->requested_adjustment);
        h = hash_value(h, (uint64_t)x->applied_adjustment);
        h = hash_value(h, (uint64_t)x->residual);
        h = hash_value(h, (uint64_t)x->final_advance);
        h = hash_value(h, (uint64_t)x->first_opportunity);
        h = hash_value(h, (uint64_t)x->opportunity_count);
        h = hash_value(h, (uint64_t)x->first_adjustment);
        h = hash_value(h, (uint64_t)x->adjustment_count);
        h = hash_value(h, (uint64_t)x->justified);
        h = hash_value(h, (uint64_t)x->underfull);
        h = hash_value(h, (uint64_t)x->overfull);
        h = hash_value(h, (uint64_t)x->composition_overfull);
    }
    h = hash_value(h, v->opportunity_count);
    for (size_t i = 0; i < v->opportunity_count; ++i)
    {
        const litryn_spacing_opportunity opportunity = litryn_justification_opportunity_at(&r, i);
        const litryn_spacing_opportunity *x = &opportunity;
        h = hash_value(h, (uint64_t)x->line);
        h = hash_value(h, (uint64_t)x->cluster);
        h = hash_value(h, (uint64_t)x->kind);
        h = hash_value(h, (uint64_t)x->space);
        h = hash_value(h, (uint64_t)x->origin);
        h = hash_value(h, (uint64_t)x->design_advance);
        h = hash_value(h, (uint64_t)x->line_end_suppressed);
        h = hash_value(h, (uint64_t)x->adjustable);
        h = hash_value(h, (uint64_t)x->stretch);
        h = hash_value(h, (uint64_t)x->shrink);
    }
    h = hash_value(h, v->adjustment_count);
    for (size_t i = 0; i < v->adjustment_count; ++i)
    {
        const litryn_spacing_adjustment adjustment = litryn_justification_adjustment_at(&r, i);
        const litryn_spacing_adjustment *x = &adjustment;
        h = hash_value(h, (uint64_t)x->line);
        h = hash_value(h, (uint64_t)x->cluster);
        h = hash_value(h, (uint64_t)x->cluster_count);
        h = hash_value(h, x->opportunity == SIZE_MAX ? UINT64_MAX : (uint64_t)x->opportunity);
        h = hash_value(h, (uint64_t)x->measurement_fragment);
        h = hash_value(h, (uint64_t)x->kind);
        h = hash_value(h, (uint64_t)x->advance_delta);
    }
    h = hash_value(h, (uint64_t)w->lines);
    h = hash_value(h, (uint64_t)w->soft_lines);
    h = hash_value(h, (uint64_t)w->ragged_lines);
    h = hash_value(h, (uint64_t)w->clusters);
    h = hash_value(h, (uint64_t)w->scalars);
    h = hash_value(h, (uint64_t)w->mappings);
    h = hash_value(h, (uint64_t)w->word_spaces);
    h = hash_value(h, (uint64_t)w->ordinary_spaces);
    h = hash_value(h, (uint64_t)w->explicit_spaces);
    h = hash_value(h, (uint64_t)w->generated_spaces);
    h = hash_value(h, (uint64_t)w->suppressed_spaces);
    h = hash_value(h, (uint64_t)w->policy_calls);
    h = hash_value(h, (uint64_t)w->adjustable_opportunities);
    h = hash_value(h, (uint64_t)w->stretch_distributions);
    h = hash_value(h, (uint64_t)w->shrink_distributions);
    h = hash_value(h, (uint64_t)w->adjustments);
    h = hash_value(h, (uint64_t)w->fragments_recomputed);
    h = hash_value(h, (uint64_t)w->glyph_advances);
    h = hash_value(h, (uint64_t)w->underfull_lines);
    h = hash_value(h, (uint64_t)w->overfull_lines);
    h = hash_value(h, (uint64_t)w->peak_opportunities);
    return h;
}

/* The word that the automatic hyphen at `boundary` breaks, all zero for none there. */
static litryn_hyphenation_candidate broken_word(const litryn_typesetting_view *t, size_t boundary)
{
    const size_t count = test_candidate_count(t);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_hyphenation_candidate h = test_candidate_at(t, i);
        if (h.logical_boundary == boundary)
            return h;
    }
    return (litryn_hyphenation_candidate){0};
}

static uint64_t fingerprint_fields(const litryn_paragraph_optimizer_view *v, bool work,
                                   const litryn_paragraph_optimizer_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
    litryn_line_compose_view c;
    litryn_justification_view j;
    litryn_typesetting_view text;
    if (litryn_line_compose_get(v->composition, &c) != LITRYN_OK ||
        litryn_justification_get(v->justification, &j) != LITRYN_OK ||
        litryn_typesetting_get(c.typesetting, &text) != LITRYN_OK)
        return 0;
#define H(x) h = hash_value(h, (uint64_t)(x))
    H(v->paragraph_count);
    H(v->line_count);
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_paragraph_optimizer_paragraph read_p =
            litryn_paragraph_optimizer_paragraph_at(v->result, i);
        const litryn_paragraph_optimizer_paragraph *p = &read_p;
        H(p->input_paragraph);
        H(p->first_line);
        H(p->line_count);
        H(p->demerits);
        H(p->automatic_hyphens);
        H(p->authored_discretionaries);
        H(p->discretionaries);
        H(work ? p->states : 0);
        H(work ? p->edges : 0);
        H(work ? p->refusals : 0);
        H(work ? p->peak_active_states : 0);
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line read_x =
            litryn_paragraph_optimizer_line_at(v->result, i);
        const litryn_paragraph_optimizer_line *x = &read_x;
        const litryn_line_plan_line *p = &x->selected;
        const litryn_hyphenation_candidate word =
            p->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                ? broken_word(&text, p->consumed_boundary)
                : (litryn_hyphenation_candidate){0};
        H(p->paragraph);
        H(p->logical_start);
        H(p->visible_end);
        H(p->consumed_boundary);
        H(p->end);
        H(p->source);
        H(word.word_start);
        H(word.word_length);
        H(p->continuation);
        H(x->fitness);
        H(x->badness);
        H(x->break_penalty);
        H(x->line_demerits);
        H(x->cumulative_demerits);
        H(x->natural_advance);
        H(x->effective_natural_advance);
        H(x->stretch);
        H(x->shrink);
        H(x->suppression);
        H(x->residual);
        H(x->discretionary);
    }
    H(compose_fingerprint(&c, &(litryn_line_compose_work){0}));
    H(spacing_fingerprint(&j, &(litryn_justification_work){0}));
    H(w->paragraphs);
    H(w->candidates);
    H(w->states);
    H(w->merged_states);
    H(w->peak_active_states);
    H(w->edges);
    H(w->materialized_edges);
    H(w->refused_edges);
    H(w->prefix_comparisons);
    H(w->reconstructions);
    H(w->discretionaries);
    H(w->spacing_calls);
    H(w->replay_lines);
#undef H
    return h;
}

static uint64_t fingerprint(const litryn_paragraph_optimizer_view *v,
                            const litryn_paragraph_optimizer_work *w)
{
    return fingerprint_fields(v, true, w);
}

static uint64_t suite = UINT64_C(14695981039346656037);

static bool arithmetic(void)
{
    const struct
    {
        uint64_t required, capacity;
        litryn_layout_unit target;
        uint32_t bad;
    } cases[] = {{0, 0, 0, 0},
                 {1, 4, 100, 1},
                 {1, 2, 100, 12},
                 {1, 1, 100, 100},
                 {65537, 65536, 100, 100},
                 {4, 1, 100, 6400},
                 {46415, 10000, 1000000, 9999},
                 {46416, 10000, 1000000, 9999},
                 /* Saturated: 10000 at the least demand the cubic saturates at (46417 for a
                  * capacity of 10000, 5 for 1, 0 for none), then 90000 per whole target the
                  * demand goes beyond it, at most 100000 (PARAGRAPH_OPTIMIZATION "Integer
                  * scoring"). */
                 {46417, 10000, 1000000, 10000},
                 {56417, 10000, 1000000, 10900},
                 {46417, 10000, 0, 100000},
                 {5, 1, 1000, 10000},
                 {6, 1, 1000, 10090},
                 {5, 1, 4, 10000},
                 {1, 0, 1000, 10090},
                 {1, 0, 2000, 10045},
                 {999, 0, 1000, 99910},
                 {1000, 0, 1000, 100000},
                 {UINT64_MAX, UINT64_MAX, 100, 100},
                 {UINT64_MAX, UINT64_MAX / 2, 100, 800},
                 {UINT64_MAX, UINT64_MAX / 5, INT64_MAX, 22902},
                 {UINT64_MAX, 1, INT64_MAX, 100000}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        litryn_u32 bad = 17;
        CHECK(litryn_paragraph_badness(cases[i].required, cases[i].capacity, cases[i].target,
                                       &bad) == LITRYN_OK &&
              bad == cases[i].bad);
    }

    /* A ragged soft line: (p + 100 (s/m)^3)^2 in whole demerits and 65536ths, never the bare
     * line penalty for a positive shortfall, however small. */
    const struct
    {
        uint64_t shortfall, measure;
        uint32_t penalty;
        uint64_t whole;
        uint32_t parts;
    } ragged[] = {{1, 1, 10, 12100, 0},
                  {1, 2, 10, 506, 16384},
                  {3, 10, 10, 161, 19153},
                  {4, 10, 10, 268, 63886},
                  {1, UINT64_C(4294967296), 10, 100, 21},
                  {1, 1000, 0, 0, 1}};

    for (size_t i = 0; i < sizeof(ragged) / sizeof(*ragged); ++i)
    {
        litryn_u64 whole = 17;
        litryn_u32 parts = 17;
        CHECK(litryn_paragraph_ragged_demerits(ragged[i].shortfall, ragged[i].measure,
                                               ragged[i].penalty, &whole, &parts) == LITRYN_OK &&
              whole == ragged[i].whole && parts == ragged[i].parts);
    }
    litryn_u64 whole = 17;
    litryn_u32 parts = 17;
    CHECK(litryn_paragraph_ragged_demerits(0, 10, 10, &whole, &parts) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_paragraph_ragged_demerits(11, 10, 10, &whole, &parts) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_paragraph_ragged_demerits(1, 1, UINT32_MAX, &whole, &parts) ==
              LITRYN_ERROR_LIMIT &&
          whole == 17 && parts == 17);
    return true;
}

static bool global(void)
{
    setup s = {0};
    backend b = {.concat = true};
    language l = {0};
    spacing p = {.stretch = 20, .shrink = 5};
    CHECK(prepare(&s, "aaa bbb ccc ddd", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 75);
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v));
    CHECK(v.line_count == 2 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 8);
    CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).natural_advance == 80 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).effective_natural_advance == 70 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).stretch == 20 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).badness == 1 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).line_demerits == 121 &&
          litryn_paragraph_optimizer_line_at(v.result, 1).badness == 0 &&
          litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits == 221);
    CHECK(!b.fonts && !b.shapes && !b.policies);
    litryn_line_compose_request greedy = {.typesetting = s.shaped.result, .max_inline_advance = 75};
    litryn_line_compose_report gr;
    litryn_line_compose_view gv;
    CHECK(litryn_line_compose_build(litryn_allocator_system(), &greedy, &gr) == LITRYN_OK &&
          gr.result);
    CHECK(litryn_line_compose_get(gr.result, &gv) == LITRYN_OK && gv.line_count == 3 &&
          litryn_line_compose_line_at(&gv, 0).consumed_boundary == 4);
    printf("optimizer global: greedy first=4 lines=3; optimum first=8 lines=2 score=%llu\n",
           (unsigned long long)litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits);
    litryn_line_compose_destroy(gr.result);
    litryn_paragraph_optimizer_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool automatic(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {0}, .lengths = {8}, .boundaries = {4}, .count = 1};
    spacing p = {0};
    CHECK(prepare(&s, "abcdefgh", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 45);
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v));
    CHECK(v.line_count == 2 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.source ==
              LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 4 &&
          litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens == 1 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).natural_advance == 45);
    litryn_line_compose_view c;
    CHECK(litryn_line_compose_get(v.composition, &c) == LITRYN_OK);
    CHECK(c.display_length == 11 && memcmp(c.display_utf8, "abcd‐efgh", 11) == 0);
    bool insertion = false;
    for (size_t i = 0; i < c.mapping_count; ++i)
        insertion |= c.mappings[i].origin == LITRYN_LINE_DISCRETIONARY_INSERTION &&
                     c.mappings[i].logical_start == 4 && c.mappings[i].logical_length == 0 &&
                     c.mappings[i].display_length == 3;
    CHECK(insertion && s.text.utf8_length == 8 && text_reads(&s.text, 0, "abcdefgh", 8));
    printf("optimizer automatic: lines=%zu score=%llu prefix=%zu\n", v.line_count,
           (unsigned long long)litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits,
           r.work.discretionaries);
    litryn_paragraph_optimizer_destroy(r.result);
    /* Without regions no column can end here. An automatic hyphen still fits. */
    CHECK(!q.flow);
    q.scoring.across = 1;
    CHECK(optimize(&q, &r, &v));
    CHECK(v.line_count == 2 &&
          litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens == 1 &&
          !r.work.across_recompositions);
    litryn_paragraph_optimizer_destroy(r.result);
    q.scoring.across = 0;
    b.failure = 7;
    CHECK(optimize(&q, &r, &v));
    CHECK(v.line_count == 1 &&
          litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens == 0 &&
          r.work.refused_edges > 0);
    litryn_paragraph_optimizer_destroy(r.result);
    cleanup(&s);
    return true;
}

/* score in 65536ths of a demerit, one number (the optimizer carries whole demerits and parts). */
typedef struct oracle_score
{
    /* The tolerance passes (PARAGRAPH_OPTIMIZATION "Tolerance passes"): over each mandatory
     * segment (a flow's paragraph is one), the furthest any of its lines is from tolerance, 0 to
     * 2, summed. The least sum is each segment at its least, as the passes select. */
    unsigned tolerance;
    uint64_t score, overflow;
    size_t automatic, discretionary, lines;
} oracle_score;

static bool oracle_better(oracle_score a, oracle_score z)
{
    if (a.tolerance != z.tolerance)
        return a.tolerance < z.tolerance;
    if (a.overflow != z.overflow)
        return a.overflow < z.overflow;
    if (a.score != z.score)
        return a.score < z.score;
    if (a.automatic != z.automatic)
        return a.automatic < z.automatic;
    if (a.discretionary != z.discretionary)
        return a.discretionary < z.discretionary;
    return a.lines < z.lines;
}

/* As path_regions, of a few words beside blocks (paragraph_optimizer_free_cases.h). */
static bool path_beside(const litryn_paragraph_optimizer_request *q, litryn_line_plan_line *lines,
                        size_t count, litryn_paragraph_flow_line *positions);

/* Whether a region after `region` is at least `height` high. */
static bool path_later_holds(const litryn_paragraph_flow *f, size_t region, int64_t height)
{
    for (size_t r = region + 1; r < f->region_count; ++r)
        if (f->regions[r].extent >= height)
            return true;
    return false;
}

/* Where a line stands at that region's top: the paragraph's first below the kept part of its
 * before-space, where the region holds that. */
static int64_t path_top(const litryn_paragraph_flow *f, size_t region, int64_t kept)
{
    return region < f->region_count && kept < f->regions[region].extent ? kept : 0;
}

/* Complete-path placement oracle. Rebuilds the entire ordinary plan at each
 * attempted width; no search state, edge cache or dominance implementation. */
static bool path_regions(const litryn_paragraph_optimizer_request *q, litryn_line_plan_line *lines,
                         size_t count, litryn_paragraph_flow_line *positions, bool *usable)
{
    const litryn_paragraph_flow *f = q->flow;
    CHECK(f && f->spacing_count <= 1 && !f->start_region_count);
    if (f->wrap_count)
    {
        *usable = true;
        return path_beside(q, lines, count, positions);
    }
    /* The flow starts at its first region's top, which drops the before-space but its kept part
     * unless a page break precedes it or the flow opens a page; no spacing crosses a region's
     * end (LANGUAGE §7). */
    size_t region = 0;
    const int64_t kept = f->kept_before ? f->kept_before[0] : 0;
    int64_t used = f->spacing_count ? f->spacing[0].before : 0;
    if (f->region_count && !(f->break_count && f->break_before[0] == 3) && !f->opens_page)
        used = kept;
    if (f->region_count && used > f->regions[0].extent)
        used = f->regions[0].extent;
    *usable = true;
    /* The region whose first line is still to come. */
    size_t opened = region;
    for (size_t i = 0; i < count; ++i)
    {
        for (;;)
        {
            if (region < f->region_count && used == f->regions[region].extent)
            {
                opened = ++region;
                used = path_top(f, region, i ? 0 : kept);
            }
            lines[i].measure =
                f->region_count
                    ? f->regions[region < f->region_count ? region : f->region_count - 1].measure
                    : q->max_inline_advance;
            litryn_line_plan plan = {
                .typesetting = q->typesetting, .lines = lines, .line_count = count};
            litryn_line_compose_request cq = {.typesetting = q->typesetting,
                                              .max_inline_advance = q->max_inline_advance,
                                              .resolve_font = q->resolve_font,
                                              .font_user = q->font_user,
                                              .shape = q->shape,
                                              .shape_user = q->shape_user,
                                              .policy = q->discretionary_policy,
                                              .policy_user = q->discretionary_user};
            litryn_line_compose_report cr;
            CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &cq, &plan, &cr) ==
                  LITRYN_OK);
            if (!cr.result)
            {
                *usable = false;
                return true;
            }
            litryn_line_compose_view cv;
            litryn_paragraph_vertical v = {0};
            CHECK(litryn_line_compose_get(cr.result, &cv) == LITRYN_OK && cv.line_count == count);
            CHECK(f->vertical(f->vertical_user, &cv, i, &v) == LITRYN_OK);
            litryn_line_compose_destroy(cr.result);
            CHECK(v.above >= 0 && v.below >= 0 && v.above + v.below > 0);
            const int64_t height = v.above + v.below;
            const bool fits =
                region == f->region_count || height <= f->regions[region].extent - used;
            /* A line that no region from here on holds is set alone at this one's top, past its
             * end, and fills it. */
            if (fits || (opened == region && !path_later_holds(f, region, used + height)))
            {
                if (positions)
                    positions[i] = (litryn_paragraph_flow_line){.region = region,
                                                                .block_start = used,
                                                                .above = v.above,
                                                                .below = v.below,
                                                                .ascent = v.ascent,
                                                                .leading = v.leading};
                used = fits ? used + height : f->regions[region].extent;
                opened = SIZE_MAX;
                break;
            }
            opened = ++region;
            used = path_top(f, region, i ? 0 : kept);
        }
    }
    return true;
}

/* Deliberately independent complete-path enumeration; no active-state merging.
 * The shared planned composer/spacing service are the authoritative edge oracle.
 * Arithmetic here is small-fixture-only and independently implements the formula. */
/* `hyphenate-zone`: whether the path's line k, ending at an automatic hyphen, is barred: the
 * path's lines before it, its line ended at the soft break `before` (at its word's start) and the
 * rest of the paragraph (`last`) as one line, composed and justified as one plan, line k leaving
 * its measure the zone or less empty. */
static bool zone_barred_line(const litryn_paragraph_optimizer_request *q,
                             const litryn_line_plan_line *lines, size_t k,
                             const litryn_line_plan_line *before, const litryn_line_plan_line *last,
                             bool *barred)
{
    litryn_line_plan_line shorter[17];
    CHECK(k < 16);
    memcpy(shorter, lines, (k + 1) * sizeof(*lines));
    const size_t from = shorter[k].logical_start;
    const litryn_layout_unit measure = shorter[k].measure;
    shorter[k] = *before;
    shorter[k].logical_start = from;
    shorter[k].measure = measure;
    shorter[k + 1] = *last;
    shorter[k + 1].logical_start = before->consumed_boundary;
    shorter[k + 1].measure = k + 1 < q->line_measure_count ? q->line_measures[k + 1] : 0;
    litryn_line_plan plan = {.typesetting = q->typesetting, .lines = shorter, .line_count = k + 2};
    litryn_line_compose_request cq = {.typesetting = q->typesetting,
                                      .max_inline_advance = q->max_inline_advance,
                                      .resolve_font = q->resolve_font,
                                      .font_user = q->font_user,
                                      .shape = q->shape,
                                      .shape_user = q->shape_user,
                                      .policy = q->discretionary_policy,
                                      .policy_user = q->discretionary_user};
    litryn_line_compose_report cr;
    CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &cq, &plan, &cr) == LITRYN_OK);
    *barred = false;
    if (!cr.result)
        return true; /* No such line: the zone does not apply. */
    litryn_justification_request jq = {.composition = cr.result,
                                       .policy = q->spacing_policy,
                                       .policy_user = q->spacing_user,
                                       .fitting = q->fitting,
                                       .fitting_user = q->fitting_user,
                                       .start_aligned = q->start_aligned};
    litryn_justification_report jr;
    litryn_justification_view jv;
    litryn_line_compose_view cv;
    CHECK(litryn_justification_build(litryn_allocator_system(), &jq, &jr) == LITRYN_OK &&
          jr.result);
    CHECK(litryn_justification_get(jr.result, &jv) == LITRYN_OK && jv.line_count == k + 2);
    CHECK(litryn_line_compose_get(cr.result, &cv) == LITRYN_OK && cv.line_count == k + 2);
    *barred = litryn_line_compose_line_at(&cv, k).max_inline_advance -
                  jv.lines[k].effective_natural_advance <=
              q->scoring.hyphenate_zone;
    litryn_justification_destroy(jr.result);
    litryn_line_compose_destroy(cr.result);
    return true;
}

static bool exhaustive_from(setup *s, const litryn_paragraph_optimizer_request *q,
                            const litryn_paragraph_optimizer_view *actual, size_t region_base)
{
    CHECK(s->tv.paragraph_count == 1);
    const size_t breaks = test_break_count(&s->tv);
    const size_t hyphens = test_candidate_count(&s->tv);
    litryn_line_plan_line candidates[16];
    size_t n = 0;
    size_t base = 0;
    size_t hyphen = 0;
    size_t required_mask = 0;
    while (base < breaks || hyphen < hyphens)
    {
        litryn_line_plan_line c = {0};
        if (hyphen < hyphens &&
            (base == breaks || test_candidate_at(&s->tv, hyphen).logical_boundary <
                                   test_break_at(&s->tv, base).logical_boundary))
        {
            const litryn_hyphenation_candidate h_value = test_candidate_at(&s->tv, hyphen++);
            const litryn_hyphenation_candidate *h = &h_value;
            c.source = LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
            c.visible_end = c.consumed_boundary = h->logical_boundary;
            c.end = LITRYN_LINEFLOW_SOFT_WRAP;
        }
        else
        {
            const litryn_linebreak_opportunity o_value = test_break_at(&s->tv, base++);
            const litryn_linebreak_opportunity *o = &o_value;
            CHECK(!o->terminal || !o->hard_break);
            c.consumed_boundary = o->logical_boundary;
            c.visible_end = o->visible_end;
            c.end = o->hard_break ? LITRYN_LINEFLOW_HARD_BREAK
                    : o->terminal ? LITRYN_LINEFLOW_PARAGRAPH_END
                                  : LITRYN_LINEFLOW_SOFT_WRAP;
            CHECK(n < 16);
            if (!o->terminal && o->kind == LITRYN_LINEBREAK_MANDATORY)
                required_mask |= (size_t)1 << n;
        }
        CHECK(n < 16);
        candidates[n++] = c;
    }
    CHECK(n && n < 12);
    oracle_score best = {.tolerance = UINT_MAX, .score = UINT64_MAX, .overflow = UINT64_MAX};
    oracle_score best_prefix[16] = {{0}};
    size_t best_ends[16] = {0};
    /* Among the best plans, the latest start of a last line of two or more (ragged ties). */
    size_t latest_start = 0;
    size_t feasible = 0;
    for (size_t mask = 0; mask < ((size_t)1 << (n - 1)); ++mask)
    {
        if ((mask & required_mask) != required_mask)
            continue;
        litryn_line_plan_line lines[16];
        size_t count = 0;
        size_t start = 0;
        for (size_t i = 0; i < n; ++i)
            if (i == n - 1 || (mask & ((size_t)1 << i)))
            {
                lines[count] = candidates[i];
                lines[count].measure = count < q->line_measure_count ? q->line_measures[count] : 0;
                lines[count++].logical_start = start;
                start = candidates[i].consumed_boundary;
            }
        /* `hyphenate-limit`: no automatic hyphen after that many lines in a row ending in a
         * hyphen, an authored one counted but never barred. */
        bool limited = false;
        for (size_t i = 0, run = 0; q->scoring.hyphenate_limit && i < count && !limited; ++i)
        {
            const bool auto_break = lines[i].source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
            const bool shy = !auto_break && lines[i].consumed_boundary >= 2 &&
                             *text_at(&s->text, lines[i].consumed_boundary - 2) == 0xc2 &&
                             *text_at(&s->text, lines[i].consumed_boundary - 1) == 0xad;
            const bool hyphened = lines[i].end == LITRYN_LINEFLOW_SOFT_WRAP && (auto_break || shy);
            limited = auto_break && hyphened && run >= q->scoring.hyphenate_limit;
            run = hyphened ? run + 1 : 0;
        }
        if (limited)
            continue;
        for (size_t i = 0; q->scoring.hyphenate_zone > 0 && i < count && !limited; ++i)
        {
            const size_t word = broken_word(&s->tv, lines[i].consumed_boundary).word_start;
            if (lines[i].source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION ||
                lines[i].end != LITRYN_LINEFLOW_SOFT_WRAP || word <= lines[i].logical_start)
                continue;
            for (size_t k = 0; k < n; ++k)
                if (candidates[k].consumed_boundary == word &&
                    candidates[k].source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION &&
                    candidates[k].end == LITRYN_LINEFLOW_SOFT_WRAP)
                {
                    CHECK(zone_barred_line(q, lines, i, &candidates[k], &candidates[n - 1],
                                           &limited));
                    break;
                }
        }
        if (limited)
            continue;
        if (q->flow)
        {
            bool usable;
            CHECK(path_regions(q, lines, count, NULL, &usable));
            if (!usable)
                continue;
        }
        litryn_line_plan plan = {
            .typesetting = q->typesetting, .lines = lines, .line_count = count};
        litryn_line_compose_request cq = {.typesetting = q->typesetting,
                                          .max_inline_advance = q->max_inline_advance,
                                          .resolve_font = q->resolve_font,
                                          .font_user = q->font_user,
                                          .shape = q->shape,
                                          .shape_user = q->shape_user,
                                          .policy = q->discretionary_policy,
                                          .policy_user = q->discretionary_user};
        litryn_line_compose_report cr;
        CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &cq, &plan, &cr) ==
              LITRYN_OK);
        if (!cr.result)
            continue;
        litryn_justification_request jq = {.composition = cr.result,
                                           .policy = q->spacing_policy,
                                           .policy_user = q->spacing_user,
                                           .fitting = q->fitting,
                                           .fitting_user = q->fitting_user,
                                           .start_aligned = q->start_aligned,
                                           .justify_last = q->justify_last};
        litryn_justification_report jr;
        litryn_justification_view jv;
        CHECK(litryn_justification_build(litryn_allocator_system(), &jq, &jr) == LITRYN_OK &&
              jr.result);
        CHECK(litryn_justification_get(jr.result, &jv) == LITRYN_OK && jv.line_count == count);
        litryn_font_expansion_report er = {0};
        litryn_font_expansion_view ev = {0};
        if (q->expansion_policy || q->tracking_policy)
        {
            litryn_font_expansion_request eq = {.justification = jr.result,
                                                .policy = q->expansion_policy,
                                                .policy_user = q->expansion_user};
            CHECK(litryn_font_expansion_build(litryn_allocator_system(), &eq, &er) == LITRYN_OK &&
                  er.result);
            CHECK(litryn_font_expansion_get(er.result, &ev) == LITRYN_OK);
        }
        litryn_tracking_report tr = {0};
        litryn_tracking_view tv = {0};
        litryn_tracking_reader tracked = {.view = &tv};
        if (q->tracking_policy)
        {
            litryn_tracking_request tq = {.expansion = er.result,
                                          .policy = q->tracking_policy,
                                          .policy_user = q->tracking_user};
            CHECK(litryn_tracking_build(litryn_allocator_system(), &tq, &tr) == LITRYN_OK);
            if (!tr.result)
            {
                litryn_font_expansion_destroy(er.result);
                litryn_justification_destroy(jr.result);
                litryn_line_compose_destroy(cr.result);
                continue; /* The complete path contains a semantically refused pair. */
            }
            CHECK(litryn_tracking_get(tr.result, &tv) == LITRYN_OK);
        }
        oracle_score score = {.lines = count};
        oracle_score prefix[16] = {{0}};
        int fitness = 1;
        bool previous = false;
        unsigned segment_tolerance = 0;
        for (size_t i = 0; i < count; ++i)
        {
            bool terminal = lines[i].end == LITRYN_LINEFLOW_PARAGRAPH_END;
            bool forced = lines[i].end != LITRYN_LINEFLOW_SOFT_WRAP && !terminal;
            /* `full-justify`: a justified last or forced line is scored as a soft one, and past
             * its range costs 10000 flat. */
            bool justified_end = lines[i].end != LITRYN_LINEFLOW_SOFT_WRAP && jv.lines[i].justified;
            bool ragged = lines[i].end != LITRYN_LINEFLOW_SOFT_WRAP && !justified_end;
            bool auto_break = lines[i].source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
            bool shy = !auto_break && lines[i].consumed_boundary >= 2 &&
                       *text_at(&s->text, lines[i].consumed_boundary - 2) == 0xc2 &&
                       *text_at(&s->text, lines[i].consumed_boundary - 1) == 0xad;
            bool discretionary = !ragged && (auto_break || shy);
            /* A soft break after a hard hyphen or en dash ends its line in a hyphen too. */
            const size_t end = lines[i].consumed_boundary;
            const bool hard = !auto_break && lines[i].end == LITRYN_LINEFLOW_SOFT_WRAP &&
                              end >= 1 &&
                              (text_reads(&s->text, end - 1, "-", 1) ||
                               (end >= 3 && (text_reads(&s->text, end - 3, "\xe2\x80\x90", 3) ||
                                             text_reads(&s->text, end - 3, "\xe2\x80\x93", 3))));
            const bool hyphenated = discretionary || hard;
            int64_t target = jv.lines[i].target_advance;
            {
                int64_t final = q->tracking_policy
                                    ? litryn_tracking_line_at(&tracked, i).final_advance
                                : q->expansion_policy ? ev.lines[i].final_advance
                                                      : jv.lines[i].final_advance;
                score.overflow += final > target ? (uint64_t)(final - target) : 0;
            }
            int64_t demand = target - jv.lines[i].effective_natural_advance;
            uint64_t wanted = (uint64_t)(demand < 0 ? -demand : demand);
            uint64_t cap =
                (uint64_t)(demand < 0 ? jv.lines[i].total_shrink : jv.lines[i].total_stretch);
            /* Glyph scaling takes its share first, then word spacing, then letter spacing, and
             * the line is measured against all three capacities. */
            const uint64_t spaces = cap;
            uint64_t scaled = 0;
            if (q->expansion_policy && !ragged && !q->start_aligned)
            {
                const litryn_font_expansion_line *x = &ev.lines[i];
                uint64_t xc = (uint64_t)(demand < 0 ? x->total_shrink : x->total_stretch);
                cap += xc;
                scaled = wanted < xc ? wanted : xc;
                if (scaled)
                {
                    uint64_t ratio = scaled * 65536 / xc;
                    uint64_t xb = 100 * ratio * ratio * ratio / UINT64_C(281474976710656);
                    score.score += xb * q->scoring.font_expansion_badness_demerits * 65536;
                }
            }
            if (q->tracking_policy && !ragged && !q->start_aligned)
            {
                const litryn_tracking_line t_read = litryn_tracking_line_at(&tracked, i);
                const litryn_tracking_line *t = &t_read;
                uint64_t tc = (uint64_t)(demand < 0 ? t->total_shrink : t->total_stretch);
                cap += tc;
                const uint64_t spaced = wanted - scaled < spaces ? wanted - scaled : spaces;
                const uint64_t rest = wanted - scaled - spaced;
                uint64_t used = rest < tc ? rest : tc;
                if (used)
                {
                    uint64_t ratio = used * 65536 / tc;
                    uint64_t tb = 100 * ratio * ratio * ratio / UINT64_C(281474976710656);
                    score.score += tb * q->scoring.tracking_badness_demerits * 65536;
                }
            }
            {
                /* The line's tolerance: overflowing 2; a soft (or justified last) line's stretch
                 * against what its ranges give, or a ragged one's shortfall against the rag zone
                 * (hyphenate-zone, else a quarter of the measure): within 0, within twice 1. */
                const int64_t final = q->tracking_policy
                                          ? litryn_tracking_line_at(&tracked, i).final_advance
                                      : q->expansion_policy ? ev.lines[i].final_advance
                                                            : jv.lines[i].final_advance;
                unsigned level = final > target ? 2 : 0;
                if (!level && demand > 0 && !ragged)
                {
                    uint64_t allowed = cap;
                    if (q->start_aligned)
                        allowed = q->scoring.hyphenate_zone > 0
                                      ? (uint64_t)q->scoring.hyphenate_zone
                                      : (uint64_t)(target > 0 ? target : 0) / 4;
                    level = wanted <= allowed ? 0 : wanted - allowed <= allowed ? 1 : 2;
                }
                segment_tolerance = level > segment_tolerance ? level : segment_tolerance;
                if (!q->line_oriented && (lines[i].end != LITRYN_LINEFLOW_SOFT_WRAP) &&
                    (!(q->flow || q->line_measure_count) || i + 1 == count))
                {
                    score.tolerance += segment_tolerance;
                    segment_tolerance = 0;
                }
            }
            if (q->start_aligned && demand >= 0)
                cap = (uint64_t)target;
            uint64_t bad = 0;
            int current = 1;
            if (wanted && !(ragged && demand >= 0))
            {
                uint64_t ratio = cap && wanted / cap < 5 ? wanted * 65536 / cap : 5 * 65536;
                bad = 100 * ratio * ratio * ratio / UINT64_C(281474976710656);
                if (bad >= 10000)
                {
                    /* Saturated: 10000 at the least demand whose cubic reaches 10000 (found by
                     * bisection, none with no capacity), then 90000 per whole target beyond it,
                     * to 100000. */
                    uint64_t low = 0, high = cap ? 5 * cap : 0;
                    while (low < high)
                    {
                        const uint64_t mid = low + (high - low) / 2;
                        const uint64_t r = mid * 65536 / cap;
                        if (100 * r * r * r / UINT64_C(281474976710656) >= 10000)
                            high = mid;
                        else
                            low = mid + 1;
                    }
                    const uint64_t beyond = wanted - low;
                    bad = target > 0 && beyond < (uint64_t)target
                              ? 10000 + beyond * 90000 / (uint64_t)target
                              : 100000;
                    if (justified_end && demand >= 0)
                        bad = 10000;
                }
                current = wanted * 2 <= cap ? 1 : demand < 0 ? 0 : wanted <= cap ? 2 : 3;
            }
            uint64_t value = q->scoring.line_penalty + bad;
            if (q->start_aligned && !ragged && demand > 0 && demand <= target)
            {
                /* A ragged soft line's (p + b)^2, b = 100 (s/m)^3 unrounded, to a 65536th: the
                 * shortfall's 65536ths of the measure, b's 65536ths and b^2's each rounded up. */
                const uint64_t p = q->scoring.line_penalty;
                const uint64_t r =
                    ((uint64_t)demand * 65536 + (uint64_t)target - 1) / (uint64_t)target;
                const uint64_t fine = (100 * r * r * r + UINT64_C(0xffffffff)) >> 32;
                score.score += p * p * 65536 + 2 * p * fine + (fine * fine + 65535) / 65536;
            }
            else
                score.score += value * value * 65536;
            value = !discretionary ? 0
                    : auto_break   ? q->scoring.automatic_hyphenation_penalty
                                   : q->scoring.authored_discretionary_penalty;
            score.score += value * value * 65536;
            int difference = current - fitness;
            if (difference > 1 || difference < -1)
                score.score += q->scoring.adjacent_fitness_demerits * 65536;
            if (previous && hyphenated)
                score.score += q->scoring.double_discretionary_demerits * 65536;
            if (terminal && previous)
                score.score += q->scoring.final_discretionary_demerits * 65536;
            score.automatic += discretionary && auto_break;
            score.discretionary += discretionary;
            prefix[i] = score;
            prefix[i].lines = i + 1;
            previous = hyphenated;
            fitness = current;
            if (forced)
            {
                previous = false;
                fitness = 1;
            }
        }
        bool better = oracle_better(score, best);
        if (q->line_oriented)
        {
            /* Independent full-plan enumeration ranks the first different
             * next-line decision, not the total paragraph score. These fixtures
             * have a feasible suffix for each admitted prefix. */
            better = !feasible;
            for (size_t i = 0; feasible && i < count && i < best.lines; ++i)
            {
                if (oracle_better(prefix[i], best_prefix[i]))
                {
                    better = true;
                    break;
                }
                if (oracle_better(best_prefix[i], prefix[i]))
                    break;
                if (lines[i].consumed_boundary != best_ends[i])
                {
                    /* Ties: the earlier break, or a ragged line's later, fuller one. */
                    better = q->start_aligned ? lines[i].consumed_boundary > best_ends[i]
                                              : lines[i].consumed_boundary < best_ends[i];
                    break;
                }
            }
        }
        const size_t last_start = count >= 2 ? lines[count - 2].consumed_boundary : 0;
        if (better)
        {
            best = score;
            memcpy(best_prefix, prefix, sizeof(prefix));
            for (size_t i = 0; i < count; ++i)
                best_ends[i] = lines[i].consumed_boundary;
            latest_start = last_start;
        }
        else if (!oracle_better(best, score) && last_start > latest_start)
            latest_start = last_start;
        ++feasible;
        litryn_tracking_destroy(tr.result);
        litryn_font_expansion_destroy(er.result);
        litryn_justification_destroy(jr.result);
        litryn_line_compose_destroy(cr.result);
    }
    CHECK(feasible);
    const litryn_paragraph_optimizer_paragraph read_p =
        litryn_paragraph_optimizer_paragraph_at(actual->result, 0);
    const litryn_paragraph_optimizer_paragraph *p = &read_p;
    CHECK(best.overflow == p->overflow && best.score == p->demerits * 65536 + p->demerit_parts &&
          best.automatic == p->automatic_hyphens && best.discretionary == p->discretionaries &&
          best.lines == p->line_count);
    if (q->line_oriented)
        for (size_t i = 0; i < actual->line_count; ++i)
            CHECK(
                litryn_paragraph_optimizer_line_at(actual->result, i).selected.consumed_boundary ==
                best_ends[i]);
    /* A ragged paragraph's equal best plans: the one whose last line starts latest, the lines
     * before it having set the most (PARAGRAPH_OPTIMIZATION "Ragged lines"). Placement ranks
     * first in a flow. */
    if (q->start_aligned && !q->line_oriented && !q->flow && actual->line_count >= 2)
        CHECK(litryn_paragraph_optimizer_line_at(actual->result, actual->line_count - 2)
                  .selected.consumed_boundary == latest_start);
    if (q->flow)
    {
        CHECK(actual->line_count <= 16);
        litryn_line_plan_line lines[16];
        litryn_paragraph_flow_line positions[16];
        for (size_t i = 0; i < actual->line_count; ++i)
            lines[i] = litryn_paragraph_optimizer_line_at(actual->result, i).selected;
        bool usable;
        CHECK(path_regions(q, lines, actual->line_count, positions, &usable) && usable);
        for (size_t i = 0; i < actual->line_count; ++i)
        {
            const litryn_paragraph_flow_line read_a =
                litryn_paragraph_optimizer_line_at(actual->result, i).flow;
            const litryn_paragraph_flow_line *a = &read_a;
            CHECK(lines[i].measure ==
                      litryn_paragraph_optimizer_line_at(actual->result, i).selected.measure &&
                  a->region >= region_base && positions[i].region == a->region - region_base &&
                  positions[i].block_start == a->block_start && positions[i].above == a->above &&
                  positions[i].below == a->below && positions[i].left == a->left &&
                  positions[i].right == a->right);
        }
    }
    return true;
}

/* In a flow, the best path of the paragraph set free where it stands so (PARAGRAPH_OPTIMIZATION
 * "Free and beside"): every region at the measure of the first, then at that of the first line's,
 * where all its lines are in regions of that measure and meet no block. */
static bool exhaustive(setup *s, const litryn_paragraph_optimizer_request *q,
                       const litryn_paragraph_optimizer_view *actual)
{
    const litryn_paragraph_flow *f = q->flow;
    size_t from = 0;
    for (unsigned k = 0; f && f->region_count && k < 2; ++k)
    {
        const litryn_layout_unit measure = f->regions[from].measure;
        litryn_paragraph_region regions[16];
        CHECK(f->region_count <= 16);
        for (size_t i = 0; i < f->region_count; ++i)
            regions[i] = (litryn_paragraph_region){measure, f->regions[i].extent};
        litryn_paragraph_flow flow = *f;
        flow.regions = regions;
        flow.wraps = NULL;
        flow.wrap_count = 0;
        litryn_paragraph_optimizer_request alone = *q;
        alone.flow = &flow;
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&alone, &r, &v) && v.line_count);
        bool stands = true;
        for (size_t i = v.line_count; i-- > 0;)
        {
            const litryn_paragraph_flow_line at =
                litryn_paragraph_optimizer_line_at(v.result, i).flow;
            from = at.region < f->region_count ? at.region : f->region_count - 1;
            stands = stands && f->regions[from].measure == measure;
            for (size_t w = 0; w < f->wrap_count; ++w)
                stands = stands &&
                         (f->wraps[w].region != at.region || at.block_start >= f->wraps[w].bottom ||
                          at.block_start + at.above + at.below <= f->wraps[w].top);
        }
        litryn_paragraph_optimizer_destroy(r.result);
        if (stands)
            return exhaustive_from(s, &alone, actual, 0);
        if (f->regions[from].measure == measure)
            break;
    }
    return exhaustive_from(s, q, actual, 0);
}

static bool oracle_matrix(void)
{
    const char *texts[] = {"aaa bbb ccc ddd", "ab­cdefgh ij", "abcd efgh ijkl"};
    size_t cases = 0;
    for (size_t fixture_index = 0; fixture_index < 3; ++fixture_index)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        if (fixture_index == 1)
            l = (language){.words = {0, 0}, .lengths = {10, 10}, .boundaries = {5, 7}, .count = 2};
        CHECK(prepare(&s, texts[fixture_index], 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        for (int64_t measure = 35; measure <= 95; measure += 20)
            for (unsigned scenario = 0; scenario < 16; ++scenario)
            {
                p = (spacing){.stretch = (int64_t)(scenario % 3) * 15,
                              .shrink = (int64_t)(scenario % 2) * 10};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, measure);
                /* The second eight again under a hyphenate limit of one. */
                q.scoring.hyphenate_limit = scenario / 8;
                q.scoring.authored_discretionary_penalty = scenario % 8 * 3;
                q.scoring.automatic_hyphenation_penalty = (7 - scenario % 8) * 5;
                q.scoring.adjacent_fitness_demerits = scenario % 2 ? 10000 : 0;
                q.scoring.double_discretionary_demerits = scenario % 3 ? 50000 : 0;
                q.scoring.final_discretionary_demerits = scenario % 4 ? 9000 : 0;
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                CHECK(optimize(&q, &r, &v));
                CHECK(exhaustive(&s, &q, &v));
                litryn_paragraph_optimizer_destroy(r.result);
                ++cases;
            }
        cleanup(&s);
    }
    printf("optimizer exhaustive: %zu measure/capacity/penalty configurations\n", cases);
    return true;
}

/* Each penalty changes the choice between two paths within tolerance, neither overflowing:
 * two lines in a row ending at soft hyphens ("aa bb-|cc dd-|ee ff" at 60), a second-last line
 * ending at one (at 150), and an automatic against an authored break (at 65). */
static bool penalties(void)
{
    const char *texts[3] = {"aa bb\xc2\xad"
                            "cc dd\xc2\xad"
                            "ee ff",
                            "aa bbb\xc2\xad"
                            "ccc dd eee\xc2\xad"
                            "fff gg hh ii",
                            "ab\xc2\xad"
                            "cdef\xc2\xad"
                            "ghij kl mn"};
    const int64_t measures[3] = {60, 150, 65};
    for (unsigned kind = 0; kind < 3; ++kind)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        if (kind == 2)
            l = (language){
                .words = {0, 0, 0}, .lengths = {14, 14, 14}, .boundaries = {5, 8, 11}, .count = 3};
        spacing p = {.stretch = 20, .shrink = 10};
        CHECK(prepare(&s, texts[kind], 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        for (unsigned high = 0; high < 2; ++high)
        {
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, measures[kind]);
            if (kind == 0)
                q.scoring.double_discretionary_demerits = high ? 200000000 : 0;
            if (kind == 1)
                q.scoring.final_discretionary_demerits = high ? 200000000 : 0;
            if (kind == 2)
            {
                q.scoring.automatic_hyphenation_penalty = high ? 20000 : 0;
                q.scoring.authored_discretionary_penalty = high ? 0 : 20000;
            }
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(optimize(&q, &r, &v));
            CHECK(exhaustive(&s, &q, &v));
            CHECK(!litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow &&
                  !litryn_paragraph_optimizer_paragraph_at(v.result, 0).beyond_tolerance);
            if (kind == 0)
                CHECK(v.line_count == 3 &&
                      litryn_paragraph_optimizer_line_at(v.result, 1).selected.consumed_boundary ==
                          (high ? 17 : 14));
            if (kind == 1)
                CHECK(v.line_count == 2 &&
                      litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary ==
                          (high ? 15 : 20));
            if (kind == 2)
                CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary ==
                      (high ? 10 : 8));
            printf(
                "optimizer penalty=%u high=%u first=%zu lines=%zu score=%llu\n", kind, high,
                litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary,
                v.line_count,
                (unsigned long long)litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits);
            suite = hash_value(suite, fingerprint(&v, &r.work));
            litryn_paragraph_optimizer_destroy(r.result);
        }
        cleanup(&s);
    }
    return true;
}

static bool patches(void)
{
    for (unsigned scenario = 0; scenario < 4; ++scenario)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = scenario ? 40 : 2, .unsafe_at = 3};
        language l = {0};
        spacing p = {.stretch = 20, .shrink = 5};
        const char *text = "ab-cd";
        int64_t width = 22;
        if (scenario >= 2)
        {
            b = (backend){
                .concat = true, .patch_advance = 10, .policy_kind = scenario == 2 ? 5 : 6};
            text = "abcdefgh ij kl";
            width = 30;
            l = (language){.words = {0, 0}, .lengths = {8, 8}, .boundaries = {3, 6}, .count = 2};
        }
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, width);
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v));
        CHECK(exhaustive(&s, &q, &v));
        if (scenario == 0)
            CHECK(v.line_count == 2 &&
                  litryn_paragraph_optimizer_line_at(v.result, 0).natural_advance == 22 &&
                  litryn_paragraph_optimizer_line_at(v.result, 1).natural_advance == 12 &&
                  r.work.reconstructions);
        if (scenario == 1)
            CHECK(v.line_count == 1 && r.work.reconstructions);
        if (scenario == 2)
            CHECK(v.line_count == 5 &&
                  litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 3 &&
                  litryn_paragraph_optimizer_line_at(v.result, 1).natural_advance == 40 &&
                  litryn_paragraph_optimizer_line_at(v.result, 1).stretch == 20);
        suite = hash_value(suite, fingerprint(&v, &r.work));
        printf("optimizer patch=%u lines=%zu states=%zu merges=%zu fingerprint=%016llx\n", scenario,
               v.line_count, r.work.states, r.work.merged_states,
               (unsigned long long)fingerprint(&v, &r.work));
        litryn_paragraph_optimizer_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

/* Equal output values from different predecessor lines may merge; policy-dependent
 * outgoing text must not. Compare the actual owned prefix certificate, not a hash. */
static bool prefix_identity(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .policy_kind = 6};
    language l = {.words = {0, 0}, .lengths = {8, 8}, .boundaries = {3, 6}, .count = 2};
    CHECK(prepare(&s, "abcdefgh ij", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    b.patch = true;
    litryn_line_compose_request q = {.typesetting = s.shaped.result,
                                     .max_inline_advance = 30,
                                     .resolve_font = font,
                                     .font_user = &b,
                                     .shape = shape,
                                     .shape_user = &b,
                                     .policy = policy,
                                     .policy_user = &b};
    litryn_compose_evaluator *engine;
    CHECK(litryn_compose_evaluator_create(litryn_allocator_system(), &q, &engine) == LITRYN_OK);
    for (unsigned kind = 5; kind <= 6; ++kind)
    {
        b.policy_kind = kind;
        litryn_line_plan_line line = {.paragraph = 0,
                                      .visible_end = 6,
                                      .consumed_boundary = 6,
                                      .end = LITRYN_LINEFLOW_SOFT_WRAP,
                                      .source = LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION};
        litryn_compose_evaluation a;
        litryn_compose_evaluation z;
        CHECK(litryn_compose_evaluate(engine, &line, NULL, 0, &a) == LITRYN_OK &&
              a.report.outcome == LITRYN_LINE_COMPOSE_READY && a.prefix);
        line.logical_start = 3;
        CHECK(litryn_compose_evaluate(engine, &line, NULL, 0, &z) == LITRYN_OK &&
              z.report.outcome == LITRYN_LINE_COMPOSE_READY && z.prefix);
        CHECK(litryn_compose_prefix_equal(a.prefix, z.prefix) == (kind == 5));
        litryn_compose_prefix_destroy(a.prefix);
        litryn_compose_prefix_destroy(z.prefix);
    }
    litryn_compose_evaluator_destroy(engine);
    cleanup(&s);
    return true;
}

static bool equal_score_tie(void)
{
    setup s = {0};
    backend b = {0};
    language l = {0};
    spacing p = {.stretch = 10, .shrink = 5};
    CHECK(prepare(&s, "a a a aa", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 40);
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v));
    /* "a a" stretched by its one space's 10 and "a a a" shrunk by its two spaces' 10 both cost
     * (10 + 100)², each followed by a last line of 10²: no overflow, equal demerits, two lines.
     * The earlier-created predecessor at boundary 4 wins the final tie. */
    CHECK(v.line_count == 2 &&
          litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary == 4 &&
          litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits == 12200 &&
          litryn_paragraph_optimizer_paragraph_at(v.result, 0).pass == 1);
    CHECK(exhaustive(&s, &q, &v));
    suite = hash_value(suite, fingerprint(&v, &r.work));
    litryn_paragraph_optimizer_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool fitness_penalty(void)
{
    setup s = {0};
    backend b = {0};
    language l = {0};
    spacing p = {.stretch = 20, .shrink = 13};
    CHECK(prepare(&s, "aaaaaa aaaaa aaa aaaaaaa aaa aa a", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    for (unsigned high = 0; high < 2; ++high)
    {
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 135);
        q.scoring.adjacent_fitness_demerits = high ? 10000000 : 0;
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v));
        CHECK(exhaustive(&s, &q, &v));
        CHECK(v.line_count == 3 &&
              litryn_paragraph_optimizer_line_at(v.result, 0).selected.consumed_boundary ==
                  (high ? 17 : 13));
        CHECK(litryn_paragraph_optimizer_line_at(v.result, 2).badness == 0 &&
              litryn_paragraph_optimizer_line_at(v.result, 2).fitness == LITRYN_PARAGRAPH_DECENT);
        suite = hash_value(suite, fingerprint(&v, &r.work));
        litryn_paragraph_optimizer_destroy(r.result);
    }
    cleanup(&s);
    return true;
}

static bool terminal_and_plan_validation(void)
{
    setup s = {0};
    backend b = {.concat = true, .policy_kind = 1, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, "ab­", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 20);
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v));
    CHECK(v.line_count == 2 &&
          litryn_paragraph_optimizer_line_at(v.result, 1).selected.continuation &&
          litryn_paragraph_optimizer_line_at(v.result, 1).selected.logical_start == 4 &&
          litryn_paragraph_optimizer_line_at(v.result, 1).natural_advance == 5);
    litryn_line_compose_view cv;
    CHECK(litryn_line_compose_get(v.composition, &cv) == LITRYN_OK);
    CHECK(litryn_line_compose_line_at(&cv, 1).logical_length == 0 &&
          litryn_line_compose_line_at(&cv, 1).display_length == 3);
    suite = hash_value(suite, fingerprint(&v, &r.work));
    litryn_line_plan_line lines[2] = {litryn_paragraph_optimizer_line_at(v.result, 0).selected,
                                      litryn_paragraph_optimizer_line_at(v.result, 1).selected};
    litryn_line_plan plan = {.typesetting = s.shaped.result, .lines = lines, .line_count = 2};
    litryn_line_compose_request cq = {.typesetting = s.shaped.result,
                                      .max_inline_advance = 20,
                                      .resolve_font = font,
                                      .font_user = &b,
                                      .shape = shape,
                                      .shape_user = &b,
                                      .policy = policy,
                                      .policy_user = &b};
    litryn_line_compose_report cr;
    litryn_line_compose_report sentinel;
    memset(&sentinel, 0x5a, sizeof(sentinel));
    lines[0].measure = 30;
    lines[1].measure = 3;
    CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &cq, &plan, &cr) == LITRYN_OK &&
          cr.result);
    litryn_line_compose_view varying;
    CHECK(litryn_line_compose_get(cr.result, &varying) == LITRYN_OK);
    CHECK(varying.line_count == 2 &&
          litryn_line_compose_line_at(&varying, 0).max_inline_advance == 30 &&
          litryn_line_compose_line_at(&varying, 1).max_inline_advance == 3 &&
          litryn_line_compose_line_at(&varying, 1).natural_advance == 5 &&
          litryn_line_compose_line_at(&varying, 1).overfull &&
          varying.display_length == cv.display_length &&
          !memcmp(varying.display_utf8, cv.display_utf8, cv.display_length));
    CHECK(litryn_line_compose_line_at(&cv, 0).max_inline_advance == 20 &&
          litryn_line_compose_line_at(&cv, 1).max_inline_advance == 20);
    litryn_line_compose_destroy(cr.result);
    for (unsigned bad = 0; bad < 6; ++bad)
    {
        lines[0] = litryn_paragraph_optimizer_line_at(v.result, 0).selected;
        lines[1] = litryn_paragraph_optimizer_line_at(v.result, 1).selected;
        plan.line_count = 2;
        if (bad == 0)
            lines[0].visible_end = lines[0].consumed_boundary = 1;
        if (bad == 1)
            lines[0].visible_end = 3;
        if (bad == 2)
            lines[1].continuation = false;
        if (bad == 3)
            plan.line_count = 1;
        if (bad == 4)
            lines[0].measure = -1;
        if (bad == 5)
            lines[1].measure = -1;
        cr = sentinel;
        CHECK(litryn_line_compose_build_plan(litryn_allocator_system(), &cq, &plan, &cr) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !memcmp(&cr, &sentinel, sizeof(cr)));
    }
    litryn_paragraph_optimizer_destroy(r.result);
    cleanup(&s);
    return true;
}

/* What a composition reads and must leave: the text, its shaping, its line breaks and its
 * candidates. */
static uint64_t lower_snapshot(const setup *s)
{
    uint64_t value = hash_value(test_results_digest(&s->tv, LITRYN_PARAGRAPH_BREAKS),
                                test_results_digest(&s->tv, LITRYN_PARAGRAPH_HYPHENS));
    for (size_t i = 0; i < s->text.utf8_length; ++i)
        value = hash_value(value, *text_at(&s->text, i));
    for (size_t i = 0; i < s->tv.run_count; ++i)
    {
        const litryn_typesetting_run_view run = litryn_typesetting_run_at(&s->tv, i);
        const unsigned char *data = (const unsigned char *)run.record;
        for (size_t j = 0; j < sizeof(*run.record); ++j)
            value = hash_value(value, data[j]);
    }
    static const unsigned kinds[] = {LITRYN_TYPESETTING_SCALARS, LITRYN_TYPESETTING_GRAPHEMES,
                                     LITRYN_TYPESETTING_CLUSTERS};
    for (size_t k = 0; k < 3; ++k)
        for (size_t at = 0; at < shaping_count(&s->tv, kinds[k]);)
        {
            size_t length;
            const unsigned char *bytes = shaping_row_records(&s->tv, kinds[k], at, &at, &length);
            for (size_t j = 0; j < length; ++j)
                value = hash_value(value, bytes[j]);
        }
    return value;
}

static bool failures(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {0, 0}, .lengths = {10, 10}, .boundaries = {5, 7}, .count = 2};
    spacing p = {.stretch = 20, .shrink = 5};
    CHECK(prepare(&s, "ab­cdefgh ij", 2, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    uint64_t before = lower_snapshot(&s);
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 45);
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    test_allocator_state a = {0};
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
          r.result);
    CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
    uint64_t expected = fingerprint(&v, &r.work);
    suite = hash_value(suite, expected);
    size_t attempts = a.attempts;
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!a.live_count && !a.metadata_error);
    for (size_t i = 1; i <= attempts; ++i)
    {
        a = (test_allocator_state){.fail_on_attempt = i};
        litryn_paragraph_optimizer_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        r = sentinel;
        CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    }
    a = (test_allocator_state){0};
    CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
          r.result);
    CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
          fingerprint(&v, &r.work) == expected);
    litryn_paragraph_optimizer_destroy(r.result);
    CHECK(!a.live_count && !a.metadata_error);
    const unsigned errors[] = {1, 4, 6};
    for (size_t i = 0; i < 3; ++i)
    {
        b.failure = errors[i];
        a = (test_allocator_state){0};
        litryn_paragraph_optimizer_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        r = sentinel;
        CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    }
    b.failure = 0;
    p.fail = true;
    a = (test_allocator_state){0};
    litryn_paragraph_optimizer_report sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    r = sentinel;
    CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) ==
          LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count && !a.metadata_error);
    p.fail = false;
    p.invalid = true;
    CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE && !r.result &&
          !a.live_count);
    p.invalid = false;
    p.nondeterministic = true;
    q.reuse_verify = true;
    /* At 60 the selected path holds a line whose spaces the policy answers differently. */
    q.max_inline_advance = 60;
    r = sentinel;
    CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    p.nondeterministic = false;
    q.reuse_verify = false;
    q.max_inline_advance = 45;
    q.scoring.line_penalty = UINT32_MAX;
    r = sentinel;
    CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !a.live_count);
    CHECK(before == lower_snapshot(&s));
    printf("optimizer allocation attempts=%zu; all injected failures clean; detached source/CST\n",
           attempts);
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
        const char *target = "ab­cdefgh ij";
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
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_AUTO));
        language l = {.words = {0, 0}, .lengths = {10, 10}, .boundaries = {5, 7}, .count = 2};
        CHECK(hyphenate(&s, &l));
        spacing p = {.stretch = 20, .shrink = 5};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 45);
        test_allocator_state a = {0};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        uint64_t f = fingerprint(&v, &r.work);
        if (!n)
        {
            expected = f;
            attempts = a.attempts;
            calls = b.fonts + b.shapes + b.policies + p.calls;
        }
        CHECK(f == expected && attempts == a.attempts &&
              calls == b.fonts + b.shapes + b.policies + p.calls);
        printf("optimizer unrelated=%zu fingerprint=%016llx allocations=%zu callbacks=%zu\n",
               unrelated[n], (unsigned long long)f, a.attempts, calls);
        litryn_paragraph_optimizer_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        cleanup(&s);
    }
    suite = hash_value(suite, expected);
    return true;
}

static bool long_paragraph(size_t words)
{
    char text[4097];
    CHECK(words <= 1024);
    for (size_t i = 0; i < words; ++i)
        memcpy(text + i * 4, "aaa ", 4);
    text[words * 4 - 1] = 0;
    setup s = {0};
    backend b = {0};
    language l = {0};
    spacing p = {.stretch = 20, .shrink = 5};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 195);
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v));
    CHECK(!b.fonts && !b.shapes && !b.policies && r.work.peak_active_states <= 4 * words + 1);
    /* The reference evaluates an edge from each admitted start: within tolerance, a few. */
    CHECK(r.work.materialized_edges <= words * (words + 1) / 2 &&
          litryn_paragraph_optimizer_paragraph_at(v.result, 0).pass == 1);
    printf("optimizer long words=%zu lines=%zu states=%zu edges=%zu materialized=%zu "
           "fingerprint=%016llx\n",
           words, v.line_count, r.work.states, r.work.edges, r.work.materialized_edges,
           (unsigned long long)fingerprint(&v, &r.work));
    litryn_paragraph_optimizer_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool greedy_equivalence(void)
{
    const char *texts[] = {"short",       "aaa bbb ccc ddd", "a\\newline()\\newline()b\\newline()",
                           "\\newline()", "a b ",        "אבג abc דה",
                           "one\n\ntwo",  "\\strong{ }",     ""};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        setup s = {0};
        backend b = {0};
        language l = {0};
        spacing p = {.stretch = 20, .shrink = 5};
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 1000);
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v));
        litryn_line_compose_request cq = {.typesetting = s.shaped.result,
                                          .max_inline_advance = 1000};
        litryn_line_compose_report cr;
        litryn_line_compose_view a;
        litryn_line_compose_view z;
        CHECK(litryn_line_compose_build(litryn_allocator_system(), &cq, &cr) == LITRYN_OK &&
              cr.result);
        CHECK(litryn_line_compose_get(cr.result, &a) == LITRYN_OK &&
              litryn_line_compose_get(v.composition, &z) == LITRYN_OK);
        CHECK(compose_fingerprint(&a, &(litryn_line_compose_work){0}) ==
              compose_fingerprint(&z, &(litryn_line_compose_work){0}));
        litryn_justification_request jq = {
            .composition = cr.result, .policy = capacity, .policy_user = &p};
        litryn_justification_report jr;
        litryn_justification_view ja;
        litryn_justification_view jz;
        CHECK(litryn_justification_build(litryn_allocator_system(), &jq, &jr) == LITRYN_OK &&
              jr.result);
        CHECK(litryn_justification_get(jr.result, &ja) == LITRYN_OK &&
              litryn_justification_get(v.justification, &jz) == LITRYN_OK);
        CHECK(spacing_fingerprint(&ja, &(litryn_justification_work){0}) ==
              spacing_fingerprint(&jz, &(litryn_justification_work){0}));
        CHECK(!b.fonts && !b.shapes && !b.policies);
        suite = hash_value(suite, fingerprint(&v, &r.work));
        litryn_justification_destroy(jr.result);
        litryn_line_compose_destroy(cr.result);
        litryn_paragraph_optimizer_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

#ifdef LITRYN_TEST_HARFBUZZ
static litryn_result hb_resolve(void *user, const litryn_typesetting_font_request *q,
                                litryn_typesetting_font *out)
{
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}, .token = user};
    return LITRYN_OK;
}

static hb_bool_t hb_nominal(hb_font_t *font, void *data, hb_codepoint_t unicode,
                            hb_codepoint_t *glyph, void *user)
{
    (void)font;
    (void)data;
    (void)user;
    *glyph = unicode;
    return true;
}

static hb_position_t hb_advance(hb_font_t *font, void *data, hb_codepoint_t glyph, void *user)
{
    (void)data;
    (void)glyph;
    (void)user;
    int x;
    int y;
    hb_font_get_scale(font, &x, &y);
    return x * 10;
}

static bool harfbuzz_optimizer(void)
{
    CHECK(!strcmp(hb_version_string(), "14.5.0"));
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1);
    hb_font_t *font_object = hb_font_create(face);
    hb_font_set_scale(font_object, 123, 456);
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, hb_nominal, NULL, NULL);
    hb_font_funcs_set_glyph_h_advance_func(funcs, hb_advance, NULL, NULL);
    hb_font_set_funcs(font_object, funcs, NULL, NULL);
    const char *texts[] = {"ab-cd", "ab­cd", "abcd", "a b c d"};
    for (unsigned scenario = 0; scenario < 4; ++scenario)
    {
        setup s = {0};
        backend b = {.unsafe_at = scenario == 0 ? 3 : 0};
        language l = {0};
        spacing p = {0};
        if (scenario == 2)
            l = (language){.words = {0}, .lengths = {4}, .boundaries = {2}, .count = 1};
        CHECK(prepare(&s, texts[scenario], 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 30);
        litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system()};
        q.resolve_font = hb_resolve;
        q.font_user = font_object;
        q.shape = litryn_typesetting_harfbuzz_shape;
        q.shape_user = &ctx;
        litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v));
        CHECK(scenario == 3 || (v.line_count == 2 && litryn_test_hb_trace.calls >= 4));
        CHECK(scenario == 3 ||
              (litryn_paragraph_optimizer_line_at(v.result, 0).natural_advance == 30 &&
               litryn_paragraph_optimizer_line_at(v.result, 1).natural_advance == 20));
        bool bot = false, eot = false;
        for (size_t i = 0; i < litryn_test_hb_trace.calls && i < 32; ++i)
        {
            CHECK(litryn_test_hb_trace.clusters[i] == HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
            CHECK(litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);
            bot |= (litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_BOT) != 0;
            eot |= (litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_EOT) != 0;
        }
        int x;
        int y;
        hb_font_get_scale(font_object, &x, &y);
        CHECK((scenario == 3 || (bot && eot)) && x == 123 && y == 456);
        litryn_paragraph_optimizer_destroy(r.result);
        q.spacing_policy = NULL;
        litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = NULL,
                                                          .spacing_intrinsic_user = NULL},
                  &r) == LITRYN_OK &&
              r.result);
        CHECK(scenario == 3 ? !litryn_test_hb_trace.calls : litryn_test_hb_trace.calls >= 4);
        CHECK(scenario != 3 || !r.work.materialized_edges);
        hb_font_get_scale(font_object, &x, &y);
        CHECK(x == 123 && y == 456);
        litryn_paragraph_optimizer_destroy(r.result);
        cleanup(&s);
    }
    hb_font_funcs_destroy(funcs);
    hb_font_destroy(font_object);
    hb_face_destroy(face);
    puts("PASS exact HarfBuzz 14.5.0 optimizer unsafe/authored/automatic candidate + replay smoke");
    return true;
}
#endif

/* `count` footnotes marked at these bytes of the text, their bodies its last paragraphs, one each,
 * as a flow names them (litryn_paragraph_flow.notes). The caller destroys them. */
static bool footnotes(litryn_text_notes *out, const litryn_typesetting_view *tv,
                      const size_t *marks, size_t count)
{
    const litryn_allocator system = litryn_allocator_system();
    const size_t bodies = tv->paragraph_count - count;
    *out = (litryn_text_notes){0};
    for (size_t k = 0, in = 0; k < count; ++k)
    {
        while (in + 1 < bodies &&
               litryn_typesetting_paragraph_at(tv, in + 1).logical_start <= marks[k])
            ++in;
        CHECK(litryn_text_notes_add(out, system, false, (litryn_text_note_place){in, marks[k]}) ==
              LITRYN_OK);
    }
    for (size_t k = bodies; k < tv->paragraph_count; ++k)
    {
        const size_t begins = litryn_typesetting_paragraph_at(tv, k).logical_start;
        CHECK(litryn_text_notes_add(out, system, true, (litryn_text_note_place){k, begins}) ==
              LITRYN_OK);
    }
    return !count || litryn_text_notes_finish(out) == LITRYN_OK;
}

#include "paragraph_optimizer_fast_cases.h"
#include "paragraph_optimizer_fitting_cases.h"
#include "paragraph_optimizer_outgoing_cases.h"
#include "paragraph_optimizer_prefix_identity_cases.h"
#include "paragraph_optimizer_quality_cases.h"
#include "paragraph_policy_failure_cases.h"
/* Expansion cases reuse the compact-search fixtures above. */
#include "paragraph_optimizer_expansion_cases.h"
#include "paragraph_optimizer_tracking_cases.h"

static litryn_result region_height(void *user, const litryn_line_compose_view *v, size_t line,
                                   litryn_paragraph_vertical *out)
{
    (void)user;
    *out = (litryn_paragraph_vertical){.above = 12, .below = 8};
    const litryn_line_compose_line l_at = litryn_line_compose_line_at(v, line);
    const litryn_line_compose_line *l = &l_at;
    for (size_t i = 0; i < l->display_length; ++i)
        if (*litryn_line_compose_text(v, l->display_start + i) == 'Q')
            out->above = 37; /* Deterministic tall fragment, including losing edges. */
    return LITRYN_OK;
}

/* `keep-with-next` takes any count: a one-line paragraph kept with the next one's first 12 lines
 * (of 12; 13 lines of 20 do not fit a region of 100) opens the next region, as a keep of 200 does;
 * kept with 4 it stays (LANGUAGE "\style", `keep-with-next`). */
static bool long_keep_with_next(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {.stretch = 10, .shrink = 5};
    CHECK(prepare(&s, "a\n\nb c d e f g h i j k l m", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_region regions[] = {{15, 100}, {15, 400}};
    const unsigned counts[] = {12, 200, 4};
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_paragraph_keep keeps[2] = {{.with_next = counts[k]}, {0}};
        litryn_paragraph_flow flow = {.regions = regions,
                                      .region_count = 2,
                                      .vertical = region_height,
                                      .keeps = keeps,
                                      .keep_count = 2};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 15);
        q.flow = &flow;
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v) && v.line_count == 13);
        CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).flow.region == (k < 2 ? 1u : 0u) &&
              litryn_paragraph_optimizer_line_at(v.result, 4).flow.region == (k < 2 ? 1u : 0u));
        litryn_paragraph_optimizer_destroy(r.result);
    }
    cleanup(&s);
    puts("PASS keep-with-next of any count");
    return true;
}

#ifdef LITRYN_TEST_LINE_GEOMETRY
static litryn_result native_region_height(void *user, const litryn_line_compose_view *v,
                                          size_t line, litryn_paragraph_vertical *out)
{
    (void)user;
    litryn_line_geometry_measure_request q = {.composition = v,
                                              .line = line,
                                              .strut = {.above_baseline = 5, .below_baseline = 2},
                                              .font_metrics = geometry_metrics};
    litryn_line_geometry_measurement r;
    litryn_result status = litryn_line_geometry_measure(&q, &r);
    if (status != LITRYN_OK)
        return status;
    if (r.outcome != LITRYN_LINE_GEOMETRY_READY)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    *out = (litryn_paragraph_vertical){.above = r.line.above_baseline,
                                       .below = r.line.below_baseline,
                                       .ascent = r.line.content_ascent};
    return LITRYN_OK;
}
#endif

static litryn_result refused_region_height(void *user, const litryn_line_compose_view *v,
                                           size_t line, litryn_paragraph_vertical *out)
{
    (void)v;
    (void)line;
    if (*(unsigned *)user == 0)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out = (litryn_paragraph_vertical){.above = -1};
    return LITRYN_OK;
}

#include "paragraph_optimizer_region_cases.h"
#include "paragraph_optimizer_selection_cases.h"

static bool region_state_admission(void)
{
    const litryn_paragraph_region regions[] = {{50, 80}, {30, 80}};
    const litryn_paragraph_flow flow = {
        .regions = regions, .region_count = 2, .vertical = region_height};
    const litryn_paragraph_optimizer_request q = {.flow = &flow};
    for (unsigned difference = 0; difference < 3; ++difference)
    {
        test_allocator_state memory = {0};
        litryn_optimizer_builder b = {.request = &q, .seen = SIZE_MAX}; /* No search open. */
        CHECK(litryn_vector_init(&b.states, test_allocator_make(&memory),
                                 sizeof(litryn_optimizer_state),
                                 _Alignof(litryn_optimizer_state)) == LITRYN_OK);
        litryn_optimizer_candidate c = {0};
        litryn_optimizer_state first = {
            .lines = 2, .cursor = {.region = 0, .used = 20}, .fitness = LITRYN_PARAGRAPH_DECENT};
        litryn_optimizer_state second = first;
        second.score = 1; /* Locally dearer cannot dominate or be dominated across flow state. */
        if (difference == 0)
            second.cursor.region = 1;
        if (difference == 1)
            second.cursor.used = 40;
        CHECK(litryn_optimizer_admit(&b, &c, &first) == LITRYN_OK &&
              litryn_optimizer_admit(&b, &c, &second) == LITRYN_OK);
        CHECK(c.state_count == (difference == 2 ? 1 : 2) && b.states.length == c.state_count);
        litryn_optimizer_clear_states(&b);
        litryn_vector_destroy(&b.states);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* Lines of many heights, as inline objects of many sizes give, in a flow with no region: each line
 * has the request's measure wherever it falls, so an overfull line retires its start as in a
 * uniform paragraph. The lines equal the complete traversal's, which composes several times the
 * edges. */
static litryn_result unplaced_height(void *user, const litryn_line_compose_view *v, size_t line,
                                     litryn_paragraph_vertical *out)
{
    (void)user;
    if (line >= v->line_count)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    *out = (litryn_paragraph_vertical){
        .above = (litryn_layout_unit)(8 + litryn_line_compose_line_at(v, line).logical_start % 3),
        .below = 2};
    return LITRYN_OK;
}

static bool unplaced_lines_of_many_heights(void)
{
    char text[4096];
    size_t n = 0;
    for (unsigned i = 0; i < 40; ++i)
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s ",
                              i % 3 ? "shadow" : (i % 2 ? "photograph" : "card"));
    text[n - 1] = 0;
    setup s = {0};
    backend b = {0};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_block_space space = {0};
    litryn_paragraph_flow flow = {
        .spacing = &space, .spacing_count = 1, .vertical = unplaced_height};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 400);
    q.flow = &flow;
    litryn_paragraph_optimizer_report searched, complete;
    litryn_paragraph_optimizer_view x, z;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                       &searched) == LITRYN_OK &&
          searched.result);
    CHECK(litryn_paragraph_optimizer_build_interactive(
              litryn_allocator_system(), &q,
              &(litryn_paragraph_interactive_options){.complete_traversal = true},
              &complete) == LITRYN_OK &&
          complete.result);
    CHECK(litryn_paragraph_optimizer_get(searched.result, &x) == LITRYN_OK &&
          litryn_paragraph_optimizer_get(complete.result, &z) == LITRYN_OK &&
          value_fingerprint(&x) == value_fingerprint(&z) && x.line_count >= 8);
    /* Every start open to the paragraph's end composes as many edges as the complete search. */
    CHECK(searched.work.edges * 3 < complete.work.edges);
    litryn_paragraph_optimizer_destroy(searched.result);
    litryn_paragraph_optimizer_destroy(complete.result);
    cleanup(&s);
    puts("PASS lines of many heights in a flow with no region retire their overfull starts");
    return true;
}

static bool region_boundaries(void)
{
    const char *texts[] = {"ab­", "a\n\nb"};
    for (size_t text = 0; text < 2; ++text)
    {
        setup s = {0};
        backend b = {.concat = true, .policy_kind = 1, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const litryn_paragraph_region terminal[] = {{30, 20}, {3, 20}};
        const litryn_paragraph_region paragraphs[] = {{100, 25}, {75, 45}};
        const litryn_paragraph_block_space space[] = {{0, 10}, {5, 0}};
        litryn_paragraph_flow flow = {.regions = text ? paragraphs : terminal,
                                      .region_count = 2,
                                      .spacing = text ? space : NULL,
                                      .spacing_count = text ? 2 : 0,
                                      .vertical = region_height};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &flow;
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v) && v.line_count == 2);
        /* The after-space is cut at the first region's end and the before-space dropped at the
         * second's top (LANGUAGE §7). */
        CHECK(litryn_paragraph_optimizer_line_at(v.result, 0).flow.region == 0 &&
              litryn_paragraph_optimizer_line_at(v.result, 0).flow.block_start == 0 &&
              litryn_paragraph_optimizer_line_at(v.result, 1).flow.region == 1 &&
              litryn_paragraph_optimizer_line_at(v.result, 1).flow.block_start == 0 &&
              litryn_paragraph_optimizer_line_at(v.result, 1).selected.measure == (text ? 75 : 3));
        CHECK(text || (litryn_paragraph_optimizer_line_at(v.result, 1).selected.continuation &&
                       litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow == 2));
        CHECK(differential(&q, true, false, NULL));
        litryn_paragraph_optimizer_destroy(r.result);
        flow.region_count = 0;
        CHECK(optimize(&q, &r, &v));
        for (size_t i = 0; i < v.line_count; ++i)
            CHECK(litryn_paragraph_optimizer_line_at(v.result, i).flow.region == 0 &&
                  litryn_paragraph_optimizer_line_at(v.result, i).selected.measure == 55);
        litryn_paragraph_optimizer_destroy(r.result);
        flow.region_count = 2;
        if (!text)
        {
            test_allocator_state memory = {0};
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &r) ==
                      LITRYN_OK &&
                  r.result);
            const size_t attempts = memory.attempts;
            litryn_paragraph_optimizer_destroy(r.result);
            litryn_paragraph_optimizer_report sentinel;
            memset(&sentinel, 0x5a, sizeof(sentinel));
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                r = sentinel;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &r) ==
                          LITRYN_ERROR_OUT_OF_MEMORY &&
                      !memcmp(&r, &sentinel, sizeof(r)));
                CHECK(!memory.live_count && !memory.metadata_error);
            }
            memory.fail_on_attempt = 0;
            for (unsigned bad = 0; bad < 2; ++bad)
            {
                flow.vertical = refused_region_height;
                flow.vertical_user = &bad;
                r = sentinel;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &r) ==
                      (bad ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_ERROR_OUT_OF_MEMORY));
                CHECK(!memcmp(&r, &sentinel, sizeof(r)) && !memory.live_count &&
                      !memory.metadata_error);
            }
            flow.vertical = region_height;
            flow.vertical_user = NULL;
            const litryn_paragraph_flow saved = flow;
            const litryn_paragraph_region invalid_region = {30, 0};
            const litryn_paragraph_block_space invalid_space[] = {{-1, 0}, {0, 0}};
            const litryn_paragraph_block_space extra_spaces[] = {{0, 0}, {0, 0}};
            const litryn_layout_unit width = 30;
            litryn_paragraph_reuse *reuse;
            CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
            const litryn_u64 metric_identity[] = {12};
            for (unsigned bad = 0; bad < 12; ++bad)
            {
                flow = saved;
                q.reuse = NULL;
                q.line_measure_count = 0;
                if (bad == 0)
                    flow.regions = NULL;
                if (bad == 1)
                {
                    flow.regions = &invalid_region;
                    flow.region_count = 1;
                }
                if (bad == 2)
                    flow.vertical = NULL;
                if (bad == 3 || bad == 4)
                {
                    flow.spacing = bad == 3 ? invalid_space : extra_spaces;
                    flow.spacing_count = bad == 3 ? 1 : 2;
                }
                if (bad == 5)
                {
                    q.line_measures = &width;
                    q.line_measure_count = 1;
                }
                if (bad == 6)
                    q.reuse = reuse; /* Noninteractive reuse has no admission contract. */
                if (bad >= 7)
                {
                    flow.paragraph_identity = metric_identity;
                    flow.identity_count = 1;
                    flow.identity_words = 1;
                    if (bad == 7)
                        flow.paragraph_identity = NULL;
                    if (bad == 8)
                        flow.identity_count = 2;
                    if (bad == 9)
                        flow.identity_words = 0;
                    if (bad == 10)
                        flow.identity_words = 513;
                    if (bad == 11)
                    {
                        flow.identity_count = SIZE_MAX;
                        flow.identity_words = 2;
                    }
                }
                const size_t before = memory.attempts;
                r = sentinel;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &r) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      !memcmp(&r, &sentinel, sizeof(r)) && memory.attempts == before &&
                      !memory.live_count);
            }
            litryn_paragraph_reuse_destroy(reuse);
        }
        cleanup(&s);
    }
    return true;
}

static bool mixed_height_paths(void)
{
    setup s = {0};
    backend b = {0};
    language l = {0};
    spacing p = {.stretch = 100, .shrink = 10};
    CHECK(prepare(&s, "Q a Q b c ccc", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &l));
    const litryn_paragraph_region regions[] = {{30, 45}, {70, 60}, {10, 40}};
    const litryn_paragraph_flow flow = {
        .regions = regions, .region_count = 3, .vertical = region_height};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
    q.flow = &flow;
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v));
    if (!exhaustive(&s, &q, &v))
    {
        fprintf(stderr, "region oracle same-line-count/different-height dominance\n");
        return false;
    }
    CHECK(differential(&q, true, false, NULL));
    litryn_paragraph_optimizer_destroy(r.result);
    cleanup(&s);
    return true;
}

/* Equal-measure regions: paragraph-wide breaks are selected by the uniform search
 * and placed by the exact flow search along that one path. The exhaustive flow
 * reference must agree on values, regions, block positions and measures, and the
 * placement must materialize each selected line once instead of every edge. A
 * single different measure retains exhaustive state traversal, with exact inline
 * reuse only between equal-measure single-line evaluations (none where the first
 * tolerance pass leaves one edge for each prefix). */
static bool uniform_region_flow(void)
{
    const char *texts[] = {"a bb c dd e ff g hh i jj k ll m nn o pp q rr s tt",
                           "a bb c dd e ff\n\ng hh i jj k ll m\n\nnn o pp q rr s tt u vv",
                           "a bb Q dd e ff g hh i jj Q ll m nn o pp q rr s tt"};
    for (size_t text = 0; text < 3; ++text)
    {
        for (unsigned variant = 0; variant < 3; ++variant)
        {
            setup s = {0};
            backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
            language l = {0};
            spacing p = {.stretch = 100, .shrink = 10};
            CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_LTR));
            CHECK(hyphenate(&s, &l));
            litryn_paragraph_region regions[] = {{40, 45}, {40, 45}, {40, 45}, {40, 45},
                                                 {40, 45}, {40, 45}, {40, 45}, {40, 45}};
            if (variant == 2)
                regions[3].measure = 35;
            const litryn_paragraph_block_space space[] = {{0, 7}, {4, 7}, {4, 0}};
            litryn_paragraph_keep keeps[3] = {{0}};
            keeps[0].with_next = variant == 1;
            keeps[1].minimum_before = keeps[1].minimum_after = variant == 1 ? 2 : 0;
            const size_t paragraphs = text == 1 ? 3 : 1;
            const litryn_paragraph_flow flow = {.regions = regions,
                                                .region_count = 8,
                                                .spacing = space,
                                                .spacing_count = paragraphs,
                                                .vertical = region_height,
                                                .keeps = variant == 1 ? keeps : NULL,
                                                .keep_count = variant == 1 ? paragraphs : 0};
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
            q.flow = &flow;
            litryn_paragraph_interactive_work w;
            litryn_paragraph_optimizer_report reference;
            litryn_paragraph_optimizer_view v;
            CHECK(optimize(&q, &reference, &v) && v.line_count > 3);
            CHECK(differential(&q, true, false, &w));
            litryn_paragraph_optimizer_report fast;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      litryn_allocator_system(), &q,
                      &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                              .spacing_intrinsic_user = &p},
                      &fast) == LITRYN_OK &&
                  fast.result);
            /* Keep trials recompose a moved group, so they may place lines again. */
            if (variant == 2)
            {
                CHECK(fast.work.materialized_edges <= reference.work.materialized_edges);
                CHECK(fast.work.edges == reference.work.edges &&
                      fast.work.states == reference.work.states);
                printf("flow inline reuse text=%zu edges=%zu states=%zu materializations=%zu "
                       "reference=%zu\n",
                       text, fast.work.edges, fast.work.states, fast.work.materialized_edges,
                       reference.work.materialized_edges);
            }
            else
                /* The reference retires overfull lines' starts too. */
                CHECK((variant == 1 || fast.work.materialized_edges <= 2 * v.line_count) &&
                      fast.work.materialized_edges * 3 < reference.work.materialized_edges);
            litryn_paragraph_optimizer_destroy(fast.result);
            litryn_paragraph_optimizer_destroy(reference.result);
            cleanup(&s);
        }
    }
    puts("PASS uniform-measure flow: uniform break selection, exact single-path placement, "
         "exhaustive reference equality and per-line materialization");
    return true;
}

static bool continuing_region_transitions(void)
{
    const litryn_paragraph_region regions[] = {{55, 100}, {35, 100}, {65, 100}, {45, 100}};
    const unsigned char starts[] = {3, 0, 1, 3};
    const litryn_paragraph_block_space space[] = {{0, 5}, {3, 5}, {3, 5}, {3, 5}};
    const size_t expected[][4] = {{0, 1, 2, 3}, {0, 2, 3, 4}, {0, 3, 4, 4}};
    const litryn_layout_unit starts_at[][4] = {{0, 0, 0, 0}, {0, 0, 0, 3}, {0, 3, 3, 31}};
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {.stretch = 15, .shrink = 10};
    CHECK(prepare(&s, "a\n\nb\n\nc\n\nd", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    static const unsigned char identity[] = "constant-native-height";
    q.reuse_identity = identity;
    q.reuse_identity_length = sizeof(identity);
    unsigned char transitions[4] = {0};
    litryn_paragraph_flow flow = {.regions = regions,
                                  .region_count = 4,
                                  .spacing = space,
                                  .spacing_count = 4,
                                  .vertical = region_height,
                                  .region_starts = starts,
                                  .break_before = transitions,
                                  .break_count = 4};
    const litryn_paragraph_start_region floors[] = {{1, 1}, {2, 1}, {3, 1}};
    flow.start_regions = floors;
    flow.start_region_count = 3;
    q.flow = &flow;
    for (unsigned kind = 1; kind <= 3; ++kind)
    {
        transitions[1] = transitions[2] = transitions[3] = (unsigned char)kind;
        q.reuse = NULL;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view actual;
        CHECK(optimize(&q, &cold, &actual) && actual.paragraph_count == 4 &&
              actual.line_count == 4);
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(litryn_paragraph_optimizer_line_at(actual.result, i).flow.region ==
                  expected[kind - 1][i]);
            /* Column and frame breaks start at a region's top, which drops the before-space; the
             * page break keeps it, and the virtual suffix has no top (LANGUAGE §7). */
            CHECK(litryn_paragraph_optimizer_line_at(actual.result, i).flow.block_start ==
                  starts_at[kind - 1][i]);
        }
        CHECK(differential(&q, true, false, NULL));
        q.reuse = reuse;
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                               &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                  value_fingerprint(&v) == value_fingerprint(&actual));
            for (size_t i = 0; i < 4; ++i)
            {
                CHECK(litryn_paragraph_optimizer_line_at(v.result, i).flow.region ==
                          litryn_paragraph_optimizer_line_at(actual.result, i).flow.region &&
                      litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start ==
                          litryn_paragraph_optimizer_line_at(actual.result, i).flow.block_start);
            }
            CHECK(r.reuse_hits == (warm ? 4u : kind == 1 ? 0u : 1u));
            litryn_paragraph_optimizer_destroy(r.result);
        }
        if (kind == 3)
        {
            q.reuse = NULL;
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_report probe;
            CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q,
                                                               NULL, &probe) == LITRYN_OK &&
                  probe.result);
            const size_t sites = memory.attempts;
            litryn_paragraph_optimizer_destroy(probe.result);
            CHECK(!memory.live_count && !memory.metadata_error);
            for (size_t fail = 1; fail <= sites; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                memset(&probe, 0x5a, sizeof(probe));
                const litryn_paragraph_optimizer_report sentinel = probe;
                CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q,
                                                                   NULL, &probe) ==
                      LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memcmp(&probe, &sentinel, sizeof(probe)) && !memory.live_count &&
                      !memory.metadata_error);
            }
        }
        litryn_paragraph_optimizer_destroy(cold.result);
    }
    litryn_paragraph_reuse_destroy(reuse);
    cleanup(&s);
    return true;
}

/* The k-th footnote area of a result; its region past every one for none. */
static litryn_note_area_place area_at(const litryn_paragraph_optimizer_view *v, size_t k)
{
    litryn_note_area_place area = {.region = SIZE_MAX};
    (void)litryn_note_area_nth(v->areas, k, &area);
    return area;
}

/* Lines and paragraph floors equal in two views of one text. */
static bool same_lines(const litryn_paragraph_optimizer_view *x,
                       const litryn_paragraph_optimizer_view *y)
{
    CHECK(x->line_count == y->line_count && x->paragraph_count == y->paragraph_count);
    for (size_t i = 0; i < x->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line read_a =
            litryn_paragraph_optimizer_line_at(x->result, i);
        const litryn_paragraph_optimizer_line *a = &read_a;
        const litryn_paragraph_optimizer_line read_z =
            litryn_paragraph_optimizer_line_at(y->result, i);
        const litryn_paragraph_optimizer_line *z = &read_z;
        CHECK(a->flow.region == z->flow.region && a->flow.block_start == z->flow.block_start &&
              a->flow.above == z->flow.above && a->flow.below == z->flow.below &&
              a->flow.lane == z->flow.lane && a->flow.area == z->flow.area &&
              a->flow.left == z->flow.left && a->flow.right == z->flow.right &&
              a->selected.logical_start == z->selected.logical_start &&
              a->selected.consumed_boundary == z->selected.consumed_boundary &&
              a->selected.measure == z->selected.measure);
    }
    litryn_paragraph_line_reader reader = {.result = x->result};
    for (size_t i = 0; i < x->paragraph_count; ++i)
    {
        const litryn_paragraph_optimizer_paragraph a =
            litryn_paragraph_optimizer_paragraph_at(x->result, i);
        const litryn_paragraph_optimizer_paragraph z =
            litryn_paragraph_optimizer_paragraph_at(y->result, i);
        CHECK(a.first_line == z.first_line && a.line_count == z.line_count &&
              a.start_region_floor == z.start_region_floor);
        const litryn_paragraph_selection *read = litryn_paragraph_selection_read(&reader, i);
        CHECK(read->start_region_floor == a.start_region_floor &&
              read->floor_reason == a.floor_reason && read->floor_cause == a.floor_cause);
        CHECK(a.floor_reason == z.floor_reason &&
              (!a.floor_reason || a.floor_cause == z.floor_cause));
    }
    return true;
}

/* So are the frames that balanced. A flow whose columns are cut by hand to where a frame's balance
 * sets the same lines and names none. */
static bool same_placement(const litryn_paragraph_optimizer_view *x,
                           const litryn_paragraph_optimizer_view *y)
{
    CHECK(x->balance.first_region == y->balance.first_region &&
          x->balance.region_count == y->balance.region_count &&
          x->balance.extent == y->balance.extent);
    return same_lines(x, y);
}

/* `column-balance` (LANGUAGE §5): the frame holding the last line, its columns cut to the
 * least extent at which the ordinary flow keeps every line in it and moves none before it. Each
 * case states the extent; the oracle composes again, cold and without balancing, at every extent
 * from 1 to the frame's own with the frame's columns fixed there: the least one keeping the text
 * in the frame and every earlier line in place is the balanced one, and its lines, positions and
 * floors are the balanced ones. Exact and interactive builds and plan reuse agree. */
static bool column_balance(void)
{
    static const struct
    {
        const char *name, *text;
        litryn_paragraph_region regions[3];
        size_t region_count;
        unsigned char balance[3];
        unsigned char transitions[16];
        litryn_layout_unit before, after, kept;
        unsigned char widows, orphans, keep_next; /* keep_next: paragraph + 1, zero none. */
        unsigned char cap;                        /* Drop cap paragraph + 1, zero none. */
        size_t first, count;                      /* The balanced frame, count zero none. */
        litryn_layout_unit extent;
    } cases[] = {
        {"two columns",
         "a\n\nb\n\nc\n\nd\n\ne\n\nf\n\ng",
         {{55, 100}, {55, 100}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         2,
         80},
        {"three columns",
         "a\n\nb\n\nc\n\nd\n\ne\n\nf\n\ng",
         {{55, 100}, {55, 100}, {55, 100}},
         3,
         {3, 1, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         3,
         60},
        {"after a frame that does not balance",
         "a\n\nb\n\nc\n\nd\n\ne\n\nf\n\ng\n\nh\n\ni",
         {{55, 60}, {55, 100}, {55, 100}},
         3,
         {0, 3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         1,
         2,
         60},
        {"a paragraph entering the frame",
         "a\n\nb\\newline()c\\newline()d\\newline()e\n\nf\n\ng",
         {{55, 40}, {55, 100}, {55, 100}},
         3,
         {0, 3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         1,
         2,
         60},
        {"tall lines",
         "a\n\nQ\n\nb\n\nc\n\nQ\n\nd",
         {{55, 120}, {55, 120}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         2,
         85},
        {"orphans and widows",
         "a\n\nb\n\nc\\newline()d\\newline()e\\newline()f",
         {{55, 100}, {55, 100}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         2,
         2,
         0,
         0,
         0,
         2,
         80},
        {"no keeps",
         "a\n\nb\n\nc\\newline()d\\newline()e\\newline()f",
         {{55, 100}, {55, 100}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         2,
         60},
        {"keep with next",
         "a\n\nb\n\nH\n\nc\n\nd\n\ne",
         {{55, 100}, {55, 100}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         3,
         0,
         0,
         2,
         80},
        {"a heading that goes to the second column",
         "a\n\nb\n\nH\n\nc\n\nd",
         {{55, 100}, {55, 100}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         3,
         0,
         0,
         2,
         60},
        {"a heading that goes to the second column of the second frame",
         "a\n\nb\n\nc\n\nd\n\nH\n\ne\n\nf",
         {{55, 40}, {55, 100}, {55, 100}},
         3,
         {0, 3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         5,
         0,
         1,
         2,
         60},
        {"a drop cap that only the frame's own height holds",
         "a\n\nb",
         {{55, 60}, {55, 60}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         1,
         0,
         0,
         0},
        {"a column break",
         "a\n\nb\n\nc\n\nd\n\ne",
         {{55, 100}, {55, 100}},
         2,
         {3, 1},
         {0, 0, 1, 0, 0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         2,
         60},
        {"spacing, a kept inset, cut at a column's end",
         "a\n\nb\n\nc\n\nd\n\ne",
         {{55, 100}, {55, 100}},
         2,
         {3, 1},
         {0},
         7,
         5,
         2,
         0,
         0,
         0,
         0,
         0,
         2,
         86},
        {"a short paragraph's drop cap",
         "a\n\nb\n\nc\n\nd",
         {{55, 100}, {55, 100}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         2,
         0,
         2,
         80},
        {"one column", "a\n\nb\n\nc", {{55, 100}}, 1, {3}, {0}, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {"overset",
         "a\n\nb\n\nc\n\nd\n\ne",
         {{55, 40}, {55, 40}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0},
        {"the last line in a frame that does not balance",
         "a\n\nb\n\nc\n\nd\n\ne\n\nf\n\ng",
         {{55, 60}, {55, 60}, {55, 100}},
         3,
         {3, 1, 0},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0},
        {"a full frame",
         "a\n\nb\n\nc\n\nd",
         {{55, 40}, {55, 40}},
         2,
         {3, 1},
         {0},
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         0},
    };

    static const unsigned char identity[] = "constant-native-height";
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, cases[k].text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const size_t paragraphs = s.tv.paragraph_count;
        CHECK(paragraphs <= 16);
        litryn_paragraph_block_space space[16];
        litryn_layout_unit kept[16];
        litryn_paragraph_keep keeps[16];
        unsigned char cap_lines[16] = {0};
        litryn_layout_unit cap_widths[16], cap_pitches[16];
        size_t cap_ends[16];
        for (size_t i = 0; i < paragraphs; ++i)
        {
            space[i] = (litryn_paragraph_block_space){cases[k].before, cases[k].after};
            kept[i] = cases[k].kept;
            keeps[i] = (litryn_paragraph_keep){.minimum_before = cases[k].orphans,
                                               .minimum_after = cases[k].widows,
                                               .with_next = cases[k].keep_next == i + 1};
            cap_widths[i] = cap_pitches[i] = 20;
            cap_ends[i] = 1;
        }
        /* Three lines deep, on a one-line paragraph: two missing lines below it. */
        if (cases[k].cap)
            cap_lines[cases[k].cap - 1] = 3;
        const unsigned char starts[3] = {3, 0, 1};
        const bool keeping =
            cases[k].widows || cases[k].orphans || cases[k].keep_next || cases[k].cap;
        const bool spaced = cases[k].before || cases[k].after;
        bool broken = false;
        for (size_t i = 0; i < paragraphs; ++i)
            broken |= cases[k].transitions[i] != 0;
        litryn_paragraph_flow flow = {.regions = cases[k].regions,
                                      .region_count = cases[k].region_count,
                                      .spacing = spaced ? space : NULL,
                                      .spacing_count = spaced ? paragraphs : 0,
                                      .kept_before = cases[k].kept ? kept : NULL,
                                      .vertical = region_height,
                                      .region_starts = broken ? starts : NULL,
                                      .break_before = broken ? cases[k].transitions : NULL,
                                      .break_count = broken ? paragraphs : 0,
                                      .keeps = keeping ? keeps : NULL,
                                      .keep_count = keeping ? paragraphs : 0,
                                      .cap_lines = cases[k].cap ? cap_lines : NULL,
                                      .cap_widths = cases[k].cap ? cap_widths : NULL,
                                      .cap_pitches = cases[k].cap ? cap_pitches : NULL,
                                      .cap_ends = cases[k].cap ? cap_ends : NULL,
                                      .cap_count = cases[k].cap ? paragraphs : 0};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &flow;
        litryn_paragraph_optimizer_report plain_report;
        litryn_paragraph_optimizer_view plain;
        CHECK(optimize(&q, &plain_report, &plain) && !plain.balance.region_count);
        flow.balance = cases[k].balance;
        litryn_paragraph_optimizer_report balanced_report;
        litryn_paragraph_optimizer_view balanced;
        CHECK(optimize(&q, &balanced_report, &balanced));
        if (balanced.balance.region_count != cases[k].count ||
            balanced.balance.extent != cases[k].extent)
            fprintf(stderr, "column balance %s: %zu columns from %zu at %lld after %zu trials\n",
                    cases[k].name, balanced.balance.region_count, balanced.balance.first_region,
                    (long long)balanced.balance.extent, balanced_report.balance_trials);
        printf("column balance %s: %lld after %zu trials\n", cases[k].name,
               (long long)balanced.balance.extent, balanced_report.balance_trials);
        CHECK(balanced.balance.region_count == cases[k].count &&
              balanced.balance.extent == cases[k].extent &&
              (!cases[k].count || balanced.balance.first_region == cases[k].first));
        /* Balancing is a placement: the same lines, composed alike; no search work. */
        CHECK(balanced.line_count == plain.line_count &&
              balanced_report.work.edges == plain_report.work.edges &&
              balanced_report.work.states == plain_report.work.states &&
              balanced_report.work.materialized_edges == plain_report.work.materialized_edges);
        if (!cases[k].count)
        {
            CHECK(same_placement(&balanced, &plain));
        }
        else
        {
            const size_t first = cases[k].first, end = first + cases[k].count;
            size_t first_line = plain.line_count;
            while (first_line > 0 &&
                   litryn_paragraph_optimizer_line_at(plain.result, first_line - 1).flow.region >=
                       first)
                --first_line;
            /* Fewer than one trial per line and column without keeps or spacing. */
            CHECK(keeping || spaced ||
                  balanced_report.balance_trials <=
                      cases[k].count * (plain.line_count - first_line));
            CHECK(litryn_paragraph_optimizer_line_at(balanced.result, plain.line_count - 1)
                      .flow.region < end);
            litryn_layout_unit least = 0;
            for (litryn_layout_unit extent = 1; extent <= cases[k].regions[first].extent; ++extent)
            {
                litryn_paragraph_region fixed[3];
                for (size_t i = 0; i < cases[k].region_count; ++i)
                {
                    fixed[i] = cases[k].regions[i];
                    if (i >= first && i < end)
                        fixed[i].extent = extent;
                }
                litryn_paragraph_flow oracle = flow;
                oracle.regions = fixed;
                oracle.balance = NULL;
                litryn_paragraph_optimizer_request o = q;
                o.flow = &oracle;
                litryn_paragraph_optimizer_report report;
                if (litryn_paragraph_optimizer_build(litryn_allocator_system(), &o, &report) !=
                        LITRYN_OK ||
                    !report.result)
                    continue;
                litryn_paragraph_optimizer_view v;
                CHECK(litryn_paragraph_optimizer_get(report.result, &v) == LITRYN_OK);
                bool inside = v.line_count == plain.line_count;
                for (size_t i = 0; inside && i < v.line_count; ++i)
                {
                    const litryn_paragraph_flow_line read_at =
                        litryn_paragraph_optimizer_line_at(v.result, i).flow;
                    const litryn_paragraph_flow_line *at = &read_at;
                    const litryn_paragraph_flow_line read_was =
                        litryn_paragraph_optimizer_line_at(plain.result, i).flow;
                    const litryn_paragraph_flow_line *was = &read_was;
                    inside = i < first_line
                                 ? at->region == was->region && at->block_start == was->block_start
                                 : at->region >= first && at->region < end &&
                                       at->block_start + at->above + at->below <= extent &&
                                       litryn_paragraph_optimizer_line_at(v.result, i)
                                               .selected.consumed_boundary ==
                                           litryn_paragraph_optimizer_line_at(plain.result, i)
                                               .selected.consumed_boundary;
                }
                if (inside)
                {
                    least = extent;
                    CHECK(same_lines(&v, &balanced));
                }
                litryn_paragraph_optimizer_destroy(report.result);
                if (inside)
                    break;
            }
            CHECK(least == cases[k].extent);
        }
        CHECK(differential(&q, true, false, NULL));
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                               &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                  same_placement(&v, &balanced) &&
                  v.balance.region_count == balanced.balance.region_count &&
                  v.balance.extent == balanced.balance.extent);
            CHECK(!warm || r.reuse_hits == paragraphs);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        q.reuse = NULL;
        if (k == 9)
        {
            /* Every allocation failure, balancing's included, leaves nothing behind. */
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_report probe;
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                      LITRYN_OK &&
                  probe.result);
            const size_t sites = memory.attempts;
            litryn_paragraph_optimizer_destroy(probe.result);
            for (size_t fail = 1; fail <= sites; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                memset(&probe, 0x5a, sizeof(probe));
                const litryn_paragraph_optimizer_report sentinel = probe;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                      LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memcmp(&probe, &sentinel, sizeof(probe)) && !memory.live_count &&
                      !memory.metadata_error);
            }
            /* A balance byte other than a column (1) or a frame's first column (3) refuses. */
            const unsigned char invalid[2][2] = {{2, 1}, {3, 5}};
            for (size_t i = 0; i < 2; ++i)
            {
                flow.balance = invalid[i];
                litryn_paragraph_optimizer_report refused = {0};
                CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &refused) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      !refused.result);
            }
        }
        litryn_paragraph_reuse_destroy(reuse);
        litryn_paragraph_optimizer_destroy(balanced_report.result);
        litryn_paragraph_optimizer_destroy(plain_report.result);
        cleanup(&s);
    }
    puts("PASS column balance: the least extent keeping the last frame's lines, equal to "
         "composing at every fixed extent; keeps, spacing and caps; reuse equals cold");
    return true;
}

/* A keep group set again for a widow's cut (LANGUAGE §6) is placed again; in uniform flow its
 * paragraphs' breaks, which read none of the placement, are its first search's
 * (PARAGRAPH_OPTIMIZATION "Free breaks kept"): the interactive build searches each paragraph
 * once, and with reuse_verify searches again, finding the same breaks; both place as the exact
 * build does. */
static bool keep_groups_keep_their_breaks(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {0};
    /* Five lines, four in the first column: the last alone below would be a widow. */
    CHECK(prepare(&s, "a\n\nb\\newline()c\\newline()d\\newline()e", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &l));
    CHECK(s.tv.paragraph_count == 2);
    litryn_paragraph_keep keeps[2] = {{0}, {.minimum_after = 2}};
    litryn_paragraph_region regions[2] = {{55, 80}, {55, 200}};
    litryn_paragraph_flow flow = {.regions = regions,
                                  .region_count = 2,
                                  .vertical = region_height,
                                  .keeps = keeps,
                                  .keep_count = 2};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
    q.flow = &flow;
    litryn_paragraph_optimizer_report kept;
    litryn_paragraph_optimizer_report verified;
    const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p};
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &kept) ==
              LITRYN_OK &&
          kept.result);
    q.reuse_verify = true;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                       &verified) == LITRYN_OK &&
          verified.result);
    litryn_paragraph_optimizer_view x;
    litryn_paragraph_optimizer_view y;
    CHECK(litryn_paragraph_optimizer_get(kept.result, &x) == LITRYN_OK &&
          litryn_paragraph_optimizer_get(verified.result, &y) == LITRYN_OK &&
          same_placement(&x, &y));
    CHECK(x.line_count == 5 && litryn_paragraph_optimizer_line_at(x.result, 3).flow.region == 1 &&
          litryn_paragraph_optimizer_line_at(x.result, 4).flow.region == 1);
    q.reuse_verify = false;
    CHECK(differential(&q, true, false, NULL)); /* As the exact build places them. */
    CHECK(kept.work.widow_cuts == 1 && kept.work.free_breaks_kept == 1 &&
          verified.work.widow_cuts == 1 && verified.work.free_breaks_kept == 0 &&
          kept.work.edges < verified.work.edges);
    litryn_paragraph_optimizer_destroy(kept.result);
    litryn_paragraph_optimizer_destroy(verified.result);
    cleanup(&s);
    puts("PASS a keep group set again for a widow takes its paragraphs' uniform breaks from its "
         "first placement, as a search again finds them");
    return true;
}

/* The least height whose `lanes` lanes, each taking lines while they fit, hold heights[0, count):
 * every height from 1 up, tried in turn. */
static litryn_layout_unit brute_band(const litryn_layout_unit *heights, size_t count,
                                     unsigned lanes)
{
    for (litryn_layout_unit band = 1;; ++band)
    {
        unsigned used = 1;
        litryn_layout_unit lane = 0;
        bool fits = true;
        for (size_t i = 0; i < count && fits; ++i)
        {
            fits = heights[i] <= band;
            if (lane + heights[i] > band)
            {
                ++used;
                lane = 0;
            }
            lane += heights[i];
        }
        if (fits && used <= lanes)
            return band;
    }
}

/* A split paragraph's lines in one region from `top`: each lane takes lines while their heights
 * fit in `band`, from the first; every line is in its lane at its place. */
static bool lanes_hold(const litryn_paragraph_optimizer_result *result, size_t first, size_t end,
                       litryn_layout_unit top, litryn_layout_unit band)
{
    size_t lane = 0;
    litryn_layout_unit used = 0;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_paragraph_flow_line l = litryn_paragraph_optimizer_line_at(result, i).flow;
        const litryn_layout_unit height = l.above + l.below;
        if (used + height > band)
        {
            ++lane;
            used = 0;
        }
        CHECK(l.lane == lane && l.block_start == top + used &&
              l.region == litryn_paragraph_optimizer_line_at(result, first).flow.region);
        used += height;
    }
    return true;
}

/* `split: n` (LANGUAGE §4): a paragraph's lines in n lanes of one measure, side by side in its
 * column, filled in order to the least height holding them; past the column's end they fill the
 * lanes to it and go on at the next column's top. Each case states the split paragraph's regions
 * and bands; the oracle tries every height for the least band (brute force), checks each lane
 * takes lines while they fit, and that the next paragraph starts below the band. Exact and
 * interactive builds, the complete traversal and plan reuse agree; invalid lanes refuse. */
static bool split_lanes(void)
{
    static const struct
    {
        const char *name, *text;
        litryn_paragraph_region regions[3];
        size_t region_count;
        unsigned char lanes;
        unsigned char widows; /* On the split paragraph. */
        litryn_layout_unit before, after;
        unsigned char balance[3];
        size_t parts;                  /* Regions the split paragraph's lines stand in. */
        litryn_layout_unit band_top;   /* Where its first band starts. */
        litryn_layout_unit next_start; /* The next paragraph's first line, in its region. */
    } cases[] = {
        {"two lanes",
         "a\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\n\ng",
         {{55, 200}},
         1,
         2,
         0,
         0,
         0,
         {0},
         1,
         20,
         80},
        {"three lanes",
         "a\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\n\ng",
         {{55, 200}},
         1,
         3,
         0,
         0,
         0,
         {0},
         1,
         20,
         60},
        {"a tall line",
         "a\n\nb\\newline()Q\\newline()d\\newline()e\\newline()f\\newline()g\n\nh",
         {{55, 200}},
         1,
         2,
         0,
         0,
         0,
         {0},
         1,
         20,
         100},
        {"past the column's end",
         "a\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\n\ng",
         {{55, 70}, {55, 200}},
         2,
         2,
         0,
         0,
         0,
         {0},
         2,
         20,
         20},
        {"widows move it",
         "a\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\n\ng",
         {{55, 70}, {55, 200}},
         2,
         2,
         2,
         0,
         0,
         {0},
         1,
         0,
         60},
        {"spacing",
         "a\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\n\ng",
         {{55, 200}},
         1,
         2,
         0,
         7,
         5,
         {0},
         1,
         32,
         104},
        {"three columns' worth",
         "a\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\\newline()"
         "g\\newline()h\\newline()i\\newline()j\\newline()k\\newline()l\\newline()m\n\nn",
         {{55, 50}, {55, 50}, {55, 200}},
         3,
         2,
         0,
         0,
         0,
         {0},
         3,
         20,
         60},
        {"a balanced frame",
         "a\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\\newline()"
         "g\\newline()h\\newline()i\n\nj",
         {{55, 200}, {55, 200}},
         2,
         2,
         0,
         0,
         0,
         {3, 1},
         1,
         20,
         100},
        {"a balanced frame after a tall line",
         "a\\newline()Q\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\\newline()"
         "g\\newline()h\\newline()i\n\nj",
         {{55, 200}, {55, 200}},
         2,
         2,
         0,
         0,
         0,
         {3, 1},
         1,
         65,
         145},
        /* Columns a unit apart, as one authored width can materialize: the indexed route, the
         * lanes' measure the same in both. */
        {"columns a unit apart",
         "a\n\nb\\newline()c\\newline()d\\newline()e\\newline()f\n\ng",
         {{55, 70}, {56, 200}},
         2,
         2,
         0,
         0,
         0,
         {0},
         2,
         20,
         20},
        /* Words broken at the lane's measure, not the column's: every route. */
        {"words in lanes", "a\n\nb c d e f\n\ng", {{55, 200}}, 1, 2, 0, 0, 0, {0}, 1, 20, 80},
    };

    static const unsigned char identity[] = "constant-native-height";
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, cases[k].text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const size_t paragraphs = s.tv.paragraph_count;
        CHECK(paragraphs == 3);
        const litryn_paragraph_block_space space[3] = {{cases[k].before, cases[k].after},
                                                       {cases[k].before, cases[k].after},
                                                       {cases[k].before, cases[k].after}};
        const litryn_paragraph_keep keeps[3] = {{0}, {.minimum_after = cases[k].widows}, {0}};
        const unsigned lanes[3] = {0, cases[k].lanes, 0};
        const litryn_layout_unit measures[3] = {0, 20, 0};
        const bool spaced = cases[k].before || cases[k].after;
        litryn_paragraph_flow flow = {.regions = cases[k].regions,
                                      .region_count = cases[k].region_count,
                                      .spacing = spaced ? space : NULL,
                                      .spacing_count = spaced ? paragraphs : 0,
                                      .vertical = region_height,
                                      .keeps = cases[k].widows ? keeps : NULL,
                                      .keep_count = cases[k].widows ? paragraphs : 0,
                                      .split_lanes = lanes,
                                      .split_measures = measures,
                                      .split_count = paragraphs};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &flow;
        litryn_paragraph_optimizer_report plain_report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &plain_report, &v));
        const size_t first = litryn_paragraph_optimizer_paragraph_at(v.result, 1).first_line,
                     end = first + litryn_paragraph_optimizer_paragraph_at(v.result, 1).line_count;
        /* Its lines have the lane's measure; the others the column's. */
        for (size_t i = 0; i < v.line_count; ++i)
            CHECK(litryn_paragraph_optimizer_line_at(v.result, i).selected.measure ==
                  (i >= first && i < end
                       ? 20
                       : cases[k]
                             .regions[litryn_paragraph_optimizer_line_at(v.result, i).flow.region <
                                              cases[k].region_count
                                          ? litryn_paragraph_optimizer_line_at(v.result, i)
                                                .flow.region
                                          : cases[k].region_count - 1]
                             .measure));
        for (size_t i = first; i < end; ++i)
            CHECK(!litryn_paragraph_optimizer_line_at(v.result, i).overflow);
        CHECK(litryn_paragraph_optimizer_line_at(v.result, first).flow.block_start ==
              cases[k].band_top);
        size_t parts = 0;
        for (size_t at = first; at < end;)
        {
            size_t next = at;
            litryn_layout_unit heights[16];
            while (next < end && litryn_paragraph_optimizer_line_at(v.result, next).flow.region ==
                                     litryn_paragraph_optimizer_line_at(v.result, at).flow.region)
            {
                heights[next - at] = litryn_paragraph_optimizer_line_at(v.result, next).flow.above +
                                     litryn_paragraph_optimizer_line_at(v.result, next).flow.below;
                ++next;
            }
            const size_t region = litryn_paragraph_optimizer_line_at(v.result, at).flow.region;
            const litryn_layout_unit top =
                litryn_paragraph_optimizer_line_at(v.result, at).flow.block_start;
            ++parts;
            if (next == end)
            {
                /* Its last part: the least band, then the next paragraph below it. */
                const litryn_layout_unit band = brute_band(heights, next - at, cases[k].lanes);
                CHECK(lanes_hold(v.result, at, next, top, band));
                litryn_layout_unit bottom = 0;
                for (size_t i = at; i < next; ++i)
                {
                    const litryn_layout_unit e =
                        litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start +
                        litryn_paragraph_optimizer_line_at(v.result, i).flow.above +
                        litryn_paragraph_optimizer_line_at(v.result, i).flow.below;
                    bottom = e > bottom ? e : bottom;
                }
                CHECK(bottom == top + band);
                CHECK(litryn_paragraph_optimizer_line_at(v.result, end).flow.region == region &&
                      litryn_paragraph_optimizer_line_at(v.result, end).flow.block_start ==
                          top + band + cases[k].after + cases[k].before);
            }
            else
            {
                /* Not the last: the lanes run to the region's end, and the next line, the last
                 * lane's next, does not fit there. */
                const litryn_layout_unit band = cases[k].regions[region].extent - top;
                CHECK(lanes_hold(v.result, at, next, top, band));
                CHECK(litryn_paragraph_optimizer_line_at(v.result, next - 1).flow.lane ==
                          cases[k].lanes - 1u &&
                      brute_band(heights, next - at, cases[k].lanes) <= band);
                CHECK(litryn_paragraph_optimizer_line_at(v.result, next).flow.region ==
                          region + 1 &&
                      litryn_paragraph_optimizer_line_at(v.result, next).flow.block_start == 0);
            }
            at = next;
        }
        CHECK(parts == cases[k].parts &&
              litryn_paragraph_optimizer_line_at(v.result, end).flow.block_start ==
                  cases[k].next_start);
        CHECK(differential(&q, true, false, NULL));
        if (cases[k].balance[0])
        {
            /* Balanced with the split paragraph in it: the least extent at which composing with
             * the frame's columns fixed there keeps every line in the frame, tried from 1. */
            flow.balance = cases[k].balance;
            litryn_paragraph_optimizer_report balanced_report;
            litryn_paragraph_optimizer_view balanced;
            CHECK(optimize(&q, &balanced_report, &balanced) && balanced.balance.region_count == 2);
            litryn_layout_unit least = 0;
            for (litryn_layout_unit extent = 1; extent <= 200 && !least; ++extent)
            {
                const litryn_paragraph_region fixed[2] = {{55, extent}, {55, extent}};
                litryn_paragraph_flow oracle = flow;
                oracle.regions = fixed;
                oracle.balance = NULL;
                litryn_paragraph_optimizer_request o = q;
                o.flow = &oracle;
                litryn_paragraph_optimizer_report report;
                litryn_paragraph_optimizer_view w;
                CHECK(optimize(&o, &report, &w));
                if (litryn_paragraph_optimizer_line_at(w.result, w.line_count - 1).flow.region < 2)
                {
                    least = extent;
                    CHECK(same_lines(&w, &balanced));
                }
                litryn_paragraph_optimizer_destroy(report.result);
            }
            printf("split balanced %s: %lld after %zu trials\n", cases[k].name,
                   (long long)balanced.balance.extent, balanced_report.balance_trials);
            CHECK(least == balanced.balance.extent && least == (k == 7 ? 60 : 85) &&
                  balanced_report.balance_trials == (k == 7 ? 1u : 2u));
            CHECK(differential(&q, true, false, NULL));
            litryn_paragraph_optimizer_destroy(balanced_report.result);
        }
        litryn_paragraph_optimizer_report cold_report;
        litryn_paragraph_optimizer_view cold;
        CHECK(optimize(&q, &cold_report, &cold));
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view w;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                               &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &w) == LITRYN_OK &&
                  same_placement(&w, &cold));
            CHECK(!warm || r.reuse_hits == paragraphs);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        /* The complete traversal places the same lines. */
        litryn_paragraph_optimizer_report complete;
        litryn_paragraph_optimizer_view z;
        q.reuse = NULL;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.complete_traversal = true},
                  &complete) == LITRYN_OK &&
              complete.result);
        CHECK(litryn_paragraph_optimizer_get(complete.result, &z) == LITRYN_OK &&
              same_placement(&z, &cold));
        litryn_paragraph_optimizer_destroy(complete.result);
        if (k == 0)
        {
            /* One lane, a lane of no measure, or lanes with a drop cap. */
            unsigned invalid[3] = {0, 1, 0};
            litryn_layout_unit nothing[3] = {0, 0, 0};
            unsigned char cap_lines[3] = {0, 2, 0};
            const litryn_layout_unit cap_widths[3] = {10, 10, 10}, cap_pitches[3] = {20, 20, 20};
            const size_t cap_ends[3] = {0, 1, 0};
            for (unsigned c = 0; c < 3; ++c)
            {
                litryn_paragraph_flow bad = flow;
                invalid[1] = c == 0 ? 1 : 2;
                bad.split_lanes = invalid;
                bad.split_measures = c == 1 ? nothing : measures;
                if (c == 2)
                {
                    bad.cap_lines = cap_lines;
                    bad.cap_widths = cap_widths;
                    bad.cap_pitches = cap_pitches;
                    bad.cap_ends = cap_ends;
                    bad.cap_count = paragraphs;
                }
                litryn_paragraph_optimizer_request o = q;
                o.flow = &bad;
                litryn_paragraph_optimizer_report refused = {0};
                CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &o, &refused) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      !refused.result);
            }
            /* Every allocation failure leaves nothing behind. */
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_report probe;
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                      LITRYN_OK &&
                  probe.result);
            const size_t sites = memory.attempts;
            litryn_paragraph_optimizer_destroy(probe.result);
            for (size_t fail = 1; fail <= sites; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                      LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memory.live_count && !memory.metadata_error);
            }
        }
        litryn_paragraph_reuse_destroy(reuse);
        litryn_paragraph_optimizer_destroy(cold_report.result);
        litryn_paragraph_optimizer_destroy(plain_report.result);
        cleanup(&s);
    }
    puts("PASS split lanes: the least band by brute force, lanes filled in order, past a column's "
         "end into the next, widows, spacing and a balanced frame; reuse equals cold");
    return true;
}

/* Footnotes (LANGUAGE §8; litryn_paragraph_flow.notes) below text without keeps, each note a
 * body paragraph of its own, every line forced by \newline and 20 high, the gap above an area 5:
 * in which region each line stands. */
static bool footnote_areas(void)
{
    static const struct
    {
        const char *name, *text;
        litryn_layout_unit extents[4];
        size_t regions;
        size_t marks[4]; /* The text line holding each note's mark. */
        size_t notes;
        const char *stands; /* Each line's region, the text's and then each note's; -: overset. */
        size_t areas;
        size_t cap;                 /* The note (from one) whose body has a drop cap, or 0. */
        unsigned depth;             /* Its lines. */
        litryn_paragraph_keep keep; /* Every note's. */
    } cases[] = {
        {"a note at its line's foot",
         "a\\newline()b\\newline()c\n\nn",
         {200},
         1,
         {1},
         1,
         "000 0",
         1,
         0,
         0,
         {0}},
        {"a note split into the next region",
         "a\\newline()b\\newline()c\\newline()d\n\nn\\newline()n\\newline()n\\newline()n\\newline()"
         "n\\newline()n",
         {100, 100, 100},
         3,
         {0},
         1,
         "0122 000111",
         2,
         0,
         0,
         {0}},
        {"the referencing line moves on",
         "a\\newline()b\\newline()c\n\nn\\newline()n",
         {60, 60, 60},
         3,
         {1},
         1,
         "012 12",
         2,
         0,
         0,
         {0}},
        {"a line waits for a carry",
         "a\\newline()b\n\nn\\newline()n\\newline()n\\newline()n\\newline()n\n\nm",
         {60, 60, 60, 60},
         4,
         {0, 1},
         2,
         "03 01122 3",
         4,
         0,
         0,
         {0}},
        /* The area stays, the text was placed above it; its line follows the text's. */
        {"overset text places no note line",
         "a\\newline()b\\newline()c\\newline()d\n\nn",
         {60},
         1,
         {0},
         1,
         "0--- -",
         1,
         0,
         0,
         {0}},
        {"a carry goes on past the text",
         "a\n\nn\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()"
         "n",
         {100, 100, 100},
         3,
         {0},
         1,
         "0 00011112",
         3,
         0,
         0,
         {0}},
        {"two notes on one line",
         "a\\newline()b\n\nn\\newline()n\n\nm\\newline()m",
         {100, 100},
         2,
         {0, 0},
         2,
         "01 00 01",
         2,
         0,
         0,
         {0}},
        {"a carry past the last region is overset",
         "a\n\nn\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n",
         {60, 60},
         2,
         {0},
         1,
         "0 011---",
         2,
         0,
         0,
         {0}},
        /* Its first line alone would fit below b; its cap's two do not, so b moves on. */
        {"a drop cap's lines move on together",
         "a\\newline()b\\newline()c\n\nn\\newline()n\\newline()n",
         {70, 70, 70},
         3,
         {1},
         1,
         "012 112",
         2,
         1,
         2,
         {0}},
        /* A body of one line under a cap three lines deep stands as deep as three. */
        {"a body shorter than its drop cap",
         "a\\newline()b\n\nn\n\nm",
         {100, 100},
         2,
         {0, 1},
         2,
         "01 0 1",
         2,
         1,
         3,
         {0}},
        /* Two of its three lines would fit below g, so g moves on with it whole. */
        {"a short note stays whole",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\\newline()g\\newline()h\n\n"
         "n\\newline()n\\newline()n",
         {200, 200},
         2,
         {6},
         1,
         "00000011 111",
         1,
         0,
         0,
         {.minimum_before = 2, .minimum_after = 2}},
        /* Five of its six lines would fit; the last would stand alone, so four do. */
        {"a note parts with two lines on each side",
         "a\\newline()b\\newline()c\\newline()d\n\n"
         "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n",
         {200, 200},
         2,
         {3},
         1,
         "0000 000011",
         2,
         0,
         0,
         {.minimum_before = 2, .minimum_after = 2}},
        {"a note kept together",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\n\n"
         "n\\newline()n\\newline()n\\newline()n",
         {240, 240},
         2,
         {5},
         1,
         "000000 0000",
         1,
         0,
         0,
         {.together = true}},
        /* No region holds a line and the whole note, nor twice what they ask for. */
        {"a note's keeps give way in a short region",
         "a\\newline()b\\newline()c\n\nn\\newline()n\\newline()n",
         {60, 60, 60, 60},
         4,
         {1},
         1,
         "013 122",
         2,
         0,
         0,
         {.minimum_before = 2, .minimum_after = 2}},
        {"a carry kept together gives way in an empty region",
         "a\n\nn\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n",
         {60, 60, 60, 60},
         4,
         {0},
         1,
         "0 011223",
         4,
         0,
         0,
         {.together = true}},
        /* The first note's carry leaves b's three lines no place above its own note's: b opens the
         * region, and takes one of them. */
        {"keeps give way for the line that opens its region",
         "a\\newline()b\\newline()c\n\n"
         "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()"
         "n\\newline()"
         "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\n\n"
         "m\\newline()m\\newline()m",
         {200, 200, 200},
         3,
         {0, 1},
         2,
         "012 000000001111111 122",
         3,
         0,
         0,
         {.minimum_before = 2, .minimum_after = 2}},
    };

    static const unsigned char identity[] = "constant-native-height";
    const litryn_layout_unit gap = 5;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, cases[k].text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const size_t paragraphs = s.tv.paragraph_count;
        CHECK(paragraphs == 1 + cases[k].notes);
        litryn_paragraph_region regions[4];
        for (size_t r = 0; r < cases[k].regions; ++r)
            regions[r] = (litryn_paragraph_region){55, cases[k].extents[r]};
        /* The marks: where the stated lines start, as composition without notes breaks them. */
        litryn_paragraph_flow plain = {
            .regions = regions, .region_count = cases[k].regions, .vertical = region_height};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &plain;
        litryn_paragraph_optimizer_report plain_report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &plain_report, &v));
        size_t marks[4];
        unsigned char cap_lines[4] = {0};
        litryn_layout_unit cap_widths[4], cap_pitches[4];
        size_t cap_ends[4];
        for (size_t i = 0; i < paragraphs; ++i)
        {
            cap_widths[i] = 5;
            cap_pitches[i] = 20;
            cap_ends[i] = 1;
        }
        if (cases[k].cap)
            cap_lines[cases[k].cap] = (unsigned char)cases[k].depth;
        for (size_t n = 0; n < cases[k].notes; ++n)
        {
            marks[n] = litryn_paragraph_optimizer_line_at(v.result, cases[k].marks[n])
                           .selected.logical_start +
                       (n && cases[k].marks[n] == cases[k].marks[n - 1]);
        }
        litryn_text_notes notes;
        CHECK(footnotes(&notes, &s.tv, marks, cases[k].notes));
        litryn_paragraph_flow flow = plain;
        flow.notes = &notes;
        flow.note_count = cases[k].notes;
        flow.note_gap = gap;
        if (cases[k].cap)
        {
            flow.cap_lines = cap_lines;
            flow.cap_widths = cap_widths;
            flow.cap_pitches = cap_pitches;
            flow.cap_ends = cap_ends;
            flow.cap_count = paragraphs;
        }
        litryn_paragraph_keep keeps[4] = {0};
        for (size_t n = 0; n < cases[k].notes; ++n)
            keeps[n + 1] = cases[k].keep;
        if (cases[k].keep.together || cases[k].keep.minimum_before)
        {
            flow.keeps = keeps;
            flow.keep_count = paragraphs;
        }
        q.flow = &flow;
        litryn_paragraph_optimizer_report report;
        litryn_paragraph_optimizer_view w;
        CHECK(optimize(&q, &report, &w));
        /* The lines stand in their regions one below the other, the text's from the top and the
         * notes' from their area's, and the overset ones below them all. */
        char stands[48];
        size_t shown = 0;
        litryn_layout_unit text_feet[5] = {0}, area_feet[5] = {0};
        CHECK(w.line_count + paragraphs < sizeof(stands));
        for (size_t i = 0; i < w.line_count; ++i)
        {
            const litryn_paragraph_optimizer_line line =
                litryn_paragraph_optimizer_line_at(w.result, i);
            const litryn_paragraph_optimizer_paragraph in =
                litryn_paragraph_optimizer_paragraph_at(w.result, line.selected.paragraph);
            const size_t region = line.flow.region;
            const bool stood = region < cases[k].regions;
            const bool note = line.selected.paragraph != 0;
            CHECK(region <= cases[k].regions && !line.flow.area == !(note && stood));
            CHECK(!line.flow.area || (line.flow.area <= w.area_count &&
                                      area_at(&w, line.flow.area - 1).region == region));
            litryn_layout_unit *foot = note && stood ? &area_feet[region] : &text_feet[region];
            CHECK(line.flow.block_start == *foot);
            *foot += line.flow.above + line.flow.below;
            if (note && cases[k].cap == line.selected.paragraph && in.line_count < cases[k].depth &&
                i + 1 == in.first_line + in.line_count)
                *foot += 20 * (litryn_layout_unit)(cases[k].depth - in.line_count);
            if (note && i == in.first_line)
                stands[shown++] = ' ';
            stands[shown++] = stood ? (char)('0' + region) : '-';
        }
        stands[shown] = 0;
        if (strcmp(stands, cases[k].stands) != 0)
            fprintf(stderr, "footnotes, %s: in regions \"%s\", not \"%s\"\n", cases[k].name, stands,
                    cases[k].stands);
        CHECK(!strcmp(stands, cases[k].stands) && w.area_count == cases[k].areas);
        for (size_t a = 0; a < w.area_count; ++a)
            CHECK(area_at(&w, a).fill.height == area_feet[area_at(&w, a).region] ||
                  text_feet[cases[k].regions]);
        CHECK(differential(&q, true, false, NULL));
        /* Reuse, warm and again, and the complete traversal, place the same lines and areas. */
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        litryn_record_ids ids = {0};
        litryn_line_origin origins[32] = {0};
        q.ids = &ids;
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view z;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                               &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &z) == LITRYN_OK &&
                  same_placement(&z, &w) && z.area_count == w.area_count);
            for (size_t a = 0; a < z.area_count; ++a)
                CHECK(area_at(&z, a).region == area_at(&w, a).region &&
                      area_at(&z, a).fill.height == area_at(&w, a).fill.height);
            /* The trial measures the bodies alone. Discarding it must return their
             * origins to the final placement, even across a region boundary. */
            CHECK(warm == 0 || r.reuse_misses == 0);
            CHECK(z.line_count == w.line_count);
            for (size_t i = 0; i < z.line_count; ++i)
            {
                const litryn_line_origin origin =
                    litryn_paragraph_optimizer_line_at(z.result, i).origin;
                CHECK(origin.making);
                CHECK(!warm ||
                      (origin.making == origins[i].making && origin.index == origins[i].index));
                origins[i] = origin;
            }
            litryn_paragraph_optimizer_destroy(r.result);
        }
        /* Even a warm plan must refuse a list of another count than told. */
        if (flow.note_count == 2)
        {
            litryn_paragraph_flow bad = flow;
            bad.note_count = 1;
            litryn_paragraph_optimizer_request changed = q;
            changed.flow = &bad;
            litryn_paragraph_optimizer_report refused = {0};
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &changed,
                                                               NULL, &refused) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  !refused.result);
        }
        if (k == 6)
        {
            /* An edit outside the notes composes its paragraph alone, and one inside a note that
             * body, once; each equal to cold. */
            static const char *const edited[2] = {
                "x\\newline()b\n\nn\\newline()n\n\nm\\newline()m",
                "x\\newline()b\n\nn\\newline()n\n\nq\\newline()m"};
            for (size_t e = 0; e < 2; ++e)
            {
                setup t = {0};
                CHECK(prepare(&t, edited[e], 0, &b, LITRYN_TYPESETTING_LTR) && hyphenate(&t, &l));
                litryn_paragraph_optimizer_request eq = request(&t, &b, &p, 55);
                eq.flow = &flow;
                litryn_paragraph_optimizer_report cold;
                litryn_paragraph_optimizer_view cv;
                CHECK(optimize(&eq, &cold, &cv));
                eq.reuse = reuse;
                eq.reuse_identity = identity;
                eq.reuse_identity_length = sizeof(identity);
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view z;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &eq,
                                                                   NULL, &r) == LITRYN_OK &&
                      r.result);
                CHECK(litryn_paragraph_optimizer_get(r.result, &z) == LITRYN_OK &&
                      same_placement(&z, &cv) && z.area_count == cv.area_count);
                if (r.reuse_misses != 1)
                    fprintf(stderr, "footnotes: edit %zu composed %zu paragraphs\n", e,
                            r.reuse_misses);
                CHECK(r.reuse_misses == 1);
                litryn_paragraph_optimizer_destroy(r.result);
                litryn_paragraph_optimizer_destroy(cold.result);
                cleanup(&t);
            }
        }
        q.reuse = NULL;
        litryn_paragraph_optimizer_report complete;
        litryn_paragraph_optimizer_view z;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.complete_traversal = true},
                  &complete) == LITRYN_OK &&
              complete.result);
        CHECK(litryn_paragraph_optimizer_get(complete.result, &z) == LITRYN_OK &&
              same_placement(&z, &w));
        litryn_paragraph_optimizer_destroy(complete.result);
        if (k == 1)
        {
            /* A mark without a body, one where its body begins, a body past the last paragraph; a
             * negative gap, a negative measure. */
            const size_t body = litryn_typesetting_paragraph_at(&s.tv, 1).logical_start;
            const litryn_text_note_place wrong[3][2] = {
                {{0, marks[0]}}, {{0, body}, {1, body}}, {{0, marks[0]}, {2, body}}};

            for (unsigned c = 0; c < 5; ++c)
            {
                litryn_paragraph_flow bad = flow;
                litryn_text_notes list = {0};
                for (size_t n = 0; c < 3 && n < (c ? 2u : 1u); ++n)
                    CHECK(litryn_text_notes_add(&list, litryn_allocator_system(), n != 0,
                                                wrong[c][n]) == LITRYN_OK);
                if (c < 3)
                {
                    CHECK(litryn_text_notes_finish(&list) == LITRYN_OK);
                    bad.notes = &list;
                }
                if (c == 3)
                    bad.note_gap = -1;
                if (c == 4)
                    bad.note_measure = -1;
                litryn_paragraph_optimizer_request o2 = q;
                o2.flow = &bad;
                litryn_paragraph_optimizer_report refused = {0};
                CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &o2, &refused) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      !refused.result);
                litryn_text_notes_destroy(&list);
            }
            /* Every allocation failure leaves nothing behind. */
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_report probe;
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                      LITRYN_OK &&
                  probe.result);
            const size_t sites = memory.attempts;
            litryn_paragraph_optimizer_destroy(probe.result);
            for (size_t fail = 1; fail <= sites; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                const litryn_result failed =
                    litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe);
                if (failed != LITRYN_ERROR_OUT_OF_MEMORY)
                    fprintf(stderr, "footnotes: allocation %zu of %zu failed as %d\n", fail, sites,
                            (int)failed);
                CHECK(failed == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memory.live_count && !memory.metadata_error);
            }
            /* Warm, through a store of the failing allocator (the bodies' scratch store is
             * its): every failure leaves the store as it was, and the next build finds every
             * plan. */
            test_allocator_state warm_memory = {0};
            litryn_paragraph_reuse *store;
            CHECK(litryn_paragraph_reuse_create(test_allocator_make(&warm_memory), &store) ==
                  LITRYN_OK);
            litryn_paragraph_optimizer_request wq = q;
            wq.reuse = store;
            wq.reuse_identity = identity;
            wq.reuse_identity_length = sizeof(identity);
            for (unsigned warm = 0; warm < 2; ++warm)
            {
                CHECK(litryn_paragraph_optimizer_build_interactive(
                          test_allocator_make(&warm_memory), &wq, NULL, &probe) == LITRYN_OK &&
                      probe.result);
                litryn_paragraph_optimizer_destroy(probe.result);
            }
            const size_t retained = warm_memory.live_count;
            const size_t before = warm_memory.attempts;
            CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&warm_memory),
                                                               &wq, NULL, &probe) == LITRYN_OK &&
                  probe.result && probe.reuse_misses == 0);
            const size_t warm_sites = warm_memory.attempts - before;
            litryn_paragraph_optimizer_destroy(probe.result);
            CHECK(warm_memory.live_count == retained);
            for (size_t fail = 1; fail <= warm_sites; ++fail)
            {
                warm_memory.fail_on_attempt = warm_memory.attempts + fail;
                probe = (litryn_paragraph_optimizer_report){0};
                const litryn_result failed = litryn_paragraph_optimizer_build_interactive(
                    test_allocator_make(&warm_memory), &wq, NULL, &probe);
                warm_memory.fail_on_attempt = 0;
                if (failed != LITRYN_ERROR_OUT_OF_MEMORY)
                    fprintf(stderr, "footnotes warm: allocation %zu of %zu failed as %d\n", fail,
                            warm_sites, (int)failed);
                CHECK(failed == LITRYN_ERROR_OUT_OF_MEMORY && !probe.result);
                CHECK(warm_memory.live_count == retained && !warm_memory.metadata_error);
            }
            litryn_paragraph_optimizer_view z2;
            CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&warm_memory),
                                                               &wq, NULL, &probe) == LITRYN_OK &&
                  probe.result && probe.reuse_misses == 0 &&
                  litryn_paragraph_optimizer_get(probe.result, &z2) == LITRYN_OK &&
                  same_placement(&z2, &w));
            litryn_paragraph_optimizer_destroy(probe.result);
            litryn_paragraph_reuse_destroy(store);
            CHECK(!warm_memory.live_count && !warm_memory.metadata_error);
        }
        litryn_paragraph_reuse_destroy(reuse);
        litryn_paragraph_optimizer_destroy(report.result);
        litryn_paragraph_optimizer_destroy(plain_report.result);
        litryn_text_notes_destroy(&notes);
        cleanup(&s);
    }
    puts("PASS footnotes: areas at the regions' feet, splits, carries first, a waiting line, "
         "overset, a drop cap's lines together; reuse equals cold and composes only what an edit "
         "changed");
    return true;
}

/* Footnotes in a balanced frame (litryn_paragraph_flow.balance and notes): the balanced
 * extent holds each column's text and its footnote area. The oracle composes again, cold and
 * without balancing, with both columns cut to every extent from 1 to the frame's own: of those at
 * which every text and note line is placed in the frame, the least splitting the fewest notes
 * between the columns is the balanced one, and its lines, places and areas are the balanced ones.
 * A note carried into the frame from the one before it takes its columns' room at each extent
 * tried, and splitting it there counts from one of the frame's columns to the next: the search
 * goes from one extent at which a line or note more fits to the next, in few trials. */
static bool footnote_balance(void)
{
#define LINES3(x) x "\\newline()" x "\\newline()" x

    static const struct
    {
        const char *name, *text;
        size_t marks[2]; /* The text line holding each note's mark. */
        size_t notes;
        litryn_layout_unit extent; /* The frame's own. */
        litryn_layout_unit least;  /* The balanced one: the frame's own where nothing balances. */
        size_t splits;             /* The notes split between the columns at it; SIZE_MAX where the
                                    * frame does not hold them. */
        size_t before;             /* The regions of the frame before it. */
    } cases[] = {
        {"a note in the first column",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\n\nn",
         {1},
         1,
         200,
         65,
         0,
         0},
        {"a short note whole, past the least height holding the lines",
         LINES3("a") "\\newline()" LINES3("b") "\n\nn\\newline()n",
         {2},
         1,
         200,
         105,
         0,
         0},
        {"a long note whole",
         "a\\newline()b\\newline()c\\newline()d\n\n" LINES3("n") "\\newline()n\\newline()n",
         {0},
         1,
         200,
         125,
         0,
         0},
        {"two notes",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\n\nn\\newline()n\n\nm",
         {0, 5},
         2,
         200,
         105,
         0,
         0},
        {"a note no column holds",
         "a\\newline()b\\newline()c\\newline()d\n\n" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()" LINES3("n") "\\newline()" LINES3("n"),
         {0},
         1,
         200,
         165,
         1,
         0},
        {"a note whole only at the frame's own height",
         "a\\newline()b\\newline()c\\newline()d\n\n" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()" LINES3("n"),
         {0},
         1,
         205,
         205,
         0,
         0},
        {"a carry from the frame before",
         "a\n\n" LINES3("b") "\\newline()" LINES3("c") "\n\n" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()" LINES3("n"),
         {0},
         1,
         100,
         85,
         0,
         2},
        {"a carry as high as a column",
         "a\n\n" LINES3("b") "\n\n" LINES3("n") "\\newline()" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()n\\newline()n",
         {0},
         1,
         100,
         85,
         0,
         2},
        {"a note that goes on past the frame",
         LINES3("a") "\\newline()" LINES3("b") "\n\n" LINES3("n") "\\newline()n\\newline()n",
         {5},
         1,
         100,
         100,
         SIZE_MAX,
         0},
        {"a carry and a note of the frame's own",
         "a\n\n" LINES3("b") "\\newline()c\\newline()c\n\n" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()" LINES3("n") "\n\nm",
         {0, 5},
         2,
         100,
         85,
         0,
         2},
    };

#undef LINES3

    const unsigned char balance[4] = {3, 1, 3, 1};
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, cases[k].text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const size_t paragraphs = s.tv.paragraph_count;
        CHECK(paragraphs > cases[k].notes && paragraphs <= 4);
        const size_t text =
            paragraphs - cases[k].notes; /* Its paragraphs, the notes' after them. */
        const size_t first = cases[k].before;
        const litryn_paragraph_region full[4] = {{55, cases[k].extent},
                                                 {55, cases[k].extent},
                                                 {55, cases[k].extent},
                                                 {55, cases[k].extent}};
        litryn_paragraph_flow plain = {
            .regions = full, .region_count = first + 2, .vertical = region_height};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &plain;
        litryn_paragraph_optimizer_report plain_report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &plain_report, &v));
        size_t marks[2];
        for (size_t n = 0; n < cases[k].notes; ++n)
            marks[n] = litryn_paragraph_optimizer_line_at(v.result, cases[k].marks[n])
                           .selected.logical_start;
        litryn_text_notes notes;
        CHECK(footnotes(&notes, &s.tv, marks, cases[k].notes));
        litryn_paragraph_flow flow = plain;
        flow.notes = &notes;
        flow.note_count = cases[k].notes;
        flow.note_gap = 5;
        flow.balance = balance;
        q.flow = &flow;
        litryn_paragraph_optimizer_report balanced_report;
        litryn_paragraph_optimizer_view balanced;
        CHECK(optimize(&q, &balanced_report, &balanced));
        litryn_layout_unit least = cases[k].extent;
        size_t fewest = SIZE_MAX;
        for (litryn_layout_unit extent = 1; extent <= cases[k].extent; ++extent)
        {
            litryn_paragraph_region fixed[4];
            for (size_t r = 0; r < first + 2; ++r)
                fixed[r] = (litryn_paragraph_region){55, r < first ? cases[k].extent : extent};
            litryn_paragraph_flow oracle = flow;
            oracle.regions = fixed;
            oracle.balance = NULL;
            litryn_paragraph_optimizer_request o = q;
            o.flow = &oracle;
            litryn_paragraph_optimizer_report report;
            litryn_paragraph_optimizer_view w;
            CHECK(optimize(&o, &report, &w));
            bool in = true;
            size_t splits = 0;
            size_t paragraph = 0;
            size_t region = 0;
            for (size_t i = 0; i < w.line_count; ++i)
            {
                const litryn_paragraph_optimizer_line line =
                    litryn_paragraph_optimizer_line_at(w.result, i);
                in &= line.flow.region < first ||
                      (line.flow.region < first + 2 &&
                       line.flow.block_start + line.flow.above + line.flow.below <= extent);
                /* A note's line in another of the frame's columns than the one before it. */
                splits += line.selected.paragraph >= text && line.selected.paragraph == paragraph &&
                          region >= first && line.flow.region != region;
                paragraph = line.selected.paragraph;
                region = line.flow.region;
            }
            if (in && splits < fewest)
            {
                least = extent;
                fewest = splits;
            }
            if (extent == cases[k].least)
            {
                CHECK(same_lines(&w, &balanced) && w.area_count == balanced.area_count);
                for (size_t a = 0; a < w.area_count; ++a)
                    CHECK(area_at(&w, a).region == area_at(&balanced, a).region &&
                          area_at(&w, a).fill.height == area_at(&balanced, a).fill.height);
            }
            litryn_paragraph_optimizer_destroy(report.result);
        }
        printf("footnotes balanced %s: %lld, %zu split, after %zu trials\n", cases[k].name,
               (long long)balanced.balance.extent, fewest, balanced_report.balance_trials);
        CHECK(least == cases[k].least && fewest == cases[k].splits);
        if (least == cases[k].extent)
            CHECK(!balanced.balance.region_count && !balanced.balance.extent);
        else
            CHECK(balanced.balance.region_count == 2 && balanced.balance.first_region == first &&
                  balanced.balance.extent == least);
        /* A trial for each height at which another line fits one of the two columns. */
        CHECK(balanced_report.balance_trials <= 2 * balanced.line_count);
        CHECK(differential(&q, true, false, NULL));
        litryn_paragraph_optimizer_destroy(balanced_report.result);
        litryn_paragraph_optimizer_destroy(plain_report.result);
        litryn_text_notes_destroy(&notes);
        cleanup(&s);
    }
    puts("PASS footnotes balanced: the least extent holding each column's text and footnote area "
         "with the fewest notes split, as composing at every extent finds it");
    return true;
}

/* `span` (LANGUAGE §4): bands made as composition proceeds. Frame A and frame B each hold two
 * columns 55 wide and `extent` high (100 unless stated); a spanning paragraph is 120 wide. Each
 * case states the regions made, as (frame, first column, columns, top, extent), and every line's
 * region and place. The band of columns before a span is balanced: the oracle composes the text
 * before the span alone in two columns cut to every extent from 1 and takes the least that holds
 * it. Exact and interactive builds, the complete traversal and plan reuse agree. */
typedef struct span_region
{
    size_t frame, first, columns;
    litryn_layout_unit top, extent;
} span_region;

/* A grid line's height, the same for every line: user points at {above, below}. */
static litryn_result grid_height(void *user, const litryn_line_compose_view *v, size_t line,
                                 litryn_paragraph_vertical *out)
{
    (void)v;
    (void)line;
    *out = *(const litryn_paragraph_vertical *)user;
    return LITRYN_OK;
}

/* A length of n/d points, canonical. */
static litryn_quantity_length points(litryn_u64 n, litryn_u64 d)
{
    litryn_u64 a = n, b = d * 72;
    while (b)
    {
        const litryn_u64 r = a % b;
        a = b;
        b = r;
    }
    return (litryn_quantity_length){{n / a, d * 72 / a, false}, {0, 1, false}};
}

/* The smallest grid line at or below `lowest`, stepped one increment at a time. */
static litryn_layout_unit grid_scan(litryn_layout_unit increment, litryn_layout_unit start,
                                    litryn_layout_unit lowest)
{
    litryn_layout_unit line = start;
    while (line < lowest)
        line += increment;
    return line;
}

/* The baseline grid (`baseline-grid`, LANGUAGE §4). The placement rule against a scan of every
 * grid line, at every tolerance case; leadings and grids from points, each rounded once (12 on
 * 12, 12 on 6, 18 on 6, 12 on 4, 24 on 12, 12.5 on 12, 13 on 12): a hundred lines stand on grid
 * lines, each the least whole number of increments below the last that its leading needs, never
 * one more for a unit of rounding. Then the optimizer against an independent placement of the
 * same lines: aligned paragraphs around an unaligned one, before- and after-space, a column
 * break, a grid start, in two columns; the complete traversal and warm reuse equal to cold, a
 * flow balanced on the grid, and a grid without aligned paragraphs equal to none. */
static bool grid_lines(void)
{
    /* The rule, against a scan. */
    uint64_t seed = 0x9e3779b97f4a7c15u;
    for (unsigned k = 0; k < 20000; ++k)
    {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        const litryn_layout_unit increment = (litryn_layout_unit)(seed % 400000) + 1;
        const litryn_layout_unit start = (litryn_layout_unit)((seed >> 20) % 300000);
        const litryn_layout_unit origin = (k & 1) ? (litryn_layout_unit)((seed >> 30) % 200000) : 0;
        const litryn_layout_unit used = (k & 2) ? (litryn_layout_unit)((seed >> 40) % 70000)
                                                : (litryn_layout_unit)((seed >> 10) % 3000000);
        const litryn_layout_unit above = (litryn_layout_unit)((seed >> 50) % 500000) + 1;
        const litryn_layout_unit tolerance =
            (k & 4) ? LITRYN_LAYOUT_GRID_TOLERANCE : (litryn_layout_unit)(seed % 5);
        litryn_layout_unit top;
        CHECK(litryn_layout_grid_place(increment, start, tolerance, origin, used, above, &top) ==
              LITRYN_OK);
        const litryn_layout_unit slack = used < tolerance ? used : tolerance;
        const litryn_layout_unit line = grid_scan(increment, start, origin + used + above - slack);
        CHECK(top == line - origin - above && top >= used - slack && top >= 0);
        litryn_layout_unit later;
        CHECK(litryn_layout_grid_place(increment, start, tolerance, origin, used + 1, above,
                                       &later) == LITRYN_OK &&
              later >= top);
    }
    litryn_layout_unit refused;
    CHECK(litryn_layout_grid_place(0, 0, 0, 0, 0, 1, &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_layout_grid_place(1, 0, -1, 0, 0, 1, &refused) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Leadings on grids, from points. */
    static const litryn_u64 pairs[][4] = {{12, 1, 12, 1}, {12, 1, 6, 1},  {18, 1, 6, 1},
                                          {12, 1, 4, 1},  {24, 1, 12, 1}, {25, 2, 12, 1},
                                          {13, 1, 12, 1}};
    for (size_t p = 0; p < sizeof(pairs) / sizeof(*pairs); ++p)
    {
        litryn_layout_unit leading, increment, above;
        CHECK(litryn_layout_from_length(points(pairs[p][0], pairs[p][1]), &leading) == LITRYN_OK);
        CHECK(litryn_layout_from_length(points(pairs[p][2], pairs[p][3]), &increment) == LITRYN_OK);
        CHECK(litryn_layout_scale_ratio(leading, 10, 13, &above) == LITRYN_OK);
        /* The least whole number of increments holding the leading, exactly. */
        const litryn_u64 numerator = pairs[p][0] * pairs[p][3],
                         denominator = pairs[p][1] * pairs[p][2];
        const litryn_layout_unit steps =
            (litryn_layout_unit)(numerator / denominator + (numerator % denominator != 0));
        litryn_layout_unit used = 0, previous = 0;
        for (size_t line = 0; line < 100; ++line)
        {
            litryn_layout_unit top;
            CHECK(litryn_layout_grid_place(increment, 0, LITRYN_LAYOUT_GRID_TOLERANCE, 0, used,
                                           above, &top) == LITRYN_OK);
            const litryn_layout_unit baseline = top + above;
            if (baseline % increment || (line && baseline - previous != steps * increment))
                fprintf(stderr, "grid pair %zu line %zu: baseline %lld, step %lld\n", p, line,
                        (long long)baseline, (long long)(baseline - previous));
            CHECK(baseline % increment == 0 && (!line ? baseline == grid_scan(increment, 0, above)
                                                      : baseline - previous == steps * increment));
            previous = baseline;
            used = top + leading;
        }
    }
    /* The optimizer: four paragraphs in two columns 100 high (400 when balanced), lines 12 above
     * and 8 below, a grid of 30 from 5; the second paragraph unaligned, before- and after-space. */
    static const char text[] = "a\\newline()b\\newline()c\n\nd\\newline()e\n\n"
                               "f\\newline()g\\newline()h\n\ni\\newline()j";
    for (unsigned variant = 0; variant < 3; ++variant)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        CHECK(s.tv.paragraph_count == 4);
        litryn_paragraph_vertical metrics = {.above = 12, .below = 8};
        /* Balanced in columns that hold all ten lines. */
        const litryn_layout_unit extent = variant == 1 ? 400 : 100;
        litryn_paragraph_region regions[2] = {{55, extent}, {55, extent}};
        const unsigned char balance[2] = {3, 1};
        litryn_paragraph_block_space spaces[4] = {{0, 3}, {4, 0}, {7, 2}, {1, 0}};
        bool align[4] = {variant != 2, false, variant != 2, variant != 2};
        litryn_paragraph_flow flow = {.regions = regions,
                                      .region_count = 2,
                                      .spacing = spaces,
                                      .spacing_count = 4,
                                      .vertical = grid_height,
                                      .vertical_user = &metrics,
                                      .balance = variant == 1 ? balance : NULL,
                                      .grid_increment = 30,
                                      .grid_start = 5,
                                      .grid_tolerance = 1,
                                      .grid_align = align,
                                      .grid_count = 4};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &flow;
        litryn_paragraph_optimizer_report report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &report, &v));
        CHECK(v.line_count == 10);
        if (variant != 1)
        {
            /* Independently: spacing dropped at a region's top and cut at its end, each line
             * where it fits, an aligned one where its baseline meets a grid line. */
            size_t region = 0;
            litryn_layout_unit used = 0;
            size_t line = 0;
            for (size_t pi = 0; pi < 4; ++pi)
            {
                const size_t lines = pi == 0 || pi == 2 ? 3 : 2;
                if (region < 2 && used == 100)
                {
                    ++region;
                    used = 0;
                }
                litryn_layout_unit before = used || region == 2 ? spaces[pi].before : 0;
                used += region == 2 || before < 100 - used ? before : 100 - used;
                for (size_t n = 0; n < lines; ++n, ++line)
                {
                    for (;;)
                    {
                        if (region < 2 && used == 100)
                        {
                            ++region;
                            used = 0;
                        }
                        /* The overset suffix past the two columns has no grid and no end. */
                        const litryn_layout_unit slack = used < 1 ? used : 1;
                        const litryn_layout_unit top =
                            align[pi] && variant != 2 && region < 2
                                ? grid_scan(30, 5, used + 12 - slack) - 12
                                : used;
                        if (region == 2 || top + 20 <= 100)
                        {
                            used = top;
                            break;
                        }
                        ++region;
                        used = 0;
                    }
                    if (litryn_paragraph_optimizer_line_at(v.result, line).flow.region != region ||
                        litryn_paragraph_optimizer_line_at(v.result, line).flow.block_start != used)
                        fprintf(stderr, "grid line %zu: %zu at %lld, expected %zu at %lld\n", line,
                                litryn_paragraph_optimizer_line_at(v.result, line).flow.region,
                                (long long)litryn_paragraph_optimizer_line_at(v.result, line)
                                    .flow.block_start,
                                region, (long long)used);
                    CHECK(litryn_paragraph_optimizer_line_at(v.result, line).flow.region ==
                              region &&
                          litryn_paragraph_optimizer_line_at(v.result, line).flow.block_start ==
                              used);
                    used += 20;
                }
                used +=
                    region == 2 || spaces[pi].after < 100 - used ? spaces[pi].after : 100 - used;
            }
        }
        else
        {
            /* Balanced: every aligned line still on the grid, the frame's columns even. */
            if (v.balance.region_count != 2 || v.balance.extent >= extent ||
                litryn_paragraph_optimizer_line_at(v.result, 9).flow.region != 1)
            {
                fprintf(stderr, "grid balance: %zu regions, extent %lld, last in %zu\n",
                        v.balance.region_count, (long long)v.balance.extent,
                        litryn_paragraph_optimizer_line_at(v.result, 9).flow.region);
                for (size_t i = 0; i < v.line_count; ++i)
                    fprintf(stderr, "  line %zu: %zu at %lld\n", i,
                            litryn_paragraph_optimizer_line_at(v.result, i).flow.region,
                            (long long)litryn_paragraph_optimizer_line_at(v.result, i)
                                .flow.block_start);
            }
            CHECK(v.balance.region_count == 2 && v.balance.extent < extent &&
                  litryn_paragraph_optimizer_line_at(v.result, 9).flow.region == 1);
            for (size_t i = 0; i < v.line_count; ++i)
                CHECK(!align[litryn_paragraph_optimizer_line_at(v.result, i).selected.paragraph] ||
                      (litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start + 12 - 5) %
                              30 ==
                          0);
        }
        CHECK(differential(&q, true, false, NULL));
        litryn_paragraph_optimizer_report complete;
        litryn_paragraph_optimizer_view z;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.complete_traversal = true},
                  &complete) == LITRYN_OK &&
              complete.result);
        CHECK(litryn_paragraph_optimizer_get(complete.result, &z) == LITRYN_OK &&
              same_placement(&z, &v));
        litryn_paragraph_optimizer_destroy(complete.result);
        if (variant == 2)
        {
            /* A grid no paragraph aligns to places as no grid. */
            litryn_paragraph_flow plain = flow;
            plain.grid_increment = plain.grid_start = 0;
            plain.grid_align = NULL;
            plain.grid_count = 0;
            litryn_paragraph_optimizer_request pq = q;
            pq.flow = &plain;
            litryn_paragraph_optimizer_report pr;
            litryn_paragraph_optimizer_view pv;
            CHECK(optimize(&pq, &pr, &pv) && same_placement(&pv, &v));
            litryn_paragraph_optimizer_destroy(pr.result);
        }
        litryn_paragraph_optimizer_destroy(report.result);
        cleanup(&s);
    }
    puts("PASS grid lines: the placement rule against a scan; leadings on grids from points stay "
         "on whole increments; the optimizer against an independent placement, balanced on the "
         "grid, complete traversal equal, an unaligned grid equal to none");
    return true;
}

static bool span_bands(void)
{
    static const struct
    {
        const char *name, *text, *before;  /* before: the text before the first span, or NULL. */
        unsigned char spans[6], right;     /* Per paragraph; right: the span's paragraph + 1. */
        unsigned char balanced, keep_next; /* Frames balance; keep_next: paragraph + 1. */
        unsigned char columns;             /* Columns per frame (2 or 3). */
        litryn_layout_unit extent;
        span_region regions[10];
        size_t region_count;
        size_t line_regions[12];
        litryn_layout_unit line_starts[12];
        size_t line_count;
        size_t balanced_first; /* The final band balanced: its first region + 1, zero none. */
        bool unit;             /* The second column a unit wider: the indexed route. */
    } cases[] = {
        {"a span below a balanced band",
         "a\n\nb\\newline()c\\newline()d\n\nS\n\ne\\newline()f\\newline()g\\newline()h\n\ni",
         "a\n\nb\\newline()c\\newline()d",
         {0, 0, 2, 0, 0},
         0,
         0,
         0,
         2,
         100,
         {{0, 0, 1, 0, 40},
          {0, 1, 1, 0, 40},
          {0, 0, 2, 40, 20},
          {0, 0, 1, 60, 40},
          {0, 1, 1, 60, 40},
          {1, 0, 1, 0, 100},
          {1, 1, 1, 0, 100}},
         7,
         {0, 0, 1, 1, 2, 3, 3, 4, 4, 5},
         {0, 20, 0, 20, 0, 0, 20, 0, 20, 0},
         10,
         0,
         false},
        {"a span first, a title: one line at its width, two at a column's",
         "SS TT UU VV\n\na\\newline()b\\newline()c\\newline()d",
         NULL,
         {2, 0},
         0,
         0,
         0,
         2,
         100,
         {{0, 0, 2, 0, 20},
          {0, 0, 1, 20, 80},
          {0, 1, 1, 20, 80},
          {1, 0, 1, 0, 100},
          {1, 1, 1, 0, 100}},
         5,
         {0, 1, 1, 1, 1},
         {0, 0, 20, 40, 60},
         5,
         0,
         false},
        {"a title over columns a unit apart",
         "SS TT UU VV\n\na\\newline()b\\newline()c\\newline()d",
         NULL,
         {2, 0},
         0,
         0,
         0,
         2,
         100,
         {{0, 0, 2, 0, 20},
          {0, 0, 1, 20, 80},
          {0, 1, 1, 20, 80},
          {1, 0, 1, 0, 100},
          {1, 1, 1, 0, 100}},
         5,
         {0, 1, 1, 1, 1},
         {0, 0, 20, 40, 60},
         5,
         0,
         true},
        {"a span last",
         "a\\newline()b\\newline()c\n\nS",
         "a\\newline()b\\newline()c",
         {0, 2},
         0,
         0,
         0,
         2,
         100,
         {{0, 0, 1, 0, 40}, {0, 1, 1, 0, 40}, {0, 0, 2, 40, 60}, {1, 0, 2, 0, 100}},
         4,
         {0, 0, 1, 2},
         {0, 20, 0, 0},
         4,
         0,
         false},
        {"a span past its frame's foot goes on spanning",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\\newline()g\\newline()h\n\n"
         "S\\newline()T\\newline()U\n\ni",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\\newline()g\\newline()h",
         {0, 2, 0},
         0,
         0,
         0,
         2,
         100,
         {{0, 0, 1, 0, 80},
          {0, 1, 1, 0, 80},
          {0, 0, 2, 80, 20},
          {1, 0, 2, 0, 40},
          {1, 0, 1, 40, 60},
          {1, 1, 1, 40, 60}},
         6,
         {0, 0, 0, 0, 1, 1, 1, 1, 2, 3, 3, 4},
         {0, 20, 40, 60, 0, 20, 40, 60, 0, 0, 20, 0},
         12,
         0,
         false},
        {"two spans in one band, keep-with-next ends at it",
         "a\\newline()b\n\nS\n\nT\n\nc",
         "a\\newline()b",
         {0, 2, 2, 0},
         0,
         0,
         1,
         2,
         100,
         {{0, 0, 1, 0, 20},
          {0, 1, 1, 0, 20},
          {0, 0, 2, 20, 40},
          {0, 0, 1, 60, 40},
          {0, 1, 1, 60, 40},
          {1, 0, 1, 0, 100},
          {1, 1, 1, 0, 100}},
         7,
         {0, 1, 2, 2, 3},
         {0, 0, 0, 20, 0},
         5,
         0,
         false},
        {"two of three columns at the right",
         "a\\newline()b\\newline()c\n\nS\n\nd",
         "a\\newline()b\\newline()c",
         {0, 2, 0},
         2,
         0,
         0,
         3,
         100,
         {{0, 0, 1, 0, 20},
          {0, 1, 1, 0, 20},
          {0, 2, 1, 0, 20},
          {0, 1, 2, 20, 20},
          {0, 0, 1, 40, 60},
          {0, 1, 1, 40, 60},
          {0, 2, 1, 40, 60},
          {1, 0, 1, 0, 100},
          {1, 1, 1, 0, 100},
          {1, 2, 1, 0, 100}},
         10,
         {0, 1, 2, 3, 4},
         {0, 0, 0, 0, 0},
         5,
         0,
         false},
        {"two of three columns at the left, then at the right",
         "S\n\nT\n\na",
         NULL,
         {2, 2, 0},
         2,
         0,
         0,
         3,
         100,
         {{0, 0, 2, 0, 20},
          {0, 1, 2, 20, 20},
          {0, 0, 1, 40, 60},
          {0, 1, 1, 40, 60},
          {0, 2, 1, 40, 60},
          {1, 0, 1, 0, 100},
          {1, 1, 1, 0, 100},
          {1, 2, 1, 0, 100}},
         8,
         {0, 1, 2},
         {0, 0, 0},
         3,
         0,
         false},
        {"text past a span that fills the last frame is as wide as a column",
         "S\\newline()T\\newline()U\\newline()V\n\naa bb cc dd",
         NULL,
         {2, 0},
         0,
         0,
         0,
         2,
         40,
         {{0, 0, 2, 0, 40}, {1, 0, 2, 0, 40}},
         2,
         {0, 0, 1, 1, 2, 2},
         {0, 20, 0, 20, 0, 20},
         6,
         0,
         false},
        {"the final band balances",
         "a\n\nS\n\nb\\newline()c\\newline()d\\newline()e",
         "a",
         {0, 2, 0},
         0,
         1,
         0,
         2,
         100,
         {{0, 0, 1, 0, 20},
          {0, 1, 1, 0, 20},
          {0, 0, 2, 20, 20},
          {0, 0, 1, 40, 60},
          {0, 1, 1, 40, 60},
          {1, 0, 1, 0, 100},
          {1, 1, 1, 0, 100}},
         7,
         {0, 2, 3, 3, 4, 4},
         {0, 0, 0, 20, 0, 20},
         6,
         4,
         false},
    };

    static const unsigned char identity[] = "constant-native-height";
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, cases[k].text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const size_t paragraphs = s.tv.paragraph_count;
        CHECK(paragraphs <= 6);
        const size_t columns = cases[k].columns;
        litryn_paragraph_region regions[6];
        unsigned char starts[6], balance[6];
        for (size_t i = 0; i < 2 * columns; ++i)
        {
            regions[i] = (litryn_paragraph_region){55 + (cases[k].unit && i % columns == 1),
                                                   cases[k].extent};
            starts[i] = (unsigned char)(i % columns ? 0 : 3);
            balance[i] = (unsigned char)(cases[k].balanced ? (i % columns ? 1 : 3) : 0);
        }
        unsigned span_columns[6] = {0};
        bool span_right[6] = {0};
        litryn_layout_unit span_measures[6] = {0};
        litryn_paragraph_keep keeps[6] = {{0}};
        for (size_t i = 0; i < paragraphs; ++i)
        {
            span_columns[i] = cases[k].spans[i];
            span_right[i] = cases[k].right == i + 1;
            span_measures[i] = cases[k].spans[i] ? 120 : 0;
            keeps[i].with_next = cases[k].keep_next == i + 1;
        }
        litryn_paragraph_flow flow = {.regions = regions,
                                      .region_count = 2 * columns,
                                      .vertical = region_height,
                                      .region_starts = starts,
                                      .balance = cases[k].balanced ? balance : NULL,
                                      .keeps = cases[k].keep_next ? keeps : NULL,
                                      .keep_count = cases[k].keep_next ? paragraphs : 0,
                                      .span_columns = span_columns,
                                      .span_right = span_right,
                                      .span_measures = span_measures,
                                      .span_count = paragraphs};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &flow;
        litryn_paragraph_optimizer_report report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &report, &v));
        bool same = v.region_count == cases[k].region_count && v.line_count == cases[k].line_count;
        for (size_t i = 0; same && i < v.region_count; ++i)
        {
            const span_region *e = &cases[k].regions[i];
            same = v.bands[i].frame == e->frame && v.bands[i].first_column == e->first &&
                   v.bands[i].columns == e->columns && v.bands[i].top == e->top &&
                   v.regions[i].extent == e->extent &&
                   v.regions[i].measure ==
                       (e->columns > 1 ? 120 : 55 + (cases[k].unit && e->first == 1));
        }
        for (size_t i = 0; same && i < v.line_count; ++i)
        {
            const size_t at = cases[k].line_regions[i];
            same = litryn_paragraph_optimizer_line_at(v.result, i).flow.region == at &&
                   litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start ==
                       cases[k].line_starts[i] &&
                   litryn_paragraph_optimizer_line_at(v.result, i).selected.measure ==
                       (at < v.region_count ? v.regions[at].measure : 55);
        }
        if (!same)
        {
            fprintf(stderr, "span bands %s:\n", cases[k].name);
            for (size_t i = 0; i < v.region_count; ++i)
                fprintf(stderr, "  region %zu: frame %zu column %zu+%zu top %lld extent %lld\n", i,
                        v.bands[i].frame, v.bands[i].first_column, v.bands[i].columns,
                        (long long)v.bands[i].top, (long long)v.regions[i].extent);
            for (size_t i = 0; i < v.line_count; ++i)
                fprintf(
                    stderr, "  line %zu: region %zu at %lld\n", i,
                    litryn_paragraph_optimizer_line_at(v.result, i).flow.region,
                    (long long)litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start);
        }
        CHECK(same);
        CHECK(v.balance.region_count == (cases[k].balanced_first ? 2u : 0u) &&
              (!cases[k].balanced_first || v.balance.first_region == cases[k].balanced_first - 1));
        if (cases[k].before)
        {
            /* The band before the first span: the least extent holding the text before it. */
            setup o = {0};
            backend ob = {.concat = true, .patch_advance = 10, .mark_advance = 5};
            CHECK(prepare(&o, cases[k].before, 0, &ob, LITRYN_TYPESETTING_LTR));
            CHECK(hyphenate(&o, &l));
            litryn_layout_unit least = 0;
            for (litryn_layout_unit extent = 1; extent <= cases[k].extent && !least; ++extent)
            {
                litryn_paragraph_region fixed[3];
                for (size_t i = 0; i < columns; ++i)
                    fixed[i] = (litryn_paragraph_region){55, extent};
                const litryn_paragraph_flow alone = {
                    .regions = fixed, .region_count = columns, .vertical = region_height};
                litryn_paragraph_optimizer_request oq = request(&o, &ob, &p, 55);
                oq.flow = &alone;
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view w;
                CHECK(optimize(&oq, &r, &w));
                bool in = true;
                for (size_t i = 0; i < w.line_count; ++i)
                {
                    const litryn_paragraph_flow_line at =
                        litryn_paragraph_optimizer_line_at(w.result, i).flow;
                    in &= at.region < columns && at.block_start + at.above + at.below <= extent;
                }
                if (in)
                {
                    least = extent;
                    for (size_t i = 0; i < w.line_count; ++i)
                        CHECK(litryn_paragraph_optimizer_line_at(w.result, i).flow.region ==
                                  litryn_paragraph_optimizer_line_at(v.result, i).flow.region &&
                              litryn_paragraph_optimizer_line_at(w.result, i).flow.block_start ==
                                  litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start);
                }
                litryn_paragraph_optimizer_destroy(r.result);
            }
            CHECK(least == v.regions[0].extent);
            cleanup(&o);
        }
        /* Both frames have the same columns. Make the interactive search
         * read one frame's samples, against the expanded reference above. */
        const litryn_paragraph_region_range repeated = {0, 0, columns};
        flow.region_map = (litryn_paragraph_region_map){&repeated, 1};
        CHECK(differential(&q, true, false, NULL));
        litryn_paragraph_optimizer_report complete;
        litryn_paragraph_optimizer_view z;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.complete_traversal = true},
                  &complete) == LITRYN_OK &&
              complete.result);
        CHECK(litryn_paragraph_optimizer_get(complete.result, &z) == LITRYN_OK &&
              same_placement(&z, &v) && z.region_count == v.region_count);
        litryn_paragraph_optimizer_destroy(complete.result);
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view w;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                               &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &w) == LITRYN_OK &&
                  same_placement(&w, &v) && w.region_count == v.region_count);
            CHECK(!warm || r.reuse_hits == paragraphs);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        q.reuse = NULL;
        flow.region_map = (litryn_paragraph_region_map){0};
        litryn_paragraph_reuse_destroy(reuse);
        if (k == 0)
        {
            /* Refused: a span with lanes, no measure, no frame starts, the caller's floors, a
             * frame of fewer columns, one-column frames, more columns than a frame has, and all
             * of them from the right. */
            const unsigned lanes[6] = {0, 0, 2, 0, 0, 0};
            const litryn_layout_unit lane_measures[6] = {0, 0, 20, 0, 0, 0};
            const litryn_paragraph_start_region floor = {0, 1};
            litryn_layout_unit nothing[6] = {0};
            const unsigned char fewer[4] = {3, 0, 3, 3}, single[4] = {3, 3, 3, 3};
            const unsigned more[6] = {0, 0, 3, 0, 0};
            const bool all[6] = {false, false, true};
            for (unsigned c = 0; c < 8; ++c)
            {
                litryn_paragraph_flow bad = flow;
                if (c == 4 || c == 5)
                    bad.region_starts = c == 4 ? fewer : single;
                if (c == 6)
                    bad.span_columns = more;
                if (c == 7)
                    bad.span_right = all;
                if (c == 0)
                {
                    bad.split_lanes = lanes;
                    bad.split_measures = lane_measures;
                    bad.split_count = paragraphs;
                }
                if (c == 1)
                    bad.span_measures = nothing;
                if (c == 2)
                    bad.region_starts = NULL;
                if (c == 3)
                {
                    bad.start_regions = &floor;
                    bad.start_region_count = 1;
                }
                litryn_paragraph_optimizer_request o = q;
                o.flow = &bad;
                litryn_paragraph_optimizer_report refused = {0};
                CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &o, &refused) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      !refused.result);
            }
            /* Every allocation failure leaves nothing behind. */
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_report probe;
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                      LITRYN_OK &&
                  probe.result);
            const size_t sites = memory.attempts;
            litryn_paragraph_optimizer_destroy(probe.result);
            for (size_t fail = 1; fail <= sites; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                      LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memory.live_count && !memory.metadata_error);
            }
        }
        litryn_paragraph_optimizer_destroy(report.result);
        cleanup(&s);
    }
    puts("PASS span bands: balanced bands before spans against composing them alone at every "
         "extent, spans first (over columns a unit apart too), last, past a frame, two in a "
         "band, at the right, the final band balanced; reuse and the "
         "complete traversal equal to cold");
    return true;
}

/* LANGUAGE §7: a region's top drops the before-space but its kept part, except after an
 * explicit page break (transition 3), satisfied or not, and at the first region of a flow that
 * opens a page; spacing never crosses a region's end,
 * and in the virtual overset suffix it accumulates. Literal positions; cold equals reuse. */
static bool region_top_spacing(void)
{
    /* Lines are 20 high. Regions 0 and 1 share a frame on one page; 2 starts a frame, 3 a page. */
    const litryn_paragraph_region regions[] = {{55, 50}, {55, 50}, {55, 50}, {55, 50}};
    const unsigned char starts[] = {3, 0, 1, 3};

    static const struct
    {
        unsigned char transitions[3];
        litryn_layout_unit before[3], after, kept;
        size_t region_count;
        bool keep, opens_page;
        size_t region[3];
        litryn_layout_unit start[3];
    } cases[] = {
        /* Column top, then a before-space wider than the rest of the region: cut, then dropped. */
        {{0, 0, 0}, {7, 7, 7}, 0, 0, 4, false, false, {0, 0, 1}, {0, 27, 0}},
        /* Column and frame breaks drop it; a page break keeps it. */
        {{0, 1, 0}, {7, 7, 7}, 0, 0, 4, false, false, {0, 1, 1}, {0, 0, 27}},
        {{0, 2, 0}, {7, 7, 7}, 0, 0, 4, false, false, {0, 2, 2}, {0, 0, 27}},
        {{0, 3, 0}, {7, 7, 7}, 0, 0, 4, false, false, {0, 3, 4}, {0, 7, 0}},
        /* A page break the position already satisfies keeps it too. */
        {{3, 0, 0}, {7, 7, 7}, 0, 0, 4, false, false, {0, 1, 1}, {7, 0, 27}},
        /* A region's top keeps the kept part, a paragraph box's top inset, however the paragraph
         * comes to stand there: its space reaches the region's end, or its line does not fit below
         * it. */
        {{0, 0, 0}, {7, 7, 7}, 0, 2, 4, false, false, {0, 0, 1}, {2, 29, 2}},
        {{0, 0, 0}, {7, 3, 3}, 0, 2, 4, false, false, {0, 0, 1}, {2, 25, 2}},
        /* No region holds the line below that part: it stands there past the region's end. One
         * that part alone fills keeps none of it. */
        {{0, 0, 0}, {35, 35, 35}, 0, 35, 4, false, false, {0, 1, 2}, {35, 35, 35}},
        {{0, 0, 0}, {60, 60, 60}, 0, 60, 4, false, false, {1, 2, 3}, {0, 0, 0}},
        /* After-space is cut at the region's end; the next paragraph starts at the next top. */
        {{0, 0, 0}, {0, 7, 7}, 40, 0, 4, false, false, {0, 1, 1}, {0, 0, 27}},
        /* A keep moves the paragraph to the next region's top, where its space is dropped. */
        {{0, 0, 0}, {7, 7, 7}, 0, 0, 4, true, false, {0, 1, 1}, {0, 0, 27}},
        /* A paginate's text opens its page: the first region's top keeps the space, the next
         * region's drops it. */
        {{0, 0, 0}, {7, 7, 7}, 0, 0, 4, false, true, {0, 1, 1}, {7, 0, 27}},
        {{0, 0, 0}, {7, 7, 7}, 40, 0, 4, false, true, {0, 1, 1}, {7, 0, 27}},
        /* A frame break to a later page's top drops it there. */
        {{0, 2, 0}, {7, 7, 7}, 0, 0, 4, false, true, {0, 2, 2}, {7, 0, 27}},
        /* The virtual overset suffix has no top. */
        {{0, 0, 0}, {0, 7, 7}, 40, 0, 1, false, false, {0, 1, 1}, {0, 7, 34}},
    };

    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, "a\n\nb\n\nc", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
    static const unsigned char identity[] = "constant-native-height";
    q.reuse_identity = identity;
    q.reuse_identity_length = sizeof(identity);
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        litryn_paragraph_block_space space[3];
        litryn_layout_unit kept[3];
        for (size_t i = 0; i < 3; ++i)
        {
            space[i] = (litryn_paragraph_block_space){cases[k].before[i], i ? 0 : cases[k].after};
            kept[i] = cases[k].kept;
        }
        litryn_paragraph_keep keeps[3] = {{0}, {.with_next = true}, {0}};
        litryn_paragraph_flow flow = {.regions = regions,
                                      .region_count = cases[k].region_count,
                                      .spacing = space,
                                      .spacing_count = 3,
                                      .kept_before = cases[k].kept ? kept : NULL,
                                      .opens_page = cases[k].opens_page,
                                      .vertical = region_height,
                                      .region_starts = starts,
                                      .break_before = cases[k].transitions,
                                      .break_count = 3,
                                      .keeps = cases[k].keep ? keeps : NULL,
                                      .keep_count = cases[k].keep ? 3 : 0};
        q.flow = &flow;
        q.reuse = NULL;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view actual;
        CHECK(optimize(&q, &cold, &actual) && actual.line_count == 3);
        for (size_t i = 0; i < 3; ++i)
        {
            if (litryn_paragraph_optimizer_line_at(actual.result, i).flow.region !=
                    cases[k].region[i] ||
                litryn_paragraph_optimizer_line_at(actual.result, i).flow.block_start !=
                    cases[k].start[i])
                fprintf(stderr, "region top case %zu line %zu: region %zu at %lld\n", k, i,
                        litryn_paragraph_optimizer_line_at(actual.result, i).flow.region,
                        (long long)litryn_paragraph_optimizer_line_at(actual.result, i)
                            .flow.block_start);
            CHECK(litryn_paragraph_optimizer_line_at(actual.result, i).flow.region ==
                      cases[k].region[i] &&
                  litryn_paragraph_optimizer_line_at(actual.result, i).flow.block_start ==
                      cases[k].start[i]);
        }
        CHECK(differential(&q, true, false, NULL));
        /* One store across every case: a plan kept at another cursor is never placed wrongly. */
        q.reuse = reuse;
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                               &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                  value_fingerprint(&v) == value_fingerprint(&actual) && v.line_count == 3);
            for (size_t i = 0; i < 3; ++i)
                CHECK(litryn_paragraph_optimizer_line_at(v.result, i).flow.region ==
                          litryn_paragraph_optimizer_line_at(actual.result, i).flow.region &&
                      litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start ==
                          litryn_paragraph_optimizer_line_at(actual.result, i).flow.block_start);
            CHECK(!warm || r.reuse_hits == 3);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        litryn_paragraph_optimizer_destroy(cold.result);
    }
    /* The kept part is at most the before-space. */
    litryn_paragraph_block_space space[3] = {{2, 0}, {2, 0}, {2, 0}};
    const litryn_layout_unit kept[3] = {3, 0, 0};
    litryn_paragraph_flow flow = {.regions = regions,
                                  .region_count = 4,
                                  .spacing = space,
                                  .spacing_count = 3,
                                  .kept_before = kept,
                                  .vertical = region_height};
    q.flow = &flow;
    q.reuse = NULL;
    litryn_paragraph_optimizer_report refused = {0};
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.result);
    litryn_paragraph_reuse_destroy(reuse);
    cleanup(&s);
    puts("PASS region tops drop before-space except after a page break; spacing is cut at a "
         "region's end; reuse equals cold");
    return true;
}

/* First lines (LANGUAGE §4): litryn_paragraph_optimizer_first_lines gives each asked paragraph
 * the last candidate, to its first mandatory one, whose line from its start fits its first measure,
 * else its first. The oracle forces every such candidate in turn (first_line_ends) and reads the
 * composed first line's own overflow: the chosen one has none (unless it is the first and all
 * overflow), every later one has some; with unequal regions, as at the narrowest. Automatic hyphens
 * end a first line only where its style keeps the face (`hyphenated`: then the last of
 * every candidate that fits, else the first word end); an authored soft hyphen does either way, and
 * where its hyphen is wider than the word's rest the word's end fits after the soft hyphen
 * overflows: fit is not monotone. Over every width, justified and ragged,
 * either composer, with first indents; composing with the chosen breaks forced sets them and
 * searches the rest as the reference and the complete traversal do. */
enum
{
    FIRST_LINE_VARIANTS = 5
};

/* One variant of the first-line search's cases (each its own unit of the default mode). */
static bool first_line_breaks(unsigned variant)
{
    static const char text[] = "aa bbbb c dddddd e\xc2\xad"
                               "e f gggg hh iii jj k llll\n\nmm nnn o pp\\newline()q rr sss t";
    size_t forced_lines = 0, beyond = 0, hyphen_ends = 0, chosen_hyphens = 0;
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = variant >= 3 ? 25 : 5};
        /* Hyphens in dddddd (two), gggg and llll; an authored soft hyphen in e-e. */
        language l = {.words = {10, 10, 24, 41},
                      .lengths = {6, 6, 4, 4},
                      .boundaries = {12, 14, 26, 43},
                      .count = 4};
        spacing p = {.stretch = 30, .shrink = 10};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        CHECK(test_candidate_count(&s.tv) == 4);
        litryn_paragraph_region regions[12];
        const litryn_layout_unit indents[2] = {variant == 4 ? 10 : 5, 0};
        const litryn_layout_unit firsts[4] = {variant == 2   ? 15
                                              : variant == 4 ? -5
                                                             : 0,
                                              0, variant == 2 ? 20 : 0, 0};
        for (litryn_layout_unit width = 20; width <= 220; width += 3)
        {
            for (size_t i = 0; i < 12; ++i)
                regions[i] = (litryn_paragraph_region){width, 1000};
            size_t ends_forced[2] = {SIZE_MAX, SIZE_MAX};
            litryn_paragraph_flow flow = {.regions = regions,
                                          .region_count = 12,
                                          .vertical = region_height,
                                          .indents = indents,
                                          .indent_count = 2,
                                          .line_indents = firsts,
                                          .first_line_ends = ends_forced,
                                          .first_line_count = 2};
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, width);
            q.flow = &flow;
            q.line_oriented = variant == 3;
            if (variant == 1)
            {
                q.start_aligned = true;
                q.spacing_policy = NULL;
            }
            litryn_paragraph_first_line chosen[2] = {{.paragraph = 0}, {.paragraph = 1}};
            CHECK(litryn_paragraph_optimizer_first_lines(litryn_allocator_system(), &q, NULL,
                                                         chosen, 2) == LITRYN_OK);
            litryn_paragraph_optimizer_request forced = q;
            for (size_t pi = 0; pi < 2; ++pi)
            {
                /* Its candidates to its first mandatory break, in order, but automatic hyphens,
                 * which never end a first line: word ends and the authored soft hyphen, whose
                 * hyphen (25 wide in the last variants) can make it overflow where the word's
                 * end, after it, fits. */
                size_t boundaries[64], count = 0;
                const size_t start = litryn_typesetting_paragraph_at(&s.tv, pi).logical_start;
                for (size_t o = 0; o < test_records_in(&s.tv, LITRYN_PARAGRAPH_BREAKS, pi); ++o)
                {
                    const litryn_linebreak_opportunity opportunity = test_break_in(&s.tv, pi, o);
                    boundaries[count++] = opportunity.logical_boundary;
                    if (opportunity.kind == LITRYN_LINEBREAK_MANDATORY)
                        break;
                }
                size_t expected = SIZE_MAX, last_fit = SIZE_MAX;
                bool fitted = false;
                for (size_t k = 0; k < count; ++k)
                {
                    ends_forced[pi] = boundaries[k] - start;
                    litryn_paragraph_optimizer_report r;
                    litryn_paragraph_optimizer_view v;
                    CHECK(optimize(&forced, &r, &v));
                    const litryn_paragraph_optimizer_line read_line =
                        litryn_paragraph_optimizer_line_at(
                            v.result,
                            litryn_paragraph_optimizer_paragraph_at(v.result, pi).first_line);
                    const litryn_paragraph_optimizer_line *line = &read_line;
                    CHECK(line->selected.consumed_boundary == boundaries[k]);
                    ++forced_lines;
                    if (!line->overflow)
                    {
                        beyond += last_fit != SIZE_MAX ? k > last_fit + 1 : k > 0;
                        last_fit = k;
                        expected = boundaries[k];
                        fitted = true;
                    }
                    else if (!fitted && expected == SIZE_MAX)
                        expected = boundaries[k];
                    litryn_paragraph_optimizer_destroy(r.result);
                }
                ends_forced[pi] = SIZE_MAX;
                if (chosen[pi].end != expected)
                    fprintf(stderr,
                            "first line variant %u width %lld paragraph %zu: %zu, not %zu\n",
                            variant, (long long)width, pi, chosen[pi].end, expected);
                CHECK(chosen[pi].end == expected);
            }
            /* Where the first-line style keeps the face, automatic hyphens are candidates too: the
             * last of all that fits, else the first that is no automatic hyphen. */
            litryn_paragraph_first_line hyphened[2] = {{.paragraph = 0, .hyphenated = true},
                                                       {.paragraph = 1, .hyphenated = true}};
            CHECK(litryn_paragraph_optimizer_first_lines(litryn_allocator_system(), &q, NULL,
                                                         hyphened, 2) == LITRYN_OK);
            for (size_t pi = 0; pi < 2; ++pi)
            {
                size_t boundaries[64], count = 0;
                bool automatic[64] = {false};
                const size_t start = litryn_typesetting_paragraph_at(&s.tv, pi).logical_start;
                for (size_t o = 0; o < test_records_in(&s.tv, LITRYN_PARAGRAPH_BREAKS, pi); ++o)
                {
                    const litryn_linebreak_opportunity opportunity = test_break_in(&s.tv, pi, o);
                    boundaries[count++] = opportunity.logical_boundary;
                    if (opportunity.kind == LITRYN_LINEBREAK_MANDATORY)
                        break;
                }
                for (size_t c = 0; c < test_records_in(&s.tv, LITRYN_PARAGRAPH_HYPHENS, pi); ++c)
                {
                    const size_t boundary = test_candidate_in(&s.tv, pi, c).logical_boundary;
                    if (boundary >= boundaries[count - 1])
                        continue;
                    size_t at = count++;
                    while (at && boundaries[at - 1] > boundary)
                    {
                        boundaries[at] = boundaries[at - 1];
                        automatic[at] = automatic[at - 1];
                        --at;
                    }
                    boundaries[at] = boundary;
                    automatic[at] = true;
                }
                size_t expected = SIZE_MAX, first_word = SIZE_MAX;
                for (size_t k = 0; k < count; ++k)
                {
                    if (!automatic[k] && first_word == SIZE_MAX)
                        first_word = boundaries[k];
                    ends_forced[pi] = boundaries[k] - start;
                    litryn_paragraph_optimizer_report r;
                    litryn_paragraph_optimizer_view v;
                    CHECK(optimize(&forced, &r, &v));
                    const litryn_paragraph_optimizer_line read_line =
                        litryn_paragraph_optimizer_line_at(
                            v.result,
                            litryn_paragraph_optimizer_paragraph_at(v.result, pi).first_line);
                    const litryn_paragraph_optimizer_line *line = &read_line;
                    CHECK(line->selected.consumed_boundary == boundaries[k]);
                    if (!line->overflow)
                    {
                        expected = boundaries[k];
                        hyphen_ends += automatic[k];
                    }
                    litryn_paragraph_optimizer_destroy(r.result);
                }
                ends_forced[pi] = SIZE_MAX;
                expected = expected == SIZE_MAX ? first_word : expected;
                if (hyphened[pi].end != expected)
                    fprintf(stderr,
                            "hyphenated first line variant %u width %lld paragraph %zu: %zu, "
                            "not %zu\n",
                            variant, (long long)width, pi, hyphened[pi].end, expected);
                CHECK(hyphened[pi].end == expected);
                chosen_hyphens += hyphened[pi].end != chosen[pi].end;
            }
            /* Both forced: the rest is searched as usual, every route alike. */
            for (size_t pi = 0; pi < 2; ++pi)
                ends_forced[pi] =
                    chosen[pi].end - litryn_typesetting_paragraph_at(&s.tv, pi).logical_start;
            litryn_paragraph_optimizer_report cold;
            litryn_paragraph_optimizer_view v;
            CHECK(optimize(&q, &cold, &v));
            for (size_t pi = 0; pi < 2; ++pi)
                CHECK(
                    litryn_paragraph_optimizer_line_at(
                        v.result, litryn_paragraph_optimizer_paragraph_at(v.result, pi).first_line)
                        .selected.consumed_boundary == chosen[pi].end);
            CHECK(differential(&q, true, false, NULL));
            litryn_paragraph_optimizer_report complete;
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      litryn_allocator_system(), &q,
                      &(litryn_paragraph_interactive_options){
                          .spacing_intrinsic = q.spacing_policy ? intrinsic : NULL,
                          .spacing_intrinsic_user = &p,
                          .complete_traversal = true},
                      &complete) == LITRYN_OK &&
                  complete.result);
            litryn_paragraph_optimizer_view c;
            CHECK(litryn_paragraph_optimizer_get(complete.result, &c) == LITRYN_OK &&
                  value_fingerprint(&c) == value_fingerprint(&v));
            litryn_paragraph_optimizer_destroy(complete.result);
            litryn_paragraph_optimizer_destroy(cold.result);
        }
        /* Unequal measures: chosen at the narrowest region's, wherever the paragraph lands. */
        regions[3].measure = 77;
        litryn_paragraph_flow unequal = {
            .regions = regions, .region_count = 12, .vertical = region_height};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 80);
        q.flow = &unequal;
        litryn_paragraph_first_line chosen = {.paragraph = 0};
        CHECK(litryn_paragraph_optimizer_first_lines(litryn_allocator_system(), &q, NULL, &chosen,
                                                     1) == LITRYN_OK);
        for (size_t i = 0; i < 12; ++i)
            regions[i].measure = 77;
        litryn_paragraph_first_line narrow = {.paragraph = 0};
        CHECK(litryn_paragraph_optimizer_first_lines(litryn_allocator_system(), &q, NULL, &narrow,
                                                     1) == LITRYN_OK &&
              narrow.end == chosen.end);
        cleanup(&s);
    }
    /* With the 25-wide hyphen, some width fits past a candidate that overflows. */
    CHECK(variant < 3 || beyond > 0);
    /* Where the face is kept, some first line ends at an automatic hyphen. */
    CHECK(hyphen_ends > 0 && chosen_hyphens > 0);
    printf("PASS first lines, variant %u: the last fitting candidate over %zu forced lines (%zu "
           "past an overflowing one; %zu chosen otherwise with automatic hyphens), forced breaks "
           "searched alike by every route\n",
           variant, forced_lines, beyond, chosen_hyphens);
    return true;
}

/* First and end indents (LANGUAGE §4): a paragraph's first line, the one from its start, takes
 * the region's measure less its indent and its first indent (signed), every later line less its
 * indent alone, through the uniform search, the exact flow search and either composer, each equal
 * to the complete reference. In a uniform flow a first-indent paragraph stays position-free: space
 * moving it keeps its plan. */
static bool first_line_indents(void)
{
    /* A forced line break mid-paragraph and at a paragraph's end: the line after it is not the
     * paragraph's first. */
    static const char text[] =
        "a bb c dd\\newline()e ff g\n\nhh i jj k ll m nn o\\newline()\n\npp q rr s tt u vv w";
    /* Per paragraph: its indent (its end indent included), then its first and end indents. */
    const litryn_layout_unit indents[3] = {0, 20, 5};
    const litryn_layout_unit lines[6] = {15, 0, -15, 5, 25, 5};
    for (unsigned variant = 0; variant < 4; ++variant)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {.stretch = 30, .shrink = 10};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_region regions[12];
        /* Tall regions: moving a paragraph never brings it to a region's top. */
        for (size_t i = 0; i < 12; ++i)
            regions[i] = (litryn_paragraph_region){60, 1000};
        if (variant == 1)
        {
            /* Unequal: the indexed search, lines past the first two at another measure. */
            regions[0].extent = 45;
            regions[1].measure = 50;
        }
        litryn_paragraph_block_space space[] = {{0, 7}, {4, 7}, {4, 0}};
        litryn_paragraph_flow flow = {.regions = regions,
                                      .region_count = 12,
                                      .spacing = space,
                                      .spacing_count = 3,
                                      .vertical = region_height,
                                      .indents = indents,
                                      .indent_count = 3,
                                      .line_indents = lines};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60);
        q.flow = &flow;
        q.line_oriented = variant == 2;
        if (variant == 3)
            q.spacing_policy = NULL;
        static const unsigned char identity[] = "constant-native-height";
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &cold, &v) && v.paragraph_count == 3);
        for (size_t pi = 0; pi < 3; ++pi)
        {
            const litryn_paragraph_optimizer_paragraph read_para =
                litryn_paragraph_optimizer_paragraph_at(v.result, pi);
            const litryn_paragraph_optimizer_paragraph *para = &read_para;
            CHECK(para->line_count > 1);
            for (size_t k = 0; k < para->line_count; ++k)
            {
                const litryn_paragraph_optimizer_line read_line =
                    litryn_paragraph_optimizer_line_at(v.result, para->first_line + k);
                const litryn_paragraph_optimizer_line *line = &read_line;
                const litryn_layout_unit expected =
                    regions[line->flow.region].measure - indents[pi] - (k ? 0 : lines[2 * pi]);
                if (line->selected.measure != expected)
                    fprintf(stderr, "first indent variant %u paragraph %zu line %zu: %lld\n",
                            variant, pi, k, (long long)line->selected.measure);
                CHECK(line->selected.measure == expected);
            }
        }
        CHECK(differential(&q, true, false, NULL));
        /* The complete traversal selects the same lines. */
        litryn_paragraph_optimizer_report complete;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                          .spacing_intrinsic_user = &p,
                                                          .complete_traversal = true},
                  &complete) == LITRYN_OK &&
              complete.result);
        litryn_paragraph_optimizer_view c;
        CHECK(litryn_paragraph_optimizer_get(complete.result, &c) == LITRYN_OK &&
              value_fingerprint(&c) == value_fingerprint(&v));
        litryn_paragraph_optimizer_destroy(complete.result);
        /* Reuse equals cold; space after the first paragraph moves the others, whose plans a
         * uniform flow keeps (position-free), while unequal regions compose them again. */
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
        q.reuse = reuse;
        for (unsigned warm = 0; warm < 3; ++warm)
        {
            if (warm == 2)
                space[0].after = 15;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view z;
            /* The index, which a uniform flow's position-free plans need. */
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      litryn_allocator_system(), &q,
                      &(litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                              .spacing_intrinsic_user = &p},
                      &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &z) == LITRYN_OK);
            if (warm < 2)
                CHECK(value_fingerprint(&z) == value_fingerprint(&v));
            if (warm == 1)
                CHECK(r.reuse_hits == 3);
            /* Position-free: the next paragraphs' plans move unchanged; the first's key holds the
             * space after it. */
            if (warm == 2 && variant != 1 && variant != 2 &&
                (r.reuse_hits != 2 || r.reuse_misses != 1))
                fprintf(stderr, "first indent variant %u moved: %zu hits, %zu misses\n", variant,
                        r.reuse_hits, r.reuse_misses);
            if (warm == 2 && variant != 1 && variant != 2)
                CHECK(r.reuse_hits == 2 && r.reuse_misses == 1);
            if (warm == 2)
            {
                q.reuse = NULL;
                litryn_paragraph_optimizer_report moved;
                litryn_paragraph_optimizer_view m;
                CHECK(optimize(&q, &moved, &m) && value_fingerprint(&m) == value_fingerprint(&z));
                litryn_paragraph_optimizer_destroy(moved.result);
                q.reuse = reuse;
            }
            litryn_paragraph_optimizer_destroy(r.result);
        }
        space[0].after = 7;
        q.reuse = NULL;
        litryn_paragraph_reuse_destroy(reuse);
        litryn_paragraph_optimizer_destroy(cold.result);
        /* Refused: a first line before the region's start, an end indent the indent does not
         * hold, indents of lines without indents. */
        const litryn_layout_unit past[6] = {-1, 0, 0, 0, 0, 0};
        const litryn_layout_unit wide[6] = {0, 1, 0, 0, 0, 0};
        const litryn_layout_unit *refusals[] = {past, wide, lines};
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_paragraph_flow bad = flow;
            bad.line_indents = refusals[k];
            if (k == 2)
            {
                bad.indents = NULL;
                bad.indent_count = 0;
            }
            q.flow = &bad;
            litryn_paragraph_optimizer_report refused = {0};
            CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &refused) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  !refused.result);
        }
        cleanup(&s);
    }
    puts("PASS first and end indents: the first line's own measure in the uniform, exact and "
         "line searches, equal to the reference; position-free plans move unchanged");
    return true;
}

static bool explicit_region_transitions(void)
{
    const litryn_paragraph_region regions[] = {{55, 40}, {35, 60}, {65, 40}, {45, 60}};
    /* The flow begins in a region that starts no group or section, as a later chunk of a thread
     * may, so frame and page transitions leave it; a region transition there is satisfied. */
    unsigned char starts[] = {0, 0, 1, 3};
    const litryn_paragraph_block_space space = {5, 2};
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, "a b c d e f", 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.line_oriented = mode != 0;
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
        static const unsigned char identity[] = "constant-native-height";
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        unsigned char transition = 0;
        litryn_paragraph_flow flow = {.regions = regions,
                                      .region_count = 4,
                                      .spacing = &space,
                                      .spacing_count = 1,
                                      .vertical = region_height,
                                      .region_starts = starts,
                                      .break_before = &transition,
                                      .break_count = 1};
        litryn_paragraph_start_region floors[2] = {{0, 0}, {0, 0}};
        q.flow = &flow;
        /* Independently specified destination for each initial transition; the
         * complete-path oracle receives the physical suffix directly, with no
         * transition algorithm or new production helper in the oracle. */
        const size_t destination[] = {0, 0, 2, 3, 3, 4, 2, 4, 3, 0};
        for (size_t scenario = 0; scenario < 10; ++scenario)
        {
            /* Scenario 9: the first region starts a section, so a section break there stays. */
            transition = (unsigned char)(scenario < 4 ? scenario : scenario == 9 ? 3 : 2);
            starts[0] = scenario == 9 ? 3 : 0;
            starts[2] = scenario >= 4 && scenario < 9 ? 0 : 1;
            starts[3] = scenario == 5 ? 0 : 3;
            flow.start_regions = NULL;
            flow.start_region_count = 0;
            if (scenario >= 6 && scenario < 9)
            {
                floors[0].region = scenario == 7 ? 4 : 2;
                flow.start_regions = floors;
                flow.start_region_count = 1;
                transition = scenario == 8 ? 3 : 0;
                starts[2] = 1;
                starts[3] = 3;
            }
            q.reuse = NULL;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view actual;
            CHECK(optimize(&q, &r, &actual) && actual.line_count && actual.line_count <= 16);
            const size_t first = destination[scenario];
            CHECK(litryn_paragraph_optimizer_line_at(actual.result, 0).flow.region >= first);
            litryn_paragraph_flow reference = flow;
            reference.regions = first < 4 ? regions + first : NULL;
            reference.region_count = 4 - first;
            /* Only whether a page break precedes the suffix's top, which keeps the space. */
            static const unsigned char page_break = 3;
            reference.break_before = transition == 3 ? &page_break : NULL;
            reference.break_count = transition == 3;
            reference.region_starts = NULL;
            reference.start_regions = NULL;
            reference.start_region_count = 0;
            litryn_paragraph_optimizer_request oracle = q;
            oracle.flow = &reference;
            if (first == 4)
                oracle.max_inline_advance = regions[3].measure;
            CHECK(exhaustive_from(&s, &oracle, &actual, first));
            CHECK(differential(&q, true, false, NULL));
            q.reuse = reuse;
            for (unsigned warm = 0; warm < 2; ++warm)
            {
                litryn_paragraph_optimizer_report hit;
                litryn_paragraph_optimizer_view v;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   NULL, &hit) == LITRYN_OK &&
                      hit.result);
                CHECK(litryn_paragraph_optimizer_get(hit.result, &v) == LITRYN_OK &&
                      value_fingerprint(&v) == value_fingerprint(&actual));
                for (size_t i = 0; i < v.line_count; ++i)
                {
                    CHECK(
                        litryn_paragraph_optimizer_line_at(v.result, i).flow.region ==
                            litryn_paragraph_optimizer_line_at(actual.result, i).flow.region &&
                        litryn_paragraph_optimizer_line_at(v.result, i).flow.block_start ==
                            litryn_paragraph_optimizer_line_at(actual.result, i).flow.block_start);
                }
                CHECK(hit.reuse_hits == (warm ? 1u : 0u));
                litryn_paragraph_optimizer_destroy(hit.result);
            }
            litryn_paragraph_optimizer_destroy(r.result);
        }
        q.reuse = NULL;
        litryn_paragraph_optimizer_report marker;
        memset(&marker, 0x5a, sizeof(marker));
        for (unsigned invalid = 0; invalid < 5; ++invalid)
        {
            flow.break_before = invalid == 0 ? NULL : &transition;
            flow.break_count = invalid == 1 ? 0 : invalid == 2 ? 2 : 1;
            transition = invalid == 3 ? 6 : 1;
            starts[0] = invalid == 4 ? 16 : 3;
            litryn_paragraph_optimizer_report unchanged = marker;
            test_allocator_state memory = {0};
            CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q,
                                                               NULL, &unchanged) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(!memcmp(&unchanged, &marker, sizeof(marker)) && !memory.attempts);
        }
        flow.break_before = NULL;
        flow.break_count = 0;
        starts[0] = 3;
        /* No list, none in it, one paragraph's twice, one past the last, a region past the last and
         * none. */
        for (unsigned invalid = 0; invalid < 6; ++invalid)
        {
            floors[0] = floors[1] = (litryn_paragraph_start_region){
                .paragraph = invalid == 3, .region = invalid == 4 ? 5 : invalid != 5};
            flow.start_regions = invalid == 0 ? NULL : floors;
            flow.start_region_count = invalid == 1 ? 0 : invalid == 2 ? 2 : 1;
            litryn_paragraph_optimizer_report unchanged = marker;
            test_allocator_state memory = {0};
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &unchanged) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(!memory.attempts && !memcmp(&marker, &unchanged, sizeof(marker)));
        }
        starts[0] = 3;
        litryn_paragraph_reuse_destroy(reuse);
        cleanup(&s);
    }
    puts("PASS explicit region/group/section transitions: independent suffix oracle, spacing, "
         "overset and reuse dependencies");
    return true;
}

/* Keeps over regions of 20-unit lines (LANGUAGE §6). 0: widows 2 with orphans 2, no line to give,
 * moves the paragraph on. 1: orphans 2 in a region of one line stand aside. 2: keep-with-next
 * moves both paragraphs on. 3: a widow in a region of one line stands aside. 4: after a page
 * break, the same. 5: widows 2 with orphans 0 takes a line from the region before. */
static bool kept_regions(void)
{
    /* Per scenario, each line's region and top. */
    static const struct
    {
        size_t floor, region[5];
        litryn_layout_unit top[5];
    } expected[] = {
        {1, {1, 1, 1}, {0, 20, 40}},
        {0, {0, 1, 1}, {0, 0, 20}},
        {1, {1, 1, 1, 1, 1}, {0, 20, 40, 60, 80}},
        {0, {0, 0, 1}, {0, 20, 0}},
        {0, {1, 1, 2}, {0, 20, 0}},
        {0, {0, 1, 1}, {0, 0, 20}},
    };

    for (unsigned scenario = 0; scenario < 6; ++scenario)
    {
        setup s = {0};
        backend b = {.concat = true};
        language l = {0};
        spacing p = {0};
        const char *text = scenario == 2 ? "a\\newline()b\n\nc\\newline()d\\newline()e"
                                         : "a\\newline()b\\newline()c";
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const litryn_paragraph_region regions[] = {{35, scenario == 1 ? 20 : 40},
                                                   {65, scenario == 3   ? 20
                                                        : scenario == 4 ? 40
                                                                        : 100},
                                                   {45, 20},
                                                   {55, 100}};
        litryn_paragraph_keep keeps[2] = {{0}};
        keeps[0].minimum_after = scenario == 0 || scenario >= 3 ? 2 : 0;
        keeps[0].minimum_before = scenario <= 1 || scenario == 3 ? 2 : 0;
        keeps[0].with_next = scenario == 2;
        litryn_paragraph_flow flow = {.regions = regions,
                                      .region_count = scenario == 4 ? 4 : 2,
                                      .vertical = region_height,
                                      .keeps = keeps,
                                      .keep_count = scenario == 2 ? 2 : 1};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 35);
        /* The first region begins no page, so the page break leaves it (LANGUAGE §7: one
         * already satisfied does nothing). */
        const unsigned char starts[] = {0, 3, 0, 3};
        const unsigned char page_break = 3;
        if (scenario == 4)
        {
            flow.region_starts = starts;
            flow.break_before = &page_break;
            flow.break_count = 1;
        }
        q.flow = &flow;
        for (unsigned composer = 0; composer < 2; ++composer)
        {
            q.line_oriented = composer != 0;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(optimize(&q, &r, &v) && v.line_count == (scenario == 2 ? 5u : 3u));
            CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).start_region_floor ==
                  expected[scenario].floor);
            for (size_t n = 0; n < v.line_count; ++n)
            {
                const size_t region = expected[scenario].region[n];
                CHECK(litryn_paragraph_optimizer_line_at(v.result, n).flow.region == region &&
                      litryn_paragraph_optimizer_line_at(v.result, n).flow.block_start ==
                          expected[scenario].top[n] &&
                      litryn_paragraph_optimizer_line_at(v.result, n).selected.measure ==
                          regions[region].measure);
            }
            CHECK(differential(&q, true, false, NULL));
            {
                litryn_paragraph_reuse *store;
                CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &store) ==
                      LITRYN_OK);
                static const unsigned char identity[] = "fixed-height-keep";
                q.reuse = store;
                q.reuse_identity = identity;
                q.reuse_identity_length = sizeof(identity);
                for (unsigned warm = 0; warm < 2; ++warm)
                {
                    litryn_paragraph_optimizer_report saved;
                    litryn_paragraph_optimizer_view actual;
                    CHECK(litryn_paragraph_optimizer_build_interactive(
                              litryn_allocator_system(), &q, NULL, &saved) == LITRYN_OK &&
                          saved.result);
                    CHECK(litryn_paragraph_optimizer_get(saved.result, &actual) == LITRYN_OK &&
                          value_fingerprint(&actual) == value_fingerprint(&v) &&
                          saved.reuse_hits == (warm ? flow.keep_count : 0u));
                    /* Warm, a paragraph a keep moved is searched again where it starts before
                     * the keep moves it; one no keep moves is found whole. */
                    const bool moved = expected[scenario].floor || scenario == 5;
                    CHECK(warm && !moved ? saved.work.edges == 0 : saved.work.edges > 0);
                    litryn_paragraph_optimizer_destroy(saved.result);
                }
                /* Changing the constraints must re-evaluate placement, even
                 * when all text, widths and stored selected plans are equal. */
                const litryn_paragraph_keep original_keeps[2] = {keeps[0], keeps[1]};
                memset(keeps, 0, sizeof(keeps));
                litryn_paragraph_optimizer_report changed;
                litryn_paragraph_optimizer_view changed_view;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   NULL, &changed) == LITRYN_OK &&
                      changed.result);
                CHECK(litryn_paragraph_optimizer_get(changed.result, &changed_view) == LITRYN_OK &&
                      litryn_paragraph_optimizer_line_at(changed_view.result, 0).flow.region ==
                          (scenario == 4 ? 1u : 0u) &&
                      litryn_paragraph_optimizer_paragraph_at(changed_view.result, 0)
                              .start_region_floor == 0);
                q.reuse = NULL;
                litryn_paragraph_optimizer_report fresh;
                litryn_paragraph_optimizer_view fresh_view;
                CHECK(optimize(&q, &fresh, &fresh_view) &&
                      value_fingerprint(&fresh_view) == value_fingerprint(&changed_view));
                litryn_paragraph_optimizer_destroy(fresh.result);
                litryn_paragraph_optimizer_destroy(changed.result);
                memcpy(keeps, original_keeps, sizeof(keeps));
                litryn_paragraph_reuse_destroy(store);
            }
            if (scenario == 2 && !composer)
            {
                test_allocator_state memory = {0};
                litryn_paragraph_optimizer_report probe;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                          LITRYN_OK &&
                      probe.result);
                const size_t attempts = memory.attempts;
                litryn_paragraph_optimizer_destroy(probe.result);
                litryn_paragraph_optimizer_report marker;
                memset(&marker, 0x5a, sizeof(marker));
                for (size_t fail = 1; fail <= attempts; ++fail)
                {
                    memory.fail_on_attempt = memory.attempts + fail;
                    probe = marker;
                    CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q,
                                                           &probe) == LITRYN_ERROR_OUT_OF_MEMORY &&
                          !memcmp(&probe, &marker, sizeof(marker)) && !memory.live_count &&
                          !memory.metadata_error);
                }
            }
            litryn_paragraph_optimizer_destroy(r.result);
        }
        for (unsigned invalid = 0; invalid < 4; ++invalid)
        {
            flow.keeps = invalid == 0 ? NULL : keeps;
            flow.keep_count = invalid == 1 ? 0 : invalid == 2 ? 3 : 1;
            keeps[0].minimum_after = invalid == 3 ? 9 : 2;
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_report marker;
            memset(&marker, 0x5a, sizeof(marker));
            litryn_paragraph_optimizer_report unchanged = marker;
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &unchanged) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  !memory.attempts && !memcmp(&marker, &unchanged, sizeof(marker)));
        }
        cleanup(&s);
    }
    puts("PASS strict keep groups and finite split minima: real-width recomposition, virtual "
         "overset, exact reuse, allocation refusal");
    return true;
}

/* A text in regions of one measure round blocks, and where each of its lines stands: its region,
 * its top there and, beside a block, its stretch. */
typedef struct placed_text
{
    const char *text;
    litryn_layout_unit measure, extent;
    size_t regions;
    litryn_paragraph_wrap wraps[3]; /* As many as have a width. */
    litryn_paragraph_keep keeps[4]; /* None where the first asks nothing. */
    size_t every;                   /* A hyphen may part a word every so many letters, */
    litryn_u32 limit;               /* at the end of this many lines in a row; none for zero. */
    bool searched;                  /* Line by line it breaks elsewhere, and is not set so. */
    litryn_u64 overflow;
    const char *gave; /* As rest_case tells it. */
    size_t lines;

    struct
    {
        size_t region;
        litryn_layout_unit top, left, right;
    } line[10];
} placed_text;

/* Every build, one that takes its plans from a store too, sets the lines there, by the paragraph
 * and line by line. */
static bool text_placed(const placed_text *is)
{
    for (unsigned oriented = 0; oriented < (is->searched ? 1 : 2); ++oriented)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        size_t every = is->every;
        spacing p = {0};
        CHECK(prepare(&s, is->text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(discover(&s, provide_every, &every));
        litryn_paragraph_region regions[6];
        CHECK(is->regions <= 6);
        for (size_t r = 0; r < is->regions; ++r)
            regions[r] = (litryn_paragraph_region){is->measure, is->extent};
        size_t wraps = 0;
        while (wraps < 3 && is->wraps[wraps].right)
            ++wraps;
        const bool keeps = is->keeps[0].minimum_after || is->keeps[0].with_next;
        const litryn_paragraph_flow flow = {.regions = regions,
                                            .region_count = is->regions,
                                            .vertical = region_height,
                                            .keeps = keeps ? is->keeps : NULL,
                                            .keep_count = keeps ? s.tv.paragraph_count : 0,
                                            .wraps = wraps ? is->wraps : NULL,
                                            .wrap_count = wraps};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, is->measure);
        q.flow = &flow;
        q.scoring.hyphenate_limit = is->limit;
        q.line_oriented = oriented;
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v));
        bool same = v.line_count == is->lines && v.totals->overflow == is->overflow;
        for (size_t n = 0; n < v.line_count && n < is->lines; ++n)
        {
            const litryn_paragraph_flow_line at =
                litryn_paragraph_optimizer_line_at(v.result, n).flow;
            same = same && at.region == is->line[n].region && at.block_start == is->line[n].top &&
                   at.left == is->line[n].left && at.right == is->line[n].right;
        }
        for (size_t n = 0; !same && n < v.line_count; ++n)
        {
            const litryn_paragraph_flow_line at =
                litryn_paragraph_optimizer_line_at(v.result, n).flow;
            fprintf(stderr, "%s: line %zu in region %zu at %lld, %lld to %lld; overflow %llu\n",
                    is->text, n, at.region, (long long)at.block_start, (long long)at.left,
                    (long long)at.right, (unsigned long long)v.totals->overflow);
        }
        char gave[32] = "";
        for (size_t i = 0, held = 0; i < v.paragraph_count; ++i)
        {
            const unsigned way = litryn_paragraph_optimizer_paragraph_at(v.result, i).gave;
            if (way)
                held +=
                    (size_t)snprintf(gave + held, sizeof(gave) - held, "%s%zu%s", held ? " " : "",
                                     i, way & LITRYN_PARAGRAPH_GAVE_ROOM ? "o" : "");
        }
        if (strcmp(gave, is->gave ? is->gave : "") != 0)
            fprintf(stderr, "%s: %s gave way, not %s\n", is->text, gave, is->gave ? is->gave : "");
        same = same && !strcmp(gave, is->gave ? is->gave : "");
        CHECK(same && differential(&q, true, false, NULL));
        static const unsigned char identity[] = "placed-text";
        litryn_paragraph_reuse *store;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &store) == LITRYN_OK);
        q.reuse = store;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report kept;
            litryn_paragraph_optimizer_view w;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                               &kept) == LITRYN_OK &&
                  kept.result);
            CHECK(litryn_paragraph_optimizer_get(kept.result, &w) == LITRYN_OK &&
                  value_fingerprint(&w) == value_fingerprint(&v) &&
                  (warm ? kept.reuse_hits >= s.tv.paragraph_count : !kept.reuse_hits));
            litryn_paragraph_optimizer_destroy(kept.result);
        }
        litryn_paragraph_reuse_destroy(store);
        litryn_paragraph_optimizer_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

/* A paragraph's run shorter than its keeps ask stands where its group opened at the top of its
 * region and would stand no better in the next (LANGUAGE §6), whichever region the run is in: a
 * line alone in a region, and a paragraph's first line under the one kept with it, short for its
 * orphans or its widows. A widow takes a line that stands in a later stretch beside a wrap. */
static bool short_runs_stand(void)
{
#define SEVEN "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\\newline()g\n\n"

    static const placed_text cases[] = {
        {.text = "a\\newline()b\\newline()c\\newline()Q\\newline()d\\newline()e",
         .extent = 50,
         .keeps = {{2, 2, 0, false}},
         .lines = 6,
         .line = {{0, 0, 0, 0},
                  {0, 20, 0, 0},
                  {1, 0, 0, 0},
                  {2, 0, 0, 0},
                  {3, 0, 0, 0},
                  {3, 20, 0, 0}}},
        {.text = SEVEN "h\\newline()i\\newline()j",
         .extent = 80,
         .keeps = {{2, 2, 1, false}, {2, 2, 0, false}},
         .lines = 10,
         .line = {{0, 0, 0, 0},
                  {0, 20, 0, 0},
                  {0, 40, 0, 0},
                  {0, 60, 0, 0},
                  {1, 0, 0, 0},
                  {1, 20, 0, 0},
                  {1, 40, 0, 0},
                  {1, 60, 0, 0},
                  {2, 0, 0, 0},
                  {2, 20, 0, 0}}},
        {.text = SEVEN "h\\newline()i",
         .extent = 80,
         .keeps = {{2, 2, 1, false}, {0, 2, 0, false}},
         .lines = 9,
         .line = {{0, 0, 0, 0},
                  {0, 20, 0, 0},
                  {0, 40, 0, 0},
                  {0, 60, 0, 0},
                  {1, 0, 0, 0},
                  {1, 20, 0, 0},
                  {1, 40, 0, 0},
                  {1, 60, 0, 0},
                  {2, 0, 0, 0}}},
        {.text = "a\\newline()b\\newline()c\\newline()d\\newline()e",
         .extent = 60,
         .wraps = {{0, 40, 60, 25, 35, false}},
         .keeps = {{2, 2, 0, false}},
         .lines = 5,
         .line = {{0, 0, 0, 0}, {0, 20, 0, 0}, {0, 40, 0, 25}, {1, 0, 0, 0}, {1, 20, 0, 0}}},
    };

#undef SEVEN

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        placed_text is = cases[i];
        is.measure = 60;
        is.regions = 6;
        CHECK(text_placed(&is));
    }
    puts("PASS short runs stand where their group could stand no better: a line alone in a region, "
         "a first line under the one kept with it, a widow's line from a row beside a wrap");
    return true;
}

/* A line whose first word, or its part up to where it may break, is wider than a stretch beside a
 * block goes on to the next stretch that holds it, below the block, or to the next region; one as
 * wide as the region holds what the region does. Where none in a region holds the first line of
 * its text, that stands in the first stretch there (LANGUAGE "Text wrap"). */
static bool words_go_on(void)
{
#define NEXT "\\newline()"

    static const placed_text cases[] = {
        /* The row's second stretch, and the line after it below the row. */
        {.text = "a" NEXT "bbbbb" NEXT "cc",
         .regions = 1,
         .wraps = {{0, 20, 60, 30, 45, false}},
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 20, 45, 100}, {0, 40, 0, 30}}},
        /* A row's next line takes the stretch after one too narrow for it. */
        {.text = "a" NEXT "bbb" NEXT "cccc",
         .regions = 1,
         .wraps = {{0, 20, 40, 30, 32, false}, {0, 20, 40, 57, 60, false}},
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 20, 0, 30}, {0, 20, 60, 100}}},
        /* Below the block. */
        {.text = "a" NEXT "bbbbbbb" NEXT "cc",
         .regions = 1,
         .wraps = {{0, 20, 60, 30, 45, false}},
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 60, 0, 0}, {0, 80, 0, 0}}},
        /* Where the first of two blocks ends. */
        {.text = "a" NEXT "bbbbbbb",
         .regions = 1,
         .wraps = {{0, 20, 60, 0, 30, false}, {0, 20, 50, 60, 100, false}},
         .lines = 2,
         .line = {{0, 0, 0, 0}, {0, 50, 30, 100}}},
        /* The part of the word before its break, alone in the stretch, and its rest beside it. */
        {.text = "a" NEXT "bb\u00adbbbbb",
         .regions = 1,
         .wraps = {{0, 20, 60, 30, 45, false}},
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 20, 0, 30}, {0, 20, 45, 100}}},
        /* The next region, where the block takes it below the top of one that ends this one. */
        {.text = "a" NEXT "bb",
         .regions = 2,
         .wraps = {{0, 20, 60, 0, 100, false}, {0, 45, 55, 0, 50, true}},
         .lines = 2,
         .line = {{0, 0, 0, 0}, {1, 0, 0, 0}}},
        /* The next region, where the block goes down to the foot of this one. */
        {.text = "a" NEXT "bbbbbbb",
         .regions = 2,
         .wraps = {{0, 20, 100, 30, 45, false}},
         .lines = 2,
         .line = {{0, 0, 0, 0}, {1, 0, 0, 0}}},
        /* One region further at the most: at its top, in the first stretch. */
        {.text = "a" NEXT "bbbbbbb" NEXT "cc",
         .regions = 3,
         .wraps = {{0, 20, 100, 30, 45, false}, {1, 0, 100, 30, 45, false}},
         .overflow = 40,
         .lines = 3,
         .line = {{0, 0, 0, 0}, {1, 0, 0, 30}, {1, 0, 45, 100}}},
        /* A region's first line looks down all of it first. */
        {.text = "bbbbbbb",
         .regions = 2,
         .wraps = {{0, 0, 40, 30, 45, false}, {0, 40, 80, 40, 60, false}},
         .lines = 1,
         .line = {{0, 80, 0, 0}}},
        /* A third hyphen in a row is barred, so the rest of its word goes on whole. */
        {.text = "aaaaaaaa bbbbbbbbbbbb",
         .regions = 1,
         .wraps = {{0, 40, 80, 30, 60, false}},
         .every = 2,
         .limit = 2,
         .searched = true,
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 20, 0, 0}, {0, 80, 0, 0}}},
        /* A word wider than the region stands across it, below the block. */
        {.text = "a" NEXT "bbbbbbbbbbbb",
         .regions = 2,
         .wraps = {{0, 20, 60, 30, 45, false}},
         .overflow = 20,
         .lines = 2,
         .line = {{0, 0, 0, 0}, {0, 60, 0, 0}}},
    };

#undef NEXT

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        placed_text is = cases[i];
        is.measure = is.extent = 100;
        CHECK(text_placed(&is));
    }
    puts("PASS a word goes on to a stretch that holds it: in its row, below a block, in the next "
         "region; one no stretch of a region holds stands at its top");
    return true;
}

/* What no column has room for beside its blocks stands there all the same: a line over them, and
 * paragraphs kept together apart. */
static bool blocks_leave_none(void)
{
#define NEXT "\\newline()"
#define KEPT \
    { \
        {0, 0, 1, false}, \
        { \
            0, 0, 1, false \
        } \
    }

    static const char six[] = "a" NEXT "b" NEXT "c" NEXT "d" NEXT "e" NEXT "f";
    static const char three[] = "a" NEXT "b" NEXT "c";
    static const char apart[] = "a\n\nb\n\nc";
    static const placed_text cases[] = {
        /* A block covers every column: the lines stand as if none did. */
        {.text = six,
         .regions = 2,
         .wraps = {{0, 0, 100, 0, 100, false}, {1, 0, 100, 0, 100, false}},
         .gave = "0o",
         .lines = 6,
         .line = {{0, 0, 0, 0},
                  {0, 20, 0, 0},
                  {0, 40, 0, 0},
                  {0, 60, 0, 0},
                  {0, 80, 0, 0},
                  {1, 0, 0, 0}}},
        /* What it leaves free is lower than a line, */
        {.text = three,
         .regions = 1,
         .wraps = {{0, 10, 90, 0, 100, false}},
         .gave = "0o",
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 20, 0, 0}, {0, 40, 0, 0}}},
        /* or less than a quarter of the column wide. */
        {.text = three,
         .regions = 1,
         .wraps = {{0, 0, 100, 20, 100, false}},
         .gave = "0o",
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 20, 0, 0}, {0, 40, 0, 0}}},
        /* A later column has room. */
        {.text = three,
         .regions = 3,
         .wraps = {{0, 0, 100, 0, 100, false}, {1, 0, 100, 0, 100, false}},
         .lines = 3,
         .line = {{2, 0, 0, 0}, {2, 20, 0, 0}, {2, 40, 0, 0}}},
        /* Its own column has some, above it: it goes on, to one that has none. */
        {.text = three,
         .regions = 2,
         .wraps = {{0, 20, 100, 0, 100, false}, {1, 0, 100, 0, 100, false}},
         .gave = "0o",
         .lines = 3,
         .line = {{0, 0, 0, 0}, {1, 0, 0, 0}, {1, 20, 0, 0}}},
        /* A block that ends every column at its top. */
        {.text = three,
         .regions = 2,
         .wraps = {{0, 0, 10, 0, 100, true}, {1, 0, 10, 0, 100, true}},
         .gave = "0o",
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 20, 0, 0}, {0, 40, 0, 0}}},
        /* Three paragraphs kept together, of which every column has room for two. */
        {.text = apart,
         .regions = 3,
         .keeps = KEPT,
         .wraps = {{0, 50, 100, 0, 100, false},
                   {1, 50, 100, 0, 100, false},
                   {2, 50, 100, 0, 100, false}},
         .gave = "1",
         .lines = 3,
         .line = {{0, 0, 0, 0}, {0, 20, 0, 0}, {1, 0, 0, 0}}},
        /* The third column has room for all, */
        {.text = apart,
         .regions = 3,
         .keeps = KEPT,
         .wraps = {{0, 50, 100, 0, 100, false}, {1, 50, 100, 0, 100, false}},
         .lines = 3,
         .line = {{2, 0, 0, 0}, {2, 20, 0, 0}, {2, 40, 0, 0}}},
        /* or the second, its block lower. */
        {.text = apart,
         .regions = 2,
         .keeps = KEPT,
         .wraps = {{0, 50, 100, 0, 100, false}, {1, 60, 100, 0, 100, false}},
         .lines = 3,
         .line = {{1, 0, 0, 0}, {1, 20, 0, 0}, {1, 40, 0, 0}}},
    };

#undef NEXT
#undef KEPT

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        placed_text is = cases[i];
        is.measure = is.extent = 100;
        CHECK(text_placed(&is));
    }
    puts("PASS where blocks leave no column room, lines stand over them and paragraphs kept "
         "together part");
    return true;
}

static bool region_search(void)
{
    const char *texts[] = {"a b c d e f", "a b Q c d", "a b\\newline()c d e", "ab­cdef gh",
                           "a \\format(font-size:4em){b} c d"};
    const litryn_paragraph_region regions[][3] = {{{25, 20}, {55, 40}, {35, 20}},
                                                  {{80, 40}, {35, 60}, {55, 20}},
                                                  {{35, 20}, {65, 20}, {25, 60}}};
    for (size_t text = 0; text < sizeof(texts) / sizeof(*texts); ++text)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        for (size_t shape = 0; shape < 3; ++shape)
            for (unsigned spaced = 0; spaced < 2; ++spaced)
            {
                const litryn_paragraph_block_space space = {spaced ? 25 : 0, 5};
                litryn_paragraph_flow flow = {.regions = regions[shape],
                                              .region_count = 3,
                                              .spacing = &space,
                                              .spacing_count = 1,
                                              .vertical = region_height};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
#ifdef LITRYN_TEST_LINE_GEOMETRY
                if (text == 4)
                    flow.vertical = native_region_height;
#endif
                q.flow = &flow;
                q.scoring.adjacent_fitness_demerits = 10000;
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                CHECK(optimize(&q, &r, &v));
                if (!exhaustive(&s, &q, &v))
                {
                    fprintf(stderr, "region oracle text=%zu shape=%zu spaced=%u\n", text, shape,
                            spaced);
                    return false;
                }
                CHECK(differential(&q, true, false, NULL));
                CHECK(quality_reuse(&q, NULL, &v));
                litryn_paragraph_optimizer_destroy(r.result);
            }
        cleanup(&s);
    }
    puts("PASS finite-region exhaustive objective and complete-plan placement oracle");
    return region_boundaries() && mixed_height_paths() && uniform_region_flow() &&
           region_state_admission() && path_lines_placed() && kept_breaks_at_other_demerits() &&
           held_selections() && region_reuse() && unplaced_lines_of_many_heights();
}

static bool line_oriented_search(void)
{
    const char *texts[] = {"aaa bbb ccc ddd", "ab­cdefgh ij", "a b c d e f g",
                           "a b\\newline()c d e", "aa Q bb cc"};
    size_t different = 0;
    for (size_t text = 0; text < sizeof(texts) / sizeof(*texts); ++text)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        for (unsigned alignment = 0; alignment < 2; ++alignment)
            for (unsigned framed = 0; framed < 2; ++framed)
                for (int64_t width = 25; width <= 95; width += 10)
                {
                    const litryn_paragraph_region regions[] = {{width, 40}, {width + 10, 60}};
                    const litryn_paragraph_flow flow = {
                        .regions = regions, .region_count = 2, .vertical = region_height};
                    litryn_paragraph_optimizer_request q = request(&s, &b, &p, width);
                    q.start_aligned = alignment != 0;
                    if (q.start_aligned)
                        q.spacing_policy = NULL;
                    q.flow = framed ? &flow : NULL;
                    q.scoring.adjacent_fitness_demerits = 10000;
                    litryn_paragraph_optimizer_report whole;
                    litryn_paragraph_optimizer_view wv;
                    CHECK(optimize(&q, &whole, &wv));
                    CHECK(exhaustive(&s, &q, &wv));
                    CHECK(differential(&q, true, false, NULL) && quality_reuse(&q, NULL, &wv));
                    if (q.start_aligned)
                    {
                        litryn_justification_view jv;
                        CHECK(litryn_justification_get(wv.justification, &jv) == LITRYN_OK);
                        for (size_t i = 0; i < jv.line_count; ++i)
                            CHECK(!jv.lines[i].justified && !jv.lines[i].applied_adjustment &&
                                  jv.lines[i].final_advance ==
                                      jv.lines[i].effective_natural_advance &&
                                  !jv.lines[i].total_stretch && !jv.lines[i].total_shrink);
                        litryn_justification_report marker;
                        memset(&marker, 0x5a, sizeof(marker));
                        litryn_justification_report rejected = marker;
                        test_allocator_state memory = {0};
                        litryn_justification_request invalid = {
                            .composition = wv.composition,
                            .policy = request(&s, &b, &p, width).spacing_policy,
                            .policy_user = &p,
                            .start_aligned = true};
                        CHECK(litryn_justification_build(test_allocator_make(&memory), &invalid,
                                                         &rejected) ==
                                  LITRYN_ERROR_INVALID_ARGUMENT &&
                              !memory.attempts && !memcmp(&marker, &rejected, sizeof(marker)));
                    }
                    q.line_oriented = true;
                    litryn_paragraph_optimizer_report local;
                    litryn_paragraph_optimizer_view lv;
                    CHECK(optimize(&q, &local, &lv));
                    CHECK(exhaustive(&s, &q, &lv));
                    CHECK(differential(&q, true, false, NULL) && quality_reuse(&q, NULL, &lv));
                    different += value_fingerprint(&wv) != value_fingerprint(&lv);
                    if (text == 1 && framed && width == 35)
                    {
                        test_allocator_state memory = {0};
                        litryn_paragraph_optimizer_report r;
                        CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q,
                                                               &r) == LITRYN_OK &&
                              r.result);
                        const size_t attempts = memory.attempts;
                        litryn_paragraph_optimizer_destroy(r.result);
                        litryn_paragraph_optimizer_report marker;
                        memset(&marker, 0x5a, sizeof(marker));
                        for (size_t fail = 1; fail <= attempts; ++fail)
                        {
                            memory.fail_on_attempt = memory.attempts + fail;
                            r = marker;
                            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q,
                                                                   &r) ==
                                      LITRYN_ERROR_OUT_OF_MEMORY &&
                                  !memcmp(&r, &marker, sizeof(r)) && !memory.live_count &&
                                  !memory.metadata_error);
                        }
                    }
                    litryn_paragraph_optimizer_destroy(local.result);
                    litryn_paragraph_optimizer_destroy(whole.result);
                }
        cleanup(&s);
    }
    CHECK(different);
    printf("PASS line-oriented complete-plan oracle; %zu distinct paragraph-policy results\n",
           different);
    return true;
}

static bool paragraph_composers(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {.stretch = 15, .shrink = 10};
    CHECK(prepare(&s, "aaa bbb ccc ddd\n\na b c d e f g", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    size_t distinct = 0;
    for (int64_t width = 25; width <= 95; width += 10)
    {
        const litryn_paragraph_region region = {width, 10000};
        litryn_paragraph_flow flow = {
            .regions = &region, .region_count = 1, .vertical = region_height};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, width);
        q.flow = &flow;
        q.scoring.adjacent_fitness_demerits = 10000;
        litryn_paragraph_optimizer_report reference[2];
        litryn_paragraph_optimizer_view expected[2];
        for (unsigned composer = 0; composer < 2; ++composer)
        {
            q.line_oriented = composer != 0;
            CHECK(optimize(&q, &reference[composer], &expected[composer]));
        }
        distinct += value_fingerprint(&expected[0]) != value_fingerprint(&expected[1]);
        bool choices[] = {false, true};
        flow.line_oriented = choices;
        flow.composer_count = 2;
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
        const unsigned char identity[] = {1};
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (unsigned variant = 0; variant < 4; ++variant)
        {
            choices[0] = (variant & 2) != 0;
            choices[1] = (variant & 1) != 0;
            q.reuse = NULL;
            litryn_paragraph_optimizer_report cold;
            litryn_paragraph_optimizer_view actual;
            CHECK(optimize(&q, &cold, &actual) && actual.paragraph_count == 2);
            for (size_t pi = 0; pi < 2; ++pi)
            {
                const litryn_paragraph_optimizer_view *ev = &expected[choices[pi]];
                const litryn_paragraph_optimizer_paragraph read_ep =
                    litryn_paragraph_optimizer_paragraph_at(ev->result, pi);
                const litryn_paragraph_optimizer_paragraph *ep = &read_ep;
                const litryn_paragraph_optimizer_paragraph read_ap =
                    litryn_paragraph_optimizer_paragraph_at(actual.result, pi);
                const litryn_paragraph_optimizer_paragraph *ap = &read_ap;
                CHECK(ap->line_count == ep->line_count && ap->overflow == ep->overflow &&
                      ap->demerits == ep->demerits &&
                      ap->automatic_hyphens == ep->automatic_hyphens);
                for (size_t j = 0; j < ap->line_count; ++j)
                {
                    const litryn_paragraph_optimizer_line read_al =
                        litryn_paragraph_optimizer_line_at(actual.result, ap->first_line + j);
                    const litryn_paragraph_optimizer_line *al = &read_al;
                    const litryn_paragraph_optimizer_line read_el =
                        litryn_paragraph_optimizer_line_at(ev->result, ep->first_line + j);
                    const litryn_paragraph_optimizer_line *el = &read_el;
                    CHECK(al->selected.visible_end == el->selected.visible_end &&
                          al->selected.consumed_boundary == el->selected.consumed_boundary &&
                          al->natural_advance == el->natural_advance && al->flow.region == 0);
                }
            }
            CHECK(differential(&q, true, false, NULL));
            q.reuse = reuse;
            for (unsigned warm = 0; warm < 2; ++warm)
            {
                litryn_paragraph_optimizer_report r;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   NULL, &r) == LITRYN_OK &&
                      r.result);
                litryn_paragraph_optimizer_view v;
                CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                      value_fingerprint(&v) == value_fingerprint(&actual));
                for (size_t j = 0; j < v.line_count; ++j)
                    CHECK(
                        litryn_paragraph_optimizer_line_at(v.result, j).flow.block_start ==
                            litryn_paragraph_optimizer_line_at(actual.result, j).flow.block_start &&
                        litryn_paragraph_optimizer_line_at(v.result, j).flow.region ==
                            litryn_paragraph_optimizer_line_at(actual.result, j).flow.region);
                if (warm)
                    CHECK(r.reuse_hits == 2 && !r.work.edges);
                else if (variant == 1 || variant == 3)
                    CHECK(r.reuse_hits == 1 && r.reuse_misses == 1);
                litryn_paragraph_optimizer_destroy(r.result);
            }
            litryn_paragraph_optimizer_destroy(cold.result);
        }
        /* A changed first composer can move the second paragraph into another
         * physical width. Its incoming cursor is an independent reuse dependency. */
        const litryn_paragraph_region bounded[] = {{width, 25}, {width + 25, 30}};
        flow.regions = bounded;
        flow.region_count = 2;
        for (unsigned variant = 0; variant < 4; ++variant)
        {
            choices[0] = (variant & 1) != 0;
            choices[1] = (variant & 2) != 0;
            q.reuse = NULL;
            litryn_paragraph_optimizer_report cold;
            litryn_paragraph_optimizer_view expected_flow;
            CHECK(optimize(&q, &cold, &expected_flow));
            q.reuse = reuse;
            for (unsigned warm = 0; warm < 2; ++warm)
            {
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   NULL, &r) == LITRYN_OK &&
                      r.result);
                CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                      value_fingerprint(&v) == value_fingerprint(&expected_flow));
                for (size_t j = 0; j < v.line_count; ++j)
                    CHECK(litryn_paragraph_optimizer_line_at(v.result, j).flow.region ==
                              litryn_paragraph_optimizer_line_at(expected_flow.result, j)
                                  .flow.region &&
                          litryn_paragraph_optimizer_line_at(v.result, j).flow.block_start ==
                              litryn_paragraph_optimizer_line_at(expected_flow.result, j)
                                  .flow.block_start &&
                          litryn_paragraph_optimizer_line_at(v.result, j).selected.measure ==
                              litryn_paragraph_optimizer_line_at(expected_flow.result, j)
                                  .selected.measure);
                if (warm)
                    CHECK(r.reuse_hits == 2 && !r.work.edges);
                litryn_paragraph_optimizer_destroy(r.result);
            }
            litryn_paragraph_optimizer_destroy(cold.result);
        }
        q.reuse = NULL;
        litryn_paragraph_optimizer_report marker;
        memset(&marker, 0x5a, sizeof(marker));
        if (width == 25)
        {
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_report r;
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &r) ==
                      LITRYN_OK &&
                  r.result);
            const size_t attempts = memory.attempts;
            litryn_paragraph_optimizer_destroy(r.result);
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                r = marker;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &r) ==
                          LITRYN_ERROR_OUT_OF_MEMORY &&
                      !memcmp(&r, &marker, sizeof(r)) && !memory.live_count &&
                      !memory.metadata_error);
            }
        }
        for (unsigned invalid = 0; invalid < 3; ++invalid)
        {
            flow.line_oriented = invalid == 0 ? NULL : choices;
            flow.composer_count = invalid == 1 ? 0 : 1;
            litryn_paragraph_optimizer_report r = marker;
            CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &r) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  !memcmp(&r, &marker, sizeof(r)));
        }
        litryn_paragraph_reuse_destroy(reuse);
        for (size_t i = 0; i < 2; ++i)
            litryn_paragraph_optimizer_destroy(reference[i].result);
    }
    CHECK(distinct);
    cleanup(&s);
    puts("PASS mixed paragraph composers, exact policy invalidation and atomic refusal");
    return true;
}

static bool measured_refinement(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {3}, .lengths = {8}, .boundaries = {7}, .count = 1};
    spacing p = {.stretch = 15, .shrink = 10};
    CHECK(prepare(&s, "(a abcdefgh. zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    CHECK(test_candidate_count(&s.tv) == 1);
    const litryn_layout_unit widths[] = {65, 45, 85};
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        expansion_policy ep = {.stretch = 20000, .shrink = 20000};
        tracking_test_policy tp = {.stretch = 1, .shrink = 1};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.line_measures = widths;
        q.line_measure_count = 3;
        q.line_oriented = mode != 0;
        q.expansion_policy = expand_policy;
        q.expansion_user = &ep;
        q.tracking_policy = track_policy;
        q.tracking_user = &tp;
        q.fitting = guarded_fitting;
        q.scoring.font_expansion_badness_demerits = 2;
        q.scoring.tracking_badness_demerits = 3;
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &r, &v));
        CHECK(exhaustive(&s, &q, &v) && ep.calls && tp.calls);
        CHECK(v.expansion && v.tracking);
        CHECK(quality_reuse(&q, NULL, &v) && differential(&q, true, false, NULL));
        litryn_paragraph_optimizer_destroy(r.result);
    }
    cleanup(&s);

    /* A terminal authored break emits a second physical display-only line.
     * It consumes the next width even though it consumes no further source. */
    s = (setup){0};
    b = (backend){.concat = true, .policy_kind = 1, .patch_advance = 10, .mark_advance = 5};
    l = (language){0};
    p = (spacing){0};
    CHECK(prepare(&s, "ab­", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    const litryn_layout_unit terminal_widths[] = {30, 3};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
    q.line_measures = terminal_widths;
    q.line_measure_count = 2;
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    for (unsigned composer = 0; composer < 2; ++composer)
    {
        q.line_oriented = composer != 0;
        CHECK(optimize(&q, &r, &v));
        CHECK(v.line_count == 2 &&
              litryn_paragraph_optimizer_line_at(v.result, 1).selected.continuation &&
              litryn_paragraph_optimizer_line_at(v.result, 0).selected.measure == 30 &&
              litryn_paragraph_optimizer_line_at(v.result, 1).selected.measure == 3 &&
              litryn_paragraph_optimizer_line_at(v.result, 1).natural_advance == 5 &&
              litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow == 2);
        CHECK(quality_reuse(&q, NULL, &v) && differential(&q, true, false, NULL));
        litryn_paragraph_optimizer_destroy(r.result);
    }
    cleanup(&s);
    return true;
}

/* The piece at the first changed style can have the same dictionary offset as before. In the equal
 * suffix a value can have a different offset, whose name can take more than one byte. A word that
 * grows goes on in its style. Where a line may break is no matter of the pieces, but of the key. A
 * hard break is a piece in no run, and a text of hard breaks alone has none. */
static bool piece_values(void)
{
    static const struct
    {
        const char *text[2];
        size_t head, tail;
    } cases[] = {
        {{"ab\\strong{c} def\\emph{g}hi", "ab\\emph{c} def\\emph{g}hi"}, 2, 7},
        {{"a \\nobreak{b-}\\nobreak{c} d", "a \\nobreak{b-c} d"}, 7, 7},
        {{"aa\\emph{b} c", "aaa\\emph{b} c"}, 2, 5},
        {{"one two", "one twos"}, 7, 7},
        {{"a\\newline()b", "a\\newline()bc"}, 3, 1},
        {{"\\newline()", "\\newline()\\newline()"}, 1, 1},
    };

    for (size_t j = 0; j < sizeof(cases) / sizeof(*cases); ++j)
    {
        setup s[2] = {0};
        litryn_typesetting_view v[2];
        litryn_typesetting_paragraph p[2];
        for (size_t i = 0; i < 2; ++i)
        {
            backend b = {0};
            CHECK(prepare(&s[i], cases[j].text[i], 0, &b, LITRYN_TYPESETTING_AUTO));
            size_t bytes = 0;
            bool same = false;
            CHECK(litryn_paragraph_keys_fill(s[i].shaped.result, &s[i].shaped, &bytes, &same) ==
                      LITRYN_OK &&
                  bytes && same);
            CHECK(litryn_typesetting_get(s[i].shaped.result, &v[i]) == LITRYN_OK &&
                  v[i].paragraph_count == 1);
            p[i] = litryn_typesetting_paragraph_at(&v[i], 0);
        }
        size_t read = 0;
        CHECK(litryn_paragraph_key_common(v[0].rows, v[1].rows, 0, false, SIZE_MAX, &read) ==
              cases[j].head);
        CHECK(litryn_paragraph_key_common(v[0].rows, v[1].rows, 0, true, SIZE_MAX, &read) ==
              cases[j].tail);
        CHECK(read && litryn_paragraph_key_common(v[1].rows, v[0].rows, 0, true, 1, &read) == 1);
        read = 0;
        CHECK(litryn_paragraph_key_common(v[0].rows, v[0].rows, 1, j % 2, SIZE_MAX, &read) ==
                  p[0].logical_length &&
              !read);
        const litryn_paragraph_result *one = p[0].results[LITRYN_PARAGRAPH_KEY];
        const litryn_paragraph_result *other = p[1].results[LITRYN_PARAGRAPH_KEY];
        CHECK(litryn_paragraph_key_equal(one, one) && !litryn_paragraph_key_equal(one, other));
        cleanup(&s[0]);
        cleanup(&s[1]);
    }
    return true;
}

/* What the first word of a language says to every paragraph. */
static litryn_u64 language_key(void *user, size_t paragraph)
{
    const language *p = user;
    (void)paragraph;
    return (litryn_u64)p->words[0] << 32 | p->lengths[0] << 16 | p->boundaries[0];
}

/* A key has its paragraph's hyphens, each with its word. After a shaping that kept its text a
 * paragraph told of as having others has its key made again, and no other one. */
static bool hyphens_in_keys(void)
{
    static const struct
    {
        size_t length, boundary;
        bool other;
    } cases[] = {{6, 3, false}, {6, 3, false}, {6, 4, true}, {5, 4, true}, {5, 4, false}};

    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "abcdef gh\n\nabc", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_vector changes;
    CHECK(litryn_vector_init(&changes, litryn_allocator_system(), sizeof(litryn_edit_range),
                             _Alignof(litryn_edit_range)) == LITRYN_OK);
    litryn_typesetting_report shaped = s.shaped;
    const litryn_paragraph_result *held[2] = {0};
    for (size_t j = 0; j < sizeof(cases) / sizeof(*cases); ++j)
    {
        language words = {
            .lengths = {cases[j].length}, .boundaries = {cases[j].boundary}, .count = 1};
        litryn_vector_clear(&changes);
        const litryn_hyphenation_request q = {.shaped = &shaped,
                                              .provider = provide,
                                              .provider_user = &words,
                                              .key = language_key,
                                              .shared = language_key(&words, 0),
                                              .changes = &changes};
        litryn_hyphenation_report r;
        CHECK(test_fill_hyphens(&q, &r, &s.tv) && changes.length == cases[j].other);
        shaped.changes = changes.data;
        shaped.change_count = changes.length;
        size_t bytes = 0;
        bool same = false;
        CHECK(litryn_paragraph_keys_fill(shaped.result, &shaped, &bytes, &same) == LITRYN_OK &&
              same && (bytes != 0) == (!j || cases[j].other));
        litryn_typesetting_view v;
        CHECK(litryn_typesetting_get(shaped.result, &v) == LITRYN_OK && v.paragraph_count == 2);
        for (size_t i = 0; i < 2; ++i)
        {
            const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&v, i);
            const litryn_paragraph_result *now = p.results[LITRYN_PARAGRAPH_KEY];
            const bool other = !i && cases[j].other;
            CHECK(!j || (now != held[i]) == other);
            CHECK(!j || litryn_paragraph_key_equal(held[i], now) == !other);
            litryn_paragraph_result_hold(now);
            litryn_paragraph_result_drop(held[i]);
            held[i] = now;
        }
        /* The next is told of the same text, all of it kept. */
        shaped.changes = NULL;
        shaped.change_count = 0;
        shaped.was = shaped.work.kept_paragraphs = 2;
        shaped.told = true;
        shaped.previous_generation = litryn_typesetting_generation(shaped.result);
    }
    litryn_paragraph_result_drop(held[0]);
    litryn_paragraph_result_drop(held[1]);
    litryn_vector_destroy(&changes);
    cleanup(&s);
    return true;
}

/* How many of a build's searches converged on their paragraph's last one. */
static size_t converged(const litryn_paragraph_optimizer_report *r)
{
    return r->interactive.resume_offset_converged + r->interactive.resume_ahead_converged +
           r->interactive.resume_completion_converged;
}

/* A paragraph searched again after an edit takes its last search's states before the first input
 * the edit changed, and those after the edit once its search converges on the last one's
 * (PARAGRAPH_OPTIMIZATION "Resumed search"): the same lines as a search without the store, and with
 * reuse_verify every state equal to the same search from the paragraph's start, for keystrokes in
 * the middle, near the end and at the start, a new word, a deletion across words, and hyphen points
 * before and after the edit. Without reuse_verify, a store kept beside it sets the lines of each
 * selection it takes past a convergence from the kept plan, and they are the same lines. */
static bool search_resumes(bool line_oriented)
{
    static const char *const words[] = {"harbour",        "nets",  "at", "quiet",
                                        "responsibility", "gulls", "a",  "interpretation",
                                        "boats",          "early"};
    char base[2048];
    size_t n = 0;
    for (size_t i = 0; i < 90; ++i)
    {
        n += (size_t)snprintf(base + n, sizeof(base) - n, "%s%s", i ? " " : "",
                              words[(i * 7 + i / 3) % 10]);
    }
    char text[2100];
    litryn_paragraph_reuse *reuse[2];
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[0]) == LITRYN_OK);
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[1]) == LITRYN_OK);
    litryn_record_ids ids[2] = {0};
    size_t taken = 0;
    const unsigned char identity[] = {7};

    /* Each edit of the previous text: where (a fraction of it), what it deletes and inserts, and
     * whether the search takes states of the last one. */
    static const struct
    {
        size_t at_percent, deleted;
        const char *inserted;
        bool resumes;
    } edits[] = {{0, 0, "", false},     {50, 0, "x", true}, {51, 0, "y", true}, {95, 0, "z", true},
                 {30, 5, "", true},     {0, 0, "w", true},  {10, 0, "q", true}, {10, 0, "qq", true},
                 {40, 0, " new", true}, {40, 9, "", true},  {70, 0, "x", true}, {3, 0, "s", true}};

    memcpy(text, base, n + 1);
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        const size_t length = strlen(text);
        const size_t at = length * edits[e].at_percent / 100;
        char next[2100];
        memcpy(next, text, at);
        strcpy(next + at, edits[e].inserted);
        strcat(next, text + at + edits[e].deleted);
        memcpy(text, next, strlen(next) + 1);
        setup s = {0};
        backend b = {0};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60);
        q.line_oriented = line_oriented;
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result);
        litryn_paragraph_optimizer_view expected;
        CHECK(litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK &&
              expected.line_count > 8);
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        q.reuse = reuse[1];
        q.ids = &ids[1];
        litryn_paragraph_optimizer_report unverified;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &unverified) == LITRYN_OK &&
              unverified.result);
        litryn_paragraph_optimizer_view u;
        CHECK(litryn_paragraph_optimizer_get(unverified.result, &u) == LITRYN_OK);
        CHECK(value_fingerprint(&u) == value_fingerprint(&expected));
        taken += converged(&unverified);
        litryn_paragraph_optimizer_destroy(unverified.result);
        q.reuse = reuse[0];
        q.ids = &ids[0];
        q.reuse_verify = true;
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
        CHECK((r.interactive.resumed_states != 0) == edits[e].resumes);
        /* Verified, a resumed search is searched from the start too. The resumed one converges
         * on the last search a few candidates after the edit, except in the tolerance passes
         * that place no line from the paragraph's start (only its start stays open, before the
         * edit), which search on to the end: all in all less than 60% of a search from the
         * start. */
        CHECK(5 * (r.work.edges - cold.work.edges) < 3 * cold.work.edges || !edits[e].resumes);
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    litryn_paragraph_reuse_destroy(reuse[0]);
    litryn_paragraph_reuse_destroy(reuse[1]);
    CHECK(taken != 0);
    return true;
}

/* Of both composers. */
static bool resumed_search(void)
{
    CHECK(search_resumes(false) && search_resumes(true));
    puts("PASS resumed search after edits");
    return true;
}

/* A letter typed within a paragraph changes the lines around it, and so do the paragraph parted
 * there, with fewer lines after the place than before it, and joined again: the search ends a few
 * lines past the edit, all other lines are composed, justified, scaled and, with `letters`, tracked
 * by taking their records, and all but those of the runs the edit meets keep their origins, at any
 * length of the paragraph (PARAGRAPH_OPTIMIZATION "Kept lines"), and only the breaks the search
 * reads are made candidates. The lines are those of a build without the store. */
static bool lines_kept_by(bool line_oriented, bool letters)
{
    static const char *const words[] = {"harbour", "nets",           "at",    "quiet",
                                        "a",       "responsibility", "gulls", "interpretation",
                                        "boats",   "early"};

    /* The bytes typed at the place, and those taken away there. */
    static const struct
    {
        const char *typed;
        size_t erased;
    } edits[] = {{"", 0},  {"x", 0},    {"y", 0}, {" ", 0},
                 {"w", 0}, {"\n\n", 0}, {"", 2},  {"\n\n", 0}};

    enum
    {
        FEW = 100,
        MANY = 1000,
        AROUND = 8,     /* Lines. */
        PAIRS = 24,     /* A line's, of letters 10 wide in a measure of 200. */
        SEARCHED = 768, /* Edges, of three passes, */
        READ = 768,     /* and candidates. */
        REMADE = LITRYN_RUN_LINES + AROUND
    };

    char *text = malloc(16 * MANY);
    CHECK(text);
    for (size_t length = FEW; length <= MANY; length += MANY - FEW)
    {
        size_t n = 0;
        size_t place = 0;
        litryn_u32 seed = 1; /* Words that do not repeat: a repeated stretch breaks alike often. */
        for (size_t i = 0; i < length; ++i)
        {
            place = i == 2 * length / 3 ? n + 3 : place;
            seed = seed * UINT32_C(1103515245) + 12345;
            n += (size_t)snprintf(text + n, 16 * MANY - n, "%s%s", i ? " " : "",
                                  words[(seed >> 16) % 10]);
        }
        litryn_paragraph_reuse *reuse[2];
        litryn_record_ids ids[2] = {0};
        for (size_t verify = 0; verify < 2; ++verify)
        {
            CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[verify]) ==
                  LITRYN_OK);
        }
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            const size_t added = strlen(edits[e].typed);
            const size_t from = place + edits[e].erased;
            memmove(text + place + added, text + from, n + 1 - from);
            memcpy(text + place, edits[e].typed, added);
            n += added - edits[e].erased;
            setup s = {0};
            backend b = {0};
            language l = {0};
            spacing p = {.stretch = 5, .shrink = 5};
            expansion_policy scaling = {.stretch = 20000, .shrink = 20000};
            tracking_test_policy tracks = {.stretch = 1, .shrink = 1};
            CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO) && hyphenate(&s, &l));
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, 200);
            q.line_oriented = line_oriented;
            q.expansion_policy = expand_policy;
            q.expansion_user = &scaling;
            q.tracking_policy = letters ? track_policy : NULL;
            q.tracking_user = &tracks;
            const litryn_paragraph_interactive_options o = {
                .spacing_intrinsic = intrinsic,
                .spacing_intrinsic_user = &p,
                .discretionary_intrinsic = certify_bounded,
                .discretionary_intrinsic_user = &b,
                .expansion_intrinsic = expand_intrinsic,
                .expansion_intrinsic_user = &scaling,
                .tracking_intrinsic = letters ? track_intrinsic : NULL,
                .tracking_intrinsic_user = &tracks};
            litryn_paragraph_optimizer_report cold;
            litryn_paragraph_optimizer_view expected;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &cold) == LITRYN_OK &&
                  cold.result &&
                  litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK &&
                  expected.line_count > length / 6);
            const unsigned char identity[] = {7};
            q.reuse_identity = identity;
            q.reuse_identity_length = sizeof(identity);
            for (size_t verify = 0; verify < 2; ++verify)
            {
                q.reuse = reuse[verify];
                q.ids = &ids[verify];
                q.reuse_verify = verify != 0;
                const litryn_u64 before = ids[verify].next;
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   &o, &r) == LITRYN_OK &&
                      r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
                CHECK(tracking_fingerprint(&v) == tracking_fingerprint(&expected));
                CHECK(v.paragraph_count == (*edits[e].typed == '\n' ? 2 : 1));
                const size_t composed = v.line_count - r.copied_lines;
                const size_t justified = v.line_count - r.kept_spacing_lines;
                const size_t scaled = v.line_count - r.kept_expansion_lines;
                const size_t pairs = r.interactive.final_tracking_policy_calls;
                size_t named = 0; /* With a new origin. */
                for (size_t i = 0; i < v.line_count; ++i)
                {
                    named += litryn_paragraph_optimizer_line_at(r.result, i).origin.making > before;
                }
                /* Verified, the paragraph is searched from its start too. */
                if (e && (composed > AROUND || justified > AROUND || scaled > AROUND ||
                          named > REMADE || pairs > PAIRS * AROUND ||
                          (!verify && (r.work.edges > SEARCHED || r.work.candidates > READ))))
                {
                    fprintf(stderr,
                            "edit %zu among %zu lines: %zu composed, %zu justified, %zu scaled, "
                            "%zu pairs tracked, %zu named anew, %zu edges, %zu candidates\n",
                            e, v.line_count, composed, justified, scaled, pairs, named,
                            r.work.edges, r.work.candidates);
                    CHECK(false);
                }
                CHECK(e ||
                      (composed == v.line_count && justified == composed && scaled == composed));
                litryn_paragraph_optimizer_destroy(r.result);
            }
            litryn_paragraph_optimizer_destroy(cold.result);
            cleanup(&s);
        }
        litryn_paragraph_reuse_destroy(reuse[0]);
        litryn_paragraph_reuse_destroy(reuse[1]);
    }
    free(text);
    return true;
}

/* Under both composers. */
static bool lines_kept_at_any_length(void)
{
    CHECK(lines_kept_by(false, false) && lines_kept_by(false, true) && lines_kept_by(true, false));
    puts("PASS an edit leaves the lines away from it, at any length of its paragraph");
    return true;
}

/* A letter typed among equal sentences leaves paths alike in every total at every checkpoint past
 * it. Which of them a search keeps the kept one knows (PARAGRAPH_OPTIMIZATION "Least
 * completions"), so it searches the lines up to the second checkpoint after the letter and no more,
 * and takes a state for the lines before those, one for the lines past them and the open starts',
 * at any length of the paragraph; under verify it finds what a search from the paragraph's start
 * does. */
static bool equal_sentences_converge(void)
{
    static const char sentence[] = "The gulls at the harbour are quiet, the boats are early. ";
    static const char *const inserted[] = {"", "x", "y", " ", "w", "xy"};
    static const litryn_layout_unit widths[] = {240, 340};

    enum
    {
        SIZE = sizeof(sentence) - 1,
        FEW = 70,
        MANY = 140,
        LETTERS = 16,
        AROUND = 2000, /* Edges, of about 120 to a sentence. */
        TAKEN = 40     /* States, of about two lines to a sentence. */
    };

    char *text = malloc(MANY * SIZE + LETTERS);
    CHECK(text);
    for (size_t w = 0; w < sizeof(widths) / sizeof(*widths); ++w)
    {
        for (size_t length = FEW; length <= MANY; length += MANY - FEW)
        {
            size_t n = length * SIZE;
            for (size_t i = 0; i < length; ++i)
            {
                memcpy(text + i * SIZE, sentence, SIZE + 1);
            }
            const size_t middle = length / 2 * SIZE + 5;
            litryn_paragraph_reuse *reuse[2];
            litryn_record_ids ids[2] = {0};
            for (size_t verify = 0; verify < 2; ++verify)
            {
                CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[verify]) ==
                      LITRYN_OK);
            }
            for (size_t e = 0; e < sizeof(inserted) / sizeof(*inserted); ++e)
            {
                const size_t added = strlen(inserted[e]);
                memmove(text + middle + added, text + middle, n + 1 - middle);
                memcpy(text + middle, inserted[e], added);
                n += added;
                setup s = {0};
                backend b = {0};
                spacing p = {.stretch = 5, .shrink = 3};
                CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, widths[w]);
                const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                                .spacing_intrinsic_user = &p};
                litryn_paragraph_optimizer_report cold;
                litryn_paragraph_optimizer_view expected;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   &o, &cold) == LITRYN_OK &&
                      cold.result &&
                      litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK);
                const unsigned char identity[] = {7};
                q.reuse_identity = identity;
                q.reuse_identity_length = sizeof(identity);
                for (size_t verify = 0; verify < 2; ++verify)
                {
                    q.reuse = reuse[verify];
                    q.ids = &ids[verify];
                    q.reuse_verify = verify != 0;
                    litryn_paragraph_optimizer_report r;
                    litryn_paragraph_optimizer_view v;
                    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(),
                                                                       &q, &o, &r) == LITRYN_OK &&
                          r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
                    CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
                    const size_t taken = r.interactive.resumed_states;
                    if (!verify && (e ? r.work.edges > AROUND || !taken || taken > TAKEN
                                      : r.work.edges < 3 * AROUND || taken))
                    {
                        fprintf(stderr,
                                "letter %zu among %zu equal sentences: %zu edges, %zu states "
                                "taken\n",
                                e, length, r.work.edges, taken);
                        CHECK(false);
                    }
                    litryn_paragraph_optimizer_destroy(r.result);
                }
                litryn_paragraph_optimizer_destroy(cold.result);
                cleanup(&s);
            }
            litryn_paragraph_reuse_destroy(reuse[0]);
            litryn_paragraph_reuse_destroy(reuse[1]);
        }
    }
    free(text);
    puts("PASS a letter among equal sentences searches the lines around it, at any length");
    return true;
}

/* A letter of a long paragraph after another one replaced by a wider letter, at places through two
 * checkpoints of its kept search: the search converges on the last one only where every edge reads
 * bytes past the letter, wherever in the text its paragraph starts (PARAGRAPH_OPTIMIZATION
 * "Resumed search"). Before a checkpoint just past the letter the open starts are the kept ones,
 * total for total, and their lines hold the letter all the same. */
static bool converges_past_the_edit(void)
{
    static const char *const words[] = {"harbour", "nets",           "at",    "quiet",
                                        "a",       "responsibility", "gulls", "interpretation",
                                        "boats",   "early"};

    enum
    {
        BEFORE = 12, /* Words of the first paragraph, more bytes than a line holds. */
        WORDS = 160,
        FROM = 40,
        PLACES = 640
    };

    char text[2048];
    size_t n = 0;
    size_t start = 0;
    for (size_t i = 0; i < BEFORE + WORDS; ++i)
    {
        start = i == BEFORE ? n + 2 : start;
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s",
                              i == BEFORE ? "\n\n"
                              : i         ? " "
                                          : "",
                              words[(i * 7 + i / 3) % 10]);
    }
    CHECK(n < sizeof(text) && start + FROM + PLACES < n);
    litryn_paragraph_reuse *kept;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &kept) == LITRYN_OK);
    const unsigned char identity[] = {7};
    size_t taken = 0;
    size_t searched = 0;
    /* First the text as it is, whose search is kept. */
    for (size_t at = 0; at < start + FROM + PLACES; at = at ? at + 3 : start + FROM)
    {
        const char was = text[at];
        if (at && was == ' ')
        {
            continue;
        }
        text[at] = at ? 'w' : was;
        setup s = {0};
        backend b = {.backtracking_scalar = 'w'};
        language l = {0};
        spacing p = {.stretch = 5, .shrink = 10};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 200);
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold, r;
        litryn_paragraph_optimizer_view expected, v;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result && litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK &&
              expected.line_count > 48);
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        q.reuse = kept;
        CHECK(!at || litryn_paragraph_reuse_branch(kept, &q.reuse) == LITRYN_OK);
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        if (value_fingerprint(&v) != value_fingerprint(&expected))
        {
            fprintf(stderr, "a letter replaced at byte %zu of its paragraph: not a cold build's\n",
                    at - start);
            CHECK(false);
        }
        taken += converged(&r) != 0;
        ++searched;
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        if (at)
        {
            litryn_paragraph_reuse_destroy(q.reuse);
        }
        cleanup(&s);
        text[at] = was;
    }
    litryn_paragraph_reuse_destroy(kept);
    CHECK(searched > 150 && 2 * taken > searched);
    printf("PASS a search converges past the letter an edit replaced: %zu of %zu took the last "
           "one's lines\n",
           taken, searched);
    return true;
}

/* A paragraph cut short, as Enter in it leaves it, after its last search resumed at a checkpoint
 * just before the cut: the lines to its new end can cross the checkpoint from another state than
 * the kept selection does, whose way there is kept and its lines composed, one edge each
 * (PARAGRAPH_OPTIMIZATION "Ways"). Cut after each word over some two checkpoints, it sets the lines
 * a search without the store sets, composing for the ways no more than the lines of the paragraph;
 * with reuse_verify every state is equal too. */
static bool lines_that_came_another_way(void)
{
    static const char *const words[] = {"harbour",        "nets",  "at", "quiet",
                                        "responsibility", "gulls", "a",  "interpretation",
                                        "boats",          "early"};

    enum
    {
        WORDS = 170,
        FIRST_CUT = 112
    };

    char text[2048];
    size_t ends[WORDS];
    size_t n = 0;
    for (size_t i = 0; i < WORDS; ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? " " : "",
                              words[(i * 7 + i / 3) % 10]);
        ends[i] = n;
    }
    CHECK(n < sizeof(text));
    const unsigned char identity[] = {7};
    size_t ways = 0;
    size_t composed = 0;
    for (size_t cut = FIRST_CUT; cut < WORDS - 10; ++cut)
    {
        litryn_paragraph_reuse *reuse[2];
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[0]) == LITRYN_OK);
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[1]) == LITRYN_OK);
        for (unsigned whole = 2; whole-- > 0;)
        {
            char now[sizeof(text)];
            memcpy(now, text, sizeof(text));
            now[whole ? n : ends[cut]] = '\0';
            setup s = {0};
            backend b = {0};
            language l = {0};
            spacing p = {.stretch = 5, .shrink = 10};
            CHECK(prepare(&s, now, 0, &b, LITRYN_TYPESETTING_AUTO));
            CHECK(hyphenate(&s, &l));
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, 200);
            const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                            .spacing_intrinsic_user = &p,
                                                            .discretionary_intrinsic =
                                                                certify_bounded,
                                                            .discretionary_intrinsic_user = &b};
            litryn_paragraph_optimizer_report cold;
            litryn_paragraph_optimizer_view expected;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &cold) == LITRYN_OK &&
                  cold.result &&
                  litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK);
            q.reuse_identity = identity;
            q.reuse_identity_length = sizeof(identity);
            for (unsigned verify = 0; verify < 2; ++verify)
            {
                q.reuse = reuse[verify];
                q.reuse_verify = verify != 0;
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                                   &o, &r) == LITRYN_OK &&
                      r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
                CHECK(v.line_count == expected.line_count &&
                      value_fingerprint(&v) == value_fingerprint(&expected));
                CHECK(r.interactive.resume_way_lines <= v.line_count);
                ways += r.interactive.resume_ways;
                composed += r.interactive.resume_way_lines;
                litryn_paragraph_optimizer_destroy(r.result);
            }
            litryn_paragraph_optimizer_destroy(cold.result);
            cleanup(&s);
        }
        litryn_paragraph_reuse_destroy(reuse[0]);
        litryn_paragraph_reuse_destroy(reuse[1]);
    }
    CHECK(ways && composed);
    printf("PASS a paragraph cut after each of its words: %zu selections came another way, %zu of "
           "its lines composed\n",
           ways, composed);
    return true;
}

/* A random number below `below`. No expression draws twice where the language leaves the order
 * open, so that a seed makes the same text whichever compiler built the test. */
static size_t draw(uint64_t *state, size_t below)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return (size_t)((*state >> 11) % below);
}

/* A paragraph edited at random ten times, its search kept in two stores and resumed at each edit
 * (PARAGRAPH_OPTIMIZATION "Resumed search"): the lines a search without a store sets, and in the
 * second store, under reuse_verify, every state of a search from the paragraph's start. What a
 * kept search carries across a checkpoint varies: many ways alike to break a long paragraph of
 * few words, or, at narrow measures, overfull lines and parked starts, states that hold a broken
 * word's shaped rest, lines composed exactly and offsets other than the document's, after a
 * paragraph before it. With `hyphens`, words have hyphenation points dearer than a line, so each
 * search is made without them first and selects, or not, as an edit moves its total past what
 * proves it (litryn_optimizer_stands). With `edged`, every cluster hangs its own amount at a line's
 * edge, and letters stand as one cluster and words against the paragraph's direction. *resumes:
 * whether a last letter, typed near the paragraph's end, takes states of the search kept before it
 * in both stores. */
static bool resumed_random_edits(uint64_t seed, bool hyphens, bool edged, size_t *ways,
                                 bool *resumes)
{
    static const char *const plain[] = {"harbour", "nets",           "at",    "quiet",
                                        "a",       "responsibility", "gulls", "interpretation",
                                        "boats",   "early",          "of",    "I"};
    static const char *const edges[] = {"harfibour",
                                        "nets.",
                                        "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d",
                                        "quifiet",
                                        "a",
                                        "responsibility",
                                        "(fi",
                                        "\xd7\x90\xd7\x91",
                                        "interpretafion",
                                        "12",
                                        "of",
                                        "\xd7\x92."};
    const char *const *words = edged ? edges : plain;
    static const int64_t narrow[] = {12, 18, 24, 30, 45, 60};
    static const int64_t wide[] = {90, 140, 200};

    enum
    {
        EDITS = 10,
        LETTER = EDITS /* The last letter typed. */
    };

    *resumes = true;
    uint64_t r = (seed + 1) * 0x9e3779b97f4a7c15u;
    spacing p = {0};
    p.stretch = (int64_t)draw(&r, 3) * 8;
    p.shrink = (int64_t)draw(&r, 3) * 5;
    const size_t kinds = 2 + draw(&r, sizeof(plain) / sizeof(*plain) - 1);
    int64_t measure = wide[draw(&r, 3)];
    size_t count = 60 + draw(&r, 140);
    size_t before = 0;
    size_t every = 0;
    backend shaping = {0};
    if (draw(&r, 2))
    {
        /* Lines of a word or less, broken words shaped apart. */
        measure = narrow[draw(&r, 6)];
        count = 40 + draw(&r, 50);
        before = draw(&r, 2) ? strlen("Before.\n\n") : 0;
        every = draw(&r, 5);
        shaping.concat = draw(&r, 4) != 0;
        shaping.concat_spaces = draw(&r, 2) != 0;
        shaping.patch_advance = (int64_t)draw(&r, 4) * 5;
        shaping.mark_advance = (int64_t)draw(&r, 3) * 5;
    }
    litryn_u32 penalty = 0;
    if (hyphens)
    {
        static const litryn_u32 penalties[] = {11, 20, 35, 60, 100, 200};
        penalty = penalties[draw(&r, sizeof(penalties) / sizeof(*penalties))];
        every = 2 + draw(&r, 4);
    }
    if (edged)
    {
        shaping.ligature[0] = 'f';
        shaping.ligature[1] = 'i';
    }
    char text[4096] = "Before.\n\n";
    size_t n = before;
    for (size_t i = 0; i < count; ++i)
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? " " : "",
                              words[draw(&r, kinds)]);
    litryn_paragraph_reuse *reuse[2];
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[0]) == LITRYN_OK);
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[1]) == LITRYN_OK);
    litryn_record_ids ids[2] = {0};
    for (size_t e = 0; e <= LETTER; ++e)
    {
        if (e)
        {
            /* A few bytes or half of what follows deleted, and a word, a space or nothing put
             * there; the last a letter alone. */
            const size_t length = n - before;
            const bool half = draw(&r, 4) == 0;
            size_t cut = draw(&r, 6);
            const size_t what = draw(&r, 6);
            const char *add = words[draw(&r, kinds)];
            size_t at = before + draw(&r, length);
            if (e == LETTER)
                at = n - 2, cut = 0, add = "e";
            else if (what < 2)
                add = what ? " " : "";
            if (e != LETTER && half)
                cut = (n - at) / 2;
            cut = cut < n - at ? cut : n - at - 1;
            while (((unsigned char)text[at] & 0xc0) == 0x80)
                --at, ++cut;
            while (((unsigned char)text[at + cut] & 0xc0) == 0x80)
                --cut;
            char tail[sizeof(text)];
            memcpy(tail, text + at + cut, n - at - cut + 1);
            const size_t added = strlen(add);
            memcpy(text + at, add, added);
            memcpy(text + at + added, tail, n - at - cut + 1);
            n += added - cut;
        }
        setup s = {0};
        backend b = shaping;
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(discover(&s, edged ? provide_letters : provide_every, &every));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, measure);
        q.scoring.automatic_hyphenation_penalty = penalty;
        q.fitting = edged ? edge_fitting : NULL;
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b,
                                                        .fitting_intrinsic =
                                                            edged ? edge_intrinsic : NULL};
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result && litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK);
        const unsigned char identity[] = {11};
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (unsigned verify = 0; verify < 2; ++verify)
        {
            q.reuse = reuse[verify];
            q.ids = &ids[verify];
            q.reuse_verify = verify != 0;
            litryn_paragraph_optimizer_report warm = {0};
            litryn_paragraph_optimizer_view v;
            const litryn_result status = litryn_paragraph_optimizer_build_interactive(
                litryn_allocator_system(), &q, &o, &warm);
            const bool set = status == LITRYN_OK && warm.result &&
                             litryn_paragraph_optimizer_get(warm.result, &v) == LITRYN_OK &&
                             v.line_count == expected.line_count &&
                             value_fingerprint(&v) == value_fingerprint(&expected);
            if (!set)
                fprintf(stderr,
                        "random paragraph %llu%s%s, edit %zu%s: not a cold build's %zu lines "
                        "(status %d)\n",
                        (unsigned long long)seed, hyphens ? " with hyphens" : "",
                        edged ? " with edges" : "", e, verify ? " verified" : "",
                        expected.line_count, (int)status);
            CHECK(set);
            *resumes = *resumes && (e != LETTER || warm.interactive.resumed_states);
            *ways += warm.interactive.resume_ways;
            litryn_paragraph_optimizer_destroy(warm.result);
        }
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    litryn_paragraph_reuse_destroy(reuse[0]);
    litryn_paragraph_reuse_destroy(reuse[1]);
    return true;
}

/* Paragraphs of resumed_random_edits, seeds `from` on: with hyphenation points, or `edged`, every
 * other one with them. */
static bool resumed_from(uint64_t from, uint64_t count, bool edged)
{
    size_t ways = 0;
    for (uint64_t seed = from; seed < from + count; ++seed)
    {
        bool resumes;
        CHECK(resumed_random_edits(seed, !edged || seed % 2, edged, &ways, &resumes));
    }
    printf("PASS paragraphs %s edited at random: %llu, %zu selections came another way\n",
           edged ? "with edges" : "with hyphens", (unsigned long long)count, ways);
    return true;
}

/* Paragraphs of resumed_random_edits that each need one part of a resumed search: a way from a
 * start that two checkpoints hold open (450, 3500, 3899), greatest totals that a parked start
 * raised (1277), a broken word's shaped rest composed again as it was, and a line composed exactly
 * after another paragraph (361, 617), a line of two broken words' ends alone in a paragraph no
 * search has measured (2064, 2507), and, with hyphens, a line of two broken words' ends as good as
 * another way to the same break (1067). */
static bool resumed_random_paragraphs(void)
{
    static const uint64_t seeds[] = {361, 450, 617, 1277, 2064, 2507, 3500, 3899};
    size_t ways = 0;
    bool resumes;
    for (size_t i = 0; i < sizeof(seeds) / sizeof(*seeds); ++i)
        CHECK(resumed_random_edits(seeds[i], false, false, &ways, &resumes) && resumes);
    CHECK(resumed_random_edits(1067, true, false, &ways, &resumes));
    CHECK(ways != 0);
    CHECK(resumed_from(0, 24, true));
    printf("PASS paragraphs edited at random: %zu selections came another way, every search as one "
           "from its start\n",
           ways);
    return true;
}

/* A paragraph of resumed_proofs: its text, and the request that sets it. */
typedef struct proof_text
{
    setup s;
    backend b;
    spacing p;
    litryn_paragraph_optimizer_request q;
    litryn_paragraph_interactive_options o;
} proof_text;

/* Its words with a hyphenation point after every `every` letters (0: none). */
static bool proof_open(proof_text *t, const char *text, size_t every, litryn_u32 penalty)
{
    *t = (proof_text){
        .b = {.concat = true, .concat_spaces = true, .patch_advance = 10, .mark_advance = 5},
        .p = {.stretch = 8, .shrink = 10}};
    CHECK(prepare(&t->s, text, 0, &t->b, LITRYN_TYPESETTING_AUTO));
    CHECK(discover(&t->s, provide_every, &every));
    t->q = request(&t->s, &t->b, &t->p, 500);
    t->q.scoring.automatic_hyphenation_penalty = penalty;
    t->o = (litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &t->p,
                                                  .discretionary_intrinsic = certify_bounded,
                                                  .discretionary_intrinsic_user = &t->b};
    return true;
}

static void proof_close(proof_text *t)
{
    cleanup(&t->s);
}

/* The first search of a long paragraph, without automatic hyphens (PARAGRAPH_OPTIMIZATION
 * "Tolerance passes"), after a letter typed at places through it, at penalties of which the
 * dearest proves every such search and the cheapest none, and two at which the letter decides: it
 * selects exactly where a cold build's does, and the lines are a cold build's. At the cheapest its
 * path sets more lines than the paragraph holds, which hyphens save: a search that proves nothing
 * is kept without a selection. With reuse_verify every state is a search's from the paragraph's
 * start. */
static bool resumed_proofs(void)
{
    static const char *const words[] = {"harbour", "nets",           "at",    "quiet",
                                        "a",       "responsibility", "gulls", "interpretation",
                                        "boats",   "early"};

    enum
    {
        WORDS = 330, /* Past the second checkpoint: a shorter paragraph's search is not kept. */
        PLACES = 12
    };

    static const unsigned char identity[] = {7};
    char base[4096];
    size_t n = 0;
    for (size_t i = 0; i < WORDS; ++i)
        n += (size_t)snprintf(base + n, sizeof(base) - n, "%s%s", i ? " " : "",
                              words[(i * 7 + i / 3) % 10]);
    CHECK(n + 2 < sizeof(base));
    /* The root of the text's own demerits stands between the two in the middle. */
    litryn_u32 penalties[] = {1000, 0, 0, 11};
    size_t proved[] = {0, 0, 0, 0};
    size_t resumed[] = {0, 0};
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_paragraph_reuse *kept[2];
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &kept[0]) == LITRYN_OK);
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &kept[1]) == LITRYN_OK);
        for (size_t place = 0; place <= PLACES; ++place)
        {
            char text[sizeof(base)];
            const size_t at = place ? (place * 5 % PLACES) * n / PLACES : 0;
            memcpy(text, base, at);
            text[at] = 'x';
            memcpy(text + at + (place != 0), base + at, n - at + 1);
            proof_text t;
            CHECK(proof_open(&t, text, 3, penalties[k]));
            litryn_paragraph_optimizer_report cold;
            litryn_paragraph_optimizer_view expected;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &t.q,
                                                               &t.o, &cold) == LITRYN_OK &&
                  cold.result &&
                  litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK &&
                  cold.interactive.hyphen_free_segments == 1);
            const bool proves = cold.interactive.hyphen_free_selected != 0;
            proved[k] += proves;
            const litryn_u64 demerits =
                litryn_paragraph_optimizer_paragraph_at(cold.result, 0).demerits;
            while (!k && !place && (litryn_u64)penalties[2] * penalties[2] <= demerits)
                penalties[1] = penalties[2]++;
            if (k == 3)
            {
                proof_text without;
                CHECK(proof_open(&without, text, 0, penalties[k]));
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                CHECK(litryn_paragraph_optimizer_build_interactive(
                          litryn_allocator_system(), &without.q, &without.o, &r) == LITRYN_OK &&
                      r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                      v.line_count > expected.line_count);
                litryn_paragraph_optimizer_destroy(r.result);
                proof_close(&without);
            }
            t.q.reuse_identity = identity;
            t.q.reuse_identity_length = sizeof(identity);
            for (unsigned verify = 0; verify < 2; ++verify)
            {
                t.q.reuse = kept[verify];
                t.q.reuse_verify = verify != 0;
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                const litryn_result status = litryn_paragraph_optimizer_build_interactive(
                    litryn_allocator_system(), &t.q, &t.o, &r);
                const bool set = status == LITRYN_OK && r.result &&
                                 litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK &&
                                 value_fingerprint(&v) == value_fingerprint(&expected) &&
                                 (r.interactive.hyphen_free_selected != 0) == proves;
                if (!set)
                    fprintf(stderr, "a letter at byte %zu, penalty %u%s: not a cold build's (%d)\n",
                            at, penalties[k], verify ? " verified" : "", (int)status);
                CHECK(set);
                resumed[verify] += r.interactive.resumed_states != 0;
                litryn_paragraph_optimizer_destroy(r.result);
            }
            litryn_paragraph_optimizer_destroy(cold.result);
            proof_close(&t);
        }
        litryn_paragraph_reuse_destroy(kept[0]);
        litryn_paragraph_reuse_destroy(kept[1]);
    }
    CHECK(proved[0] == PLACES + 1 && !proved[3]);
    CHECK(resumed[0] && resumed[0] == resumed[1]);
    for (size_t k = 1; k < 3; ++k)
        CHECK(proved[k] && proved[k] <= PLACES);
    printf("PASS searches without hyphens select where they prove their path alone: at penalties "
           "%u and %u, %zu and %zu of %d\n",
           penalties[1], penalties[2], proved[1], proved[2], PLACES + 1);
    return true;
}

#include "paragraph_optimizer_dead_start_cases.h"

/* Whether every stretch of one making's consecutive lines in v is whole runs of it. */
static bool whole_runs(const litryn_paragraph_optimizer_view *v)
{
    for (size_t i = 0; i < v->line_count;)
    {
        const litryn_line_origin o = litryn_paragraph_optimizer_line_at(v->result, i).origin;
        size_t end = i + 1;
        while (end < v->line_count &&
               litryn_paragraph_optimizer_line_at(v->result, end).origin.making == o.making &&
               litryn_paragraph_optimizer_line_at(v->result, end).origin.index ==
                   o.index + (end - i))
            ++end;
        litryn_u32 first = 0, run_end = 0;
        CHECK(o.making && o.index < o.lines);
        litryn_line_origin_run(o.lines, o.index, &first, &run_end);
        CHECK(first == o.index);
        litryn_line_origin_run(o.lines, o.index + (litryn_u32)(end - i - 1), &first, &run_end);
        CHECK(run_end == o.index + (litryn_u32)(end - i));
        i = end;
    }
    return true;
}

/* A paragraph composed again after an edit keeps the origins of the lines its resumed search takes
 * from its last selection before the edit and after it converges (PARAGRAPH_OPTIMIZATION "Kept
 * lines"): each such line is the one of that origin, moved; the rest take one new making, widened
 * to whole runs of the old makings, so a letter makes at most the edited lines and two runs of
 * LITRYN_RUN_LINES again. So does the paragraph parted in two, of which each part keeps its lines,
 * and joined again. With reuse_verify each kept line is compared with the one it keeps. */
static bool kept_line_origins(void)
{
    static const char *const words[] = {"harbour",        "nets",  "at", "quiet",
                                        "responsibility", "gulls", "a",  "interpretation",
                                        "boats",          "early"};

    enum
    {
        WORDS = 900,
        ROOM = 10000
    };

    char *text = malloc(ROOM);
    char *next = malloc(ROOM);
    CHECK(text && next);
    size_t n = 0;
    for (size_t i = 0; i < WORDS; ++i)
        n +=
            (size_t)snprintf(text + n, ROOM - n, "%s%s", i ? " " : "", words[(i * 7 + i / 3) % 10]);
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    const unsigned char identity[] = {7};
    litryn_record_ids ids = {0};

    /* At a place of the text, or where the last edit was (zero). */
    static const struct
    {
        size_t at_percent, deleted;
        const char *inserted;
    } edits[] = {{0, 0, ""},      {50, 0, "x"}, {50, 0, "y"},    {20, 0, "z"},
                 {80, 6, ""},     {35, 0, "q"}, {45, 0, "\n\n"}, {0, 2, ""},
                 {60, 0, " new"}, {5, 0, "s"},  {70, 0, "\n\n"}, {0, 2, ""}};

    litryn_paragraph_optimizer_line *was = NULL;
    size_t was_count = 0;
    size_t at = 0;
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        at = edits[e].at_percent ? strlen(text) * edits[e].at_percent / 100 : at;
        memcpy(next, text, at);
        strcpy(next + at, edits[e].inserted);
        strcat(next, text + at + edits[e].deleted);
        memcpy(text, next, strlen(next) + 1);
        setup s = {0};
        backend b = {0};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60);
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result);
        litryn_paragraph_optimizer_view expected;
        CHECK(litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK &&
              expected.line_count > 4 * LITRYN_RUN_LINES);
        /* Without ids no line has an origin. */
        for (size_t i = 0; i < expected.line_count; ++i)
            CHECK(!litryn_paragraph_optimizer_line_at(expected.result, i).origin.making);
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        q.reuse_verify = true;
        q.ids = &ids;
        const litryn_u64 before = ids.next;
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
        CHECK(v.paragraph_count == (*edits[e].inserted == '\n' ? 2 : 1));
        CHECK(whole_runs(&v));
        size_t made = 0;
        size_t own = 0;                 /* The new lines of the paragraph so far, */
        litryn_u64 making = before + 1; /* and the number of their making. */
        size_t j = 0;
        for (size_t i = 0; i < v.line_count; ++i)
        {
            if (i && litryn_paragraph_optimizer_paragraph_at(v.result, v.paragraph_count - 1)
                             .first_line == i)
            {
                making += (own + LITRYN_RUN_LINES - 1) / LITRYN_RUN_LINES;
                own = 0;
            }
            const litryn_line_origin read_x =
                litryn_paragraph_optimizer_line_at(v.result, i).origin;
            const litryn_line_origin *x = &read_x;
            if (x->making > before)
            {
                CHECK(x->making == making && x->index == own++);
                ++made;
                continue;
            }
            /* A kept line is the one of its origin, moved, and past the last one kept. */
            while (j < was_count &&
                   (was[j].origin.making != x->making || was[j].origin.index != x->index))
                ++j;
            CHECK(j < was_count && was[j].origin.lines == x->lines);
            const litryn_line_plan_line read_a =
                litryn_paragraph_optimizer_line_at(v.result, i).selected;
            const litryn_line_plan_line *a = &read_a;
            const litryn_line_plan_line *z = &was[j].selected;
            CHECK(a->consumed_boundary - a->logical_start ==
                      z->consumed_boundary - z->logical_start &&
                  litryn_paragraph_optimizer_line_at(v.result, i).natural_advance ==
                      was[j].natural_advance &&
                  litryn_paragraph_optimizer_line_at(v.result, i).badness == was[j].badness);
            ++j;
        }
        /* A number for each run of a paragraph's new lines. */
        CHECK(ids.next + 1 == making + (own + LITRYN_RUN_LINES - 1) / LITRYN_RUN_LINES);
        /* Each composed line names its selected line's origin. */
        litryn_line_compose_view composed;
        CHECK(litryn_line_compose_get(v.composition, &composed) == LITRYN_OK &&
              composed.line_count == v.line_count);
        for (size_t i = 0; i < v.line_count; ++i)
            CHECK(litryn_line_origin_equal(litryn_line_compose_line_at(&composed, i).origin,
                                           litryn_paragraph_optimizer_line_at(v.result, i).origin));
        /* A line made again only because its run was partly kept is known as the line it was. */
        for (size_t i = 0; i < v.line_count; ++i)
        {
            const litryn_line_origin read_x =
                litryn_paragraph_optimizer_line_at(v.result, i).origin;
            const litryn_line_origin *x = &read_x;
            if (!x->kept_making || x->making <= before)
                continue;
            j = 0;
            while (j < was_count &&
                   (was[j].origin.making != x->kept_making || was[j].origin.index != x->kept_index))
                ++j;
            CHECK(j < was_count && was[j].origin.lines == x->kept_lines &&
                  litryn_paragraph_optimizer_line_at(v.result, i).natural_advance ==
                      was[j].natural_advance);
        }
        if (e == 0)
            CHECK(made == v.line_count);
        else
        {
            /* The edited lines and at most a run on either side of them. */
            CHECK(made > 0 && made <= 2 * LITRYN_RUN_LINES + 8);
            /* Lines before the edit's run and after its convergence's are kept. */
            CHECK((edits[e].at_percent < 10 ||
                   litryn_paragraph_optimizer_line_at(v.result, 0).origin.making <= before) &&
                  litryn_paragraph_optimizer_line_at(v.result, v.line_count - 1).origin.making <=
                      before);
        }
        free(was);
        was = malloc(v.line_count * sizeof(*was));
        CHECK(was);
        for (size_t i = 0; i < v.line_count; ++i)
        {
            was[i] = litryn_paragraph_optimizer_line_at(v.result, i);
        }
        was_count = v.line_count;
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    free(was);
    free(text);
    free(next);
    litryn_paragraph_reuse_destroy(reuse);
    puts("PASS kept line origins after edits");
    return true;
}

/* Runs stay large through churn: a thousand letters typed and deleted at random places in a long
 * paragraph, each composed with reuse_verify, keep every stretch of one making's lines whole runs
 * of it (each at least min(n, 32) of its n lines), the paragraph's lines in no more than
 * ceil(lines / 32) runs, and each build making at most the edited lines and a run on either side.
 */
static bool origin_churn(void)
{
    static const char *const words[] = {"harbour", "nets", "at",    "quiet", "responsibility",
                                        "gulls",   "a",    "boats", "early", "interpretation"};

    enum
    {
        WORDS = 900,
        ROOM = 12000,
        EDITS = 1000
    };

    char *text = malloc(ROOM);
    char *next = malloc(ROOM);
    CHECK(text && next);
    size_t n = 0;
    for (size_t i = 0; i < WORDS; ++i)
        n +=
            (size_t)snprintf(text + n, ROOM - n, "%s%s", i ? " " : "", words[(i * 7 + i / 3) % 10]);
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    const unsigned char identity[] = {9};
    litryn_record_ids ids = {0};
    uint64_t seed = 0x9e3779b97f4a7c15u;
    for (size_t e = 0; e <= EDITS; ++e)
    {
        const size_t length = strlen(text);
        seed = seed * 6364136223846793005u + 1442695040888963407u;
        const size_t at = e ? 1 + (size_t)(seed >> 33) % (length - 2) : 0;
        /* Alternately a letter typed and one deleted, so the paragraph keeps its length. */
        const bool typing = e % 2;
        memcpy(next, text, at);
        if (e && typing)
        {
            next[at] = 'q';
            strcpy(next + at + 1, text + at);
        }
        else
            strcpy(next + at, text + at + (e && text[at] != ' ' ? 1 : 0));
        memcpy(text, next, strlen(next) + 1);
        setup st = {0};
        backend b = {0};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&st, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&st, &l));
        litryn_paragraph_optimizer_request q = request(&st, &b, &p, 60);
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        q.reuse_verify = true;
        q.ids = &ids;
        const litryn_u64 before = ids.next;
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK && v.line_count > 128);
        CHECK(whole_runs(&v));
        size_t runs = 0;
        size_t made = 0;
        for (size_t i = 0; i < v.line_count; ++i)
        {
            const litryn_u64 id =
                litryn_line_origin_run_id(litryn_paragraph_optimizer_line_at(v.result, i).origin);
            runs += !i || id != litryn_line_origin_run_id(
                                    litryn_paragraph_optimizer_line_at(v.result, i - 1).origin);
            made += litryn_paragraph_optimizer_line_at(v.result, i).origin.making > before;
        }
        CHECK(runs <= (v.line_count + 31) / 32);
        CHECK(!e || made <= 2 * LITRYN_RUN_LINES + 8);
        litryn_paragraph_optimizer_destroy(r.result);
        cleanup(&st);
    }
    free(text);
    free(next);
    litryn_paragraph_reuse_destroy(reuse);
    puts("PASS origin runs stay whole and large through a thousand edits");
    return true;
}

/* A long word's hyphenation points: before each of its letters a, d, g and so on (as a pattern
 * reads the letters about a point), two letters in from each end. */
typedef struct long_word
{
    const char *text;
    size_t start, length;
} long_word;

static litryn_result provide_long(void *user, const litryn_hyphenation_provider_request *q,
                                  litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    const long_word *w = user;
    *available = true;
    if (w->start < q->logical_start || w->start >= q->logical_start + q->logical_length)
        return LITRYN_OK;
    for (size_t at = w->start + 2; at + 2 <= w->start + w->length; ++at)
    {
        litryn_result status =
            (w->text[at] - 'a') % 3 ? LITRYN_OK : emit(sink, w->start, w->length, at);
        if (status != LITRYN_OK)
            return status;
    }
    return LITRYN_OK;
}

/* A word hyphenated over many lines and typed in: an edge reads where its line breaks, never how
 * far its word runs, so typing on at the word's end takes every state of its earlier lines and
 * searches only its last few, and an edit in its middle takes those before the edit
 * (PARAGRAPH_OPTIMIZATION "Resumed search"): the lines of a search without the store, and with
 * reuse_verify every state is one from the paragraph's start. */
static bool resumed_long_word(void)
{
    char text[2048];
    long_word w = {.text = text, .start = 8, .length = 640};
    memcpy(text, "lead in ", 8);
    for (size_t i = 0; i < w.length; ++i)
        text[w.start + i] = (char)('a' + i % 26);
    strcpy(text + w.start + w.length, " and out");
    litryn_paragraph_reuse *reuse[2];
    for (size_t i = 0; i < 2; ++i)
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[i]) == LITRYN_OK);
    const unsigned char identity[] = {9};

    /* Where each edit types a letter, from the word's start, whether the search takes states of
     * the last one (not after an edit in the paragraph's first line) and whether it composes less
     * than two fifths of a search from the paragraph's start. */
    static const struct
    {
        size_t at;
        bool resumes, few;
    } edits[] = {{SIZE_MAX, false, false}, {640, true, true}, {641, true, true},
                 {642, true, true},        {643, true, true}, {320, true, false},
                 {0, false, false},        {645, true, true}, {400, true, false}};

    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        if (edits[e].at != SIZE_MAX)
        {
            char *at = text + w.start + edits[e].at;
            memmove(at + 1, at, strlen(at) + 1);
            *at = (char)('a' + e);
            ++w.length;
        }
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(discover(&s, provide_long, &w));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 200);
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result);
        litryn_paragraph_optimizer_view expected;
        CHECK(litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK &&
              expected.line_count > 8);
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (size_t verify = 0; verify < 2; ++verify)
        {
            q.reuse = reuse[verify];
            q.reuse_verify = verify;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
            CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
            CHECK((r.interactive.resumed_states != 0) == edits[e].resumes);
            /* Verified, the build searches from the start too: what it composes beyond that is the
             * resumed search's. */
            const size_t edges = r.work.edges - (verify ? cold.work.edges : 0);
            CHECK(5 * edges < 2 * cold.work.edges || !edits[e].few);
            litryn_paragraph_optimizer_destroy(r.result);
        }
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    for (size_t i = 0; i < 2; ++i)
        litryn_paragraph_reuse_destroy(reuse[i]);
    puts("PASS a word typed over many lines resumes the search at its last lines");
    return true;
}

/* A word wider than the measure typed near the end of a long paragraph fails the first tolerance
 * pass, whose kept search, resumed from the one before it that selected, shares that one's
 * checkpoints before the word and selected nothing itself: it holds no step of a selection, and the
 * next letters' first passes, resumed from it, take none (PARAGRAPH_OPTIMIZATION "Resumed search").
 * The word deleted, the pass selects again. Each lays the paragraph out as a search without the
 * store, and with reuse_verify every kept search is one from the paragraph's start. */
static bool a_search_that_selects_nothing_keeps_no_steps(void)
{
    static const char *const words[] = {"harbour", "nets", "at", "quiet", "gulls", "a", "boats"};
    static const char *const wide = " unbreakablewordwiderthanthemeasure";
    char text[2048];
    size_t n = 0;
    for (size_t i = 0; i < 220; ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? " " : "",
                              words[(i * 5 + i / 4) % 7]);
    }
    CHECK(n + 64 < sizeof(text));
    /* At the end of the word most of the way through the paragraph. */
    const size_t at = (size_t)(strchr(text + n * 4 / 5, ' ') - text);

    const struct
    {
        size_t at, deleted;
        const char *inserted;
    } edits[] = {{0, 0, ""},          {at, 0, wide},    {at + strlen(wide) + 3, 0, "x"},
                 {at - 40, 0, "y"},   {n / 10, 0, "z"}, {at + 2, strlen(wide), ""},
                 {n * 9 / 10, 0, "w"}};

    litryn_paragraph_reuse *reuse[2];
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[0]) == LITRYN_OK);
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[1]) == LITRYN_OK);
    const unsigned char identity[] = {5};
    size_t resumed = 0;
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        const size_t inserted = strlen(edits[e].inserted);
        char *place = text + edits[e].at;
        memmove(place + inserted, place + edits[e].deleted, strlen(place + edits[e].deleted) + 1);
        memcpy(place, edits[e].inserted, inserted);
        setup s = {0};
        backend b = {0};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 120);
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result && litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK);
        /* Three checkpoints at least, one of them past the first before every edit but one. */
        CHECK(expected.line_count > 64);
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        for (unsigned verify = 0; verify < 2; ++verify)
        {
            q.reuse = reuse[verify];
            q.reuse_verify = verify != 0;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                               &r) == LITRYN_OK &&
                  r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
            CHECK(v.line_count == expected.line_count &&
                  value_fingerprint(&v) == value_fingerprint(&expected));
            resumed += r.interactive.resumed_states != 0;
            litryn_paragraph_optimizer_destroy(r.result);
        }
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    litryn_paragraph_reuse_destroy(reuse[0]);
    litryn_paragraph_reuse_destroy(reuse[1]);
    CHECK(resumed == 2 * (sizeof(edits) / sizeof(*edits) - 1));
    puts("PASS a search that selects nothing keeps no steps of the one it resumed from");
    return true;
}

/* A test backend certifying every hyphen but the one at `refused` and those after it. */
typedef struct partly_certified
{
    backend *backend;
    size_t refused;
} partly_certified;

static litryn_result certify_before(void *user, const litryn_discretionary_intrinsic_request *q,
                                    litryn_discretionary_intrinsic_certificate *out)
{
    const partly_certified *c = user;
    if (q->boundary >= c->refused)
    {
        *out = (litryn_discretionary_intrinsic_certificate){0};
        return LITRYN_OK;
    }
    return certify_bounded(c->backend, q, out);
}

static size_t drawn(litryn_u32 *seed, litryn_u32 below)
{
    *seed = *seed * 1664525u + 1013904223u;
    return (*seed >> 8) % below;
}

/* A paragraph of random words, hyphens in the first three fifths of it and only the last of them
 * uncertified, composed, then typed in twice near its end. Its last word, wider than the measure,
 * fails every pass but the last. */
static bool restarting_paragraph(litryn_u32 seed, size_t *restarts)
{
    static const char *const words[] = {"harbour", "nets", "at",    "quiet", "responsibility",
                                        "gulls",   "a",    "boats", "early", "interpretation"};
    char text[4096];
    size_t n = 0;
    size_t hyphens = 0;
    language l = {0};
    const size_t count = 200 + drawn(&seed, 200);
    for (size_t i = 0; i < count; ++i)
    {
        const char *word = words[drawn(&seed, 10)];
        const size_t length = strlen(word);
        const size_t at = n + (i != 0);
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? " " : "", word);
        if (length > 8 && hyphens < 64 && i < count * 3 / 5)
        {
            l.words[hyphens] = at;
            l.lengths[hyphens] = length;
            l.boundaries[hyphens++] = at + 3 + drawn(&seed, 5);
        }
    }
    l.count = hyphens;
    const size_t end = n;
    CHECK(n + 48 < sizeof(text));
    strcpy(text + n, " unbreakablewordwiderthanthemeasure");
    spacing p = {.stretch = 2 + (int64_t)drawn(&seed, 24)};
    p.shrink = (int64_t)drawn(&seed, 10);
    const int64_t width = 100 + 10 * (int64_t)drawn(&seed, 20);
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    const unsigned char identity[] = {5};
    for (size_t e = 0; e < 3; ++e)
    {
        if (e)
        {
            char *at = text + end - 20 * e;
            memmove(at + 1, at, strlen(at) + 1);
            *at = (char)('a' + e);
        }
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        partly_certified c = {.backend = &b,
                              .refused = hyphens ? l.boundaries[hyphens - 1] : SIZE_MAX};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, width);
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_before,
                                                        .discretionary_intrinsic_user = &c};
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result && litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK);
        *restarts += cold.interactive.width_restarts > 1;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        q.reuse = reuse;
        q.reuse_verify = true;
        litryn_paragraph_optimizer_report r;
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, &r) ==
                  LITRYN_OK &&
              r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
        CHECK((r.interactive.resumed_states != 0) == (e != 0));
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    litryn_paragraph_reuse_destroy(reuse);
    return true;
}

/* A pass whose search gives up part of the way, at a hyphen it cannot weigh against the starts it
 * retired, is kept to there: what the pass before found past it is no part of it, so with
 * reuse_verify the search resumed after an edit near the paragraph's end is the one from its start
 * (PARAGRAPH_OPTIMIZATION "Resumed search"). */
static bool a_search_that_restarts_is_kept_to_there(void)
{
    size_t restarts = 0;
    for (litryn_u32 seed = 61; seed < 91; ++seed)
    {
        CHECK(restarting_paragraph(seed, &restarts));
    }
    CHECK(restarts > 30);
    puts("PASS a search that restarts is kept to there");
    return true;
}

/* An edit before a long paragraph's first line that makes that line overfull adds one large
 * offset to every total after it while every later frontier is the last search's: the search
 * converges on the last one with that offset, and with reuse_verify every state equals a search
 * from the paragraph's start, so no decision past the edit read a total but relative to another
 * of the same frontier (PARAGRAPH_OPTIMIZATION "Resumed search"). */
static bool resumed_large_offset(void)
{
    static const char *const words[] = {"harbour",        "nets",  "at", "quiet",
                                        "responsibility", "gulls", "a",  "interpretation",
                                        "boats",          "early"};
    char text[4096];
    size_t n = 0;
    for (size_t i = 0; i < 300; ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? " " : "",
                              words[(i * 7 + i / 3) % 10]);
    }
    CHECK(n < 3000);
    /* The store and the builds share one allocator, which each failure below fails once. */
    static test_allocator_state memory;
    memory = (test_allocator_state){0};
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &reuse) == LITRYN_OK);
    const unsigned char identity[] = {11};
    litryn_u64 overflow = 0;
    for (size_t e = 0; e < 3; ++e)
    {
        if (e)
        {
            /* A word no line holds, then longer. */
            const char *word =
                e == 1 ? "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz " : "abcdefghijklm";
            const size_t length = strlen(word);
            memmove(text + length, text, strlen(text) + 1);
            memcpy(text, word, length);
        }
        setup s = {0};
        backend b = {0};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60);
        const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                        .spacing_intrinsic_user = &p,
                                                        .discretionary_intrinsic = certify_bounded,
                                                        .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o,
                                                           &cold) == LITRYN_OK &&
              cold.result);
        litryn_paragraph_optimizer_view expected;
        CHECK(litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK &&
              expected.line_count > 48);
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        q.reuse_verify = true;
        litryn_paragraph_optimizer_report r;
        if (e == 2)
        {
            /* Every allocation of a converging resumed search fails cleanly: nothing held, and
             * what the store it was branched from holds as it was. */
            const size_t retained = memory.live_count;
            size_t sites = 0;
            for (size_t site = 0; site <= sites; site += 1 + site / 64)
            {
                CHECK(litryn_paragraph_reuse_branch(reuse, &q.reuse) == LITRYN_OK);
                const size_t before = memory.attempts;
                memory.fail_on_attempt = site ? before + site : 0;
                const litryn_result built = litryn_paragraph_optimizer_build_interactive(
                    test_allocator_make(&memory), &q, &o, &r);
                memory.fail_on_attempt = 0;
                CHECK(site || (built == LITRYN_OK && r.result));
                sites = site ? sites : memory.attempts - before;
                if (built == LITRYN_OK)
                {
                    litryn_paragraph_optimizer_destroy(r.result);
                }
                litryn_paragraph_reuse_destroy(q.reuse);
                CHECK(memory.live_count == retained && !memory.metadata_error);
            }
            CHECK(sites > 8);
            q.reuse = reuse;
        }
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&memory), &q, &o,
                                                           &r) == LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
        /* Edited at its start, the search loads nothing: whatever it takes of the last search is
         * past where it converged, with the first line's overflow grown by the offset. */
        CHECK((r.interactive.resumed_states != 0) == (e != 0));
        CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow > overflow || e == 0);
        overflow = litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow;
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        cleanup(&s);
    }
    CHECK(overflow > 0);
    litryn_paragraph_reuse_destroy(reuse);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a large offset from an edit at a paragraph's start converges, verified");
    return true;
}

static bool measured_reuse_scope(void)
{
    setup s = {0};
    backend b = {0};
    language l = {0};
    spacing p = {.stretch = 15, .shrink = 10};
    CHECK(prepare(&s, "aaa bbb ccc\n\nddd eee fff", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    /* Every paragraph has an identity of its own; a restored plan keeps its paragraph's. */
    litryn_u64 identities[2] = {0};
    litryn_layout_unit widths[] = {35, 95, 45, 75, 25, 80};
    const unsigned char identity[] = {1};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
    q.line_measures = widths;
    q.line_measure_count = 6;
    for (unsigned attempt = 0; attempt < 6; ++attempt)
    {
        if (attempt == 2)
            widths[0] = 65;
        if (attempt == 4)
            q.line_measure_count = 1;
        if (attempt == 5)
            q.line_measure_count = 0;
        q.reuse = NULL;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&q, &cold, &expected));
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                           &r) == LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK && v.paragraph_count == 2);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected));
        CHECK(!litryn_paragraph_optimizer_paragraph_at(expected.result, 0).identity &&
              !litryn_paragraph_optimizer_paragraph_at(expected.result, 1).identity);
        CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).identity &&
              litryn_paragraph_optimizer_paragraph_at(v.result, 1).identity);
        CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).identity !=
              litryn_paragraph_optimizer_paragraph_at(v.result, 1).identity);
        if (attempt == 1 || attempt == 3)
            CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).identity == identities[0] &&
                  litryn_paragraph_optimizer_paragraph_at(v.result, 1).identity == identities[1]);
        if (attempt == 2)
            CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).identity != identities[0]);
        identities[0] = litryn_paragraph_optimizer_paragraph_at(v.result, 0).identity;
        identities[1] = litryn_paragraph_optimizer_paragraph_at(v.result, 1).identity;
        if (attempt == 1 || attempt == 3)
            CHECK(r.reuse_hits == 2 && !r.work.edges);
        if (attempt == 2)
            CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 0).mode !=
                  LITRYN_PARAGRAPH_REUSED_PLAN);
        if (attempt == 5)
            CHECK(r.reuse_hits == 0); /* Uniform search has a different work/admission contract. */
        litryn_line_compose_view composed;
        CHECK(litryn_line_compose_get(v.composition, &composed) == LITRYN_OK);
        for (size_t i = 0; i < v.line_count; ++i)
        {
            CHECK(litryn_paragraph_optimizer_line_at(v.result, i).selected.measure ==
                      litryn_paragraph_optimizer_line_at(expected.result, i).selected.measure &&
                  litryn_line_compose_line_at(&composed, i).max_inline_advance ==
                      (i < q.line_measure_count ? widths[i] : 55));
        }
        litryn_paragraph_optimizer_destroy(r.result);
        litryn_paragraph_optimizer_destroy(cold.result);
    }
    litryn_paragraph_reuse_destroy(reuse);
    cleanup(&s);
    return true;
}

#include "paragraph_optimizer_area_cases.h"
#include "paragraph_optimizer_candidate_cases.h"
#include "paragraph_optimizer_free_cases.h"
#include "paragraph_optimizer_hyphen_cases.h"
#include "paragraph_optimizer_line_cases.h"
#include "paragraph_optimizer_object_cases.h"
#include "paragraph_optimizer_table_cases.h"
#include "paragraph_optimizer_walk_cases.h"

static bool measured_search(void)
{
    const char *texts[] = {"aaa bbb ccc ddd", "aaa bbb\\newline()ccc ddd", "aaa bbb\u2028ccc ddd",
                           "ab­cdefgh ij", "a b c d e f g"};
    const litryn_layout_unit widths[][4] = {{35, 95, 45, 75},   {95, 35, 75, 45}, {40, 40, 40, 40},
                                            {15, 120, 15, 120}, {65, 25, 85, 35}, {25, 15, 95, 35}};
    for (size_t text = 0; text < sizeof(texts) / sizeof(*texts); ++text)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {.stretch = 15, .shrink = 10};
        CHECK(prepare(&s, texts[text], 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        const uint64_t before = lower_snapshot(&s);
        for (size_t shape = 0; shape < sizeof(widths) / sizeof(*widths); ++shape)
        {
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
            q.line_measures = widths[shape];
            q.line_measure_count = 4;
            q.scoring.adjacent_fitness_demerits = 10000;
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view v;
            CHECK(optimize(&q, &r, &v));
            litryn_line_compose_view composed;
            if (!exhaustive(&s, &q, &v))
            {
                fprintf(stderr, "measure oracle text=%zu shape=%zu\n", text, shape);
                return false;
            }
            CHECK(litryn_line_compose_get(v.composition, &composed) == LITRYN_OK);
            for (size_t i = 0; i < v.line_count; ++i)
            {
                const litryn_layout_unit expected = i < 4 ? widths[shape][i] : 55;
                CHECK(litryn_paragraph_optimizer_line_at(v.result, i).selected.measure ==
                          expected &&
                      litryn_line_compose_line_at(&composed, i).max_inline_advance == expected);
            }
            CHECK(quality_reuse(&q, NULL, &v));
            CHECK(differential(&q, true, false, NULL));
            litryn_paragraph_optimizer_destroy(r.result);
        }
        litryn_paragraph_optimizer_request invalid = request(&s, &b, &p, 55);
        invalid.line_measure_count = 1;
        litryn_paragraph_optimizer_report sentinel;
        memset(&sentinel, 0x5a, sizeof(sentinel));
        litryn_paragraph_optimizer_report refused = sentinel;
        CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &invalid, &refused) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !memcmp(&refused, &sentinel, sizeof(refused)));
        const litryn_layout_unit invalid_width = 0;
        invalid.line_measures = &invalid_width;
        CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &invalid, &refused) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !memcmp(&refused, &sentinel, sizeof(refused)));
        if (text == 0)
        {
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
            q.line_measures = widths[0];
            q.line_measure_count = 4;
            litryn_paragraph_optimizer_report r;
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &r) ==
                      LITRYN_OK &&
                  r.result);
            const size_t attempts = memory.attempts;
            litryn_paragraph_optimizer_destroy(r.result);
            CHECK(!memory.live_count && !memory.metadata_error);
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                r = sentinel;
                CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &r) ==
                          LITRYN_ERROR_OUT_OF_MEMORY &&
                      !memcmp(&r, &sentinel, sizeof(r)));
                CHECK(!memory.live_count && !memory.metadata_error);
            }
        }
        CHECK(lower_snapshot(&s) == before);
        cleanup(&s);
    }
    puts("PASS variable-measure exhaustive objective, forced boundaries and exact plan reuse");
    return true;
}

#ifdef LITRYN_TEST_HARFBUZZ
static bool harfbuzz_prepared_optimizer(void)
{
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1);
    hb_font_t *font_object = hb_font_create(face);
    hb_font_set_scale(font_object, 123, 456);
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, hb_nominal, NULL, NULL);
    hb_font_funcs_set_glyph_h_advance_func(funcs, hb_advance, NULL, NULL);
    hb_font_set_funcs(font_object, funcs, NULL, NULL);
    setup s = {0};
    backend b = {.concat = true};
    language l = {.words = {6}, .lengths = {8}, .boundaries = {10}, .count = 1};
    CHECK(prepare(&s, "aa bb abcdefgh zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    spacing p = {0};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 110);
    litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system()};
    q.resolve_font = hb_resolve;
    q.font_user = font_object;
    q.shape = litryn_typesetting_harfbuzz_shape;
    q.shape_user = &ctx;
    q.spacing_policy = NULL;
    litryn_paragraph_optimizer_report a;
    litryn_paragraph_optimizer_report z;
    litryn_paragraph_optimizer_view av;
    litryn_paragraph_optimizer_view zv;
    litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &a) == LITRYN_OK &&
          a.result);
    size_t exact_calls = litryn_test_hb_trace.calls;
    litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
    CHECK(litryn_paragraph_optimizer_build_interactive(
              litryn_allocator_system(), &q,
              &(litryn_paragraph_interactive_options){.discretionary_intrinsic = certify_simple,
                                                      .discretionary_intrinsic_user = &b},
              &z) == LITRYN_OK &&
          z.result);
    CHECK(litryn_paragraph_optimizer_get(a.result, &av) == LITRYN_OK &&
          litryn_paragraph_optimizer_get(z.result, &zv) == LITRYN_OK);
    CHECK(value_fingerprint(&av) == value_fingerprint(&zv));
    /* Without spacing capacity only the exact fit at 110 is within tolerance: pass 1 composes it,
     * reusing the boundary once. */
    CHECK(z.interactive.prepared_boundaries == 1 && z.interactive.prepared_reuse_edges == 1 &&
          litryn_paragraph_optimizer_paragraph_at(zv.result, 0).pass == 1);
    CHECK(z.interactive.search_shaper_calls == 2);
    CHECK(litryn_test_hb_trace.calls == 4 && exact_calls == 4);
    bool bot = false, eot = false, nonbot_eot = false;
    for (size_t i = 0; i < litryn_test_hb_trace.calls; ++i)
    {
        CHECK(litryn_test_hb_trace.clusters[i] == HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
        CHECK(litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);
        bool begin = (litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_BOT) != 0;
        bool end = (litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_EOT) != 0;
        bot |= begin;
        eot |= end;
        nonbot_eot |= !begin && end;
    }
    int x;
    int y;
    hb_font_get_scale(font_object, &x, &y);
    CHECK(bot && eot && nonbot_eot && x == 123 && y == 456);
    litryn_paragraph_optimizer_destroy(a.result);
    litryn_paragraph_optimizer_destroy(z.result);
    cleanup(&s);
    hb_font_funcs_destroy(funcs);
    hb_font_destroy(font_object);
    hb_face_destroy(face);
    puts("HarfBuzz prepared: one boundary, one reuse, two search shapes + two final shapes; "
         "exact value and flags/scale match");
    return true;
}

static bool harfbuzz_prefix_chain(bool expanded, bool tracked)
{
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1);
    hb_font_t *font_object = hb_font_create(face);
    hb_font_set_scale(font_object, 123, 456);
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, hb_nominal, NULL, NULL);
    hb_font_funcs_set_glyph_h_advance_func(funcs, hb_advance, NULL, NULL);
    hb_font_set_funcs(font_object, funcs, NULL, NULL);
    setup s = {0};
    backend b = {.concat = true};
    language l = {
        .words = {3, 3, 3}, .lengths = {26, 26, 26}, .boundaries = {8, 16, 24}, .count = 3};
    CHECK(prepare(&s, "aa abcdefghijklmnopqrstuvwxyz zz", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    spacing p = {0};
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 90);
    litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system()};
    q.resolve_font = hb_resolve;
    q.font_user = font_object;
    q.shape = litryn_typesetting_harfbuzz_shape;
    q.shape_user = &ctx;
    q.spacing_policy = NULL;
    tracking_test_policy tp = {.stretch = 1, .shrink = 1};
    if (tracked)
    {
        q.tracking_policy = track_policy;
        q.tracking_user = &tp;
    }
    expansion_policy ep = {.stretch = 20000, .shrink = 20000};
    if (expanded)
    {
        q.expansion_policy = expand_policy;
        q.expansion_user = &ep;
        q.max_inline_advance = 91;
    }
    litryn_paragraph_optimizer_report a;
    litryn_paragraph_optimizer_report z;
    litryn_paragraph_optimizer_view av;
    litryn_paragraph_optimizer_view zv;
    litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
    CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &a) == LITRYN_OK &&
          a.result);
    size_t exact_calls = litryn_test_hb_trace.calls;
    litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
    CHECK(litryn_paragraph_optimizer_build_interactive(
              litryn_allocator_system(), &q,
              &(litryn_paragraph_interactive_options){.discretionary_intrinsic = certify_bounded,
                                                      .discretionary_intrinsic_user = &b,
                                                      .expansion_intrinsic = expand_intrinsic,
                                                      .expansion_intrinsic_user = &ep,
                                                      .tracking_intrinsic = track_intrinsic,
                                                      .tracking_intrinsic_user = &tp},
              &z) == LITRYN_OK &&
          z.result);
    CHECK(litryn_paragraph_optimizer_get(a.result, &av) == LITRYN_OK &&
          litryn_paragraph_optimizer_get(z.result, &zv) == LITRYN_OK);
    CHECK(tracking_fingerprint(&av) == tracking_fingerprint(&zv) && zv.line_count == 4);
    /* The word is wider than the measure: the first tolerance pass parks the starts before it
     * (PARAGRAPH_OPTIMIZATION "Dead starts"); every later end is a patch, which they still compose.
     * Without a tracking policy it refuses two lines unseen as too short ("Short lines"), one of
     * them after a hyphen. */
    CHECK(z.interactive.prepared_boundaries == 3 &&
          z.interactive.compact_prefix_prepared_edges == 3 &&
          z.interactive.compact_prefix_safe_edges == (tracked ? 6 : 5) &&
          z.interactive.short_skipped_edges == (tracked ? 0 : 2) && z.interactive.dead_starts);
    CHECK(!z.work.materialized_edges && z.interactive.search_shaper_calls == 6);
    CHECK(litryn_test_hb_trace.calls == 12 && exact_calls > 12);
    for (size_t i = 0; i < 12; ++i)
    {
        CHECK(litryn_test_hb_trace.clusters[i] == HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
        CHECK(litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);
        CHECK(((litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_BOT) != 0) == (i % 2 == 1));
        CHECK(((litryn_test_hb_trace.flags[i] & HB_BUFFER_FLAG_EOT) != 0) == (i % 2 == 0));
    }
    int x;
    int y;
    hb_font_get_scale(font_object, &x, &y);
    CHECK(x == 123 && y == 456);
    printf(
        "HarfBuzz expanded=%u tracked=%u A->B->C: 6 preparation + 6 replay shapes vs %zu exact; no "
        "compact-edge "
        "shaping; exact flags/scale/value\n",
        expanded, tracked, exact_calls);
    litryn_paragraph_optimizer_destroy(a.result);
    litryn_paragraph_optimizer_destroy(z.result);
    cleanup(&s);
    hb_font_funcs_destroy(funcs);
    hb_font_destroy(font_object);
    hb_face_destroy(face);
    return true;
}

#endif

#ifdef LITRYN_TEST_EXPANSION
static litryn_result expansion_limit(void *user, const litryn_font_expansion_policy_request *q,
                                     litryn_font_expansion_limit *out)
{
    (void)user;
    (void)q;
    *out = (litryn_font_expansion_limit){
        .adjustable = true, .stretch_ppm = 20000, .shrink_ppm = 20000};
    return LITRYN_OK;
}

#ifdef LITRYN_TEST_MARGIN_PROTRUSION
static litryn_result downstream_tracking(void *user, const litryn_tracking_policy_request *q,
                                         litryn_tracking_capacity *out)
{
    (void)user;
    (void)q;
    *out = (litryn_tracking_capacity){.adjustable = true, .stretch = 3, .shrink = 3};
    return LITRYN_OK;
}
#endif

static bool expansion_immutability(void)
{
    setup s = {0};
    backend b = {.concat = true};
    language lp = {0};
    spacing p = {.stretch = 20, .shrink = 5};
    CHECK(prepare(&s, "aaa bbb ccc ddd eee fff", 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &lp));
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 75);
    uint64_t expected = 0;
    for (unsigned interactive = 0; interactive < 2; ++interactive)
    {
        litryn_paragraph_optimizer_report r;
        litryn_result status =
            interactive ? litryn_paragraph_optimizer_build_interactive(
                              litryn_allocator_system(), &q,
                              &(litryn_paragraph_interactive_options){
                                  .spacing_intrinsic = intrinsic, .spacing_intrinsic_user = &p},
                              &r)
                        : litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &r);
        CHECK(status == LITRYN_OK && r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
        uint64_t before = value_fingerprint(&v);
        if (!interactive)
            expected = before;
        CHECK(before == expected);
        CHECK(expected == UINT64_C(0xe99106ef0b727e63));
        CHECK(!v.expansion && !v.expansion_line_count);
        CHECK(!r.interactive.expansion_fragment_queries &&
              !r.interactive.expansion_intrinsic_calls && !r.interactive.expansion_policy_calls &&
              !r.interactive.expansion_patch_queries);
        litryn_font_expansion_request eq = {.justification = v.justification,
                                            .policy = expansion_limit};
        litryn_font_expansion_report expanded;
        CHECK(litryn_font_expansion_build(litryn_allocator_system(), &eq, &expanded) == LITRYN_OK &&
              expanded.result);
        CHECK(before == value_fingerprint(&v));
#ifdef LITRYN_TEST_MARGIN_PROTRUSION
        litryn_tracking_request tq = {.expansion = expanded.result};
        litryn_tracking_report tr;
        CHECK(litryn_tracking_build(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
        litryn_margin_protrusion_request pq = {.tracking = tr.result};
        litryn_margin_protrusion_report pr;
        CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK &&
              pr.result);
        CHECK(before == value_fingerprint(&v));
#ifdef LITRYN_TEST_LINE_GEOMETRY
        litryn_line_geometry_request gq = {
            .protrusion = pr.result, .font_metrics = geometry_metrics, .strut = geometry_strut};
        litryn_line_geometry_report gr;
        CHECK(litryn_line_geometry_build(litryn_allocator_system(), &gq, &gr) == LITRYN_OK &&
              gr.result);
#ifdef LITRYN_TEST_BLOCK_LAYOUT
        litryn_block_layout_request bq = {.geometry = gr.result};
        litryn_block_layout_report br;
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK &&
              br.result);
#ifdef LITRYN_TEST_PAGINATION
        litryn_pagination_request pageq = {.layout = br.result, .page_block_extent = 20};
        litryn_pagination_report pager;
        CHECK(litryn_pagination_build(litryn_allocator_system(), &pageq, &pager) == LITRYN_OK &&
              pager.result);
#ifdef LITRYN_TEST_GLYPH_GEOMETRY
        litryn_glyph_geometry_request glyphq = {.pagination = pager.result};
        litryn_glyph_geometry_report glyphr;
        CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &glyphq, &glyphr) ==
              LITRYN_OK);
        litryn_glyph_geometry_destroy(glyphr.result);
#endif
        litryn_pagination_destroy(pager.result);
#endif
        litryn_block_layout_destroy(br.result);
#endif
        litryn_line_geometry_destroy(gr.result);
#endif
        litryn_margin_protrusion_destroy(pr.result);
        litryn_tracking_destroy(tr.result);
        CHECK(before == value_fingerprint(&v));
#endif
        litryn_font_expansion_destroy(expanded.result);
        CHECK(before == value_fingerprint(&v));
        litryn_paragraph_optimizer_destroy(r.result);
    }
#ifdef LITRYN_TEST_MARGIN_PROTRUSION
    uint64_t expanded_expected = 0;
    q.expansion_policy = expansion_limit;
    for (unsigned interactive = 0; interactive < 2; ++interactive)
    {
        litryn_paragraph_optimizer_report r;
        CHECK((interactive ? litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(),
                                                                          &q, NULL, &r)
                           : litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &r)) ==
                  LITRYN_OK &&
              r.result);
        litryn_paragraph_optimizer_view v;
        CHECK(litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK && v.expansion);
        uint64_t before = expansion_fingerprint(&v);
        if (!interactive)
            expanded_expected = before;
        CHECK(before == expanded_expected);
        litryn_tracking_request tq = {.expansion = v.expansion, .policy = downstream_tracking};
        litryn_tracking_report tr;
        CHECK(litryn_tracking_build(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
        litryn_margin_protrusion_request pq = {.tracking = tr.result};
        litryn_margin_protrusion_report pr;
        CHECK(litryn_margin_protrusion_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK &&
              pr.result);
        CHECK(expansion_fingerprint(&v) == before);
#ifdef LITRYN_TEST_LINE_GEOMETRY
        litryn_line_geometry_request gq = {
            .protrusion = pr.result, .font_metrics = geometry_metrics, .strut = geometry_strut};
        litryn_line_geometry_report gr;
        CHECK(litryn_line_geometry_build(litryn_allocator_system(), &gq, &gr) == LITRYN_OK &&
              gr.result);
#ifdef LITRYN_TEST_BLOCK_LAYOUT
        litryn_block_layout_request bq = {.geometry = gr.result};
        litryn_block_layout_report br;
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK &&
              br.result);
#ifdef LITRYN_TEST_PAGINATION
        litryn_pagination_request pageq = {.layout = br.result, .page_block_extent = 20};
        litryn_pagination_report pager;
        CHECK(litryn_pagination_build(litryn_allocator_system(), &pageq, &pager) == LITRYN_OK &&
              pager.result);
#ifdef LITRYN_TEST_GLYPH_GEOMETRY
        litryn_glyph_geometry_request glyphq = {.pagination = pager.result};
        litryn_glyph_geometry_report glyphr;
        CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &glyphq, &glyphr) ==
              LITRYN_OK);
        litryn_glyph_geometry_destroy(glyphr.result);
#endif
        litryn_pagination_destroy(pager.result);
#endif
        litryn_block_layout_destroy(br.result);
#endif
        litryn_line_geometry_destroy(gr.result);
#endif
        litryn_margin_protrusion_destroy(pr.result);
        litryn_tracking_destroy(tr.result);
        CHECK(expansion_fingerprint(&v) == before);
        litryn_paragraph_optimizer_destroy(r.result);
    }
    printf("tracking/protrusion preserve expansion-aware exact/interactive optimizer: %016llx\n",
           (unsigned long long)expanded_expected);
#endif
    cleanup(&s);
    printf("expansion preserves exact/interactive optimizer artifacts: %016llx\n",
           (unsigned long long)expected);
    return true;
}
#endif

#include "paragraph_optimizer_capacity_cases.h"
#include "paragraph_optimizer_own_line_cases.h"
#ifdef LITRYN_TEST_HARFBUZZ
#include "paragraph_optimizer_whole_line_cases.h"
#endif

/* `hyphenate-limit` and `hyphenate-zone` (LANGUAGE §6): no automatic hyphen after that many
 * consecutive lines ending in one, nor where the line ended before its word would leave the zone
 * or less empty. Over widths, limits and zones the exact build, the interactive route (with and
 * without width retirement, and its oracle) and complete traversal select the same lines, the
 * exhaustive oracle the same objective, no run passes the limit, and some width's lines move for
 * each. */
static bool hyphenate_limits(void)
{
    /* Three words, each with automatic breaks after its third and fifth letters. */
    const char *text = "abcdefgh abcdefgh abcdefgh";
    language l = {.count = 6};
    for (size_t w = 0; w < 3; ++w)
    {
        l.words[2 * w] = l.words[2 * w + 1] = 9 * w;
        l.lengths[2 * w] = l.lengths[2 * w + 1] = 8;
        l.boundaries[2 * w] = 9 * w + 3;
        l.boundaries[2 * w + 1] = 9 * w + 5;
    }
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    size_t moved = 0, zoned = 0, binding = 0, cases = 0;
    static const int64_t zones[] = {0, 30, 60};
    for (int64_t measure = 30; measure <= 130; measure += 5)
    {
        size_t unlimited[16] = {0}, unlimited_count = 0;
        for (litryn_u32 limit = 0; limit <= 3; ++limit)
            for (size_t zi = 0; zi < sizeof(zones) / sizeof(*zones); ++zi)
            {
                spacing p = {.stretch = 20, .shrink = 10};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, measure);
                q.scoring.automatic_hyphenation_penalty = 5;
                q.scoring.hyphenate_limit = limit;
                q.scoring.hyphenate_zone = zones[zi];
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                CHECK(optimize(&q, &r, &v));
                CHECK(exhaustive(&s, &q, &v));
                size_t run = 0, longest = 0;
                for (size_t i = 0; i < v.line_count; ++i)
                {
                    run = litryn_paragraph_optimizer_line_at(v.result, i).selected.source ==
                                  LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                              ? run + 1
                              : 0;
                    longest = run > longest ? run : longest;
                }
                CHECK(!limit || longest <= limit);
                if (!limit && !zi)
                {
                    unlimited_count = v.line_count;
                    for (size_t i = 0; i < v.line_count && i < 16; ++i)
                        unlimited[i] = litryn_paragraph_optimizer_line_at(v.result, i)
                                           .selected.consumed_boundary;
                    binding += longest > 1;
                }
                if ((limit == 1 || !limit) && (limit || zi))
                {
                    bool same = v.line_count == unlimited_count;
                    for (size_t i = 0; same && i < v.line_count && i < 16; ++i)
                        same = unlimited[i] == litryn_paragraph_optimizer_line_at(v.result, i)
                                                   .selected.consumed_boundary;
                    moved += !same && !zi;
                    zoned += !same && !limit;
                }
                for (unsigned route = 0; route < 3; ++route)
                {
                    litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                              .spacing_intrinsic_user = &p,
                                                              .discretionary_intrinsic =
                                                                  certify_bounded,
                                                              .discretionary_intrinsic_user = &b,
                                                              .complete_traversal = route == 1,
                                                              .retirement_oracle = route == 2};
                    litryn_paragraph_optimizer_report z;
                    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(),
                                                                       &q, &o, &z) == LITRYN_OK &&
                          z.result && z.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY);
                    CHECK(!z.interactive.retirement_oracle_failures &&
                          !z.interactive.retirement_oracle_overstated &&
                          !z.interactive.retirement_oracle_mismatches);
                    litryn_paragraph_optimizer_view zv;
                    CHECK(litryn_paragraph_optimizer_get(z.result, &zv) == LITRYN_OK);
                    CHECK(zv.line_count == v.line_count &&
                          litryn_paragraph_optimizer_paragraph_at(zv.result, 0).demerits ==
                              litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits &&
                          litryn_paragraph_optimizer_paragraph_at(zv.result, 0).overflow ==
                              litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow);
                    for (size_t i = 0; i < v.line_count; ++i)
                        CHECK(litryn_paragraph_optimizer_line_at(zv.result, i)
                                  .selected.consumed_boundary ==
                              litryn_paragraph_optimizer_line_at(v.result, i)
                                  .selected.consumed_boundary);
                    litryn_paragraph_optimizer_destroy(z.result);
                }
                litryn_paragraph_optimizer_destroy(r.result);
                ++cases;
            }
    }
    printf("optimizer hyphenate limits and zones: %zu cases, %zu widths hyphenating twice in a "
           "row, %zu moved by a limit of one, %zu by a zone\n",
           cases, binding, moved, zoned);
    CHECK(binding && moved && zoned);
    cleanup(&s);
    return true;
}

/* `full-justify` (LANGUAGE §6, PARAGRAPH_OPTIMIZATION "Justified last lines"): a justified
 * paragraph's last line is scored and set as a soft line is, and one that cannot fill its measure
 * costs 10000 flat. Every width and capacity equals the exhaustive oracle, which builds the same
 * justification with justify_last and scores it independently, under both objectives; the indexed
 * interactive route, its complete traversal and its retirement oracle select the same lines; a
 * last line the ranges can fill is set to the measure, and some widths take other breaks than
 * with a ragged last line. */
static bool justified_last_lines(void)
{
    const char *texts[] = {"abcdefgh abcdefgh abcdefgh", "aaa bbb ccc ddd ee f"};
    size_t cases = 0, moved = 0, filled = 0;
    for (size_t t = 0; t < 2; ++t)
    {
        language l = {0};
        if (!t)
        {
            l.count = 6;
            for (size_t w = 0; w < 3; ++w)
            {
                l.words[2 * w] = l.words[2 * w + 1] = 9 * w;
                l.lengths[2 * w] = l.lengths[2 * w + 1] = 8;
                l.boundaries[2 * w] = 9 * w + 3;
                l.boundaries[2 * w + 1] = 9 * w + 5;
            }
        }
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        CHECK(prepare(&s, texts[t], 0, &b, LITRYN_TYPESETTING_AUTO));
        CHECK(hyphenate(&s, &l));
        for (int64_t measure = 30; measure <= 130; measure += 5)
            for (unsigned scenario = 0; scenario < 3; ++scenario)
            {
                spacing p = {.stretch = (int64_t)scenario * 15, .shrink = 10};
                litryn_paragraph_optimizer_request q = request(&s, &b, &p, measure);
                q.scoring.automatic_hyphenation_penalty = 5;
                litryn_paragraph_optimizer_report ragged_report;
                litryn_paragraph_optimizer_view ragged;
                CHECK(optimize(&q, &ragged_report, &ragged));
                q.justify_last = true;
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view v;
                CHECK(optimize(&q, &r, &v));
                CHECK(exhaustive(&s, &q, &v));
                bool same = v.line_count == ragged.line_count;
                for (size_t i = 0; same && i < v.line_count; ++i)
                    same = litryn_paragraph_optimizer_line_at(v.result, i)
                               .selected.consumed_boundary ==
                           litryn_paragraph_optimizer_line_at(ragged.result, i)
                               .selected.consumed_boundary;
                moved += !same;
                litryn_justification_view jv;
                CHECK(litryn_justification_get(v.justification, &jv) == LITRYN_OK &&
                      jv.line_count == v.line_count);
                const litryn_justification_line *last = &jv.lines[jv.line_count - 1];
                CHECK(last->justified);
                if (last->total_stretch >= last->target_advance - last->effective_natural_advance &&
                    last->target_advance >= last->effective_natural_advance - last->total_shrink)
                {
                    CHECK(last->final_advance == last->target_advance && !last->residual);
                    ++filled;
                }
                for (unsigned route = 0; route < 3; ++route)
                {
                    litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                              .spacing_intrinsic_user = &p,
                                                              .discretionary_intrinsic =
                                                                  certify_bounded,
                                                              .discretionary_intrinsic_user = &b,
                                                              .complete_traversal = route == 1,
                                                              .retirement_oracle = route == 2};
                    litryn_paragraph_optimizer_report z;
                    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(),
                                                                       &q, &o, &z) == LITRYN_OK &&
                          z.result && z.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY);
                    CHECK(!z.interactive.retirement_oracle_failures &&
                          !z.interactive.retirement_oracle_overstated &&
                          !z.interactive.retirement_oracle_mismatches);
                    litryn_paragraph_optimizer_view zv;
                    CHECK(litryn_paragraph_optimizer_get(z.result, &zv) == LITRYN_OK);
                    CHECK(zv.line_count == v.line_count &&
                          litryn_paragraph_optimizer_paragraph_at(zv.result, 0).demerits ==
                              litryn_paragraph_optimizer_paragraph_at(v.result, 0).demerits &&
                          litryn_paragraph_optimizer_paragraph_at(zv.result, 0).overflow ==
                              litryn_paragraph_optimizer_paragraph_at(v.result, 0).overflow);
                    for (size_t i = 0; i < v.line_count; ++i)
                        CHECK(litryn_paragraph_optimizer_line_at(zv.result, i)
                                  .selected.consumed_boundary ==
                              litryn_paragraph_optimizer_line_at(v.result, i)
                                  .selected.consumed_boundary);
                    litryn_paragraph_optimizer_destroy(z.result);
                }
                litryn_paragraph_optimizer_destroy(r.result);
                litryn_paragraph_optimizer_destroy(ragged_report.result);
                ++cases;
            }
        cleanup(&s);
    }
    printf("optimizer justified last lines: %zu cases, %zu moved from a ragged last line, %zu last "
           "lines filled\n",
           cases, moved, filled);
    CHECK(moved && filled);
    return true;
}

/* A segment with an automatic hyphenation break whose penalty exceeds the line penalty is searched
 * first without such breaks, which selects only where its best path costs less than any hyphen
 * would (PARAGRAPH_OPTIMIZATION "Tolerance passes"): at every measure the lines are the
 * exhaustive search's and the complete traversal's, which searches in the passes alone; some
 * measure selects without a hyphen and some needs one; and a penalty at most the line penalty
 * never searches without them. */
static bool hyphen_free_first(void)
{
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {.words = {0, 9}, .lengths = {8, 8}, .boundaries = {4, 13}, .count = 2};
    spacing p = {.stretch = 20, .shrink = 10};
    CHECK(prepare(&s, "abcdefgh ijklmnop qr st", 0, &b, LITRYN_TYPESETTING_AUTO));
    CHECK(hyphenate(&s, &l));
    /* With a penalty just above one line's, paths through lines that still fit can already cost
     * too much to prove the result without hyphens. Their cost says nothing about their width. */
    static const unsigned penalties[] = {10, 11, 100};
    size_t selected = 0, rejected = 0;
    for (int64_t measure = 60; measure <= 240; measure += 5)
        for (size_t penalty = 0; penalty < sizeof(penalties) / sizeof(*penalties); ++penalty)
        {
            litryn_paragraph_optimizer_request q = request(&s, &b, &p, measure);
            q.scoring.automatic_hyphenation_penalty = penalties[penalty];
            litryn_paragraph_optimizer_report r, complete;
            litryn_paragraph_optimizer_view v, cv;
            CHECK(optimize(&q, &r, &v));
            CHECK(exhaustive(&s, &q, &v));
            const litryn_paragraph_interactive_options traversal = {.complete_traversal = true};
            CHECK(litryn_paragraph_optimizer_build_interactive(
                      litryn_allocator_system(), &q, &traversal, &complete) == LITRYN_OK &&
                  complete.result &&
                  litryn_paragraph_optimizer_get(complete.result, &cv) == LITRYN_OK);
            CHECK(value_fingerprint(&cv) == value_fingerprint(&v) &&
                  !complete.interactive.hyphen_free_segments);
            const litryn_paragraph_interactive_options proof = {.spacing_intrinsic = intrinsic,
                                                                .spacing_intrinsic_user = &p,
                                                                .discretionary_intrinsic =
                                                                    certify_bounded,
                                                                .discretionary_intrinsic_user = &b,
                                                                .retirement_oracle = true};
            litryn_paragraph_optimizer_report verified;
            litryn_paragraph_optimizer_view vv;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q,
                                                               &proof, &verified) == LITRYN_OK &&
                  verified.result &&
                  litryn_paragraph_optimizer_get(verified.result, &vv) == LITRYN_OK);
            CHECK(!verified.interactive.retirement_oracle_failures &&
                  !verified.interactive.retirement_oracle_overstated &&
                  !verified.interactive.retirement_oracle_mismatches &&
                  value_fingerprint(&vv) == value_fingerprint(&v));
            litryn_paragraph_optimizer_destroy(verified.result);
            const litryn_paragraph_interactive_work *w = &r.interactive;
            CHECK(penalty ? w->hyphen_free_segments == 1 : !w->hyphen_free_segments);
            selected += w->hyphen_free_selected;
            rejected += w->hyphen_free_segments && !w->hyphen_free_selected &&
                        litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens;
            CHECK(!w->hyphen_free_selected ||
                  !litryn_paragraph_optimizer_paragraph_at(v.result, 0).automatic_hyphens);
            litryn_paragraph_optimizer_destroy(complete.result);
            litryn_paragraph_optimizer_destroy(r.result);
        }
    CHECK(selected && rejected);
    printf("PASS hyphen-free first search: %zu selected, %zu hyphenated\n", selected, rejected);
    cleanup(&s);
    return true;
}

static bool long_paragraph_whole(void)
{
    return long_paragraph(64);
}

#ifdef LITRYN_TEST_HARFBUZZ
static bool harfbuzz_prefix_chains(void)
{
    return harfbuzz_prefix_chain(false, false) && harfbuzz_prefix_chain(true, false) &&
           harfbuzz_prefix_chain(true, true);
}
#endif

/* The default mode's units, which ctest runs in shards (shard_selected), between the random texts
 * with objects, which take longest, and the variants of the first-line search. */
static bool (*const suite_cases[])(void) = {
    measured_search,
    equal_score_tie,
    long_keep_with_next,
    fitness_penalty,
    terminal_and_plan_validation,
    penalties,
    hyphen_free_first,
    patches,
    prefix_identity,
    failures,
    locality,
    greedy_equivalence,
    long_paragraph_whole,
    arithmetic,
    global,
    automatic,
    oracle_matrix,
    hyphenate_limits,
    justified_last_lines,
    piece_values,
    hyphens_in_keys,
    resumed_search,
    lines_kept_at_any_length,
    equal_sentences_converge,
    converges_past_the_edit,
    lines_that_came_another_way,
    resumed_random_paragraphs,
    resumed_proofs,
    dead_starts_end_a_failed_pass,
    dead_pass_without_hyphens_ends,
    parked_hyphen_intervals,
    lines_from_two_ends,
    kept_line_origins,
    origin_churn,
    resumed_long_word,
    a_search_that_selects_nothing_keeps_no_steps,
    a_search_that_restarts_is_kept_to_there,
    resumed_large_offset,
    measured_reuse_scope,
    measured_refinement,
    region_top_spacing,
    first_line_indents,
    explicit_region_transitions,
    continuing_region_transitions,
    region_search,
    line_oriented_search,
    paragraph_composers,
    repeated_regions,
    leading_first_lines,
    changed_rooms,
    kept_regions,
    short_runs_stand,
    words_go_on,
    blocks_leave_none,
    few_words_beside,
    column_balance,
    keep_groups_keep_their_breaks,
    split_lanes,
    a_placed_path_reads_no_other_break,
    candidates_made_where_read,
    own_lines_random,
    own_lines_follow_the_text,
    caps_take_another_width,
    heights_of_chosen_lines,
    heights_after_a_kept_line,
    hyphens_across_regions,
    span_bands,
    grid_lines,
    footnote_areas,
    footnote_balance,
    notes_below_text,
    table_cells_stand,
    keep_released,
    note_edited,
    scaling_asked_near_an_edit,
    note_bodies_stay,
    texts_change,
    tables_edited,
    balanced_edited,
    spans_edited,
    paragraphs_again,
    placements_are_bounded,
    free_and_beside_every,
    object_finds_room,
    objects_apart,
#ifdef LITRYN_TEST_HARFBUZZ
    harfbuzz_optimizer,
    harfbuzz_prepared_optimizer,
    harfbuzz_prefix_chains,
#endif
};

enum
{
    OBJECT_UNITS = 3, /* Each twenty random texts with objects. */
    SUITE_CASES = sizeof(suite_cases) / sizeof(*suite_cases),
    SUITE_UNITS = OBJECT_UNITS + SUITE_CASES + FIRST_LINE_VARIANTS
};

static bool optimizer_suite(shard_selection *selection)
{
    for (uint64_t i = 0; i < OBJECT_UNITS; ++i)
        if (shard_selected(selection) && !objects_in_text(i, 20, OBJECT_UNITS))
            return false;
    for (size_t i = 0; i < SUITE_CASES; ++i)
        if (shard_selected(selection) && !suite_cases[i]())
            return false;
    for (unsigned variant = 0; variant < FIRST_LINE_VARIANTS; ++variant)
        if (shard_selected(selection) && !first_line_breaks(variant))
            return false;
    if (!selection->taken)
    {
        printf("optimizer suite fingerprint=%016llx\n", (unsigned long long)suite);
        puts("PASS paragraph optimizer");
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--kept-line-origins"))
        return kept_line_origins() ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "--objects-in-text"))
        return objects_in_text(strtoull(argv[2], NULL, 10), strtoull(argv[3], NULL, 10), 1) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "--free-and-beside"))
        return free_and_beside(strtoull(argv[2], NULL, 10), strtoull(argv[3], NULL, 10)) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "--own-lines"))
        return own_lines_from(strtoull(argv[2], NULL, 10), strtoull(argv[3], NULL, 10)) ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--own-line-work"))
        return own_lines_follow_the_text() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--proofs"))
        return resumed_proofs() ? 0 : 1;
    if (argc == 4 && (!strcmp(argv[1], "--resumed-hyphens") || !strcmp(argv[1], "--resumed-edges")))
        return resumed_from(strtoull(argv[2], NULL, 10), strtoull(argv[3], NULL, 10),
                            !strcmp(argv[1], "--resumed-edges"))
                   ? 0
                   : 1;
    if (argc == 4 && !strcmp(argv[1], "--few-words"))
        return few_words_from(strtoull(argv[2], NULL, 10), strtoull(argv[3], NULL, 10),
                              &(size_t){0}, &(size_t){0})
                   ? 0
                   : 1;
    if (argc == 2 && !strcmp(argv[1], "--footnotes"))
        return footnote_areas() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--balanced"))
        return column_balance() && footnote_balance() && balanced_edited() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--across"))
        return hyphens_across_regions() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--placements-beside"))
        return placements_are_bounded() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--notes-below"))
        return notes_below_text() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--table-cells"))
        return table_cells_stand() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--walks"))
        return keep_released() && note_edited() && scaling_asked_near_an_edit() &&
                       note_bodies_stay() && texts_change() && tables_edited() &&
                       balanced_edited() && spans_edited() && paragraphs_again()
                   ? 0
                   : 1;
    if (argc == 2 && !strcmp(argv[1], "--notes-below-stretches"))
        return notes_below_stretches() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--notes-below-bands"))
        return notes_below_bands() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--capacity-exchange"))
        return capacity_exchange() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--capacity-desired"))
        return capacity_desired_sides() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--tracking"))
        return tracking_aware_suite() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--tracking-facts"))
        return tracking_work(1024, false, false) && tracking_work(64, true, false) &&
                       tracking_work(256, true, false)
                   ? 0
                   : 1;
    if (argc == 2 && !strcmp(argv[1], "--tracking-allocations"))
        return tracking_reference_allocations() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--tracking-long"))
        return tracking_work(256, false, true) && tracking_work(64, true, true) &&
                       tracking_work(256, true, true)
                   ? 0
                   : 1;
    if (argc == 2 && !strcmp(argv[1], "--tracking-long-reference"))
        return tracking_work(1024, false, true) ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--expansion"))
        return expansion_aware_suite() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--expansion-long"))
        return expansion_work(1024, false, false) && expansion_work(256, false, true) ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--expansion-long-reference"))
        return expansion_work(1024, false, true) ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--expansion-long-liang"))
        return expansion_work(64, true, true) && expansion_work(256, true, true) ? 0 : 1;
#ifdef LITRYN_TEST_EXPANSION
    if (argc == 2 && !strcmp(argv[1], "--expansion-immutability"))
        return expansion_immutability() ? 0 : 1;
#endif
    /* A sharded mode runs its units, or with K/M every M-th from the K-th (ctest runs the
     * shards); its partition mode with M proves M shards take every unit once. */
    static const struct
    {
        const char *mode, *partition, *name;
        bool (*run)(shard_selection *);
        size_t units;
    } sharded[] = {
        {"--suite", "--suite-shards", "suite", optimizer_suite, SUITE_UNITS},
        {"--capacity", "--capacity-shards", "capacity", capacity_suite, CAPACITY_UNITS},
        {"--retirement-oracle", "--retirement-oracle-shards", "retirement-oracle",
         capacity_retirement_oracle, CAPACITY_ORACLE_UNITS},
#ifdef LITRYN_TEST_HARFBUZZ
        {"--whole-lines", "--whole-line-shards", "whole-line", whole_line_shaping,
         WHOLE_LINE_UNITS},
#if defined(LITRYN_TEST_EXPANSION) && defined(LITRYN_TEST_MARGIN_PROTRUSION) && \
    defined(LITRYN_TEST_LINE_GEOMETRY) && defined(LITRYN_TEST_BLOCK_LAYOUT) && \
    defined(LITRYN_TEST_PAGINATION) && defined(LITRYN_TEST_GLYPH_GEOMETRY)
        {"--patch-extents", "--patch-extent-shards", "patch-extent", patch_extents,
         PATCH_EXTENT_UNITS},
#endif
#endif
    };
    for (size_t m = 0; argc >= 2 && m < sizeof sharded / sizeof *sharded; ++m)
    {
        if (argc == 3 && !strcmp(argv[1], sharded[m].partition))
            return shard_partition(strtoul(argv[2], NULL, 10), sharded[m].units, sharded[m].run,
                                   sharded[m].name)
                       ? 0
                       : 1;
        if (strcmp(argv[1], sharded[m].mode) || argc > 3)
            continue;
        shard_selection selection = {0};
        if (argc == 3 && !test_part(argv[2], &selection.shard, &selection.shards))
        {
            fprintf(stderr, "usage: %s %s [K/M]\n", argv[0], sharded[m].mode);
            return 2;
        }
        return sharded[m].run(&selection) ? 0 : 1;
    }
#ifndef LITRYN_OPTIMIZER_BENCH
    if (argc == 1)
        return optimizer_suite(&(shard_selection){0}) ? 0 : 1;
#endif
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz_optimizer() || !harfbuzz_prepared_optimizer() ||
        !harfbuzz_prefix_chain(false, false) || !harfbuzz_prefix_chain(true, false) ||
        !harfbuzz_prefix_chain(true, true))
        return 1;
#endif
    if (argc == 2 && !strcmp(argv[1], "--outgoing"))
        return prefix_identity_reuse(true) && outgoing_matrix() && outgoing_replay_guard() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--prefix-identity"))
        return prefix_identity_reuse(false) && fixed_tracking_routes() && desired_spacing_routes()
                   ? 0
                   : 1;
    if (argc == 2 && !strcmp(argv[1], "--fitting"))
        return fitting_backtracking() && start_fitting() && fitting_retirement() &&
                       scaled_window(false) && scaled_window(true)
                   ? 0
                   : 1;
    if (argc == 2 && !strcmp(argv[1], "--quality"))
        return quality_matrix() && quality_arithmetic() && candidate_policy_failures() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--bench-prose"))
        return fast_work(64, 3) && fast_work(256, 3) ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--bench-liang"))
        return fast_work(64, 1) && fast_work(256, 1) && fast_work(64, 2) && fast_work(64, 3) &&
                       fast_work(256, 3)
                   ? 0
                   : 1;
#ifdef LITRYN_OPTIMIZER_BENCH
    if (argc == 1)
        return fast_work(64, 0) && fast_work(256, 0) && fast_work(1024, 0) && fast_work(64, 1) &&
                       fast_work(256, 1) && fast_work(64, 2) && fast_work(64, 3) &&
                       fast_work(256, 3)
                   ? 0
                   : 1;
#endif
    if (argc == 2 && !strcmp(argv[1], "--bench"))
        return fast_work(64, 0) && fast_work(256, 0) && fast_work(1024, 0) && fast_work(64, 1) &&
                       fast_work(256, 1) && fast_work(64, 2) && fast_work(64, 3) &&
                       fast_work(256, 3)
                   ? 0
                   : 1;
    if (argc == 2 && !strcmp(argv[1], "--fast-long"))
        return fast_work(1024, 0) ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--fast"))
        return fast_suite() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--long"))
        return long_paragraph(1024) ? 0 : 1;
    fprintf(stderr, "usage: %s [--suite [K/M] | mode]\n", argv[0]);
    return 2;
}
