#include "harfbuzz_trace.h"

litryn_test_harfbuzz_trace litryn_test_hb_trace;

hb_bool_t litryn_test_hb_shape_full(hb_font_t *font, hb_buffer_t *buffer,
                                    const hb_feature_t *features, unsigned count,
                                    const char *const *shapers)
{
    unsigned i = litryn_test_hb_trace.calls++;
    if (i < 32)
    {
        unsigned count_input;
        hb_glyph_info_t *input = hb_buffer_get_glyph_infos(buffer, &count_input);
        litryn_test_hb_trace.input_count[i] = count_input;
        for (unsigned j = 0; j < count_input && j < 64; ++j)
            litryn_test_hb_trace.input[i][j] = input[j].codepoint;
        litryn_test_hb_trace.flags[i] = hb_buffer_get_flags(buffer);
        litryn_test_hb_trace.clusters[i] = hb_buffer_get_cluster_level(buffer);
        litryn_test_hb_trace.directions[i] = hb_buffer_get_direction(buffer);
        litryn_test_hb_trace.scripts[i] = hb_buffer_get_script(buffer);
        litryn_test_hb_trace.languages[i] = hb_buffer_get_language(buffer);
        hb_font_get_scale(font, &litryn_test_hb_trace.x_scale[i], &litryn_test_hb_trace.y_scale[i]);
    }
    hb_bool_t result = hb_shape_full(font, buffer, features, count, shapers);
    if (result && litryn_test_hb_trace.inject_flags)
    {
        unsigned n;
        hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &n);
        if (n != 0)
            info[0].mask |= HB_GLYPH_FLAG_UNSAFE_TO_BREAK | HB_GLYPH_FLAG_UNSAFE_TO_CONCAT;
    }
    return result;
}
