#ifndef LITRYN_RENDER_FRAME_H
#define LITRYN_RENDER_FRAME_H
#include "evaluated_view.h"
#include "text_display.h"
typedef struct litryn_render_frame litryn_render_frame;
/* Takes both owners only on success. The original immutable itemization must
 * remain alive through construction. Both producers must derive from THAT input,
 * not merely caller-selected equal publication numbers or equal text. After this
 * operation it may die; no frame query consults the transient association. */
litryn_result litryn_render_frame_create(litryn_allocator, litryn_text_display *,
                                         litryn_evaluated_view *, const litryn_text_itemization *,
                                         litryn_render_frame **);
void litryn_render_frame_destroy(litryn_render_frame *);
const litryn_text_display *litryn_render_frame_display(const litryn_render_frame *);
const litryn_evaluated_view *litryn_render_frame_semantics(const litryn_render_frame *);
#endif
