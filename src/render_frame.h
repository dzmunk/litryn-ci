#ifndef LITRYN_RENDER_FRAME_H
#define LITRYN_RENDER_FRAME_H
#include "evaluated_view.h"
#include "text_display.h"
typedef struct litryn_render_frame litryn_render_frame;
/* Takes both owners only on success. The original immutable itemization must
 * remain alive through construction. Both producers must derive from THAT input,
 * not merely caller-selected equal publication numbers or equal text. After this
 * operation it may die; no frame query consults the transient association.
 * Each page's lines must name the semantics' paragraphs, and the display's mappings their text:
 * every mapping when `whole`, else those of the records its composition built, a piece it took
 * from an earlier composition holding records built from bytes equal to these (the composer's
 * patch proves it; under verify the display equals a cold one and every mapping is checked). */
litryn_result litryn_render_frame_create(litryn_allocator, litryn_text_display *,
                                         litryn_evaluated_view *, const litryn_text_itemization *,
                                         bool whole, litryn_render_frame **);
void litryn_render_frame_destroy(litryn_render_frame *);
const litryn_text_display *litryn_render_frame_display(const litryn_render_frame *);
const litryn_evaluated_view *litryn_render_frame_semantics(const litryn_render_frame *);
#endif
