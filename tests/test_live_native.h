#ifndef LITRYN_TEST_LIVE_NATIVE_H
#define LITRYN_TEST_LIVE_NATIVE_H
#include "hyphenation_packs.h"
#include "native_presentation.h"
#include "test_native_fonts.h"

static litryn_live_native_policy session_native;

static litryn_live_policy session_policy(void)
{
    litryn_live_policy p = litryn_live_default_policy();
    p.native = &session_native;
    p.editable = true; /* Every complete document is a native publication. */
    p.document.baseline.font_family = "Tinos";
    p.document.baseline.font_family_length = 5;
    return p;
}

static bool session_fonts(test_allocator_state *memory)
{
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(memory, &fonts, 0));
    session_native = (litryn_live_native_policy){.fonts = fonts,
                                                 .hyphenation = TEST_HYPHENATION,
                                                 .measure = LITRYN_LAYOUT_ONE_INCH * 6,
                                                 .page_extent = LITRYN_LAYOUT_ONE_INCH * 9};
    return true;
}
#endif
