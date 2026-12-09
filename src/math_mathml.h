#ifndef LITRYN_MATH_MATHML_H
#define LITRYN_MATH_MATHML_H
#include "litryn/vector.h"
#include "math_parse.h"

/* Presentation MathML of a parsed formula (LANGUAGE §12 "Maths"), written as a tagged PDF's
 * Formula carries it in its associated file: a `math` element (`display="block"` for an
 * `\equation`) holding `semantics`, the atoms as MathML and the TeX source as its
 * `application/x-tex` annotation. Each character is the code point it is set as (math italic,
 * bold, upright), in `mi`, `mn` (a run of digits) or `mo` by its class; `\text` is `mtext` and a
 * named operator `mi`; scripts take `munder`/`mover`/`munderover` where display style or
 * `\\limits` sets limits above and below (a `\\limits` operator not movable), else
 * `msub`/`msup`/`msubsup`; an equation's `&` and `\\` make an `mtable` of
 * right- and left-aligned columns. `payload` is the notation `tree` was parsed from; the bytes are
 * appended to `out` (a byte vector), which is left as it was on failure. */
litryn_result litryn_math_mathml(const litryn_math_tree *tree, const unsigned char *payload,
                                 size_t length, bool display, litryn_vector *out);

#endif
