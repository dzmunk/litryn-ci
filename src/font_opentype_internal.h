#ifndef LITRYN_FONT_OPENTYPE_INTERNAL_H
#define LITRYN_FONT_OPENTYPE_INTERNAL_H
#include "font_opentype.h"
typedef struct hb_font_t hb_font_t;
/* New immutable design-unit font from owned bytes, a variable face at its regular instance (400,
 * 100%); caller destroys before resources. */
litryn_result litryn_font_opentype_open(const litryn_font_resource *, hb_font_t **);
litryn_result litryn_font_opentype_empty(hb_font_t *, litryn_u32 glyph, bool *);
/* The font that draws face value `face` (font_resources.h) whose resource opened as `base`: base
 * itself for a static face and a variable face's regular instance, else a new font of base's face
 * at the instance's coordinates. Release it with litryn_font_opentype_release(base, font). */
litryn_result litryn_font_opentype_instance(hb_font_t *base, litryn_u64 face, hb_font_t **out);
void litryn_font_opentype_release(hb_font_t *base, hb_font_t *font);
#endif
