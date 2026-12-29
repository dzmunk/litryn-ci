#include "authored_reuse.h"
#include "line_reconstruct.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "noted_text.h"
#include "shaping_records.h"
#include "test.h"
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
    bool noted; /* A margin note stands between each two of its fragments (itemize). */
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
    if (f->noted)
    {
        CHECK(itemize_noted(f->source, typography, out));
        CHECK(litryn_text_itemization_get(out->result, view) == LITRYN_OK);
        return true;
    }
    CHECK(litryn_text_itemize(litryn_allocator_system(), f->source, source_id, typography, out) ==
          LITRYN_OK);
    CHECK(out->outcome == LITRYN_TEXT_ITEMIZED && out->result != NULL);
    CHECK(litryn_text_itemization_get(out->result, view) == LITRYN_OK);
    return true;
}

typedef struct backend
{
    bool reconstruction, concat, combined, missing_new_cap, merge_new_right, zero_new;
    unsigned font_failure, bad;
    litryn_u32 upem;
    size_t boundary, old_left, old_right, new_left, new_right;
    size_t same_from; /* Text from here on is reshaped as it was; zero for none. */
    size_t fonts, shapes;
    unsigned tokens[128];
    litryn_typesetting_shape_request calls[128];
} backend;

static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    backend *b = user;
    (void)q;
    if (b->reconstruction && b->font_failure == 3)
        return LITRYN_ERROR_OUT_OF_MEMORY;
    *out = (litryn_typesetting_font){
        .found = !(b->reconstruction && b->font_failure == 2),
        .face = {.value = b->reconstruction && b->font_failure == 1 ? 2 : 1},
        .token = &b->tokens[(b->fonts + (b->reconstruction ? 64 : 0)) % 128]};
    ++b->fonts;
    return LITRYN_OK;
}

static litryn_result shape(void *user, const litryn_typesetting_shape_request *q,
                           litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    backend *b = user;
    if (b->shapes < 128)
        b->calls[b->shapes] = *q;
    ++b->shapes;
    *accepted = true;
    if (b->reconstruction && b->bad == 1)
    {
        *accepted = false;
        return LITRYN_OK;
    }
    if (b->reconstruction && b->bad == 2)
        return LITRYN_OK;
    litryn_typesetting_shaper_glyph glyphs[8192];
    size_t n = 0;
    size_t start = 0;
    litryn_utf8_decoder d = {.valid = true};
    for (size_t i = 0; i < q->logical_length; ++i)
        if (litryn_utf8_decode_byte(&d, litryn_typesetting_shape_text(q)[i]))
        {
            if (n == 8192)
                return LITRYN_ERROR_LIMIT;
            size_t global = q->logical_start + start;
            const bool changed = b->reconstruction && !(b->same_from && global >= b->same_from);
            litryn_u32 flags = 0;
            if (!b->reconstruction)
            {
                if (global == b->boundary)
                    flags |= LITRYN_TYPESETTING_UNSAFE_TO_BREAK;
                if (b->concat && global > b->old_left && global < b->old_right)
                    flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            }
            else if ((q->logical_start < b->boundary && q->logical_start > b->new_left &&
                      start == 0) ||
                     (q->logical_start == b->boundary && global < b->new_right))
                flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            glyphs[n++] = (litryn_typesetting_shaper_glyph){
                .glyph = litryn_utf8_decoded_scalar(&d) + (changed ? 1000U : 0U),
                .cluster_start = ((!b->reconstruction && b->combined) ||
                                  (b->reconstruction && b->merge_new_right &&
                                   q->logical_start == b->boundary && global < b->new_right))
                                     ? 0
                                     : start,
                .x_advance = changed ? 12 : 10,
                .flags = flags};
            start = i + 1;
        }
    if (q->direction == LITRYN_TYPESETTING_RTL)
        for (size_t i = 0; i < n / 2; ++i)
        {
            litryn_typesetting_shaper_glyph t = glyphs[i];
            glyphs[i] = glyphs[n - 1 - i];
            glyphs[n - 1 - i] = t;
        }
    litryn_u32 cap = b->concat && !(b->reconstruction && b->missing_new_cap)
                         ? LITRYN_TYPESETTING_CONCAT_SAFETY_VALID
                         : 0;
    if (b->reconstruction)
    {
        if (b->bad == 5)
            glyphs[0].cluster_start = q->logical_length;
        if (b->bad == 6 && n > 1)
        {
            glyphs[0].cluster_start = 1;
            glyphs[1].cluster_start = 0;
        }
        if (b->bad == 7)
            glyphs[0].x_advance = INT64_MAX;
        if (b->bad == 8)
            glyphs[0].flags = UINT32_MAX;
        if (b->bad == 9)
            return emit(sink, glyphs, SIZE_MAX, 1, cap);
        if (b->bad == 10)
            cap = UINT32_MAX;
        if (b->bad == 11)
            glyphs[0].glyph = UINT64_MAX;
        if (b->bad == 12)
            glyphs[1].cluster_start = 1; /* middle of é */
        if (b->bad == 13)
            return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (b->reconstruction && b->zero_new)
        n = 0;
    litryn_result result =
        emit(sink, glyphs, n, b->reconstruction && b->bad == 4 ? 0 : (b->upem ? b->upem : 1), cap);
    if (result == LITRYN_OK && b->reconstruction && b->bad == 3)
        result = emit(sink, glyphs, n, 1, cap);
    return result;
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

static bool finish(setup *s, backend *b, litryn_layout_unit measure)
{
    CHECK(itemize(&s->f, s->typography, &s->input, &s->iv));
    litryn_typesetting_request tq = {.itemization = s->input.result,
                                     .resolve_font = font,
                                     .font_user = b,
                                     .shape = shape,
                                     .shape_user = b};
    CHECK(litryn_typesetting_shape(litryn_allocator_system(), &tq, &s->original) == LITRYN_OK);
    CHECK(s->original.outcome == LITRYN_TYPESETTING_SHAPED);
    CHECK(litryn_typesetting_get(s->original.result, &s->tv) == LITRYN_OK);
    CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s->original.result, NULL,
                                   &s->breaks) == LITRYN_OK);
    litryn_lineflow_request fq = {.linebreak = s->breaks.result, .max_inline_advance = measure};
    CHECK(litryn_lineflow_build(litryn_allocator_system(), &fq, &s->handoff) == LITRYN_OK);
    if (s->handoff.outcome != LITRYN_LINEFLOW_RESHAPE_REQUIRED)
        fprintf(stderr, "handoff outcome=%d boundary=%zu start=%zu desired=%zu\n",
                s->handoff.outcome, s->handoff.boundary, s->handoff.line_start, b->boundary);
    CHECK(s->handoff.outcome == LITRYN_LINEFLOW_RESHAPE_REQUIRED && s->handoff.result == NULL);
    b->reconstruction = true;
    b->fonts = b->shapes = 0;
    return true;
}

static bool prepare(setup *s, const char *source, backend *b, unsigned mode,
                    litryn_layout_unit measure)
{
    CHECK(create(&s->f, source, mode));
    CHECK(resolve(&s->f, &s->typography));
    return finish(s, b, measure);
}

static void cleanup(setup *s)
{
    litryn_linebreak_destroy(s->breaks.result);
    litryn_typesetting_destroy(s->original.result);
    litryn_text_itemization_destroy(s->input.result);
    litryn_typography_destroy(s->typography);
    destroy(&s->f);
}

static litryn_line_reconstruct_request request(setup *s, backend *b)
{
    return (litryn_line_reconstruct_request){.linebreak = s->breaks.result,
                                             .handoff = s->handoff,
                                             .resolve_font = font,
                                             .font_user = b,
                                             .shape = shape,
                                             .shape_user = b};
}

static bool reconstruct(setup *s, backend *b, litryn_line_reconstruct_report *r,
                        litryn_line_reconstruct_view *v)
{
    litryn_line_reconstruct_request q = request(s, b);
    CHECK(litryn_line_reconstruct_build(litryn_allocator_system(), &q, r) == LITRYN_OK);
    CHECK(r->outcome == LITRYN_LINE_RECONSTRUCT_READY && r->result != NULL);
    CHECK(litryn_line_reconstruct_get(r->result, v) == LITRYN_OK);
    CHECK(v->patch_count == 2 && v->linebreak == s->breaks.result);
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_line_reconstruct_patch *p = &v->patches[i];
        CHECK(p->side == (i == 0 ? LITRYN_LINE_RECONSTRUCT_LEFT : LITRYN_LINE_RECONSTRUCT_RIGHT));
        CHECK(p->prefix_splice_safe && p->suffix_splice_safe && p->units_per_em == 1);
        CHECK(p->natural_advance == (int64_t)p->glyph_count * 12);
        size_t covered = p->logical_start;
        for (size_t c = p->first_cluster; c < p->first_cluster + p->cluster_count; ++c)
        {
            const litryn_typesetting_cluster *cluster = &v->clusters[c];
            CHECK(cluster->run == i && cluster->logical_start == covered &&
                  cluster->logical_length != 0);
            covered += cluster->logical_length;
            CHECK(i == 0 ? covered <= v->boundary : cluster->logical_start >= v->boundary);
            for (size_t g = cluster->first_glyph; g < cluster->first_glyph + cluster->glyph_count;
                 ++g)
                CHECK(v->glyphs[g].cluster == c && v->glyphs[g].glyph >= 1000);
        }
        CHECK(covered == p->logical_start + p->logical_length);
    }
    return true;
}

static bool ranges(void)
{
    const struct
    {
        bool cap, combined, missing;
        size_t ol, oright, nl, nr, left, right, retries;
    } cases[] = {
        {false, true, false, 0, 0, 0, 0, 0, 9, 0},
        {false, false, false, 0, 0, 0, 0, 0, 9, 0}, /* absent flags are not a certificate */
        {true, false, false, 4, 6, 4, 6, 4, 6, 0},
        {true, false, false, 3, 7, 3, 7, 3, 7, 0},
        {true, false, false, 1, 8, 1, 8, 1, 8, 0},
        {true, false, false, 4, 6, 2, 8, 1, 9, 4},
        {true, false, false, 4, 6, 0, 7, 0, 7, 4},
        {true, false, true, 4, 6, 0, 0, 0, 9, 2},
    };

    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
    {
        backend b = {.boundary = 5,
                     .concat = cases[i].cap,
                     .combined = cases[i].combined,
                     .missing_new_cap = cases[i].missing,
                     .old_left = cases[i].ol,
                     .old_right = cases[i].oright,
                     .new_left = cases[i].nl,
                     .new_right = cases[i].nr};
        setup s;
        CHECK(prepare(&s, "abcd efgh", &b, (unsigned)(i % 3), 45));
        litryn_typesetting_glyph old[32];
        litryn_typesetting_cluster oldc[32];
        CHECK(s.tv.glyph_count < 32 && s.tv.cluster_count < 32);
        const size_t old_bytes = shaping_copy(&s.tv, LITRYN_TYPESETTING_GLYPHS, old, sizeof old);
        const size_t oldc_bytes =
            shaping_copy(&s.tv, LITRYN_TYPESETTING_CLUSTERS, oldc, sizeof oldc);
        CHECK(old_bytes != SIZE_MAX && oldc_bytes != SIZE_MAX);
        litryn_line_reconstruct_report r;
        litryn_line_reconstruct_view v;
        CHECK(reconstruct(&s, &b, &r, &v));
        CHECK(v.patches[0].logical_start == cases[i].left &&
              v.patches[0].logical_length == 5 - cases[i].left);
        CHECK(v.patches[1].logical_start == 5 && v.patches[1].logical_length == cases[i].right - 5);
        CHECK(r.work.retries == cases[i].retries && r.work.shaper_calls == 2 + cases[i].retries);
        CHECK(shaping_same(&s.tv, LITRYN_TYPESETTING_GLYPHS, old, old_bytes));
        CHECK(shaping_same(&s.tv, LITRYN_TYPESETTING_CLUSTERS, oldc, oldc_bytes));
        for (size_t j = 0; j < b.shapes; ++j)
        {
            const litryn_typesetting_shape_request *q = &b.calls[j];
            CHECK(q->context_start == 0 && q->context_length == 9);
            CHECK(q->logical_start < 5
                      ? q->ending && q->beginning == (q->logical_start == 0)
                      : q->beginning && q->ending == (q->logical_start + q->logical_length == 9));
        }
        litryn_line_reconstruct_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

static bool splice_controls(void)
{
    /* An output cluster merging across the proposed suffix splice is no proof,
     * even if every flag is clear and the capability is present. */
    for (unsigned zero = 0; zero < 2; ++zero)
    {
        setup s;
        backend b = {.boundary = 5,
                     .concat = true,
                     .old_left = 4,
                     .old_right = 6,
                     .new_left = 4,
                     .new_right = 8,
                     .merge_new_right = true,
                     .zero_new = zero != 0};
        CHECK(prepare(&s, "abcd efgh", &b, 0, 45));
        litryn_line_reconstruct_report r;
        litryn_line_reconstruct_view v;
        CHECK(reconstruct(&s, &b, &r, &v));
        CHECK(v.patches[1].logical_length == 4 && r.work.retries != 0);
        if (zero)
            CHECK(v.glyph_count == 0 && v.cluster_count == 2 && v.patches[0].logical_start == 0);
        litryn_line_reconstruct_destroy(r.result);
        cleanup(&s);
    }
    /* Worst proof failures extend geometrically; retries never rescan all
     * increasing prefixes one cluster at a time. */
    char text[258];
    memset(text, 'a', 128);
    text[128] = ' ';
    memset(text + 129, 'b', 128);
    text[257] = 0;
    setup s;
    backend b = {.boundary = 129,
                 .concat = true,
                 .old_left = 128,
                 .old_right = 130,
                 .new_left = 0,
                 .new_right = 257};
    CHECK(prepare(&s, text, &b, 0, 1));
    litryn_line_reconstruct_report r;
    litryn_line_reconstruct_view v;
    CHECK(reconstruct(&s, &b, &r, &v));
    CHECK(v.patches[0].logical_start == 0 && v.patches[1].logical_length == 128);
    CHECK(r.work.shaper_calls <= 18 && r.work.egcs < 3 * 257 && r.work.clusters_walked <= 258);
    litryn_line_reconstruct_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool fragment_measure(void)
{
    setup s;
    backend b = {.boundary = 3, .upem = 7};
    CHECK(prepare(&s, "ab cd", &b, 0, 1));
    litryn_line_reconstruct_request q = request(&s, &b);
    litryn_line_reconstruct_report r;
    CHECK(litryn_line_reconstruct_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_LINE_RECONSTRUCT_READY);
    litryn_line_reconstruct_view v;
    CHECK(litryn_line_reconstruct_get(r.result, &v) == LITRYN_OK);
    /* One layout unit font size: round(36/7)=5, not 3*round(12/7)=6. */
    CHECK(v.patches[0].natural_advance == 5 && v.patches[1].natural_advance == 3);
    litryn_line_reconstruct_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool provenance(void)
{
    setup s;
    backend b = {.boundary = 2, .combined = true};
    CHECK(prepare(&s, "a \\format{ b}", &b, 2, 15));
    CHECK(s.tv.run_count == 1); /* Provenance-only Style is not a shaping key. */
    litryn_line_reconstruct_report r;
    litryn_line_reconstruct_view v;
    CHECK(reconstruct(&s, &b, &r, &v));
    const litryn_typesetting_cluster *c = &v.clusters[v.glyphs[1].cluster];
    CHECK(c->logical_start == 1 && c->logical_length == 1);
    size_t pieces = 0;
    for (size_t i = 0; i < s.iv.mapping_count; ++i)
    {
        const litryn_text_mapping m_value = litryn_text_mapping_get(&s.iv, i);
        const litryn_text_mapping *m = &m_value;
        if (m->logical_start == c->logical_start && m->logical_length == c->logical_length)
        {
            CHECK(m->origin.source_entry == 0 && m->origin.length == 1);
            CHECK(m->origin.start == (pieces == 0 ? 1U : 10U));
            ++pieces;
        }
    }
    CHECK(pieces == 2);
    litryn_line_reconstruct_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool failures(void)
{
    setup s;
    backend b = {.boundary = 3};
    CHECK(prepare(&s, "é a", &b, 0, 15));
    for (unsigned bad = 1; bad <= 13; ++bad)
    {
        b.bad = bad;
        litryn_line_reconstruct_request q = request(&s, &b);
        litryn_line_reconstruct_report r;
        litryn_line_reconstruct_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        test_allocator_state a = {0};
        litryn_result status = litryn_line_reconstruct_build(test_allocator_make(&a), &q, &r);
        if (bad == 9 || bad == 13)
            CHECK(status == (bad == 9 ? LITRYN_ERROR_OVERFLOW : LITRYN_ERROR_OUT_OF_MEMORY) &&
                  memcmp(&r, &sentinel, sizeof r) == 0);
        else
            CHECK(status == LITRYN_OK && r.result == NULL &&
                  r.outcome == (bad == 1 ? LITRYN_LINE_RECONSTRUCT_SHAPER_REJECTED
                                         : LITRYN_LINE_RECONSTRUCT_INVALID_SHAPER_OUTPUT));
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    b.bad = 0;
    for (unsigned f = 1; f <= 3; ++f)
    {
        b.font_failure = f;
        litryn_line_reconstruct_request q = request(&s, &b);
        litryn_line_reconstruct_report r;
        litryn_line_reconstruct_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        litryn_result status = litryn_line_reconstruct_build(litryn_allocator_system(), &q, &r);
        if (f == 3)
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && memcmp(&r, &sentinel, sizeof r) == 0);
        else
            CHECK(status == LITRYN_OK && r.result == NULL &&
                  r.outcome == (f == 1 ? LITRYN_LINE_RECONSTRUCT_FONT_IDENTITY_CHANGED
                                       : LITRYN_LINE_RECONSTRUCT_FONT_UNAVAILABLE));
    }
    b.font_failure = 0;
    litryn_line_reconstruct_report r;
    litryn_line_reconstruct_view v;
    CHECK(reconstruct(&s, &b, &r, &v));
    litryn_line_reconstruct_destroy(r.result);
    cleanup(&s);
    return true;
}

static bool neighbors(void)
{
    const struct
    {
        const char *text;
        size_t boundary;
    } cases[] = {{"ab \\strong{cd}", 3},
                 {"אב גד", 5},
                 {"אב abc", 5},
                 {"ab \\format(font-family: \"Other\"){cd}", 3},
                 {"x\\newline()ab cd", 5}};

    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
    {
        setup s;
        backend b = {.boundary = cases[i].boundary};
        CHECK(prepare(&s, cases[i].text, &b, 0, 15));
        litryn_line_reconstruct_report r;
        litryn_line_reconstruct_view v;
        CHECK(reconstruct(&s, &b, &r, &v));
        CHECK(v.boundary == cases[i].boundary);
        for (size_t j = 0; j < 2; ++j)
        {
            const litryn_line_reconstruct_patch *p = &v.patches[j];
            const litryn_typesetting_run_view old_at =
                litryn_typesetting_run_at(&s.tv, p->original_run);
            const litryn_typesetting_run_view *old = &old_at;
            CHECK(p->logical_start >= old->logical_start &&
                  p->logical_start + p->logical_length <= old->logical_start + old->logical_length);
            for (size_t g = p->first_glyph + 1; g < p->first_glyph + p->glyph_count; ++g)
            {
                size_t a = v.clusters[v.glyphs[g - 1].cluster].logical_start;
                size_t c = v.clusters[v.glyphs[g].cluster].logical_start;
                CHECK(a <= c); /* In logical order in either direction. */
            }
            CHECK(b.calls[j].level == old->record->level &&
                  memcmp(b.calls[j].script.tag, old->record->script.tag, 4) == 0);
        }
        if (i == 0 || i == 2 || i == 3)
            CHECK(v.patches[0].original_run != v.patches[1].original_run);
        litryn_line_reconstruct_destroy(r.result);
        cleanup(&s);
    }
    /* A previously reusable soft wrap establishes BOT for reconstruction. */
    setup s;
    backend b = {.boundary = 5};
    CHECK(prepare(&s, "a bc def", &b, 0, 20));
    CHECK(s.handoff.line_start == 2);
    litryn_line_reconstruct_report r;
    litryn_line_reconstruct_view v;
    CHECK(reconstruct(&s, &b, &r, &v));
    CHECK(v.patches[0].logical_start == 2 && b.calls[0].beginning);
    litryn_line_reconstruct_destroy(r.result);
    cleanup(&s);
    return true;
}

/* A margin note joins the letters either side (LANGUAGE §5), so what a line starts with, `T`, is
 * reshaped with the text past the note. It is kept only where that text is set as it was: that
 * text stays as it is. */
static bool beyond_a_note(void)
{
    /* "ab T", the note's three bytes, "a xyz": from the note on alike, from the `a` on, from the
     * space after it on, and nothing alike. */
    static const size_t same_from[] = {4, 7, 8, 0};

    for (size_t i = 0; i < sizeof same_from / sizeof *same_from; ++i)
    {
        setup s;
        backend b = {.boundary = 3, .same_from = same_from[i]};
        CHECK(create(&s.f, "ab T\\strong{}a xyz", 0));
        s.f.noted = true;
        CHECK(resolve(&s.f, &s.typography));
        CHECK(finish(&s, &b, 35));
        CHECK(s.tv.run_count == 3 && litryn_typesetting_joins_next(&s.tv, 0) &&
              litryn_typesetting_joins_next(&s.tv, 1) &&
              litryn_typesetting_run_at(&s.tv, 1).record->object_margin);
        litryn_line_reconstruct_report r;
        if (same_from[i] == 4)
        {
            litryn_line_reconstruct_view v;
            CHECK(reconstruct(&s, &b, &r, &v));
            CHECK(v.patches[1].logical_start == 3 && v.patches[1].logical_length == 1);
        }
        else
        {
            const litryn_line_reconstruct_request q = request(&s, &b);
            CHECK(litryn_line_reconstruct_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
            CHECK(r.outcome == LITRYN_LINE_RECONSTRUCT_SPLICE_UNSUPPORTED && !r.result &&
                  r.logical_start == 4);
        }
        litryn_line_reconstruct_destroy(r.result);
        cleanup(&s);
    }
    return true;
}

static bool admission(void)
{
    setup s;
    backend b = {.boundary = 3};
    CHECK(prepare(&s, "é a", &b, 0, 15));
    for (unsigned i = 0; i < 8; ++i)
    {
        litryn_line_reconstruct_request q = request(&s, &b);
        if (i == 0)
            q.handoff.boundary = 1; /* mid scalar */
        if (i == 1)
            q.handoff.boundary = 2; /* scalar boundary, no UAX opportunity */
        if (i == 2)
            q.handoff.boundary = 4; /* safe terminal, absent right side */
        if (i == 3)
            q.handoff.boundary = 0; /* absent left side */
        if (i == 4)
            q.handoff.line_start = 3;
        if (i == 5)
            q.handoff.paragraph = 1;
        if (i == 6)
            q.handoff.linebreak = NULL;
        if (i == 7)
            q.handoff.outcome = LITRYN_LINEFLOW_READY;
        litryn_line_reconstruct_report r;
        CHECK(litryn_line_reconstruct_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY && r.result == NULL);
    }
    CHECK(b.fonts == 0 && b.shapes == 0);
    cleanup(&s);
    b = (backend){.combined = true};
    CHECK(prepare(&s, "é x", &b, 0, 15));
    litryn_line_reconstruct_request q = request(&s, &b);
    q.handoff.boundary = 1;
    litryn_line_reconstruct_report r;
    CHECK(litryn_line_reconstruct_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY && !r.result);
    cleanup(&s);
    b = (backend){0};
    CHECK(prepare(&s, "ab­cd", &b, 0, 25));
    CHECK(s.handoff.reason == LITRYN_LINEFLOW_SOFT_HYPHEN);
    q = request(&s, &b);
    CHECK(litryn_line_reconstruct_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_LINE_RECONSTRUCT_DISCRETIONARY_TEXT_REQUIRED && !r.result);
    CHECK(b.fonts == 0 && b.shapes == 0);
    cleanup(&s);
    b = (backend){.boundary = 5};
    CHECK(prepare(&s, "x\\newline()ab cd", &b, 0, 15));
    q = request(&s, &b);
    q.handoff.line_start = 0;
    CHECK(litryn_line_reconstruct_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY && !r.result);
    cleanup(&s);
    /* Concat-only flags do not affect linebreak's independent shape safety. */
    b = (backend){.boundary = 2, .concat = true, .old_left = 0, .old_right = 5};
    CHECK(prepare(&s, "a b c", &b, 0, 15));
    litryn_linebreak_view bv;
    CHECK(litryn_linebreak_get(s.breaks.result, &bv) == LITRYN_OK);
    CHECK(litryn_linebreak_opportunity_at(&bv, &(litryn_linebreak_paragraph){0}, 1)
                  .logical_boundary == 4 &&
          litryn_linebreak_opportunity_at(&bv, &(litryn_linebreak_paragraph){0}, 1).safety ==
              LITRYN_LINEBREAK_SHAPE_SAFE);
    cleanup(&s);
    return true;
}

static bool allocation_lifetime(void)
{
    setup s;
    backend b = {.boundary = 5,
                 .concat = true,
                 .old_left = 4,
                 .old_right = 6,
                 .new_left = 0,
                 .new_right = 8};
    CHECK(prepare(&s, "abcd efgh", &b, 2, 45));
    CHECK(litryn_source_compact(s.f.source, litryn_source_revision(s.f.source)) == LITRYN_OK);
    litryn_syntax_tree_destroy(s.f.syntax);
    s.f.syntax = NULL;
    litryn_token_stream_destroy(s.f.tokens);
    s.f.tokens = NULL;
    litryn_source_destroy(s.f.source);
    s.f.source = NULL;
    test_allocator_state a = {0};
    litryn_line_reconstruct_request q = request(&s, &b);
    litryn_line_reconstruct_report r;
    CHECK(litryn_line_reconstruct_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_LINE_RECONSTRUCT_READY);
    size_t attempts = a.attempts;
    litryn_line_reconstruct_work work = r.work;
    litryn_line_reconstruct_view v;
    CHECK(litryn_line_reconstruct_get(r.result, &v) == LITRYN_OK);
    CHECK(v.clusters[0].logical_start == 0 && v.patches[1].logical_start == 5);
    litryn_line_reconstruct_destroy(r.result);
    CHECK(a.live_count == 0);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a = (test_allocator_state){.fail_on_attempt = fail};
        litryn_line_reconstruct_report sentinel;
        memset(&sentinel, 0x5a, sizeof sentinel);
        memcpy(&r, &sentinel, sizeof r);
        CHECK(litryn_line_reconstruct_build(test_allocator_make(&a), &q, &r) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&r, &sentinel, sizeof r) == 0 && a.live_count == 0 && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_line_reconstruct_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.outcome == LITRYN_LINE_RECONSTRUCT_READY);
        CHECK(memcmp(&r.work, &work, sizeof work) == 0);
        litryn_line_reconstruct_destroy(r.result);
        CHECK(a.live_count == 0 && !a.metadata_error);
    }
    printf("reconstruct caller failures/retry=%zu; detached source/CST\n", attempts);
    cleanup(&s);
    return true;
}

static bool locality(void)
{
    const size_t unrelated[] = {0, 100, 1000};
    litryn_line_reconstruct_work expected = {0};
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
        memcpy(text + used, "abcd efgh", 9);
        used += 9;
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
        backend b = {.boundary = 5,
                     .concat = true,
                     .old_left = 4,
                     .old_right = 6,
                     .new_left = 4,
                     .new_right = 6};
        CHECK(finish(&s, &b, 45));
        test_allocator_state a = {0};
        litryn_line_reconstruct_request q = request(&s, &b);
        litryn_line_reconstruct_report r;
        CHECK(litryn_line_reconstruct_build(test_allocator_make(&a), &q, &r) == LITRYN_OK &&
              r.outcome == LITRYN_LINE_RECONSTRUCT_READY);
        if (n == 0)
        {
            expected = r.work;
            allocations = a.attempts;
        }
        CHECK(memcmp(&expected, &r.work, sizeof expected) == 0 && allocations == a.attempts);
        printf(
            "reconstruct unrelated=%zu egcs=%zu shape=%zu walked=%zu retries=%zu allocations=%zu\n",
            unrelated[n], r.work.egcs, r.work.shaper_calls, r.work.clusters_walked, r.work.retries,
            a.attempts);
        litryn_line_reconstruct_destroy(r.result);
        CHECK(a.live_count == 0);
        cleanup(&s);
    }
    /* Text on either side grows; the certified repair stays one byte each side
     * plus one right-side probe byte, with no whole-run glyph copying. */
    for (size_t width = 8; width <= 2048; width *= 16)
    {
        char text[4098];
        memset(text, 'a', width);
        text[width] = ' ';
        memset(text + width + 1, 'b', width);
        text[width * 2 + 1] = 0;
        setup s;
        backend b = {.boundary = width + 1,
                     .concat = true,
                     .old_left = width,
                     .old_right = width + 2,
                     .new_left = width,
                     .new_right = width + 2};
        CHECK(prepare(&s, text, &b, 0, 1));
        litryn_line_reconstruct_report r;
        litryn_line_reconstruct_view v;
        CHECK(reconstruct(&s, &b, &r, &v));
        CHECK(r.work.egcs == 3 && r.work.shaper_calls == 2 && r.work.glyphs == 2);
        printf("reconstruct width=%zu egcs=%zu shape=%zu glyphs=%zu\n", width, r.work.egcs,
               r.work.shaper_calls, r.work.glyphs);
        litryn_line_reconstruct_destroy(r.result);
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
        CHECK(create(&s.f, "abcd efgh", 0));
        litryn_typography_request tq = request_for(&s.f);
        tq.baseline.font_size.absolute.numerator = 1;
        tq.baseline.font_size.absolute.denominator = 1;
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
        s.typography = tr.result;
        backend b = {
            .boundary = 5, .concat = optimized != 0, .old_left = 4, .old_right = 6, .upem = 1000};
        CHECK(finish(&s, &b, 1));
        litryn_line_reconstruct_request q = request(&s, &b);
        litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
        q.resolve_font = hb_font;
        q.font_user = font_object;
        q.shape = litryn_typesetting_harfbuzz_shape;
        q.shape_user = &context;
        litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
        litryn_line_reconstruct_report r;
        CHECK(litryn_line_reconstruct_build(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.outcome == LITRYN_LINE_RECONSTRUCT_READY);
        litryn_line_reconstruct_view v;
        CHECK(litryn_line_reconstruct_get(r.result, &v) == LITRYN_OK && v.patch_count == 2);
        CHECK(litryn_test_hb_trace.calls == 2);
        CHECK(litryn_test_hb_trace.flags[0] ==
              (HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT | HB_BUFFER_FLAG_EOT |
               (optimized ? 0 : HB_BUFFER_FLAG_BOT)));
        CHECK(litryn_test_hb_trace.flags[1] ==
              (HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT | HB_BUFFER_FLAG_BOT |
               (optimized ? 0 : HB_BUFFER_FLAG_EOT)));
        for (size_t i = 0; i < 2; ++i)
            CHECK(v.patches[i].capabilities == LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
        int x;
        int y;
        hb_font_get_scale(font_object, &x, &y);
        CHECK(x == 123 && y == 456);
        litryn_line_reconstruct_destroy(r.result);
        cleanup(&s);
    }
    hb_font_destroy(font_object);
    hb_face_destroy(face);
    puts("PASS: exact HarfBuzz reconstruction BOT/EOT, concat capability and unchanged font");
    return true;
}
#endif

int main(void)
{
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz_smoke())
        return 1;
#endif
    if (!ranges() || !splice_controls() || !fragment_measure() || !provenance() || !failures() ||
        !neighbors() || !beyond_a_note() || !admission() || !allocation_lifetime() || !locality())
        return 1;
    puts("PASS: controlled unsafe line-boundary reconstruction");
    return 0;
}
