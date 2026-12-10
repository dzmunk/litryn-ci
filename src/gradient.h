#ifndef LITRYN_GRADIENT_H
#define LITRYN_GRADIENT_H
#include "ink.h"
#include "quantity.h"

/* A gradient (LANGUAGE §5): `\linear-gradient([stops], angle: 90deg)` or
 * `\radial-gradient([stops])`, the stops colours evenly spaced or `(at: 30%, paint: sand)` records,
 * two or more of them. It spans its object's bounding box; the angle turns counter-clockwise from
 * pointing right, InDesign's convention, and a radial one reaches the box's corners. A leaf the
 * colour readers, typography, the text display and the writers share. */

/* A gradient's stops share one colour space, as PDF's shadings do: a stop's own, with grey joining
 * CMYK as its black and the built-in `black`, `white` and `paper` taking the others' space
 * (black K100, grey 100%, sRGB 0 or Lab 0; white and paper no ink, 255 or Lab 100); tints of
 * one spot ink, or of registration, with white and paper as tint zero. Any other mix is
 * LITRYN_COLOR_INVALID at the first stop in another space. Each stop's `ink` is in that space,
 * `rgb` its preview, 0xRRGGBB, `at` from 0 to 1, never decreasing along the list. */
typedef struct litryn_gradient_stop
{
    litryn_u32 rgb;
    litryn_ink ink;
    litryn_quantity_rational at;
} litryn_gradient_stop;

/* `count` stops, zero for none, the list `stops` names in its reader's table
 * (litryn_stop_table). */
typedef struct litryn_gradient
{
    bool radial;
    litryn_quantity_rational angle; /* Degrees. */
    size_t count, stops;
} litryn_gradient;

/* Whether two gradients whose stops one table holds paint alike: their form, angle and stops. */
static inline bool litryn_gradient_equal(const litryn_gradient *a, const litryn_gradient *b)
{
    return a->count == b->count && a->radial == b->radial &&
           (!a->count || (a->angle.numerator == b->angle.numerator &&
                          a->angle.denominator == b->angle.denominator &&
                          a->angle.negative == b->angle.negative && a->stops == b->stops));
}
#endif
