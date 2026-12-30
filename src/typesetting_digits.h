#ifndef LITRYN_TYPESETTING_DIGITS_H
#define LITRYN_TYPESETTING_DIGITS_H
#include "label_digits.h"
#include "typesetting.h"

struct litryn_shape_output; /* typesetting_shape.h */

/* A number the document gives looks as the same one typed there does. Its text holds a 0 for each
 * digit that is read where the text is shown (litryn_text_digits): shaped, measured and broken into
 * lines as one, and drawn by the glyph of the digit the number has there. So all numbers of as many
 * digits stand in the same places, and one that changes leaves its text as it was. That is right
 * only of digits set alike there, with each other and with what stands beside them; which are not
 * (litryn_label_digits) is found by setting them as the text's own shaping does. */

/* The glyphs of the ten digits as text of a shape request's key sets each by itself in its face and
 * script: the first of one set by several. What else the request says is not read. */
litryn_result litryn_typesetting_digits_set(struct litryn_shape_output *,
                                            const litryn_typesetting_shape_request *,
                                            litryn_typesetting_shape_fn, void *user,
                                            litryn_typesetting_digit_glyphs *out);

/* Which of the ten digits, shown by these glyphs of a face, hang otherwise than the 0 past an edge
 * of a line of the question's text: a bit for each. */
typedef litryn_result (*litryn_typesetting_digits_hang_fn)(void *user,
                                                           const litryn_label_question *,
                                                           litryn_typesetting_face,
                                                           const litryn_typesetting_digit_glyphs *,
                                                           litryn_u16 *own);

typedef struct litryn_typesetting_digits_request
{
    litryn_allocator allocator;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
    /* Optional, as in a typesetting request: without it every script is synthesized. */
    litryn_typesetting_script_glyphs_fn script_glyphs;
    void *script_glyphs_user;
    /* Asked where the text's composition hangs its lines' edges. */
    litryn_typesetting_digits_hang_fn hang;
    void *hang_user;
} litryn_typesetting_digits_request;

/* Answers a question: what of each run of digits its text holds itself. */
litryn_result litryn_typesetting_digits_own(const litryn_typesetting_digits_request *,
                                            const litryn_label_question *);
#endif
