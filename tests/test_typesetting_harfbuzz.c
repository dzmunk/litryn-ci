#ifdef LITRYN_TEST_HARFBUZZ_TRACE
#include "harfbuzz_trace.h"
#endif
#include "test.h"
#include "typesetting_harfbuzz.h"
#include <hb.h>
#include <string.h>

/* No font asset: HarfBuzz's empty face exercises buffer/cluster/scale plumbing.
 * Real-font shaping correctness belongs to the pinned backend, not this fixture. */
typedef struct capture
{
    size_t count, calls;
    litryn_u32 upem, capabilities;
    litryn_typesetting_shaper_glyph glyphs[32];
} capture;

static litryn_result copy(void *user, const litryn_typesetting_shaper_glyph *glyphs, size_t count,
                          litryn_u32 upem, litryn_u32 capabilities)
{
    capture *c = user;
    if (count > 32)
        return LITRYN_ERROR_LIMIT;
    memcpy(c->glyphs, glyphs, count * sizeof(*glyphs));
    c->count = count;
    c->upem = upem;
    c->capabilities = capabilities;
    ++c->calls;
    return LITRYN_OK;
}

static bool plumbing(void)
{
    unsigned major;
    unsigned minor;
    unsigned micro;
    hb_version(&major, &minor, &micro);
    CHECK(major == 14 && minor == 5 && micro == 0);
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1000);
    hb_font_t *font = hb_font_create(face);
    hb_font_set_scale(font, 123, 456);
    litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
#ifdef LITRYN_TEST_HARFBUZZ_TRACE
    litryn_test_hb_trace = (litryn_test_harfbuzz_trace){.inject_flags = true};
#endif
    const unsigned char text[] = "xéaby";
    for (unsigned direction = 0; direction < 2; ++direction)
    {
        litryn_typesetting_shape_request q = {.utf8 = text,
                                              .logical_start = 1,
                                              .logical_length = 4,
                                              .context_length = 6,
                                              .font_token = font,
                                              .direction = direction ? LITRYN_TYPESETTING_RTL
                                                                     : LITRYN_TYPESETTING_LTR,
                                              .script = {.tag = {'L', 'a', 't', 'n'}},
                                              .language = "en",
                                              .key = {.language = {.length = 2}}};
        capture c = {0};
        bool accepted = false;
        CHECK(litryn_typesetting_harfbuzz_shape(&context, &q, copy, &c, &accepted) == LITRYN_OK &&
              accepted);
        CHECK(c.calls == 1 && c.upem == 1000 && c.count == 3);
        CHECK(c.capabilities == LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
#ifdef LITRYN_TEST_HARFBUZZ_TRACE
        CHECK(c.glyphs[0].flags ==
              (LITRYN_TYPESETTING_UNSAFE_TO_BREAK | LITRYN_TYPESETTING_UNSAFE_TO_CONCAT));
        CHECK(litryn_test_hb_trace.flags[direction] == HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);
        CHECK(litryn_test_hb_trace.clusters[direction] ==
              HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
        CHECK(litryn_test_hb_trace.directions[direction] ==
              (direction ? HB_DIRECTION_RTL : HB_DIRECTION_LTR));
        CHECK(litryn_test_hb_trace.scripts[direction] == HB_SCRIPT_LATIN);
        CHECK(litryn_test_hb_trace.languages[direction] == hb_language_from_string("en", 2));
        CHECK(litryn_test_hb_trace.x_scale[direction] == 1000 &&
              litryn_test_hb_trace.y_scale[direction] == 1000);
#endif
        CHECK(c.glyphs[direction ? 2 : 0].cluster_start == 0);
        CHECK(c.glyphs[1].cluster_start == 2);
        CHECK(c.glyphs[direction ? 0 : 2].cluster_start == 3);
        for (size_t i = 0; i < c.count; ++i)
            CHECK((c.glyphs[i].flags & ~(LITRYN_TYPESETTING_UNSAFE_TO_BREAK |
                                         LITRYN_TYPESETTING_UNSAFE_TO_CONCAT)) == 0);
        int x;
        int y;
        hb_font_get_scale(font, &x, &y);
        CHECK(x == 123 && y == 456);
    }

    /* Unicode 18 tags pass through the adapter without font-file dependencies. */
    const struct
    {
        const char *text;
        char tag[4];
        hb_script_t script;
    } scripts[] = {
        {"𘸀", {'J', 'u', 'r', 'c'}, HB_SCRIPT_JURCHEN},
        {"𒖨", {'P', 'c', 'u', 'n'}, HB_SCRIPT_PROTO_CUNEIFORM},
        {"𽀀", {'S', 'e', 'a', 'l'}, HB_SCRIPT_SEAL},
    };

    for (size_t i = 0; i < sizeof(scripts) / sizeof(scripts[0]); ++i)
    {
        const char *tag = scripts[i].tag;
        CHECK(hb_script_from_iso15924_tag(HB_TAG(tag[0], tag[1], tag[2], tag[3])) ==
              scripts[i].script);
        litryn_typesetting_shape_request q = {
            .utf8 = (const unsigned char *)scripts[i].text,
            .logical_length = strlen(scripts[i].text),
            .context_length = strlen(scripts[i].text),
            .font_token = font,
            .direction = LITRYN_TYPESETTING_LTR,
            .language = "und",
            .key = {.language = {.length = 3}},
            .beginning = true,
            .ending = true,
        };
        memcpy(q.script.tag, tag, 4);
        capture c = {0};
        bool accepted = false;
        CHECK(litryn_typesetting_harfbuzz_shape(&context, &q, copy, &c, &accepted) == LITRYN_OK &&
              accepted);
        CHECK(c.calls == 1 && c.count == 1 && c.upem == 1000 && c.glyphs[0].cluster_start == 0);
#ifdef LITRYN_TEST_HARFBUZZ_TRACE
        CHECK(litryn_test_hb_trace.scripts[i + 2] == scripts[i].script);
        CHECK(litryn_test_hb_trace.flags[i + 2] ==
              (HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT | HB_BUFFER_FLAG_BOT | HB_BUFFER_FLAG_EOT));
#endif
        int x;
        int y;
        hb_font_get_scale(font, &x, &y);
        CHECK(x == 123 && y == 456);
    }
    hb_font_destroy(font);
    hb_face_destroy(face);
    return true;
}

static hb_position_t box_advance(hb_font_t *font, void *data, hb_codepoint_t glyph, void *user)
{
    const hb_position_t *given = data;
    (void)font;
    (void)user;
    return glyph ? 0 : *given;
}

/* A run whose characters no font holds is one missing-glyph box a grapheme cluster, whatever its
 * characters, as wide as its face says or half an em. */
static bool missing_glyph_boxes(void)
{
    static const unsigned char text[] = "ax"
                                        "e\xCC\x81"
                                        "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD"
                                        "b";
    static const size_t starts[] = {0, 1, 4};
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1000);
    hb_font_t *font = hb_font_create(face);
    hb_font_set_scale(font, 100, 100);
    hb_position_t given = 0;
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_glyph_h_advance_func(funcs, box_advance, NULL, NULL);
    hb_font_set_funcs(font, funcs, &given, NULL);
    litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
    for (unsigned turn = 0; turn < 4; ++turn)
    {
        const bool rtl = turn % 2;
        given = turn < 2 ? 0 : 73;
        const litryn_typesetting_shape_request q = {.utf8 = text,
                                                    .logical_start = 1,
                                                    .logical_length = 12,
                                                    .context_length = 14,
                                                    .font_token = font,
                                                    .face = {LITRYN_TYPESETTING_FACE_LACKS | 1u},
                                                    .direction = rtl ? LITRYN_TYPESETTING_RTL
                                                                     : LITRYN_TYPESETTING_LTR,
                                                    .script = {.tag = {'Z', 'y', 'y', 'y'}},
                                                    .language = "en",
                                                    .key = {.language = {.length = 2}}};
        capture c = {0};
        bool accepted = false;
        CHECK(litryn_typesetting_harfbuzz_shape(&context, &q, copy, &c, &accepted) == LITRYN_OK &&
              accepted);
        CHECK(c.calls == 1 && c.count == 3 && c.upem == 1000 &&
              c.capabilities == LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
        for (size_t i = 0; i < 3; ++i)
        {
            const litryn_typesetting_shaper_glyph *g = &c.glyphs[i];
            CHECK(g->glyph == 0 && g->cluster_start == starts[rtl ? 2 - i : i]);
            CHECK(g->x_advance == (given ? 730 : 500) && !g->y_advance && !g->x_offset &&
                  !g->y_offset && !g->flags);
        }
    }
    hb_font_funcs_destroy(funcs);
    hb_font_destroy(font);
    hb_face_destroy(face);
    return true;
}

#ifdef LITRYN_TEST_FONT_ROOT
#include "optical_kerning_oracle.h"

/* The test's own outline reader: segments as the slow reference takes them. */
typedef struct recorded
{
    oracle_segment segments[4096];
    size_t count;
} recorded;

static long long whole(float v)
{
    const double d = v;
    return d >= 0 ? (long long)(d + 0.5) : -(long long)(-d + 0.5);
}

static void add(recorded *r, oracle_kind kind, long long a, long long b, long long c, long long d,
                long long e, long long f)
{
    if (r->count < 4096)
        r->segments[r->count++] = (oracle_segment){kind, {a, b, c, d, e, f}};
}

static void rec_move(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f, (void)s, (void)u;
    add(d, ORACLE_MOVE, whole(x), whole(y), 0, 0, 0, 0);
}

static void rec_line(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f, (void)s, (void)u;
    add(d, ORACLE_LINE, whole(x), whole(y), 0, 0, 0, 0);
}

static void rec_quadratic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float a, float b,
                          float x, float y, void *u)
{
    (void)f, (void)s, (void)u;
    add(d, ORACLE_QUADRATIC, whole(a), whole(b), whole(x), whole(y), 0, 0);
}

static void rec_cubic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float a, float b, float c,
                      float e, float x, float y, void *u)
{
    (void)f, (void)s, (void)u;
    add(d, ORACLE_CUBIC, whole(a), whole(b), whole(c), whole(e), whole(x), whole(y));
}

static void rec_close(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, void *u)
{
    (void)f, (void)s, (void)u;
    add(d, ORACLE_CLOSE, 0, 0, 0, 0, 0, 0);
}

typedef struct shaped_text
{
    size_t count;
    litryn_typesetting_shaper_glyph glyphs[64];
} shaped_text;

static litryn_result keep(void *user, const litryn_typesetting_shaper_glyph *glyphs, size_t count,
                          litryn_u32 upem, litryn_u32 capabilities)
{
    (void)upem, (void)capabilities;
    shaped_text *s = user;
    if (count > 64)
        return LITRYN_ERROR_LIMIT;
    memcpy(s->glyphs, glyphs, count * sizeof(*glyphs));
    s->count = count;
    return LITRYN_OK;
}

static litryn_result shape_text(litryn_typesetting_harfbuzz_context *context, hb_font_t *font,
                                const char *text, litryn_u64 on, bool rtl, shaped_text *out)
{
    const size_t length = strlen(text);
    litryn_typesetting_shape_request q = {
        .utf8 = (const unsigned char *)text,
        .logical_length = length,
        .context_length = length,
        .font_token = font,
        .direction = rtl ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR,
        .script = {.tag = {'L', 'a', 't', 'n'}},
        .beginning = true,
        .ending = true,
        .key = {.features_on = on, .features_off = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_KERN}};
    bool accepted = false;
    *out = (shaped_text){0};
    const litryn_result status =
        litryn_typesetting_harfbuzz_shape(context, &q, keep, out, &accepted);
    return status == LITRYN_OK && !accepted ? LITRYN_ERROR_INVALID_ARGUMENT : status;
}

/* `kerning: optical` through the adapter on Source Serif 4: every pair's advance is the face's
 * (kerning off) plus the slow reference's move from outlines this test reads itself; moved pairs
 * are unsafe to break or concatenate; a context cache, none, and every allocation failure
 * give the same glyphs or nothing; right-to-left runs are left as shaped. */
static bool optical_kerning_face(void)
{
    hb_blob_t *blob = hb_blob_create_from_file_or_fail(
        LITRYN_TEST_FONT_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf");
    CHECK(blob != NULL);
    hb_face_t *face = hb_face_create(blob, 0);
    hb_font_t *font = hb_font_create(face);
    const unsigned upem = hb_face_get_upem(face);
    hb_draw_funcs_t *functions = hb_draw_funcs_create();
    hb_draw_funcs_set_move_to_func(functions, rec_move, NULL, NULL);
    hb_draw_funcs_set_line_to_func(functions, rec_line, NULL, NULL);
    hb_draw_funcs_set_quadratic_to_func(functions, rec_quadratic, NULL, NULL);
    hb_draw_funcs_set_cubic_to_func(functions, rec_cubic, NULL, NULL);
    hb_draw_funcs_set_close_path_func(functions, rec_close, NULL, NULL);
    hb_font_t *scaled = hb_font_create_sub_font(font);
    hb_font_set_scale(scaled, (int)upem, (int)upem);
    const litryn_u64 optical = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_OPTICAL;
    static const char *const texts[] = {"AVATAR To The vow, Wave.", "nnoo HH OO ll", "Ty-pe"};
    size_t moved = 0;
    for (size_t t = 0; t < 3; ++t)
    {
        litryn_typesetting_harfbuzz_context plain = {.allocator = litryn_allocator_system()};
        shaped_text base, fast, cached;
        CHECK(shape_text(&plain, font, texts[t], 0, false, &base) == LITRYN_OK);
        CHECK(shape_text(&plain, font, texts[t], optical, false, &fast) == LITRYN_OK);
        CHECK(fast.count == base.count);
        for (size_t i = 0; i < base.count; ++i)
        {
            litryn_typesetting_shaper_glyph *a = &base.glyphs[i];
            long long expected = a->x_advance;
            bool pair = i + 1 < base.count;
            const litryn_typesetting_shaper_glyph *b = pair ? &base.glyphs[i + 1] : NULL;
            pair = pair && a->cluster_start != b->cluster_start && !a->x_offset && !a->y_offset &&
                   !b->x_offset && !b->y_offset && a->x_advance > 0 && b->x_advance > 0;
            long long move = 0;
            if (pair)
            {
                static recorded ra, rb;
                ra.count = rb.count = 0;
                hb_font_draw_glyph(scaled, (hb_codepoint_t)a->glyph, functions, &ra);
                hb_font_draw_glyph(scaled, (hb_codepoint_t)b->glyph, functions, &rb);
                CHECK(ra.count < 4096 && rb.count < 4096);
                litryn_optical_profile pa, pb;
                oracle_profile(ra.segments, ra.count, upem, &pa);
                oracle_profile(rb.segments, rb.count, upem, &pb);
                move = oracle_pair(&pa, a->x_advance, &pb, upem);
            }
            expected += move;
            moved += move != 0;
            if (fast.glyphs[i].x_advance != expected)
                fprintf(stderr, "%s: glyph %zu advance %lld, expected %lld\n", texts[t], i,
                        (long long)fast.glyphs[i].x_advance, expected);
            CHECK(fast.glyphs[i].x_advance == expected);
            CHECK(fast.glyphs[i].glyph == a->glyph && fast.glyphs[i].x_offset == a->x_offset);
            const litryn_u32 unsafe =
                LITRYN_TYPESETTING_UNSAFE_TO_BREAK | LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            /* Only the boundary inside a moved pair is made unsafe. */
            if (move != 0)
                CHECK((fast.glyphs[i + 1].flags & unsafe) == unsafe);
            const litryn_u32 before =
                i && fast.glyphs[i - 1].x_advance != base.glyphs[i - 1].x_advance ? unsafe : 0;
            CHECK((fast.glyphs[i].flags & ~before) == (a->flags & ~before));
        }
        /* A context's cache gives the same glyphs, kept across calls. */
        litryn_optical_cache cache;
        litryn_optical_cache_init(&cache, litryn_allocator_system());
        litryn_typesetting_harfbuzz_context kept = {.allocator = litryn_allocator_system(),
                                                    .optical = &cache};
        for (int again = 0; again < 2; ++again)
        {
            CHECK(shape_text(&kept, font, texts[t], optical, false, &cached) == LITRYN_OK);
            CHECK(cached.count == fast.count &&
                  !memcmp(cached.glyphs, fast.glyphs, fast.count * sizeof(*fast.glyphs)));
        }
        CHECK(cache.count > 0);
        litryn_optical_cache_destroy(&cache);
        /* Every allocation failure: nothing, or the same glyphs; nothing leaks. */
        for (size_t fail = 1;; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            litryn_optical_cache failing;
            litryn_optical_cache_init(&failing, test_allocator_make(&state));
            litryn_typesetting_harfbuzz_context context = {.allocator = test_allocator_make(&state),
                                                           .optical = fail % 2 ? &failing : NULL};
            shaped_text out;
            const litryn_result status = shape_text(&context, font, texts[t], optical, false, &out);
            litryn_optical_cache_destroy(&failing);
            CHECK(state.live_count == 0);
            if (status == LITRYN_OK)
            {
                CHECK(out.count == fast.count &&
                      !memcmp(out.glyphs, fast.glyphs, fast.count * sizeof(*fast.glyphs)));
                if (state.attempts < fail)
                    break;
            }
            else
                CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && out.count == 0);
        }
        /* Right to left: left as shaped. */
        shaped_text rtl_base, rtl;
        CHECK(shape_text(&plain, font, texts[t], 0, true, &rtl_base) == LITRYN_OK);
        CHECK(shape_text(&plain, font, texts[t], optical, true, &rtl) == LITRYN_OK);
        CHECK(rtl.count == rtl_base.count &&
              !memcmp(rtl.glyphs, rtl_base.glyphs, rtl.count * sizeof(*rtl.glyphs)));
    }
    CHECK(moved >= 10);
    hb_font_destroy(scaled);
    hb_draw_funcs_destroy(functions);
    hb_font_destroy(font);
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    printf("PASS: kerning: optical through the adapter equals the slow reference on Source Serif "
           "(%zu pairs moved)\n",
           moved);
    return true;
}

/* The letter before the run, past the transparent fatha, controls
 * whether the beh takes a joining form. A dual-joining replacement
 * preserves it, a right-joining one changes it, with a cache as without. */
static bool joining_context(void)
{
    hb_blob_t *blob = hb_blob_create_from_file_or_fail(
        LITRYN_TEST_FONT_ROOT "/dependencies/harfbuzz/perf/fonts/Amiri-Regular.ttf");
    CHECK(blob != NULL);
    hb_face_t *face = hb_face_create(blob, 0);
    hb_font_t *font = hb_font_create(face);
    litryn_typesetting_harfbuzz_cache *cache = NULL;
    CHECK(litryn_typesetting_harfbuzz_cache_create(litryn_allocator_system(), &cache) == LITRYN_OK);
    const char *texts[] = {"ب\u064eب", "ت\u064eب", "د\u064eب"};
    litryn_u64 glyphs[6];
    for (size_t k = 0; k < 6; ++k)
    {
        const size_t i = k % 3;
        litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system(),
                                                       .cache = k < 3 ? NULL : cache};
        const litryn_typesetting_shape_request q = {.utf8 = (const unsigned char *)texts[i],
                                                    .logical_start = strlen(texts[i]) - strlen("ب"),
                                                    .logical_length = strlen("ب"),
                                                    .context_length = strlen(texts[i]),
                                                    .font_token = font,
                                                    .direction = LITRYN_TYPESETTING_RTL,
                                                    .level = 1,
                                                    .ending = true,
                                                    .script = {.tag = {'A', 'r', 'a', 'b'}}};
        shaped_text run = {0};
        bool accepted = false;
        CHECK(litryn_typesetting_harfbuzz_shape(&context, &q, keep, &run, &accepted) == LITRYN_OK &&
              accepted && run.count == 1);
        glyphs[k] = run.glyphs[0].glyph;
    }
    CHECK(glyphs[0] && glyphs[2] && glyphs[0] == glyphs[1] && glyphs[1] != glyphs[2]);
    CHECK(!memcmp(glyphs, glyphs + 3, 3 * sizeof(glyphs[0])));
    litryn_typesetting_harfbuzz_cache_destroy(cache);
    hb_font_destroy(font);
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    return true;
}

/* A run's context (TYPESETTING "A run's context"): the digit context fixture's `calt` turns x
 * after a digit into X and y before one into Y. Shaped in one buffer they fire; with each digit
 * outside the run, given as context before and after it, they do not, and the run's glyphs are the
 * same whichever digits stand there. */
static bool run_context(void)
{
    hb_blob_t *blob = hb_blob_create_from_file_or_fail(
        LITRYN_TEST_FONT_ROOT "/tests/fonts/digit-context/DigitContext-Regular.ttf");
    CHECK(blob != NULL);
    hb_face_t *face = hb_face_create(blob, 0);
    hb_font_t *font = hb_font_create(face);
    hb_codepoint_t x, cap_x, y, cap_y;
    CHECK(hb_font_get_nominal_glyph(font, 'x', &x) &&
          hb_font_get_nominal_glyph(font, 'X', &cap_x) &&
          hb_font_get_nominal_glyph(font, 'y', &y) && hb_font_get_nominal_glyph(font, 'Y', &cap_y));
    litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
    shaped_text whole;
    CHECK(shape_text(&context, font, "1x y2", 0, false, &whole) == LITRYN_OK);
    CHECK(whole.count == 5 && whole.glyphs[1].glyph == cap_x && whole.glyphs[3].glyph == cap_y);
    shaped_text first = {0};
    for (char d = '0'; d <= '9'; ++d)
    {
        for (size_t digits = 1; digits <= 2; ++digits)
        {
            const char text[] = {'1', d, 'x', ' ', 'y', (char)('9' - (d - '0')), '0', 0};
            litryn_typesetting_shape_request q = {.utf8 =
                                                      (const unsigned char *)text + (2 - digits),
                                                  .logical_start = digits,
                                                  .logical_length = 3,
                                                  .context_length = 3 + digits * 2,
                                                  .font_token = font,
                                                  .direction = LITRYN_TYPESETTING_LTR,
                                                  .script = {.tag = {'L', 'a', 't', 'n'}}};
            shaped_text run = {0};
            bool accepted = false;
            CHECK(litryn_typesetting_harfbuzz_shape(&context, &q, keep, &run, &accepted) ==
                      LITRYN_OK &&
                  accepted);
            CHECK(run.count == 3 && run.glyphs[0].glyph == x && run.glyphs[2].glyph == y);
            if (d == '0' && digits == 1)
                first = run;
            CHECK(!memcmp(run.glyphs, first.glyphs, run.count * sizeof(*run.glyphs)));
        }
    }
    hb_font_destroy(font);
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    puts("PASS: a run's context: a digit beside the run fires no lookup its own text would");
    return true;
}

/* A run of one text again and again, and how many glyphs its second time has. */
typedef struct repeated
{
    size_t bytes, times;
    size_t each;
    bool same; /* Every time from the third on, but the last, is set as the one before it. */
} repeated;

static litryn_result compare_repeated(void *user, const litryn_typesetting_shaper_glyph *glyphs,
                                      size_t count, litryn_u32 upem, litryn_u32 capabilities)
{
    (void)upem, (void)capabilities;
    repeated *r = user;
    const size_t clusters[3] = {r->bytes, 2 * r->bytes, (r->times - 1) * r->bytes};
    size_t starts[3]; /* Of the second time, the third and the last. */
    size_t g = 0;
    for (size_t k = 0; k < 3; ++k)
    {
        while (g < count && glyphs[g].cluster_start < clusters[k])
            ++g;
        starts[k] = g;
    }
    r->each = starts[1] - starts[0];
    r->same = r->each && starts[2] - starts[0] == (r->times - 2) * r->each;
    for (g = starts[1]; r->same && g < starts[2]; ++g)
    {
        litryn_typesetting_shaper_glyph before = glyphs[g - r->each];
        before.cluster_start += r->bytes;
        r->same = !memcmp(&before, &glyphs[g], sizeof(before));
    }
    return LITRYN_OK;
}

/* A run has no longest length: HarfBuzz allows each character so many operations, and counts them
 * where those of 524,288 characters had no room (cmake/harfbuzz/CMakeLists.txt). */
static bool long_runs(void)
{
    hb_blob_t *blob = hb_blob_create_from_file_or_fail(
        LITRYN_TEST_FONT_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf");
    CHECK(blob != NULL);
    hb_face_t *face = hb_face_create(blob, 0);
    hb_font_t *font = hb_font_create(face);
    static const char text[] = "office AVATAR, fjord ";
    static char all[1 << 20];
    const size_t bytes = sizeof(text) - 1;
    for (size_t i = 0; i < sizeof(all); ++i)
        all[i] = text[i % bytes];
    const size_t lengths[] = {1000, 524288, sizeof(all) - 1};
    size_t each = 0;
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
        const litryn_typesetting_shape_request q = {.utf8 = (const unsigned char *)all,
                                                    .logical_length = lengths[k],
                                                    .context_length = lengths[k],
                                                    .font_token = font,
                                                    .direction = LITRYN_TYPESETTING_LTR,
                                                    .script = {.tag = {'L', 'a', 't', 'n'}},
                                                    .beginning = true,
                                                    .ending = true};
        repeated run = {.bytes = bytes, .times = lengths[k] / bytes + 1}; /* The last in part. */
        bool accepted = false;
        const litryn_result status =
            litryn_typesetting_harfbuzz_shape(&context, &q, compare_repeated, &run, &accepted);
        CHECK(status == LITRYN_OK && accepted && run.same && run.each < bytes);
        CHECK(!each || run.each == each);
        each = run.each;
    }
    hb_font_destroy(font);
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    puts("PASS: a run of 524,288 characters and more is shaped like its parts");
    return true;
}

/* text shaped with `kern` on (its local-kerning marks too) through context. */
static litryn_result shape_kerned(litryn_typesetting_harfbuzz_context *context, hb_font_t *font,
                                  const char *text, shaped_text *out)
{
    const size_t length = strlen(text);
    litryn_typesetting_shape_request q = {.utf8 = (const unsigned char *)text,
                                          .logical_length = length,
                                          .context_length = length,
                                          .font_token = font,
                                          .direction = LITRYN_TYPESETTING_LTR,
                                          .script = {.tag = {'L', 'a', 't', 'n'}},
                                          .beginning = true,
                                          .ending = true};
    bool accepted = false;
    *out = (shaped_text){0};
    const litryn_result status =
        litryn_typesetting_harfbuzz_shape(context, &q, keep, out, &accepted);
    return status == LITRYN_OK && !accepted ? LITRYN_ERROR_INVALID_ARGUMENT : status;
}

/* Bytes [from, to) of text shaped beside the rest of it, kerned by the face's pairs or optically.
 */
static litryn_result shape_part(litryn_typesetting_harfbuzz_context *context, hb_font_t *font,
                                const char *text, size_t from, size_t to, bool optical,
                                shaped_text *out)
{
    const size_t length = strlen(text);
    const litryn_typesetting_shape_request q = {
        .utf8 = (const unsigned char *)text,
        .logical_start = from,
        .logical_length = to - from,
        .context_length = length,
        .font_token = font,
        .direction = LITRYN_TYPESETTING_LTR,
        .script = {.tag = {'L', 'a', 't', 'n'}},
        .beginning = !from,
        .ending = to == length,
        .key = {.features_on = optical ? UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_OPTICAL : 0,
                .features_off = optical ? UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_KERN : 0}};
    bool accepted = false;
    *out = (shaped_text){0};
    const litryn_result status =
        litryn_typesetting_harfbuzz_shape(context, &q, keep, out, &accepted);
    return status == LITRYN_OK && !accepted ? LITRYN_ERROR_INVALID_ARGUMENT : status;
}

/* Whether a shaping may be put together at its glyph `at`, a character's own. */
static bool joins_at(const shaped_text *s, size_t at)
{
    return at < s->count && !(s->glyphs[at].flags & (LITRYN_TYPESETTING_UNSAFE_TO_BREAK |
                                                     LITRYN_TYPESETTING_UNSAFE_TO_CONCAT));
}

/* Whether a part's glyphs [first, past) are the whole's from its glyph `at` on, `shift` bytes
 * further there. */
static bool part_of(const shaped_text *part, size_t first, size_t past, const shaped_text *whole,
                    size_t at, size_t shift)
{
    bool same = past - first <= whole->count - at;
    for (size_t i = first; same && i < past; ++i)
    {
        litryn_typesetting_shaper_glyph g = part->glyphs[i];
        g.cluster_start += shift;
        same = !memcmp(&g, &whole->glyphs[at + i - first], sizeof(g));
    }
    return same;
}

typedef struct parts
{
    size_t before, after; /* Kept ahead of an edit and behind it. */
    size_t moved;         /* Letters the edit did not touch set otherwise by it. */
} parts;

/* `was` edited to `now`, a glyph for each character, their first `head` bytes and last `tail` the
 * same: put together at any place of either, a character from the edit at least, that both
 * shapings allow, was's glyphs on the far side and now's own on the edit's are now's shaping
 * whole. */
static bool edit_joins(litryn_typesetting_harfbuzz_context *context, hb_font_t *font,
                       const char *was, const char *now, size_t head, size_t tail, bool optical,
                       parts *seen)
{
    const size_t old_length = strlen(was);
    const size_t length = strlen(now);
    const size_t shift = length - old_length; /* Modular. */
    shaped_text old;
    shaped_text whole;
    shaped_text part;
    CHECK(shape_part(context, font, was, 0, old_length, optical, &old) == LITRYN_OK &&
          shape_part(context, font, now, 0, length, optical, &whole) == LITRYN_OK);
    for (size_t g = 0; g < old.count && old.glyphs[g].cluster_start < head; ++g)
    {
        seen->moved += old.glyphs[g].x_advance != whole.glyphs[g].x_advance;
    }
    for (size_t g = 1; g < old.count; ++g)
    {
        const size_t at = old.glyphs[g].cluster_start;
        const size_t past = g + 1 < old.count ? old.glyphs[g + 1].cluster_start : old_length;
        if (!joins_at(&old, g))
        {
            continue;
        }
        if (past <= head)
        {
            CHECK(shape_part(context, font, now, at, length, optical, &part) == LITRYN_OK);
            if (joins_at(&part, 0))
            {
                ++seen->before;
                CHECK(part_of(&old, 0, g, &whole, 0, 0) &&
                      part_of(&part, 0, part.count, &whole, g, at));
            }
        }
        else if (at > old_length - tail)
        {
            CHECK(shape_part(context, font, now, 0, past + shift, optical, &part) == LITRYN_OK);
            const size_t k = part.count - 1;
            CHECK(part.count && part.glyphs[k].cluster_start == at + shift);
            if (joins_at(&part, k))
            {
                ++seen->after;
                CHECK(part_of(&part, 0, k, &whole, 0, 0) &&
                      part_of(&old, g, old.count, &whole, k, shift));
            }
        }
    }
    return true;
}

/* Kerning passes over invisible characters, one or two together: the letter ahead of them is
 * kerned with the one after them. An edit on either side of them keeps of the text's shaping only
 * what is the same in the edited text's. */
static bool invisible_characters(void)
{
    static const char *const paths[] = {
        LITRYN_TEST_FONT_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf",
        LITRYN_TEST_FONT_ROOT "/dependencies/fonts/eb-garamond/EBGaramond-Variable.ttf"};
#define SOFT_HYPHEN "\302\255"
#define WORD_JOINER "\342\201\240"
    static const char *const between[] = {SOFT_HYPHEN,
                                          WORD_JOINER,
                                          "\342\200\213",
                                          SOFT_HYPHEN SOFT_HYPHEN,
                                          SOFT_HYPHEN WORD_JOINER,
                                          WORD_JOINER SOFT_HYPHEN};
#undef SOFT_HYPHEN
#undef WORD_JOINER
    static const char *const before[] = {"NoT", "koV", "o", "Wr", "a-"};
    static const char *const after[] = {"on", "xa", "Yes", ".", "n"};
    litryn_typesetting_harfbuzz_context context = {.allocator = litryn_allocator_system()};
    parts seen[2] = {0};
    for (size_t f = 0; f < 2; ++f)
    {
        hb_blob_t *blob = hb_blob_create_from_file_or_fail(paths[f]);
        CHECK(blob != NULL);
        hb_face_t *face = hb_face_create(blob, 0);
        hb_font_t *font = hb_font_create(face);
        for (size_t i = 0; i < 2 * 6 * 5 * 5 * 5; ++i)
        {
            const bool optical = i >= 6 * 5 * 5 * 5;
            const char *const middle = between[i / 125 % 6];
            const char *const own = before[i % 5];
            const char *const other = after[i % 5];
            char was[32];
            char now[32];
            /* What stands after the characters edited, then what stands before them. */
            snprintf(was, sizeof(was), "%s%s%s", own, middle, after[i / 5 % 5]);
            snprintf(now, sizeof(now), "%s%s%s", own, middle, after[i / 25 % 5]);
            CHECK(edit_joins(&context, font, was, now, strlen(own) + strlen(middle), 0, optical,
                             &seen[optical]));
            snprintf(was, sizeof(was), "%s%s%s", before[i / 5 % 5], middle, other);
            snprintf(now, sizeof(now), "%s%s%s", before[i / 25 % 5], middle, other);
            CHECK(edit_joins(&context, font, was, now, 0, strlen(middle) + strlen(other), optical,
                             &seen[optical]));
        }
        hb_font_destroy(font);
        hb_face_destroy(face);
        hb_blob_destroy(blob);
    }
    for (size_t optical = 0; optical < 2; ++optical)
    {
        CHECK(seen[optical].before && seen[optical].after && seen[optical].moved);
        printf("PASS: past invisible characters, %s kerning moves the letter ahead in %zu edits; "
               "%zu parts kept ahead of an edit and %zu behind it are the edited text's\n",
               optical ? "optical" : "the face's", seen[optical].moved, seen[optical].before,
               seen[optical].after);
    }
    return true;
}

/* A font that counts the characters it is asked a glyph for, and answers as the font under it. */
typedef struct counted_font
{
    hb_font_t *font;
    size_t asked;
} counted_font;

static hb_bool_t asked_glyph(hb_font_t *font, void *data, hb_codepoint_t scalar,
                             hb_codepoint_t *glyph, void *user)
{
    (void)font, (void)user;
    counted_font *c = data;
    ++c->asked;
    return hb_font_get_nominal_glyph(c->font, scalar, glyph);
}

/* A cache keeps a short text's glyphs under everything they follow from: the same request again
 * asks the font for nothing, whatever stands beside its run, and every answer is what shaping
 * without a cache gives. A text that begins with a mark, or of a script whose letters join, is
 * shaped each time, for its glyphs may follow from what stands beside it. */
static bool short_texts(void)
{
    hb_blob_t *blob = hb_blob_create_from_file_or_fail(
        LITRYN_TEST_FONT_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf");
    CHECK(blob != NULL);
    hb_face_t *face = hb_face_create(blob, 0);
    counted_font counted = {.font = hb_font_create(face)};
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, asked_glyph, NULL, NULL);
    hb_font_t *font = hb_font_create_sub_font(counted.font);
    hb_font_set_funcs(font, funcs, &counted, NULL);
    litryn_typesetting_harfbuzz_context plain = {.allocator = litryn_allocator_system()};
    litryn_typesetting_harfbuzz_cache *cache = NULL;
    CHECK(litryn_typesetting_harfbuzz_cache_create(litryn_allocator_system(), &cache) == LITRYN_OK);
    litryn_typesetting_harfbuzz_context kept = {.allocator = litryn_allocator_system(),
                                                .cache = cache};
    static const char *const beside[][2] = {
        {"", ""},    {"ty", "pe"}, {"d\u00e9", "\u0436a"}, {"x", "-"},
        {"ب", "pe"}, {"ty", "ب"},  {"ty", "\u0301e"},      {"b\u00ad", "\u200d"}};

    static const struct
    {
        const char *text, *script;
        bool stands_alone;
    } runs[] = {{"fi\u2010", "Latn", true},
                {"fi\u2010", "Cyrl", true},
                {"\u0436\u0301", "Cyrl", true},
                {"\u0301e", "Latn", false},
                {"fi", "Arab", false}};

    static const struct
    {
        litryn_u64 on;
        const char *list;
    } features[] = {{0, ""},
                    {(litryn_u64)1 << LITRYN_TYPOGRAPHY_FEATURE_OPTICAL, ""},
                    {0, "+zero"},
                    {0, "-calt"}};

    const size_t contexts = sizeof(beside) / sizeof(beside[0]);
    size_t beginnings = 0; /* Glyph counts of the text that begins with a mark, as bits. */
    for (size_t form = 0; form < 512 * sizeof(runs) / sizeof(runs[0]); ++form)
    {
        const size_t r = form / 512;
        for (size_t k = 0; k <= contexts; ++k)
        {
            char text[32];
            const char *const *around = beside[k % contexts];
            const size_t start = strlen(around[0]);
            const size_t length = strlen(runs[r].text);
            const litryn_typesetting_text_slice after = {(const unsigned char *)around[1],
                                                         strlen(around[1])};
            (void)snprintf(text, sizeof(text), "%s%s%s", around[0], runs[r].text, around[1]);
            litryn_typesetting_shape_request q = {
                .utf8 = (const unsigned char *)text,
                .logical_start = start,
                .logical_length = length,
                .context_length = start + length + (form & 1 ? 0 : after.length),
                .post_context = form & 1 ? &after : NULL,
                .post_context_count = form & 1,
                .font_token = font,
                .direction = form & 2 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR,
                .language = form & 4 ? "nl" : "en",
                .features = (const unsigned char *)features[form / 128 % 4].list,
                .beginning = (form & 8) != 0,
                .ending = (form & 16) != 0,
                .key = {.language = {.length = 2},
                        .features = {.length = strlen(features[form / 128 % 4].list)},
                        .features_on = features[form / 128 % 4].on,
                        .features_off = form & 32 ? 1 : 0,
                        .tracking = {.numerator = form & 64 ? 1 : 0, .denominator = 1}}};
            memcpy(q.script.tag, runs[r].script, sizeof(q.script.tag));
            shaped_text cold = {0}, warm = {0};
            bool accepted = false;
            CHECK(litryn_typesetting_harfbuzz_shape(&plain, &q, keep, &cold, &accepted) ==
                      LITRYN_OK &&
                  accepted && cold.count);
            accepted = false;
            counted.asked = 0;
            CHECK(litryn_typesetting_harfbuzz_shape(&kept, &q, keep, &warm, &accepted) ==
                      LITRYN_OK &&
                  accepted);
            CHECK(warm.count == cold.count &&
                  !memcmp(warm.glyphs, cold.glyphs, cold.count * sizeof(*cold.glyphs)));
            /* The text after the run given with it or as a slice is one request. */
            CHECK((counted.asked == 0) == (runs[r].stands_alone && (k || (form & 1))));
            beginnings |= r == 3 && !(form & 2) ? (size_t)1 << cold.count : 0;
        }
    }
    /* The dotted circle under a mark that begins a text, and none under one in it. */
    CHECK(beginnings == ((size_t)1 << 2 | (size_t)1 << 3));
    /* More texts than it holds: it forgets them all and answers as before. */
    for (size_t i = 0; i < 5000; ++i)
    {
        const char text[] = {(char)('a' + i % 26), (char)('a' + i / 26 % 26),
                             (char)('a' + i / 676 % 26), 0};
        shaped_text cold, warm, again;
        CHECK(shape_kerned(&plain, font, text, &cold) == LITRYN_OK &&
              shape_kerned(&kept, font, text, &warm) == LITRYN_OK);
        counted.asked = 0;
        CHECK(shape_kerned(&kept, font, text, &again) == LITRYN_OK && !counted.asked);
        CHECK(warm.count == cold.count && again.count == cold.count &&
              !memcmp(warm.glyphs, cold.glyphs, cold.count * sizeof(*cold.glyphs)) &&
              !memcmp(again.glyphs, cold.glyphs, cold.count * sizeof(*cold.glyphs)));
    }
    litryn_typesetting_harfbuzz_cache_destroy(cache);
    hb_font_destroy(font);
    hb_font_funcs_destroy(funcs);
    hb_font_destroy(counted.font);
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    puts("PASS: a shaping cache shapes a short text once, whatever stands beside it");
    return true;
}

/* A shaping cache answers as no cache does: Source Serif's and Tinos' kerning, interleaved over
 * more fonts than the cache holds (each a font of its own, the same face), and under every
 * allocation failure nothing or the same glyphs, with nothing left once it is destroyed. */
static bool shaping_cache(void)
{
    static const char *const paths[] = {
        LITRYN_TEST_FONT_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf",
        LITRYN_TEST_FONT_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf"};

    enum
    {
        FONTS = 10
    };

    hb_face_t *faces[2];
    hb_font_t *fonts[FONTS];
    for (size_t f = 0; f < 2; ++f)
    {
        hb_blob_t *blob = hb_blob_create_from_file_or_fail(paths[f]);
        CHECK(blob != NULL);
        faces[f] = hb_face_create(blob, 0);
        hb_blob_destroy(blob);
    }
    for (size_t f = 0; f < FONTS; ++f)
    {
        fonts[f] = hb_font_create(faces[f % 2]);
        hb_font_set_scale(fonts[f], 77, 99);
    }
    static const char *const texts[] = {"AVATAR To The vow, Wave.", "Ty-pe", "fi ffl office",
                                        "LT Yo P. Wa"};
    litryn_typesetting_harfbuzz_context plain = {.allocator = litryn_allocator_system()};
    litryn_typesetting_harfbuzz_cache *cache = NULL;
    CHECK(litryn_typesetting_harfbuzz_cache_create(litryn_allocator_system(), &cache) == LITRYN_OK);
    litryn_typesetting_harfbuzz_context kept = {.allocator = litryn_allocator_system(),
                                                .cache = cache};
    size_t unsafe = 0;
    for (size_t round = 0; round < 3; ++round)
    {
        for (size_t f = 0; f < FONTS; ++f)
        {
            for (size_t t = 0; t < 4; ++t)
            {
                shaped_text cold, warm;
                CHECK(shape_kerned(&plain, fonts[f], texts[t], &cold) == LITRYN_OK);
                CHECK(shape_kerned(&kept, fonts[f], texts[t], &warm) == LITRYN_OK);
                CHECK(warm.count == cold.count &&
                      !memcmp(warm.glyphs, cold.glyphs, cold.count * sizeof(*cold.glyphs)));
                for (size_t g = 0; g < cold.count; ++g)
                    unsafe += (cold.glyphs[g].flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT) != 0;
                int x;
                int y;
                hb_font_get_scale(fonts[f], &x, &y);
                CHECK(x == 77 && y == 99);
            }
        }
    }
    CHECK(unsafe > 0);
    litryn_typesetting_harfbuzz_cache_destroy(cache);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_allocator failing = test_allocator_make(&state);
        litryn_typesetting_harfbuzz_cache *c = NULL;
        litryn_result status = litryn_typesetting_harfbuzz_cache_create(failing, &c);
        litryn_typesetting_harfbuzz_context context = {.allocator = failing, .cache = c};
        for (size_t f = 0; status == LITRYN_OK && f < 3; ++f)
        {
            shaped_text cold, warm;
            CHECK(shape_kerned(&plain, fonts[f], texts[0], &cold) == LITRYN_OK);
            status = shape_kerned(&context, fonts[f], texts[0], &warm);
            CHECK(status != LITRYN_OK ||
                  (warm.count == cold.count &&
                   !memcmp(warm.glyphs, cold.glyphs, cold.count * sizeof(*cold.glyphs))));
            /* A short text twice: shaped and kept, then as it was kept. */
            for (size_t again = 0; status == LITRYN_OK && again < 2; ++again)
            {
                CHECK(shape_kerned(&plain, fonts[f], texts[1], &cold) == LITRYN_OK);
                status = shape_kerned(&context, fonts[f], texts[1], &warm);
                CHECK(status != LITRYN_OK ||
                      (warm.count == cold.count &&
                       !memcmp(warm.glyphs, cold.glyphs, cold.count * sizeof(*cold.glyphs))));
            }
        }
        litryn_typesetting_harfbuzz_cache_destroy(c);
        CHECK(state.live_count == 0);
        if (status == LITRYN_OK)
        {
            if (state.attempts < fail)
                break;
        }
        else
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    for (size_t f = 0; f < FONTS; ++f)
        hb_font_destroy(fonts[f]);
    hb_face_destroy(faces[0]);
    hb_face_destroy(faces[1]);
    printf("PASS: a shaping cache shapes as none does, over more fonts than it holds\n");
    return true;
}
#endif

int main(void)
{
    if (!plumbing() || !missing_glyph_boxes())
        return 1;
#ifdef LITRYN_TEST_FONT_ROOT
    if (!optical_kerning_face() || !shaping_cache() || !short_texts() || !run_context() ||
        !joining_context() || !invisible_characters() || !long_runs())
        return 1;
#endif
    puts("PASS: exact-version HarfBuzz design-unit/cluster adapter");
    return 0;
}
