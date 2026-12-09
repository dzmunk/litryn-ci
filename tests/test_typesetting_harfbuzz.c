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

int main(void)
{
    if (!plumbing())
        return 1;
    puts("PASS: exact-version HarfBuzz design-unit/cluster adapter");
    return 0;
}
