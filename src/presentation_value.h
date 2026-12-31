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
    /* OpenType (LANGUAGE §6), each one typography property of the shaping features. */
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
    /* Fixed letter spacing, an em length of the text's own size (LANGUAGE §6). */
    LITRYN_PRESENTATION_TRACKING,
    /* The face maths is set in (LANGUAGE §6, §12), a declared family with an OpenType MATH
     * table; unset, the release's maths face. */
    LITRYN_PRESENTATION_MATH_FONT,
    /* `strike` (LANGUAGE §5, §6): `true`, `false` or a line; \\strike is its short form. */
    LITRYN_PRESENTATION_STRIKE,
    /* `overprint` (LANGUAGE §5, §6): `none`, `fill`, `stroke` or `both`, which of the text's
     * paints print over what is under them; unset, text in the built-in black overprints its
     * fill. A drawn shape's object style reads the same name (litryn_property_class_of gives the
     * text class; the graph reads it for shapes too). */
    LITRYN_PRESENTATION_OVERPRINT,
    /* `text-stroke` (LANGUAGE §5, §6): `none` or a line of paint, width and join, the glyphs'
     * outlines stroked over their fill. */
    LITRYN_PRESENTATION_TEXT_STROKE,
    /* The character transforms (LANGUAGE §6): `baseline-shift` a Length, positive up;
     * `horizontal-scale` and `vertical-scale` Ratios from 1% to 1000%; `slant` an Angle from
     * -85deg to 85deg. */
    LITRYN_PRESENTATION_BASELINE_SHIFT,
    LITRYN_PRESENTATION_HORIZONTAL_SCALE,
    LITRYN_PRESENTATION_VERTICAL_SCALE,
    LITRYN_PRESENTATION_SLANT,
    /* `font-width` (LANGUAGE §6): a Ratio from 1% to 1000%, in thousandths, choosing the face
     * (a declared width, or a variable face's `wdth` coordinate); 100% is the normal width. */
    LITRYN_PRESENTATION_FONT_WIDTH,
    /* `features` (LANGUAGE §6): the OpenType features no other property sets, a list of tags,
     * each on, or off written `-tag` (litryn_presentation_features). */
    LITRYN_PRESENTATION_FEATURES,
    LITRYN_PRESENTATION_PROPERTY_COUNT
} litryn_presentation_property;

litryn_presentation_property litryn_presentation_property_name(const unsigned char *bytes,
                                                               size_t length);

/* An OpenType property's word (LANGUAGE §6), `caps: small`: its index among that property's
 * words, the face's default first (`caps`: normal, small, all-small; `figures`: default, lining,
 * oldstyle; `figure-spacing`: default, proportional, tabular; `kerning`: metrics, none). False for
 * another word, or a property with no words. One table for source, a library's styles and Lua. */
bool litryn_presentation_choice(litryn_presentation_property, const unsigned char *bytes,
                                size_t length, unsigned *index);

/* `features: ["zero", "-calt"]` (LANGUAGE §6): one entry of the list, a feature's four-character
 * OpenType tag (printable ASCII, no space) turning it on, or `-` and the tag turning it off. Its
 * canonical form is LITRYN_PRESENTATION_FEATURE_BYTES bytes, `+` or `-` then the tag; a list's is
 * its entries in byte order of their tags, each tag once, so equal lists are equal bytes. A tag
 * another property sets (`liga`, `kern`, `smcp`, `ss01`…, litryn_presentation_feature_owner) is
 * OWNED, never listed. */
#define LITRYN_PRESENTATION_FEATURE_BYTES 5u

typedef enum litryn_presentation_feature_outcome
{
    LITRYN_PRESENTATION_FEATURE_VALID,
    LITRYN_PRESENTATION_FEATURE_INVALID,
    LITRYN_PRESENTATION_FEATURE_OWNED
} litryn_presentation_feature_outcome;

litryn_presentation_feature_outcome
litryn_presentation_feature(const unsigned char *bytes, size_t length,
                            unsigned char out[LITRYN_PRESENTATION_FEATURE_BYTES]);

/* Sorts `count` canonical entries in place into a canonical list; false, leaving them sorted,
 * when a tag is there twice. */
bool litryn_presentation_features_sort(unsigned char *entries, size_t count);

/* Whether `bytes` is a canonical list (an empty one too). */
bool litryn_presentation_features_canonical(const unsigned char *bytes, size_t length);

/* `features`' spelling as a style writer takes it (LANGUAGE §6): `[`, string entries separated
 * by `, `, `]`, each `"tag"` or `"-tag"`, `[]` none. True with its canonical list in `out` (room
 * for `length` bytes) and *out_length; else false, *owned when an owned tag is listed. */
bool litryn_presentation_features_spelling(const unsigned char *text, size_t length,
                                           unsigned char *out, size_t *out_length, bool *owned);

/* The one flat property registry (LANGUAGE §6): every name a style, \block or
 * \format may set, by the owner that reads it. Declaration options (the subject, `base`, `for`)
 * and unknown names are UNKNOWN. */
typedef enum litryn_property_class
{
    LITRYN_PROPERTY_UNKNOWN,
    LITRYN_PROPERTY_TEXT,
    LITRYN_PROPERTY_PARAGRAPH,
    LITRYN_PROPERTY_COMPOSITION,
    /* `numbering:`, read by the semantic index, a note's `mark-style:` and a numbered element's
     * `label-style:` (LANGUAGE §8). */
    LITRYN_PROPERTY_COUNTER,
    /* The paragraph box (LANGUAGE §6): `fill`, `stroke`, `corner`, `inset` and `box-width`,
     * read by typography for a paragraph's scope; it never inherits. A frame's or drawn shape's
     * object style reads `fill`, `stroke`, `corner` and a frame's `inset` too. */
    LITRYN_PROPERTY_BOX,
    /* An object style's own properties (LANGUAGE §6 "Frames", §5): a frame's `columns` and
     * `gutter`, a group's `opacity`, `blend`, `shadow`, `glow` and `feather`, read by the graph
     * where each object is read; they never reach text. A drawn shape's `overprint` is the text
     * class's name, read for the shape as its own. */
    LITRYN_PROPERTY_OBJECT
} litryn_property_class;

litryn_property_class litryn_property_class_of(const unsigned char *bytes, size_t length);

/* The other two option classes of LANGUAGE §6: identifying options, written on an element and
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
/* Room for any property's name and its NUL. */
#define LITRYN_PROPERTY_NAME_ROOM 32u
bool litryn_presentation_valid_text(const unsigned char *bytes, size_t length, bool family,
                                    size_t *visited);
/* A `font-family` list's families are kept in order, each name's bytes followed by this byte
 * before the next (a family name holds no control character); one family is its name alone. */
#define LITRYN_FONT_FAMILY_SEPARATOR 0x1fu

/* Whether bytes are a `font-family` list as typography keeps it (LITRYN_FONT_FAMILY_SEPARATOR,
 * typography.h): one or more family names, each non-empty valid text without control characters,
 * separated by that byte. *visited as litryn_presentation_valid_text's. */
bool litryn_presentation_family_list(const unsigned char *bytes, size_t length, size_t *visited);
bool litryn_presentation_language(unsigned char *bytes, size_t length);
#endif
