#include "authored_reuse.h"
#include "line_discretionary.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "shaping_records.h"
#include "test.h"
#include "text_bytes.h"
#include "text_itemize.h"
#include "utf8.h"

#include <stdint.h>
#include <string.h>
#ifdef LITRYN_TEST_HARFBUZZ
#include "harfbuzz_trace.h"
#include "typesetting_harfbuzz.h"
#endif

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
    unsigned policy_kind, invalid, font_failure, shape_failure;
    bool concat, missing_cap, combine, zero, multiple, fallback, mutate_policy;
    size_t minimum_shape, policies, fonts, shapes, original_shapes;
    litryn_u32 upem;
    unsigned tokens[64];
    const char *replacement;
    char policy_bytes[32];

    struct
    {
        bool bot, eot;
        size_t length, pre, post;
        litryn_typesetting_face face;
        unsigned char text[128];
    } calls[64];
} backend;

static litryn_result policy_fn(void *user, const litryn_line_discretionary_policy_request *q,
                               litryn_line_discretionary_transform *t, bool *available)
{
    backend *b = user;
    ++b->policies;
    *available = b->invalid != 20;
    if (b->invalid == 21)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    const char *mark = b->replacement ? b->replacement : "‐";
    *t = (litryn_line_discretionary_transform){.left = {.logical_start = q->trigger_start,
                                                        .logical_length = q->trigger_length,
                                                        .utf8 = (const unsigned char *)mark,
                                                        .length = strlen(mark)},
                                               .right = {.logical_start = q->boundary}};
    if (b->policy_kind == 1 || b->policy_kind == 2)
        t->left.length = 0;
    if (b->policy_kind == 2)
    {
        t->right.utf8 = (const unsigned char *)mark;
        t->right.length = strlen(mark);
    }
    if (b->policy_kind == 3)
    {
        --t->left.logical_start;
        ++t->left.logical_length;
        t->left.utf8 = (const unsigned char *)"X‐";
        t->left.length = 4;
        t->right.logical_length = 1;
        t->right.utf8 = (const unsigned char *)"Y";
        t->right.length = 1;
    }
    if (b->mutate_policy)
    {
        memcpy(b->policy_bytes, "‐", 4);
        t->left.utf8 = (const unsigned char *)b->policy_bytes;
        t->left.length = 3;
    }
    switch (b->invalid)
    {
        case 1:
            ++t->left.logical_start;
            --t->left.logical_length;
            break; /* mid SHY scalar */
        case 2:
            t->left.logical_start = q->boundary;
            t->left.logical_length = 0;
            break;
        case 3:
            ++t->left.logical_length;
            break;
        case 4:
            --t->right.logical_start;
            break;
        case 5:
            t->right.logical_length = q->logical_length + 1;
            break;
        case 6:
            t->left.logical_start = 0;
            t->left.logical_length = q->boundary;
            break;
        case 7:
            t->left.logical_start = 1;
            t->left.logical_length = q->boundary - 1;
            break;
        case 8:
            t->right.logical_length = 1;
            break;
        case 9:
            t->left.logical_length = SIZE_MAX;
            break;
        case 22:
            t->left.length = SIZE_MAX;
            break;
        case 10:
            t->left.utf8 = (const unsigned char *)"\xc0\xaf";
            t->left.length = 2;
            break;
        case 11:
            t->left.utf8 = (const unsigned char *)"\xed\xa0\x80";
            t->left.length = 3;
            break;
        case 12:
            t->left.utf8 = (const unsigned char *)"\xf0\x9f";
            t->left.length = 2;
            break;
        case 13:
            t->left.utf8 = NULL;
            t->left.length = 1;
            break;
        default:
            break;
    }
    return LITRYN_OK;
}

static litryn_result font_fn(void *user, const litryn_typesetting_font_request *q,
                             litryn_typesetting_font *out)
{
    backend *b = user;
    bool display = q->domain == LITRYN_TYPESETTING_DISPLAY;
    if (display && b->font_failure == 3)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    litryn_u32 first = display ? q->display_scalars[0].value : q->scalars[0].value;
    if (display)
    {
        ++b->fonts;
        if (b->mutate_policy)
            memset(b->policy_bytes, '?', 3);
    }
    *out = (litryn_typesetting_font){
        .found = !(display && (b->font_failure == 2 || (b->font_failure == 4 && first == 0x2010))),
        .face = {.value =
                     display && (b->font_failure == 1 || (b->fallback && first == 0x2010)) ? 2 : 1},
        .token = &b->tokens[b->fonts % 64]};
    return LITRYN_OK;
}

static litryn_result shape_fn(void *user, const litryn_typesetting_shape_request *q,
                              litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    backend *b = user;
    bool display = q->domain == LITRYN_TYPESETTING_DISPLAY;
    *accepted = true;
    if (display)
    {
        if (b->shapes < 64)
        {
            size_t i = b->shapes;
            b->calls[i].bot = q->beginning;
            b->calls[i].eot = q->ending;
            b->calls[i].length = q->logical_length;
            b->calls[i].face = q->face;
            for (size_t c = 0; c < q->pre_context_count; ++c)
                b->calls[i].pre += q->pre_context[c].length;
            for (size_t c = 0; c < q->post_context_count; ++c)
                b->calls[i].post += q->post_context[c].length;
            if (q->logical_length <= 128)
                memcpy(b->calls[i].text, litryn_typesetting_shape_text(q), q->logical_length);
        }
        ++b->shapes;
        if (b->shape_failure == 1)
        {
            *accepted = false;
            return LITRYN_OK;
        }
        if (b->shape_failure == 2)
            return LITRYN_OK;
        if (b->shape_failure == 13)
            return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    else
        ++b->original_shapes;
    litryn_typesetting_shaper_glyph glyphs[8192];
    size_t n = 0;
    size_t start = 0;
    litryn_utf8_decoder d = {.valid = true};
    for (size_t i = 0; i < q->logical_length; ++i)
        if (litryn_utf8_decode_byte(&d, litryn_typesetting_shape_text(q)[i]))
        {
            if (n >= 8190)
                return LITRYN_ERROR_LIMIT;
            litryn_u32 value = litryn_utf8_decoded_scalar(&d);
            litryn_u32 flags = 0;
            if (display && q->logical_length < b->minimum_shape)
                flags = LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            glyphs[n++] = (litryn_typesetting_shaper_glyph){.glyph = value + (display ? 1000U : 0U),
                                                            .cluster_start =
                                                                display && b->combine ? 0 : start,
                                                            .x_advance = display ? 12 : 10,
                                                            .flags = flags};
            if (display && b->multiple)
            {
                glyphs[n] = glyphs[n - 1];
                ++n;
            }
            start = i + 1;
        }
    if (q->direction == LITRYN_TYPESETTING_RTL)
        for (size_t i = 0; i < n / 2; ++i)
        {
            litryn_typesetting_shaper_glyph swap = glyphs[i];
            glyphs[i] = glyphs[n - 1 - i];
            glyphs[n - 1 - i] = swap;
        }
    litryn_u32 cap =
        b->concat && !(display && b->missing_cap) ? LITRYN_TYPESETTING_CONCAT_SAFETY_VALID : 0;
    litryn_u32 upem = b->upem ? b->upem : 1;
    if (display && n != 0)
        switch (b->shape_failure)
        {
            case 4:
                upem = 0;
                break;
            case 5:
                glyphs[0].cluster_start = q->logical_length;
                break;
            case 6:
                if (n > 1)
                {
                    glyphs[0].cluster_start = 1;
                    glyphs[1].cluster_start = 0;
                }
                break;
            case 7:
                glyphs[0].x_advance = INT64_MAX;
                break;
            case 8:
                glyphs[0].flags = UINT32_MAX;
                break;
            case 9:
                return emit(sink, glyphs, SIZE_MAX, upem, cap);
            case 10:
                cap = UINT32_MAX;
                break;
            case 11:
                glyphs[0].glyph = UINT64_MAX;
                break;
            case 12:
                glyphs[n - 1].cluster_start = q->logical_length - 1;
                break;
            default:
                break;
        }
    if (display && b->zero)
        n = 0;
    litryn_result status = emit(sink, glyphs, n, upem, cap);
    if (status == LITRYN_OK && display && b->shape_failure == 3)
        status = emit(sink, glyphs, n, upem, cap);
    return status;
}

typedef struct setup
{
    fixture f;
    litryn_typography_result *typography;
    litryn_text_itemize_report input;
    litryn_text_itemization_view iv;
    litryn_typesetting_report original;
    litryn_typesetting_view tv;
    litryn_linebreak_report breaks;
    litryn_lineflow_report handoff;
} setup;

static bool finish(setup *s, backend *b)
{
    CHECK(itemize(&s->f, s->typography, &s->input, &s->iv));
    litryn_typesetting_request tq = {.itemization = s->input.result,
                                     .resolve_font = font_fn,
                                     .font_user = b,
                                     .shape = shape_fn,
                                     .shape_user = b};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &tq, &s->original) == LITRYN_OK &&
          s->original.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(litryn_typesetting_get(s->original.result, &s->tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s->original.result, NULL,
                                   &s->breaks) == LITRYN_OK);
    litryn_lineflow_request fq = {.linebreak = s->breaks.result, .max_inline_advance = 1};
    CHECK(litryn_lineflow_build(litryn_allocator_system(), &fq, &s->handoff) == LITRYN_OK);
    CHECK(s->handoff.outcome == LITRYN_LINEFLOW_RESHAPE_REQUIRED &&
          s->handoff.reason == LITRYN_LINEFLOW_SOFT_HYPHEN);
    return true;
}

static bool prepare(setup *s, const char *text, backend *b, unsigned mode)
{
    CHECK(create(&s->f, text, mode));
    CHECK(resolve(&s->f, &s->typography));
    return finish(s, b);
}

static void cleanup(setup *s)
{
    litryn_linebreak_destroy(s->breaks.result);
    litryn_typesetting_destroy(s->original.result);
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
}

static litryn_line_discretionary_request request(setup *s, backend *b)
{
    return (litryn_line_discretionary_request){.linebreak = s->breaks.result,
                                               .handoff = s->handoff,
                                               .policy = policy_fn,
                                               .policy_user = b,
                                               .resolve_font = font_fn,
                                               .font_user = b,
                                               .shape = shape_fn,
                                               .shape_user = b};
}

static bool execute(setup *s, backend *b, litryn_line_discretionary_report *r,
                    litryn_line_discretionary_view *v)
{
    litryn_line_discretionary_request q = request(s, b);
    CHECK(litryn_line_discretionary_build(litryn_allocator_system(), &q, r) == LITRYN_OK);
    if (r->outcome != LITRYN_LINE_DISCRETIONARY_READY)
        fprintf(stderr, "outcome=%d\n", r->outcome);
    CHECK(r->outcome == LITRYN_LINE_DISCRETIONARY_READY && r->result);
    CHECK(litryn_line_discretionary_get(r->result, v) == LITRYN_OK);
    CHECK(v->patch_count == 2 && v->linebreak == s->breaks.result);
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_line_discretionary_cluster *c = &v->clusters[i];
        CHECK(c->display_length && c->display_start + c->display_length <= v->display_length);
        CHECK(c->mapping_count != 0 && c->first_mapping + c->mapping_count <= v->mapping_count);
        const litryn_line_discretionary_patch *p = &v->patches[v->runs[c->run].patch];
        CHECK(c->display_start >= p->display_start &&
              c->display_start + c->display_length <= p->display_start + p->display_length);
        for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            CHECK(v->glyphs[g].cluster == i);
    }
    return true;
}

static uint32_t mix(uint32_t hash, uint64_t value)
{
    for (unsigned i = 0; i < 8; ++i)
    {
        hash ^= (uint32_t)(value & 255U);
        hash *= UINT32_C(16777619);
        value >>= 8;
    }
    return hash;
}

static uint32_t fingerprint(const litryn_line_discretionary_view *v)
{
    uint32_t h = UINT32_C(2166136261);
    for (size_t i = 0; i < v->display_length; ++i)
        h = mix(h, v->display_utf8[i]);
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_line_discretionary_mapping *m = &v->mappings[i];
        h = mix(h, m->patch);
        h = mix(h, m->display_start);
        h = mix(h, m->display_length);
        h = mix(h, m->origin);
        h = mix(h, m->logical_start);
        h = mix(h, m->logical_length);
    }
    for (size_t i = 0; i < v->patch_count; ++i)
    {
        const litryn_line_discretionary_patch *p = &v->patches[i];
        h = mix(h, p->logical_start);
        h = mix(h, p->logical_length);
        h = mix(h, p->display_start);
        h = mix(h, p->display_length);
        h = mix(h, (uint64_t)p->natural_advance);
        h = mix(h, p->first_run);
        h = mix(h, p->run_count);
    }
    for (size_t i = 0; i < v->run_count; ++i)
    {
        const litryn_line_discretionary_run *r = &v->runs[i];
        h = mix(h, r->display_start);
        h = mix(h, r->display_length);
        h = mix(h, r->face.value);
        h = mix(h, r->level);
        h = mix(h, r->direction);
        h = mix(h, r->units_per_em);
        h = mix(h, r->capabilities);
        for (size_t j = 0; j < 4; ++j)
            h = mix(h, r->script.tag[j]);
    }
    for (size_t i = 0; i < v->glyph_count; ++i)
    {
        const litryn_typesetting_glyph *g = &v->glyphs[i];
        h = mix(h, g->glyph);
        h = mix(h, g->cluster);
        h = mix(h, (uint64_t)(int64_t)g->x_advance);
        h = mix(h, (uint64_t)(int64_t)g->y_advance);
        h = mix(h, (uint64_t)(int64_t)g->x_offset);
        h = mix(h, (uint64_t)(int64_t)g->y_offset);
        h = mix(h, g->flags);
    }
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_line_discretionary_cluster *c = &v->clusters[i];
        h = mix(h, c->run);
        h = mix(h, c->display_start);
        h = mix(h, c->display_length);
        h = mix(h, c->first_glyph);
        h = mix(h, c->glyph_count);
        h = mix(h, c->flags);
        h = mix(h, c->first_mapping);
        h = mix(h, c->mapping_count);
    }
    return h;
}

static bool policies(void)
{
    const char *expected[] = {"ab‐cd", "abcd", "ab‐cd", "aX‐Yd"};
    for (unsigned k = 0; k < 4; ++k)
    {
        setup s;
        backend b = {.policy_kind = k};
        CHECK(prepare(&s, "ab­cd", &b, k % 3));
        unsigned char original[6];
        memcpy(original, text_at(&s.iv, 0), 6);
        litryn_typesetting_glyph old[16];
        const size_t old_bytes = shaping_copy(&s.tv, LITRYN_TYPESETTING_GLYPHS, old, sizeof old);
        CHECK(old_bytes != SIZE_MAX);
        litryn_line_discretionary_report r;
        litryn_line_discretionary_view v;
        CHECK(execute(&s, &b, &r, &v));
        CHECK(v.display_length == strlen(expected[k]) &&
              memcmp(v.display_utf8, expected[k], v.display_length) == 0);
        CHECK(v.patches[0].logical_start == 0 && v.patches[0].logical_length == 4 &&
              v.patches[1].logical_start == 4);
        CHECK(v.patches[0].display_length == (k == 1 || k == 2 ? 2U : 5U));
        CHECK(v.patches[0].prefix_splice_safe && v.patches[1].suffix_splice_safe);
        const litryn_line_discretionary_mapping *m = &v.mappings[1];
        CHECK(m->origin == LITRYN_LINE_DISCRETIONARY_REPLACEMENT &&
              m->logical_start == (k == 3 ? 1U : 2U));
        CHECK(m->logical_length == (k == 3 ? 3U : 2U));
        /* Replacement -> logical SHY -> actual itemization source contribution. */
        bool mapped = false;
        for (size_t i = 0; i < s.iv.mapping_count; ++i)
        {
            const litryn_text_mapping x_value = litryn_text_mapping_get(&s.iv, i);
            const litryn_text_mapping *x = &x_value;
            if (x->logical_start <= 2 && x->logical_start + x->logical_length >= 4)
            {
                CHECK(x->origin.start + 2 - x->logical_start == 2);
                CHECK(x->origin.length == x->logical_length);
                CHECK(s.iv.source.id.value == source_id.value);
                mapped = true;
            }
        }
        CHECK(mapped);
        if (k == 2)
            CHECK(v.mappings[2].origin == LITRYN_LINE_DISCRETIONARY_INSERTION &&
                  v.mappings[2].logical_start == 4 && v.mappings[2].logical_length == 0);
        CHECK(text_reads(&s.iv, 0, original, 6) &&
              shaping_same(&s.tv, LITRYN_TYPESETTING_GLYPHS, old, old_bytes));
        CHECK(b.policies == 1 && b.calls[0].bot && b.calls[0].eot && b.calls[b.shapes - 1].bot &&
              b.calls[b.shapes - 1].eot);
        printf("policy=%u fingerprint=%08x display=", k, (unsigned)fingerprint(&v));
        for (size_t i = 0; i < v.display_length; ++i)
            printf("%02x", v.display_utf8[i]);
        printf(" runs=%zu clusters=%zu maps=%zu widths=%lld/%lld\n", v.run_count, v.cluster_count,
               v.mapping_count, (long long)v.patches[0].natural_advance,
               (long long)v.patches[1].natural_advance);
        litryn_line_discretionary_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

static bool display_shapes(void)
{
    const char *replacements[] = {"-", "‐", "xy", "é", "👩‍💻", ""};
    const size_t egcs[] = {5, 5, 6, 5, 5, 4};
    for (size_t i = 0; i < 6; ++i)
    {
        setup s;
        backend b = {.replacement = replacements[i]};
        CHECK(prepare(&s, "ab­cd", &b, 0));
        litryn_line_discretionary_report r;
        litryn_line_discretionary_view v;
        CHECK(execute(&s, &b, &r, &v));
        CHECK(r.work.egcs == egcs[i] && r.work.resolver_calls == egcs[i]);
        litryn_line_discretionary_destroy(r.result);
        cleanup(&s);
    }
    for (unsigned i = 0; i < 5; ++i)
    {
        setup s;
        backend b = {.fallback = i == 0,
                     .combine = i == 1,
                     .multiple = i == 2,
                     .zero = i == 3,
                     .mutate_policy = i == 4};
        CHECK(prepare(&s, "ab­cd", &b, 0));
        litryn_line_discretionary_report r;
        litryn_line_discretionary_view v;
        CHECK(execute(&s, &b, &r, &v));
        if (i == 0)
        {
            CHECK(v.run_count == 3 && v.runs[1].face.value == 2 && v.runs[1].display_length == 3);
            CHECK(b.calls[0].bot && !b.calls[0].eot && !b.calls[1].bot && b.calls[1].eot);
        }
        if (i == 1)
            CHECK(v.clusters[0].mapping_count == 2);
        if (i == 2)
            CHECK(v.clusters[0].glyph_count == 2);
        if (i == 3)
            CHECK(v.glyph_count == 0 && v.cluster_count == 2 && v.patches[0].natural_advance == 0);
        if (i == 4)
            CHECK(memcmp(v.display_utf8, "ab‐cd", 7) == 0);
        litryn_line_discretionary_destroy(r.result);
        cleanup(&s);
    }
    setup s;
    backend b = {.policy_kind = 2, .upem = 7};
    CHECK(prepare(&s, "אב­גד", &b, 0));
    litryn_line_discretionary_report r;
    litryn_line_discretionary_view v;
    CHECK(execute(&s, &b, &r, &v));
    for (size_t i = 0; i < v.run_count; ++i)
    {
        const litryn_line_discretionary_run *run = &v.runs[i];
        CHECK(run->direction == LITRYN_TYPESETTING_RTL);
        for (size_t g = run->first_glyph + 1; g < run->first_glyph + run->glyph_count; ++g)
            CHECK(v.clusters[v.glyphs[g - 1].cluster].display_start <=
                  v.clusters[v.glyphs[g].cluster].display_start); /* In logical order. */
    }
    CHECK(v.patches[0].natural_advance == 3 && v.patches[1].natural_advance == 5);
    litryn_line_discretionary_destroy(r.result);
    cleanup(&s);
    /* Terminal SHY and empty sides retain consumed provenance without fake glyphs. */
    b = (backend){.policy_kind = 1};
    CHECK(prepare(&s, "­", &b, 0));
    CHECK(execute(&s, &b, &r, &v));
    CHECK(v.display_length == 0 && v.run_count == 0 && v.mapping_count == 1 &&
          v.mappings[0].logical_length == 2);
    litryn_line_discretionary_destroy(r.result);
    cleanup(&s);
    b = (backend){.policy_kind = 2};
    CHECK(prepare(&s, "ab­", &b, 0));
    CHECK(execute(&s, &b, &r, &v));
    CHECK(v.patches[1].logical_length == 0 && v.patches[1].display_length == 3);
    litryn_line_discretionary_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool inherited_context(void)
{
    const char *texts[] = {"ab­\\strong{cd}", "ab­אב", "ab­\\format(font-family: \"Other\"){cd}",
                           "x\\newline()ab­cd"};
    for (size_t i = 0; i < 4; ++i)
    {
        setup s;
        backend b = {.policy_kind = 2};
        CHECK(prepare(&s, texts[i], &b, 0));
        litryn_line_discretionary_report r;
        litryn_line_discretionary_view v;
        CHECK(execute(&s, &b, &r, &v));
        const litryn_line_discretionary_run *run = &v.runs[v.patches[1].first_run];
        const litryn_typesetting_run_view old_at =
            litryn_typesetting_run_at(&s.tv, v.patches[1].original_run);
        const litryn_typesetting_run_view *old = &old_at;
        CHECK(run->level == old->record->level &&
              memcmp(run->script.tag, old->record->script.tag, 4) == 0);
        CHECK(run->key.weight == old->record->key.weight &&
              run->key.family.length == old->record->key.family.length);
        litryn_line_discretionary_destroy(r.result);
        cleanup(&s);
    }
    setup s;
    backend b = {.replacement = "́", .font_failure = 1};
    CHECK(prepare(&s, "e­", &b, 0));
    litryn_line_discretionary_request q = request(&s, &b);
    litryn_line_discretionary_report r;
    CHECK(litryn_line_discretionary_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_LINE_DISCRETIONARY_FONT_IDENTITY_CHANGED && !r.result);
    CHECK(b.fonts == 1 && b.shapes == 0);
    cleanup(&s);
    b = (backend){.font_failure = 4};
    CHECK(prepare(&s, "ab­cd", &b, 0));
    q = request(&s, &b);
    CHECK(litryn_line_discretionary_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_LINE_DISCRETIONARY_FONT_UNAVAILABLE && !r.result);
    CHECK(b.fonts == 3);
    cleanup(&s);
    return true;
}

static bool invalid_inputs(void)
{
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "ab­cd", &b, 0));
    for (unsigned i = 0; i < 7; ++i)
    {
        litryn_line_discretionary_request q = request(&s, &b);
        if (i == 0)
            q.handoff.reason = LITRYN_LINEFLOW_UNSAFE_SHAPING;
        if (i == 1)
            q.handoff.linebreak = NULL;
        if (i == 2)
            q.handoff.boundary = 3;
        if (i == 3)
            q.handoff.boundary = 6;
        if (i == 4)
            q.handoff.line_start = 1;
        if (i == 5)
            q.handoff.paragraph = 1;
        if (i == 6)
            q.handoff.result = (litryn_lineflow_result *)&s;
        litryn_line_discretionary_report r;
        CHECK(litryn_line_discretionary_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY && r.result == NULL);
    }
    CHECK(b.policies == 0);
    cleanup(&s);

    const struct
    {
        const char *text;
        unsigned invalid;
    } cases[] = {{"ab­cd", 1},      {"ab­cd", 2},           {"ab­cd", 3},
                 {"ab­cd", 4},      {"ab­cd", 5},           {"x\\newline()ab­cd", 6},
                 {"x\n\nab­cd", 6}, {"a\\strong{b­cd}", 6}, {"é­cd", 7},
                 {"ab­é", 8},       {"ab­cd", 10},          {"ab­cd", 11},
                 {"ab­cd", 12},     {"ab­cd", 13},          {"ab­c\\strong{d}", 5}};

    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
    {
        b = (backend){.invalid = cases[i].invalid};
        CHECK(prepare(&s, cases[i].text, &b, 0));
        litryn_line_discretionary_request q = request(&s, &b);
        litryn_line_discretionary_report r;
        CHECK(litryn_line_discretionary_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK((r.outcome == LITRYN_LINE_DISCRETIONARY_INVALID_TRANSFORM ||
               r.outcome == LITRYN_LINE_DISCRETIONARY_UNSUPPORTED_TRANSFORM_RANGE) &&
              !r.result);
        CHECK(b.shapes == 0 && b.fonts == 0);
        cleanup(&s);
    }
    return true;
}

static bool failures(void)
{
    setup s;
    backend b = {0};
    CHECK(prepare(&s, "ab­cd", &b, 0));
    for (unsigned mode = 0; mode < 18; ++mode)
    {
        b.shape_failure = mode < 13 ? mode + 1 : 0;
        b.font_failure = mode >= 13 && mode <= 15 ? mode - 12 : 0;
        b.invalid = mode == 16 ? 20 : mode == 17 ? 21 : 0;
        litryn_line_discretionary_request q = request(&s, &b);
        litryn_line_discretionary_report r;
        litryn_line_discretionary_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        test_allocator_state a = {0};
        litryn_result status = litryn_line_discretionary_build(test_allocator_make(&a), &q, &r);
        bool operational = mode == 8 || mode == 12 || mode == 15 || mode == 17;
        if (operational)
            CHECK(status == (mode == 8 ? LITRYN_ERROR_OVERFLOW : LITRYN_ERROR_OUT_OF_MEMORY) &&
                  memcmp(&r, &sentinel, sizeof r) == 0);
        else
            CHECK(status == LITRYN_OK && r.outcome != LITRYN_LINE_DISCRETIONARY_READY && !r.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    b = (backend){.invalid = 9};
    litryn_line_discretionary_request q = request(&s, &b);
    litryn_line_discretionary_report r;
    litryn_line_discretionary_report sentinel;
    memset(&sentinel, 0x5a, sizeof sentinel);
    memcpy(&r, &sentinel, sizeof r);
    CHECK(litryn_line_discretionary_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_OVERFLOW &&
          memcmp(&r, &sentinel, sizeof r) == 0);
    b = (backend){.invalid = 22};
    q = request(&s, &b);
    memcpy(&r, &sentinel, sizeof r);
    CHECK(litryn_line_discretionary_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_LIMIT &&
          memcmp(&r, &sentinel, sizeof r) == 0);
    cleanup(&s);
    return true;
}

static bool concat_ranges(void)
{
    for (unsigned mode = 0; mode < 5; ++mode)
    {
        setup s;
        backend b = {.concat = mode != 0,
                     .minimum_shape = mode == 2 ? 8 : 0,
                     .missing_cap = mode == 3,
                     .combine = mode == 4};
        CHECK(prepare(&s, "abcd­efgh", &b, 0));
        litryn_line_discretionary_report r;
        litryn_line_discretionary_view v;
        CHECK(execute(&s, &b, &r, &v));
        if (mode == 1)
        {
            CHECK(v.patches[0].logical_start == 3 && v.patches[1].logical_length == 1);
            CHECK(r.work.original_bytes == 3 && r.work.shaper_calls == 2 &&
                  r.work.resolver_calls == 4);
            CHECK(!b.calls[0].bot && b.calls[0].eot && b.calls[1].bot && !b.calls[1].eot);
        }
        else if (mode == 4)
            CHECK(v.patches[0].logical_start == 3 && v.patches[1].logical_length == 4);
        else
            CHECK(v.patches[0].logical_start == 0 && v.patches[1].logical_length == 4);
        if (mode >= 2)
            CHECK(r.work.retries > 0);
        litryn_line_discretionary_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

static bool allocation_lifetime(void)
{
    setup s;
    backend b = {.concat = true, .minimum_shape = 8, .fallback = true};
    CHECK(prepare(&s, "abcd­efgh", &b, 2));
    CHECK(litryn_source_compact(s.f.source, litryn_source_revision(s.f.source)) == LITRYN_OK);
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_line_discretionary_request q = request(&s, &b);
    test_allocator_state a = {0};
    litryn_line_discretionary_report r;
    CHECK(litryn_line_discretionary_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
          r.result);
    size_t attempts = a.attempts;
    litryn_line_discretionary_work work = r.work;
    litryn_line_discretionary_destroy(r.result);
    CHECK(a.live_count == 0);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        litryn_line_discretionary_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        CHECK(litryn_line_discretionary_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&r, &sentinel, sizeof r) == 0 && a.live_count == 0 && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_line_discretionary_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result);
        CHECK(memcmp(&work, &r.work, sizeof work) == 0);
        litryn_line_discretionary_destroy(r.result);
        CHECK(a.live_count == 0);
    }
    printf("discretionary allocation failures/retry=%zu; detached source/CST\n", attempts);
    cleanup(&s);
    return true;
}

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    litryn_line_discretionary_work expected = {0};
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
        memcpy(text + used, "abcd­efgh", 10);
        used += 10;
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
        backend b = {.concat = true};
        CHECK(finish(&s, &b));
        test_allocator_state a = {0};
        litryn_line_discretionary_request q = request(&s, &b);
        litryn_line_discretionary_report r;
        CHECK(litryn_line_discretionary_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.result);
        if (n == 0)
        {
            expected = r.work;
            attempts = a.attempts;
        }
        CHECK(memcmp(&expected, &r.work, sizeof expected) == 0 && attempts == a.attempts);
        printf(
            "discretionary unrelated=%zu resolver=%zu shapes=%zu copied=%zu/%zu allocations=%zu\n",
            unrelated[n], r.work.resolver_calls, r.work.shaper_calls, r.work.original_bytes,
            r.work.generated_bytes, a.attempts);
        litryn_line_discretionary_destroy(r.result);
        CHECK(a.live_count == 0);
        cleanup(&s);
    }
    for (size_t width = 8; width <= 2048; width *= 16)
    {
        char text[4100];
        memset(text, 'a', width);
        memcpy(text + width, "­", 2);
        memset(text + width + 2, 'b', width);
        text[width * 2 + 2] = 0;
        setup s;
        backend b = {.concat = true};
        CHECK(prepare(&s, text, &b, 0));
        litryn_line_discretionary_report r;
        litryn_line_discretionary_view v;
        CHECK(execute(&s, &b, &r, &v));
        CHECK(r.work.original_bytes == 3 && r.work.generated_bytes == 3 &&
              r.work.resolver_calls == 4);
        printf("discretionary width=%zu copied=%zu/%zu resolver=%zu shapes=%zu\n", width,
               r.work.original_bytes, r.work.generated_bytes, r.work.resolver_calls,
               r.work.shaper_calls);
        litryn_line_discretionary_destroy(r.result);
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
    hb_font_t *font_object = hb_font_create(face);
    hb_font_set_scale(font_object, 123, 456);
    for (unsigned optimized = 0; optimized < 2; ++optimized)
    {
        setup s;
        CHECK(create(&s.f, "abcd­efgh", 0));
        litryn_typography_request tq = request_for(&s.f);
        tq.baseline.font_size.absolute.numerator = 1;
        tq.baseline.font_size.absolute.denominator = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        s.typography = tr.result;
        backend b = {.concat = optimized != 0, .upem = 1000};
        CHECK(finish(&s, &b));
        litryn_line_discretionary_request q = request(&s, &b);
        litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
        q.resolve_font = hb_font;
        q.font_user = font_object;
        q.shape = litryn_typesetting_harfbuzz_shape;
        q.shape_user = &context;
        litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
        litryn_line_discretionary_report r;
        CHECK(litryn_line_discretionary_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.result);
        litryn_line_discretionary_view v;
        CHECK(litryn_line_discretionary_get(r.result, &v) == LITRYN_OK);
        CHECK(litryn_test_hb_trace.calls == 2 && v.run_count == 2);
        CHECK(litryn_test_hb_trace.flags[0] ==
              (HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT | HB_BUFFER_FLAG_EOT |
               (optimized ? 0 : HB_BUFFER_FLAG_BOT)));
        CHECK(litryn_test_hb_trace.flags[1] ==
              (HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT | HB_BUFFER_FLAG_BOT |
               (optimized ? 0 : HB_BUFFER_FLAG_EOT)));
        CHECK(litryn_test_hb_trace.input[0][litryn_test_hb_trace.input_count[0] - 1] == 0x2010);
        for (size_t i = 0; i < 2; ++i)
        {
            CHECK(litryn_test_hb_trace.clusters[i] == HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
            for (unsigned j = 0; j < litryn_test_hb_trace.input_count[i]; ++j)
                CHECK(litryn_test_hb_trace.input[i][j] != 0xad);
            CHECK(v.runs[i].capabilities == LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
        }
        int x;
        int y;
        hb_font_get_scale(font_object, &x, &y);
        CHECK(x == 123 && y == 456);
        litryn_line_discretionary_destroy(r.result);
        cleanup(&s);
    }
    hb_font_destroy(font_object);
    hb_face_destroy(face);
    puts("PASS: HarfBuzz14.5 transformed bytes, context flags, concat capability and font scale");
    return true;
}
#endif

int main(void)
{
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz_smoke())
        return 1;
#endif
    if (!policies() || !display_shapes() || !inherited_context() || !invalid_inputs() ||
        !failures() || !concat_ranges() || !allocation_lifetime() || !locality())
        return 1;
    puts("PASS: policy-driven display discretionary shaping");
    return 0;
}
