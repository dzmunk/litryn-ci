#ifndef LITRYN_GRADIENT_H
#define LITRYN_GRADIENT_H
#include "ink.h"
#include "quantity.h"

/* A gradient (LANGUAGE_12 §5): `\linear-gradient([stops], angle: 90deg)` or
 * `\radial-gradient([stops])`, the stops colours evenly spaced or `(at: 30%, color: sand)` records,
 * two to eight of them. It spans its object's bounding box; the angle turns counter-clockwise from
 * pointing right, InDesign's convention, and a radial one reaches the box's corners. A leaf the
 * colour readers, typography, the text display and the writers share. */
#define LITRYN_GRADIENT_STOPS 8u

/* A gradient's stops share one colour space, as PDF's shadings do: a stop's own, with grey joining
 * CMYK as its black and the built-in `black`, `white` and `paper` taking the others' space
 * (black K100, grey 100%, sRGB 0 or Lab 0; white and paper no ink, 255 or Lab 100); tints of
 * one spot ink, or of registration, with white and paper as tint zero. Any other mix is
 * LITRYN_COLOR_INVALID at the first stop in another space. Each stop's `ink` is in that space. */
typedef struct litryn_gradient
{
    bool radial;
    litryn_quantity_rational angle; /* Degrees. */
    size_t count;
    litryn_u32 rgb[LITRYN_GRADIENT_STOPS];
    litryn_ink ink[LITRYN_GRADIENT_STOPS];
    litryn_quantity_rational at[LITRYN_GRADIENT_STOPS]; /* From 0 to 1, never decreasing. */
} litryn_gradient;

/* Whether two gradients paint alike: their form, angle and stops, field by field. */
static inline bool litryn_gradient_equal(const litryn_gradient *a, const litryn_gradient *b)
{
    if (a->count != b->count || a->radial != b->radial ||
        (a->count &&
         (a->angle.numerator != b->angle.numerator ||
          a->angle.denominator != b->angle.denominator || a->angle.negative != b->angle.negative)))
    {
        return false;
    }
    for (size_t k = 0; k < a->count && k < LITRYN_GRADIENT_STOPS; ++k)
    {
        if (a->rgb[k] != b->rgb[k] || a->at[k].numerator != b->at[k].numerator ||
            a->at[k].denominator != b->at[k].denominator ||
            !litryn_ink_equal(&a->ink[k], &b->ink[k]))
        {
            return false;
        }
    }
    return true;
}
#endif
