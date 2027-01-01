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

/* A list's marker whose numbers are 0s: its characters. Compared as bytes: it has no padding. */
enum
{
    LITRYN_MARKER_CHARACTERS = 32 /* A longer one's text holds its digits itself. */
};

typedef struct litryn_marker_text
{
    litryn_u32 value[LITRYN_MARKER_CHARACTERS];
    litryn_u32 digits; /* A bit for each that is a number's digit. */
    litryn_u32 count;
} litryn_marker_text;

/* The same with each digit's own place in `glyphs`, and appended to `pairs` the pairs of them and
 * of them with what stands beside one in the marker; *set is false where some of those have other
 * glyphs beside each other than by themselves, or not one each. */
litryn_result litryn_typesetting_marker_set(struct litryn_shape_output *,
                                            const litryn_typesetting_shape_request *,
                                            litryn_typesetting_shape_fn, void *user,
                                            const litryn_marker_text *,
                                            litryn_typesetting_digit_glyphs *glyphs,
                                            litryn_vector *pairs, bool *set);

/* How much more than in the marker as its text has it character i takes where it is shown with its
 * digits `shown`, one for each character, by the pairs `pairs` of `glyphs`. */
litryn_typesetting_place
litryn_typesetting_marker_place(const litryn_typesetting_digit_glyphs *glyphs,
                                const litryn_typesetting_digit_pair *pairs,
                                const litryn_marker_text *, const litryn_u32 *shown, size_t i);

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
