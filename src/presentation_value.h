#ifndef LITRYN_PRESENTATION_VALUE_H
#define LITRYN_PRESENTATION_VALUE_H

#include <stdbool.h>
#include <stddef.h>

/* Source-independent subset shared by authored typography and generated values. */
typedef enum litryn_presentation_property
{
    LITRYN_PRESENTATION_FAMILY,
    LITRYN_PRESENTATION_SIZE,
    LITRYN_PRESENTATION_LANGUAGE,
    LITRYN_PRESENTATION_STRONG,
    LITRYN_PRESENTATION_EMPHASIS,
    LITRYN_PRESENTATION_UNDERLINE,
    LITRYN_PRESENTATION_OVERLINE,
    LITRYN_PRESENTATION_COLOR,
    /* OpenType (LANGUAGE_12 §6), each one typography property of the shaping features. */
    LITRYN_PRESENTATION_CAPS,
    LITRYN_PRESENTATION_FIGURES,
    LITRYN_PRESENTATION_FIGURE_SPACING,
    LITRYN_PRESENTATION_LIGATURES,
    LITRYN_PRESENTATION_DISCRETIONARY_LIGATURES,
    LITRYN_PRESENTATION_KERNING,
    LITRYN_PRESENTATION_FRACTIONS,
    LITRYN_PRESENTATION_ORDINALS,
    LITRYN_PRESENTATION_SWASH,
    LITRYN_PRESENTATION_STYLISTIC_SETS,
    /* Fixed letter spacing, an em length of the text's own size (LANGUAGE_12 §6). */
    LITRYN_PRESENTATION_TRACKING,
    /* The face maths is set in (LANGUAGE_12 §6, §12), a declared family with an OpenType MATH
     * table; unset, the release's maths face. */
    LITRYN_PRESENTATION_MATH_FONT,
    /* `strike` (LANGUAGE_12 §5, §6): `true`, `false` or a line; \\strike is its short form. */
    LITRYN_PRESENTATION_STRIKE,
    /* `overprint` (LANGUAGE_12 §5, §6): `none`, `fill`, `stroke` or `both`, which of the text's
     * paints print over what is under them; unset, text in the built-in black overprints its
     * fill. A drawn shape's object style reads the same name (litryn_property_class_of gives the
     * text class; the graph reads it for shapes too). */
    LITRYN_PRESENTATION_OVERPRINT,
    /* `text-stroke` (LANGUAGE_12 §5, §6): `none` or a line of paint, width and join, the glyphs'
     * outlines stroked over their fill. */
    LITRYN_PRESENTATION_TEXT_STROKE,
    LITRYN_PRESENTATION_PROPERTY_COUNT
} litryn_presentation_property;

litryn_presentation_property litryn_presentation_property_name(const unsigned char *bytes,
                                                               size_t length);

/* An OpenType property's word (LANGUAGE_12 §6), `caps: small`: its index among that property's
 * words, the face's default first (`caps`: normal, small, all-small; `figures`: default, lining,
 * oldstyle; `figure-spacing`: default, proportional, tabular; `kerning`: metrics, none). False for
 * another word, or a property with no words. One table for source, a library's styles and Lua. */
bool litryn_presentation_choice(litryn_presentation_property, const unsigned char *bytes,
                                size_t length, unsigned *index);

/* The one flat property registry (LANGUAGE_12 §6, amendment 12): every name a style, \block or
 * \format may set, by the owner that reads it. Declaration options (the subject, `base`, `for`)
 * and unknown names are UNKNOWN. */
typedef enum litryn_property_class
{
    LITRYN_PROPERTY_UNKNOWN,
    LITRYN_PROPERTY_TEXT,
    LITRYN_PROPERTY_PARAGRAPH,
    LITRYN_PROPERTY_COMPOSITION,
    /* `numbering:`, read by the semantic index, and a note's `mark-style:` (LANGUAGE_12 §8). */
    LITRYN_PROPERTY_COUNTER,
    /* The paragraph box (LANGUAGE_12 §6): `fill`, `stroke`, `corner`, `inset` and `box-width`,
     * read by typography for a paragraph's scope; it never inherits. A frame's or drawn shape's
     * object style reads `fill`, `stroke`, `corner` and a frame's `inset` too. */
    LITRYN_PROPERTY_BOX,
    /* An object style's own properties (LANGUAGE_12 §6 "Frames", §5): a frame's `columns` and
     * `gutter`, a group's `opacity`, `blend`, `shadow`, `glow` and `feather`, read by the graph
     * where each object is read; they never reach text. A drawn shape's `overprint` is the text
     * class's name, read for the shape as its own. */
    LITRYN_PROPERTY_OBJECT
} litryn_property_class;

litryn_property_class litryn_property_class_of(const unsigned char *bytes, size_t length);

/* The other two option classes of LANGUAGE_12 §6: identifying options, written on an element and
 * named in a `for:` selector (`level`, `kind`), and element-only ones, an element's identity,
 * structure, placement and content (`id`, `x`, `start`, `column-widths`, …). A style setting
 * either is an error; any other name is a property (above) or no option. */
typedef enum litryn_option_class
{
    LITRYN_OPTION_OTHER,
    LITRYN_OPTION_IDENTIFYING,
    LITRYN_OPTION_ELEMENT
} litryn_option_class;

litryn_option_class litryn_option_class_of(const unsigned char *bytes, size_t length);
/* The index-th name of a class in registry order, or NULL past its end. */
const char *litryn_property_name(litryn_property_class, size_t index);
bool litryn_presentation_valid_text(const unsigned char *bytes, size_t length, bool family,
                                    size_t *visited);
bool litryn_presentation_language(unsigned char *bytes, size_t length);
#endif
