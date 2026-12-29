#ifndef LITRYN_INK_H
#define LITRYN_INK_H
#include "litryn/types.h"
#include <stdbool.h>
#include <stddef.h>

/* What a colour prints as (LANGUAGE §5), a leaf every painter shares: the colour readers, the
 * publishing graph, typography, the text display and the PDF and SVG writers. Beside it travels
 * the sRGB 0xRRGGBB that previews it on screen; the PDF paints the ink. The zero ink is
 * LITRYN_INK_RGB: the preview is the colour, as an `(r:, g:, b:)` record writes it. */
typedef enum litryn_ink_space
{
    LITRYN_INK_RGB,
    LITRYN_INK_GRAY,        /* value[0]: the share of black. */
    LITRYN_INK_CMYK,        /* value[0..3]: cyan, magenta, yellow and black. */
    LITRYN_INK_LAB,         /* value[0]: L in hundredths; value[1], value[2]: a and b in hundredths,
                               plus LITRYN_INK_LAB_OFFSET. CIE L*a*b* under D50. */
    LITRYN_INK_SPOT,        /* value[0]: the tint of the spot ink `spot` names. */
    LITRYN_INK_REGISTRATION /* value[0]: the tint of every ink (PDF's /All). */
} litryn_ink_space;

/* A whole channel: shares are kept to a hundredth of a percent. */
#define LITRYN_INK_ONE 10000u
#define LITRYN_INK_LAB_OFFSET 12800u

/* `flags`: the built-in `black` itself, which text overprints by default (LANGUAGE §5), and the
 * built-in `white` or `paper` itself, no ink, which a gradient takes into its other stops' space.
 * A tint of either is a colour of its own, without the flag. */
#define LITRYN_INK_BLACK 1u
#define LITRYN_INK_BLANK 2u
/* How text prints its ink (its `overprint`, LANGUAGE §5), folded in by typography for the
 * text's runs alone: OVERPRINT, its fill prints over what is under it whatever the colour;
 * KNOCKOUT, it does not, even in the built-in black. Neither is a colour's own. */
#define LITRYN_INK_OVERPRINT 4u
#define LITRYN_INK_KNOCKOUT 8u

typedef struct litryn_ink
{
    litryn_u64
        spot; /* LITRYN_INK_SPOT: its spot ink, by content (litryn_spot_digest); else zero. */
    litryn_u16 value[4];
    unsigned char space, flags;
    litryn_u16 reserved[3]; /* Zero: an ink compares by its bytes. */
} litryn_ink;

/* A spot ink (LANGUAGE §5): its name, 1 to LITRYN_INK_NAME_BYTES - 1 bytes of UTF-8, and the
 * CMYK it stands for where the ink is not printed, each channel to LITRYN_INK_ONE. The bound is
 * PDF's own: a name object's bytes are at most 127 (ISO 32000-1 Annex C), and the separation is
 * named by the ink's name. */
#define LITRYN_INK_NAME_BYTES 128u

typedef struct litryn_spot_ink
{
    char name[LITRYN_INK_NAME_BYTES]; /* NUL-terminated. */
    litryn_u16 fallback[4];
    litryn_u64 digest; /* litryn_spot_digest of both: what a colour in it is known by. */
} litryn_spot_ink;

bool litryn_ink_equal(const litryn_ink *, const litryn_ink *);
/* Whether two are one ink: one name and one fallback. */
bool litryn_spot_ink_equal(const litryn_spot_ink *, const litryn_spot_ink *);

/* A digest of a spot ink's name and fallback, never zero. A colour names its spot ink by it, so
 * equal inks have one name in every graph, library, store and scene, and what keeps a colour past
 * the graph it was read from never holds a place in that graph's list; a writer looks the place up
 * where it writes it. A document lists no two inks of one digest, and a record that would be a
 * second is refused where it is read as a colour, as another fallback of a listed name is. */
litryn_u64 litryn_spot_digest(const litryn_spot_ink *);
/* The place of the ink `digest` names among `count` inks; SIZE_MAX for none. */
size_t litryn_spot_find(const litryn_spot_ink *inks, size_t count, litryn_u64 digest);

/* The sRGB 0xRRGGBB previewing an ink, deterministic and exact in integers (OUTPUT, Print
 * colour): grey and CMYK naively, r = 255 (1 - c)(1 - k) and so on, rounded half up; a spot as
 * its fallback CMYK times its tint; registration as every ink at its tint; Lab through XYZ (D50)
 * and the Bradford-adapted sRGB matrix in 2^-30 fixed point, then sRGB's transfer by a table of
 * its exact rounding thresholds. `fallback` is the spot's CMYK, read only for a spot. An RGB ink
 * has no preview of its own and gives zero. */
litryn_u32 litryn_ink_preview(const litryn_ink *, const litryn_u16 fallback[4]);
#endif
