#ifndef LITRYN_FONT_OPENTYPE_INTERNAL_H
#define LITRYN_FONT_OPENTYPE_INTERNAL_H
#include "font_opentype.h"
typedef struct hb_font_t hb_font_t;
/* New immutable design-unit font from owned bytes; caller destroys before resources. */
litryn_result litryn_font_opentype_open(const litryn_font_resource *, hb_font_t **);
litryn_result litryn_font_opentype_empty(hb_font_t *, litryn_u32 glyph, bool *);
#endif
