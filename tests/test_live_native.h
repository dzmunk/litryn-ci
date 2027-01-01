#ifndef LITRYN_TEST_LIVE_NATIVE_H
#define LITRYN_TEST_LIVE_NATIVE_H
#include "hyphenation_packs.h"
#include "native_presentation.h"
#include "native_publication.h"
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

/* The sessions opened from now on keep from one publication to the next what the editor's keep;
 * without this each publication is made from nothing. */
static inline void session_keeps(void)
{
    session_native.reuse_plans = session_native.update_sections = session_native.glyph_runs = true;
    session_native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    session_native.retention_allocator = litryn_allocator_system();
    session_native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
}
#endif
