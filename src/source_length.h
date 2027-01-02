#ifndef LITRYN_SOURCE_LENGTH_H
#define LITRYN_SOURCE_LENGTH_H

/* The lengths the editor writes (PUBLISHING "Lengths written"): each in the unit its call uses, and
 * what a drag, an arrow key or an object carried onto its page gives on a step of that unit. */

#include "litryn/authored.h"
#include "litryn/source.h"
#include "quantity.h"
#include <stdbool.h>

/* n/d inches in `unit` (LITRYN_PUBLISHING_UNIT_*, not DERIVED) as a decimal of at most `places`
 * digits after the point (`14pt`, `5.5mm`); -2 when it is no such decimal or past the range. */
int litryn_form_decimal(char *out, size_t size, const char *prefix, const char *sign,
                        unsigned long long n, unsigned long long d, unsigned unit, unsigned places);

/* A length the editor writes (LANGUAGE §4), with its NUL: in `typed`, the unit the person typed,
 * when the value is a decimal in it; else in `own`, its call's (litryn_form_unit), when it is a
 * short one there; otherwise in points when it is a whole or decimal number of them (`36pt`,
 * `10.5pt`), else in millimetres when a decimal of them (a value made from metric lengths:
 * `5.5mm`), else in inches when a decimal (`0.123in`), else as the exact quotient (`1in / 7`).
 * LITRYN_PUBLISHING_UNIT_DERIVED is no unit. No value is rounded for presentation; one holding an
 * em is refused. */
litryn_result litryn_form_length(char *out, size_t size, litryn_quantity_length value,
                                 unsigned typed, unsigned own);

/* The whole percent, 1 to 100, nearest to the share `width` is of a measure `before` is `share` of,
 * with its NUL. */
litryn_result litryn_form_share(char *out, size_t size, litryn_quantity_rational share,
                                litryn_quantity_length before, litryn_quantity_length width);

/* The unit of a length of a call whose options are `list`, where `value` stands or, empty, where
 * one is added: that of the first length `value` writes with a unit of its own (no em), else of
 * the first in `list`, else points. Strings, comments, literal groups and Content hold none. */
unsigned litryn_form_unit(const litryn_source *source, litryn_u64 revision,
                          litryn_authored_origin value, litryn_authored_origin list);
/* As that, `otherwise` in place of points. */
unsigned litryn_form_unit_or(const litryn_source *source, litryn_u64 revision,
                             litryn_authored_origin value, litryn_authored_origin list,
                             unsigned otherwise);

/* Whether `value` is a decimal of `unit`, as a person would type it. */
bool litryn_form_fits(litryn_quantity_length value, unsigned unit);

/* A size that has to hold `value`, worked out from a curve: `value` where litryn_form_length
 * writes a decimal, else the next tenth of `unit`'s step above it (`3.521in`, `89.45mm`). */
litryn_result litryn_form_cover(unsigned unit, litryn_quantity_length *value);

/* How a command came by a length it writes. */
typedef enum litryn_form_given
{
    LITRYN_FORM_EXACT,   /* Typed, or worked out from what the source holds: as it is. */
    LITRYN_FORM_DRAGGED, /* Pointed at: the nearest step of its unit. */
    LITRYN_FORM_NUDGED,  /* A key's distance: a whole number of those steps, one at least. */
    LITRYN_FORM_REACHED, /* Moved at least so far: the first of those steps there or past it. */
    LITRYN_FORM_GIVEN_COUNT
} litryn_form_given;

/* The unit of a new object with no typed length. A drawing takes its page's rulers. */
unsigned litryn_form_new_unit(litryn_form_given given);

/* `value`, changed from `before` or made anew (NULL), as one so given is written in `unit`. A unit
 * has one step: 1pt, 0.5mm, 0.05cm, 0.01in or 0.1pc. Dragged, it goes to the nearest, or stays
 * `before` when it moved less than half of one; a key moves `before` by whole steps, so the key
 * back returns to it, unless it is no short decimal of its unit, which goes to the nearest; one
 * moved at least so far goes to the first step on its way there or past it. With `positive` it is
 * one step at least. */
litryn_result litryn_form_settle(litryn_form_given given, unsigned unit,
                                 const litryn_quantity_length *before, bool positive,
                                 litryn_quantity_length *value);

/* `count` of those steps of `unit`. */
litryn_result litryn_form_steps(unsigned unit, litryn_u64 count, litryn_quantity_length *out);

/* How many of them `value`, by its size, holds; with `up`, how many hold it. */
litryn_result litryn_form_step_count(unsigned unit, litryn_quantity_length value, bool up,
                                     litryn_u64 *count);

/* x, y, width and height changed together, or a line's start and run. */
typedef struct litryn_form_box
{
    litryn_form_given given;
    const litryn_quantity_length *before[4]; /* NULL for each made anew. */
    unsigned units[4];                       /* DERIVED for each that is not written. */
    bool run; /* Its width and height are a line's run, of either sign or none. */
} litryn_form_box;

/* The four as they are written (litryn_form_settle). The edge or the centre a change left in place
 * stays there: the size takes up what settling its start gives, where that is a short decimal. */
litryn_result litryn_form_settle_box(const litryn_form_box *how, litryn_quantity_length box[4]);

#endif
