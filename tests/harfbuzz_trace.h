#ifndef LITRYN_TEST_HARFBUZZ_TRACE_H
#define LITRYN_TEST_HARFBUZZ_TRACE_H
#include <hb.h>
#include <stdbool.h>

/* Test-only adapter object redirects hb_shape_full through this observer, then
 * calls the real pinned backend. No production callback/hook/global is added. */
typedef struct litryn_test_harfbuzz_trace
{
    unsigned calls;
    unsigned input_count[32];
    hb_codepoint_t input[32][64];
    hb_buffer_flags_t flags[32];
    hb_buffer_cluster_level_t clusters[32];
    hb_direction_t directions[32];
    hb_script_t scripts[32];
    hb_language_t languages[32];
    int x_scale[32], y_scale[32];
    bool inject_flags;
} litryn_test_harfbuzz_trace;

extern litryn_test_harfbuzz_trace litryn_test_hb_trace;
hb_bool_t litryn_test_hb_shape_full(hb_font_t *font, hb_buffer_t *buffer,
                                    const hb_feature_t *features, unsigned count,
                                    const char *const *shapers);
#endif
