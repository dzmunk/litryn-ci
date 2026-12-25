#ifndef LITRYN_TEXT_SVG_WEB_FONTS_H
#define LITRYN_TEXT_SVG_WEB_FONTS_H
#include "font_resources.h"
#include "litryn/vector.h"
#include <stdint.h>

/* A face for a reader that sets the text itself (OUTPUT "HTML and EPUB"): face value `face`
 * (font_resources.h) of `resource`, subset by HarfBuzz to the glyphs its character map gives
 * `count` scalars and those its layout (GSUB, GPOS, GDEF) reaches from them, so a reader shapes
 * that text as the face does; a variable face pinned to the face's instance, a static font; its
 * names all kept, hinting left out. Appended to `out` (a byte vector), unchanged on failure:
 * INVALID_ARGUMENT when the subsetter refuses the face. The same inputs give the same bytes. */
litryn_result litryn_text_svg_web_subset(const litryn_font_resource *resource, litryn_u64 face,
                                         const uint32_t *scalars, size_t count, litryn_vector *out);

#endif
