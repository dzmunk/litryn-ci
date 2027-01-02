#ifndef LITRYN_TYPOGRAPHY_H
#define LITRYN_TYPOGRAPHY_H

#include "document_config.h"
#include "presentation_value.h"
#include "quantity.h"
#include "semantic_flow.h"

#define LITRYN_TYPOGRAPHY_NONE SIZE_MAX
#define LITRYN_TYPOGRAPHY_STRIKE UINT32_C(1)
#define LITRYN_TYPOGRAPHY_UNDERLINE UINT32_C(2)
#define LITRYN_TYPOGRAPHY_OVERLINE UINT32_C(4)
/* An authored text color: this bit set, then 0xRRGGBB. Zero means none, which paints black. */
#define LITRYN_TYPOGRAPHY_COLOR_SET UINT32_C(0x1000000)

typedef enum litryn_typography_property
{
    LITRYN_TYPOGRAPHY_FONT_FAMILY = 0,
    LITRYN_TYPOGRAPHY_FONT_SIZE,
    LITRYN_TYPOGRAPHY_LANGUAGE,
    LITRYN_TYPOGRAPHY_FONT_WEIGHT,
    LITRYN_TYPOGRAPHY_FONT_STYLE,
    LITRYN_TYPOGRAPHY_TEXT_DECORATION,
    LITRYN_TYPOGRAPHY_UNDERLINE_LINE,
    LITRYN_TYPOGRAPHY_OVERLINE_LINE,
    LITRYN_TYPOGRAPHY_TEXT_COLOR,
    LITRYN_TYPOGRAPHY_CAPS, /* The OpenType properties, in presentation order. */
    LITRYN_TYPOGRAPHY_DIGITS,
    LITRYN_TYPOGRAPHY_DIGIT_SPACING,
    LITRYN_TYPOGRAPHY_LIGATURES,
    LITRYN_TYPOGRAPHY_DISCRETIONARY_LIGATURES,
    LITRYN_TYPOGRAPHY_KERNING,
    LITRYN_TYPOGRAPHY_FRACTIONS,
    LITRYN_TYPOGRAPHY_ORDINALS,
    LITRYN_TYPOGRAPHY_SWASH,
    LITRYN_TYPOGRAPHY_STYLISTIC_SETS,
    LITRYN_TYPOGRAPHY_TRACKING,    /* Fixed letter spacing (LANGUAGE §6), not a shaping feature. */
    LITRYN_TYPOGRAPHY_MATH_FONT,   /* Maths' family (LANGUAGE §6, §12). */
    LITRYN_TYPOGRAPHY_STRIKE_LINE, /* `strike:`, a Boolean or a line (LANGUAGE §5). */
    LITRYN_TYPOGRAPHY_OVERPRINT,   /* `overprint:` none, fill, stroke or both (LANGUAGE §5). */
    LITRYN_TYPOGRAPHY_TEXT_STROKE, /* `text-stroke:`, a line or `none` (LANGUAGE §5, §6). */
    /* The character transforms (LANGUAGE §6), not shaping features. */
    LITRYN_TYPOGRAPHY_BASELINE_SHIFT,
    LITRYN_TYPOGRAPHY_HORIZONTAL_SCALE,
    LITRYN_TYPOGRAPHY_VERTICAL_SCALE,
    LITRYN_TYPOGRAPHY_SLANT,
    LITRYN_TYPOGRAPHY_FONT_WIDTH, /* `font-width` (LANGUAGE §6), a Ratio choosing the face. */
    LITRYN_TYPOGRAPHY_FEATURES,   /* `features` (LANGUAGE §6), the other OpenType tags. */
    LITRYN_TYPOGRAPHY_PROPERTY_COUNT
} litryn_typography_property;

typedef enum litryn_typography_rank
{
    LITRYN_TYPOGRAPHY_ENGINE_DEFAULT = 1,
    LITRYN_TYPOGRAPHY_THEME_DEFAULT = 2,
    LITRYN_TYPOGRAPHY_DOCUMENT_DEFAULT = 3,
    LITRYN_TYPOGRAPHY_ENCLOSING_SCOPE = 4,
    LITRYN_TYPOGRAPHY_TARGET_RULE = 5,
    LITRYN_TYPOGRAPHY_NAMED_STYLE = 6,
    LITRYN_TYPOGRAPHY_LOCAL_OVERRIDE = 8
} litryn_typography_rank;

/* A font weight (LANGUAGE §6): a whole number from 1 to 1000, kept as written except that 400,
 * the regular weight, is zero, so a zero-initialized value or key asks the regular face. */
typedef unsigned short litryn_typography_weight;

enum
{
    LITRYN_TYPOGRAPHY_NORMAL_WEIGHT = 0,
    LITRYN_TYPOGRAPHY_BOLD = 700,
    LITRYN_TYPOGRAPHY_WEIGHT_MAX = 1000
};

/* A font width (`font-width`, LANGUAGE §6) in thousandths of the normal width, from 10 (1%) to
 * 10000 (1000%), except that 1000, the normal width, is zero, as weight's 400 is. */
typedef unsigned short litryn_typography_width;

enum
{
    LITRYN_TYPOGRAPHY_NORMAL_WIDTH = 0,
    LITRYN_TYPOGRAPHY_WIDTH_UNIT = 1000,
    LITRYN_TYPOGRAPHY_WIDTH_MIN = 10,
    LITRYN_TYPOGRAPHY_WIDTH_MAX = 10000
};

/* A weight's number (400 for zero), and a number's weight (zero for 400). */
static inline unsigned litryn_typography_weight_number(litryn_typography_weight w)
{
    return w ? w : 400u;
}

static inline litryn_typography_weight litryn_typography_weight_of(unsigned number)
{
    return (litryn_typography_weight)(number == 400u ? 0u : number);
}

/* A width's thousandths (1000 for zero), and thousandths' width (zero for 1000). */
static inline unsigned litryn_typography_width_thousandths(litryn_typography_width w)
{
    return w ? w : (unsigned)LITRYN_TYPOGRAPHY_WIDTH_UNIT;
}

static inline litryn_typography_width litryn_typography_width_of(unsigned thousandths)
{
    return (litryn_typography_width)(thousandths == LITRYN_TYPOGRAPHY_WIDTH_UNIT ? 0u
                                                                                 : thousandths);
}

typedef enum litryn_typography_style
{
    LITRYN_TYPOGRAPHY_NORMAL_STYLE = 0,
    LITRYN_TYPOGRAPHY_ITALIC
} litryn_typography_style;

typedef enum litryn_typography_outcome
{
    LITRYN_TYPOGRAPHY_RESOLVED = 0,
    LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
    LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
    LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION,
    /* Two `for:` styles of one specificity and origin, neither built on the other, setting one
     * property of one element (LANGUAGE §6 "Matching"). */
    LITRYN_TYPOGRAPHY_STYLES_CONFLICT,
    /* A table row whose cells, spans counted with the cells spanning into it, make another number
     * of columns than the table's rows (LANGUAGE §8 "Tables"). */
    LITRYN_TYPOGRAPHY_ROW_COLUMNS,
    LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE,
    LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR,
    LITRYN_TYPOGRAPHY_OVERFLOW,
    LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE,
    LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, /* A style name no declaration or `\use` gives. */
    /* A paragraph whose first-indent reaches before its start edge (start plus first below 0). */
    LITRYN_TYPOGRAPHY_INDENT_PAST_EDGE,
    /* An anchored object (LANGUAGE §5) whose `anchor` is not placed yet (`outside`, `inside`;
     * `inline` on a figure or table; `top` and `bottom` on a table). */
    LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED,
    /* A position on a shape written in text or as a figure's picture: `area` and `layer`, a page's
     * box and layer, and in a figure `x` and `y`, the figure placing its picture. */
    LITRYN_TYPOGRAPHY_ANCHOR_SIZE,
    /* An object at the top or bottom of its column written in a footnote, whose text stands at
     * the column's foot. */
    LITRYN_TYPOGRAPHY_ANCHOR_EDGE_SITE,
    /* A figure anchored `outside` or `inside` with a caption, which a margin does not set yet. */
    LITRYN_TYPOGRAPHY_ANCHOR_MARGIN_CAPTION,
    /* An \\equation (LANGUAGE §12) in a heading, caption or prose script, which hold none
     * yet, and generated maths in a heading's or caption's title. */
    LITRYN_TYPOGRAPHY_MATH_SITE,
    /* A wrap on an object written in its line (LANGUAGE "Text wrap"), which stands among its
     * words. */
    LITRYN_TYPOGRAPHY_ANCHOR_WRAP,
    /* A wrap on a \\figure or a \\table, whose caption or rows are text set in its column. */
    LITRYN_TYPOGRAPHY_FIGURE_WRAP,
    /* An object's wrap option written wrongly in text, or a gap or side without `wrap`. */
    LITRYN_TYPOGRAPHY_WRAP_FORM,
    /* `wrap: outline` on an object written in text, which wraps its box. */
    LITRYN_TYPOGRAPHY_WRAP_OUTLINE,
    /* Text in a gradient (LANGUAGE §5) with a text-stroke in the text's colour: a text-stroke
     * has one colour, so it takes its own paint there. */
    LITRYN_TYPOGRAPHY_GRADIENT_LINE,
    /* A bare \image or an artwork's use in text writing both `width` and `height`: one scales
     * it. */
    LITRYN_TYPOGRAPHY_PICTURE_SCALE,
    /* `fit`, `content-align` or `clip` on a picture's group with no box (natural size). */
    LITRYN_TYPOGRAPHY_OBJECT_BOX,
    /* An object at its picture's natural size whose picture has none: an artwork whose bounds
     * are not exact, or not right of and below its origin. */
    LITRYN_TYPOGRAPHY_OBJECT_EXTENT,
    /* A picture's group writing one of `width` and `height`: its box is both or neither. */
    LITRYN_TYPOGRAPHY_OBJECT_HALF_BOX,
    /* A `features` entry naming a tag another property sets (`liga`, `kern`, `smcp`, `ss01`…) or
     * a prose script's (`sups`, `subs`, `sinf`): `features` lists the other tags (LANGUAGE §6;
     * litryn_presentation_feature_owner). */
    LITRYN_TYPOGRAPHY_OWNED_FEATURE,
    /* A shape written in text or as a figure's picture whose drawing has no exact size right of
     * and below its origin (a straight line across or down has none). */
    LITRYN_TYPOGRAPHY_DRAWN_EXTENT,
    /* A visual Lua in text made (a doc.rectangle in generated text, doc.figure's doc.image, …)
     * that the graph composing it does not draw: every graph after Lua in text has run draws what
     * it made (litryn_document_semantics_pictures), so it stands at the call, never drawn. */
    LITRYN_TYPOGRAPHY_GENERATED_UNDRAWN,
    /* A numbered equation with `align: end`: the end of its measure holds its number. */
    LITRYN_TYPOGRAPHY_EQUATION_END,
    /* `numbering:` or `start:` written on a bulleted list, which has no counter: its look is
     * `marker:` (LANGUAGE "Lists"). At the option. */
    LITRYN_TYPOGRAPHY_LIST_COUNTER,
    /* `marker:` written on a numbered list, whose items show their numbers: their look is
     * `numbering:` (LANGUAGE "Lists"). At the option. */
    LITRYN_TYPOGRAPHY_LIST_MARKER,
    /* A list nested past LITRYN_SEMANTIC_MAX_LIST_DEPTH levels (LANGUAGE §12 "Limits", 2002): it
     * stands as its bytes. */
    LITRYN_TYPOGRAPHY_LIST_DEPTH,
    /* A box written on a footnote, whose notes stand in their column's footnote area: the area's
     * rule and space are its text owner's (LANGUAGE "Notes"). At the box option. */
    LITRYN_TYPOGRAPHY_NOTE_BOX,
    /* An object at the top or bottom of its column written in a table's cell, which is not
     * implemented: it stands at its anchor line (LANGUAGE "Where blocks stand"). */
    LITRYN_TYPOGRAPHY_ANCHOR_CELL_SITE,
    /* An alignment that requires the page side before composition, when unknown (LANGUAGE "Inside
     * and outside"). At the value. */
    LITRYN_TYPOGRAPHY_ALIGN_SPINE,
    /* `align` or `span` on an object in its line, in a margin or free, none of which stands across
     * its column (LANGUAGE "Anchored objects"). At the value. */
    LITRYN_TYPOGRAPHY_ALIGN_ANCHOR
} litryn_typography_outcome;

typedef struct litryn_typography_baseline
{
    const char *font_family;
    size_t font_family_length;
    litryn_quantity_length font_size; /* Positive absolute Length, em == 0. */
    const char *language;
    size_t language_length;
    /* The date given to the composition, which \\today prints where the document's `date:` is
     * not written (LANGUAGE "\\today"): year * 10000 + month * 100 + day, zero for none. */
    litryn_u32 date;
    litryn_typography_weight weight;
    litryn_typography_style style;
    litryn_u32 decoration;
    /* The family `\\verb` and `\\verbatim` are set in where nothing else says (LANGUAGE "Built-in
     * looks"), NUL-terminated; NULL: the text's own. */
    const char *code_family;
    litryn_u64 origin_id; /* Caller-defined baseline identity, never a source origin. */
} litryn_typography_baseline;

/* Indexed ownership path from the root Content to the requested subtree. Each
 * edge is checked by authored queries. Entry edges must be the current Style's
 * CONTENT_ARGUMENT entry. No parent map, guessed source containment or unrelated-child scan. */
typedef struct litryn_typography_edge
{
    bool entry;
    size_t index;
} litryn_typography_edge;

typedef struct litryn_typography_request
{
    const litryn_source *source;
    litryn_source_id source_id;
    const litryn_authored_result *authored;
    litryn_typography_baseline baseline;
    const litryn_typography_edge *path;
    size_t path_length;                  /* Zero requests the complete selected Content. */
    const litryn_publishing *publishing; /* Optional graph association, never inferred. */
    size_t story;
    const litryn_semantic_index *semantics; /* Optional; otherwise the graph's. */
    /* Optional: what the pages answer to the text an artwork repeats on them, whose running heads
     * read it (page_answers.h). */
    struct litryn_page_answers *answers;
    /* Optional: the pages page references read, and where they record what they read. */
    const litryn_semantic_pages *pages;
    /* Optional: whether a construct of that Content is a problem, asked of `problems`, the
     * allocator for what that spells. Its bytes stand there (LANGUAGE "Problems and their
     * stand-ins"), so the one holding it reads it for none of its parts. */
    litryn_result (*is_problem)(const void *problems, litryn_allocator allocator,
                                litryn_authored_handle construct, bool *out);
    const void *problems;
    /* A control: every context its own records, none shared (litryn_typography_store), which
     * must change nothing a reader sees. */
    bool distinct_records;
} litryn_typography_request;

typedef enum litryn_typography_route
{
    LITRYN_TYPOGRAPHY_BASELINE = 0,
    LITRYN_TYPOGRAPHY_INHERITED,
    LITRYN_TYPOGRAPHY_LOCAL /* Direct at its owner; rank distinguishes defaults from overrides. */
} litryn_typography_route;

typedef enum litryn_typography_contribution
{
    LITRYN_TYPOGRAPHY_BASELINE_CONTRIBUTION = 0,
    LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION,
    LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION,
    LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION,
    LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION,
    LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION,
    LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION,
    LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION /* \\underline{…}, `underline: true` as \\strike is. */
} litryn_typography_contribution;

typedef struct litryn_typography_provenance
{
    litryn_flow_owner owner;
    size_t property_index; /* Generated Style field ordinal; no invented authored Binding. */
    litryn_typography_route route;
    litryn_typography_rank rank;
    litryn_typography_contribution contribution; /* Ultimate supplying contribution. */
    /* An INHERITED route is the context's parent's property, its other fields the parent's
     * record when the context was made: a context kept may stand in another since that gives the
     * same (litryn_typography_context_gives_same), so what the record names is read of the context
     * whose route is LOCAL. There, whether the font size was resolved against the context's
     * parent's (an em or relative size): litryn_typography_bases finds that context. */
    bool parent_basis;
    litryn_u64 baseline_origin;
    litryn_authored_handle supplier;
    litryn_authored_handle value;
    /* Document-default supplier path; null for baseline/local contributions. */
    litryn_authored_handle configuration, style_binding, style_value;
    bool has_origin;
    litryn_authored_origin origin;
} litryn_typography_provenance;

typedef struct litryn_typography_text
{
    size_t offset;
    size_t length;
} litryn_typography_text;

/* The OpenType features a text property sets, one bit each; stylistic sets 1-20 from bit 13. */
enum
{
    LITRYN_TYPOGRAPHY_FEATURE_LIGA,
    LITRYN_TYPOGRAPHY_FEATURE_CLIG,
    LITRYN_TYPOGRAPHY_FEATURE_DLIG,
    LITRYN_TYPOGRAPHY_FEATURE_KERN,
    LITRYN_TYPOGRAPHY_FEATURE_SMCP,
    LITRYN_TYPOGRAPHY_FEATURE_C2SC,
    LITRYN_TYPOGRAPHY_FEATURE_LNUM,
    LITRYN_TYPOGRAPHY_FEATURE_ONUM,
    LITRYN_TYPOGRAPHY_FEATURE_PNUM,
    LITRYN_TYPOGRAPHY_FEATURE_TNUM,
    LITRYN_TYPOGRAPHY_FEATURE_FRAC,
    LITRYN_TYPOGRAPHY_FEATURE_ORDN,
    LITRYN_TYPOGRAPHY_FEATURE_SWSH,
    LITRYN_TYPOGRAPHY_FEATURE_SS01,
    /* A prose script's glyphs (LANGUAGE §12): set by shaping when the face has them for
     * every character of the script (litryn_typesetting_script_glyphs_fn), never by a property. */
    LITRYN_TYPOGRAPHY_FEATURE_SUPS = LITRYN_TYPOGRAPHY_FEATURE_SS01 + 20,
    LITRYN_TYPOGRAPHY_FEATURE_SUBS,
    LITRYN_TYPOGRAPHY_FEATURE_SINF,
    LITRYN_TYPOGRAPHY_FEATURE_COUNT,
    /* Not an OpenType feature: letters set as their capitals (`caps: all`, and small capitals
     * synthesized for a face without them). The shaper and font resolution read each scalar as
     * its simple uppercase mapping (litryn_typesetting_capital); source and clusters are
     * unchanged. */
    LITRYN_TYPOGRAPHY_FEATURE_CAPITALS = LITRYN_TYPOGRAPHY_FEATURE_COUNT,
    /* Not an OpenType feature: those synthesized small capitals, at 7/10 of their text's size. */
    LITRYN_TYPOGRAPHY_FEATURE_SMALL_CAPITALS,
    /* Not an OpenType feature: `kerning: optical`, spacing read from the outlines
     * (optical_kerning.h), with the face's `kern` off. */
    LITRYN_TYPOGRAPHY_FEATURE_OPTICAL
};

/* A prose script's asked position (`^{…}`, `_{…}`, LANGUAGE §12), inherited by the contexts
 * inside it. Shaping sets it with the face's superior or inferior glyphs or synthesizes it
 * (litryn_typesetting_key.position). */
enum
{
    LITRYN_TYPOGRAPHY_POSITION_NORMAL = 0,
    LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT,
    LITRYN_TYPOGRAPHY_POSITION_SUBSCRIPT
};

/* A text line drawn as a line (LANGUAGE §5, §6): an underline, an overline or a strike. Its
 * paint, COLOR_SET | 0xRRGGBB (zero, the text's colour), and its width, offset and dash where
 * written (`set`), else the face's metrics and solid. The offset is the distance from the baseline
 * down to the line's centre (negative above it); a dash is `dash_count` positive lengths, on and
 * off alternately from the start of each run of the line, an odd list read twice, the list
 * `dash` names in litryn_typography_stop_lists. */
#define LITRYN_TYPOGRAPHY_LINE_WIDTH 1u
#define LITRYN_TYPOGRAPHY_LINE_OFFSET 2u
#define LITRYN_TYPOGRAPHY_LINE_DASH 4u
/* A text-stroke's join (`join`, written): LITRYN_LINE_JOIN_*, mitred unless written. */
#define LITRYN_TYPOGRAPHY_LINE_JOIN 8u
/* An underline or overline written `skip: false`, drawn whole through the ink it crosses; unset, it
 * is cut round each glyph's ink (LANGUAGE §5). */
#define LITRYN_TYPOGRAPHY_LINE_WHOLE 16u

typedef struct litryn_typography_line
{
    litryn_u32 color;
    litryn_ink ink; /* What `color` prints as (LANGUAGE §5); zero with it zero. */
    unsigned set;
    litryn_quantity_length width, offset;
    size_t dash_count, dash;
    unsigned char join; /* A text-stroke's (LITRYN_TYPOGRAPHY_LINE_JOIN); zero for a text line. */
    /* A text line's gradient paint (LANGUAGE §5): its index plus one in
     * litryn_typography_gradient_at, `color` and `ink` its first stop; zero for one colour. */
    litryn_u32 gradient;
} litryn_typography_line;

typedef struct litryn_typography_values
{
    /* Result-owned decoded UTF-8, no normalization: a `font-family` list, its families separated
     * by LITRYN_FONT_FAMILY_SEPARATOR (presentation_value.h). */
    litryn_typography_text font_family;
    litryn_quantity_length font_size;
    litryn_typography_text language; /* Validated ASCII subtags, lowercased. */
    litryn_typography_weight weight;
    litryn_typography_width width;
    litryn_typography_style style;
    litryn_u32 decoration;
    litryn_u32 color;
    /* What `color` prints as (LANGUAGE §5). Zero with `color` zero: text with no colour is in
     * the built-in black. */
    litryn_ink ink;
    litryn_typography_line underline; /* With LITRYN_TYPOGRAPHY_UNDERLINE; zero without. */
    litryn_typography_line overline;  /* With LITRYN_TYPOGRAPHY_OVERLINE; zero without. */
    litryn_typography_line strike;    /* With LITRYN_TYPOGRAPHY_STRIKE; zero without. */
    /* OpenType features asked on and off (LITRYN_TYPOGRAPHY_FEATURE_* bits); both zero is the
     * face's defaults, as before any was set. */
    litryn_u64 features_on, features_off;
    /* `features` (LANGUAGE §6): the OpenType features no other property sets, a canonical list
     * (litryn_presentation_features_canonical) in the string pool, replaced whole by a nearer
     * `features`; empty ({0, 0}) is none, as before any was set. */
    litryn_typography_text features;
    /* `tracking` (LANGUAGE §6): fixed letter spacing as a coefficient of the text's own font
     * size, from -1/10 to 1 em; none is all zero, as before any was set. */
    litryn_quantity_rational tracking;
    /* `math-font` (LANGUAGE §6): the family maths is set in, decoded UTF-8; empty (as before
     * any was set) is the release's maths face. */
    litryn_typography_text math_font;
    /* `text-stroke` (LANGUAGE §5, §6): with `stroked`, the glyphs' outlines are stroked over
     * their fill in this line: its paint (zero, the text's colour), its width where written (else
     * 1pt) and its join where written (else mitred). Inherited until `text-stroke: none`. */
    litryn_typography_line text_stroke;
    /* The character transforms (LANGUAGE §6), each none all zero, as before any was set:
     * `baseline-shift` a Length as written, positive up, its em part resolving against the text's
     * own size where layout reads it (litryn_typesetting_raise); `horizontal-scale` and
     * `vertical-scale` Ratios from 1% to 1000% (one hundred percent is none, kept zero); `slant` an
     * Angle from -85deg to 85deg, positive leaning forward, zero none. */
    litryn_quantity_length baseline_shift;
    litryn_quantity_rational horizontal_scale, vertical_scale, slant;
    int64_t slant_tangent; /* tan(slant), Q31.32 (litryn_affine_tangent); zero with it. */
    /* A gradient colour (LANGUAGE §5): its index plus one in litryn_typography_gradient_at, its
     * first stop in `color` and `ink` (without the built-in black's overprint); zero for a plain
     * colour. It spans the box of the frame the text stands in (writers). */
    litryn_u32 gradient;
    unsigned char position; /* LITRYN_TYPOGRAPHY_POSITION_*: a prose script's, else NORMAL. */
    /* `overprint` (LANGUAGE §5): LITRYN_TYPOGRAPHY_OVERPRINT_*; UNSET, as before any was set,
     * leaves the built-in black's own rule (it overprints its fill). Inherited apart from the
     * colour, so a nested colour keeps it. */
    unsigned char overprint;
    bool stroked;
} litryn_typography_values;

enum
{
    LITRYN_TYPOGRAPHY_OVERPRINT_UNSET = 0,
    LITRYN_TYPOGRAPHY_OVERPRINT_NONE,
    LITRYN_TYPOGRAPHY_OVERPRINT_FILL,
    LITRYN_TYPOGRAPHY_OVERPRINT_STROKE,
    LITRYN_TYPOGRAPHY_OVERPRINT_BOTH
};

/* The colour text in `values` paints and what it prints as, its overprint folded in (LANGUAGE
 * §5): the ink takes LITRYN_INK_OVERPRINT where `overprint` includes the fill and
 * LITRYN_INK_KNOCKOUT where it is written without it (so even the built-in black knocks out).
 * Uncoloured text with an `overprint` written is in the built-in black by name, its own colour
 * (#000000, K100), so the flag has a colour to travel with; otherwise both are as resolved. */
void litryn_typography_printed(const litryn_typography_values *values, litryn_u32 *color,
                               litryn_ink *ink);

/* The colour the text-stroke in `values` paints and what it prints as (LANGUAGE §5): its own
 * paint, or the text's colour where it has none (as litryn_typography_printed gives it, without
 * how the fill prints), with LITRYN_INK_OVERPRINT where `overprint` is `stroke` or `both` and
 * LITRYN_INK_KNOCKOUT otherwise (unset too: the built-in black overprints its fill only). False,
 * with both zero, where the text has no stroke. */
bool litryn_typography_stroke_printed(const litryn_typography_values *values, litryn_u32 *color,
                                      litryn_ink *ink);

/* Whitespace display for literal-group text inside native literal commands. */
typedef enum litryn_typography_literal
{
    LITRYN_TYPOGRAPHY_LITERAL_NONE = 0, /* Ordinary collapsible prose whitespace. */
    LITRYN_TYPOGRAPHY_LITERAL_CODE,     /* \verb: spaces and tabs display exactly. */
    LITRYN_TYPOGRAPHY_LITERAL_LISTING,  /* \verbatim: also line endings and blank lines. */
    /* A problem's bytes in the text it stands in: words apart as prose sets them, a blank line the
     * end of a paragraph where one may end, any other white space exactly. */
    LITRYN_TYPOGRAPHY_LITERAL_STAND_IN
} litryn_typography_literal;

/* The structure a generated context stands for: what an authored one's owner says. */
typedef enum litryn_typography_semantic
{
    LITRYN_TYPOGRAPHY_SEMANTIC_NONE,
    LITRYN_TYPOGRAPHY_SEMANTIC_HEADING,
    LITRYN_TYPOGRAPHY_SEMANTIC_LIST,
    LITRYN_TYPOGRAPHY_SEMANTIC_ITEM,
    LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE,
    LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION,
    LITRYN_TYPOGRAPHY_SEMANTIC_LINK,
    LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE,
    LITRYN_TYPOGRAPHY_SEMANTIC_TITLE, /* A \\title, never a heading (LANGUAGE "\\title, \\author").
                                       */
    LITRYN_TYPOGRAPHY_SEMANTIC_AUTHOR,
    /* A footnote's body, set at the foot of its reference's column, and its mark in the text:
     * layout pairs them by the \\footnote both contexts own. */
    LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE,
    LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK,
    LITRYN_TYPOGRAPHY_SEMANTIC_ENDNOTE_MARK, /* An endnote's, whose body is an item. */
    LITRYN_TYPOGRAPHY_SEMANTIC_TABLE,        /* A table generated in Lua (`doc.table`). */
    /* A visual Lua set in text (doc.rectangle{…} in generated text, LANGUAGE §5): its own
     * picture, as an object anchored where it is written is; its alt is the semantic text. */
    LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT
} litryn_typography_semantic;

/* A paragraph box (LANGUAGE §6) as typography resolved it for one block scope, each of its
 * properties from the scope's own options, else its style, else its `for:` styles, the first that
 * sets it; never inherited. `paint` holds its fill, its stroke when one line, and its corner, read
 * as a frame's (a rectangle's paint; geometry zero), with `parts` its rare parts held beside it
 * (its own rows zero); `edged` when its stroke is written by edge,
 * `edges` those edges. `inset` is top, right, bottom, left; `width_kind` 0 `column`, 1 `text`, 2
 * the length `width`. Copied values: no handle, no source. */
typedef struct litryn_paragraph_box
{
    litryn_publishing_graphic paint;
    litryn_publishing_parts parts;
    bool edged;
    litryn_publishing_stroke_edges edges;
    litryn_quantity_length inset[4];
    unsigned char width_kind;
    litryn_quantity_length width;
} litryn_paragraph_box;

/* Whether two boxes are the same box, so adjacent paragraphs share one: every value equal,
 * however written, the lists of both named in one table. */
bool litryn_paragraph_box_equal(const litryn_paragraph_box *, const litryn_paragraph_box *);
/* The same of boxes whose lists two tables hold: `a`'s in `ta`, `b`'s in `tb`. */
bool litryn_paragraph_box_same(const litryn_stop_table *ta, const litryn_paragraph_box *a,
                               const litryn_stop_table *tb, const litryn_paragraph_box *b);
/* `box` with every list it names, its lines' dashes and its gradients' stops, named in `into`
 * instead of `from`. */
litryn_result litryn_paragraph_box_translate(litryn_paragraph_box *box, litryn_stop_table *into,
                                             const litryn_stop_table *from);

/* A table's column as `column-widths` and `column-align` write it: its width, kind 0 a length, 1 a
 * percentage of the table's width (`share` the ratio), 2 `fr` parts of what the others leave
 * (`share` the parts); and one more than the alignment of its cells' text
 * (LITRYN_COMPOSITION_ALIGNMENT's values), zero where none is written. */
typedef struct litryn_table_column
{
    unsigned char kind, align;
    litryn_quantity_length length;
    litryn_quantity_rational share;
} litryn_table_column;

/* Object placement carried unchanged from typography to its paragraph.
 * The low three bits are the index of the align word. The flags describe
 * what stands at the anchor and where. A margin anchor is independent of
 * alignment within a column. */
enum
{
    LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE = 3,
    LITRYN_TYPOGRAPHY_ALIGN_INSIDE,
    LITRYN_TYPOGRAPHY_ALIGN_LEFT,
    LITRYN_TYPOGRAPHY_ALIGN_RIGHT,
    LITRYN_TYPOGRAPHY_ALIGN_MASK = 7,
    LITRYN_TYPOGRAPHY_OBJECT_ANCHORED = 8, /* A visual without a figure number. */
    LITRYN_TYPOGRAPHY_OBJECT_TOP = 16,
    LITRYN_TYPOGRAPHY_OBJECT_BOTTOM = 32,
    LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE = 64,
    LITRYN_TYPOGRAPHY_OBJECT_INSIDE = 128,
    LITRYN_TYPOGRAPHY_OBJECT_FREE = 256,
    /* From this bit on, the align word it stands by without its own: its styles', that of the text
     * round it or the middle's. */
    LITRYN_TYPOGRAPHY_OBJECT_STYLED = 9,
    LITRYN_TYPOGRAPHY_OBJECT_MARGIN = LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE |
        LITRYN_TYPOGRAPHY_OBJECT_INSIDE,
    LITRYN_TYPOGRAPHY_OBJECT_BESIDE = LITRYN_TYPOGRAPHY_OBJECT_MARGIN |
        LITRYN_TYPOGRAPHY_OBJECT_FREE
};

/* The align word of that index. */
const char *litryn_typography_align_word(unsigned align);

/* An align word as where a paragraph's lines sit. */
static inline litryn_composition_placement litryn_typography_align_placement(unsigned align)
{
    static const unsigned char placements[] = {
        LITRYN_COMPOSITION_PLACE_START,  LITRYN_COMPOSITION_PLACE_CENTER,
        LITRYN_COMPOSITION_PLACE_END,    LITRYN_COMPOSITION_PLACE_OUTSIDE,
        LITRYN_COMPOSITION_PLACE_INSIDE, LITRYN_COMPOSITION_PLACE_LEFT,
        LITRYN_COMPOSITION_PLACE_RIGHT};
    return (litryn_composition_placement)placements[align];
}

/* Whether an align word's place follows the side of the page it stands on. */
static inline bool litryn_typography_align_by_page(unsigned align)
{
    return align == LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE || align == LITRYN_TYPOGRAPHY_ALIGN_INSIDE;
}

/* The place an align word gives in its column, on a left page or not, its text right to left or
 * not: 0 the start, 1 the centre, 2 the end. */
static inline unsigned litryn_typography_align_place(unsigned align, bool left_page,
                                                     bool right_to_left)
{
    const bool right = litryn_typography_align_by_page(align)
                           ? (align == LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE) != left_page
                           : align == LITRYN_TYPOGRAPHY_ALIGN_RIGHT;
    return align < LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE ? align : right != right_to_left ? 2 : 0;
}

/* A table as typography resolved it (LANGUAGE §8): copied values, no handle. It has any number of
 * columns, an unsigned count. Its width is the column's measure (width_kind 0), the length `width`
 * (1) or `width_share` of the measure (2); its columns' records, when some option of theirs is
 * written (`columns_written`), are `columns` in order, else each is `1fr` wide. `box` is its own
 * fill, outer stroke and corner (from its options, else its style), `cell_inset` every cell's inset
 * unless the cell sets one, `rules` the row rule and the column rule (inner lines), each one edge's
 * line, painted when written. align: 0 start, 1 center, 2 end, 3 outside, 4 inside. `alternate`
 * (when `alternating`) is the fill of every other body row, the second, fourth and so on, counted
 * from the first body row (`alternate-fill`). Its rows stand each by itself
 * (litryn_typography_tables): how many it has, only its text tells. */
typedef struct litryn_table
{
    unsigned columns, header_rows, footer_rows;
    size_t first_row;    /* How many rows of tables were made with it before its own. */
    size_t first_column; /* With columns_written, its first column among those made with it. */
    bool columns_written;
    unsigned char width_kind, align;
    unsigned span; /* Its frame's columns it spans (`span`): 0 none, 2 or more, or
                    * LITRYN_PUBLISHING_SPAN_ALL. */
    litryn_quantity_length width;
    litryn_quantity_rational width_share;
    litryn_quantity_length cell_inset[4];
    litryn_paragraph_box box, alternate;
    bool row_rule, column_rule, alternating;
    litryn_publishing_stroke_edge rules[2];
    /* Its `x` and `y` nudge (LANGUAGE §5), with `nudged`: its rows, rules, fills, cells' text
     * and caption painted that far from where layout places them, which they do not change. */
    bool nudged;
    litryn_quantity_length nudge[2];
    /* Its start and end indents, absolute (LANGUAGE §6 step 4): its own or the enclosing
     * scope's, a list item's included; it stands in the measure they leave. */
    litryn_quantity_length indent[2];
    /* The space above it and below it, its caption with it, absolute: where `spaced`, what it or a
     * style of its own writes; else none above, and below that after a paragraph where it stands,
     * layout's 6pt where nothing writes one. */
    litryn_quantity_length spaces[2];
    bool spaced[2];
    /* Whether it stands whole in one column where one holds it (`keep-together`, LANGUAGE §8),
     * read with litryn_table_whole: `whole` where `written`, its own option; else `together`: where
     * `kept`, what a style of its own writes, else what the text around it does, and true where
     * nothing writes one. */
    bool together, kept, written, whole;
} litryn_table;

static inline bool litryn_table_whole(const litryn_table *table)
{
    return table->written ? table->whole : table->together;
}

/* One cell of a table's row, as its row is read (LANGUAGE §8): the column it starts in (its row's
 * cells stand, in order, in the columns no cell of an earlier row spans into), the columns and
 * rows it spans (from its row on), and whether it is a bare cell holding no text. */
typedef struct litryn_table_cell
{
    unsigned column, span, row_span;
    bool empty;
} litryn_table_cell;

/* What a context's table_at or a part's `table` or `row` names, instead of a record made with it:
 * the table, row or cell open round what was made with it, which was made before. */
#define LITRYN_TYPOGRAPHY_TABLE_ROUND UINT32_MAX

/* A row or a written \\cell of a table. A row: its table (1 + it, or
 * LITRYN_TYPOGRAPHY_TABLE_ROUND), how many rows of tables were made with it before it (`ordinal`;
 * litryn_typography_row_number is its place in its table), whether it is a header or footer row,
 * its `cells` cells in order (from `first_cell`, litryn_table_row_cells), how many of its columns
 * cells of earlier rows span into (`covered`), its box (fill and stroke, from its options, else its
 * style or the table's `header-style`) and `min_height`; one that is a problem has no cells and no
 * text in it, its bytes standing between the rows. A cell: its table, its row (a part, or
 * LITRYN_TYPOGRAPHY_TABLE_ROUND, and its table then too), its ordinal
 * among its row's cells, the rows it spans (`row_span`, from its row on, 1 by default), its box
 * (fill, stroke, corner and, when `inset` is set, its own inset) and `vertical_align` (0 top, 1
 * center, 2 bottom). */
typedef struct litryn_table_part
{
    size_t row;
    litryn_u32 table;
    unsigned ordinal, cells;
    size_t first_cell;
    unsigned covered, row_span;
    /* A row's: 1 + the part holding the box, inset and alignment its bare cells (those written
     * between `|` without \\cell) take from `for: \\cell` styles, or zero when none apply. */
    size_t bare;
    bool cell, header, footer, inset;
    bool captioned; /* A row's: its table's caption stands before it. */
    bool aligned; /* A row's: its own style, or its table's `header-style`, says its cells' `align`.
                   */
    unsigned char vertical_align;
    /* A cell's `rotation` in quarter turns counter-clockwise (LANGUAGE §8, §12): 0 to 3. Its
     * lines are composed unturned and their glyphs turned into the cell (glyph geometry). */
    unsigned char turn;
    litryn_quantity_length min_height;
    litryn_paragraph_box box;
} litryn_table_part;

/* The records of the tables, rows and cells a text makes between two of its cuts, held with the
 * contexts made there (litryn_typography_store): each kind's together in the order they were made.
 * A number one of them or one of those contexts names another by (table_at) counts from their
 * first, so it reads right wherever an edit before them moves them. A cut may stand between two
 * rows and in the text of a cell, never where a cell spans into the next row: what stands in a
 * table, a row or a cell may have been made after it. */
typedef struct litryn_typography_tables
{
    const litryn_table *tables;
    const litryn_table_part *parts;
    const litryn_table_column *columns;
    const litryn_table_cell *cells;
} litryn_typography_tables;

/* A row's `cells` cells in order and the part its bare cells share, NULL for none. */
static inline const litryn_table_cell *litryn_table_row_cells(const litryn_typography_tables *in,
                                                              const litryn_table_part *row)
{
    return in->cells + row->first_cell;
}

static inline const litryn_table_part *litryn_table_bare(const litryn_typography_tables *in,
                                                         const litryn_table_part *row)
{
    return row->bare ? in->parts + (row->bare - 1) : NULL;
}

/* A context's or an occurrence's number as a context holds it: as it is where it names what
 * encloses every chunk of the text, or none (SIZE_MAX, or zero where zero is none); where it names
 * one of its own run (litryn_typography_store), from where the context stands, a context's from the
 * context itself and an occurrence's from its run's first; and a context made for what is open
 * round the run (LITRYN_TYPOGRAPHY_NUMBER_OUTER) by the level that was made at
 * (litryn_typography_context.level): how far it stands before the last one made at that level or
 * less before the run; an occurrence open round it by that context, made for it. Contexts held by
 * reference so read right wherever they stand. */
typedef struct litryn_typography_number
{
    size_t held;
} litryn_typography_number;

#define LITRYN_TYPOGRAPHY_NUMBER_MOVES (SIZE_MAX / 2 + 1)
#define LITRYN_TYPOGRAPHY_NUMBER_HERE \
    (LITRYN_TYPOGRAPHY_NUMBER_MOVES + LITRYN_TYPOGRAPHY_NUMBER_MOVES / 2)
/* From here to where numbers move: the level by so many, and how far before. */
#define LITRYN_TYPOGRAPHY_NUMBER_OUTER (LITRYN_TYPOGRAPHY_NUMBER_MOVES / 2)
#define LITRYN_TYPOGRAPHY_NUMBER_LEVELS 256u

static inline bool litryn_typography_number_outer(litryn_typography_number n)
{
    return n.held >= LITRYN_TYPOGRAPHY_NUMBER_OUTER && n.held < LITRYN_TYPOGRAPHY_NUMBER_MOVES;
}

/* The level an outer number is by. */
static inline size_t litryn_typography_number_level(litryn_typography_number n)
{
    return (n.held - LITRYN_TYPOGRAPHY_NUMBER_OUTER) / LITRYN_TYPOGRAPHY_NUMBER_LEVELS;
}

/* The number `n` holds, one that is not outer, read where `from` stands now. */
static inline size_t litryn_typography_number_at(litryn_typography_number n, size_t from)
{
    /* Modular: exact either way. */
    return n.held < LITRYN_TYPOGRAPHY_NUMBER_MOVES || n.held == SIZE_MAX
               ? n.held
               : n.held - LITRYN_TYPOGRAPHY_NUMBER_HERE + from;
}

/* What made a context: a litryn_flow_owner, read by litryn_typography_owner_of. */
typedef struct litryn_typography_owner
{
    litryn_flow_domain domain;
    litryn_typography_number occurrence;
    size_t construction;
} litryn_typography_owner;

/* Its numbers of contexts are read from its own index: litryn_typography_parent,
 * litryn_typography_scope and litryn_typography_twin. */
/* The own contexts of a written list or table (LANGUAGE §8), never inherited: what stands directly
 * in its body, or in a paragraph there, is an item, or a row or the caption. Told of each as it is
 * met, whatever else the list or table holds. */
typedef enum litryn_typography_body
{
    LITRYN_TYPOGRAPHY_BODY_ANY,
    LITRYN_TYPOGRAPHY_BODY_LIST,  /* A list: its body stands in it. */
    LITRYN_TYPOGRAPHY_BODY_ITEMS, /* Its body, or a paragraph in that. */
    LITRYN_TYPOGRAPHY_BODY_TABLE, /* The same of a table. */
    LITRYN_TYPOGRAPHY_BODY_ROWS
} litryn_typography_body;

/* What a paragraph scope's start and end indents are added to (LANGUAGE "Indents"), which
 * litryn_typography_indents_from reads. */
typedef enum litryn_typography_indents
{
    /* A \\block's, a heading's, a table's: it sets its own, or takes those it stands in. Added to
     * an item's or a quote's round it alone, through any \\blocks between them. */
    LITRYN_TYPOGRAPHY_INDENTS_SET,
    /* An item's, a quote's, an endnote's and a contents' entry's: added to those it stands in,
     * whether a \\block, the text or the document set them. */
    LITRYN_TYPOGRAPHY_INDENTS_ADDED,
    /* A footnote's, which stands in its area, and a row's or a cell's, in its table: to none. */
    LITRYN_TYPOGRAPHY_INDENTS_APART
} litryn_typography_indents;

/* What a \\contents lists (LANGUAGE §8). */
typedef enum litryn_typography_contents_of
{
    LITRYN_TYPOGRAPHY_CONTENTS_NONE,
    LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS,
    LITRYN_TYPOGRAPHY_CONTENTS_TABLES,
    LITRYN_TYPOGRAPHY_CONTENTS_FIGURES /* Of one kind, `kind`. */
} litryn_typography_contents_of;

/* What a \\contents lists (LANGUAGE §8), a litryn_typography_contents_of, zero for no contents; for
 * headings, the deepest level listed; of figures, their kind, NULL or "" for the default; whether
 * each is shown with its page (LANGUAGE §12); and its `style` as written, or the name of a
 * generated one's, NULL or "" for none. The names are held by whoever holds it. */
typedef struct litryn_typography_listing
{
    unsigned char of;
    bool page_numbers;
    unsigned depth;
    const char *kind, *style;
    litryn_authored_handle own_style;
} litryn_typography_listing;

typedef struct litryn_typography_context
{
    litryn_typography_semantic semantic;
    /* Of the occurrence it was made for (litryn_text_node.level); one more for what that makes one
     * by one inside itself, a contents' entries. */
    litryn_u32 level;
    /* Its id, or a link's or reference's target, in its store's text, through
     * litryn_typography_semantic_label. */
    litryn_typography_text semantic_label;
    /* A link's url or a figure's alt, through litryn_typography_semantic_text. */
    size_t semantic_text, semantic_text_length;
    litryn_typography_owner identity;
    litryn_authored_handle owner; /* Only meaningful for AUTHORED identity. */
    /* A \\page-number or doc.page_number of a text owner's own text, which reads the page it is
     * set on (litryn_typography_field_key). */
    bool page_field;
    unsigned char indents;  /* Its paragraph scope's litryn_typography_indents, */
    bool indents_taken;     /* and whether, where it sets none, it has those it stands in. */
    bool semantic_has_text; /* Whether it has a url or an alt (semantic_text). */
    /* A generated note's mark or body (doc.footnote): 1 + its mark's occurrence, by which the two
     * pair as an authored note's pair by `owner`; zero otherwise. */
    litryn_typography_number note;
    litryn_typography_number parent;
    /* Explicit block scope context; zero means ordinary flow. Copied resolved
     * values retain no graph/source pointers and grant no editing authority. */
    litryn_typography_number paragraph_scope;
    bool list_item; /* A list item or \quote: nested block scopes are admitted, indented. */
    bool container; /* A \block: nested block scopes are admitted, not indented. */
    /* A block that may stand inside a paragraph, which goes on after it (LANGUAGE §12):
     * \list, \quote, \verbatim, \equation, \figure and \table. */
    bool inner_block;
    unsigned char body;  /* litryn_typography_body: what may stand directly in it. */
    unsigned list_depth; /* How many lists it stands in. */
    /* Shared, read-only and interned, as `properties` is. */
    const litryn_publishing_paragraph *paragraph_defaults;
    litryn_composition_spec paragraph_composition;
    const char *paragraph_style; /* Held in its store's names; "" for none. */
    litryn_authored_handle local_composition;
    litryn_typography_literal literal; /* Inherited by descendant contexts. */
    /* In a \\verbatim, how much of each line's indentation all its lines share, which none shows
     * (litryn_typography_listing_indent). Inherited. */
    size_t listing_indent;
    bool nobreak; /* Inside \nobreak: no optional line break follows its text. Inherited. */
    /* An element whose `indent-next` is false, a heading's unless set (LANGUAGE §4): the
     * paragraph directly after it takes no first indent its scope inherits. */
    bool unindent_next;
    /* A figure or a footnote's body: what follows it follows what came before it (LANGUAGE §4). */
    bool passed_over;
    /* A \\title's or \\author's scope whose space after is its built-in look's: the last of a
     * title block, which the paragraph after it does not continue, has 24pt after it (layout). */
    bool title_after;
    /* A paragraph scope whose own options or styles set its first indent, which is then its
     * paragraphs' own even directly after such an element. */
    bool first_indent_own;
    /* A paragraph scope whose own options or styles set its `break-before`, which starts the
     * element itself: the first paragraph in it takes it, and none after (LANGUAGE §7). */
    bool break_own;
    /* Inside a table (LANGUAGE §8), inherited (litryn_typography_table_of reads it):
     * table_kind 1 in a table outside its rows (its caption), 2 in a row, 3 in a written \cell,
     * zero outside tables; table_at 1 + the table, the row's part or the cell's part
     * (litryn_typography_tables), or LITRYN_TYPOGRAPHY_TABLE_ROUND for one made before; and the
     * ordinal of the cell among its row's cells, counted at the row's `|` separators, or
     * outside its rows what the table has held so far (LITRYN_TYPOGRAPHY_ROWS_ANY), it included.
     * Packed beside `nobreak`, as every context of a deep nesting holds them. */
    unsigned char table_kind;
    /* A caption's paragraph scope (LANGUAGE §8), inherited by its text: 1 + where its paragraph's
     * one line sits when it has one line, its figure's or table's `align`; zero for none. */
    unsigned char lone_placement;
    /* Where the nearest element round its text says it stands across its column (LANGUAGE "Where a
     * table, figure or equation stands"), inherited: 1 + its align word, zero where none says a
     * place. What the whole text is aligned to says none. */
    unsigned char place_around;
    bool in_heading; /* In a heading, which is one paragraph. Inherited. */
    /* What stands in it reads its node too, not this context alone: a list's items its options, a
     * table's rows and a figure's caption theirs. Of its own node alone, never inherited. */
    bool node_read;
    /* It says of itself what all it holds tells, as a row how many cells it has and a figure how
     * far it goes: where it begins is made again with more edited in it than one paragraph's text.
     * Of its own node alone. */
    bool sums_up;
    uint32_t table_at, table_ordinal;
    /* How many prose scripts hold its text (LANGUAGE §12), inherited: a context deeper than
     * its parent is a script's own, whose values.position is that script's kind. */
    litryn_u32 script_depth;
    /* Inside a block scope with a first-line style (LANGUAGE §4): one more than its twin, the
     * context its text has on the paragraph's first line, zero for none. The scope's twin is its
     * text with that style over it, an inline context's its own properties over its parent's
     * twin, as CSS ::first-line stands between a block and its inline elements. A twin has none:
     * read for its values alone, never for structure. */
    litryn_typography_number first_line;
    /* Its values, and where each came from (LITRYN_TYPOGRAPHY_PROPERTY_COUNT records): shared,
     * read-only and interned with the records equal to them in its result's store
     * (litryn_typography_store), so contexts with the same values or provenance cost one copy
     * (DEVELOPMENT "No artificial limits"). Within one store, one address is one value (save under
     * distinct_records, where equal records have addresses of their own), so a reader may
     * remember what it read of a record by its address for as long as it reads that store; across
     * stores an address is no identity, and readers compare the records. */
    const litryn_typography_values *values;
    const litryn_typography_provenance *properties;
} litryn_typography_context;

typedef struct litryn_typography_fragment
{
    litryn_flow_owner owner;
    litryn_authored_handle text;
    size_t fragment_index;
    size_t context;
    size_t logical_start; /* Within this Text, UTF-8 bytes; never flattened document offsets. */
    size_t logical_length;
    litryn_authored_text_fragment authored;
} litryn_typography_fragment;

typedef struct litryn_typography_work
{
    size_t ancestry_edges, nodes, candidates, contexts, fragments;
    size_t source_bytes, quantity_nodes, quantity_spelling_bytes;
    size_t configuration_queries, configuration_options, property_bindings, name_queries;
    size_t decoded_bytes;
} litryn_typography_work;

typedef struct litryn_typography_result litryn_typography_result;

/* A result's contexts and the strings their text values address (font family, language, maths
 * font, features, semantic text), immutable once the result is resolved. The result holds it,
 * and anything that outlives the result holds it too (an evaluated view), so neither copies a
 * context: hold and drop count its holders, the last drop frees it. Its allocator must outlive
 * every holder.
 *
 * Its contexts lie in runs, each what was made between two cuts of the text
 * (litryn_typography_store_cut), immutable and counted: a store derived from another holds the
 * runs an edit left by reference. What encloses the whole text is the first run, and one
 * resolved without a cut has no other.
 *
 * Every resolution builds its store anew, and its strings are interned: a string asked for again
 * is the one already held, each distinct string once, in the order the resolution first asked for
 * it. An offset is thereby determined by content: resolutions asking for the same strings in the
 * same order give each the same offset. Two stores the strings of one of which begin the other's
 * (litryn_typography_store_same_strings) therefore read any litryn_typography_text of either the
 * same, and give an equal string the same offset, whatever else differs between them; an address,
 * though, is no identity across stores. A store derived from another shares its strings, to which
 * it adds its own. */
typedef struct litryn_typography_store litryn_typography_store;
const litryn_typography_store *litryn_typography_store_of(const litryn_typography_result *);
void litryn_typography_store_hold(const litryn_typography_store *);
void litryn_typography_store_drop(const litryn_typography_store *);
/* A store's identity, for a reader that remembers what it read of a store's records by their
 * indices: holding the identity it read them with, it knows a later store to be that one (a
 * context index then names the same context) when the store has that identity now. Holders, not
 * the store, keep an identity, made with a holder's allocator, which outlives the store without
 * its records; a store has at most one, and one identity names at most one store, so an identity a
 * holder keeps is never another store's while another holds it. Holders share an identity only
 * when their allocators are the same. */
typedef struct litryn_typography_identity litryn_typography_identity;
/* Test hook: the identity `store` has now, NULL if none, not held: the tests of who holds one check
 * which store it names. */
const litryn_typography_identity *litryn_typography_store_identity(const litryn_typography_store *);
/* What litryn_typography_identity_take needs to give the caller `store`'s identity: made with
 * `allocator` into *spare only when the store has none. */
litryn_result litryn_typography_identity_reserve(litryn_allocator allocator,
                                                 const litryn_typography_store *store,
                                                 litryn_typography_identity **spare);
/* Never fails: `store`'s identity, held once for the caller, or NULL where it is another
 * allocator's. A store with none takes the reserved spare; a spare not taken is freed. */
const litryn_typography_identity *
litryn_typography_identity_take(litryn_allocator allocator, const litryn_typography_store *store,
                                litryn_typography_identity *spare);
void litryn_typography_identity_drop(const litryn_typography_identity *);
/* Whether the store `identity` names now reads its contexts' records as `store` does: it is
 * `store`, or it lives and shares `store`'s records and strings (litryn_typography_store_derive). A
 * record one of its contexts points at is then the same
 * record of `store` at the same address, and reads the same strings, so a reader that remembered
 * the records a context pointed at, not its index, finds them in `store` unchanged. */
bool litryn_typography_identity_shares(const litryn_typography_identity *identity,
                                       const litryn_typography_store *store);
/* Its strings from the one numbered *count on, in order, as bytes appended to `out` (of bytes)
 * after those before it, for a reader keeping offsets past the store's life: *count is then how
 * many `out` tells. And whether a store holds the strings such bytes tell, or as many of them as it
 * holds strings, in the same order: at the same offsets. */
litryn_result litryn_typography_store_strings(const litryn_typography_store *, size_t *count,
                                              litryn_vector *out);
bool litryn_typography_store_same_strings(const litryn_typography_store *, const void *strings,
                                          size_t bytes, size_t count);
/* The bytes a text value of its contexts names, which stay in place while it is held; NULL where
 * the value names none of its strings. */
const unsigned char *litryn_typography_text_in(const litryn_typography_store *,
                                               litryn_typography_text);
const litryn_gradient *litryn_typography_gradient_in(const litryn_typography_store *,
                                                     litryn_u32 gradient);
/* How many contexts it holds. */
size_t litryn_typography_store_count(const litryn_typography_store *);

/* A reader's place among a store's contexts: the run it read last, and those lying beside it. */
typedef struct litryn_typography_cursor
{
    const litryn_typography_store *of;
    const litryn_typography_context *contexts; /* The run's, `first` the store's number of its
                                                * first. */
    size_t first, count;
    size_t occurrence;  /* The occurrences before the run. */
    const void *beside; /* The entries [low, high) of the store's runs, the run's own `index`. */
    size_t index, low, high;
    const litryn_typography_context *scope; /* What encloses the text: the first `enclosing`. */
    size_t enclosing;
    /* The table found last for a context made in a run after its own
     * (LITRYN_TYPOGRAPHY_TABLE_ROUND) and its columns (litryn_typography_table_place): that of
     * every such context in [open, known). */
    size_t open, known;
    const litryn_table *table;
    const litryn_table_column *columns;
    /* The last context made at level `round_level` or less before the run with contexts `rounded`
     * (litryn_typography_cursor_outer). */
    const litryn_typography_context *rounded;
    size_t round_level, round_last;
} litryn_typography_cursor;

/* The context an outer number (litryn_typography_number_outer) of context `at` names: the index's
 * depth. */
size_t litryn_typography_outer(const litryn_typography_store *, litryn_typography_number n,
                               size_t at);
/* The same, found once for the contexts of the run the cursor stands at. */
size_t litryn_typography_cursor_outer(const litryn_typography_store *, litryn_typography_cursor *,
                                      litryn_typography_number n, size_t at);

/* The parent, paragraph scope and (as first_line holds it) twin of context `at` of a store. */
static inline size_t litryn_typography_parent(const litryn_typography_store *s,
                                              const litryn_typography_context *c, size_t at)
{
    return litryn_typography_number_outer(c->parent) ? litryn_typography_outer(s, c->parent, at)
                                                     : litryn_typography_number_at(c->parent, at);
}

/* The same of one the cursor was brought to. */
static inline size_t litryn_typography_cursor_parent(const litryn_typography_store *s,
                                                     litryn_typography_cursor *at,
                                                     const litryn_typography_context *c, size_t i)
{
    return litryn_typography_number_outer(c->parent)
               ? litryn_typography_cursor_outer(s, at, c->parent, i)
               : litryn_typography_number_at(c->parent, i);
}

static inline size_t litryn_typography_scope(const litryn_typography_store *s,
                                             const litryn_typography_context *c, size_t at)
{
    return litryn_typography_number_outer(c->paragraph_scope)
               ? litryn_typography_outer(s, c->paragraph_scope, at)
               : litryn_typography_number_at(c->paragraph_scope, at);
}

static inline size_t litryn_typography_twin(const litryn_typography_store *s,
                                            const litryn_typography_context *c, size_t at)
{
    return litryn_typography_number_outer(c->first_line)
               ? litryn_typography_outer(s, c->first_line, at) + 1
               : litryn_typography_number_at(c->first_line, at);
}

/* Whether context `x` gives what stands in it all that `y` gives, but for the node it was made for
 * and which table, row or cell of its kind both stand in: two of one store, or of one and of that
 * it was derived from (litryn_typography_store_derive). */
bool litryn_typography_context_gives_same(const litryn_typography_context *x,
                                          const litryn_typography_context *y);
/* Whether the node of context `at`, open at the end of a store, has come as far as that of `was_at`
 * had in `had` before its context `before`, a cut's: what comes next in it is told the same by both
 * but for what their contexts tell. */
bool litryn_typography_come_same(const litryn_typography_store *, litryn_typography_cursor *,
                                 size_t at, const litryn_typography_store *had,
                                 litryn_typography_cursor *was, size_t was_at, size_t before);

/* Context `at` in place, NULL past the last: at once in the cursor's run, or one a few before or
 * after it, or what encloses the text, else the index's depth. A context made since the last cut
 * stays in place only until the next is made. */
const litryn_typography_context *litryn_typography_context_find(const litryn_typography_store *,
                                                                litryn_typography_cursor *,
                                                                size_t at);

/* The typography property an option's is; LITRYN_TYPOGRAPHY_PROPERTY_COUNT for none. */
litryn_typography_property litryn_typography_typography_property(litryn_presentation_property id);

static inline const litryn_typography_context *
litryn_typography_context_in(const litryn_typography_store *s, litryn_typography_cursor *c,
                             size_t at)
{
    if (c->of == s && at - c->first < c->count)
    {
        return &c->contexts[at - c->first];
    }
    return c->of == s && at < c->enclosing ? &c->scope[at]
                                           : litryn_typography_context_find(s, c, at);
}

/* A copy of context `at`, each of its numbers whole. Refused past the last. */
litryn_result litryn_typography_context_whole(const litryn_typography_store *, size_t at,
                                              litryn_typography_context *out);
/* What made context `at`, its occurrence the text's; and its `note` as one of the text's. */
litryn_flow_owner litryn_typography_owner_of(const litryn_typography_store *,
                                             litryn_typography_cursor *, size_t at);
size_t litryn_typography_note_of(const litryn_typography_store *, litryn_typography_cursor *,
                                 size_t at);
/* The context of the innermost note's body `at` stands in, a footnote's or an endnote's where
 * \\endnotes sets it, or of the innermost footnote's with `foot`: LITRYN_TYPOGRAPHY_NONE for none.
 * A note's paragraphs, and they alone, stand in one body. */
size_t litryn_typography_note_round(const litryn_typography_store *, litryn_typography_cursor *,
                                    size_t at, bool foot);

/* The tab stop lists its paragraph records name by handle (litryn_publishing_tab_stops). */
const litryn_tab_table *litryn_typography_tab_lists(const litryn_typography_result *);
/* The `protrusion-amounts` tables its paragraph compositions name by digest
 * (litryn_composition_spec.protrusion_amounts). */
const litryn_protrusion_tables *
litryn_typography_protrusion_tables(const litryn_typography_result *);
/* The lists its lines' dashes and its gradients' stops name by handle (litryn_typography_line.dash,
 * litryn_gradient.stops). */
const litryn_stop_table *litryn_typography_stop_lists(const litryn_typography_result *);
/* The bytes it holds, which its maker charges as its own storage. */
size_t litryn_typography_store_bytes(const litryn_typography_store *);
/* Paragraph blocks of a result's store held by text paragraphs (litryn_text_paragraph), each with
 * a hold of its own: `block` interned (an equal record shared, else a copy made) with one more
 * holder; one more holder of a record of the store; one fewer, a record no one holds being
 * reused. Holds count only while the result is built: the store only grows then, its records
 * never move, and it frees them all at once. litryn_typography_no_paragraph is no record of a
 * store, a paragraph with no block's properties, which holds and releases ignore. */
extern const litryn_publishing_paragraph litryn_typography_no_paragraph;
litryn_result litryn_typography_paragraph_intern(const litryn_typography_result *,
                                                 const litryn_publishing_paragraph *block,
                                                 const litryn_publishing_paragraph **out);
void litryn_typography_paragraph_hold(const litryn_publishing_paragraph *block);
/* Oracle: whether paragraph record `x` of result `a` and `y` of `b` say the same, each NULL for
 * none: every value equal, its names, tab stops and box by what they are. */
bool litryn_typography_paragraph_same(const litryn_typography_result *a,
                                      const litryn_publishing_paragraph *x,
                                      const litryn_typography_result *b,
                                      const litryn_publishing_paragraph *y);
/* Oracle: whether text values `x` of result `a` and `y` of `b` say the same: every value equal, its
 * strings, dashes and gradients by what they are. */
bool litryn_typography_values_same(const litryn_typography_result *a,
                                   const litryn_typography_values *x,
                                   const litryn_typography_result *b,
                                   const litryn_typography_values *y);
/* Whether text values of one store say the same of one property, as text shows it. */
bool litryn_typography_value_same(const litryn_typography_store *, const litryn_typography_values *,
                                  const litryn_typography_values *, litryn_typography_property);
/* The pool a result's store keeps its paragraph blocks in, held past the store's life, and the
 * end of that hold with `block`'s. */
typedef struct litryn_typography_records litryn_typography_records;
litryn_typography_records *litryn_typography_records_hold(const litryn_typography_result *);
void litryn_typography_records_drop(litryn_typography_records *,
                                    const litryn_publishing_paragraph *block);
void litryn_typography_paragraph_release(const litryn_typography_result *,
                                         const litryn_publishing_paragraph *block);
/* Oracle: how many hold `record`, a record of the store's: its contexts and text paragraphs
 * pointing at it, once a build has finished (each holds exactly once). */
size_t litryn_typography_store_holders(const void *record);

/* The context each property of context `at` was resolved against (the font size's basis): up the
 * parents from `at` while the property is inherited, then that context's parent if its record
 * says so; NONE for none, or for an index or chain outside the store's contexts. */
void litryn_typography_bases(const litryn_typography_store *, litryn_typography_cursor *, size_t at,
                             size_t out[LITRYN_TYPOGRAPHY_PROPERTY_COUNT]);

typedef struct litryn_typography_resolution
{
    litryn_typography_outcome outcome;
    litryn_typography_result *result;    /* Nonnull only for RESOLVED. */
    litryn_authored_handle subject;      /* Failure supplier, null for invalid baseline. */
    litryn_typography_property property; /* COUNT when no single property applies. */
    litryn_quantity_outcome quantity_outcome;
    litryn_typography_work work;
} litryn_typography_resolution;

/* Oracle: typography resolved from the authored result alone, which content realization is
 * compared with. Independent of EditorView and fonts.
 * Operational failure leaves *out untouched; semantic failure publishes only a
 * diagnostic and frees all staging. Result owns decoded strings and records, but
 * borrows authored identity: keep authored alive until result destruction. No
 * source/CST/span/path/baseline pointer is retained. SourceId binding follows the
 * authored association contract; inputs must not mutate during allocator callbacks. */
litryn_result litryn_typography_resolve(litryn_allocator allocator,
                                        const litryn_typography_request *request,
                                        litryn_typography_resolution *out);
void litryn_typography_destroy(litryn_typography_result *result);
size_t litryn_typography_context_count(const litryn_typography_result *result);

/* The union over the store's contexts. An absent feature rules out all
 * of its suppliers. A present one still needs its actual text mappings. */
typedef struct litryn_typography_summary
{
    litryn_u32 decorations;
    bool colored, stroked, tables;
} litryn_typography_summary;

litryn_typography_summary litryn_typography_summary_of(const litryn_typography_result *);
/* Verification only: rebuild from every resolved context. */
bool litryn_typography_summary_matches(const litryn_typography_result *);
size_t litryn_typography_fragment_count(const litryn_typography_result *result);
const unsigned char *litryn_typography_semantic_text(const litryn_typography_result *result,
                                                     const litryn_typography_context *context);
/* A context's semantic label, `length` bytes (not NUL-ended), however long. */
const char *litryn_typography_semantic_label(const litryn_typography_result *result,
                                             const litryn_typography_context *context,
                                             size_t *length);
litryn_result litryn_typography_get_context(const litryn_typography_result *result, size_t index,
                                            litryn_typography_context *out);
/* The same context in place, borrowed from the result: no copy of its two kilobytes or so. NULL
 * invalid index. Per-item readers use this. */
const litryn_typography_context *litryn_typography_context_at(const litryn_typography_result *,
                                                              size_t);
/* The context the drop cap of a paragraph with block `block` takes, its text in context `at` of
 * the block's scope; NULL where the block names none, or none of the result's. */
const litryn_typography_context *
litryn_typography_cap_context(const litryn_typography_result *,
                              const litryn_publishing_paragraph *block, size_t at);
/* The outermost script's context (LANGUAGE §12) holding context `index`, SIZE_MAX outside one, and
 * in `*raised` a bit for each script holding it, the outermost's the lowest: whether that one is a
 * superscript. Only the outermost 64 have one: no size fits the exact range with more. */
size_t litryn_typography_script_body(const litryn_typography_result *, litryn_typography_cursor *,
                                     size_t index, litryn_u64 *raised);
/* The outermost \\nobreak context holding context `index`, whose text's contexts inherit
 * `nobreak`; SIZE_MAX outside one. */
size_t litryn_typography_nobreak_body(const litryn_typography_result *, litryn_typography_cursor *,
                                      size_t index);
/* Whether text in context `before` and text in context `after` beside it are inside the same
 * \\nobreak body (LANGUAGE "its edges stay as they are"), so no optional line break stands between
 * them: a body's edges are free, only the breaks strictly inside it are removed. */
bool litryn_typography_nobreak_joins(const litryn_typography_result *, litryn_typography_cursor *,
                                     size_t before, size_t after);
/* The gradients of text colours and text lines (values.gradient, a line's gradient), each once and
 * all in one array, their stops in litryn_typography_stop_lists; NULL for zero or past the end. */
const litryn_gradient *litryn_typography_gradient_at(const litryn_typography_result *,
                                                     litryn_u32 gradient);
size_t litryn_typography_gradient_count(const litryn_typography_result *);

/* A context's place in a table: the table, its row and its written cell, NULL for none, its cell's
 * ordinal in its row, the records the row lies among, and the table's `columns` column
 * columns, NULL when no option of theirs is written (each `1fr` wide). With no row it is in the
 * table's `caption`, or stands in for a part that is a problem. All zero outside tables. The
 * records are the store's, in which one address is one table, row or cell. */
typedef struct litryn_typography_table_place
{
    litryn_typography_tables in;
    const litryn_table *table;
    const litryn_table_column *columns;
    const litryn_table_part *row, *cell;
    unsigned ordinal;
    bool caption;
} litryn_typography_table_place;

/* That of context `at`, read by the cursor. */
litryn_typography_table_place litryn_typography_table_of(const litryn_typography_store *,
                                                         litryn_typography_cursor *, size_t at);
/* How many rows its table has before the row context `at` stands in, zero in none. */
size_t litryn_typography_row_number(const litryn_typography_store *, litryn_typography_cursor *,
                                    size_t at);
/* The context of a story's text as a whole, the document's style over the defaults: the
 * outermost below the root around context `first`, its first paragraph's, else the root. */
const litryn_typography_context *litryn_typography_body_context(const litryn_typography_store *,
                                                                size_t first);
/* What the start indent ([0]) and the end indent ([1]) of a paragraph scope of the kind `of`
 * standing in context `at` are added to (LANGUAGE "Indents"), zero for none: those the scope it
 * goes in from resolves to, an em of them that scope's own. *outcome as litryn_quantity_resolve_em
 * tells it. */
litryn_result litryn_typography_indents_from(const litryn_typography_store *,
                                             litryn_typography_indents of, size_t at,
                                             litryn_quantity_outcome *outcome,
                                             litryn_quantity_length out[2]);
/* The space after a paragraph in context `at` where it ends a title block whose look gives it, 24pt
 * (LANGUAGE "Built-in looks"): its paragraph scope a \\title or \\author with `title_after`, and
 * the next paragraph's, in context `next` (zero for none), neither. False, *out kept, for others.
 */
bool litryn_typography_title_space(const litryn_typography_store *, size_t at, size_t next,
                                   litryn_quantity_length *out);
litryn_result litryn_typography_get_fragment(const litryn_typography_result *result, size_t index,
                                             litryn_typography_fragment *out);
litryn_result litryn_typography_get_text(const litryn_typography_result *result,
                                         litryn_typography_text text, const char **out);
const litryn_authored_result *litryn_typography_authored(const litryn_typography_result *result);
litryn_result litryn_typography_source(const litryn_typography_result *result,
                                       litryn_authored_source_entry *out);

#endif
